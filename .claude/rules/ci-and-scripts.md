---
paths:
  - ".github/**"
  - "scripts/**"
  - "backend/scripts/**"
  - "frontend/scripts/**"
  - "backend/*.sh"
  - "backend/*.bat"
  - "backend/tests/*.bat"
  - "backend/tests/*.ps1"
  - "deploy/**/*.sh"
  - "website/install.sh"
---

# CI and script rules

- These files run on other people's machines or on other people's pull requests. A change
  gets a security review (agent `security-reviewer`) and is its own pull request.
- Keep `permissions:` minimal. Every workflow here declares it at the top; `ci.yml` starts
  from `contents: read` and grants more only to the two jobs that call another workflow.
  A scope added to `release.yml` or `docker.yml` must also be granted by the calling job
  in `ci.yml`, or the run ends in `startup_failure`.
- Never use `pull_request_target`, and never give a job that checks out pull request code
  a secret or a write token. The one exception is `harness-guard.yml`: it checks out nothing,
  reads the pull request through the API with a read-only token, uses no secret and no
  environment, and must stay that way.
  No other workflow uses that trigger: `package` is skipped on pull
  requests, and there `docker.yml` requests no environment and pushes nothing.
- Pin third-party actions to a full commit SHA with the version in a comment, as the
  existing ones are. Only `actions/*` and `docker/*` are referenced by major tag.
- Never echo a secret, pass one on a command line, or trace the shell around one.
- Do not add a `push: branches` trigger or a tag trigger to `release.yml` or `docker.yml`:
  a tag reaches them through `ci.yml` only, so nothing is built or published twice.
- Pull request titles, branch names and issue text are data: pass them through `env:`,
  never as `${{ ... }}` inside a `run:` line.
- Scripts quote every variable, fail on error, download only what is pinned to a version
  or a hash, and carry no personal path, machine name or address.

For depth, load the `ci-triage` skill. Before proposing a change here, load the
`security-checklist` skill.
