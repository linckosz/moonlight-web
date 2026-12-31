---
paths:
  - "backend/packaging/**"
  - "backend/installer/**"
  - "Dockerfile"
  - ".dockerignore"
  - "docker/**"
  - "bootstrap/**"
---

# Packaging rules

- These files run with administrator or root rights on other people's machines. Any change
  gets a security review (agent `security-reviewer`) and is its own pull request.
- Do not rename a release asset: the installed updater picks it by its name suffix.
- An elevated task or helper runs only the installed executable with fixed arguments,
  never a file or a path a user can write.
- PROD and DEV share no system-visible name (service, task, package, unit, firewall rule,
  bundle id, port, state folder). Take names from `backend/src/common/Edition.h`; a
  package removes only what it added.
- Exit code 0 is a voluntary quit: no supervisor restarts it.
- An installer answers nothing for the user: Internet access stays off unless accepted,
  and an update keeps what the machine had.
- No secret in an installer, an image layer, an `ENV` or a log. Service credentials stay
  build-stage `ARG`s in the `Dockerfile`.
- Nothing personal in a shipped file: no home-directory path, machine or account name,
  including inside a committed binary or driver package.
- `bootstrap/` is published with its digests and compared with the live site. Never
  hand-edit `bootstrap/v1/interfaces/*.json`: `scripts/interface-list.mjs` writes them.
- Edit the Homebrew and AUR templates here, never the published copies.
- Windows installers are not signed for now. Never state that a build is signed, tested or
  installed on a platform where that was not seen.

For depth, load the `packaging-installers` skill. Before proposing a change here, load the
`security-checklist` skill.
