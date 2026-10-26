# scimitar-recomp

Static recompilation of the Mac versions of *Assassin's Creed II* (1.0.1) and
*Assassin's Creed Brotherhood* (1.0.0) — 32-bit Intel (i386) Mach-O executables
built on Ubisoft's "Scimitar" engine — to native arm64 for macOS and, later, iOS.

The repository contains **only our own code**, plus tiny test fixtures cut from
open-source libraries the game links statically. No game files are stored here:
each user supplies their own copy of the game (see [CLAUDE.md](CLAUDE.md)).

## Approach

- **Recompiler** (`recomp/`): translates each x86 function to a C++ function.
  Function boundaries come from the unstripped symbol table and `eh_frame`.
- **Runtime** (`runtime/`): the game's 4 GB address space lives in one reserved
  host block; guest pointers stay 32-bit. Registers live in a `Context`; the x86
  stack lives in guest memory.
- **Platform layer** (`platform/`): native replacements for the ~600 imported
  functions (libSystem, CoreFoundation, OpenGL, IOKit HID, CoreAudio, Bink…),
  plus overrides for game functions we choose to reimplement.
- **Native swaps** for bundled open-source code (LZO, zlib) and Bink (via FFmpeg).
- **Testing**: every translated function can be compared against the original
  x86 code running in the Unicorn CPU emulator.

See [docs/PLAN.md](docs/PLAN.md) for phases and decisions.

## Layout

| Path | Contents |
|---|---|
| `recomp/` | x86 → C++ translator, Mach-O reader, call-closure analyzer |
| `runtime/` | guest memory, CPU context, call/unwind support |
| `platform/` | import shims (so far `read`, `lseek`) and game-function overrides |
| `games/ac2`, `games/acb` | per-game configuration (jump-table hints, overrides) |
| `fixtures/` | small extracted functions with metadata (see `docs/FIXTURES.md`) |
| `tests/lzo/` | LZO pilot: synthetic test vectors, Unicorn oracle, recompiled test |
| `tests/forge/` | forge readers on the real archive (needs the game locally) |
| `tools/` | helper scripts (fixture extraction) |

## Build

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```
