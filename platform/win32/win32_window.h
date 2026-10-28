#pragma once
// The window and input state shared by USER32 (user32.mm), DirectInput and
// Direct3D: the game's window as a Cocoa view, and what the keyboard and mouse
// are doing (fed from Cocoa's events as PeekMessageA pumps them).
#include <cstdint>

#ifdef __OBJC__
@class NSView;
#else
typedef struct objc_object NSView;
#endif

namespace scimitar::win32 {

NSView* window_view(uint32_t hwnd);  // the window's view (a CAMetalLayer's), or the first window's
void window_size(uint32_t hwnd, int* w, int* h);

// Input, from Cocoa events (Mac virtual key codes, NSEventType values).
void key_event(unsigned short mac_keycode, bool down);
void mouse_event(int ns_event_type, double dx, double dy);
void mouse_wheel(double dy);
void cursor_position(int* x, int* y);
// A key pressed or released as if typed in the window (scripted input):
// DirectInput's state, GetKeyboardState and WM_KEYDOWN/WM_KEYUP.
void window_key(unsigned short mac_keycode, bool down);
// Called once per presented frame: plays SCIMITAR_KEYS.
void input_frame(uint64_t frame);

// DirectInput's view: DIK scan codes (256 bytes, 0x80 = down), and the mouse's
// motion since the last read with its buttons.
void keyboard_state(uint8_t out[256]);
struct MouseState {
    int32_t dx, dy, dz;
    uint8_t buttons[4];
};
MouseState take_mouse_state();

}  // namespace scimitar::win32
