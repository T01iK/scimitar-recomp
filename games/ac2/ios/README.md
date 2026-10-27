# AC2 on iOS (iPhone, iPad)

The same port as on the Mac: the translated game, the platform layer and the
Metal backend, built for iOS, with a UIKit shell (`games/ac2/shell_ios.mm`) in
place of the AppKit one. What the two shells share (game pads, scripted input,
mouse state, frame bookkeeping, the F6 statistics) is in
`games/ac2/shell_common.mm`.

What differs from the Mac:

- **Metal only.** There is no desktop OpenGL; `platform/src/opengl_metal.cpp`
  sends every GL import to the backend. The backend uses its own GL enum header
  (`platform/src/metal/gl_enums.h`, from `tools/gen_gl_enums.sh`).
- **Threads.** UIKit owns the main thread, so the game's `main` (`ac2_main` in
  `main.cpp`) runs on a thread of its own, with a 64 MB stack. Its event pump
  takes the input UIKit queued.
- **Input.** Game pads through the GameController framework, as on the Mac; a
  hardware keyboard (UIKey presses, as Mac key codes); a mouse or trackpad on
  iPad (GCMouse, pointer locked). No touch controls yet.
- **Audio.** No CoreAudio HAL: Wwise's device questions get a fixed 48 kHz
  stereo device, and its output unit is RemoteIO (`platform/src/audio.cpp`).
- **Display.** The screen's pixels and refresh rate are the one display mode
  set the game sees (`set_host_display`); the picture is letterboxed to the
  mode's aspect. 120 Hz is allowed on iPhone (`CADisableMinimumFrameDurationOnPhone`).
- **Background.** The game is told it is inactive, its settings are written,
  and the render thread waits at a frame boundary until the app is in front.
- **Videos.** None yet: FFmpeg is not built for iOS, so the game skips them.

## The game's files

The Mac game as installed, `Assassin's Creed 2.app` (about 8.7 GB, the
executable included: the port loads its segments), goes into the app's
Documents folder: Finder, the device, Files tab, drag it onto AC2. `AC2_APP`
overrides the place.

## Build

The translator runs on the Mac, so build the Mac port first
(`SCIMITAR_FULL_IMAGE=ON`, see the top README); the iOS build compiles its
`build/gen/full` (or `-DSCIMITAR_GEN_DIR=...`).

Simulator:

```bash
cmake -S . -B build-ios-sim -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator \
      -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 -DCMAKE_BUILD_TYPE=Release
cmake --build build-ios-sim --target ac2 -j10
xcrun simctl install booted build-ios-sim/ac2.app
SIMCTL_CHILD_AC2_APP="$PWD/../steam_depot/33362_5/Assassin's Creed 2.app" \
    xcrun simctl launch --console-pty booted local.scimitar.ac2
```

The Simulator reads the Mac's copy of the game directly. Environment variables
(`SCIMITAR_KEYS`, `SCIMITAR_PAD`, `SCIMITAR_STATS`, ...) pass the same way, with
the `SIMCTL_CHILD_` prefix.

Device: `-DCMAKE_OSX_SYSROOT=iphoneos`, a development identity
(`-DAC2_SIGN_IDENTITY="Apple Development: ..."`), a provisioning profile for the
bundle ID with the two memory capabilities (`-DAC2_PROFILE=...`), and the
entitlements from `ac2.entitlements.in` with the team filled in
(`-DAC2_ENTITLEMENTS=...`). Both capabilities need a paid developer account:

- `com.apple.developer.kernel.extended-virtual-addressing`: the guest's 4 GB
  address space (`runtime/src/guest_memory.cpp`);
- `com.apple.developer.kernel.increased-memory-limit`: the game's heap and the
  backend's buffers.
