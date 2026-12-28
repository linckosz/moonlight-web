# Contributing to Moonlight‑Web

Thanks for wanting to contribute! This guide covers everything you need to build
the project from source, run the tests, and open a pull request.

Cross‑platform build via **CMake** — the single, canonical build system (qmake
removed). CMake also generates `compile_commands.json` for clangd / IDEs.

> **Contributing with an AI agent:** this repository ships a harness for
> **Claude Code (Opus)**. Start `claude` at the root of your fork and say what you
> want in your own words; it plans with you, writes the change, runs the gates and
> prepares the pull request. See [Contributing with the harness](README.next.md#contributing-with-the-harness)
> and [wiki chapter 12](docs/wiki/12-Agentic-Coding.md).
>
> **No build environment yet?** Ask it: *“Read CLAUDE-LAN-DEV-SETUP.md and set up
> my LAN-only dev environment.”* [`CLAUDE-LAN-DEV-SETUP.md`](CLAUDE-LAN-DEV-SETUP.md)
> sets up the toolchain, the build and a running instance reached by IP,
> **LAN‑only**: no VM, no Docker, no domain, and no contact with the project's
> rendezvous or DNS servers (`MW_LAN_ONLY=1`).

---

## 1. Install the toolchain

**All platforms**

| Tool | Why | Link |
|---|---|---|
| **Git** | clone + submodules | <https://git-scm.com/downloads> |
| **CMake ≥ 3.21** | build system | <https://cmake.org/download/> |
| **Ninja** | build generator | <https://ninja-build.org/> (bundled with VS / Qt) |
| **Qt 6.11** | Core, Network, **WebSockets** | <https://www.qt.io/download-qt-installer-oss> |
| **Node.js 22** | frontend lint / format / tests | <https://nodejs.org/> |

**Windows (additional)**

| Tool | Notes | Link |
|---|---|---|
| **Visual Studio 2022** (Community) | install the **“Desktop development with C++”** workload (MSVC v143, Windows SDK, CMake & Ninja components) | <https://visualstudio.microsoft.com/downloads/> |
| **OpenSSL 3.x** | already **bundled** in `backend/libs/windows/` — nothing to install | — |
| **OpenCppCoverage** (optional) | backend test coverage % | <https://github.com/OpenCppCoverage/OpenCppCoverage/releases> |

In the **Qt online installer**, select **Qt 6.11.0 → MSVC 2022 64‑bit** (or your
platform's kit) and the **Qt WebSockets** module. Default install path expected by
the build script: `C:\Qt\6.11.0\msvc2022_64` (override with the `QTDIR` env var).

**Linux** — `sudo apt install build-essential cmake ninja-build pkg-config libssl-dev`, plus Qt 6.11 (online installer or `aqtinstall` with the `qtwebsockets` module).
**macOS** — `brew install cmake ninja openssl@3 pkg-config`, plus Qt 6.11 (`clang_64`).

---

## 2. Clone & build

```bash
git clone https://github.com/linckosz/moonlight-web.git
cd moonlight-web
git submodule update --init --recursive   # moonlight-common-c, qmdnsengine, libdatachannel...

# Windows (MSVC) — detects VS 2022 + Qt, configures Ninja, builds Release:
cmd //c backend/build_msvc.bat
# Linux / macOS — same, via CMake (Ninja if available):
./backend/build.sh
#   …or the raw CMake call the scripts wrap:
#   cmake -S backend -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j

./build/MoonlightWeb   # Windows: build\MoonlightWeb.exe → open https://localhost
```

Both scripts auto‑init the git submodules on first run and put the binary in `build/`.

> If CMake can't find Qt, pass `-DCMAKE_PREFIX_PATH=<your Qt kit path>` (or set `QTDIR`), e.g. `C:/Qt/6.11.0/msvc2022_64`.

---

## 3. Build in Qt Creator (optional)

1. **File → Open File or Project…** and select **`backend/CMakeLists.txt`**.
2. In the **Configure Project** screen, tick the **Desktop Qt 6.11.0 MSVC2022 64‑bit** kit (untick others).
3. Set the build configuration to **Release** (or **RelWithDebInfo** to debug).
4. If Qt isn't auto‑detected: **Tools → Options → Kits**, point the kit's Qt version to your install.
5. Pick the **`MoonlightWeb`** run target, then **Build (Ctrl+B)** / **Run (Ctrl+R)**.

---

## 4. Frontend tooling & tests

The frontend is **Vanilla JS — no build step**, but it has lint/format/test tooling:

```bash
cd frontend
npm install
npm run check    # prettier + eslint (PR gate)
npm test         # Vitest unit tests
```

Run the **full non‑regression gate** (frontend Vitest + backend Qt Test/coverage)
before a PR:

```bash
bash scripts/run-tests.sh
```

---

## 5. Open a pull request

- **Branch** from `main`, keep changes focused on one domain (backend **or** frontend **or** config).
- **Commit messages** follow **[Conventional Commits](https://www.conventionalcommits.org/)** — e.g. `feat(stream): …`, `fix(webrtc): …`, `build:`, `ci:`, `docs:` (see the git history for the style).
- Make sure `bash scripts/run-tests.sh` and `npm run check` pass.
- **Your commits publish your name and e-mail address.** To keep your address private, set GitHub's `noreply` address (GitHub → Settings → Emails) with `git config user.email` before your first commit.
- **README**: edit [`README.next.md`](README.next.md), not `README.md`. `README.md` describes the latest release; the draft replaces it when the next one is tagged (`bash scripts/promote-readme.sh`, checked by CI on the tag). The [wiki](docs/wiki/) follows `main` directly.
- Open the PR against **`main`** and fill in the [template](.github/pull_request_template.md): what, why, how it was tested, a screenshot for UI changes, AI assistance.
- **Do not touch the agent harness** (`AGENTS.md`, `CLAUDE.md`, `.claude/`, `.github/`) in a feature or a fix. A check fails on such a pull request, and only the maintainer can merge over it. A harness change is its own pull request ([wiki §12.13](docs/wiki/12-Agentic-Coding.md#1213-changing-the-harness)).

---

## AI assistance

Using an AI tool to contribute is welcome. Three rules:

1. **Say so.** State in the pull request which tool and model helped, and for what. Add a trailer to the commits it helped write, for example `Assisted-by: Claude Code (Claude Opus)`.
2. **You answer for the code.** Read and understand every line you propose, and be able to explain it. The author of a pull request is a person, never a tool.
3. **Tested by you.** Say what you ran and what you saw. “The agent says the tests pass” is not a test report.

If you cannot explain a change yet, ask first: a pull request its author cannot explain will not be merged.

---

## Code style

- Clean, simple, robust — avoid over‑engineering.
- **Comments in code: always in English**, concise (1–2 lines max).
- Backend: C++17 / Qt 6.11. Frontend: Vanilla JS (ES6 modules), no framework.

---

## DNS stack (rendezvous server)

Reaching a machine from outside its LAN goes through the rendezvous server,
which lives on a domain you own. [`deploy/powerdns/`](deploy/powerdns/) ships a
turnkey Docker stack (dnsdist + PowerDNS + Caddy) that serves it — and that
still answers for the per-instance sub-domains v0.2.x clients registered.
Sub-domains registered by v0.2.x are not cut off before January 2027. After
that, each one keeps working until its current certificate expires. Nothing in
the app writes to it any more.

Install on a small Linux VM with `sudo ./install.sh`, open ports 53 (UDP/TCP),
80 and 443, register your nameservers at your registrar, then point the app at
it with `MW_DOMAIN` in its `.env`. See
[`deploy/powerdns/README.md`](deploy/powerdns/README.md).
