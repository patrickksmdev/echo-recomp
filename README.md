<p align="center">
  <img src="tools/linux/echo-recomp.svg" alt="echo-recomp logo" width="128" height="128">
</p>

<h1 align="center">Echo Recomp</h1>

<p align="center">
  Static recompilation runtime and toolchain (<strong>AArch64 → C → x86-64 Linux &amp; Windows</strong>) for <em>Final Fantasy Resonance</em> (USA, Europe) <code>[0100606026F12000][v65536]</code>, Switch v1.0.1 (UE5).
</p>

<p align="center">
  <a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="44"></picture></a>
</p>

> **Supported Version:** Currently, only *Final Fantasy Resonance* **(USA, Europe)** `[0100606026F12000][v65536]` (Switch **v1.0.1**) is supported. Other regions/versions (such as Asia or v1.0.0) are not supported yet.
>
> **Note:** This repository contains **no game code, keys, or assets**. You must provide your own legally extracted `exefs/` and `romfs/` directories outside the repository (default: `../game`), or your own `.nup` file (see [Using your `.nup` file](#using-your-nup-file)).
>
> **AI Notice:** Parts of this project (code, debugging, tooling, and documentation) were developed with the assistance of AI tools.

## Current Status

See [STATUS.md](STATUS.md) for the current snapshot, jump table metrics, and open items, and [CHANGELOG.md](CHANGELOG.md) for release history.

- **Gameplay:** Chapter 1 completed (including all sidequests) with no bugs on Linux x86-64 (Wayland / X11 + Vulkan). Native **Windows x86-64** support is also available.
- **Graphics & Performance:** NVN-over-Vulkan with Eden shader recompiler, internal resolution scaling (`Auto`, `75%`–`200%`), FSR 1 (`EASU + RCAS` with sharpness slider), borderless fullscreen, `FPS Limit` (`Auto` to `Unlimited`, experimental > 60 FPS), and a top-right Performance Overlay.
- **Audio & Movies:** Full 5.1 → stereo SDL2 audio output (`nn::audio::AudioOut`) and FFmpeg VP9 1080p cutscene decoding (`movie::Decoder`).
- **Input & UI (`F1` overlay):** Built-in Dear ImGui launcher and `F1` settings overlay with dynamic controller icons/layout (Nintendo, PS5, PS4, Xbox/PC), native rumble, live remapping, automatic rotating save backups, and QoL toggles (encounter rate, battle cursor memory, EXP/Gil/Vision XP multipliers).
- **Modding:** Unified `mods/` directory supporting **LayeredFS**, built-in **mini-UE4SS** (LuaJIT 2.1, MogHub support), **native C/C++ plugins** (ABI v1), **SPIR-V shader overrides**, and **declarative data/rodata patches** (see [docs/MODDING_DEEP.md](docs/MODDING_DEEP.md)).

## Requirements (Linux x86-64)

- CMake >= 3.22
- Clang (recommended) or GCC (C11 / C++20)
- Python 3.10+ (with `unicorn` in `.venv` for jump-table analysis)
- SDL2 (`libsdl2-dev` / `sdl2`)
- Vulkan SDK / loader (`libvulkan-dev` / `vulkan-icd-loader`)
- FFmpeg (`libavcodec`, `libavutil`, `libswscale`)
- `zlib`, `libopus`, `libzstd`
- Dear ImGui (placed in `third_party/imgui` with `backends/imgui_impl_sdl2.cpp` and `backends/imgui_impl_vulkan.cpp`; cloned automatically by `tools/builder_gui.py`)
- Optional: `tkinter` (`python3-tk` / `tk`) for the graphical Compiler GUI

## Architecture (`gamelib` + Pre-Boot Launcher)

Inspired by **LASRecomp**, the recompiled game code is compiled into a separate shared library (`libecho_game.so`) loaded dynamically via `dlopen` (`runtime/src/gamelib.c`). The host runtime executable (`echo_recomp`, ~5.6 MB) contains **zero game code**.

When `libecho_game.so` is missing (or when launching with `--launcher`), `echo_recomp` opens a built-in **Dear ImGui Launcher & Compiler** (SDL2 + Vulkan) where you can select your extracted game folder, generate `generated/` C sources, resolve jump tables, build `libecho_game.so`, and press **PLAY**.

## Building

### Option A: Built-in ImGui Launcher (when `echo_recomp` is already built)
```bash
./build/echo_recomp --launcher
```

### Option B: Compiler GUI (Tkinter)
```bash
python3 tools/builder_gui.py
```
The GUI validates your extracted game directory (`exefs/main`, `exefs/subsdk0`, `romfs/`), checks system dependencies, fetches `third_party/` (including Dear ImGui), generates `generated/` C sources, runs `fix_jumptables.py`, builds the Release binary, and lets you launch the game directly.

Run `python3 tools/builder_gui.py --check` for a quick CLI environment check.

### Option C: AppImage Packaging (Release)
```bash
./tools/linux/appimage.sh
```
Builds `build/dist/EchoRecomp.AppDir` (containing the `echo_recomp` host runtime, portable shared libraries, and generator scripts — **no game files**). If `appimagetool` is installed (or placed at `tools/linux/appimagetool-x86_64.AppImage`), it also outputs `build/dist/EchoRecomp-<version>-x86_64.AppImage`.

### Option D: Command Line
1. Fetch third-party shader recompiler dependencies:
   ```bash
   ./tools/setup.sh
   ```
2. Place Dear ImGui sources in `third_party/imgui/` (with SDL2 and Vulkan backends).
3. Generate the C sources into `generated/` from your extracted `../game/exefs/` using the scripts in `tools/`.
4. Configure and build in Release mode:
   ```bash
   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
   cmake --build build -j$(nproc)
   ```

## Running

With your extracted game placed at `../game/{exefs,romfs}`:

```bash
./build/echo_recomp
```

Persistent data (game library, saves, mods, shader caches, and settings) is stored automatically in `$XDG_DATA_HOME/echo-recomp` (or `~/.local/share/echo-recomp`). You can choose a custom install/data folder directly inside the launcher (**Game Files** → **Install / Data folder**, saved to `~/.config/echo-recomp/data_dir.txt`), or override it with `NIER_DATA`.

### Using your `.nup` file
Instead of an extracted folder, `echo_recomp` can read the game from a `.nup` file ([NUP](https://github.com/a55uka/nup)) that holds the base game and its v1.0.1 update, and the DLC if you packed it too. It isn't encrypted, so no keys are needed.

In the launcher, open **Game Files**, choose **.nup file**, pick it and press **Set up & Play**. It's extracted once into `game/` in the data folder (about 8.6 GB), every file is checked against the checksum inside the package, and then the build runs as it does with a folder. The file isn't read again after that.

On [RecompLauncher](https://recomplauncher.com), pick the `.nup` as the game. The same from the command line:
```bash
./build/echo_recomp --prepare --game game.nup
```

### DLC
The game sees a DLC when its files are in a folder named after the DLC's number, `dlc/<number>/`, in the data folder or in the game folder. The number is at the end of the DLC's title ID (`0100606026F13002` is `dlc/2`).

- **With a `.nup`:** the DLC inside it is extracted with the game.
- **With an extracted folder:** put the contents of each DLC's extracted romfs in `dlc/<number>/` yourself.

### Useful Environment Variables
| Variable | Description |
| --- | --- |
| `NIER_DATA` | Directory for shader/pipeline caches, live flags, and `echo_settings.ini`. |
| `ECHO_FULLSCREEN=0/1` | Override the saved fullscreen preference on launch. |
| `ECHO_MODS_DIR` | Override the default `$NIER_DATA/mods` directory for LayeredFS mods. |

## Windows (x86-64)

Windows 10 (version 1903 or newer) and Windows 11, with a Vulkan GPU driver. The game library is `echo_game.dll` here, built on your PC by the same launcher.

### Release zip
Unzip `EchoRecomp-<version>-windows-x64.zip` anywhere and run `echo_recomp.exe`. The zip has the host runtime, its DLLs, the generator scripts and its own Python (with `unicorn` and `capstone`), and **no game files**. To build `echo_game.dll` the launcher uses a Clang for MinGW if there is one on `PATH`; otherwise it downloads the Zig compiler once (about 100 MB, checked against its sha256) into the data folder.

Persistent data goes to `%LOCALAPPDATA%\echo-recomp` unless `NIER_DATA` or the launcher's install folder says otherwise. Keep the `lib` folder next to `echo_recomp.exe` (Windows loads the exe's DLLs from it, and refuses to start the exe without it), and don't rename the exe: `echo_game.dll` is linked against it by name. `licenses` has the license of every library in the zip. If the game stops by itself, the reason is in `crash.log` in the data folder.

### Building from source (MSYS2 CLANG64)
Install [MSYS2](https://www.msys2.org), open its **CLANG64** shell and install the packages:
```bash
pacman -S --needed git patch mingw-w64-clang-x86_64-{clang,lld,cmake,ninja,pkgconf,sdl2-compat,ffmpeg,vulkan-headers,vulkan-loader,spirv-tools,luajit,opus,zlib,zstd,ntldd,python,python-pip}
```
Then, from the repository:
```bash
./tools/setup.sh
git clone --depth 1 --branch v1.91.9 https://github.com/ocornut/imgui.git third_party/imgui
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target echo_recomp
./build/echo_recomp.exe --launcher
```
The launcher needs a Python 3.10+ with `unicorn` and `capstone` for the generator scripts: a `.venv` in the repository is used when it's there, then the `py` launcher or `python` on `PATH`.

`./tools/windows/package.sh` builds the release zip in `build/dist/`.

## Hotkeys & Overlay Menu

| Shortcut | Action |
| --- | --- |
| `F1` (or `Back+Start` on gamepad) | Open / close the **echo-recomp Settings** overlay |
| `F11` or `Alt+Enter` | Toggle borderless fullscreen |
| `Alt+F4` | Clean exit |
| `Esc` | Close the settings overlay |

### Overlay Tabs (`F1`)
- **Video:** Borderless fullscreen, Window Resolution (`1280x720`, `1920x1080`, `2560x1440`, `3840x2160`), FPS counter, **Unlock 60 FPS**, **Force Full FSR 1**, **FSR Sharpness** slider, **Internal Resolution** (`Auto`, `75%`–`200%`), and Console Mode (`Docked` / `Handheld`, applies on restart).
- **Audio:** Master volume slider and mute toggle.
- **Gameplay:** Random encounter rate (`0%`–`300%`), persistent battle cursor memory across battles, and EXP / Gil / Vision XP rate multipliers (`0%`–`300%`). The **Controller** section has **Controller Type** (`Auto`, `Nintendo`, `PlayStation 5`, `PlayStation 4`, `Xbox / PC`).
- **Fixes:** Toggles for the Character/Esper FragDepth prepass match fix (`sin_bias_fragdepth`) and Fire Explicit LOD 0.0 fix (`sin_fix_fuego_lod`).
- **Mods:** View, enable/disable, and reload **LayeredFS** and **UE4SS (Lua)** mods separately (with counts and hybrid detection) from `$NIER_DATA/mods/` (default: `~/.local/share/echo-recomp/mods/`).
- **Footer:** Quick **Restart** and **Close** buttons.

## LayeredFS Mods

Place each mod in its own folder under `~/.local/share/echo-recomp/mods/` (either `<mod_name>/romfs/<relative_path>` or `<mod_name>/<relative_path>`). Mods are applied in alphabetical order (last mod wins on file conflicts), and directory listings are merged automatically.

Enabled/disabled state is persisted in `$NIER_DATA/disabled_mods.txt` and can be managed from `F1` → **Mods**.

> **Security notice:** UE4SS Lua mods execute arbitrary LuaJIT code with full access to `os.execute`, `io`, and `ffi`. Only install Lua mods from sources you trust. Set `ECHO_UE4SS=0` to force the LuaJIT runtime off.

For native C/C++ plugins (`.so` / `.dll`, ABI v1) and SPIR-V shader overrides (`mods/<mod>/shaders/<hex16>.spv`), see [docs/MODDING_DEEP.md](docs/MODDING_DEEP.md).

## Structure

- `tools/` — NSO parser, AArch64-to-C static lifter, code generator, and jump-table resolver (`fix_jumptables.py`).
- `runtime/` — Host runtime (CPU state, dispatch, kernel/OS HLE, filesystem/LayeredFS, SDL2 audio, FFmpeg VP9 movie decoder, NVN-over-Vulkan, ImGui overlay).
- `third_party/` — External dependencies (fetched via `tools/setup.sh`, plus local `imgui/`).
- `STATUS.md` — Concise snapshot of the current state and open items.
- `CHANGELOG.md` — Release history and notable changes.
- `CONTRIBUTING.md` — Contribution and bug-reporting guidelines.
- `recomplauncher.json` — [RecompLauncher](https://github.com/elripalda/RecompLauncher) integration manifest.

## Credits & Acknowledgments

`echo-recomp` builds on the work of the following projects:

### Upstream Recompilation Projects
- **[LASRecomp](https://github.com/peiikai/LASRecomp)** (MIT) — by Peiikai; static recompilation toolchain, NSO parser, and AArch64-to-C lifter architecture.
- **[resonance-recomp](https://github.com/yuurhakids-blip/resonance-recomp)** (GPL-3.0-or-later) — NVN-over-Vulkan runtime, Eden shader recompiler integration, FSR 1 upscaling, `lsfg-vk` integration, and *Final Fantasy Resonance* runtime compatibility layer.

### Modding Ecosystem
- **[UE4SS (RE-UE4SS)](https://github.com/UE4SS-RE/RE-UE4SS)** (MIT) — the Unreal Engine scripting API and mod ecosystem (`enabled.txt`, `Scripts/main.lua`, `FindFirstOf`, `RegisterHook`, etc.) that `echo-recomp`'s built-in `ue4ss_mini` LuaJIT runtime targets for compatibility with PC Lua mods.

### Build & Runtime Dependencies
| Component | Use | License |
| --- | --- | --- |
| [Eden](https://git.eden-emu.dev/eden-emu/eden) | Shader recompiler (`src/shader_recompiler`, `src/common`), fetched via `tools/setup.sh` and patched with `tools/patches/` | GPL-3.0-or-later |
| [lsfg-vk](https://github.com/PancakeTAS/lsfg-vk) | Frame-generation integration in `runtime/src/nnsdk/nvn/lsfg/` (no Lossless Scaling code or shaders included) | GPL-3.0-or-later |
| [AMD FidelityFX Super Resolution 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR) | Upscaling shaders (`runtime/src/nnsdk/nvn/shaders/`) | MIT |
| [Dear ImGui](https://github.com/ocornut/imgui) | Settings overlay UI (`F1`) with SDL2 & Vulkan backends | MIT |
| [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools) | SPIR-V optimizer (see `runtime/recompiler/LICENSE.SPIRV-Tools`) | Apache-2.0 |
| [SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers) | SPIR-V grammar headers | MIT-style (Khronos) |
| [sirit](https://github.com/eden-emulator/sirit) | SPIR-V emitter used by the shader recompiler | BSD-3-Clause |
| [{fmt}](https://github.com/fmtlib/fmt) | Formatting library used by Eden | MIT |
| [Boost](https://www.boost.org/) | Header-only libraries used by Eden's shader recompiler | BSL-1.0 |
| [libopus](https://opus-codec.org/) | Opus audio decoding (`nn::codec`) | BSD-3-Clause |
| [SDL2](https://www.libsdl.org/) | Windowing, input, and audio output | zlib |
| [Vulkan](https://www.vulkan.org/) | Graphics API and loader | Apache-2.0 / Khronos |
| [FFmpeg](https://ffmpeg.org/) | VP9 cutscene decoding (`libavcodec`, `libavutil`, `libswscale`) | LGPL-2.1+ / GPL |
| [Zstandard](https://facebook.github.io/zstd/) | Decompression of the files in a `.nup` package | BSD-3-Clause / GPL-2.0 |
| [Capstone](https://www.capstone-engine.org/) | AArch64 disassembly in Python tooling | BSD-3-Clause |
| [Unicorn](https://www.unicorn-engine.org/) | CPU emulation for indirect jump-table analysis (`tools/fix_jumptables.py`) | GPL-2.0 |
| [lz4](https://github.com/lz4/lz4) | NSO segment decompression in Python tooling | BSD-2-Clause |
| [CMake](https://cmake.org/) / Clang / GCC / Python 3 & Tkinter | Build system, compilers, and `tools/builder_gui.py` | BSD-3-Clause / Apache-2.0 / GPL-3.0 / PSF |

## License

`echo-recomp` is licensed under the **[GNU General Public License v3.0 or later (GPL-3.0-or-later)](LICENSE)**.

This license does not cover *Final Fantasy Resonance* or any Square Enix or Nintendo property, nor the third-party components listed above, which keep their respective licenses (including MIT/BSD/Apache components such as `LASRecomp`, Dear ImGui, FSR 1, SPIRV-Tools, and `sirit`; see `runtime/recompiler/LICENSE.SPIRV-Tools` for details).
