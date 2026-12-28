@AGENTS.md

# Claude Code

- The main session runs as the `orchestrator` agent (`.claude/agents/orchestrator.md`, selected
  in `.claude/settings.json`). It talks to the user, decides the order of work and delegates
  to the sub-agents in `.claude/agents/`.
- Procedures and domain knowledge are skills in `.claude/skills/`, loaded when needed.
- Zone rules in `.claude/rules/` load by themselves when a file of that zone is touched.
- Working state lives in `.claude/work/` and long sub-agent outputs in `.claude/handoffs/`.
  Both are git-ignored and never committed.

# Compact instructions

When this conversation is compacted, keep:

- the path of the active work file in `.claude/work/` and the step in progress;
- every open decision, with its code, its options and the recommended one;
- every decision the user already took, word for word;
- commands whose result is still awaited, and local commits not yet pushed.

Drop file contents, tool output and sub-agent reports already written into the work file.
After a compaction, re-read the active work file before doing anything else.
