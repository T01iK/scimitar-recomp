# AC2 developer command-line options

The retail AC2 1.0.1 Mac executable still registers the engine's developer
command-line options: about 190 `scimitar::CommandLineCallback_*` handlers
(`ProgramOptions`). The port passes its own arguments through to the game, so they
are given to `build/ac2` directly:

```bash
build/ac2 -godmode -NoFogOfWar
build/ac2 "/path/to/Assassin's Creed 2.app" -godmode
```

Most handlers set one field of `scimitar::CommandLineOptions` (the object behind the
pointer at `0x278f950`), so whether an option does anything depends on whether
game code reads that field. The findings below come from static analysis
(handler size, the field each handler writes, the functions that read it). Except
where noted, none of these has been tried in play yet.

## Options with code behind them

| Option | Field | Read by | Likely effect |
|---|---|---|---|
| `-godmode` | `+0x1d1d` | `ac2::CSrvPlayerHealth` statechart | invincible player |
| `-NoFogOfWar` | `+0x207c` | `ac2::MapManager::MapManager` | map revealed |
| `-pausetimeofday` | `+0x203b` | `ac2::TimeOfDayManager` | time of day frozen |
| `-initialtimeofdaytransition`, `-pausetimeofdaytransition` | | time of day | |
| `-world 0x<ID> [...]` | `+0x370` (count), entries of 0x208 bytes | `LoadCommandLineWorld` (`0xfb660`) | loads up to 10 worlds through `EngineContext::LoadWorldAsync`, and turns the save system off (`System::SetUseSaveSystem(false)`) |
| `-worldarea <name>` | per world entry | `LoadCommandLineWorld` | area within the last `-world` |
| `-mapmenu` | `+0x2048` | `LoadCommandLineWorld` | goes down the command-line world path even without `-world` |
| `-E3`, `-E3onstage`, `-gamescom` | `+0x2075`, `+0x2077` | about 19 reads for `E3` | trade-show demo modes |
| `-fullscreen` | `+0x2073` | | |
| `-shadows`, `-postfx`, `-msaa`, `-lightmode`, `-fardist`, `-loadingrange`, `-layersDepthBias`, `-brightness` | | renderer | rendering parameters |
| `-skipmips`, `-skipmipscharacter`, `-skipmipsenvironment` | | textures | lower texture mips |
| `-language`, `-soundlanguage` | | localisation | text or audio language |
| `-nosound`, `-nobink` | | | no sound, no videos |
| `-sound*` (about 15: pools, budgets, streamer, thread priorities) | | Wwise setup | sound engine tuning |
| `-maxthread`, `-heartbeat`, `-quit`, `-autoprofile`, `-profilerout` | | | threads, heartbeat, automatic quit and profiling |
| `-memlog`, `-memvalidate`, `-meminfodump`, `-memall`, `-memdebugfreequeue*` | | memory manager | memory diagnostics |
| `-logfastloadobjects`, `-exportfastload`, `-exportchanges`, `-import` | | data tools | |
| `-orbit_*`, `-uplay_*` | | Orbit / Uplay | unused by the port (Orbit is replaced) |

Tried so far:
- `-mapmenu` alone: the normal title and main menu, no map menu.
- `-world Firenze`: the normal start. The world argument must be a **hex object
  ID**. `LoadCommandLineWorld` takes an entry only when it contains `0x` and
  converts it with `StringBuilder::StringToID`; names are ignored. The IDs of the
  World objects (Firenze, Venezia, Monteriggioni, ...) still have to be read from
  the `.forge` data; the readers in `tests/forge` are a starting point. With them,
  `-world` could jump straight into a city to test open-world loading.

## Stripped options

The handlers of these are empty (`push ebp; mov ebp, esp; leave; ret`), so they do
nothing in retail: `-flythrough`, `-startpos`, `-startlookat`, `-walkthroughloading`,
`-walkthroughGPU`, `-walkthroughGPUScreenShot`, `-infinitewalkthroughloadingworlds`,
`-loadondemand`, `-nodefrag`, `-nooverlappedregions`, `-testgroup`,
`-customphysmemalloc`, `-restoreoriginalwwisebehavior`.

About 60 others only set a flag (six instructions). Whether that flag is read
anywhere has been checked only for the ones in the table above.

## No debug console

`MacHandleKeyDown` passes keys to `scimitar::AddKeyDownToCommandQueue`, which is
an empty function in retail: the in-game console is compiled out.
