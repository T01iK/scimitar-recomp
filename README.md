# scimitar-recomp

Static recompilation of the Mac versions of *Assassin's Creed II* (1.0.1) and
*Assassin's Creed Brotherhood* (1.0.0) — 32-bit Intel (i386) Mach-O executables
built on Ubisoft's "Scimitar" engine — to native arm64 for macOS and iOS (in progress: [games/ac2/ios](games/ac2/ios/README.md)).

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

See [docs/PLAN.md](docs/PLAN.md) for phases and decisions. [docs/ANVIL_FAMILY.md](docs/ANVIL_FAMILY.md) assesses
other games on the engine and their Windows builds; [docs/MAC_RELEASES.md](docs/MAC_RELEASES.md)
compares our copies with Steam's and covers the bundled Ubisoft apps.

## Layout

| Path | Contents |
|---|---|
| `recomp/` | x86 → C++ translator, Mach-O reader, call-closure analyzer |
| `runtime/` | guest memory, CPU context, call/unwind support |
| `platform/` | native implementations of the game's imports (see `platform/README.md`) and the local Orbit replacement |
| `games/ac2`, `games/acb` | per-game configuration and code: AC2's entry point, overrides and native Cocoa shell |
| `fixtures/` | small extracted functions with metadata (see `docs/FIXTURES.md`) |
| `tests/lzo/` | LZO pilot: synthetic test vectors, Unicorn oracle, recompiled test |
| `tests/forge/` | forge readers on the real archive (needs the game locally) |
| `tools/` | helper scripts (fixture extraction) |

## Getting the games

You need the Mac versions, owned on Steam:

- **Brotherhood**: install it with the Mac Steam client as usual. Steam's copy is
  exactly the build the port uses.
- **AC2**: the port needs version 1.0.1, but a normal Steam install today brings the
  older 1.0.0 executable, which the port cannot run. With the game owned, open the
  Steam console (`steam://open/console` in a browser) and enter
  `download_depot 33230 33362 5654928643791563232`. Steam downloads the whole 1.0.1
  app (about 7.5 GB) and prints the folder it wrote to, which holds
  `Assassin's Creed 2.app`. Move that app wherever you like and choose it in the
  launcher (or pass it as below). The launcher also looks in Steam's library, where
  it would find the 1.0.0 install, so choose the downloaded app.

[docs/MAC_RELEASES.md](docs/MAC_RELEASES.md) has the details.

## Build

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

## Running AC2

The port needs your own copy of the game (the Mac 1.0.1 app), FFmpeg for videos
(`brew install ffmpeg`; optional) and, to build the whole game, a few minutes of
compile time:

```bash
cmake -S . -B build -DSCIMITAR_FULL_IMAGE=ON
cmake --build build --target ac2
build/ac2                      # the app at ../steam_depot/33362_5/Assassin's Creed 2.app
build/ac2 "/path/to/Assassin's Creed 2.app"   # or AC2_APP=...
```

Run it from the repository root. The game starts full screen at the desktop
resolution (change it in Options → Graphics). Full screen is macOS's own, so Cmd-Tab
and Mission Control work; Cmd-Return (or Ctrl-Cmd-F) switches to a resizable window
and back (`SCIMITAR_WINDOWED=1` starts in a window). The mouse is captured while the
game window has focus; it plays with keyboard and mouse, and Cmd-Q quits. F6 shows
a statistics overlay: frame rate, CPU, memory and the game's heap.
Saves go to `~/Library/Application Support/scimitar-recomp/saves` (or
`$SCIMITAR_SAVE_DIR`), settings to the game's own `Assassin2.ini`. Game pads are not
supported yet. Switches for testing and tracing are listed in docs/PLAN.md; the
game's own developer command-line options in docs/AC2_DEV_OPTIONS.md.
