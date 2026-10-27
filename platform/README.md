# platform

Native implementations of the functions the game imports, plus native code the
game reaches through pointers (host functions), and the local replacement for the
Ubisoft launcher library.

Shims follow i386 cdecl on the guest stack (`scimitar/runtime.h`: `arg32`, `arg64`,
`shim_return`, `shim_return64`) and are named after the dyld symbol:
`_read$UNIX2003` → `scimitar::imports::imp_read_UNIX2003` (leading underscores
folded: `___cxa_atexit` → `imp_cxa_atexit`). Each file registers its table with
`SCIMITAR_REGISTER_SHIMS`; `find_import_shim` lets the Unicorn oracle run the same
shims; `set_import_trace` records calls so tests can compare engines.

Generated code built with `scimitar-recomp --weak-imports` has a weak stub for every
import that calls `fatal("import X is not implemented (called from ...)")`; link the
platform library with `-force_load` so its shims replace the stubs. Running more of
the game and implementing what the stubs report is how this layer grows.

| File | Imports |
|---|---|
| `src/posix_io.cpp` | `read`, `lseek` (guest file descriptors are host descriptors); the shim registry |
| `src/libc_mem.cpp` | `memcpy`, `memmove` |
| `src/guest_heap.cpp` | `malloc`, `calloc`, `realloc`, `free`, `malloc_size` on the guest heap (`scimitar/guest_heap.h`: 1.5 GB at `0x80000000`, size classes plus a merging best-fit map, thread-safe) |
| `src/libc_string.cpp` | `mem*`, `str*` (incl. `strlcpy`, `strdup`), `__tolower`/`__toupper`, `wcs*`/`wmem*` on 32-bit `wchar_t` |
| `src/libc_printf.cpp` | `printf`, `sprintf`, `snprintf`, `vsprintf`, `vsnprintf`, `swprintf`, `vswprintf`: formats parsed with arguments from the guest `va_list` (`guest_format`) |
| `src/pthread.cpp` | guest threads (`pthread_create`, `pthread_create_suspended_np` + `thread_resume`, join, exit, attributes): host threads with their own `Context` and a guest stack; mutexes, condition variables (incl. timed and relative waits), rwlocks, `pthread_once`, thread-specific data, `pthread_self` and Mach thread ports |
| `src/mach_sync.cpp` | `OSAtomicAdd32/64`, `OSAtomicCompareAndSwap32Barrier`, `OSSpinLock*` as host atomics; Mach semaphores; `mach_absolute_time`, `mach_timebase_info`, `gettimeofday`, `time` |
| `src/libc_misc.cpp` | `usleep`, `__cxa_atexit` (kept), `__stack_chk_fail`, `abort` (fatal), `asl_*` (the engine's logger: errors to stderr, all with `SCIMITAR_LOG=1`) |
| `src/objc.cpp` | `objc_msgSend`: the game's Objective-C 1 class and selector references are name strings, so messages dispatch on (class or bridge object, selector). So far `NSAutoreleasePool`, `NSProcessInfo` (arguments from `set_process_arguments`), `NSArray`, `NSString`; the game sends 123 distinct selectors in all |
| `src/orbit.cpp` | not an import: the 22 `MgOrbitdll*` functions of `ubiorbitapi_r2.dylib` (`scimitar/orbit.h`), an offline session and saves as local files; installed by the AC2 override of `LibraryLoader::PrivLoadLibrary` in `games/ac2/overrides.cpp` |

Native functions the game calls through pointers (vtables, callbacks, the Orbit
functions) are registered with `register_host_function` (`scimitar/runtime.h`),
which gives each a guest address in `kHostFnBase`. Host code calls back into guest
code with `call_guest` and `call_virtual`.

Still to come: files and directories, CoreFoundation, the rest of the Cocoa bridge,
OpenGL, IOKit HID, CoreAudio, Bink (via FFmpeg).
