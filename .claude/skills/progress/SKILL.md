---
name: progress
description: Report where the work stands from the work files and git alone, without re-reading code - what is done, in progress, blocked, and every open decision. Use it when the user types /progress or asks "where are we", "what is left" or "what are you waiting for".
argument-hint: "[short-name]"
---

# Where the work stands

Work: $ARGUMENTS

You are the orchestrator. This is a cheap command: it reads state, it does not rebuild it.
Start no sub-agent and open no source file.

## Steps

1. **Read the state.** The work file named, or every file in `.claude/work/` whose `Phase`
   is not `done`. Then:

   ```bash
   git status --short
   git branch --show-current
   git log --oneline -5
   ```

2. **Reconcile.** If the work file and git disagree (a slice marked done with no commit, a
   commit the file does not know), git is right. Say what differed and correct the file.
3. **Report** in the `decision-report` format, in the user's language:
   - one sentence: the feature or fix, and its phase;
   - Done, In progress, Blocked: one line each, with commit hashes copied from `git log`;
   - what is awaited, and from whom: the user, a CI run, a test by hand;
   - what is not verified yet;
   - every open decision again, with its options, the recommended one and the copy-paste
     block;
   - the next step.

With no work file and a clean tree, say so in one line and ask what the user wants to do,
giving the three ways in: describe a feature, describe something that does not work, or name
a small fix.

## Limits

- Never state progress from memory of the conversation when a work file exists: after a
  compaction that memory is a summary.
- Do not start or resume work from this command. The user decides what happens next.
