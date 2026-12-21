# Dynasty Warriors: Gundam 3 recomp: handover notes

Short name: **DWG3** (switches `DWG3_*`, `dwg3.ini`, `dwg3.log`, `DWG3Recomp.exe`,
`DWG3Launcher.exe`, `DWG3Setup.exe`, `GAME_DWG3` in `runtime/src/game.h`).

## Where it came from

Copied from the Fracture recomp (0.0.6): runtime, launcher, Setup, tools, Xenia and
XenonRecomp patches (with the fallthrough fix), CI. Fracture's names were renamed to DWG3.
The other games' hooks stay in the runtime behind their `GAME_*` macros, which are all 0
here (`GAME_DWG3` is 1). Fracture's cheats and pause-menu fix were left out.
Added Lost Planet 2's `foreach(_lang C CXX)` optimisation guard to `CMakeLists.txt`.

## Status

- [x] Phase 1: repo set up, CI.
- [ ] Phase 2: extract the disc, unpack `default.xex`, note the title ID and imports.
- [ ] Phase 3: helpers, jump tables, recompile (config/DWG3_config.toml is a placeholder).
- [ ] Phase 4-7: runtime bring-up, graphics/audio/input, polish, release.

## Still to replace once the disc is read

- Title ID: `tools/prepare_game.py` (EXPECTED_TITLE_ID), the save folder in
  `launcher/launcher.cpp` and `runtime/src/main.cpp` (still Fracture's `4C4107D4`).
- `launcher/game.ico`: a placeholder until the user supplies their icon.
- Launcher / F1 theme (`launcher/theme.h`, the F1 menu in `runtime/src/gpu/xenia_bridge.cpp`):
  still Fracture's look, to be redone in the game's own style.
