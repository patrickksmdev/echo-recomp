# echo-recomp — STATUS

Updated: 2026-12-28

Current snapshot of the project. See [CHANGELOG.md](CHANGELOG.md) for release history, [AGENTS.md](AGENTS.md) for rules and build commands, and local `TODO.md` (gitignored) for short-term scratch notes.

## Overview
- **Target:** *Final Fantasy Resonance* (USA, Europe) `[0100606026F12000][v65536]`, Switch v1.0.1 (UE5).
- **Platforms:** Linux x86-64 (AppImage) and Windows x86-64 (`.zip`), both on RecompLauncher.
- **Artifacts:** host binary `build/echo_recomp` / `echo_recomp.exe` (zero game code) + recompiled library `libecho_game.so` / `echo_game.dll`.
- **License:** `GPL-3.0-or-later`.

## Current state
- **Gameplay:** Chapter 1 completed in full (including all sidequests) with no bugs on Linux x86-64 (Wayland / X11 + Vulkan).
- **Jump tables:** `5,906 / 5,937 (99.5%)` resolved (`31` remaining).
- **Build & launcher:** clean CMake build; pre-boot ImGui launcher with incremental builds, NSO0 Build ID check, `.nup` + read-only DLC support, portable Zig download fallback, and rotating automatic save backups.
- **Graphics & performance:** Vulkan (NVN-over-Vulkan) backend with Wayland/X11 swapchains, borderless fullscreen, Switch-accurate post-tonemap, UE5 internal resolution scaling (`Auto`, `75%`–`200%`), FSR 1 with sharpness control, `FPS Limit` (`Auto` to `Unlimited`, >60 experimental), and top-right Performance Overlay.
- **Audio & video:** SDL2 `AudioOut` (5.1 → stereo downmix) and FFmpeg VP9 cutscene decoding.
- **Input & UI (`F1` overlay):** `Video`, `Audio`, `Gameplay`, `Input`, `Fixes`, and `Mods` tabs with full controller navigation, dynamic button icons/layout (Nintendo, PS5, PS4, Xbox/PC), native rumble, live keyboard/controller remapping, and QoL toggles (encounter rate, battle cursor memory, EXP/Gil/Vision XP multipliers).
- **Modding:** unified mods directory supporting LayeredFS, lazy mini-UE4SS (LuaJIT 2.1, MogHub + `MOD HOTKEYS` editor), native plugins (ABI v1), SPIR-V shader overrides, and declarative data/rodata patches.

## Open items (high level)
1. **Remaining jump tables (`31 / 5,937`):** fix as targeted cases if encountered past Chapter 1, or via future CFG/Unicorn analysis.
2. **Native `2560x1440` output:** Slate/UI and the 3D viewport currently remain at `1920x1080` above `f_7102f1a090`.
3. **Playthrough validation beyond Chapter 1:** identify and fix any late-game crashes, visual bugs, or unresolved jump tables.
