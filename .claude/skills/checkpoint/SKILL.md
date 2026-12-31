---
name: checkpoint
description: Save the state of the work in progress to its work file so that a compaction or a new session loses nothing. Use it when the user types /checkpoint, before asking the user to compact, at the end of each slice, and before stopping for the day.
argument-hint: "[short-name]"
---

# Saving a checkpoint

Work: $ARGUMENTS

You are the orchestrator. A checkpoint is good when a session that never saw this
conversation could continue from the work file alone.

## Steps

1. **Find the work file**: `.claude/work/<short-name>.md`. With no name given, it is the one
   this session is working on. If there is none (a quick fix that grew, a discussion that
   became work), create it with the layout in the `feature` skill.
2. **Bring it up to date**, section by section:
   - `Phase` and `Next step`: where the work stands and the single next action;
   - `Decisions`: every answer the user gave since the last checkpoint, word for word, dated;
   - `Open decisions`: each with its code, its options and the recommended one;
   - `Findings`: what was established, with `file:line`; drop what turned out wrong;
   - `Slices`: status and commit of each one. Take hashes from `git log`, never from memory;
   - `Not verified`: what no gate or test has shown yet;
   - anything awaited: a running command, a CI run, a sub-agent, a test the user is doing.
3. **Check it against git**: `git status --short` and `git log --oneline -5`. Uncommitted
   changes are named in the file, with what they are for.
4. **Keep it short.** A work file is a state, not a diary: rewrite sections, do not append
   to them. Past about 150 lines, move finished detail to `.claude/handoffs/` and keep a
   one-line pointer.
5. **Tell the user**, in two or three lines: the file's path, the next step, and that they
   can compact now.

## What never goes in a work file

Passwords, tokens, keys, PINs, and the values of addresses or host names from logs. Write
where the information is, not the information.

## After a compaction

Re-read the work file first, then `git status`. Do not re-read code to rebuild what the file
already states. If the file and git disagree, git is right: correct the file and say so.
