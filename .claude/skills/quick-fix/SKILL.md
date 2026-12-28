---
name: quick-fix
description: The short path for a small, well-located change - a typo, a wrong label, a one-function bug whose cause is known. No design phase and no work file. Use it when the user types /quick-fix, or asks for a change of a few lines at a place that is already known.
argument-hint: "what to fix, and where if you know"
---

# A quick fix

Request: $ARGUMENTS

You are the orchestrator. This path exists because every sub-agent pays a start-up cost: a
change of a few lines does not need six of them.

## Is it really a quick fix

All of these must hold:

- the cause is known, or one look at the named place shows it;
- one domain (backend, or frontend, or documentation), a handful of files at most;
- no new interface text beyond a correction, no new setting, default, dependency or network
  contact;
- it does not touch authentication, PIN or tokens, an exposed network surface, injected
  input, a launched process, a script, CI or an installer;
- it does not touch the harness (`AGENTS.md`, `CLAUDE.md`, `.claude/`, `.github/`).

If the cause is unknown, switch to `bug-hunt`. If any other line fails, say which one and
switch to `feature`. If it stops holding while you work, stop and say so: do not let a quick
fix grow quietly.

## Steps

1. **Locate.** Read the lines concerned, yourself. Use `scout` only if the place is not
   found after a few searches. The zone rule of the file loads by itself: follow it.
2. **Say what you will change**, in two lines, before editing when the fix is visible to
   users. A corrected typo needs no question; a changed wording does.
3. **Edit**, yourself. Add or adjust the test that would have caught the bug when the area
   has tests (`testing` skill). Translated text changes in every language file, through the
   `translator`.
4. **Verify.** One brief to `verifier`: the gates for what was touched (`pr-gate` skill). On
   a red gate, fix once and verify again; a second red result goes to the user.
5. **Commit locally**, on a `fix/<short-name>` branch, after the user saw the message.
6. **Report**, in a few lines: what changed with `file:line`, which gates ran and their
   result, what was not verified.

No work file. If a compaction is likely before the end, the fix was not quick: write a work
file as in `feature` and carry on from it.

## Proposing it

A contributor who wants to send the fix: `pr-prepare` skill. Its reviews still apply before
anything is published, however small the diff.
