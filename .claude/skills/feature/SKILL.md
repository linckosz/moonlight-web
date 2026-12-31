---
name: feature
description: The full path for building a feature or any change larger than a small fix - agree on the goal, look at what exists, choose a design, cut it into slices, build and review each slice, then close. Use it when the user types /feature or describes something new they want the app to do.
argument-hint: "[short-name] what you want, in your own words"
---

# Building a feature

Request: $ARGUMENTS

You are the orchestrator. Follow the phases in order. Each phase ends by writing to the work
file, then by a report in the `decision-report` format. Load `delegation` before the first
brief.

Use this path when the change needs a design choice, touches more than one file area, or
changes what a user sees. For a few lines at a known place, use `quick-fix`. For "it does not
work and I do not know why", use `bug-hunt` first.

## The work file

`.claude/work/<short-name>.md` is the durable state of the feature. It is git-ignored. Create
it in phase 1 and update it before every report. After a compaction it is the first and only
thing you re-read.

```markdown
# <short-name>

Request: the user's words, verbatim.
Branch: feat/<short-name>          Base: <commit>
Phase: 1 framing | 2 survey | 3 design | 4 slicing | 5 building slice N | 6 closing | done

## Goal
## In scope
## Out of scope
## Done when
- [ ] acceptance criterion, checkable by a test or by hand

## Decisions
- <date> CODE => letter: the option in one line (user's words when they wrote some)

## Open decisions
- CODE: question, options, recommended one

## Findings
- what the survey and the design established, with file:line

## Slices
| # | Domain | What | Status | Commit |
|---|---|---|---|---|

## Not verified
- what no gate or test has shown yet

## Next step
```

## Phase 1 - Framing (stop for the user)

Restate the request as a goal, what is in scope, what is not, and three to six "done when"
criteria a test or a person can check. Pick a short name. Ask only what the request leaves
open and the user must decide. Do not read code yet beyond `architecture-map`.

Stop: the user agrees to the framing, or corrects it.

## Phase 2 - Survey (no stop)

In parallel, two briefs:

- `scout`: where the feature lands, what already exists that it must reuse, the tests around it.
- `historian`: what was decided, tried or rejected on this subject.

Write their findings into the work file. If the survey shows the feature already exists, or
was rejected before, say so now and stop.

## Phase 3 - Design (stop for the user)

Brief `architect` with the framing and the findings. Ask for two or three options, the
invariants each one touches, and a test plan. Present the options as one coded decision. Skip
the architect only when the survey leaves a single sensible way; say that you skipped it.

Anything that changes the interface, a default, a setting, a network contact or a dependency
is the user's decision, even when one option looks obvious.

## Phase 4 - Slicing (stop if more than five slices)

Cut the chosen design into slices: one slice = one domain = one commit, and the app still
builds and passes its gates after each one. Order them so that each can be tested alone.
Backend and frontend are separate slices. Translations and documentation are their own
slices, at the end. Create the branch (`worktree-flow` skill).

## Phase 5 - One slice at a time

For each slice:

1. `implementer`, with the domain skills named in the brief and the tests the slice needs.
2. `verifier` runs the gates for what the slice touched (`pr-gate` skill).
3. `code-reviewer` reads the diff against the slice's requirement, not against your opinion.
4. `security-reviewer` as well when the slice touches authentication, PIN or tokens, an
   exposed network surface, injected input, a launched process, a script, CI or an installer.
5. Findings go back to the same `implementer`. Two correction rounds at most; after the
   second, the open point becomes a decision for the user.
6. Show the commit message, commit locally, update the slice's row and "Not verified".
7. Report in three or four lines and tell the user it is a good moment to compact.

Steps 3 and 4 may run in parallel. Never start the next slice on a red gate.

## Phase 6 - Closing (stop for the user)

1. `translator` for any new interface text, in every language file.
2. `docs-writer` for the wiki chapter and, when what a user reads first changed,
   `README.next.md`.
3. `verifier` runs every gate on the whole branch.
4. Go through "Done when": each criterion is checked by a gate, checked by hand by the user,
   or listed as not verified. Ask the user to try what only a person can try, one step at a
   time (`dev-instance` skill).
5. Record what a future contributor must know in `docs/decisions/`
   (layout in its `README.md`).
6. If the user wants to propose the work: `pr-prepare` skill. Nothing is pushed and no pull
   request is opened before they have read the exact text and said yes.

## Limits

- A feature never edits the harness (`AGENTS.md`, `CLAUDE.md`, `.claude/`, `.github/`).
- No stream, build or test on a machine other than the user's own, and none there without
  their agreement when it disturbs what is running.
- If the scope grows during the work, stop and re-frame: a new slice the user did not agree
  to is a decision, not a detail.
