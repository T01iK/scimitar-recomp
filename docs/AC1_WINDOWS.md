# Assassin's Creed (2007) on this Mac: the Windows executable, recompiled

Assessment and status of running the Windows release of the first game (Ubisoft
Connect, `../windows-releases/Ubisoft Launcher/Assassin's Creed 1/`) on arm64 macOS
with this project's recompiler. Started 2026-10-28. Nothing from the game enters
the repository; generated code stays in the build directory.

## Two routes

**1. AC1 data in the Mac AC2 executable: ruled out.** `tools/pc_bundle.sh` makes an
AC2 bundle whose `DataMAC*.forge` are AC1's `DataPC*.forge`. The AC2 port starts,
reads the sound packs and opens `DataMAC.forge`, then dies (SIGBUS) in
`scimitar::BigFileAsynchStream::RequestPrefetch` under `HandleChunkPrefetches` and
`AsynchCallBack` on the I/O thread, on the archive's first file (`GlobalMetaFile`).
The container header is the same as AC2's (`scimitar`, version 25), but the
FILEDATA record before each file's data is 4 bytes shorter in AC1 (compressed-block
magic at +0x9b8, against +0x9bc in AC2) and AC1's blocks are LZO1X_999 (type 1).
Patching the reader would only move the failure: the next objects (`GlobalMetaFile`,
`Game Bootstrap Settings`, `Game Fix`) are AC1 classes in AC1's layouts, and
AC1's game logic is not in AC2's executable ([ANVIL_FAMILY.md](ANVIL_FAMILY.md)).

**2. Recompile AC1's own executable** with the translator, behind a Win32
platform layer. This is the route taken; the rest of this document is about it.

## The executable

`AssassinsCreed_Dx9.exe` (the Direct3D 9 build; the Dx10 build is the same game on
Direct3D 10 and is not targeted):

| | |
|---|---|
| SHA-1 | `b3fff1737cf77bc3ef5bb0ede6905b40c8f4e476`, 24,671,912 bytes |
| Built | 2008-04-23 (PE time stamp), MSVC 8.0 (Visual Studio 2005) linker, internal name `scimitar_f.exe` |
| Layout | PE32, image base 0x400000, **no base relocations** (fixed address, like the Mac builds), entry 0xf9f445 (CRT `WinMainCRTStartup`) |
| Packing / DRM | none: the code is plain. Ubisoft Connect added an import directory in a new `.nidata` section that repeats the original one plus `uplay32.dll!Test`; nothing calls `Test`, so loading that DLL is the whole check, and the port skips it |
| Debug | `/GS` security cookie at 0x19ca838 (load config), no SafeSEH table |

Sections:

| Section | Address | Size | |
|---|---|---|---|
| `.text` | 0x00401000 | 19.4 MB | code; a 3.5 MB run of `int3` at 0x11b5239–0x1520860 that nothing references, then the C++ unwind funclets |
| `.rdata` | 0x0167c000 | 2.3 MB | constants, vtables, RTTI locators, CRT init tables |
| `.data` | 0x018c2000 | 1.6 MB (1.3 MB in the file) | |
| `.idata` | 0x01a47000 | 9 KB | import tables; the IAT is here |
| `.tls` | 0x01a4a000 | 673 bytes | static TLS template (index at 0x1a3561c, no callbacks) |
| `_RDATA`, `.data1` | 0x01a4b000 | 11 KB | |
| `.rsrc` | 0x01a4f000 | 1.5 MB | icons, dialogs |
| `.nidata` | 0x01bbd000 | 4 KB | the Ubisoft Connect import directory |

**Imports**: 261 from 17 DLLs. KERNEL32 157 (files, threads, events, semaphores,
critical sections, TLS, heaps, virtual memory, time, locale and console functions of
the statically linked CRT, INI files), USER32 32 (one window, messages, cursor,
keyboard state, a low-level keyboard hook, `MessageBoxA`), WS2_32 30 (by ordinal),
`binkw32` 14, ADVAPI32 7 (registry, crypto random, user name), ole32 3, XINPUT1_3 3,
SHELL32 2, DSOUND 2 (`DirectSoundCreate8`, `DirectSoundEnumerateA`), d3dx9_36 2
(`D3DXGetShaderConstantTable`, `D3DXCheckTextureRequirements`), WININET 2 (cookies),
and one each from d3d9 (`Direct3DCreate9`), DINPUT8 (`DirectInput8Create`), EAX
(`EAXDirectSoundCreate8`), OLEAUT32 (`SysAllocString`), WINMM, iphlpapi and uplay32.
No C runtime DLL: the CRT is linked in. Direct3D, DirectInput and DirectSound are COM
interfaces, so behind the 5 graphics, input and sound imports there are a few hundred
methods called through vtables.

**Exports**: 178, all from Ubisoft's DARE sound engine (`DareObjectFactory`,
`SND_fn_*`), which is linked in and runs on DirectSound (with EAX).

**RTTI**: 4,376 type descriptors (3,407 in `scimitar`), 4,597 vtables found through
their complete object locators, with 59,899 slots (28,717 distinct functions). These
give classes' names to their virtual functions, which helps where nothing else does.

## Instruction census

A linear sweep of `.text` (`x86_64-w64-mingw32-objdump`) decodes 9.85M instructions,
but 5.44M of them are `int3` (alignment padding and the dead block above): about 4.4M
real ones. Following control flow from discovered functions (below) gives 91,969
functions and 3.31M instructions. Against the AC2 Mac build, MSVC's code has:

| | AC1 PC (linear sweep) | translator before this work |
|---|---|---|
| `fs:` accesses (SEH frame links, the TEB) | 46,844 | unsupported segment |
| `ret imm` (stdcall/thiscall) | 76,904 | supported: calls run on the guest stack, the callee pops its arguments as on x86 |
| x87 compares: `fcom*`, `fucom*`, `fcomi*`, `ftst`, `fxam`, `fnstsw`; `sahf`/`lahf` | ~7,000 | unsupported |
| x87 functions: `fsqrt`, `frndint`, `fprem`, `fscale`, `fyl2x`, `fpatan`, `f2xm1`, `fsin`... | ~60 (CRT math) | unsupported |
| `lock xadd`, `lock cmpxchg` (inlined `Interlocked*`) | 9,188 | `xadd` supported, `cmpxchg` not |
| `pushfd`/`popfd`, `bt*`, `rcl`/`rcr`, `loop*`/`jecxz`, segment register moves, `pop m32` | a few hundred (CRT, CPUID checks) | unsupported |
| MMX/SSE2 integer word arithmetic (`pmaddwd`, `paddsw`, `pextrw`...) | ~300 (DARE's mixers) | partly |
| `movzx` byte tables before `jmp [4*r + T]` (two-level switches) | 728 jump tables in all | single-level only |

Before the PE work, 84% of functions (52% of instructions) would have translated;
`fs:` alone blocked 12,905 functions. Now every real function translates (see Status).

## Function discovery without symbols

`recomp/src/pe.cpp` reads sections, imports (ordinal imports get their documented
names), exports, the TLS directory and the RTTI vtables; `discover_functions`
(flow.cpp) then finds function starts:

- **Strong starts**: the entry point, the exports, TLS callbacks, and every direct
  call target in code reached from them.
- **Weak starts**: vtable slots, words in data sections that point into code and look
  like a start (MSVC aligns 96% of call targets to 16 bytes after `int3` padding),
  and code addresses taken by immediates (`push offset callback`).
- A function is the code reachable from its start without passing another
  function's start (a branch there is a tail call, a conditional one too, as the
  CRT's assembly does; falling into one continues there). There are no extents:
  code may be shared, and a wrong weak start costs duplicated code, not wrong code.
- Weak starts are then checked and dropped, repeatedly, when they lie inside another
  function's instruction, are the target of a conditional jump elsewhere, or do not
  decode as a function (constants that happen to look like code addresses).
- `call [IAT slot]` and `jmp [IAT slot]` are import calls; the IAT slots are also
  filled with host functions, for MSVC's `mov esi, [__imp_X]; call esi`.
- Jump tables: MSVC's single-level form, the two-level one (byte table first), and
  the CRT `memcpy`'s tables (bounded by `and $3`, one indexed from 1, one from -3).

## The pieces and what they cost

Estimates for one developer, as in [PLAN.md](PLAN.md): guesses, not measurements.

| Piece | Status | Estimate |
|---|---|---|
| PE front end, function discovery, coverage | done | — |
| Translator: `fs`, x87 compares and functions, flags instructions, MMX/SSE2 words, MSVC jump tables | done (decoding; most of it not yet compared against Unicorn) | difftest coverage of the new instructions: 2–3 days |
| Whole image compiling | next | 1–2 days (disk: the C++ is about 1 GB, so it is generated and compiled in parts) |
| Windows runtime: a TEB per thread (SEH chain at `fs:[0]`, TLS array at `fs:[0x2c]`), static TLS, stdcall shims, COM objects as guest vtables of host functions, `RaiseException`/C++ `throw` fatal at first | | 3–5 days |
| KERNEL32 (157), USER32 (32), ADVAPI32, SHELL32, ole32, WININET, iphlpapi: CRT startup, files, threads and sync objects, heaps, INI files, registry answers, one window from the Cocoa shell (`games/common`) | | 2–3 weeks |
| Direct3D 9 → Metal: `IDirect3D9`, `IDirect3DDevice9` (~120 methods), textures, surfaces, vertex and index buffers, declarations, queries, D3D9 shader bytecode → MSL (the PC data session's D3D9 → ARB translator, commit bf26934, plus the ARB → MSL one, or a direct D3D9 → MSL path), `D3DXGetShaderConstantTable` | | 6–10 weeks: the largest piece |
| DirectInput 8 (keyboard, mouse) and XInput 1.3 (the virtual pad) | | 1 week |
| DirectSound 8 (+ 3D buffers, listener; EAX can report itself absent) under DARE | | 2 weeks |
| Bink (14 stdcall functions over the FFmpeg `platform/src/bink.cpp`) | | 2 days |
| Winsock (30): fail as unavailable; Uplay: nothing | | 1 day |
| Saves: plain files (`SHGetSpecialFolderPathA`, CRT file I/O) | | with KERNEL32 |

Reused: the translator and runtime, the guest heap, threads model, the Metal backend's
device, pipelines and presentation, Bink through FFmpeg, the virtual pad, the Cocoa
shell, and the engine knowledge (forge format, LZO).

## Status

Coverage (`scimitar-analyze AssassinsCreed_Dx9.exe --coverage`): 91,953 of 91,969
functions translate, 3,314,440 of 3,314,769 instructions. The 16 others are weak
starts that are not code (round constants such as 0x004e0000 decoding to `les`,
`in`, `aaa`). The Dx10 executable gives 92,417 of 92,428.
