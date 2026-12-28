# Contributing to echo-recomp

Thanks for helping out! This guide keeps things simple — for build instructions see [README.md](README.md), and for technical rules and test commands see [AGENTS.md](AGENTS.md).

## Keep Game Files Out

Never commit or attach game files, keys, or generated game code (`exefs/`, `romfs/`, `.xci`, `.nsp`, `.nup`, `prod.keys`, `generated/*.c`, or dumps/saves). Issues or pull requests containing them will be closed and removed.

## Reporting Bugs

A good bug report makes it much faster to fix the issue. Please include:

- Your OS (Linux distro or Windows version), GPU, and driver version
- The release tag or commit hash
- Steps to reproduce (where it happened and whether mods were enabled)
- Relevant logs (`stdout`/`stderr`, `crash.log`, or `$NIER_DATA/launcher.log`)

If you use mods, please double-check with `ECHO_UE4SS=0`, `ECHO_PLUGINS=0`, and `ECHO_PATCHES=0` to confirm the issue is in `echo-recomp` itself.

## Submitting Pull Requests

- **Keep PRs small and focused** on one fix or feature.
- **Fix the root cause:** don't hand-edit `generated/*.c`; change the generator or runtime instead.
- **Don't break the other platform:** `echo-recomp` targets both Linux and Windows.
- **Say what you tested:** note whether you verified the change in-game, via headless run, or compile-only (and on which OS).
- **Update docs when it matters:** write committed docs and commit messages in English, and add user-facing changes under `## [Unreleased]` in [CHANGELOG.md](CHANGELOG.md).

For modding interfaces (native plugins, shader overrides, declarative patches), see [docs/MODDING_DEEP.md](docs/MODDING_DEEP.md).

## License

Contributions are licensed under the **[GPL-3.0-or-later](LICENSE)** license.
