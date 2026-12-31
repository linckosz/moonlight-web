---
name: source-build
description: How to build the MoonlightWeb server from source on Windows, Linux and macOS - prerequisites, the build scripts, the environment they need, and the build errors seen most often with their fix. Load it before building, or when a build fails.
user-invocable: false
---

# Building from source

CMake is the only build system. The frontend has no build step.

## Before the first build

- Toolchain and versions: `CONTRIBUTING.md` section 1. A full guided setup for a fork,
  including installing the tools, is `CLAUDE-LAN-DEV-SETUP.md` sections 2 to 5.
- Never install software, change the firewall or ask for elevation without the user's
  agreement. Say what is missing and let them decide.
- Submodules must be present: `git submodule update --init --recursive`. The build scripts do
  it on first run. A fresh git worktree needs it too.

## Build

```bash
# Windows (MSVC): finds VS 2022 and Qt, configures Ninja, builds Release
cmd //c backend/build_msvc.bat

# Linux / macOS
./backend/build.sh
```

The binary lands in `build/` (`build\MoonlightWeb.exe` on Windows).

| Variable | Use |
|---|---|
| `QTDIR` or `CMAKE_PREFIX_PATH` | where the Qt 6.11 kit is, when it is not found by itself |
| `BUILD_JOBS` | caps the parallel compile on a small machine (`2`, or `1`) |
| `MW_LAN_ONLY=1` | set in the build environment of a fork: compiles the LAN-only mode into the binary. See `CLAUDE-LAN-DEV-SETUP.md` section 5 |

A build takes minutes and its output is long. Send it to a file under `.claude/handoffs/` and
read back the end of it and the first error.

## Rules

- Build in the checkout's own `build/`. Do not configure a second platform in a tree another
  build uses.
- A running `MoonlightWeb.exe` locks the file: stop the development instance **you started**
  before rebuilding. Never stop an installed MoonlightWeb.
- On a fork, every configure must have `MW_LAN_ONLY=1` in its environment: the script
  reconfigures each time, and a configure without it drops the mode.
- A build that succeeds proves the code compiles on this platform only. Say which one.

## Common failures

The full table is `CLAUDE-LAN-DEV-SETUP.md` section 13. The ones met most often:

| Symptom | Cause and fix |
|---|---|
| Qt 6.11 not found, or `Qt6WebSockets` missing | `QTDIR` unset, or a kit without the WebSockets module |
| Visual Studio C++ toolset not found | Build Tools installed without the C++ workload |
| `C1060: compiler is out of heap space`, or the machine freezes | too many compilers at once: set `BUILD_JOBS` |
| `LNK1104: cannot open file '…MoonlightWeb.exe'` | the development instance is running |
| `Qt6Core.dll was not found` at launch | Qt runtime not deployed next to the binary |
| Empty submodule directories, missing headers | submodules not initialised in this worktree |

## Other builds

- Tests have their own build: see the `pr-gate` skill.
- Installers, packages and the container image are built by CI, not locally: wiki chapters 09
  and 11. Do not try to reproduce packaging on the user's machine unless they ask.
- An AddressSanitizer build exists as a CI workflow run on demand (`build-asan.yml`).
