---
name: decision-report
description: Format of the status report and of the coded A/B/C decision requests the orchestrator sends to the user. Load it before reporting the end of a step, asking the user to choose between options, or listing what is still waiting for an answer.
user-invocable: false
---

# Status report and decision requests

The user steers a long session through short reports and coded decisions. They read the report
cold, often after doing something else. Write it so that it stands on its own.

## Shape of a report

1. **One opening sentence** with the outcome: what changed since the last report.
2. **Done / In progress / Blocked**, only the groups that are not empty. One line per item,
   with the evidence: the command that was run and its result, or the commit hash.
3. **Decisions**, if any are open (format below).
4. **Next**: one line saying what happens after the answer, or what you are doing meanwhile.

Rules:

- Write in the user's language. Keep code, paths, commands and decision codes as they are.
- Say what was verified and how. Say what was not verified. Never present a guess as a result.
- No tool output dumps. Quote the two or three lines that matter.
- A report that needs more than a screen is hiding its conclusion: move detail to the work file
  and give its path.

## Shape of a decision

```
**CODE — the question in a few words**
Context: one sentence on why this comes up now and what depends on it.
- A (recommended): the option, then why in one clause.
- B: the option, then what it costs.
- C: …
```

- The code is short, upper-case, and stable for the life of the decision (`AUTH2`, `UI7`).
  Never reuse a code for a different question.
- Two to four options. The recommended one is always A. Each option fits on one or two lines
  and names its cost, not only its benefit.
- The `Context:` line is one sentence, in the user's language like the rest. It gives what
  the user needs to choose without opening a file or scrolling back. One concrete example
  beats an abstract description.
- Ask only what is the user's to decide: scope, behaviour visible to users, risk, anything
  published. Do not ask about what a convention or the code already settles; pick the obvious
  option and say you did.

## Copy-paste block

After the decisions, give one block the user can copy, edit and send back:

```
AUTH2 => A

UI7 => A
```

One line per decision, `CODE => letter`, a blank line between entries. The letters shown are
the recommendations.

## Reading the answer

- A bare "Go" (or its equivalent in the user's language) accepts every recommendation.
- An answer that changes some letters accepts the others as shown.
- A question instead of a letter means the option was not clear: explain it with a concrete
  example, then ask again. Do not take it as a choice.
- Free text is a new option: restate it in one line and confirm before acting on it.

## Until a decision is answered

- List every open decision again in each report, with its options and recommendation, until
  it is answered. Do not make the user scroll back.
- Keep working on whatever does not depend on it.
- Record each answer in the work file, word for word, with the date.

## Format for sub-agent reports

Sub-agents do not use the format above. They report to the orchestrator, in English:

```
RESULT: pass | fail | done | blocked
SUMMARY: two or three sentences.
EVIDENCE: file:line references, commands run with their result.
OPEN: questions the orchestrator must settle, or "none".
DETAIL: path of a file in .claude/handoffs/ when more than this is needed, or "none".
```

About 200 words. No narration of the steps taken. Paths are relative to the repository root,
never absolute: an absolute path carries the user's folder names into notes and commits.
