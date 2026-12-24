<p align="center"><img src="docs/banner.jpg" alt="Dynasty Warriors Gundam 3 Recompiled, native PC port" width="100%"></p>

<h1 align="center">Dynasty Warriors Gundam 3 Recompiled</h1>

<p align="center">A native Windows port of <b>Dynasty Warriors: Gundam 3</b> (Xbox 360), built from your own disc.</p>

<p align="center">
  <a href="https://github.com/zonehammer/DWGundam3-Recomp/releases/latest"><img src="https://img.shields.io/github/v/release/zonehammer/DWGundam3-Recomp?label=release&color=d62830" alt="Latest release"></a>
  <a href="https://github.com/zonehammer/DWGundam3-Recomp/actions/workflows/windows.yml"><img src="https://img.shields.io/github/actions/workflow/status/zonehammer/DWGundam3-Recomp/windows.yml?branch=main&label=build" alt="Build status"></a>
  <img src="https://img.shields.io/badge/Windows-10%20%7C%2011-1d4fb8" alt="Windows 10 and 11">
  <a href="LICENSE"><img src="https://img.shields.io/badge/licence-MIT-e8b030" alt="MIT licence"></a>
</p>

<p align="center">
  <a href="https://github.com/zonehammer/DWGundam3-Recomp/releases/latest"><b>Download</b></a> ·
  <a href="#screenshots">Screenshots</a> ·
  <a href="#features">Features</a> ·
  <a href="#installing-windows-1011-64-bit">Installing</a> ·
  <a href="https://github.com/zonehammer/DWGundam3-Recomp/issues">Report a problem</a>
</p>

> [!IMPORTANT]
> **This repository contains no game data.** You need your own copy of Dynasty Warriors: Gundam 3
> for Xbox 360. Setup extracts your disc and builds the game on your PC.

## Screenshots

**Gameplay**

| | |
|:---:|:---:|
| <img src="docs/screenshots/sp-attack.jpg" alt="An SP attack"> | <img src="docs/screenshots/sword.jpg" alt="A beam saber attack in a corridor"> |
| <img src="docs/screenshots/barricade.jpg" alt="In front of a beam barricade"> | <img src="docs/screenshots/mission.jpg" alt="The start of a mission"> |

**Launcher**

| | |
|:---:|:---:|
| <img src="docs/screenshots/launcher-general.png" alt="Launcher, General page"> | <img src="docs/screenshots/launcher-graphics.png" alt="Launcher, Graphics page"> |
| <img src="docs/screenshots/launcher-display.png" alt="Launcher, Display page"> | <img src="docs/screenshots/launcher-performance.png" alt="Launcher, Performance page"> |

**In the game: the F1 menu**

| | |
|:---:|:---:|
| <img src="docs/screenshots/f1-graphics.jpg" alt="F1 menu, Graphics page, over a mission"> | <img src="docs/screenshots/f1-display.jpg" alt="F1 menu, Display page, over a mission"> |
| <img src="docs/screenshots/f1-controls.jpg" alt="F1 menu, Controls page, over a mission"> | <img src="docs/screenshots/f1-cheats.jpg" alt="F1 menu, Cheats page, over a mission"> |

## Features

| | |
|---|---|
| **Frame rate** | 60 (the game's own), 40 or 30, in missions and menus, always at the right game speed |
| **Resolution** | 720p, 1440p or 4K |
| **Field of view** | 50 to 110 degrees, changes straight away |
| **HD map** | Every mission's map redrawn in high resolution, and its icons sharper at 1440p and 4K |
| **Picture** | FXAA and SMAA, AMD FSR and CAS, NVIDIA NIS, 16x texture filtering, brightness, contrast, gamma, colour and screen filters |
| **Split screen** | Two players on one PC with two controllers, in the game's own split screen |
| **Voices** | English or Japanese, switched straight away from the launcher or the F1 menu |
| **Controls** | Controllers with adjustable stick dead zones, or keyboard and mouse with your own key bindings |
| **Button prompts** | Xbox, PlayStation or keyboard / mouse, picked automatically or by you |
| **Launcher and F1 menu** | In the game's own style; both work with a controller (Back + Start opens the F1 menu) |
| **Menu colours** | Seven looks: Gundam, Earth Federation, Zeon, Red Comet, Titans, Celestial Being and Newtype |
| **Cheats** | God mode, infinite SP and infinite boost, each switched separately for player 1 and player 2; off by default |
| **Saves** | Backed up when you start the game; import them from Xenia or another PC |
| **Languages** | English, German, French, Spanish and Italian |

## Status

**Playable, and still early.** It starts, plays its movies, loads and saves, and missions run at the
right speed. Nobody has played it from start to finish yet, so please
[report](https://github.com/zonehammer/DWGundam3-Recomp/issues) what you find.

Split screen works, but has only had a short test. Not tested yet: big battles at 30 / 40 FPS, and handheld PCs. There is no online play,
and no frame rate above 60.

### What's new in 0.2.1

- **Fixed the build failing on PCs with the official LLVM Clang and Visual Studio** ("Unknown platform" in
  setup.log): it now uses llvm-mingw there, and downloads it if needed. The game itself is the same as 0.2.0.

### What's new in 0.2.0

- **Split screen:** two players with two controllers. Turn on **Split screen** (Controls); player 2 presses
  Start in the mission menu to join.
- **Voices:** English or Japanese, from the launcher or the F1 menu (General). It stays in step with the
  game's own Audio Language option.
- **Menu colours:** seven looks for the launcher and the F1 menu (General).
- **Cheats for each player:** god mode, infinite SP and the new infinite boost, with separate switches for
  players 1 and 2.
- **Stick dead zones:** one for each stick (Controls).

### What's new in 0.1.1

- **Fixed a crash in missions at 30 or 40 FPS** (it could also happen at 60 after a slow frame): the
  game now waits for its animation thread before it runs a second step in one frame.
- **HD map:** the mission map had jagged edges at any resolution. All 17 missions' maps are now redrawn
  smoothly as they load, in the corner of the screen and on the Briefing screen, and the icons on them
  are sharper at 1440p and 4K. On by default; **HD map** in the launcher and the F1 menu (Display) turns it off.

## Installing (Windows 10/11, 64-bit)

You need your own Dynasty Warriors: Gundam 3 disc image, or the folder of an already extracted disc, and about 6 GB of free space.

1. Download **DWG3Setup.exe** from the
   [latest release](https://github.com/zonehammer/DWGundam3-Recomp/releases/latest).
2. Run it, choose your disc image (or extracted folder) and a folder to install to, and press
   **Install**. It downloads the build tools it needs (Git, CMake, Ninja, Clang, Python),
   gets this source code, extracts your disc and builds the game on your PC. The first build
   takes a while (10-30 minutes).
3. Start **Dynasty Warriors Gundam 3 Recompiled** from the desktop shortcut: the launcher has the settings,
   then press **Play**. In game, F1 (or Back + Start on a controller) opens the settings overlay.

The launcher's **Check for updates** / **Update now** gets and builds new releases; your
saves and settings stay.

## Building by hand

1. Install [Python 3](https://www.python.org/downloads/) (tick "Add python.exe to PATH"),
   [Git for Windows](https://git-scm.com), CMake and Ninja (`pip install cmake ninja`) and
   the latest **llvm-mingw** release (`llvm-mingw-<date>-ucrt-x86_64.zip` from
   [github.com/mstorsjo/llvm-mingw/releases](https://github.com/mstorsjo/llvm-mingw/releases)),
   unzipped with its `bin` folder on your `PATH`.
2. Build:

   ```bat
   git clone --recursive https://github.com/zonehammer/DWGundam3-Recomp.git
   cd DWGundam3-Recomp
   python tools\build.py --iso "D:\path\to\DWGundam3.iso"
   ```

   This extracts the disc into `game\extracted`, recompiles `default.xex` into
   `generated\ppc` and builds everything.
3. Run `build\runtime\DWG3Launcher.exe` (settings, then Play) or
   `build\runtime\DWG3Recomp.exe`. Problems: include `dwg3.log` (next to the exe).

## How it works

The game is made native by **static recompilation**: its PowerPC code is translated to C++ and compiled
for x64, then run on a small runtime that plays the part of the console.

1. `tools/prepare_game.py` extracts the disc into `game/extracted/`.
2. A patched XenonRecomp translates `default.xex` into C++ files in `generated/ppc/`,
   guided by `config/DWG3_config.toml` and `config/DWG3_switch_tables.toml`
   (`tools/fix_switch_bounds.py` sizes functions whose jump tables run past the
   analyser's estimate).
3. `runtime/` provides what the console did: guest memory, threads and synchronisation,
   files, input, achievements and the kernel/XAM functions.
4. The GPU commands the game submits run through Xenia's command processor and shader
   translator; XMA audio is decoded by Xenia's decoder and played with XAudio2.

## Credits

- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) (hedge-dev): the recompiler.
- [Xenia Canary](https://github.com/xenia-canary/xenia-canary): the resolve readback /
  downscale and the reference for host occlusion queries.
- [FNC Reborn](https://github.com/whompay/FNCReborn): fixes carried over from Fight Night
  (vector multiply-add rounding, EDRAM ranges).
- [Xenia](https://github.com/xenia-project/xenia): GPU and audio emulation, and the
  reference for the console's behaviour.
- [SDL2](https://www.libsdl.org/), [Dear ImGui](https://github.com/ocornut/imgui),
  [FFmpeg](https://ffmpeg.org/), [NVIDIA Image Scaling](https://github.com/NVIDIAGameWorks/NVIDIAImageScaling).

It is built on the runtime, launcher and tools of the earlier recomps:
[Lost Planet 2](https://github.com/zonehammer/LostPlanet2-Recomp),
[Stranglehold](https://github.com/zonehammer/Stranglehold-recomp),
[Fracture](https://github.com/zonehammer/Fracture-recomp),
[Dark Sector](https://github.com/zonehammer/darksector-recomp),
[Fight Night Champion](https://github.com/zonehammer/fightnight-recomp),
[Conan](https://github.com/zonehammer/conan-recomp) and
[WET](https://github.com/zonehammer/wet-recomp).

## Legal

Dynasty Warriors Gundam 3 Recompiled's own code is released under the [MIT licence](LICENSE); the third-party
projects keep their own licences. This project contains no game code or assets (the icon, launcher
background, banner and splash picture are AI-generated, not taken from the game; the screenshots show
the game running) and is
intended for people who own a legitimate copy of Dynasty Warriors: Gundam 3. It is not affiliated
with or endorsed by Koei Tecmo, Omega Force, Bandai Namco or Sotsu/Sunrise.
Dynasty Warriors and Gundam are trademarks of their respective owners.
