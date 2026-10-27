// The AC2 port's Mac shell, natively: replaces the game's Mac* functions
// (scimitar-recomp --override), which in the original drive AppKit through an
// ACApplicationDelegate, a CustomOpenGLView and an NSTimer. Here the window,
// the OpenGL context and the event loop are host Cocoa objects, and events go
// to the game's own input functions the way its delegate passed them:
//
//   key down:  MacHandleChar(first UTF-16 unit), MacUpdateKeyModifiersState(ctrl,
//              alt, shift), MacHandleKeyDown(keyCode)
//   key up:    MacUpdateKeyModifiersState(...), MacHandleKeyUp(keyCode)
//   mouse moved/dragged: deltaX/deltaY/deltaZ accumulate (floats)
//   mouse button down/up: queued as (buttonNumber, type) events
//
// and MacGetMouseState hands both out exactly as the original did. All of this
// runs on the guest main thread, which is the host main thread.
//
// Display modes are not really switched. The game renders into a GL surface of
// the mode's size (CGLSetParameter kCGLCPSurfaceBackingSize), which the system
// scales to the view: in a window of that size, or for full screen in a
// borderless screen-sized window with the view letterboxed to the mode's aspect.
// SCIMITAR_WINDOWED=1 keeps full-screen modes in a window.
#define GL_SILENCE_DEPRECATION
#import <Cocoa/Cocoa.h>
#import <OpenGL/OpenGL.h>
#import <OpenGL/gl.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>

#include "scimitar/runtime.h"

namespace scimitar {
void gl_trace_frame();  // platform/src/opengl.cpp
void gl_frame_presented(uint64_t frame);
void set_display_mode(int width, int height);  // platform/src/coregraphics.cpp
}

// A borderless (full-screen) window must still take the keyboard.
@interface ScimitarWindow : NSWindow
@end
@implementation ScimitarWindow
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

namespace {

using scimitar::Context;

// The game's input handlers (AC2 1.0.1 addresses).
constexpr uint32_t kMacHandleChar = 0x000ee540;              // void MacHandleChar(unsigned short)
constexpr uint32_t kMacUpdateKeyModifiersState = 0x000ee4a0;  // void (bool ctrl, bool alt, bool shift)
constexpr uint32_t kMacHandleKeyDown = 0x000ee530;           // void MacHandleKeyDown(unsigned short)
constexpr uint32_t kMacHandleKeyUp = 0x000ee490;             // void MacHandleKeyUp(unsigned short)

struct Shell {
    NSWindow* window = nil;
    NSView* view = nil;  // the GL view, a subview of the window's content view
    NSOpenGLContext* gl = nil;
    std::mutex lock;  // mouse state: written by the event loop, read by MacGetMouseState
    float dx = 0, dy = 0, dz = 0;
    struct Button {
        uint32_t number, type;
    };
    std::vector<Button> buttons;
    bool want_fullscreen = false;
    int want_w = 0, want_h = 0, have_w = 800, have_h = 600;
    bool pending_mode = false;
    // Mode switch: set by the render thread, applied to the window by the main thread.
    std::mutex mode_lock;
    bool window_pending = false, window_fullscreen = false;
    int window_w = 800, window_h = 600;
};
Shell g;

constexpr uint32_t kWindowHandle = 0x0a2c0001;  // what the game holds as its NSWindow*

void modifiers(Context& c, NSEvent* e) {
    const NSEventModifierFlags f = e.modifierFlags;
    scimitar::call_guest(c, kMacUpdateKeyModifiersState,
                         {(f & NSEventModifierFlagControl) ? 1u : 0u,
                          (f & NSEventModifierFlagOption) ? 1u : 0u,
                          (f & NSEventModifierFlagShift) ? 1u : 0u});
}

// Applies a mode switch to the window (main thread).
void apply_window_mode() {
    bool fullscreen;
    int w, h;
    {
        std::lock_guard<std::mutex> l(g.mode_lock);
        if (!g.window_pending) return;
        g.window_pending = false;
        fullscreen = g.window_fullscreen, w = g.window_w, h = g.window_h;
    }
    if (fullscreen) {
        NSScreen* screen = g.window.screen ?: NSScreen.mainScreen;
        g.window.styleMask = NSWindowStyleMaskBorderless;
        [g.window setFrame:screen.frame display:YES];
        g.window.level = NSMainMenuWindowLevel + 1;
        NSApp.presentationOptions = NSApplicationPresentationHideDock | NSApplicationPresentationHideMenuBar;
        // The view keeps the mode's aspect ratio, centred.
        const NSSize s = g.window.contentView.bounds.size;
        const double scale = std::min(s.width / w, s.height / h);
        const double vw = w * scale, vh = h * scale;
        g.view.autoresizingMask = NSViewMinXMargin | NSViewMaxXMargin | NSViewMinYMargin | NSViewMaxYMargin;
        g.view.frame = NSMakeRect((s.width - vw) / 2, (s.height - vh) / 2, vw, vh);
    } else {
        NSApp.presentationOptions = NSApplicationPresentationDefault;
        g.window.level = NSNormalWindowLevel;
        g.window.styleMask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
        [g.window setContentSize:NSMakeSize(w, h)];
        g.view.frame = g.window.contentView.bounds;
        g.view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [g.window center];
    }
    [g.window makeKeyAndOrderFront:nil];
    // AppKit wants this on the main thread; the lock keeps the render thread's
    // present out meanwhile.
    CGLLockContext(g.gl.CGLContextObj);
    [g.gl update];
    CGLUnlockContext(g.gl.CGLContextObj);
}

void pump(Context& c) {
    @autoreleasepool {
        apply_window_mode();
        for (;;) {
            NSEvent* e = [NSApp nextEventMatchingMask:NSEventMaskAny
                                            untilDate:[NSDate distantPast]
                                               inMode:NSDefaultRunLoopMode
                                              dequeue:YES];
            if (!e) break;
            const NSEventType t = e.type;
            bool to_app = true;
            switch (t) {
            case NSEventTypeKeyDown:
                if (e.modifierFlags & NSEventModifierFlagCommand) break;  // menu shortcuts (Cmd-Q)
                if (e.characters.length)
                    scimitar::call_guest(c, kMacHandleChar, {(uint32_t)[e.characters characterAtIndex:0]});
                modifiers(c, e);
                scimitar::call_guest(c, kMacHandleKeyDown, {(uint32_t)e.keyCode});
                to_app = false;  // no system beep for keys the window does not take
                break;
            case NSEventTypeKeyUp:
                if (e.modifierFlags & NSEventModifierFlagCommand) break;
                modifiers(c, e);
                scimitar::call_guest(c, kMacHandleKeyUp, {(uint32_t)e.keyCode});
                to_app = false;
                break;
            case NSEventTypeMouseMoved:
            case NSEventTypeLeftMouseDragged:
            case NSEventTypeRightMouseDragged:
            case NSEventTypeOtherMouseDragged: {
                std::lock_guard<std::mutex> l(g.lock);
                g.dx += (float)e.deltaX;
                g.dy += (float)e.deltaY;
                g.dz += (float)e.deltaZ;
                break;
            }
            case NSEventTypeLeftMouseDown:
            case NSEventTypeLeftMouseUp:
            case NSEventTypeRightMouseDown:
            case NSEventTypeRightMouseUp:
            case NSEventTypeOtherMouseDown:
            case NSEventTypeOtherMouseUp: {
                std::lock_guard<std::mutex> l(g.lock);
                g.buttons.push_back({(uint32_t)e.buttonNumber, (uint32_t)t});
                break;
            }
            default:
                break;
            }
            if (to_app) [NSApp sendEvent:e];
        }
        [NSApp updateWindows];
    }
}

}  // namespace

namespace generated {

using scimitar::arg32;
using scimitar::shim_return;

// void MacApplicationInit(void): the application, its menu, launching.
void f_000fdd70(Context& c) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSMenu* bar = [[NSMenu alloc] init];
        NSMenuItem* app = [[NSMenuItem alloc] init];
        [bar addItem:app];
        NSMenu* menu = [[NSMenu alloc] init];
        [menu addItemWithTitle:@"Quit Assassin's Creed II" action:@selector(terminate:) keyEquivalent:@"q"];
        app.submenu = menu;
        NSApp.mainMenu = bar;
        [NSApp finishLaunching];
        [NSApp activateIgnoringOtherApps:YES];
    }
    shim_return(c, 0);
}

// NSWindow* MacCreateWindow(void): an 800x600 titled window, as the original.
void f_000fe030(Context& c) {
    @autoreleasepool {
        g.window = [[ScimitarWindow alloc] initWithContentRect:NSMakeRect(150, 100, 800, 600)
                                               styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                         NSWindowStyleMaskMiniaturizable
                                                 backing:NSBackingStoreBuffered
                                                   defer:NO];
        g.window.title = @"Assassin's Creed II";
        g.window.acceptsMouseMovedEvents = YES;
        g.window.backgroundColor = NSColor.blackColor;
        g.view = [[NSView alloc] initWithFrame:g.window.contentView.bounds];
        g.view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [g.window.contentView addSubview:g.view];
        [g.window center];
        [g.window makeKeyAndOrderFront:nil];
    }
    shim_return(c, kWindowHandle);
}

// void MacInitializeOpenGL(NSWindow*): the game's pixel format (double
// buffered, 32-bit colour, 24-bit depth, 8-bit stencil) on the legacy
// profile, whose GL 2.1 runs the game's ARB programs.
void f_000fe140(Context& c) {
    @autoreleasepool {
        const NSOpenGLPixelFormatAttribute attrs[] = {
            NSOpenGLPFADoubleBuffer, NSOpenGLPFAColorSize, 32, NSOpenGLPFADepthSize, 24,
            NSOpenGLPFAStencilSize, 8, NSOpenGLPFAAccelerated, NSOpenGLPFAOpenGLProfile,
            NSOpenGLProfileVersionLegacy, 0};
        NSOpenGLPixelFormat* pf = [[NSOpenGLPixelFormat alloc] initWithAttributes:attrs];
        if (!pf) scimitar::fatal("MacInitializeOpenGL: no OpenGL pixel format");
        g.gl = [[NSOpenGLContext alloc] initWithFormat:pf shareContext:nil];
        g.view.wantsBestResolutionOpenGLSurface = NO;
        g.gl.view = g.view;
        [g.gl makeCurrentContext];
    }
    shim_return(c, 0);
}

// void MacSetContextOpenGL(void): makes the context current on this thread.
void f_000fe310(Context& c) {
    [g.gl makeCurrentContext];
    shim_return(c, 0);
}

// void MacUpdateOpenGL(void): presents the frame. With SCIMITAR_SCREENSHOT set
// to a directory, frames 60, 300, 900, 1800 and every 1800th after are also
// saved there (frame_N.ppm), and progress is printed every 600 frames.
void f_000fe590(Context& c) {
    static uint64_t frames = 0;
    static const char* shots = std::getenv("SCIMITAR_SCREENSHOT");
    frames++;
    scimitar::gl_frame_presented(frames);
    if (frames % 600 == 0) {
        std::fprintf(stderr, "ac2: %llu frames\n", (unsigned long long)frames);
        scimitar::gl_trace_frame();
    }
    if (shots && (frames == 60 || frames == 300 || frames == 900 || frames % 1800 == 0)) {
        const int w = g.have_w, h = g.have_h;
        std::vector<uint8_t> px((size_t)w * h * 3);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadBuffer(GL_BACK);
        glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px.data());
        char path[1024];
        std::snprintf(path, sizeof path, "%s/frame_%llu.ppm", shots, (unsigned long long)frames);
        if (FILE* f = std::fopen(path, "wb")) {
            std::fprintf(f, "P6\n%d %d\n255\n", w, h);
            for (int y = h - 1; y >= 0; y--) std::fwrite(px.data() + (size_t)y * w * 3, 1, (size_t)w * 3, f);
            std::fclose(f);
        }
    }
    CGLLockContext(g.gl.CGLContextObj);
    [g.gl flushBuffer];
    CGLUnlockContext(g.gl.CGLContextObj);
    shim_return(c, 0);
}

// void MacVSyncOpenGL(NSWindow*, bool on)
void f_000fe600(Context& c) {
    const GLint interval = (arg32(c, 1) & 0xff) ? 1 : 0;
    [g.gl setValues:&interval forParameter:NSOpenGLContextParameterSwapInterval];
    shim_return(c, 0);
}

// void MacApplicationLoop(void): handles pending events, as the original's
// run loop pass with its heartbeat timer did.
void f_000fdf80(Context& c) {
    pump(c);
    shim_return(c, 0);
}

// void MacGetMouseState(float* dx, float* dy, float* dz, unsigned short max,
//                       unsigned* buttons, unsigned* pressed, unsigned short* count)
// Motion since the last call, and up to `max` button events (button number,
// and 1 for a press: left, right or other mouse down).
void f_000fefb0(Context& c) {
    std::lock_guard<std::mutex> l(g.lock);
    c.mem->write<float>(arg32(c, 0), g.dx);
    c.mem->write<float>(arg32(c, 1), g.dy);
    c.mem->write<float>(arg32(c, 2), g.dz);
    g.dx = g.dy = g.dz = 0;
    const uint32_t max = arg32(c, 3) & 0xffff;
    uint32_t n = 0;
    for (; n < g.buttons.size() && n < max; n++) {
        const auto& b = g.buttons[n];
        c.mem->write<uint32_t>(arg32(c, 4) + 4 * n, b.number);
        c.mem->write<uint32_t>(arg32(c, 5) + 4 * n,
                               b.type == NSEventTypeLeftMouseDown || b.type == NSEventTypeRightMouseDown ||
                                       b.type == NSEventTypeOtherMouseDown
                                   ? 1
                                   : 0);
    }
    g.buttons.erase(g.buttons.begin(), g.buttons.begin() + n);
    if (arg32(c, 6)) c.mem->write<uint16_t>(arg32(c, 6), (uint16_t)n);
    shim_return(c, 0);
}

// void MacScheduleSwitchMode(bool fullscreen, int width, int height, int)
void f_000fe370(Context& c) {
    g.want_fullscreen = arg32(c, 0) & 0xff;
    g.want_w = (int)arg32(c, 1);
    g.want_h = (int)arg32(c, 2);
    g.pending_mode = true;
    if (std::getenv("SCIMITAR_TRACE_GL"))
        std::fprintf(stderr, "ac2: mode requested: %dx%d%s\n", g.want_w, g.want_h, g.want_fullscreen ? " full screen" : "");
    shim_return(c, 0);
}

// void MacSwitchModeIfNeeded(void), on the render thread: the GL surface takes
// the mode's size at once, the window follows on the main thread.
void f_000fe3a0(Context& c) {
    if (g.pending_mode && g.want_w > 0 && g.want_h > 0) {
        static const bool windowed = std::getenv("SCIMITAR_WINDOWED") != nullptr;
        const GLint size[2] = {g.want_w, g.want_h};
        CGLContextObj cgl = g.gl.CGLContextObj;
        CGLSetParameter(cgl, kCGLCPSurfaceBackingSize, size);
        CGLEnable(cgl, kCGLCESurfaceBackingSize);
        scimitar::set_display_mode(g.want_w, g.want_h);
        {
            std::lock_guard<std::mutex> l(g.mode_lock);
            g.window_pending = true;
            g.window_fullscreen = g.want_fullscreen && !windowed;
            g.window_w = g.want_w, g.window_h = g.want_h;
        }
        g.have_w = g.want_w, g.have_h = g.want_h;
    }
    g.pending_mode = false;
    shim_return(c, 0);
}

// CGDirectDisplayID MacGetDisplayID(void)
void f_000fd8e0(Context& c) { shim_return(c, CGMainDisplayID()); }

}  // namespace generated
