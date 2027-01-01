# Changelog

All notable changes to `echo-recomp` are documented in this file.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

## [0.8.7] - 2027-01-01

### Changed
- Guarded `upload(*c.src)` in `Executor::copy_texture()` and `Executor::downsample()` with `cpu_texture_changed(*c.src)` so repeated copies from the same source texture within a frame/submit no longer re-hash and re-scan every mip/layer (~118–133 ms spikes eliminated).
- Passed the already-computed `content_hash()` from `cpu_texture_changed()` into `upload()` to avoid hashing modified CPU textures twice per upload.
- Reused `static` scratch vectors in `Executor::upload()` and `Executor::dispatch()` to eliminate per-upload/per-dispatch heap allocations.

### Fixed
- Added transient oversized staging allocations (`Staging::alloc_large()`, up to 64 MB, destroyed immediately on trim instead of cached in the 128 MB free pool) so 32 MB / 64 MB texture mip levels are uploaded cleanly instead of being skipped with `no cabe en el staging`.

### Notes
- Verified on Linux x86-64 with no visual regressions, clean `plat_test` / `hle_test`, and clean headless boot.

## [0.8.6] - 2027-01-01

### Changed
- Removed unused Intel Linux diagnostic flags (`nminmax`, `sanitizar_nan`, `float16_scene`) after confirming none resolved the Mesa ANV artifacts.

### Fixed
- Excluded `libexpat*.so*` from AppImage bundling in `tools/linux/appimage.sh` to prevent host `libfontconfig.so.1` `undefined symbol: XML_GetCurrentLineNumber64` (exit 127) on CachyOS/Arch/SteamOS.
- Guarded swapchain resize recreation in `window.cpp` with `hle_vi_fullscreen_changing()` while `SDL_SetWindowFullscreen()` (and window size/position restoration) runs on the window thread, preventing a cross-thread race on intermediate drawable sizes during `F11` fullscreen toggles.

### Notes
- Verified clean on Windows with Intel UHD Graphics (`i3-1215U`) on driver `32.0.101.7095` (zero visual artifacts, smooth 30 FPS in Grandfort, clean `F11` toggle and exit with no extra flags).

## [0.8.5] - 2026-12-31

### Added
- Opt-in `<NIER_DATA>/float16_scene` flag promoting `VK_FORMAT_B10G11R11_UFLOAT_PACK32` (`0x3f`) HDR render/storage targets to `VK_FORMAT_R16G16B16A16_SFLOAT` (`RGBA16F`) to test working around Intel Iris Xe / Mesa ANV 11-bit packed float corruption (default behavior unchanged).

## [0.8.4] - 2026-12-31

### Added
- Opt-in `<NIER_DATA>/sanitizar_nan` SPIR-V pass replacing `NaN` and `±Inf` with `0.0` before fragment `Location` `Output` stores and float `OpImageWrite` calls in Fragment/Compute shaders (default behavior unchanged; does not require clearing `spirv.bin`).

## [0.8.3] - 2026-12-31

### Changed
- Increased NVN executor in-flight submission ring (`kInFlight`) from `12` to `24` to prevent self-frame `vkWaitForFences` stalls in scenes with ~12+ submits per frame.
- Used `VkPhysicalDeviceLimits::maxFramebufferLayers` directly via `max_direct_layers()` on non-Adreno GPUs instead of the Adreno 650 `16`-layer chunking workaround (still kept for Qualcomm `vendorID == 0x5143` or when `<NIER_DATA>/tandas_16` is set), eliminating ~109 `32x32` layered render-pass splits, `copy_layers()` transfers, and full barriers per frame in Dilmagia.
- Replaced per-read `process_vm_readv` syscalls in hot executor paths (`texel_binding()`, UBO/SSBO upload, bindless handle reads) with `safe_read_guest()` backed by a sorted `pool_range()` cache and MRU fast path (live kill-switch: `<NIER_DATA>/sin_lectura_rapida`), and removed the redundant second `memcpy` on UBO/SSBO uploads.
- Added a lock-free `std::atomic<uint32_t>[256]` cache in `texel_format_ok()` to avoid per-draw `std::mutex` + `std::map` lookups.

### Fixed
- Cast variadic `syscall(SYS_process_vm_readv, ...)` arguments to 64-bit (`long` / `UL`) in `safe_read()` to fix a latent stack-argument UB that could return `EINVAL` (`errno=22`) and zero out shader constant buffers.
- Kept pipelines for layered framebuffers (`fb_layers_ > 1`) synchronous instead of deferring them to the async worker, preventing one-shot 3D color-grading LUT draws from being skipped on first creation.

## [0.8.2] - 2026-12-29

### Added
- Opt-in `<NIER_DATA>/nminmax` SPIR-V rewrite (`GLSL.std.450` `FMin`/`FMax`/`FClamp` → `NMin`/`NMax`/`NClamp` across all shader stages, matching Maxwell `FMNMX` NaN semantics) to test NaN bloom/exposure propagation on Intel ANV without clearing `spirv.bin`.

### Fixed
- Reverted `integer_variant()` for compute `Resource::Image` storage images (`27b9bc7`), which caused severe full-screen flashing on Intel ANV in `v0.8.1`, and added a guard comment in `executor.cpp`.

## [0.8.1] - 2026-12-28

### Added
- Opt-in shader translation diagnostic flags (`sin_subgrupos`, `emular_shuffle`, `emular_unreachable`) in `$NIER_DATA/` for isolating subgroup and control-flow issues on Intel ANV (default behavior unchanged; hashed into the SPIR-V cache key so they do not overwrite the normal cache).
- Added `CONTRIBUTING.md` and updated `docs/MODDING_DEEP.md` (UFunction hooks, patch toggles, and DataTable CSV overrides).

### Changed
- Trimmed duplicated status notes from `README.md` and linked `STATUS.md`.

### Fixed
- Extended `integer_variant()` in `Stage::Compute` to cover `Resource::Image` storage images declared `float` and bound with integer formats (such as UE5's `R8G8B8A8_UINT` 3D volume `06fcce13d00eda9f` and `f7c459724d6dd829`, eliminating those `VUID-vkCmdDispatch-format-07753` errors), while refreshing `textures` resource pointers when swapping to the variant.
- Added an explicit guard comment on compute `COMBINED_IMAGE_SAMPLER` views warning against applying `integer_bits_format()` there (which caused red blotches on characters on `B10G11R11_UFLOAT_PACK32` / `R8_UNORM` textures).

## [0.8.0] - 2026-12-28

### Added
- Dedicated `Input` tab in the `F1` overlay with `Controller Type` and live keyboard/controller remapping for all 20 actions (style-aware button labels, analog triggers, clear/cancel, reset defaults).
- MogHub `MOD HOTKEYS` editor in `F1` → `Mods` supporting keyboard combos and controller buttons.
- Gamepad button queries in `PlayerController:IsInputKeyDown`.
- Individual toggles and status display for declarative `patches/*.ini` in `F1` → `Mods` (persisted to `disabled_patches.txt`), plus an explicit native-code warning under `NATIVE PLUGINS`.
- Non-blocking GitHub Releases update check in the launcher (using `curl` / `curl.exe`, silenced offline or when `ECHO_VERSION=dev` / `ECHO_NO_UPDATE_CHECK=1`).
- C `UFunction` / `ProcessEvent` hooks (`hook_ufunction` / `unhook_ufunction`) appended to `EchoHostAPI` (backwards-compatible with ABI v1 plugins).
- MVP runtime `UDataTable` CSV scalar override loader (`<mod>/datatables/<DataTableName>.csv`, works with or without LuaJIT).

### Fixed
- Enabled `integer_variant()` for `Stage::Compute` 8/16-bit integer texel buffers (resolves `VUID-vkCmdDispatch-format-07753` on UE5's `R16_UINT` light grid buffer `cs_imgbuf2_120`; verified with Vulkan validation on Linux/RADV, awaiting Intel hardware confirmation).
- Kept Grandport foliage/flowers protected against non-`R8` `UNORM` / 16-bit `SFLOAT` → `UINT` texel buffer coercion with an explicit guard comment in `texel_binding()`.
- Wrapped primitive elements in `Array:ForEach` with `:get()` in mini-UE4SS.
- Passed `DataTable:ForEachRow` row names as Lua strings.

## [0.7.1] - 2026-12-27

### Added
- Dynamic controller button icons and layout (PR #7 by `ReginaSomnia`): automatic or manual switching between Nintendo, PS5, PS4, and Xbox/PC styles, synchronized face button swap, and PlayStation touchpad mapped to `Minus`.
- `.nup` and DLC support (PR #4 by `ReginaSomnia`): reading already-decrypted `.nup` packages with SHA-256 verification, read-only DLC mounting under `dlc/<number>/`, and launcher/RecompLauncher integration.

### Fixed
- Vulkan `variablePointersStorageBuffer` support and FSR initialization barrier.
- Windows NVIDIA GPU and VRAM sampling in the Performance Overlay.

## [0.7.0] - 2026-12-27

### Added
- Native Plugin ABI v1 (`.so`/`.dll`) with safe guest memory helpers, dynamic dispatch hooks, `F1` toggle/slider registration, UE5 object name helpers, and a sample plugin.
- SPIR-V shader override support by hash (`<mod>/shaders/<hex16>.spv`).
- Declarative data/rodata patches (`<mod>/patches/*.ini`) with strict original-byte verification.
- Deep modding guide (`docs/MODDING_DEEP.md`).

## [0.6.2] - 2026-12-27

### Added
- Top-right ImGui Performance Overlay (FPS, frametime sparkline, CPU, RAM, GPU, and VRAM).
- `FPS Limit` selector (`Auto`, `30`, `60`, `90`, `120`, `Unlimited`; above 60 experimental).
- `Face Button Layout` selector (`Auto`, `Nintendo`, `Xbox / PC`).
- `Open Folder` button in `F1` → `Mods`.
- Rotating automatic save backups (keeps the last 5).
- Native MogHub plugin toggles synced bidirectionally with `MogHub/config.ini`.

### Fixed
- CI AppImage artifact packaging and preservation of manual release notes.

## [0.6.1] - 2026-12-27

### Changed
- Made `enabled.txt` the single bidirectional source of truth for UE4SS Lua mods (`disabled_mods.txt` now applies to LayeredFS only).
- Added UE4SS credits and Lua arbitrary-code-execution notice to `README.md`.
- Hardened CI release workflow with atomic publishing and SHA-pinned actions.

### Fixed
- Windows portability fixes (guest RNG CAS loop, aligned realloc, pointer checks, and host-path handling).
- Quote escaping in Linux launcher file pickers.

## [0.6.0] - 2026-12-27

### Added
- Native Windows x86-64 build (PR #3 by `ReginaSomnia`), including a bash-free launcher with portable Zig and embedded Python, crash handler, automated tests, and `.zip` CI releases.
- Improved gamepad navigation in the `F1` overlay.
- NSO0 Build ID validation in the launcher for USA/EU v1.0.1.
- Updated project logo and RecompLauncher `start.opens=game` support.

### Fixed
- Synced `enabled.txt` when toggling UE4SS mods in `F1` and skipped disabled Lua mods.
- Fixed Windows freeze when changing fullscreen or window size from `F1`.
- Preserved 64-bit `long` and `off_t` offsets across hosts.
- Always focused the content panel when opening `F1` or switching tabs.

## [0.5.0] - 2026-12-25

### Added
- Generic mini-UE4SS (LuaJIT 2.1) runtime with lazy activation when Lua mods are enabled.
- Expanded UE5 Lua APIs and shims for MogHub and community mods (`FindFirstOf`/`FindAllOf`, `UInterface`, `SoftObject`/`SoftClass`, `ArrayProperty` marshaling/realloc, `UDataTable` helpers, `RegisterKeyBind`, `IterateGameDirectories`, `IsInputKeyDown`).
- Native controller rumble via SDL.
- Overhauled launcher and `F1` overlay UX with dynamic version badge and separate mod-type cards.

### Fixed
- `UObject` liveness validation via `GUObjectArray` to prevent post-GC crashes.
- Native hook parameter evaluation and `MostRecentPropertyAddress` preservation.
- CI LuaJIT dependency and no-LuaJIT build stub.

## [0.4.1] - 2026-12-25

### Added
- `Gameplay` tab with QoL hooks: random encounter rate (`0%`–`300%`), persistent battle cursor memory, and EXP / Gil / Vision XP multipliers (`0%`–`300%`).
- Initial opt-in mini-UE4SS LuaJIT runtime and unified mods directory.

### Changed
- Renamed repository to `echo-recomp`.

## [0.4.0] - 2026-12-25

### Added
- Chapter 1 completed in full (including all sidequests) with no bugs on Linux x86-64.
- UE5 internal resolution / supersampling control (`Auto`, `75%`–`200%`).
- FSR 1 (`EASU + RCAS`) with live toggle and sharpness slider, plus X11/XWayland swapchain support.
- Switch-accurate post-tonemap and redesigned `F1` menu with `Restart` button.

### Changed
- Updated license to `GPL-3.0-or-later`.
- Resolved 116 additional jump tables, reaching `5,906 / 5,937 (99.5%)`.

## [0.3.0 – 0.3.4] - 2026-12-22

### Fixed
- Eliminated horizontal black stripes and flickering on characters and Bahamut via exact `DepthReplacing` rewrite.
- Fixed Grandport foliage and world map tile rendering (`R8_UNORM -> R8_UINT`).
- Fixed Felicitas/Mitra terrain and island corruption in `copy_texture()`.
- Preserved host `LD_LIBRARY_PATH` in launcher subprocesses (SteamOS compatibility).

## [0.2.0 – 0.2.8] - 2026-12-20 to 2026-12-22

### Added
- Wayland/X11 AppImage with AppStream metadata, icons, and CI caching.
- On-demand portable Zig download when no system compiler is found.
- RecompLauncher `--game` and headless `--prepare` support.
- Improved jump table bounds detection (`UBFM`).

### Fixed
- World map, trees, and white coastal foam rendering.
- Async/warm shader patch consistency and indirect draw guards.
- Steam Deck `lz4` mismatch, paths with spaces, and incremental sync deleting updated files.

## [0.1.0 – 0.1.1] - 2026-12-20

### Added
- Initial public release: static x86-64 runtime, isolated game library, pre-boot ImGui launcher, Linux AppImage, `XDG_DATA_HOME` storage, and RecompLauncher manifest.
- GitHub Actions CI release workflow on Ubuntu 24.04.
- Core HLE support: `snprintf` float formatting, `__dynamic_cast`, `rwlock` hash table, `MultiWait`, `ExecuteProgram`, SDL2 5.1 → stereo audio, FFmpeg VP9 cutscenes, crash handler, clean shutdown, and `F1` overlay with LayeredFS mods.
- Vulkan swapchain color accuracy, borderless fullscreen, window resolution selector, and fire shader LOD fix.
