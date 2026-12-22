# Dynasty Warriors Gundam 3 Recompiled

A work-in-progress native Windows port of **Dynasty Warriors: Gundam 3** (Xbox 360, 2010,
Omega Force / Koei / Namco Bandai) made by **static recompilation**: the game's PowerPC code
is translated to C++ and compiled for x64, then run on a small runtime that plays the part
of the console. Graphics and audio use [Xenia](https://github.com/xenia-project/xenia)'s
GPU and audio emulation; the recompiler is [XenonRecomp](https://github.com/hedge-dev/XenonRecomp).

It is built on the runtime, launcher and tools of
[WET Recompiled](https://github.com/zonehammer/wet-recomp),
[Conan Recompiled](https://github.com/zonehammer/conan-recomp),
[Fight Night Champion Recompiled](https://github.com/zonehammer/fightnight-recomp),
[Dark Sector Recompiled](https://github.com/zonehammer/darksector-recomp),
[Fracture Recompiled](https://github.com/zonehammer/Fracture-recomp) and
the Lost Planet 2 recomp.

**This repository contains no game data.** You need your own copy of Dynasty Warriors:
Gundam 3. The build extracts your disc and generates the C++ on your machine; nothing
derived from the game is ever committed.

## Status

**0.1.0, the first release: playable.** It starts, plays its movies, loads and saves, and
missions run at the right speed. It is still early: nobody has played it from start to
finish yet, so please [report](https://github.com/zonehammer/DWGundam3-Recomp/issues) what you find.

- **Frame rate:** 60 (the game's own), 40 or 30, in missions and menus, always at the right
  game speed. If a mission drops below 60 the game keeps its speed instead of going into slow motion.
- **Picture:** 720p, 1440p or 4K, field of view 50-110 degrees, FXAA / SMAA, AMD FSR / CAS and
  NVIDIA NIS, 16x texture filtering, brightness, contrast, gamma, colour and screen filters.
- **Controls:** controllers, or keyboard and mouse with your own key bindings. Button prompts
  can show Xbox, PlayStation or keyboard / mouse icons.
- **Launcher and F1 menu** in the game's own style; the F1 menu works with a controller (Back + Start).
- **Cheats:** god mode and infinite SP, off by default.
- **Saves:** backed up at every start; import them from Xenia or another PC in the launcher.

Not in yet, or not tested: online play (there are no servers), frame rates above 60, big
battles at 30 / 40 FPS, split screen, and handheld PCs.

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

## Legal

Dynasty Warriors Gundam 3 Recompiled's own code is released under the [MIT licence](LICENSE); the third-party
projects keep their own licences. This project contains no game code or assets (the icon, launcher
background and splash picture are AI-generated, not taken from the game) and is
intended for people who own a legitimate copy of Dynasty Warriors: Gundam 3. It is not affiliated
with or endorsed by Koei Tecmo, Omega Force, Bandai Namco or Sotsu/Sunrise.
Dynasty Warriors and Gundam are trademarks of their respective owners.
