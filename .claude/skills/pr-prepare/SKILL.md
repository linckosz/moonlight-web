---
name: pr-prepare
description: How to turn finished local work into a pull request for MoonlightWeb - the order of the steps, the expected title and body, what the maintainer looks for. Load it when the code is done and the user wants to propose it, or to check a pull request's structure.
user-invocable: false
---

# Preparing a pull request

A contributor proposes a change from a fork, as a pull request against `main` of the original
repository. The maintainer commits directly and does not use this flow.

Nothing in this skill is done without the user: they see every text before it is sent, and
they say yes to the push and to the pull request separately.

## Steps

1. **The work is finished.** Every slice is committed locally, and the work file says so.
2. **Up to date.** On a fork, `git remote -v` must show `upstream`, the original repository. A plain
   `git clone` of a fork does not have it: add it once with
   `git remote add upstream https://github.com/linckosz/moonlight-web.git`. Then
   `git fetch upstream`, and rebase on `upstream/main` if it moved (`worktree-flow` skill).
   Run the gates again after a rebase.
3. **Gates.** `pr-gate` skill, through the `verifier`. All that can run locally is green; the
   ones that cannot are named.
4. **Reviews.** `code-reviewer` on the full diff against `upstream/main`. `security-reviewer`
   as well when the change touches what its description lists.
5. **Documentation.** Wiki chapter updated when behaviour changed; `README.next.md` (never
   `README.md`) when what a user reads first changed; translations complete.
6. **Publish gate.** `publish-gate` skill on the exact commits and the exact text.
7. **Show and ask.** The user reads the commit list, the title and the body. On their yes:

   ```bash
   git push -u origin HEAD
   gh pr create --repo linckosz/moonlight-web --base main --title "<title>" --body-file <file>
   ```

8. **Follow.** `gh pr checks` shows the CI result (`ci-triage` skill when it is red). Review
   comments are answered by the user; draft replies for them when asked, never post unasked.

## What one pull request holds

- **One subject, one domain**: backend, or frontend, or documentation and configuration. A
  feature that needs both sides is split when each half works alone; when it cannot be
  split, the body says why.
- **Small enough to review**: a change the maintainer can read in one sitting. Split a large
  one into pull requests that each leave `main` working.
- **No drive-by changes**: no reformatting of untouched code, no renames, no dependency bump.
- **No change to the agent harness** (`AGENTS.md`, `CLAUDE.md`, `.claude/`, `.github/`). The
  `harness-guard` check fails on such a pull request, and only the maintainer merges over it. Propose a harness
  change on its own, and explain it.

## Title

A Conventional Commits line, as for a commit: `feat(controller): resize and move on-screen
buttons`. Lower case after the colon, no final period, under about 70 characters.

## Body

```markdown
## What
Two or three sentences: what changes for a user or for the code.

## Why
The need or the bug. Link the issue (`Fixes #123`) when there is one.

## How it was tested
- Gates: which ran, their result; which did not run and why.
- By hand: what was done and seen, on which host system, browser, device and network.
- Not tested: what could not be tried.

## Screenshots
For any change to the interface. Nothing personal visible.

## Notes for the reviewer
Trade-offs, follow-ups left out on purpose, anything surprising in the diff.

## AI assistance
Which tool and model helped, and for what (code, tests, text). "None" when none.
I have read and understood every line of this change and I answer for it.
```

Write it in English, plainly, in the first person. Claim only what was tested. If the
repository has a pull request template, fill that one instead: it wins over this layout.

## What gets a pull request sent back

- Gates not run, or "works on my machine" with no description of the test.
- Several subjects in one pull request.
- New interface text missing from some language files.
- A new dependency, setting or network contact that was not discussed first.
- Code the author cannot explain. Using an AI tool is welcome; not understanding the result
  is not.
