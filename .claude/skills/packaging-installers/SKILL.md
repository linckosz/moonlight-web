---
name: packaging-installers
description: How MoonlightWeb is shipped - Windows, macOS and Linux installers, package channels, Docker image, service and autostart modes, the bootstrap/ entry page, the version source, what each workflow produces. Load it before touching an installer, a package script, the Dockerfile or a release workflow.
user-invocable: false
---

# Packaging and installers

Every platform gets a native installer built by CI from the same commit, in two editions
(PROD and DEV) that install side by side. Nothing here is built on a contributor's machine
for release: a `v*` tag runs the pipeline, and the files below are its inputs. They run with
administrator or root rights on other people's machines.

## Map

| Path | Owns |
|---|---|
| `backend/installer/moonlightweb.iss` | The Windows installer (Inno Setup): pages, tasks, update mode, silent install, uninstall |
| `backend/installer/drivers/vdd/`, `vhid/` | Driver packages bundled by the x64 installer, committed as binaries; `vdd` files are pinned by SHA-256 in `backend/src/backend/VirtualDisplay.h` |
| `backend/installer/macos/` | `build-pkg.sh` (the `.pkg`), `plugin/` (the installer pane), `scripts/postinstall`, `distribution.xml`, `resources/`, `test-pkg.sh` (CI install check) |
| `backend/packaging/linux/make-packages.sh` | `.deb` and `.rpm` from the AppDir, with their postinst and prerm |
| `backend/packaging/linux/make-repo.sh` | The signed APT and DNF repository tree |
| `backend/packaging/linux/moonlightweb-launch.c`, `moonlightweb-kms.c` | The capability launcher that the unit and `/usr/bin/moonlightweb` start, and the KMS helper |
| `backend/packaging/linux/moonlightweb-update`, `top.moonlightweb.update.policy` | The package upgrade a desktop session may run through `pkexec` |
| `backend/packaging/linux/*.metainfo.xml`, `make-metainfo.sh` | AppStream metadata for software centres |
| `backend/packaging/systemd/moonlightweb.service` | The headless unit (`MW_SERVICE=1`, restart on failure only) |
| `backend/packaging/launchd/com.moonlightweb.server.plist` | The macOS root daemon alternative |
| `backend/packaging/windows/install-service.bat`, `uninstall-service.bat` | A session-0 service through NSSM |
| `backend/packaging/moonlightweb.desktop` | The menu entry template |
| `backend/packaging/aur/`, `backend/packaging/homebrew/moonlightweb.rb` | Templates with `@MW_VERSION@` / `@MW_SHA256@`, rendered by CI and pushed to the AUR and to the Homebrew tap |
| `Dockerfile`, `.dockerignore`, `docker/` | The two-stage Debian image, its allowlist context, `entrypoint.sh`, host-network and bridge compose files, `docker/README.md` |
| `bootstrap/` | The entry page of the introduction server: `index.html`, `sw.js`, `v1/*.js`, and `v1/interfaces/<version>.json`, one list of file digests per release |
| `backend/src/common/Edition.h` | Every name that differs between PROD and DEV (`-DMW_EDITION=dev`) |
| `backend/src/Autostart.h`, `AutostartEntry.h` | Start at login, read back from the OS each time it is shown |

## Version and release

- The version is not written in a source file. `backend/CMakeLists.txt` takes
  `-DMW_VERSION=x.y.z`, else derives it from the last git tag, else reports `0.0.0-dev`.
  The `#define MyAppVersion` default in `moonlightweb.iss` is only a fallback.
- A release is a pushed `v*` tag. It triggers `ci.yml`, which gates on quality and tests
  and then calls the packaging workflows. Before the tag: `README.md` is promoted
  (`bash scripts/promote-readme.sh`) and the release's interface list exists in
  `bootstrap/v1/interfaces/` (`node scripts/interface-list.mjs build <version> --ref HEAD`).
  Both are checked by CI on the tag.

| Workflow file | Name | Triggers | Produces |
|---|---|---|---|
| `.github/workflows/ci.yml` | CI | pull request, `v*` tag, manual | Gates: `frontend`, `interface-lists`, `scaler-lab`, `quality-cpp-format`, `quality-cppcheck`, `test-backend`; then calls `package` and, on a tag, `docker` |
| `.github/workflows/release.yml` | release | called by CI, manual | Installers for Windows x64 and ARM64, Linux x64 (AppImage, `.deb`, `.rpm`), macOS arm64 (`.pkg`); on a tag, the GitHub Release, the Homebrew cask, the APT/DNF tree and the AUR package |
| `.github/workflows/docker.yml` | Docker | called by CI, manual, pull request on the image's own files | The multi-arch image on GHCR (build only on a pull request) |
| `.github/workflows/pages.yml` | bootstrap-pages | `v*` and `srv-*` tags, manual | `bootstrap/` published to GitHub Pages, with its digests in the run summary |
| `.github/workflows/bootstrap-watch.yml` | bootstrap-watch | every 6 hours, manual | A comparison of the live entry page with the published copy |
| `.github/workflows/build-asan.yml` | Build + AddressSanitizer (Windows) | manual | An instrumented build |

## Invariants

- **Asset names are a contract with the updater.** `UpdateChecker` picks a release asset
  by its suffix (`win-x64.exe`, `win-arm64.exe`, `.deb`, `.rpm`, `.AppImage`,
  `macos-arm64.pkg`). Renaming an artifact in `release.yml` or in `moonlightweb.iss`
  breaks updates of every installed copy. The updater code belongs to
  `network-reachability`; pinned by `backend/tests/test_update_checker.cpp` and
  `test_update_apply.cpp`.
- **No elevated task runs anything a user can write.** The Windows scheduled tasks run the
  installed executable with a fixed argument; an update is copied to an administrators-only
  folder and checked (size, SHA-256, and the Authenticode signer on a signed build,
  `backend/src/network/Authenticode.h`) before it runs. See wiki 9.1 and 9.5.
- **PROD and DEV never share a name.** Service, task, package, unit, firewall rule, bundle
  id, ports and state folder all come from the edition. A new system-visible name is added
  to `Edition.h` for both, and each package removes only what it added.
- **Exit code 0 means a voluntary quit and is never restarted** (systemd `on-failure`,
  launchd, NSSM). Do not make a supervisor restart on success.
- **An installer answers no question for the user.** Internet access stays off unless the
  page was accepted or the command line says so; a silent update keeps what the machine
  had. Autostart shows what the OS holds now, not what the last install chose.
- **No secret in an installer, an image layer or a log.** Service credentials are compile
  definitions supplied by CI; in the `Dockerfile` they are build-stage `ARG`s only. Never
  move them to the runtime stage or to an `ENV`.
- **Nothing personal inside a shipped file.** No home-directory path, machine name or
  account name in a binary, a driver package, an archive, a template or a default config.
  A committed binary is searched for such strings before it is proposed (`publish-gate`).
- **`bootstrap/` bytes are published with their digests and compared with the live site.**
  A list in `bootstrap/v1/interfaces/` is generated by `scripts/interface-list.mjs`, never
  edited by hand; a list that differs from its tag fails the `interface-lists` job.
- **Templates are edited here, never in the tap or the AUR repository**: the release job
  overwrites those copies. The AUR `.SRCINFO` stays tab-indented and in step with
  `PKGBUILD`, and its dependency set in step with `make-packages.sh`.

## Known traps

- Windows code signing is designed but **not in effect**: published installers are
  unsigned for now (wiki 9.1, "Code signing"). Do not write that a build is signed.
- The macOS `.pkg` is not notarized, and its permissions hang on the code signature's
  designated requirement, not on the bundle id (wiki 9.2).
- In a container the server is PID 1, so `docker/entrypoint.sh` removes the
  single-instance lock on every start, and merges `MW_HTTP_PORT`, `MW_HTTPS_PORT` and
  `MW_UPNP` into `server.json` on every start rather than once (wiki 9.3bis).
- `.dockerignore` is an allowlist. A new top-level directory the image needs must be
  added there; `git describe` cannot run in the build, hence the `MW_VERSION` build
  argument.
- A workflow called from `ci.yml` cannot hold more permissions than the calling job
  grants: a scope added in `release.yml` or `docker.yml` and not in `ci.yml` ends the run
  with `startup_failure` and no job log (wiki 11.3).
- The files excluded from the installed `frontend/` are listed twice: the `install()` rule
  in `backend/CMakeLists.txt` and `isDevOnly()` in `StaticFileHandler.cpp`.
- An XML comment in the metainfo file may not contain `--`; `apt-ftparchive` must not be
  given `--arch` (wiki 9.3).
- The Windows installer carries its own translations (`[Languages]`, `[CustomMessages]`).

## Before you change it

1. Read the matching section of `docs/wiki/09-Installers-and-Packaging.md` and the header
   of the script: each workaround is explained there.
2. Ask for a security review (agent `security-reviewer`, skill `security-checklist`), and
   keep the change in its own pull request.
3. Unit suites that cover packaging logic: `test_update_apply.cpp`,
   `test_update_checker.cpp`, `test_driver_package.cpp`, `test_virtual_display.cpp`,
   `test_autostart_entry.cpp`, `test_edition.cpp`, `test_launch_env.cpp`,
   `test_relaunch_script.cpp`, `test_privileged_place.cpp` (in `backend/tests/`).
4. An installer is proven by a CI run and an install on a real machine: `package` is
   skipped on pull requests, so say which platforms were installed, upgraded and
   uninstalled, and which were not. Unverified is written "not tested".

## Read more

- `docs/wiki/09-Installers-and-Packaging.md` (all sections; 9.4bis for editions, 9.5 for
  the workarounds), `docs/wiki/11-Build-CI-Testing.md` 11.2 to 11.3bis.
- `docker/README.md`; `docs/wiki/10-Infrastructure-Stack.md` for the entry page's host.
- Skills: `security-checklist`, `ci-triage`, `source-build`, `network-reachability`,
  `native-host`, `publish-gate`.
