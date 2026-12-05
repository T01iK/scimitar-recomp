# scimitar-recomp

Static recompilation of Ubisoft's 32-bit Intel games on the Scimitar (Anvil) engine
to native arm64 for macOS on Apple silicon, and for iPhone and iPad. Each game's
executable is translated, function by function, into C++, compiled together with
native replacements for everything the game expected from its operating system.

The Mac releases of *Assassin's Creed II* and *Brotherhood* are 32-bit Intel apps.
macOS has not run those since Catalina (10.15, 2019), and Apple silicon Macs never
could. This project makes them run again: natively, with a Metal renderer and a few
improvements.

> This project is not affiliated with, endorsed by or connected to Ubisoft.
> *Assassin's Creed* and *Prince of Persia* are trademarks of Ubisoft Entertainment.
> **No game files are in this repository**: you need your own, legally obtained copy
> of each game.

## Why "Scimitar"

Ubisoft Montreal wrote the engine for *Assassin's Creed* (2007) under the name
Scimitar; *Prince of Persia* (2008) used it too. From *Assassin's Creed II* on it has
been called Anvil (AnvilNext and Ubisoft Anvil in later generations). Inside the
games, though, the old name stayed: the Mac executables of AC2 and Brotherhood are
called `scimitar_sf`, and their code lives in the C++ namespace `scimitar`. That is
the name the recompiler sees in every symbol, so the project took it. The games
here are all on the first generation of the engine, from Scimitar to Anvil as used
by Revelations ([docs/ANVIL_FAMILY.md](docs/ANVIL_FAMILY.md)).

## Why macOS and iOS

These games still run on the other platforms they were released for: the Windows
versions run on current Windows PCs, and AC2 and Brotherhood were remastered for
newer consoles in *The Ezio Collection*. The Mac versions are the exception. They
are still sold on Steam, but they do not run on any Mac made today. A port is the
only way to play them on a current Mac.

Once a game runs natively on arm64 with Metal, iPhone and iPad come almost for
free: they have the same CPU architecture and the same graphics API, so the same
translated game builds for iOS with only a different window and input layer around
it.

## Game status and compatibility

| Game | Executable | Platform | Status |
|---|---|---|---|
| *Assassin's Creed II* | Mac 1.0.1 | macOS | **Playable.** Intro videos, menus, the story from the start, Florence, saves, keyboard and mouse, game pads. |
| *Assassin's Creed II* | Mac 1.0.1 | iPhone, iPad | **Playable with a game pad or keyboard and mouse.** Same build as the Mac's, in a UIKit shell, at the device's native resolution. |
| *Assassin's Creed Brotherhood* | Mac 1.0.0 | macOS | **Playable.** Menus, Story Mode from the start to the arrival in Rome (Monteriggioni, the siege), saves, keyboard and mouse, game pads. Known: occasional stutter at camera cuts in cutscenes. Multiplayer is not supported. |
| *Assassin's Creed Brotherhood* | Mac 1.0.0 | iPhone, iPad | **Playable with a game pad or keyboard and mouse.** The story from the start to the arrival in Rome, as on the Mac (played on an iPhone 17). |
| *Assassin's Creed* (2007) | Windows | macOS | The opening in the Abstergo lab, the Animus menus and the Animus tutorial, at about 50 fps at 2560x1440. Later parts are untested. ([docs/AC1_WINDOWS.md](docs/AC1_WINDOWS.md)) |
| *Assassin's Creed Revelations* | Windows | macOS | Menus, voiced videos, gameplay on Animus Island. Known issues in [docs/ACR_WINDOWS.md](docs/ACR_WINDOWS.md). |
| *Prince of Persia* (2008) | Windows | macOS | From the title screen to the first canyon's gameplay, at 110-120 fps at 2560x1440. Later parts are untested. ([docs/POP_WINDOWS.md](docs/POP_WINDOWS.md)) |

"Playable" means played through those parts by hand and in scripted runs, not
finished end to end. Online features (Uplay rewards, multiplayer, Ubisoft accounts)
depended on services that no longer exist; the port answers the games' online layer
locally, so they start and save offline.

**Controls on iPhone and iPad:** touch only stands in for mouse clicks (a finger
moves the menus' cursor and clicks), so the games are only playable with a game pad
or a keyboard and mouse. A tap in the top left corner shows the statistics overlay.

## Tested hardware

- MacBook Pro 16-inch (2021), Apple M1 Pro, 16 GB, macOS 27.2, Xcode 27.1:
  its own Retina display and an external 2560x1440 display.
- iPhone 17 and iPad Air 11-inch (M3).
- Controllers: an Xbox wireless controller, a DualSense (PlayStation 5) controller,
  and a GameSir USB-C game pad that plugs into the iPhone; keyboard and mouse.

Other Apple silicon Macs and recent iPhones and iPads should work but have not been
tried. Intel Macs are not supported.

## Improvements over the retail games

- **Runs natively on Apple silicon** (arm64), on current macOS, iPhone and iPad.
- **Metal renderer**: the games' OpenGL calls and ARB shader programs are translated
  to Metal, with a shader cache and a startup precompile so that scenes do not
  stutter the first time they appear.
- **Any screen shape**: the 3D view fills 16:10, ultrawide and iPad screens instead of
  sitting in a 16:9 box; the HUD moves to the screen's edges; videos keep 16:9 with
  black bars. The original 16:9 framing remains an option.
- **Graphics past the original maximums**: draw distance up to 6x, character detail,
  environment and shadow distances, 4096x4096 shadow maps and up to 16x
  anisotropic filtering, set in the launcher or changed live in game (F4).
- **Native resolutions**, Retina included, and macOS's own full screen (Cmd-Return
  switches to a resizable window).
- **Game pads**: Xbox, PlayStation and other MFi controllers, with the matching
  button prompts in the HUD and in Brotherhood's menus.
- **Languages**: text and voices chosen separately from every installed language;
  Brotherhood's Russian text, which its language list leaves out, is offered too.
- **A launcher** before the game starts: game location, display, graphics, languages,
  button prompts, skipping the intro videos.
- **Offline**: the Ubisoft online layer (Orbit/Uplay) is replaced by a local one;
  saves stay on the device.
- **Faster hot paths**: a few math routines of the render thread run as native code
  that computes the same results.

AC2 in Florence, at the game's own highest settings (left) and with the port's
settings at their highest (right): more detail on the buildings, plants on the
balconies, shadows farther away and sharper textures at an angle. The extra settings
cost frame rate; each can be set lower.

<table><tr>
<td><img src="docs/images/ac2-florence-original-max.webp" alt="AC2 in Florence at the game's own highest settings"></td>
<td><img src="docs/images/ac2-florence-recomp-max.webp" alt="AC2 in Florence with the port's settings at their highest"></td>
</tr></table>

## How this project came about

This project is 100% vibe-coded: every line of code and documentation was written by
[Claude Code](https://claude.com/claude-code), in the hands of a software engineer and
tech enthusiast who chose the direction, tested the games and judged the results.

## Why it was possible

- **Unstripped retail Mac executables.** The Mac releases of AC2 (1.0.1) and
  Brotherhood shipped with their full symbol tables: about 308,000 symbols in AC2
  and 407,000 in Brotherhood, the C++ name and parameter types of every function.
  They give the recompiler exact function boundaries, and they let the port find and
  replace engine functions by name (the window and input layer, the viewport, the
  HUD, the graphics options) instead of by guesswork. This was the key. Steam's
  current AC2 executable (1.0.0) is mostly stripped, which is why the port needs
  1.0.1 (see [Getting the games](#getting-the-games)).
- **A narrow boundary to the operating system.** The games reach macOS through about
  600 imported functions (libSystem, Core Foundation, OpenGL, Core Audio, IOKit HID,
  Cocoa) and a handful of bundled libraries (Bink, Orbit). Each can be
  reimplemented natively, and the translated game never notices.
- **A predictable compiler.** Apple's GCC 4.x built the games with frame pointers,
  mostly SSE floating point and a fixed load address, so the machine code
  translates cleanly to C++ and keeps 32-bit pointers in a 4 GB guest address space.
- **OpenGL with ARB shader programs**, a small, documented shader language that
  translates mechanically to Metal's.
- **Differential testing.** Translated functions can be run side by side with the
  original x86 code in the Unicorn emulator and their results compared.

The Windows ports (AC1, Revelations, Prince of Persia) came later, from stripped
Windows executables: the translator finds their functions by analysing the code,
and a Win32 and Direct3D 9 layer on Metal stands in for Windows.

## Getting the games

You need your own, legally obtained copies. The Mac games come from Steam:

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
- **Assassin's Creed** (Windows port): Steam's *Director's Cut Edition* works. The
  Mac Steam client will not install it, but its console downloads the Windows
  depots: enter `download_depot 15100 15101` through `download_depot 15100 15104`
  (the executable and the forge archives, about 6 GB) and one voice pack
  (`15105` English, `15106` French, `15107` German, `15108` Italian, `15109`
  Spanish). Each lands in its own `depot_151xx` folder under Steam's
  `steamapps/content/app_15100/`; copy their contents into one folder (no file
  appears in two depots) and pass its `AssassinsCreed_Dx9.exe` as `AC1_EXE`.

[docs/MAC_RELEASES.md](docs/MAC_RELEASES.md) has the details. The Windows ports use the
Windows releases' executables: Assassin's Creed from Ubisoft Connect or Steam, Revelations from
Steam, and Prince of Persia from its Mac (Cider) release, which carries the Windows
executable.

## Building

### Requirements

- A Mac with Apple silicon and a recent macOS.
- Xcode, with its command-line tools (tested with Xcode 27.1). The launcher is
  SwiftUI, and the iOS build needs the iOS SDK.
- [Homebrew](https://brew.sh) packages:

  | Package | Needed for |
  |---|---|
  | `cmake` (3.20 or later) | building |
  | `zydis` | the x86 decoder the translator is built on |
  | `ffmpeg` | the Bink videos (optional: without it the games play without videos) |
  | `unicorn`, `pkgconf` | the tests that run the original x86 code (optional) |
  | `lzo` | regenerating the LZO test vectors (optional) |
  | `mingw-w64` | the translation benchmark (optional) |

  ```bash
  brew install cmake zydis ffmpeg unicorn pkgconf
  ```

- Disk space: the translated code of each game is about 1-2 GB of C++ in the build
  folder (about 4 GB for both Mac games, objects included).

### The tools and tests (no game needed)

```bash
git clone <this repository> scimitar-recomp
cd scimitar-recomp
cmake -S . -B build
cmake --build build -j 10
ctest --test-dir build --output-on-failure
```

Tests that need a game skip themselves when it is not found.

### The Mac ports

`SCIMITAR_FULL_IMAGE` translates and compiles every function of each game found. The
game locations are CMake variables (by default the author's layout, beside the
repository); pass your own:

```bash
cmake -S . -B build -DSCIMITAR_FULL_IMAGE=ON \
      -DAC2_APP="/path/to/Assassin's Creed 2.app" \
      -DACB_APP="/path/to/Assassin's Creed Brotherhood.app"
cmake --build build -j 10
```

A first build takes a while: translating and compiling one game is roughly 10-20
minutes on an M1 Pro (`-j 10`). It makes `build/ac2` and `build/acb`, and the apps
`build/AC2.app` and `build/ACB.app`. Use `-j` with your core count: without it the
Makefile build runs one job at a time.

`SCIMITAR_GAMES` picks which ports to build (`ac2;acb` by default). Only one game,
for example AC2:

```bash
cmake -S . -B build -DSCIMITAR_FULL_IMAGE=ON -DSCIMITAR_GAMES=ac2 \
      -DAC2_APP="/path/to/Assassin's Creed 2.app"
cmake --build build --target ac2 -j 10
open build/AC2.app
```

For Brotherhood alone: `-DSCIMITAR_GAMES=acb -DACB_APP=...`, `--target acb`,
`build/ACB.app`.

### The Windows ports

Add them to `SCIMITAR_GAMES` and name their executables:

```bash
cmake -S . -B build -DSCIMITAR_FULL_IMAGE=ON -DSCIMITAR_GAMES="ac1;acr;pop" \
      -DAC1_EXE="/path/to/Assassin's Creed/AssassinsCreed_Dx9.exe" \
      -DACR_EXE="/path/to/Assassin's Creed Revelations/ACRSP.exe" \
      -DPOP_EXE="/path/to/Prince of Persia/Prince of Persia.exe"
cmake --build build -j 10
```

The game folders around the executables must hold the games' data, as installed.
Only one game, for example Revelations:

```bash
cmake -S . -B build -DSCIMITAR_FULL_IMAGE=ON -DSCIMITAR_GAMES=acr \
      -DACR_EXE="/path/to/Assassin's Creed Revelations/ACRSP.exe"
cmake --build build --target acr -j 10
open build/ACR.app
```

AC1 and Prince of Persia work the same way: `ac1` with `AC1_EXE` makes `AC1.app`,
`pop` with `POP_EXE` makes `PoP.app`. All the ports can share one build folder: list
them all in `SCIMITAR_GAMES`.

### iPhone and iPad

The iOS build needs an Apple account in Xcode to sign the app for your device, an
FFmpeg built for iOS (`tools/build_ffmpeg_ios.sh`) and the game's data copied into
the app's container. The games fit in iOS's normal memory limit, so the app needs no
paid-only entitlements, and a free account's personal team should be enough (its
profiles expire after 7 days, then the app must be signed again). That is untested:
the ports were tested with a paid account.

The translator runs on the Mac, so build the Mac port of the game first (above): the
iOS build compiles its translated code from `build/gen/full`. One game per iOS build
folder. You need a provisioning profile for the app's bundle ID
(`local.scimitar.ac2` or `local.scimitar.acb`, or one of your own with
`-DAC2_BUNDLE_ID`/`-DACB_BUNDLE_ID`), your signing identity, team ID and the device's
UDID (`xcrun devicectl list devices`); how to get a profile is in
[games/ac2/ios/README.md](games/ac2/ios/README.md).

FFmpeg for the videos, once (optional: without it the games skip their videos):

```bash
tools/build_ffmpeg_ios.sh iphoneos
```

AC2:

```bash
cmake -S . -B build-ios -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos \
      -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 -DCMAKE_BUILD_TYPE=Release \
      -DAC2_SIGN_IDENTITY="Apple Development: <you>" -DAC2_TEAM_ID=<team> \
      -DAC2_PROFILE=/path/to/profile.mobileprovision \
      -DAC2_ICON_SOURCE="/path/to/Assassin's Creed 2.app/Contents/Resources/AC2.icns"
cmake --build build-ios --target ac2 -j 10
xcrun devicectl device install app --device <udid> build-ios/ac2.app
xcrun devicectl device copy to --device <udid> --domain-type appDataContainer \
      --domain-identifier local.scimitar.ac2 --source "/path/to/Assassin's Creed 2.app" \
      --destination "Documents/Assassin's Creed 2.app"
```

Brotherhood: the same with `-DSCIMITAR_IOS_GAME=acb` in a folder of its own (the
signing options keep their `AC2_` names):

```bash
cmake -S . -B build-ios-acb -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos \
      -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 -DCMAKE_BUILD_TYPE=Release \
      -DSCIMITAR_IOS_GAME=acb \
      -DAC2_SIGN_IDENTITY="Apple Development: <you>" -DAC2_TEAM_ID=<team> \
      -DAC2_PROFILE=/path/to/profile.mobileprovision \
      -DACB_ICON_SOURCE="/path/to/Assassin's Creed Brotherhood.app/Contents/Resources/ACB.icns"
cmake --build build-ios-acb --target acb -j 10
xcrun devicectl device install app --device <udid> build-ios-acb/acb.app
xcrun devicectl device copy to --device <udid> --domain-type appDataContainer \
      --domain-identifier local.scimitar.acb --source "/path/to/Assassin's Creed Brotherhood.app" \
      --destination "Documents/Assassin's Creed Brotherhood.app"
```

The game copies are large (about 8.7 GB for AC2, 10 GB for Brotherhood); a repeated
copy skips unchanged files. The Simulator, the memory options and the rest are in
[games/ac2/ios/README.md](games/ac2/ios/README.md).

## Playing

Open `build/AC2.app` (or any other port's app). It shows the launcher first: where the
game is, full screen or window, screen shape, graphics, languages, button prompts,
skipping the intro videos
([games/common/launcher/README.md](games/common/launcher/README.md)). Copy the app
anywhere, such as `/Applications`; it points to the installed game.

| Key | Action |
|---|---|
| Cmd-Return | full screen or window |
| F4 | graphics menu (arrow keys choose and change) |
| F6 | frame rate, CPU and memory |
| Cmd-Q | quit |

The Mac games' saves are in `~/Library/Application Support/scimitar-recomp/`, one
folder per game. The plain executables (`build/ac2 [game.app]`) skip the launcher;
their switches for testing and tracing are in [docs/PLAN.md](docs/PLAN.md),
[games/ac2/README.md](games/ac2/README.md), [docs/METAL.md](docs/METAL.md) and the
launcher's README, and AC2's
own developer options in [docs/AC2_DEV_OPTIONS.md](docs/AC2_DEV_OPTIONS.md).

## How it works

- **Recompiler** (`recomp/`): translates each x86 function to a C++ function.
  Function boundaries come from the unstripped symbol table and `eh_frame` (Mac),
  or from the PE's code analysis (Windows).
- **Runtime** (`runtime/`): the game's 4 GB address space lives in one reserved
  host block; guest pointers stay 32-bit. Registers live in a `Context`; the x86
  stack lives in guest memory.
- **Platform layer** (`platform/`): native replacements for the ~600 imported
  functions of the Mac games (libSystem, CoreFoundation, OpenGL, IOKit HID,
  CoreAudio, Bink…) and a Win32/Direct3D 9 layer for the Windows ones
  (`platform/win32`), plus overrides for game functions we choose to reimplement.
  Rendering goes through Metal (`platform/src/metal`).
- **Bink** videos through FFmpeg's decoder; the game's own copies of LZO and zlib are
  recompiled with it.
- **Testing**: every translated function can be compared against the original
  x86 code running in the Unicorn CPU emulator.

## Layout

| Path | Contents |
|---|---|
| `recomp/` | x86 → C++ translator, Mach-O and PE readers, call-closure analysis ([recomp/README.md](recomp/README.md)) |
| `runtime/` | guest memory, CPU context, x87, call and unwind support |
| `platform/` | the Mac games' imports, Metal renderer, local Orbit replacement ([platform/README.md](platform/README.md)); `platform/win32`: the Windows layer and Direct3D 9 on Metal; `platform/vita`: PS Vita experiments |
| `games/common/` | what every port shares: Mac and iOS shells, launcher, overrides, graphics menu |
| `games/ac2`, `games/acb` | the Mac ports' game-specific code; `games/ac2/ios`: the iOS build |
| `games/ac1`, `games/acr`, `games/pop` | the Windows ports' game-specific code |
| `fixtures/` | the LZO test fixtures ([docs/FIXTURES.md](docs/FIXTURES.md)) |
| `tests/` | translator, runtime, renderer and game tests; those needing a game skip without it |
| `tools/` | fixture extraction, FFmpeg for iOS, GL enum generation, helpers |
| `docs/` | design notes and per-game reports |

## Documentation

- [docs/PLAN.md](docs/PLAN.md): phases, decisions, run-time switches
- [docs/METAL.md](docs/METAL.md): the Metal renderer and shader cache
- [docs/MAC_RELEASES.md](docs/MAC_RELEASES.md): Mac builds on Steam, the bundled Ubisoft apps
- [docs/PC_DATA.md](docs/PC_DATA.md): AC2 on the Windows release's data
- [docs/ANVIL_FAMILY.md](docs/ANVIL_FAMILY.md): other games on the engine
- [docs/NEW_PLATFORMS.md](docs/NEW_PLATFORMS.md): PS Vita, Android, browser, tvOS assessments
- [docs/AC1_WINDOWS.md](docs/AC1_WINDOWS.md), [docs/ACR_WINDOWS.md](docs/ACR_WINDOWS.md), [docs/POP_WINDOWS.md](docs/POP_WINDOWS.md): the Windows ports

## Contributing

Pull requests are welcome: fixes, more of the games tested, performance, other
devices, new ports. A few rules keep the repository publishable:

- Never commit game files: executables, `.forge`/`.pck`/`.bik` data, or dumps of the
  games' code, text or art. Generated code stays in the build folder.
- Tests must run without the games (fixtures and synthetic data only); tests that
  need a game must skip without it.
- Nothing personal or machine-specific: no home paths, device IDs or signing
  identities.

[CLAUDE.md](CLAUDE.md) has the working rules, also for contributors who use Claude
Code.

## About reconstructing the engine

Because the Mac executables keep their symbols, reconstructing readable source code
of the Scimitar engine of the Brotherhood era is possible in principle. The names say
what each of the more than 200,000 functions is and what it takes. They do not give
class layouts, local variables or comments. Each function would still have to be
decompiled, typed, named and tested against the original: years of reverse
engineering. The recompiler's output already runs, but it is machine-generated C++,
not readable source.

Such a reconstruction would also be derived from Ubisoft's code, so it could not be
published under this project's license. The author does not plan to work on it.

## License

GNU General Public License, version 2 or later ([LICENSE](LICENSE)). The games are not
covered: they remain Ubisoft's, and you need your own copies.
