# echo-recomp — STATUS

Updated: 2026-12-27

## Overview
Static x86-64 recompilation (**Linux & Windows**) of *Final Fantasy Resonance* (USA, Europe) `[0100606026F12000][v65536]`, Switch v1.0.1 (UE5).
- Project directory: `/games/ffr-recomp/echo-recomp`
- Host binary: `build/echo_recomp` (Linux) / `echo_recomp.exe` (Windows, zero game code)
- Recompiled library: `build/libecho_game.so` (or `$NIER_DATA/libecho_game.so` on AppImage) / `echo_game.dll` (Windows)
- **Rules:**
  - Never copy or commit game files (`/games/ffr-recomp/game`) into the repository.
  - Always commit completed changes and keep this `STATUS.md` up to date.
  - **Never manually edit `generated/*.c` for permanent fixes** — any jump table, hook, or code-gen fix must live in `tools/` (`gen.py`, `fix_jumptables.py`, etc.) so both local builds and the AppImage receive it.

## Current state
- **Cross-platform support:** Linux x86-64 (AppImage) and **Windows x86-64** (`EchoRecomp-v0.7.1-windows-x64.zip`, PR #3 by `ReginaSomnia`), both available in **RecompLauncher**.
- **Gameplay:** **Chapter 1 completed in full (including all sidequests) with no bugs** on Linux x86-64 (Wayland / X11 + Vulkan).
- **Jump tables:** **`5,906 / 5,937 (99.5%)`** resolved via `tools/fix_jumptables.py` (only **31** remaining).
- **Performance and graphics:** 60 FPS unlock / `FPS Limit` (`Auto`, `30`, `60`, `90`, `120`, `Unlimited` — above 60 FPS experimental via `MAILBOX_KHR` + dynamic `nn::vi` VSync + live override of `t.MaxFPS` at `0x7109c29af0 + 0x10`), **Performance Overlay** in ImGui at the top-right corner (uncapped FPS, frametime ms, sparkline, CPU %, RAM, GPU %, and VRAM via AMD sysfs / NVIDIA NVML), FSR 1 (`EASU + RCAS`, FP16/FP32) with live `fsr_siempre` toggle and `FSR Sharpness` slider (`fsr_sharpness`), `B8G8R8A8_UNORM` swapchain support (X11/XWayland), Switch-accurate post-tonemap (`rt22` → `rt_ventana`), and native UE5 internal resolution / supersampling control (`render_scale`: `Auto`, `75%`–`200%`).
- **Build:** Compiles cleanly via `cmake --build /games/ffr-recomp/echo-recomp/build -j$(nproc)`.

## Key milestones and fixes

### Architecture, launcher, and distribution
- **`gamelib` + pre-boot ImGui Launcher:** recompiled code isolated into `libecho_game.so` (`dlopen` via `runtime/src/gamelib.c`). When missing (or with `--launcher`), opens the ImGui launcher/compiler (SDL2 + Vulkan) with incremental builds (`generated_tmp/` + `cmp -s`), `libecho_game.abi` stamp, log in `$NIER_DATA/launcher.log`, customizable data directory (`~/.config/echo-recomp/data_dir.txt`), and on-demand portable Zig `0.17.0` download when `clang`/`gcc` is missing (SteamOS).
- **AppImage and CI:** `tools/linux/appimage.sh` + `.github/workflows/release.yml` (Ubuntu 24.04 / `clang-19`, bundled `unicorn`/`capstone`, pure-Python LZ4 decompressor in `tools/nso.py`, preserving original `LD_LIBRARY_PATH`) and `recomplauncher.json` manifest.
- **XDG Data fallback (`main.c`):** uses `$XDG_DATA_HOME/echo-recomp` (`~/.local/share/echo-recomp`) for `libecho_game.so`, `saves/`, `mods/`, caches, and `echo_settings.ini`.
- **LayeredFS + Mini-UE4SS Mods (`hle_nn_fs.c`, `ue4ss_mini.c`):** unified support under `$NIER_DATA/mods/` (or `ECHO_MODS_DIR`) with LayeredFS directory merging (`.pak`/`.ucas`/`.utoc`) and a generic **mini-UE4SS (LuaJIT 2.1)** runtime for PC Lua mods and **MogHub**, enabled lazily only when at least one Lua mod is active (`enabled.txt` + `Scripts/main.lua`; `ECHO_UE4SS=0` forces it off). Per-mod toggle saved in `disabled_mods.txt`.
- **Auxiliary Tkinter GUI:** `tools/builder_gui.py` (`--check`).
- **License:** project updated to `GPL-3.0-or-later`.

### CPU, OS HLE, audio, and video
- **AAPCS64 `snprintf`/`sprintf`/`vsnprintf` (`hle_libc.c`):** fixed `%f` reading ARM64 FP registers (fixed `1x1` black screen, `Gamma 0.0`, and `DynamicRes 0.0`).
- **Jump tables (`tools/fix_jumptables.py`):** inter-function resolver covering **5,906 / 5,937 (99.5%)** of `goto L_dispatch;` sites (includes `parse_ubfm_bound()`, preferring `cmp+b.cond` over `and`/`ubfm` masks, widened window, `mov` tracking, `ccmp (imm)`, and fallback to the previous chunk).
- **HLE crash fixes:** Itanium ABI `__dynamic_cast` (`hle_libc.c`), O(1) hash table for `rwlocks` (`hle_nn_os.c`), `nn::os::MultiWait` + thread state at `ThreadType + 0x40`, `nn::oe::ExecuteProgram` for language switching, `TextureViewDesc` compacted to 16 bytes (post-tutorial crash), `SIGSEGV`/`SIGBUS`/`SIGABRT` crash handler, and clean shutdown (`Alt+F4`, `SDL_QUIT`, `SIGINT`/`SIGTERM`).
- **SDL2 Audio (`nn::audio::AudioOut`):** normalized 5.1 → stereo downmix (`0.707f`), resampler and polling aligned with UE5's 5 ms mixer.
- **Rumble / Vibration (`hle_nn_hid.c`):** `nn::hid::SendVibrationValue` forwarded to `SDL_GameControllerRumble` (100 ms throttle), enabling native rumble and force-feedback mods (e.g., **MogHub Rumble**).
- **Controller button icons & layout (PR #7, `ReginaSomnia`, `8ee6c14`):** automatic or manual (`F1` → `Gameplay` → `Controller Type`: `Auto`, `Nintendo`, `PlayStation 5`, `PlayStation 4`, `Xbox / PC`; `pad_style` key in `echo_settings.ini`) switching of native `CommonInput_Gamepad_{PS5,PS4,Windows}` sets via `pad_pictures.c` and `pad_style.c`, `hold_sets()` keeping `ControllerDataClasses` alive against GC, synchronized A/B bit swap and `FaceButton_Right`/`Bottom` picture swap, PlayStation touchpad mapped to `Minus`, shared UE5 offsets in `ue5_layout.h`, and `pad_style_test` (38/38 passing). Verified in-game on Linux.
- **Mini-UE4SS LuaJIT & MogHub support (`ue4ss_mini.{h,c}`, `dispatch.c`, `main.c`):** integrated into `main` with `FindFirstOf`/`FindAllOf` (`UClass` cache), `StaticFindObject`, `StaticConstructObject`, `NotifyOnNewObject`, `IterateGameDirectories`, Blueprint and `FUNC_Native` hooks (parameter evaluation on `stack->Object` and `MostRecentPropertyAddress` preservation), `UInterface`/`InterfaceProperty`, `SoftObjectProperty`/`SoftClassProperty`, `TextProperty` (`FText` `0x10`), `StructProperty`, `MapProperty`, `ArrayProperty` (`Inner` at `+0x78`, Lua table marshaling, dynamic `TArray` realloc on append, and `:get()` wrapping in `Array:ForEach`), `UDataTable:ForEachRow`/`GetRowStruct`/`__len`, `RegisterKeyBind` (SDL), `SDL_GetKeyboardState` and `SDL_GameController` (`echo_hid_is_gamepad_key_down`) for `PlayerController:IsInputKeyDown`, `UObject` validation via `GUObjectArray` (post-GC crash protection), UTF-8 → UTF-16 conversion, and generic LuaJIT/Linux shims (`table.pack`/`unpack`, `utf8`, `debug.getinfo`, `os.execute` `mkdir`, `io.open` for `Content/Paks`). Validated with **MogHub** (+ `Bestiary`, `Display`, `Field Kit`, `Insight`, `Logbook`, `Rumble`, `Trainer`), `FFRBestiary`, `FFRPersonaBattle`, `CrimsonInkMenus`, `BetterEffectIcons`, and `AreaItemLocator`.
- **MogHub `MOD HOTKEYS` editor (`hle_nn_fs.c`, `hle_nn_hid.c`, `menu.cpp`):** auto-discovers `*Key` entries in `<mod>/config.ini` for `kind == 3` (`moghub.lua`) plugins, writes changes atomically while preserving comments/sections, and supports capturing keyboard (`CTRL+`/`SHIFT+`/`ALT+` + `F1`–`F12`/`A`–`Z`/`0`–`9`) and controller (`PAD_*`) combos right from `F1` → `Mods` (with `Esc` cancel and `Clear` → `NONE`; applies on restart). Validated in-game on Linux (`EncountersKey = PAD_R3`).
- **VP9 cutscenes (`hle_movie.c`):** FFmpeg (`AV_CODEC_ID_VP9` + `sws_scale` NV12, `FF_THREAD_SLICE`), synced with `nn::oe::GetProgramTotalActiveTime`.

### NVN-over-Vulkan and graphics
- **Swapchain / Fullscreen:** Wayland fix (`nvnWindowFinalize`), prioritizing `R8G8B8A8_UNORM + SRGB_NONLINEAR_KHR` (accurate colors on KDE Wayland), `B8G8R8A8_UNORM` fallback on X11, borderless fullscreen (`F11` / `Alt+Enter`, `fullscreen=1` default) with dynamic resize and window resolution selector (`720p`/`1080p`/`2K`/`4K`).
- **DepthReplacing / black stripes (`program.cpp`, `executor.cpp`):** exact algebraic rewrite `(pdo * gl_FragCoord.w) * (1.0 / gl_FragCoord.w) -> pdo` keeping pure `depth_func = EQUAL` (eliminates stripes and black flickering on Bahamut, characters, and guard).
- **Fire (`program.cpp`):** `OpImageSampleImplicitLod` → `OpImageSampleExplicitLod ... Lod 0.0` (`sin_fix_fuego_lod`).
- **World map and textures:** full `overlay_hash()` (`<= 256 KB`), `drop_overlays()` on `cs 4a8fd44bc135f16a`, `R8_UNORM -> R8_UINT` coercion (without breaking Grandport plants), `barrier()` after `upload(*c.src)` in `copy_texture()`/`downsample()`, `min_level = dl` clamp (`skip_bc_garbage`), removal of `partial_dst` upload (Felicitas/Mitra tiles and islands), `layer_proxy` sync for 3D textures (white coastal foam), and `c1_allowed()` for Bahamut compute shaders.
- **Post-tonemap (`rt22` → `rt_ventana`):** confirmed resolved (colors/contrast match original Switch much more closely).
- **Async/warm consistency:** `AsyncJob` preserves `print[kStages]` and `spirv_identity()` runs after `patch_shader_spirv()`.
- **Vulkan / FSR stability (`a008998`):** enabled `variablePointersStorageBuffer` and fixed the FSR initialization barrier.
- **Internal resolution / supersampling (`tools/gen.py`, `dispatch.c`, `menu.{h,cpp}`):** 6 `rt_hook` hooks on `r.DynamicRes.{Min,Max}ScreenPercentage` and `r.ScreenPercentage` controlled by `ECHO_RENDER_SCALE` or `render_scale` in `echo_settings.ini`. Validated headless (`Auto` → `1384x780`, `100%` → `1728x972`, `133%` → `2300x1296`) and on desktop (`200%` → `3456x1944`).
- **QoL — Random encounter rate (`tools/gen.py`, `dispatch.c`, `menu.{h,cpp}`):** `rt_hook` at `0x71051ba56c` (`encounter_rate` / `ECHO_ENCOUNTER_RATE`) scaling the distance decrement from `0%` (disabled) to `300%` in `25%` steps, validated in-game.
- **QoL — Battle cursor memory (`tools/gen.py`, `dispatch.c`, `menu.{h,cpp}`):** `rt_hook` hooks at `0x71052e1994`, `0x71052e1a60`, and `0x71052e1d8c` (`cursor_memory` / `ECHO_CURSOR_MEMORY`) with a static `g_cursor_cache` mirroring `ListIndexMap` by `(unitId, depth, bUseItem, CommandId)` across battles, validated in-game.
- **QoL — EXP, Gil, and Vision XP multipliers (`tools/gen.py`, `dispatch.c`, `menu.{h,cpp}`):** `rt_hook` hooks on `GetCurDifficultyExpRate` (`0x710529bd0c`), `GetCurDifficultyMoneyRate` (`0x710529bda0`), and `GetCurDifficultyMRPointRate` (`0x710529be34`) with `0%`–`300%` sliders (`25%` steps), `ECHO_{EXP,GIL,VISION_XP}_RATE` env vars, and `echo_settings.ini` persistence, validated in-game.
- **`F1` Overlay (`menu.{h,cpp}`, `ui_theme.h`):** `Video`, `Audio`, `Gameplay`, `Fixes`, and `Mods` tabs (separate cards for `LayeredFS` and `UE4SS (Lua)` via `echo_fs_mod_kind()`), `Restart` button, sans-serif typography (`Noto Sans` / `Liberation Sans` / `DejaVu Sans`; `Segoe UI` / `Consolas` on Windows), full-row toggle switches (`ImGuiButtonFlags_EnableNav`), `Restart` badges, footer keycaps (`L/R Tabs`, `B Close`), rounded modal border on `ForegroundDrawList`, flash-free tab switching, **full controller navigation** ported from `crystal-engine`, and dynamic `ECHO_VERSION`.
- **Native Windows x86-64 build (PR #3):** platform layer (`plat.h`, `plat_posix.c`, `plat_win.c`), POSIX compatibility (`runtime/src/compat/win/`), Windows crash handler (`crash_win.c` + `crash.log`), bash-free launcher (`launcher_win.cpp` with SHA-256 verified portable Zig `0.17.0` + embedded Python `3.14` with `unicorn`/`capstone`), 64-bit fixes (`strtoll`/`strtoull`/`atoll` and `ftello`/`fseeko` with `_Static_assert(sizeof(off_t) == 8)`), `F1` fullscreen/resize deadlock fix (`hle_vi_request_*`), automated tests (`plat_test`, `hle_test`, `hle_libc_test`, `hle_fs_test`, `launcher_build_test`), `.zip` packaging via `tools/windows/package.sh` + CI (`release.yml`), and Windows NVIDIA GPU/VRAM NVML sampling (`4a4b014`).
- **F1 ↔ MogHub sync (`hle_nn_fs.c`, `ue4ss_mini.c`):** `ue4ss_mini.c` respects `disabled_mods.txt` (PR #3), and as of `e393f7a`, `enabled.txt` is the **single source of truth** for UE4SS Lua mods (`kind == 1 || kind == 2`), with live reads in `echo_fs_mod_enabled()` and `disabled_mods.txt` writes restricted to LayeredFS.
- **`.nup` and DLC support (PR #4, `ReginaSomnia`, `2e2f194`):** reading already-decrypted `.nup` packages (`nup_reader.{h,cpp}`, `package_io.h`, `libzstd` with SHA-256 TOC and per-file verification, no keys or decryption), read-only DLC support (`nn::aoc::CountAddOnContent`, `ListAddOnContent`, `MountAddOnContent` under `dlc/<number>/`), launcher integration (`launcher_nup.cpp`, `--prepare --game game.nup`, `zenity`/`kdialog` picker), `recomplauncher.json` with `nup_build_id`, CI with `libzstd`, and tests (`nup_reader_test`, `launcher_nup_test`, `hle_fs_test`).
- **Launcher UX and window icon (`launcher.cpp`, `ui_theme.h`, `hle_nn_vi.c`, `CMakeLists.txt`):** geometric golden crystal/echo emblem, dynamic version badge via `git describe --tags --abbrev=0`, `PLAY NOW` primary / `Rebuild Game` secondary hierarchy when already built, standardized labels (`Browse...`), responsive maximized scaling, `Window Resolution` contextually disabled in fullscreen, and procedural 64×64 RGBA window icon via `SDL_SetWindowIcon`.

### Release history
- `v0.1.0` – `v0.1.1`: README, `gamelib` + ImGui launcher, AppImage, XDG Data, RecompLauncher.
- `v0.2.0` – `v0.2.8`: world map, trees, foam, incremental build, Wayland/X11, CI `clang-19`, LZ4 fallback, paths with spaces, portable Zig, `parse_ubfm_bound()`, sync `mv -f` fix.
- `v0.3.0` – `v0.3.4`: exact `DepthReplacing` fix (stripes/flicker), Grandport plants, preserving `LD_LIBRARY_PATH`, Felicitas/Mitra tiles and islands (`partial_dst`).
- `v0.4.0`: Chapter 1 + sidequests bug-free, 99.5% jump tables, Switch-accurate post-tonemap, internal resolution / supersampling (`render_scale`), FSR 1 (`fsr_siempre`, `FSR Sharpness` slider, `B8G8R8A8_UNORM`), `LASRecomp`-style `F1` menu with `Restart` button, `GPL-3.0-or-later` license, and temporary log cleanup.
- `v0.4.1` → `v0.5.0`: generic **mini-UE4SS (LuaJIT 2.1)** runtime with lazy activation by default, full **MogHub** and plugin support, rumble via `SDL_GameControllerRumble`, `DataTable` APIs, `TArray` realloc, `GUObjectArray` validation, NSO0 Build ID validation, and generic LuaJIT/Linux shims.
- `v0.6.0` (`b1d7bc6`): native **Windows x86-64** support (PR #3, `ReginaSomnia`), **improved controller navigation in `F1`** (ported from `crystal-engine`), initial `enabled.txt` sync when toggling UE4SS mods in `F1`, and Linux/Windows detection in RecompLauncher.
- `v0.6.1` (`6b5b9cf`): bidirectional `enabled.txt` single source of truth for UE4SS Lua mods (`e393f7a`), UE4SS credits and Lua security notice in `README.md`, atomic CI release (`publish-release`), `env:`/SHA-pinning and `zenity`/`kdialog` hardening, CAS loop in `plat_guest_rand()`, alignment preservation in `plat_aligned_realloc()`, and Windows fixes in `ue5_ptr_ok()` and `resolve_rom_path()`.
- `v0.6.2`: top-right ImGui **Performance Overlay** (uncapped FPS, frametime + sparkline, CPU %, RAM, GPU %, and VRAM via AMD sysfs / NVIDIA NVML), **`FPS Limit`** selector replacing `Unlock 60 FPS` (`MAILBOX_KHR`/`IMMEDIATE_KHR`, dynamic VSync in `hle_nn_vi.c`, and live `t.MaxFPS` override — above 60 FPS marked experimental), **`Face Button Layout`** (`Auto` / `Nintendo` / `Xbox / PC`) in `Gameplay`, **`Open Folder`** button in `Mods` (zombie-free double-fork on Linux), **rotating automatic save backups** (`$NIER_DATA/saves_backup/YYYYMMDD_HHMMSS/`, keeping the last 5; `ECHO_NO_SAVE_BACKUP=1` disables), and **native MogHub plugin support (`kind = 3`)** synced bidirectionally with `MogHub/config.ini` → `[Plugins]` (ignoring `shared/`).
- `v0.7.0`: **Native Plugin ABI (`echo_plugin.h` + `plugin_loader.{h,c}`)** for `.so`/`.dll` under `$ECHO_MODS_DIR/<mod>/plugin/` (lock-free `hook_dispatch` with tombstone, page-checked `mem_read`/`mem_write`, `add_toggle`/`add_slider_int` in `F1`, `get_uobject_name`/`get_uobject_full_name`, `ECHO_PLUGINS=0`, `NATIVE PLUGINS` card in `F1` → `Mods`, and `tools/tests/sample_plugin.c` example); **SPIR-V shader overrides** by hash (`<mod>/shaders/<hex16>.spv`) in `program.cpp`; **declarative data/rodata patches** (`<mod>/patches/*.ini`) with strict original-byte checks (`patch_loader.{h,c}`, `ECHO_PATCHES=0`), and `docs/MODDING_DEEP.md`.
- `v0.7.1` (`8c8f712`): **Dynamic controller button icons & layout (PR #7, `ReginaSomnia`)** (`CommonInput_Gamepad_{PS5,PS4,Windows}`, `hold_sets()` anti-GC, synchronized A/B bit and image swap, PS touchpad as `Minus`, `Controller Type` in `F1` → `Gameplay`, `ue5_layout.h`, `pad_style_test`), **`.nup` and DLC support (PR #4, `ReginaSomnia`)** (`nup_reader.{h,cpp}`, `nn::aoc`, `libzstd`, launcher `--prepare --game game.nup`), Vulkan/FSR fix (`variablePointersStorageBuffer` + FSR init barrier in `a008998`), and Windows NVIDIA GPU/VRAM NVML sampling (`4a4b014`).

## Open items / Next steps
1. **Remaining jump tables (31 / 5,937):** left for targeted fixes (if any `rt_dispatch: unknown target` occurs) or future CFG/Unicorn analysis.
2. **Native `2560x1440` output (above `1920x1080`):** investigated up to `f_7104184270 -> f_7102f1a090 -> FNVNViewport::Resize (f_710244ab50) -> f_71024557d0`. The NVN texture (`flags 0x9`) accepts `2560x1440` without crashing, but Slate/UI and the 3D viewport stay at `1920x1080` above `f_7102f1a090` (deferred to a future step).
3. **MogHub `DataTable:ForEachRow` Lua error:** investigate `[ue4ss] DataTable:ForEachRow ERROR: .../mods/MogHub/Scripts/kit/tables.lua:80: attempt to concatenate local 'rowName' (a table value)` observed in local logs.

## Useful commands
```bash
# Desktop with log saved
cd /games/ffr-recomp/echo-recomp
./build/echo_recomp > /tmp/echo.log 2>&1

# Build
cmake --build /games/ffr-recomp/echo-recomp/build -j$(nproc)

# Headless with in-game frame dump
cd /games/ffr-recomp/echo-recomp
SDL_VIDEODRIVER=dummy NIER_DATA=/tmp/nvn_data ECHO_AUTO_INPUT=1 ECHO_DIAG_SKIP=1 ECHO_TRACE_FRAME=ingame timeout -k 3 75s ./build/echo_recomp > /tmp/echo_headless.log 2>&1
```
