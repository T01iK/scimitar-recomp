# games/ac2

Per-game configuration for the recompiler: switch-table hints, extra indirect-call
targets, and the list of functions replaced by overrides. Machine-specific paths
(e.g. where the game is installed) go in `games/ac2/local/`, which git ignores.

`shell.mm` replaces the game's Cocoa layer (the `Mac*` functions listed in
`AC2_SHELL_OVERRIDES` in the top-level `CMakeLists.txt`): the application and its
menu, the window (macOS's native full screen in a Space of its own, toggled with
Cmd-Return or Ctrl-Cmd-F; the window is resizable and the GL view letterboxed to the
mode's aspect; `SCIMITAR_WINDOWED=1` starts in a window), the OpenGL context and its
surface size per display mode, the event pump (keys to the virtual HID keyboard and
to the game's text handlers, mouse deltas and buttons for `MacGetMouseState`),
activation (`MacSetApplicationActive`), mouse capture while active
(`SCIMITAR_NO_MOUSE_CAPTURE=1` turns it off), presenting, and the F6 statistics
overlay (frame rate and frame time, process CPU with 100% = one core, memory
footprint and resident size, guest heap in use, peak and maximum;
`SCIMITAR_STATS=1` starts with it shown). It also carries the switches
for unattended runs (`SCIMITAR_KEYS`, `SCIMITAR_EXIT_FRAME`, `SCIMITAR_SCREENSHOT`),
see docs/PLAN.md.
