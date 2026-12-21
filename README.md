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
[Dark Sector Recompiled](https://github.com/zonehammer/darksector-recomp) and
[Fracture Recompiled](https://github.com/zonehammer/Fracture-recomp).

**This repository contains no game data.** You need your own copy of Dynasty Warriors:
Gundam 3. The build extracts your disc and generates the C++ on your machine; nothing
derived from the game is ever committed.

## Status

**Early work in progress (0.0.x): not playable yet.** The project has been set up from the
Fracture recomp's runtime; the game's code has not been recompiled yet. Follow the commits
for progress.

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
projects keep their own licences. This project contains no game code or assets and is
intended for people who own a legitimate copy of Dynasty Warriors: Gundam 3. It is not affiliated
with or endorsed by Koei Tecmo, Omega Force, Bandai Namco or Sotsu/Sunrise.
Dynasty Warriors and Gundam are trademarks of their respective owners.
