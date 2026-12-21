# Super Stardust Ultra VR on PC: the VR build

This repository is the emulator we use to play **Super Stardust Ultra VR** (PS4, CUSA05951, version
1.00) in VR on Windows. It is a shadPS4 emulator (the AstroQuest fork) with our VR changes for this
game on top.

**It contains no game files.** You need your own legal copy of the game.

## What is in this repository

- `shadps4-arm64-main/`: the emulator source. **Build from this folder.** The top level holds the
  upstream AstroQuest files (`tools/`, `quest-host/`, `pc-vr/`), which you don't need for this game.
- Our changes for Super Stardust are in:
  - `shadps4-arm64-main/src/core/vr/` (the VR tracker and headset handling)
  - `shadps4-arm64-main/src/core/known_title.cpp` (game-specific patches, marked `// stardust:`)
  - `shadps4-arm64-main/src/video_core/` (the sharpen and anisotropic filtering)
- Each change is a separate commit whose message starts with `stardust:`. `git log --oneline` lists them.

## What you need

- Windows 10 or 11, and a VR headset streamed through **Virtual Desktop** or **SteamVR**.
- Git, CMake, Ninja, and LLVM's `clang-cl` (LLVM for Windows).
- Your own copy of Super Stardust Ultra VR (CUSA05951, version 1.00), extracted to a folder that
  contains `eboot.bin`.

## 1. Clone and build

```
git clone https://github.com/eyork/superstardust-vr-astroquest.git
cd superstardust-vr-astroquest\shadps4-arm64-main
git submodule update --init --recursive
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
cmake --build build --parallel
```

Run these from the `shadps4-arm64-main` folder, with the LLVM `bin` folder on your PATH. The first
configure takes several minutes. The program is `build\shadps4.exe`. Copy it and the DLLs next to it
into a folder you keep for playing.

## 2. Play in VR

Start **Virtual Desktop** (or **SteamVR**) and put the headset on. Then, in a command prompt:

Virtual Desktop:

```
set SHADPS4_VR=1
set XR_RUNTIME_JSON=C:\Program Files\Virtual Desktop Streamer\OpenXR\virtualdesktop-openxr.json
"C:\path\to\shadps4.exe" "C:\path\to\CUSA05951\eboot.bin"
```

SteamVR:

```
set SHADPS4_VR=1
set XR_RUNTIME_JSON=C:\Program Files (x86)\Steam\steamapps\common\SteamVR\steamxr_win64.json
"C:\path\to\shadps4.exe" "C:\path\to\CUSA05951\eboot.bin"
```

The headset session should reach VISIBLE and FOCUSED within about 30 seconds. The window on your
monitor is only a preview.

## Settings

- **Eye size:** 2560x2880 per eye by default. For a larger size, set `SHADPS4_STARDUST_EYE=3400x3468`
  before starting. Larger sizes use more GPU memory.
- **Anisotropic filtering** on distant textures: 8x by default. `SHADPS4_STARDUST_ANISO=0` turns it off.
- **Sharpen:** 0.3 by default for this game. `SHADPS4_VR_SHARPEN` changes it.

## Known issues

- The picture is clear but not fully crisp. Virtual Desktop's streaming bitrate and codec affect it
  as much as the game does.
- Head tilt on 2D menus and the HUD when the head rolls. Not fixed.
- The right-thumbstick fire mapping and VR gameplay have only been checked through boot and menus.
- 90 fps is not enabled. It caused a black headset view.
- The build still logs temporary diagnostics in the tracker code. They are harmless.

## Branches

- `main`: the VR build described here.
- `stardust/*`: our work branches. Some end in `WIP:` commits that are not verified.
