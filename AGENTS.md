# AGENTS.md — echo-recomp

Guidelines and invariants for AI coding agents working in this repository.

## Project Context
- **Repository:** `/games/ffr-recomp/echo-recomp` (Echo Recomp / `echo-recomp`)
- **Goal:** Static x86-64 recompilation (**Linux & Windows**) of *Final Fantasy Resonance* (USA, Europe) `[0100606026F12000][v65536]`, Switch v1.0.1 (UE5).
- **Host binary:** `build/echo_recomp` (Linux) / `echo_recomp.exe` (Windows, zero game code)
- **Recompiled library:** `build/libecho_game.so` (or `$NIER_DATA/libecho_game.so` on AppImage) / `echo_game.dll` (Windows)
- **License:** `GPL-3.0-or-later`
- **Modding & platform boundaries:**
  - Platform-specific code belongs behind `runtime/src/plat.h` (`plat_posix.c`, `plat_win.c`, `crash_posix.c`, `crash_win.c`, `launcher_posix.cpp`, `launcher_win.cpp`).
  - Shared UE5 offsets live in `runtime/src/ue5_layout.h`.
  - Deep modding interfaces (native plugin ABI v1, SPIR-V shader overrides, declarative `patches/*.ini`) are documented in `docs/MODDING_DEEP.md`.

## Hard Rules
- **No game assets in git:** Never copy, stage, or commit extracted game files (`/games/ffr-recomp/game`, `.xci`, `.nsp`, `.nup`, `exefs/`, `romfs/`, `prod.keys`).
- **Never hand-edit `generated/*.c` for permanent fixes:** Fix jump tables, hooks, or code generation in `tools/` (`gen.py`, `fix_jumptables.py`, etc.) or `runtime/` so both local builds and distributed packages receive them.
- **Defensive pointer & data checks:** Validate guest/UE5 pointers (e.g., `ue5_ptr_ok()`, `GUObjectArray` liveness) before dereferencing in runtime hooks or `ue4ss_mini.c` to avoid post-GC or battle/menu-transition crashes.
- **Preserve modding & save invariants:**
  - Keep `enabled.txt` as the single bidirectional source of truth for UE4SS Lua mods (`disabled_mods.txt` applies to LayeredFS only; MogHub `kind == 3` plugins use `MogHub/config.ini` `[Plugins]`).
  - Keep `ECHO_UE4SS=0`, `ECHO_PLUGINS=0`, `ECHO_PATCHES=0`, and `ECHO_NO_SAVE_BACKUP=1` working as safety kill-switches.
  - Preserve automatic rotating save backups (`$NIER_DATA/saves_backup/YYYYMMDD_HHMMSS/`, last 5) and strict original-byte verification in `patch_loader.c`.
- **Keep cross-platform builds clean:** Keep guest `long` and `off_t` at 64 bits on all hosts and avoid breaking either Linux or Windows compilation.
- **Keep ABIs backwards-compatible:** Do not remove or reorder fields in `runtime/src/echo_plugin.h` (`ECHO_PLUGIN_ABI`) or `runtime/src/gamelib.h` (`ECHO_GAMELIB_ABI`) without bumping the ABI version.
- **Know when `libecho_game` must be rebuilt:** Changes to `tools/gen.py` or code-gen hooks do not take effect until `libecho_game.so` / `echo_game.dll` is regenerated and rebuilt (not just `cmake --build` on the host binary).

## Documentation Workflow
Keep committed repository docs (`STATUS.md`, `CHANGELOG.md`, `README.md`, `AGENTS.md`) and commit messages in **English**. Keep each file strictly scoped to one role to prevent drift:
- **`STATUS.md` (present):** Concise snapshot of the current state (what works today, jump table metrics, high-level open items). Update only when current state or metrics change. Do not add commit hashes or closed milestone logs here.
- **`CHANGELOG.md` (past):** Historical record of releases and notable changes in [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) format (`Added` / `Changed` / `Fixed`). Record completed changes under `## [Unreleased]` (or the release version when tagging).
- **`TODO.md` (future, local gitignored):** Short-term scratch backlog, validation items, and discarded ideas (optional — may not exist in fresh clones; never commit it). Remove `[x]` items once they are recorded in `CHANGELOG.md` / `git log`.
- **`README.md`:** User-facing overview, setup, and usage.

## Build & Verification
```bash
# Build
cmake --build /games/ffr-recomp/echo-recomp/build -j$(nproc)

# Run on desktop with log saved
cd /games/ffr-recomp/echo-recomp
./build/echo_recomp > /tmp/echo.log 2>&1

# Headless run with in-game frame dump
cd /games/ffr-recomp/echo-recomp
SDL_VIDEODRIVER=dummy NIER_DATA=/tmp/nvn_data ECHO_AUTO_INPUT=1 ECHO_DIAG_SKIP=1 ECHO_TRACE_FRAME=ingame timeout -k 3 75s ./build/echo_recomp > /tmp/echo_headless.log 2>&1
# Build and run an individual test target (EXCLUDE_FROM_ALL)
cmake --build /games/ffr-recomp/echo-recomp/build --target plat_test && /games/ffr-recomp/echo-recomp/build/plat_test
```
- When changing `runtime/` or `tools/` code, rebuild and run the relevant automated test targets in `tools/tests/` (`plat_test`, `hle_test`, `hle_libc_test`, `hle_fs_test`, `launcher_build_test`, `launcher_nup_test`, `nup_reader_test`, `pad_style_test`) when applicable.
- For in-game UI, input, mod, or hook changes, note clearly what was verified in-game vs. only compiled/headless-tested (and on which platform: Linux vs. Windows).
- When committing changes, always split them into separate, focused commits by feature/fix without asking how to group them. Do not push changes unless explicitly asked.
