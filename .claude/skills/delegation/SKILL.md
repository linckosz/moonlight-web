---
name: delegation
description: How the orchestrator briefs a sub-agent and what it accepts back - brief template, report format, size limits, when not to delegate. Load it before writing the first sub-agent brief of a session, or when a sub-agent report came back too long, vague or off-scope.
user-invocable: false
---

# Delegating to a sub-agent

A sub-agent starts with nothing but your brief, and you get back nothing but its report. Both
handoffs lose detail. The brief is the only lever you have on the quality and the cost of the
work.

## Delegate or not

Delegate when the work produces output you will not need again: a search across many files, a
build, a test run, a log, a diff review, a dig through history.

Do it yourself when:

- it is a few tool calls, or an edit of a handful of lines at a place you already know;
- the next step depends on details a summary would lose;
- it is the central judgement of the task. A sub-agent may prepare a decision; it does not
  take the one you or the user must take.

## Which sub-agent

| Need | Sub-agent |
|---|---|
| Find code, trace a call path | `scout` |
| Find a past decision or a rejected attempt | `historian` |
| Compare designs before writing code | `architect` |
| Write one slice | `implementer` |
| Build, run gates, read logs | `verifier` |
| Review a diff | `code-reviewer` |
| Review security, check before publishing | `security-reviewer` |
| Write documentation | `docs-writer` |
| Translate interface text | `translator` |

One subject, one fresh sub-agent. Resume an existing one only to continue the same subject.

## The brief

Write it in English, as you would brief a capable colleague who has never seen this session.

```
GOAL: what must be true when you are done, in one or two sentences, and why it is needed.
SCOPE: files or directories to work in. What is out of scope.
KNOWN: what is already established, with file:line. What was already ruled out.
SKILLS: domain skills to load first (for example `webrtc`, `streaming-pipeline`).
CONSTRAINTS: invariants at stake, what must not change, commands that must not be run.
DONE WHEN: the check that proves it (a gate, a test, a question answered with evidence).
REPORT: the sub-agent report format, about 200 words; long output goes to
        .claude/handoffs/<subject>.md and the report gives the path.
```

Rules:

- State the goal, not your hypothesis as a fact. A sub-agent handed a conclusion tends to
  return it confirmed. For a review, give the diff and the requirement, never your opinion of
  the code.
- Point at files instead of pasting them, with paths relative to the repository root.
- Name the domain skills. Zone rules in `.claude/rules/` load by themselves when the sub-agent
  touches a file of the zone; skills do not.
- Trial scripts and scratch files go to the system temporary folder, and long output to
  `.claude/handoffs/`; never to the repository root or a source folder: a stray file there
  ends up in a commit. Say so
  under `CONSTRAINTS` when the task may need one.
- A brief you cannot write clearly means the task is not understood well enough to hand off.

## Model and effort

Each sub-agent definition sets a model and an effort. That setting is the floor, and the
"Model floor" section of `AGENTS.md` holds whatever you choose: never pass anything below it.
Above it, choose for each launch from how hard the task is, and pass the choice when you
start the sub-agent.

| The task | Choice |
|---|---|
| Scoped, with a known place and a clear check | the definition, unchanged |
| Shared state, a race, teardown order, security, or a cause nobody has found yet | one effort level above the definition |
| A wide design, or a task a first attempt failed on | the highest effort, and a stronger model when the session has one |

- Before the launch, tell the user in one line: the role, the model, the effort and why.
- An explicit request from the user wins over your estimate, down to the floor and no lower.
- A higher setting is slower and costs more, and it is spent from the usage allowance of the
  person running the session. Raise it because the task needs it, not to be safe, and come
  back to the definition for the next scoped task.

## The report

The format is in the `decision-report` skill, section "Format for sub-agent reports":
`RESULT`, `SUMMARY`, `EVIDENCE`, `OPEN`, `DETAIL`.

When a report comes back:

- Check the evidence, not the tone. A claim without a `file:line` or a command result is not
  established; ask for it or verify the one line yourself.
- A "pass" from `verifier` must name the commands that were run. A gate that was not run is
  not a pass.
- If it is too long, do not read it all: ask the same sub-agent for the 200-word version.
- If it went off-scope, discard the extra and say so in the next brief.
- Copy what matters into the work file. The report itself will not survive a compaction.

## Limits

- Three sub-agents at once at most, and only for independent work.
- No sub-agent spawns another agent.
- Two correction rounds per slice. After the second, the open point goes to the user as a
  decision.
- Parallel sub-agents never write to the same files. Two writers means two worktrees, or one
  after the other.
