# AC2 on platforms that never had it: assessment

Assessed 2026-10-28 for four targets the owner picked, in the owner's order:
PS Vita, Android, Emscripten (browser) and tvOS. Nothing has been built for any
of them yet; this document weighs them against what the port needs today.

## What the port needs (measured)

| | Value | Source |
|---|---|---|
| Guest memory in use, Florence | about 740 MB dirty | `footprint` on `build/ac2 /nobink /world:Firenze`, GL path, M1 Pro ("Untagged") |
| Whole process, Florence | 1.5 GB footprint on the Mac; 1,341 MB peak on the iPad (Metal) | `footprint`; iOS notes |
| Translated code | 2.4 GB of generated C++, a 155 MB arm64 executable | `build/gen/full`, `build/ac2` |
| Game data | about 8.7 GB | the Mac app |
| Shaders | 10,598 distinct ARB program translations | docs/METAL.md |
| CPU | Metal path at about 60 fps in Florence, render thread CPU-bound | docs/METAL.md |
| Saves | about 52 KB | `~/Library/Application Support/scimitar-recomp/saves` |

What carries over to a new platform:
- The generated code is plain C++. NEON paths are behind `__aarch64__`, with
  scalar fallbacks for other hosts. x87 is emulated in software.
- Guest memory is one block at `base + guest address`. The compact layout used
  on iOS needs 2 GB of address space, of which about 0.9 GB is touched.
- The platform layer answers CoreFoundation, Objective-C, IOKit, pthread and
  POSIX imports itself, on its own objects (`bridge.h`). It is mostly portable
  C++, and file lookups already fall back to a case-insensitive match.
- Host-specific code is small:
  - the Metal backend and the ARB → MSL translator, about 4,500 lines;
  - AudioUnit output in `audio.cpp`;
  - the AppKit and UIKit shells, about 1,800 lines;
  - Bink, which uses FFmpeg.

## Summary

| Target | Verdict | Main work | Rough effort |
|---|---|---|---|
| tvOS | Feasible, near-certain | iOS build with the tvOS SDK; storage and saves; Siri Remote excluded | days |
| Android | Feasible | a new GPU backend (Vulkan, or WebGPU through Dawn); audio; shell; packaging | 2–4 weeks |
| Emscripten | Feasible on desktop Chrome, with risks | WebGPU backend; threads and file system in the browser; a very large wasm module | 4–8 weeks |
| PS Vita | Not feasible as a playable game | CPU: about 3–7 fps estimated from measured per-frame CPU; memory: about twice what fits | — |

Suggested order: tvOS, then a WebGPU-style backend written once for Android and
the browser, then Android, then Emscripten. Vita only as a boot-to-title curiosity, if at all.

## PS Vita

Hardware:
- **CPU:** four Cortex-A9 cores at 333–444 MHz. Three cores are for games.
- **Architecture:** 32-bit ARMv7 with VFPv3 and NEON.
- **Memory:** 512 MB of main RAM, of which homebrew gets roughly 300–365 MB, plus 128 MB of video memory.
- **GPU:** PowerVR SGX543MP4+, driven through GXM or vitaGL.

Measured 2026-10-28 with Vita-like settings (`/tmp/vita/cpu_run.sh`):
- **Run:** Florence (`/nobink /world:Firenze`), Metal renderer, 960x544,
  every quality setting at 0 including `TextureQuality`, hidden and muted, on an M1 Pro.
- **Speed:** 86 fps.
- **CPU per frame, from each thread's CPU time over 30 s (2,580 frames):**

| Thread | CPU per frame |
|---|---|
| main game thread (simulation, plus our Metal encoding) | 9.2 ms |
| 7 job workers, about 71% of samples waiting | 2.25 ms each, 15.7 ms together |
| everything else (audio, loaders, OS) | about 2 ms |
| **total** | **about 27 ms**, 2.3 cores busy |

- **Memory:** the game's own memory came to 536 MB, and the process to 962 MB.
  - `/skipmips:2` changes neither, so skipping texture mips doesn't shrink what the game keeps in memory.
  - Lowering the settings saved only about 200 MB from the 740 MB at default settings.

Blockers:
1. **CPU.** A Cortex-A9 at 444 MHz is roughly 15–35× slower per core than an M1
   Pro core: about seven times lower clock and two to five times less work per clock.
   - The main thread alone would then need 140–320 ms a frame.
   - The whole frame, spread perfectly over three cores, would need 135–315 ms.
   - Either way that is about 3–7 fps. Reaching 25 fps would need the main thread's
     work cut about sixfold, which is beyond what the settings reach.
   - Some of the cost is translation. Even the original source compiled natively
     for the Vita would likely stay in single digits.
   - This scaling is an estimate. The per-frame CPU above is measured.
2. **Memory.**
   - A Vita app gets roughly 300–365 MB plus 128 MB of video memory.
   - The game alone needs 536 MB at the lowest settings. ARMv7 code for the
     translated game adds 120–150 MB, and our side (shader caches, staging) adds more.
   - So it needs about twice what fits.
3. **Lesser problems, all solvable:**
   - A 32-bit host can't reserve a 2 GB guest block. It would need a "Vita
     layout": image and heap in one small window, with guest addresses wrapping
     to host ones.
   - SGX shaders: 10,598 ARB programs would need to be compiled offline to GXP.
     Compiling on the device is too slow.

### Console data (Xbox 360, PS3, Vita)

Console data would address memory, not CPU, and only after a large conversion project:
- **Why it can't be used directly:** both versions are big-endian. Their textures
  are tiled (Xenos) or swizzled (RSX), and their shaders are console binaries
  rather than the ARB programs the PC executable translates.
- **What a converter would take:** loading them would mean rewriting every
  serialized object type's data. One approach is the PC executable's own readers
  with a byte-swapping stream, plus converters for textures, vertex formats and
  shaders.
- **How much it would save is unknown.** AC2's PC textures are largely the
  consoles' textures. The consoles fit in 512 MB mostly through tighter engine
  budgets and no second copy of GPU data in system memory, not through smaller
  assets. Tracing the guest heap by allocation site (`SCIMITAR_TRACE_ALLOCS`)
  would show which part of the 536 MB is assets.
- **Liberation's Vita data and executable don't help AC2.** It is a different
  game on a later engine branch, written as native code for the Vita's budgets.
  - What Liberation's 20–30 fps shows is what a game designed for three 444 MHz cores
    can do: a smaller simulation, fewer NPCs, and hand-tuned ARM code.
  - It doesn't show that AC2's simulation would fit: AC2's main thread alone already
    needs 140–320 ms there.

### Ways to get AC2 onto a Vita anyway

- **Streaming:** run the Mac port and stream it to the Vita with Moonlight
  (`vita-moonlight`) from a Sunshine host. This plays at full speed today, with
  no porting.
- **Tech demo:**
  1. Cross-compile the generated code with VitaSDK.
  2. Add the 32-bit "Vita layout".
  3. Write a GXM or vitaGL backend with offline-compiled shaders.
  4. Put the game through a memory diet.

  The likely result is the title screen, or a few frames per second in a city, after weeks to months of work.

## Android (arm64)

The closest to iOS among the new targets.
- **Code:** the translated code builds with the NDK's clang as it does for iOS:
  arm64 and NEON, a 155 MB `.so`.
- **Memory:** a 2–4 GB reservation is ordinary on arm64 Android, and 8–16 GB phones fit the 1.5 GB working set.

Work:
- **GPU backend.** This is the bulk of the work. Android has no desktop GL, and no
  ARB programs, so the Metal backend's job needs another API. There are two choices:
  - **Vulkan**: the most direct. It needs ARB → SPIR-V (through GLSL and glslang).
  - **WebGPU through Dawn or wgpu-native**: a little more overhead, but the same
    backend and the same ARB → WGSL translator would then also serve the browser
    (Emscripten). Dawn runs on Vulkan on Android, and on Metal on the Mac, which
    makes testing easy.
  - Either way, a pipeline cache matters: 10k programs at about 30 ms each is minutes on first run.
- **BC textures:** most Adreno and Mali GPUs lack them. The backend already
  decodes BC on the CPU for the iOS Simulator (`decode_bc`). That works, but
  costs memory. Transcoding to ASTC at load time is the better long-term answer.
- **Audio:** AAudio or Oboe in place of AudioUnit, about 400 lines. FFmpeg (for Bink) builds for Android.
- **Shell:** GameActivity (surface, lifecycle, pause and resume). Controllers through
  Android's input events or Paddleboat, feeding the existing virtual HID pad.
- **Data:** 8.7 GB pushed with `adb` to the app's external files directory. Saves go next to it.
- **Performance:** a recent Snapdragon or Dimensity flagship should be in the
  iPhone's range. Mid-range phones will be well below 60 fps.

## Emscripten (browser)

Feasible in desktop Chrome. Firefox is likely. Safari depends on its WebGPU and memory limits.
- **Memory:** wasm32 is enough. The guest block is an offset inside linear
  memory, which only needs to grow to about 1 GB in use. Browsers don't back
  untouched pages with physical memory, so a 2 GB guest block costs little.
- **GPU:** WebGPU, with BC textures through `texture-compression-bc` on desktop.
  This is the same backend as Android if that one is written against WebGPU.
- **Threads:** this needs SharedArrayBuffer, so the page must be served with
  COOP/COEP headers.
  - The game runs on a worker (`PROXY_TO_PTHREAD`), because blocking waits aren't allowed on the browser's main thread.
  - Gear, Wwise and the loaders create threads at run time, and Wwise one per read.
  - So a preallocated worker pool is needed.
- **Data:** the user picks their AC2 folder, and it is copied into the origin-private
  file system (OPFS). That is 8.7 GB, within Chrome's quota on most disks. Reads
  go through OPFS sync access handles in the workers.
- **Audio:** an AudioWorklet. **Bink:** FFmpeg compiled to wasm.

Risks:
- **The module:** 2.4 GB of C++ becomes a wasm module of probably 150–300 MB.
  - Download and compile time in the browser are high, though V8's baseline compiler starts it.
  - The goto-based functions, the largest about 20k guest instructions, may give
    irreducible control flow. Binaryen's fix for that inflates code. This is the
    biggest unknown.
- **Speed:** wasm runs maybe 1.5–2× slower than native. WebGPU adds a cost per
  draw call, and the engine makes a few thousand a frame. Expect 30–60 fps on a fast desktop.
- **Publishing:** the wasm module is derived from Ubisoft's executable, so it
  can't be put on a public URL. Users would build it and host it on localhost.
  That removes most of the web's appeal ("just open a link").

## tvOS

Nearly the iOS port.
- The tvOS SDK has UIKit, Metal, AudioUnit (RemoteIO) and GameController.
- `shell_ios.mm` is the base. Touch input is dropped and controllers are already supported.
- Memory: the iPad peaked at 1.34 GB in Florence. The Apple TV 4K (3rd generation,
  A15, 4 GB) should hold that, but tvOS's per-app limit is undocumented: measure it first.
- The A12-based Apple TV 4K (2nd generation, 3 GB) is a stretch.

tvOS-specific problems:
- **Storage:** tvOS apps have no persistent Documents directory. Only Caches,
  which the system may purge when the app isn't running, and NSUserDefaults
  (about 500 KB). Options:
  - Copy the 8.7 GB into Caches with `devicectl`, as the iOS port does into
    Documents, and accept a re-copy after a purge. Whether `devicectl` copies into an Apple TV
    app container is untested.
  - Saves (about 52 KB) fit in NSUserDefaults or iCloud key-value storage, so they survive purges.
- **Input:** the Siri Remote alone can't play the game. A controller is required.
- **Build:** a CMake branch for `appletvos`, a provisioning profile with the Apple TV
  registered, and a re-signed bundle. The same steps as `games/ac2/ios/README.md`.

## Shared next steps

- **tvOS:** branch the iOS build, add Caches storage and saves in NSUserDefaults, and
  measure memory on the device. This needs an Apple TV 4K that is paired with Xcode.
- **One portable GPU backend:** WebGPU-shaped, written against Dawn or wgpu, with an
  ARB → WGSL translator next to `arb_msl.cpp`. Bring it up on the Mac first, where
  it can be compared with the Metal path frame by frame, then carry it to Android and the browser.
- **PS Vita:** CPU and memory were measured (see PS Vita). The remaining cheap
  step is a guest-heap trace by allocation site, to see how much console data could save.
