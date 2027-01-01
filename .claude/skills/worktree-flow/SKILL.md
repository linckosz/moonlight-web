---
name: worktree-flow
description: How branches and git worktrees are used in this repository - one branch per subject, when a second worktree is needed, what a fresh worktree lacks, the git commands that are forbidden. Load it before creating a branch or a worktree, or before two pieces of work run at the same time.
user-invocable: false
---

# Branches and worktrees

## One subject, one branch

- Branch from an up-to-date `main`: `feat/<short-name>`, `fix/<short-name>`, `docs/<short-name>`.
- One branch holds one subject and one domain (backend, frontend or config). A second subject
  gets a second branch, even when it is small.
- Commit locally as the slices pass their gates. Nothing leaves the machine without the
  user's yes.

On a fork, `main` follows the original repository:

```bash
# Once, when `git remote -v` shows no `upstream` (a plain clone of a fork has none):
git remote add upstream https://github.com/linckosz/moonlight-web.git
git fetch upstream
git switch main && git merge --ff-only upstream/main
git switch -c feat/<short-name>
```

## When to use a second worktree

A worktree is a second checkout of the same repository in another folder, on another branch.
Use one when:

- two pieces of work must exist at the same time (a long feature and an urgent fix);
- two sub-agents would otherwise write to the same files;
- a build must stay untouched while something else is edited.

```bash
git worktree add ../moonlight-web-<short-name> -b feat/<short-name> main
git worktree list
git worktree remove ../moonlight-web-<short-name>     # when the branch is merged or dropped
```

Do not use one for a small fix: it costs a full build.

## What a fresh worktree lacks

- **Submodules**: `git submodule update --init --recursive` in the new folder.
- **Dependencies**: `cd frontend && npm ci`.
- **A build**: `build/` is per worktree. The first build is a full one.
- **Local files**: an ignored `.env` is not copied. On a fork, create it again with
  `MW_LAN_ONLY=1` before building.
- **Ports**: two development instances cannot both use the `--dev` ports. Run one at a time,
  or give the second its own `--http-port`, `--https-port` and `--ws-port`.

## Forbidden

| Never | Why | Instead |
|---|---|---|
| `git stash` | the stash is shared by every worktree; another piece of work can pop it | commit to a work branch |
| `git reset --hard`, `git checkout -- .`, `git clean -fd` | destroys work that may not be yours | ask the user, name the files |
| `--no-verify` | skips the checks that protect everyone | fix what the hook reports |
| `git push --force`, `--force-with-lease` | rewrites what others may have fetched; denied by the harness settings | a new commit; if your own branch really needs it, the user pushes by hand |
| Rewriting commits already pushed to a shared branch | same | a new commit |
| Committing a submodule pointer change by accident | breaks every other checkout | `git diff --submodule=short` must show no `Subproject` line unless that is the subject |
| Deleting a branch or a worktree you did not create | it may hold someone's only copy | ask |

## Before removing a worktree

Check `git status` in it (nothing uncommitted), `git log main..HEAD` (nothing unmerged that
is still wanted), and that no process runs from its `build/`.
