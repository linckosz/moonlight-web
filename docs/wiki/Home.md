# MoonlightWeb — Technical Wiki

> **Stream your PC games from any browser.** MoonlightWeb is a C++/Qt server installed on the gaming PC: it **captures and encodes that machine itself** and relays video/audio/input to any modern browser over WebRTC. It is also a full GameStream client, so [Sunshine](https://github.com/LizardByte/Sunshine), Wolf and MultiSeat hosts are paired and streamed from the same page. Nothing to install on the client — just a URL.

This wiki is the canonical technical documentation for contributors and for AI coding agents. It only covers what is committed to this repository. Every chapter is self-contained, cross-linked, and written so that both a human developer preparing a pull request and an LLM ingesting the repo can build an accurate mental model of the system.

## How to read this wiki

- **New contributor?** Read [Overview](01-Overview.md) → [Architecture](02-Architecture.md) → the chapter that matches the area you want to change, then [Build, CI & Testing](11-Build-CI-Testing.md) before opening a PR. Forking to add a feature? Let Claude Code set up a **LAN-only** dev environment for you with [`CLAUDE-LAN-DEV-SETUP.md`](../../CLAUDE-LAN-DEV-SETUP.md) — no VM, no domain, no Internet access ([§11.1bis](11-Build-CI-Testing.md#111bis-lan-only-development-environment-for-a-fork)).
- **AI agent?** Start with [Architecture](02-Architecture.md) (component map + data flow), then [Settings Reference](07-Settings-Reference.md) and [REST API](08-REST-API.md) (the machine-readable contracts). The [Agentic Coding](12-Agentic-Coding.md) chapter describes the harness this repo ships for AI coding agents; the house rules are in `AGENTS.md` at the root.
- **Running the server side?** Go straight to [Infrastructure Stack](10-Infrastructure-Stack.md) — the introduction server, the entry page, STUN and DNS, on one VM.

## Table of contents

| # | Chapter | What it covers |
|---|---------|----------------|
| 1 | [Overview](01-Overview.md) | The product from the User and Administrator point of view, with screenshots |
| 2 | [Architecture](02-Architecture.md) | System diagram, tech stack & rationale, repository layout, browser ↔ MoonlightWeb ↔ host exchange |
| 3 | [Backend](03-Backend.md) | C++/Qt server: modules, code architecture, HTTP/HTTPS server, session lifecycle |
| 4 | [Frontend](04-Frontend.md) | Vanilla JS app: views/overlays, renderers, audio pipeline, input, i18n |
| 5 | [Streaming & Transports](05-Streaming-and-Transports.md) | Transport fallback chain, video/audio/input mechanics, canvas vs `<video>`, HDR limitations, workarounds |
| 6 | [Security](06-Security.md) | Auth (PIN/certificate/host-key), sessions, rate limiting, TLS, the pairing signature that keeps the introduction server out of the middle, the versioned internet consent |
| 7 | [Settings Reference](07-Settings-Reference.md) | Every `server.json` key, `.env` variables, build-time embedded secrets |
| 8 | [REST API](08-REST-API.md) | Every HTTP endpoint and WebSocket surface exposed by the server |
| 9 | [Installers & Packaging](09-Installers-and-Packaging.md) | Windows (Inno Setup, SignPath, not in effect yet), macOS (.pkg, Homebrew cask), Linux (.deb/.rpm/AppImage, signed APT/DNF repositories, AUR), Docker images on GHCR, services, auto-update |
| 10 | [Infrastructure Stack](10-Infrastructure-Stack.md) | The one public VM: introduction server, bootstrap entry page, STUN, authoritative DNS, update relay & censuses — Docker stack, installer, manual steps |
| 11 | [Build, CI & Testing](11-Build-CI-Testing.md) | CMake build, GitHub Actions pipelines, test suites and coverage gates |
| 12 | [Agentic Coding](12-Agentic-Coding.md) | The harness for AI-assisted work: orchestrator, sub-agents, skills, working paths, pull request structure, AI policy, guardrail |
| 13 | [Roadmap & Constraints](13-Roadmap-and-Constraints.md) | Known remaining work, current constraints, improvement leads |
| 14 | [Conclusion](14-Conclusion.md) | Design philosophy summary and pointers |
| 15 | [Client Presentation Benchmarks](15-Client-Presentation-Benchmarks.md) | The measurements behind the client defaults: Canvas2D vs WebGL2 vs WebGPU vs `<video>`, Enhancer algorithms, HDR routing, 4:4:4 |
| 16 | [Auto Bitrate Benchmarks](16-Auto-Bitrate-Benchmarks.md) | Picture quality and latency against bitrate: NVENC and AMF, ten resolution and frame rate combinations, the measurements behind the Auto bitrate |
| 17 | [Learned Auto Ceiling](17-Learned-Auto-Ceiling.md) | How many pixels a second Auto asks of each machine: the rungs, climbing and falling, the browser's guard, the memory and its switch, and the benches behind them |
| 18 | [Command Line](18-Command-Line.md) | Every option of `moonlightweb`: how a run behaves, the commands to the server running on this machine, the tools, and the internal ones |

## Project at a glance

| | |
|---|---|
| **License** | GPL-3.0 (© 2026 Bruno Martin) |
| **Server platforms** | Windows x64/ARM64, Linux x64, macOS arm64, Docker (linux/amd64 + linux/arm64) |
| **Client platforms** | Any modern browser (Chrome, Edge, Safari — desktop & mobile) |
| **Backend** | C++17 / Qt 6.11, `moonlight-common-c`, `libdatachannel`, `miniupnpc`, `qmdnsengine`, OpenSSL 3 |
| **Frontend** | Vanilla JS (ES6 modules, no build step), WebCodecs, WebGPU, AudioWorklet, WebRTC |
| **Build system** | CMake (single canonical build system; qmake removed) |
| **Repository root** | `backend/` (server), `frontend/` (web app), `bootstrap/` (entry page), `deploy/powerdns/` (infrastructure stack), `website/` (landing page), `.github/` (CI), `scripts/`, `docs/` |

## Conventions used throughout

- File references are repo-relative, e.g. `backend/src/streaming/Session.cpp`.
- "Host" = the machine being streamed — this one through the native engine, or a paired GameStream host (Sunshine, Wolf, MultiSeat). "Server" = the MoonlightWeb process. "Client" = the browser.
- Code comments in the repo are always English; commit messages follow [Conventional Commits](https://www.conventionalcommits.org/).
