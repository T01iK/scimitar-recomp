# platform

Native implementations of the functions the game imports, plus (later) overrides
for game functions we reimplement by hand.

Shims follow i386 cdecl on the guest stack (`scimitar/runtime.h`: `arg32`, `arg64`,
`shim_return`, `shim_return64`) and are named after the dyld symbol:
`_read$UNIX2003` → `scimitar::imports::imp_read_UNIX2003`. `find_import_shim`
lets the Unicorn oracle run the same shims; `set_import_trace` records every call
so tests can compare engines.

| File | Imports |
|---|---|
| `src/posix_io.cpp` | `read`, `lseek` (guest file descriptors are host descriptors) |

Still to come: the rest of libSystem, CoreFoundation, OpenGL, IOKit HID,
CoreAudio, Bink (via FFmpeg).
