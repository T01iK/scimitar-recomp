// The AC2 port's Mac shell, natively: replaces the game's Mac* functions
// (scimitar-recomp --override), which in the original drive AppKit through an
// ACApplicationDelegate, a CustomOpenGLView and an NSTimer. Here the window,
// the OpenGL context and the event loop are host Cocoa objects, and events go
// to the game's own input functions the way its delegate passed them:
//
//   key down:  MacHandleChar(first UTF-16 unit), MacUpdateKeyModifiersState(ctrl,
//              alt, shift), MacHandleKeyDown(keyCode)
//   key up:    MacUpdateKeyModifiersState(...), MacHandleKeyUp(keyCode)
//   key down/up also go to the virtual HID keyboard (platform/src/iokit.cpp),
//              as HID usages: gameplay reads keys there, the calls above only
//              feed text entry and the debug console
//   mouse moved/dragged: deltaX/deltaY/deltaZ accumulate (floats)
//   mouse button down/up: queued as (buttonNumber, type) events
//
// and MacGetMouseState hands both out exactly as the original did. All of this
// runs on the guest main thread, which is the host main thread.
//
// Game pads: the first connected controller the GameController framework
// offers as an extended gamepad (Xbox, PlayStation, MFi, ...) drives the
// virtual HID pad (platform/src/iokit.cpp, scimitar/gamepad.h), polled once per
// frame. The game looks for pads once, at startup, so a controller must be
// connected before launch; the game then lists it as an input device in its
// options. SCIMITAR_PAD scripts pad input for unattended runs (below).
//
// For unattended tests, SCIMITAR_HIDDEN=1 keeps the window on screen but fully
// transparent and click-through, with no Dock icon, no menu bar and no focus
// taken (it never goes full screen; the mouse is not captured).
//
// F6 shows or hides a statistics overlay (frame rate, CPU, memory, guest heap);
// SCIMITAR_STATS=1 starts with it shown. F6 is not passed to the game.
//
// Display modes are not really switched. The game renders into a GL surface of
// the mode's size (CGLSetParameter kCGLCPSurfaceBackingSize), which the system
// scales to the view, letterboxed to the mode's aspect inside the window. Full
// screen is macOS's own (a Space of its own: Cmd-Tab and Mission Control keep
// working); Cmd-Return or Ctrl-Cmd-F toggles it, and the window is resizable.
// SCIMITAR_WINDOWED=1 starts full-screen modes in a window.
#define GL_SILENCE_DEPRECATION
#import <Cocoa/Cocoa.h>
#import <GameController/GameController.h>
#import <OpenGL/OpenGL.h>
#import <OpenGL/gl.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <cmath>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

#include <mach/mach.h>
#include <pthread.h>
#include <sys/resource.h>

#include "scimitar/gamepad.h"
#include "scimitar/guest_heap.h"
#include "scimitar/metal_gl.h"
#include "scimitar/runtime.h"

namespace scimitar {
void gl_trace_frame();  // platform/src/opengl.cpp
void gl_frame_presented(uint64_t frame);
void set_display_mode(int width, int height);  // platform/src/coregraphics.cpp
void hid_keyboard_event(uint32_t usage, bool down);  // platform/src/iokit.cpp
}

// A borderless (full-screen) window must still take the keyboard.
@interface ScimitarWindow : NSWindow
@end
@implementation ScimitarWindow
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

void scimitar_layout_gl_view();  // below

// The window's content view: keeps the GL view letterboxed when it resizes.
@interface ScimitarContentView : NSView
@end
@implementation ScimitarContentView
- (void)resizeSubviewsWithOldSize:(NSSize)old { scimitar_layout_gl_view(); }
@end

void scimitar_quit();  // below

// Cmd-Q, the Quit menu item and the window's close button end the game the way
// the original's applicationWillTerminate: did, not through AppKit's exit().
@interface ScimitarDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@end
@implementation ScimitarDelegate
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
    scimitar_quit();
    return NSTerminateCancel;
}
- (BOOL)windowShouldClose:(NSWindow*)sender {
    scimitar_quit();
    return NO;
}
@end

namespace {

using scimitar::Context;

// The game's input handlers (AC2 1.0.1 addresses).
constexpr uint32_t kMacHandleChar = 0x000ee540;              // void MacHandleChar(unsigned short)
constexpr uint32_t kMacUpdateKeyModifiersState = 0x000ee4a0;  // void (bool ctrl, bool alt, bool shift)
constexpr uint32_t kMacHandleKeyDown = 0x000ee530;           // void MacHandleKeyDown(unsigned short)
constexpr uint32_t kMacHandleKeyUp = 0x000ee490;             // void MacHandleKeyUp(unsigned short)
constexpr uint32_t kMacSetApplicationActive = 0x000eea50;    // void MacSetApplicationActive(bool)
constexpr uint32_t kMacWriteInputBindings = 0x000f0800;      // void scimitar::MAC_WriteInputBindings()
constexpr uint32_t kMacWriteConfigFile = 0x000ee460;         // void scimitar::MAC_WriteConfigFile()
constexpr uint32_t kPadManagerSlot = 0x0278f9b0;  // -> the PadManagerNative* global
constexpr uint32_t kSelectPad = 0x0023f250;       // void PadManagerNative::SelectPad(unsigned long)

struct Shell {
    NSWindow* window = nil;
    NSView* view = nil;  // the GL view, a subview of the window's content view
    NSOpenGLContext* gl = nil;
    NSTextField* stats = nil;  // the F6 overlay, above the GL view
    NSTextField* notice = nil;  // a short message (frame dumps), bottom left
    std::chrono::steady_clock::time_point notice_until;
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
    int aspect_w = 800, aspect_h = 600;  // the mode the view is letterboxed to (main thread)
};
Shell g;
std::atomic<uint64_t> g_frames{0};
const bool g_hidden = std::getenv("SCIMITAR_HIDDEN") != nullptr;
// SCIMITAR_RENDERER=metal: the view shows a CAMetalLayer that the Metal backend
// (platform/src/metal) presents into, instead of an NSOpenGLContext.
const bool g_metal = scimitar::metal::requested();
bool g_keys_used = false;  // a key or mouse button went down since the last pump (main thread)

// The GL context belongs to the render thread from MacSetContextOpenGL on; the
// main thread's view updates ([NSOpenGLContext update] on resize, full screen
// and mode switches) wait for a frame boundary, where MacUpdateOpenGL hands the
// context over, instead of racing the render thread's drawing.
std::timed_mutex g_gl_frame;
std::atomic<bool> g_main_wants_gl{false};
bool g_layout_pending = false;  // main thread: an update that could not get the context yet
thread_local bool t_holds_gl = false;

// Mac virtual key code -> HID keyboard usage (page 7), 0 for none.
uint32_t hid_usage(uint16_t key) {
    static const uint8_t kMap[128] = {
        0x04, 0x16, 0x07, 0x09, 0x0b, 0x0a, 0x1d, 0x1b, 0x06, 0x19, 0x64, 0x05, 0x14, 0x1a, 0x08, 0x15,  // 0x00
        0x1c, 0x17, 0x1e, 0x1f, 0x20, 0x21, 0x23, 0x22, 0x2e, 0x26, 0x24, 0x2d, 0x25, 0x27, 0x30, 0x12,  // 0x10
        0x18, 0x2f, 0x0c, 0x13, 0x28, 0x0f, 0x0d, 0x34, 0x0e, 0x33, 0x31, 0x36, 0x38, 0x11, 0x10, 0x37,  // 0x20
        0x2b, 0x2c, 0x35, 0x2a, 0x00, 0x29, 0xe7, 0xe3, 0xe1, 0x39, 0xe2, 0xe0, 0xe5, 0xe6, 0xe4, 0x00,  // 0x30
        0x6c, 0x63, 0x00, 0x55, 0x00, 0x57, 0x00, 0x53, 0x00, 0x00, 0x00, 0x54, 0x58, 0x00, 0x56, 0x6d,  // 0x40
        0x6e, 0x67, 0x62, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x6f, 0x60, 0x61, 0x00, 0x00, 0x00,  // 0x50
        0x3e, 0x3f, 0x40, 0x3c, 0x41, 0x42, 0x00, 0x44, 0x00, 0x68, 0x00, 0x69, 0x00, 0x43, 0x00, 0x45,  // 0x60
        0x00, 0x6a, 0x49, 0x4a, 0x4b, 0x4c, 0x3d, 0x4d, 0x3b, 0x4e, 0x3a, 0x50, 0x4f, 0x51, 0x52, 0x00,  // 0x70
    };
    return key < 128 ? kMap[key] : 0;
}  // presented frames

// SCIMITAR_KEYS="frame:keycode[:hold],...": scripted key presses (Mac virtual
// key codes, e.g. 36 Return, 53 Escape, 49 Space, 13 W), held for `hold`
// frames (default 10), for unattended runs.
struct ScriptedKey {
    uint64_t frame;
    uint16_t code;
    uint32_t hold = 10;
};
std::vector<ScriptedKey> scripted_keys() {
    std::vector<ScriptedKey> out;
    if (const char* s = std::getenv("SCIMITAR_KEYS")) {
        unsigned long long f;
        unsigned k;
        int n;
        while (std::sscanf(s, "%llu:%u%n", &f, &k, &n) == 2) {
            out.push_back({f, (uint16_t)k});
            s += n;
            unsigned hold;
            if (std::sscanf(s, ":%u%n", &hold, &n) == 1) out.back().hold = hold, s += n;
            if (*s == ',') s++;
        }
    }
    return out;
}

constexpr uint32_t kWindowHandle = 0x0a2c0001;  // what the game holds as its NSWindow*

void modifiers(Context& c, NSEvent* e) {
    const NSEventModifierFlags f = e.modifierFlags;
    scimitar::call_guest(c, kMacUpdateKeyModifiersState,
                         {(f & NSEventModifierFlagControl) ? 1u : 0u,
                          (f & NSEventModifierFlagOption) ? 1u : 0u,
                          (f & NSEventModifierFlagShift) ? 1u : 0u});
}

// Applies a mode switch to the window (main thread): native full screen, or a
// window of the mode's size (smaller if the screen is).
void apply_window_mode() {
    bool fullscreen;
    int w, h;
    {
        std::lock_guard<std::mutex> l(g.mode_lock);
        if (!g.window_pending) return;
        g.window_pending = false;
        fullscreen = g.window_fullscreen, w = g.window_w, h = g.window_h;
    }
    g.aspect_w = w, g.aspect_h = h;
    const bool is_fullscreen = (g.window.styleMask & NSWindowStyleMaskFullScreen) != 0;
    if (!is_fullscreen) {
        // The windowed size, also what full screen returns to.
        const NSRect vis = (g.window.screen ?: NSScreen.mainScreen).visibleFrame;
        const double scale = std::min({1.0, vis.size.width * 0.9 / w, (vis.size.height - 40) * 0.9 / h});
        [g.window setContentSize:NSMakeSize(std::floor(w * scale), std::floor(h * scale))];
        [g.window center];
    }
    if (g_hidden) fullscreen = false;
    if (fullscreen != is_fullscreen) [g.window toggleFullScreen:nil];
    if (g_hidden) [g.window orderFrontRegardless];
    else [g.window makeKeyAndOrderFront:nil];
    scimitar_layout_gl_view();
}

// ---- the F6 statistics overlay ----

constexpr uint16_t kKeyF6 = 97;
constexpr uint16_t kKeyF13 = 105;  // Metal: dump the next frame (platform/src/metal/dump.mm)

// Top left of the game picture.
void place_stats() {
    if (!g.stats || !g.view) return;
    const NSRect v = g.view.frame;
    const NSSize s = g.stats.frame.size;
    [g.stats setFrameOrigin:NSMakePoint(v.origin.x + 8, v.origin.y + v.size.height - s.height - 8)];
}

// Refreshed twice a second from the event pump: frame rate from presented
// frames, CPU from the process's user and system time (100% = one core),
// memory from the task (footprint as Activity Monitor shows it, and resident),
// and the guest heap (live blocks, high-water mark, size).
void update_stats(bool force = false) {
    if (!g.stats || g.stats.hidden) return;
    using Clock = std::chrono::steady_clock;
    static Clock::time_point last = Clock::now();
    static uint64_t last_frames = g_frames;
    static double last_cpu = 0;
    const auto now = Clock::now();
    const double dt = std::chrono::duration<double>(now - last).count();
    if (!force && dt < 0.5) return;
    rusage ru{};
    getrusage(RUSAGE_SELF, &ru);
    const double cpu = ru.ru_utime.tv_sec + ru.ru_utime.tv_usec / 1e6 + ru.ru_stime.tv_sec + ru.ru_stime.tv_usec / 1e6;
    const uint64_t frames = g_frames;
    const double fps = dt > 0 ? (frames - last_frames) / dt : 0;
    const double cpu_pct = dt > 0 && last_cpu > 0 ? (cpu - last_cpu) / dt * 100 : 0;
    last = now, last_frames = frames, last_cpu = cpu;

    task_vm_info_data_t vm{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vm, &count);
    const scimitar::heap::Usage h = scimitar::heap::usage();
    const double MB = 1024.0 * 1024.0;
    char text[512];
    std::snprintf(text, sizeof text,
                  "FPS  %5.1f   %5.2f ms\n"
                  "CPU  %5.0f%%   (%d cores)\n"
                  "RAM  %5.0f MB footprint, %.0f MB resident\n"
                  "Heap %5.0f MB in use, %.0f MB peak, %.0f MB max",
                  fps, fps > 0 ? 1000 / fps : 0.0, cpu_pct, (int)NSProcessInfo.processInfo.activeProcessorCount,
                  vm.phys_footprint / MB, vm.resident_size / MB, h.in_use / MB, h.carved / MB, h.size / MB);
    g.stats.stringValue = [NSString stringWithUTF8String:text];
    [g.stats sizeToFit];
    place_stats();
}

// A message at the bottom left of the game picture for a few seconds (main thread).
void show_notice(NSString* text, double seconds) {
    if (!g.window || !g.view) return;
    if (!g.notice) {
        g.notice = [NSTextField labelWithString:@""];
        g.notice.font = [NSFont monospacedSystemFontOfSize:13 weight:NSFontWeightMedium];
        g.notice.textColor = NSColor.whiteColor;
        g.notice.drawsBackground = YES;
        g.notice.backgroundColor = [NSColor colorWithWhite:0 alpha:0.65];
        [g.window.contentView addSubview:g.notice positioned:NSWindowAbove relativeTo:g.view];
    }
    g.notice.stringValue = text;
    [g.notice sizeToFit];
    const NSRect v = g.view.frame;
    [g.notice setFrameOrigin:NSMakePoint(v.origin.x + 8, v.origin.y + 8)];
    g.notice.hidden = NO;
    g.notice_until = std::chrono::steady_clock::now() + std::chrono::milliseconds((int)(seconds * 1000));
}

void update_notice() {
    if (g_metal) {
        const std::string dumped = scimitar::metal::take_dump_result();
        if (!dumped.empty()) show_notice([NSString stringWithFormat:@"Frame saved to %s", dumped.c_str()], 5);
    }
    if (g.notice && !g.notice.hidden && std::chrono::steady_clock::now() > g.notice_until) g.notice.hidden = YES;
}

void toggle_stats() {
    if (!g.window) return;
    if (!g.stats) {
        g.stats = [NSTextField labelWithString:@""];
        g.stats.font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightMedium];
        g.stats.textColor = NSColor.whiteColor;
        g.stats.drawsBackground = YES;
        g.stats.backgroundColor = [NSColor colorWithWhite:0 alpha:0.55];
        g.stats.usesSingleLineMode = NO;
        g.stats.maximumNumberOfLines = 0;
        g.stats.hidden = YES;
        [g.window.contentView addSubview:g.stats positioned:NSWindowAbove relativeTo:g.view];
    }
    g.stats.hidden = !g.stats.hidden;
    update_stats(true);
}

void press_scripted_keys(Context& c) {
    static std::vector<ScriptedKey> keys = scripted_keys();
    static size_t next = 0;
    static std::vector<ScriptedKey> held;
    const uint64_t now = g_frames.load();
    for (; next < keys.size() && keys[next].frame <= now; next++) {
        const uint16_t k = keys[next].code;
        std::fprintf(stderr, "ac2: frame %llu: key %u\n", (unsigned long long)now, k);
        if (k == kKeyF6) {
            toggle_stats();
            continue;
        }
        if (k == kKeyF13 && g_metal) {
            scimitar::metal::request_dump();
            show_notice(@"Capturing frame…", 10);
            continue;
        }
        if (k == 36) scimitar::call_guest(c, kMacHandleChar, {13u});
        scimitar::call_guest(c, kMacUpdateKeyModifiersState, {0u, 0u, 0u});
        scimitar::call_guest(c, kMacHandleKeyDown, {(uint32_t)k});
        scimitar::hid_keyboard_event(hid_usage(k), true);
        g_keys_used = true;
        held.push_back({now + keys[next].hold, k});
    }
    for (size_t i = 0; i < held.size();)
        if (held[i].frame <= now) {
            scimitar::call_guest(c, kMacHandleKeyUp, {(uint32_t)held[i].code});
            scimitar::hid_keyboard_event(hid_usage(held[i].code), false);
            held.erase(held.begin() + i);
        } else {
            i++;
        }
}

// ---- game pads ----

// SCIMITAR_PAD="frame:control[:hold],...": scripted pad input, held for `hold`
// frames (default 10); setting it at all (SCIMITAR_PAD=1) gives the game a pad
// even with no controller connected. Controls: a b x y lb rb lt rt ls rs start
// back guide up down left right (buttons, triggers fully pulled, d-pad), and
// the sticks fully pushed: lup ldown lleft lright rup rdown rleft rright.
struct ScriptedPad {
    uint64_t frame;
    std::string control;
    uint32_t hold = 10;
};
std::vector<ScriptedPad> scripted_pad() {
    std::vector<ScriptedPad> out;
    const char* s = std::getenv("SCIMITAR_PAD");
    while (s && *s) {
        unsigned long long f;
        char control[16];
        unsigned hold;
        int n = 0;
        if (std::sscanf(s, "%llu:%15[a-z]%n", &f, control, &n) == 2) {
            out.push_back({f, control});
            s += n;
            if (std::sscanf(s, ":%u%n", &hold, &n) == 1) out.back().hold = hold, s += n;
        }
        const char* comma = std::strchr(s, ',');
        s = comma ? comma + 1 : nullptr;
    }
    return out;
}

// Applies one scripted control to the pad state; false if it is not one.
bool apply_control(scimitar::GamepadState& p, const std::string& k) {
    using B = scimitar::GamepadState;
    static const std::pair<const char*, uint32_t> kButtons[] = {
        {"a", B::A}, {"b", B::B}, {"x", B::X}, {"y", B::Y}, {"lb", B::LeftShoulder}, {"rb", B::RightShoulder},
        {"ls", B::LeftThumb}, {"rs", B::RightThumb}, {"start", B::Start}, {"back", B::Back}, {"guide", B::Guide},
        {"up", B::Up}, {"down", B::Down}, {"left", B::Left}, {"right", B::Right}};
    for (const auto& [name, bit] : kButtons)
        if (k == name) return p.buttons |= bit, true;
    if (k == "lt") return p.left_trigger = 1, true;
    if (k == "rt") return p.right_trigger = 1, true;
    if (k == "lup") return p.left_y = 1, true;
    if (k == "ldown") return p.left_y = -1, true;
    if (k == "lleft") return p.left_x = -1, true;
    if (k == "lright") return p.left_x = 1, true;
    if (k == "rup") return p.right_y = 1, true;
    if (k == "rdown") return p.right_y = -1, true;
    if (k == "rleft") return p.right_x = -1, true;
    if (k == "rright") return p.right_x = 1, true;
    return false;
}

GCController* first_gamepad() {
    for (GCController* p in GCController.controllers)
        if (p.extendedGamepad) return p;
    return nil;
}

// The pad probe (asked by iokit.cpp when the game looks for pads): controllers
// that are already connected appear a moment after launch, so on the main
// thread wait up to half a second for one.
std::string probe_gamepad() {
    @autoreleasepool {
        GCController.shouldMonitorBackgroundEvents = YES;  // read the pad even when our window lost focus
        if (pthread_main_np()) {
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            while (!first_gamepad() && std::chrono::steady_clock::now() < until)
                CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, true);
        }
        GCController* p = first_gamepad();
        if (!p) return {};
        NSString* name = p.vendorName ?: @"Game Controller";
        if (std::getenv("SCIMITAR_TRACE_INPUT")) std::fprintf(stderr, "ac2: controller \"%s\"\n", name.UTF8String);
        return name.UTF8String;
    }
}
const bool g_probe_set = (scimitar::set_gamepad_probe(probe_gamepad), true);

// Once per frame: the controller's state and the scripted controls to the pad.
// Returns whether the pad is in use (a button, or a stick or trigger past half).
bool poll_gamepad() {
    static std::vector<ScriptedPad> script = scripted_pad();
    static size_t next = 0;
    static std::vector<ScriptedPad> held;
    static bool had_controller = false;
    // SCIMITAR_PAD_KIND=playstation or xbox: the button art, whatever the controller.
    static const char* forced_kind = [] {
        const char* k = std::getenv("SCIMITAR_PAD_KIND");
        if (k) scimitar::set_gamepad_kind(std::strcmp(k, "playstation") == 0 ? scimitar::GamepadKind::PlayStation
                                                                             : scimitar::GamepadKind::Xbox);
        return k;
    }();
    const uint64_t now = g_frames.load();
    scimitar::GamepadState p;
    @autoreleasepool {
        GCController* pad = first_gamepad();
        if (std::getenv("SCIMITAR_TRACE_INPUT") && (pad != nil) != had_controller)
            std::fprintf(stderr, "ac2: controller %s\n", pad ? "connected" : "disconnected");
        had_controller = pad != nil;
        if (GCExtendedGamepad* g = pad.extendedGamepad) {
            // PlayStation controllers get the PS3 button art, all others the Xbox 360 one.
            const bool playstation = [pad.productCategory containsString:@"DualShock"] ||
                                     [pad.productCategory containsString:@"DualSense"];
            if (!forced_kind)
                scimitar::set_gamepad_kind(playstation ? scimitar::GamepadKind::PlayStation : scimitar::GamepadKind::Xbox);
            using B = scimitar::GamepadState;
            p.left_x = g.leftThumbstick.xAxis.value, p.left_y = g.leftThumbstick.yAxis.value;
            p.right_x = g.rightThumbstick.xAxis.value, p.right_y = g.rightThumbstick.yAxis.value;
            p.left_trigger = g.leftTrigger.value, p.right_trigger = g.rightTrigger.value;
            const std::pair<GCControllerButtonInput*, uint32_t> buttons[] = {
                {g.buttonA, B::A}, {g.buttonB, B::B}, {g.buttonX, B::X}, {g.buttonY, B::Y},
                {g.leftShoulder, B::LeftShoulder}, {g.rightShoulder, B::RightShoulder},
                {g.leftThumbstickButton, B::LeftThumb}, {g.rightThumbstickButton, B::RightThumb},
                {g.buttonMenu, B::Start}, {g.buttonOptions, B::Back}, {g.buttonHome, B::Guide},
                {g.dpad.up, B::Up}, {g.dpad.down, B::Down}, {g.dpad.left, B::Left}, {g.dpad.right, B::Right}};
            for (const auto& [input, bit] : buttons)
                if (input.pressed) p.buttons |= bit;  // nil inputs (no Home button, ...) read as released
        }
    }
    for (; next < script.size() && script[next].frame <= now; next++) {
        std::fprintf(stderr, "ac2: frame %llu: pad %s\n", (unsigned long long)now, script[next].control.c_str());
        held.push_back({now + script[next].hold, script[next].control});
    }
    for (size_t i = 0; i < held.size();)
        if (held[i].frame <= now) held.erase(held.begin() + i);
        else apply_control(p, held[i++].control);
    scimitar::hid_gamepad_state(p);
    const auto far = [](float v) { return std::fabs(v) > 0.5f; };
    return p.buttons || far(p.left_x) || far(p.left_y) || far(p.right_x) || far(p.right_y) || far(p.left_trigger) ||
           far(p.right_trigger);
}

// The game reads only its selected input (PadProxyMac: keyboard and mouse
// profiles in slots 0-4, pads in 5-7, each slot 0x420 bytes from +0x54c: the
// selected index, then per slot +0x554 the Pad, +0x558 its type, 2 for pads)
// and selects a pad only from the options or at startup by the name saved in
// Assassin2.ini. Here the pad is selected from the first frame on when there is
// one, and whenever it is used; a key or a click goes back to the keyboard
// profile it replaced.
void switch_input(Context& c, bool pad_used) {
    static bool started = false;
    static uint32_t keyboard_slot = 0;
    const bool keys_used = g_keys_used;
    g_keys_used = false;
    if (g_frames.load() == 0) return;  // the game reads its saved choice before the first frame
    const scimitar::GuestMemory& m = *c.mem;
    const uint32_t manager = m.read<uint32_t>(m.read<uint32_t>(kPadManagerSlot));
    const uint32_t data = manager ? m.read<uint32_t>(manager + 4) : 0;
    const uint32_t proxy = data ? m.read<uint32_t>(data) : 0;
    if (!proxy) return;
    uint32_t pad_slot = 0;
    for (uint32_t k = 5; k < 8 && !pad_slot; k++)
        if (m.read<uint32_t>(proxy + 0x554 + 0x420 * k) && m.read<uint32_t>(proxy + 0x558 + 0x420 * k) == 2) pad_slot = k;
    if (!pad_slot) return;
    const uint32_t selected = m.read<uint32_t>(proxy + 0x54c);
    scimitar::set_gamepad_selected(selected == pad_slot);  // also follows choices made in the options
    uint32_t want = selected;
    if ((pad_used || !started) && selected != pad_slot) keyboard_slot = selected < 5 ? selected : 0, want = pad_slot;
    else if (keys_used && !pad_used && selected == pad_slot) want = keyboard_slot;
    started = true;
    if (want == selected) return;
    if (std::getenv("SCIMITAR_TRACE_INPUT"))
        std::fprintf(stderr, "ac2: input: %s (slot %u)\n", want == pad_slot ? "pad" : "keyboard and mouse", want);
    scimitar::call_guest(c, kSelectPad, {manager, want});
    scimitar::set_gamepad_selected(want == pad_slot);
}

// The original delegate told the game when the application became active or
// inactive (applicationDidFinishLaunching/DidBecomeActive/WillResignActive):
// the pad manager, keyboard and mouse included, only runs while active. With
// scripted keys or pad input (SCIMITAR_KEYS, SCIMITAR_PAD) the game is always
// active, focus or not.
//
// While really active the mouse is captured, as the original did by hiding the
// cursor and recentring it: the cursor is hidden and decoupled from the mouse,
// whose deltas keep coming (the game draws its own cursor in menus).
// SCIMITAR_NO_MOUSE_CAPTURE=1 leaves the cursor alone.
void capture_mouse(bool on) {
    static bool captured = false;
    static const bool allowed = std::getenv("SCIMITAR_NO_MOUSE_CAPTURE") == nullptr && !g_hidden;
    on = on && allowed;
    if (on == captured) return;
    captured = on;
    CGAssociateMouseAndMouseCursorPosition(on ? false : true);
    if (on) [NSCursor hide];
    else [NSCursor unhide];
}

void track_activation(Context& c) {
    static int last = -1;
    static const bool always = std::getenv("SCIMITAR_KEYS") != nullptr || std::getenv("SCIMITAR_PAD") != nullptr;
    // Launched from another app's process, macOS may keep that app frontmost
    // while our window has the keyboard: a key window counts as active too.
    const bool really = NSApp.isActive || g.window.isKeyWindow;
    capture_mouse(really && !always);
    const int active = always || really ? 1 : 0;
    if (active == last) return;
    last = active;
    if (std::getenv("SCIMITAR_TRACE_INPUT"))
        std::fprintf(stderr, "ac2: application %s\n", active ? "active" : "inactive");
    scimitar::call_guest(c, kMacSetApplicationActive, {(uint32_t)active});
}

Context* g_pump_context = nullptr;  // the main thread's guest context, for quitting

void pump(Context& c) {
    g_pump_context = &c;
    if (g_layout_pending) scimitar_layout_gl_view();
    static bool stats_at_start = std::getenv("SCIMITAR_STATS") != nullptr;
    if (stats_at_start && g.window) stats_at_start = false, toggle_stats();
    update_stats();
    update_notice();
    track_activation(c);
    press_scripted_keys(c);
    switch_input(c, poll_gamepad());
    @autoreleasepool {
        apply_window_mode();
        // The engine's main thread spins on this (Engine::WaitForLoopDone: a
        // mutex-guarded flag, then the event pump) for the whole game. Waiting up
        // to 2 ms for the first event instead of polling frees that core and the
        // mutex, at a cost of at most 2 ms of input latency.
        // SCIMITAR_PUMP_WAIT_US sets the wait (0 polls, as the original did).
        static const double wait = [] {
            const char* v = std::getenv("SCIMITAR_PUMP_WAIT_US");
            return (v ? std::atof(v) : 2000.0) / 1e6;
        }();
        for (bool first = true;; first = false) {
            NSEvent* e = [NSApp nextEventMatchingMask:NSEventMaskAny
                                            untilDate:first && wait > 0 ? [NSDate dateWithTimeIntervalSinceNow:wait]
                                                                        : [NSDate distantPast]
                                               inMode:NSDefaultRunLoopMode
                                              dequeue:YES];
            if (!e) break;
            const NSEventType t = e.type;
            bool to_app = true;
            switch (t) {
            case NSEventTypeKeyDown:
                if (e.modifierFlags & NSEventModifierFlagCommand) break;  // menu shortcuts (Cmd-Q)
                if (e.keyCode == kKeyF6) {
                    if (!e.ARepeat) toggle_stats();
                    to_app = false;
                    break;
                }
                if (e.keyCode == kKeyF13 && g_metal) {
                    if (!e.ARepeat) {
                        scimitar::metal::request_dump();
                        show_notice(@"Capturing frame…", 10);
                    }
                    to_app = false;
                    break;
                }
                if (e.characters.length)
                    scimitar::call_guest(c, kMacHandleChar, {(uint32_t)[e.characters characterAtIndex:0]});
                modifiers(c, e);
                scimitar::call_guest(c, kMacHandleKeyDown, {(uint32_t)e.keyCode});
                if (!e.ARepeat) scimitar::hid_keyboard_event(hid_usage(e.keyCode), true);
                g_keys_used = true;
                if (std::getenv("SCIMITAR_TRACE_INPUT")) std::fprintf(stderr, "ac2: key %u down\n", e.keyCode);
                to_app = false;  // no system beep for keys the window does not take
                break;
            case NSEventTypeKeyUp:
                if (e.modifierFlags & NSEventModifierFlagCommand) break;
                if (e.keyCode == kKeyF6 || (e.keyCode == kKeyF13 && g_metal)) {
                    to_app = false;
                    break;
                }
                modifiers(c, e);
                scimitar::call_guest(c, kMacHandleKeyUp, {(uint32_t)e.keyCode});
                scimitar::hid_keyboard_event(hid_usage(e.keyCode), false);
                to_app = false;
                break;
            case NSEventTypeFlagsChanged: {
                // A modifier key went down or up: down if its flag is now set.
                NSEventModifierFlags flag = 0;
                switch (e.keyCode) {
                case 56: case 60: flag = NSEventModifierFlagShift; break;
                case 59: case 62: flag = NSEventModifierFlagControl; break;
                case 58: case 61: flag = NSEventModifierFlagOption; break;
                case 55: case 54: flag = NSEventModifierFlagCommand; break;
                }
                if (flag) scimitar::hid_keyboard_event(hid_usage(e.keyCode), (e.modifierFlags & flag) != 0);
                modifiers(c, e);
                break;
            }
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
                if (t == NSEventTypeLeftMouseDown || t == NSEventTypeRightMouseDown || t == NSEventTypeOtherMouseDown)
                    g_keys_used = true;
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

// Quitting from the window (Cmd-Q, Quit, the close button), as the original's
// MacApplicationShutDown: the input bindings and the config file are written,
// then the process ends at once (std::_Exit, like the game's own exit). The
// rest of that shutdown (unloading the world) is skipped: it would run on this
// thread while the render thread draws. AppKit's exit() would run static
// destructors under the game's running threads, which crashed.
void scimitar_quit() {
    static bool quitting = false;
    if (quitting) return;
    quitting = true;
    if (g_pump_context) {
        scimitar::call_guest(*g_pump_context, kMacWriteInputBindings, {});
        scimitar::call_guest(*g_pump_context, kMacWriteConfigFile, {});
    }
    std::fflush(stdout);
    std::fprintf(stderr, "ac2: quit\n");
    std::_Exit(0);
}

// Letterboxes the GL view to the mode's aspect in the content view, and tells
// the context (AppKit wants that on the main thread; the lock keeps the render
// thread's present out meanwhile).
void scimitar_layout_gl_view() {
    if (!g.window || !g.view) return;
    g_layout_pending = false;
    const NSSize s = g.window.contentView.bounds.size;
    const double scale = std::min(s.width / g.aspect_w, s.height / g.aspect_h);
    const double vw = std::floor(g.aspect_w * scale), vh = std::floor(g.aspect_h * scale);
    g.view.frame = NSMakeRect(std::floor((s.width - vw) / 2), std::floor((s.height - vh) / 2), vw, vh);
    place_stats();
    if (g_metal) {
        const NSSize px = [g.view convertSizeToBacking:g.view.bounds.size];
        scimitar::metal::set_drawable_size((int)px.width, (int)px.height);
    }
    if (g.gl) {
        g_main_wants_gl = true;
        if (g_gl_frame.try_lock_for(std::chrono::milliseconds(100))) {
            CGLLockContext(g.gl.CGLContextObj);
            [g.gl update];
            CGLUnlockContext(g.gl.CGLContextObj);
            g_gl_frame.unlock();
        } else {
            g_layout_pending = true;  // the render thread is busy (loading): next pump
        }
        g_main_wants_gl = false;
    }
}

namespace generated {

using scimitar::arg32;
using scimitar::shim_return;

// void MacApplicationInit(void): the application, its menu, launching.
void f_000fdd70(Context& c) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:g_hidden ? NSApplicationActivationPolicyAccessory : NSApplicationActivationPolicyRegular];
        // A game: no App Nap or timer coalescing, also while in the background.
        static id<NSObject> activity = [NSProcessInfo.processInfo
            beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical
                              reason:@"game"];
        (void)activity;
        NSMenu* bar = [[NSMenu alloc] init];
        NSMenuItem* app = [[NSMenuItem alloc] init];
        [bar addItem:app];
        NSMenu* menu = [[NSMenu alloc] init];
        [menu addItemWithTitle:@"Quit Assassin's Creed II" action:@selector(terminate:) keyEquivalent:@"q"];
        app.submenu = menu;
        NSMenuItem* view = [[NSMenuItem alloc] init];
        [bar addItem:view];
        NSMenu* view_menu = [[NSMenu alloc] initWithTitle:@"View"];
        [view_menu addItemWithTitle:@"Toggle Full Screen" action:@selector(toggleFullScreen:) keyEquivalent:@"\r"];
        NSMenuItem* fs = [view_menu addItemWithTitle:@"Enter Full Screen" action:@selector(toggleFullScreen:)
                                       keyEquivalent:@"f"];
        fs.keyEquivalentModifierMask = NSEventModifierFlagControl | NSEventModifierFlagCommand;
        view.submenu = view_menu;
        NSApp.mainMenu = bar;
        static ScimitarDelegate* delegate = [ScimitarDelegate new];
        NSApp.delegate = delegate;
        [NSApp finishLaunching];
        // Scripted runs leave the keyboard focus where it is: typing elsewhere
        // must not land in the game.
        if (!std::getenv("SCIMITAR_KEYS") && !std::getenv("SCIMITAR_PAD") && !g_hidden) [NSApp activateIgnoringOtherApps:YES];
    }
    shim_return(c, 0);
}

// NSWindow* MacCreateWindow(void): an 800x600 titled window, as the original.
void f_000fe030(Context& c) {
    @autoreleasepool {
        g.window = [[ScimitarWindow alloc] initWithContentRect:NSMakeRect(150, 100, 800, 600)
                                               styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                         NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                                 backing:NSBackingStoreBuffered
                                                   defer:NO];
        g.window.title = @"Assassin's Creed II";
        g.window.acceptsMouseMovedEvents = YES;
        g.window.backgroundColor = NSColor.blackColor;
        g.window.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
        g.window.contentView = [[ScimitarContentView alloc] initWithFrame:NSMakeRect(0, 0, 800, 600)];
        g.window.delegate = (ScimitarDelegate*)NSApp.delegate;
        g.view = [[NSView alloc] initWithFrame:g.window.contentView.bounds];
        [g.window.contentView addSubview:g.view];
        if (std::getenv("SCIMITAR_VERBOSE")) {
            NSNotificationCenter* nc = NSNotificationCenter.defaultCenter;
            [nc addObserverForName:NSWindowDidEnterFullScreenNotification object:g.window queue:nil
                        usingBlock:^(NSNotification*) { std::fprintf(stderr, "ac2: entered full screen\n"); }];
            [nc addObserverForName:NSWindowDidExitFullScreenNotification object:g.window queue:nil
                        usingBlock:^(NSNotification*) { std::fprintf(stderr, "ac2: left full screen\n"); }];
        }
        [g.window center];
        if (g_hidden) {
            g.window.alphaValue = 0;
            g.window.ignoresMouseEvents = YES;
            g.window.hasShadow = NO;
            [g.window orderFrontRegardless];
        } else {
            [g.window makeKeyAndOrderFront:nil];
            [NSApp activate];
        }
    }
    shim_return(c, kWindowHandle);
}

// void MacInitializeOpenGL(NSWindow*): the game's pixel format (double
// buffered, 32-bit colour, 24-bit depth, 8-bit stencil) on the legacy
// profile, whose GL 2.1 runs the game's ARB programs.
void f_000fe140(Context& c) {
    if (g_metal) {
        @autoreleasepool {
            CAMetalLayer* layer = [CAMetalLayer layer];
            g.view.layer = layer;
            g.view.wantsLayer = YES;
            scimitar::metal::attach_layer((__bridge void*)layer, c.mem, g.have_w, g.have_h);
            scimitar_layout_gl_view();
        }
        return shim_return(c, 0);
    }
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
    if (g_metal) return shim_return(c, 0);
    if (!t_holds_gl && !NSThread.isMainThread) g_gl_frame.lock(), t_holds_gl = true;
    [g.gl makeCurrentContext];
    shim_return(c, 0);
}

// void MacUpdateOpenGL(void): presents the frame. With SCIMITAR_SCREENSHOT set
// to a directory, frames 60, 300, 900 and every 1800th (or
// SCIMITAR_SCREENSHOT_EVERY) are also saved there (frame_N.ppm), and progress
// is printed every 600 frames.
void f_000fe590(Context& c) {
    static uint64_t frames = 0;
    static const char* shots = std::getenv("SCIMITAR_SCREENSHOT");
    frames++;
    g_frames = frames;
    // SCIMITAR_BENCH=FIRST-LAST: frame times from FIRST to LAST, then the average
    // and percentiles, and exit.
    {
        static uint64_t bench_first = 0, bench_last = 0;
        static bool bench_init = false;
        static std::vector<double> times;
        static auto prev = std::chrono::steady_clock::now();
        if (!bench_init) {
            bench_init = true;
            if (const char* b = std::getenv("SCIMITAR_BENCH"))
                std::sscanf(b, "%llu-%llu", (unsigned long long*)&bench_first, (unsigned long long*)&bench_last);
        }
        const auto now = std::chrono::steady_clock::now();
        if (bench_last && frames > bench_first && frames <= bench_last)
            times.push_back(std::chrono::duration<double, std::milli>(now - prev).count());
        prev = now;
        if (bench_last && frames == bench_last) {
            std::vector<double> t = times;
            std::sort(t.begin(), t.end());
            double sum = 0;
            for (double x : t) sum += x;
            auto pct = [&](double p) { return t.empty() ? 0.0 : t[std::min(t.size() - 1, (size_t)(p * t.size()))]; };
            std::fprintf(stderr, "bench: frames %llu-%llu: %.1f fps avg, frame ms p50 %.2f p95 %.2f p99 %.2f max %.2f\n",
                         (unsigned long long)bench_first, (unsigned long long)bench_last,
                         t.empty() ? 0.0 : 1000.0 * t.size() / sum, pct(0.5), pct(0.95), pct(0.99), t.empty() ? 0.0 : t.back());
            std::_Exit(0);
        }
    }
    static auto last = std::chrono::steady_clock::now();  // progress line timing
    static const uint64_t exit_frame = std::getenv("SCIMITAR_EXIT_FRAME") ? std::strtoull(std::getenv("SCIMITAR_EXIT_FRAME"), nullptr, 0) : 0;
    if (exit_frame && frames >= exit_frame) {
        std::fprintf(stderr, "ac2: exiting after %llu frames (SCIMITAR_EXIT_FRAME)\n", (unsigned long long)frames);
        std::_Exit(0);
    }
    scimitar::gl_frame_presented(frames);
    if (frames % 600 == 0) {
        const auto now = std::chrono::steady_clock::now();
        std::fprintf(stderr, "ac2: %llu frames (%.0f fps)\n", (unsigned long long)frames,
                     600 / std::chrono::duration<double>(now - last).count());
        last = now;
        if (g_metal) scimitar::metal::trace_frame();
        else scimitar::gl_trace_frame();
    }
    static const uint64_t every = std::getenv("SCIMITAR_SCREENSHOT_EVERY") ? std::strtoull(std::getenv("SCIMITAR_SCREENSHOT_EVERY"), nullptr, 0) : 1800;
    static const uint64_t shots_from = std::getenv("SCIMITAR_SCREENSHOT_FROM") ? std::strtoull(std::getenv("SCIMITAR_SCREENSHOT_FROM"), nullptr, 0) : 0;
    if (shots && frames >= shots_from &&
        ((!shots_from && (frames == 60 || frames == 300 || frames == 900)) || (every && frames % every == 0))) {
        int w = g.have_w, h = g.have_h;
        std::vector<uint8_t> px((size_t)w * h * 3);
        if (g_metal) {
            scimitar::metal::read_default(&w, &h, &px);
        } else {
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadBuffer(GL_BACK);
            glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px.data());
        }
        char path[1024];
        std::snprintf(path, sizeof path, "%s/frame_%llu.ppm", shots, (unsigned long long)frames);
        if (FILE* f = std::fopen(path, "wb")) {
            std::fprintf(f, "P6\n%d %d\n255\n", w, h);
            for (int y = h - 1; y >= 0; y--) std::fwrite(px.data() + (size_t)y * w * 3, 1, (size_t)w * 3, f);
            std::fclose(f);
        }
    }
    if (g_metal) {
        scimitar::metal::present();
        return shim_return(c, 0);
    }
    CGLLockContext(g.gl.CGLContextObj);
    [g.gl flushBuffer];
    CGLUnlockContext(g.gl.CGLContextObj);
    // Frame boundary: let a waiting main-thread view update in.
    if (!t_holds_gl && !NSThread.isMainThread) g_gl_frame.lock(), t_holds_gl = true;
    if (t_holds_gl && g_main_wants_gl.load()) {
        g_gl_frame.unlock();
        while (g_main_wants_gl.load()) std::this_thread::yield();
        g_gl_frame.lock();
    }
    shim_return(c, 0);
}

// void MacVSyncOpenGL(NSWindow*, bool on)
void f_000fe600(Context& c) {
    const GLint interval = (arg32(c, 1) & 0xff) ? 1 : 0;
    if (g_metal) {
        scimitar::metal::set_vsync(interval != 0);
        return shim_return(c, 0);
    }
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
        if (g_metal) {
            scimitar::metal::set_default_size(g.want_w, g.want_h);
        } else {
            const GLint size[2] = {g.want_w, g.want_h};
            CGLContextObj cgl = g.gl.CGLContextObj;
            CGLSetParameter(cgl, kCGLCPSurfaceBackingSize, size);
            CGLEnable(cgl, kCGLCESurfaceBackingSize);
        }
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
