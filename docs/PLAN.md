# Plan

Rough estimates assume one experienced developer; they are guesses, not measurements.

## Phases

0. **Groundwork** — repo, Ghidra project, code inventory (functions from symbols and
   `eh_frame`, imports, vtables, jump tables, function pointers in data).
1. **Pilot: LZO** (done: 286/286 identical; forge readers with calls and file I/O shims identical on the real `DataMAC.forge`, see `tests/forge`) — recompile `lzo1x_decompress_safe` (fixture in
   `fixtures/ac2-1.0.1/`), verify byte-identical output against Unicorn running the
   original x86 and against `liblzo2` on `tests/lzo/vectors/`. Then grow to the
   engine's `.forge` reader (first file-system shims) and an SSE math cluster.
2. **Full translation** of `scimitar_sf`: everything compiles, per-function Unicorn
   comparisons pass on a large sample, boots into `main()`.
3. **macOS platform layer → main menu**: libSystem/CoreFoundation/threads/files,
   C++ exceptions, OpenGL passthrough (legacy GL on Apple Silicon accepts the game's
   ARB assembly shaders, see risk check 1), native replacements for the game's Cocoa classes.
4. **Playable on macOS**: audio, Bink videos, controllers via GameController
   (replacing `PadProxyMac`), fix translation bugs.
5. **Metal renderer**: ~100 GL calls on Metal; ARB assembly → Metal Shading Language.
6. **iOS**: UIKit shell, data delivery, memory limits, extended-virtual-addressing
   entitlement for the 4 GB guest reservation.
7. **Brotherhood**: rerun the pipeline; 83% of AC2's function names also exist in ACB.

## Early risk checks
1. Does Apple Silicon legacy OpenGL accept `ARB_vertex_program`/`ARB_fragment_program`?
   **Yes** (`tests/gl/arb_probe.cpp`, M1 Pro, `2.1 Metal - 91.7`): every extension
   behind the game's GL imports is present; a synthetic env/local-parameter, TEX/KIL
   render gives the expected pixels; all programs embedded in the binaries compile
   under native limits (AC2 30 vp + 96 fp, ACB 38 vp + 110 fp; up to 246 vertex
   env parameters, limit 256). Not yet covered: material shaders loaded from
   `.forge` data.
2. Exception strategy prototype (guest unwinder + host exception to landing pad).
3. Indirect-call target coverage (function pointers in data vs known function starts).
4. Generated code size and full build time.

## Decisions so far
- **Bink**: replaced natively with an FFmpeg-based implementation of the 14 functions
  the games import. All 86 `.bik` files (`BIKi`, Bink 1) decode cleanly with FFmpeg.
  Some carry several audio tracks (`BinkSetSoundTrack` must select them).
- **LZO**: recompiled in the pilot (as a test of the recompiler), swapped for native
  code in the port. Prefer a permissively licensed decompressor (e.g. lzokay, MIT)
  over GPL `liblzo2` for anything distributed.
- **zlib / libjpeg**: native swaps via small wrappers that translate their
  pointer-bearing structs.
- **Wwise, Havok, Scaleform-style UI, Quazal**: no public source; stay recompiled.
- **Ubisoft launcher / Orbit (`ubiorbitapi_r2.dylib`)**: open decision, legally
  sensitive; keep out of anything shared.
- **Distribution**: tools only; users recompile from their own copy.
