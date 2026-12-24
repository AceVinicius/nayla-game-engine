---
paths:
  - ".github/ISSUE_TEMPLATE/**"
---

# Task Rules

A task is a GitHub issue created from the `Task` template. It defines:
- primary agent;
- required/optional context, citing spec **rule IDs or sections**, not whole documents;
- dependencies (also as GitHub "blocked by" links);
- objective;
- requirements;
- acceptance criteria;
- tests;
- non-goals;
- review requirement.

## Context Budget

Prefer:
- 1 task;
- 1–2 domain rules;
- the spec rules the task implements (by ID), not the whole spec;
- specific source files.

Size a task so one agent finishes it in about 100k tokens (CLAUDE.md § Effort & Tokens). Bigger means split it.

Do not duplicate specification text inside tasks. See CLAUDE.md § Decision Ladder.

## Ready for an agent

A task that leaves choices open costs a round trip. Before creating it, settle or name each open choice: "agent decides", or the rule or ADR that decides it. Acceptance criteria must be checkable by a command or a test.
