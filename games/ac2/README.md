# games/ac2

Assassin's Creed II (Mac 1.0.1). What only AC2 has is here: `game.cpp` (its
`game::Info`: names, paths, the PadProxyMac offset), `native_math.cpp`, and the
iOS build (`ios/`). The port's entry point, shells and overrides are shared
with Brotherhood in `games/common` (below), and the top-level CMakeLists builds
it with `scimitar_add_game(ac2 ...)`, which lists the functions AC2 overrides.
Machine-specific paths (e.g. where the game is installed) go in
`games/ac2/local/`, which git ignores.

`games/common/shell.mm` replaces the game's Cocoa layer on the Mac, and
`shell_ios.mm` on iOS
(UIKit and Metal, see [ios/README.md](ios/README.md)); what both share (game pads,
scripted input, mouse state, frame bookkeeping, statistics, quitting) is in
`shell_common.mm`. Overridden functions are named after their symbol
(`scimitar::overrides::ov_MacCreateWindow`), and the game functions the shell
calls are found by symbol in the loaded image (`scimitar::guest_symbol`). The Mac shell replaces (the `Mac*` functions listed in
`SCIMITAR_SHELL_OVERRIDES` and AC2's `scimitar_add_game` in the top-level `CMakeLists.txt`): the application and its
menu, the window (macOS's native full screen in a Space of its own, toggled with
Cmd-Return or Ctrl-Cmd-F; the window is resizable and the GL view letterboxed to the
mode's aspect; `SCIMITAR_WINDOWED=1` starts in a window), the OpenGL context and its
surface size per display mode, the event pump (keys to the virtual HID keyboard and
to the game's text handlers, mouse deltas and buttons for `MacGetMouseState`),
activation (`MacSetApplicationActive`), mouse capture while active
(`SCIMITAR_NO_MOUSE_CAPTURE=1` turns it off), presenting, and the F6 statistics
overlay (frame rate and frame time, process CPU with 100% = one core, memory
footprint and resident size, guest heap in use, peak and maximum;
`SCIMITAR_STATS=1` starts with it shown), and game pads: the first controller the
GameController framework offers as an extended gamepad (Xbox, PlayStation, MFi...)
drives the virtual HID pad in `platform/src/iokit.cpp`, polled once per frame. It also
carries the switches for unattended runs (`SCIMITAR_KEYS`, `SCIMITAR_PAD`,
`SCIMITAR_EXIT_FRAME`, `SCIMITAR_SCREENSHOT`), see docs/PLAN.md.

`games/common/overrides.cpp` holds the other replaced functions: Orbit's library loader;
`io_kit::Device::vendorId`/`productId`/`product`, which the Mac build never fills in
(every pad would be a generic one, with no shipped bindings): for the virtual pad they
report the Xbox 360 controller (vendor 0x045e, product 0x028e), which the game maps
with its built-in layout (pad type 6), and the controller's name; and
`GetPlatformName`, so that the in-game HUD, whose movies are the consoles' too, draws
the controller's buttons (the UI's `PLATFORM` variable is "360" or "PS3" for the HUD
and the memory start screens while the pad is the selected input; the menus keep
"PC", which keeps Exit to Desktop and the PC options).

`native_math.cpp` replaces hot math of the render thread with native code that
computes the same bits:
- `CullPlaneAABBoxRes`;
- `Gear::Matrix44::operator*=`;
- `Gear::Quaternion4::ToMatrix`;
- `IsConstantEqual<Vector4>`;
- `IColor::ConvertFromFloat`.

`tests/difftest/native_test.cpp` (`ctest -R native_math`, needs the game) runs each
against the original x86 in Unicorn.

Playing with a controller: connect it (USB or Bluetooth) before starting `build/ac2`;
the game looks for pads once, at startup. The shell then makes it the selected input
from the first frame, and again whenever it is used; a key press or a click goes back
to the keyboard and mouse profile (the options still list both). The layout is the
Xbox 360 one: A legs, X weapon hand, Y head, B empty hand, RT high profile, d-pad, both
sticks, LB/RB/LT, Start, Back. The HUD shows Xbox buttons, or PlayStation ones for a
DualShock or DualSense (`SCIMITAR_PAD_KIND=playstation` or `xbox` forces either); it
picks them when a game loads, so after switching between pad and keyboard the prompts
follow at the next load.
