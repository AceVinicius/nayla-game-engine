---
name: audit-agent
description: Agent engineering audit, run by tools/audit. Finds token cost and vagueness in .claude/ and tools/ and files them as `proposed` issues. Never edits them.
disable-model-invocation: true
---

# Agent audit

Read `.claude/audit.md` first and follow it. Make the agents cheaper and more assertive. You may also run `tools/factory usage [--days N]`: token use per session and subagent, `!` over budget.

## Hunt
- Cost: sessions and agents over budget; text loaded in every session or twice (`.claude/CLAUDE.md`, `.claude/rules/`); agent and skill prompts that make the model read or print more than it needs; `tools/` output that could be shorter.
- Assertiveness: instructions that contradict each other, leave open a choice that should be settled, or name a command or file that does not exist; agents with tools they do not need.

A finding names `file:line` and the cost or wrong behaviour. No usage data (a new machine, CI) is not a finding: judge the files alone.

**The issue is public**: from `usage`, quote only token totals and agent types, no dates, times or session labels. A change may not weaken a test, check, gate or permission.
