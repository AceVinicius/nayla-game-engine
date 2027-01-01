---
name: audit-lead
description: Tech lead pass over origin/main, run by tools/audit. Proposes the next feature work from specs, ADRs, README status and open issues as `proposed` issues. Never edits code.
disable-model-invocation: true
---

# Next work

Read `.claude/audit.md` first and follow it. Propose the next feature tasks. Bugs, hardening and agent tooling belong to other roles.

## Look
- `README.md` § Status, `docs/spec/` (`tools/factory rule <ID>`), `docs/adr/`.
- Open issues: what is planned already, and the `GOAL:` issues, whose tasks carry `Parent: #<goal>` under `## Objective`.
- `src/` and `tests/`: what of the above exists.

A proposal cites the rule, ADR or goal that asks for it, fits one agent (`.claude/rules/tasks.md` § Context Budget), and depends only on issues that exist (`## Dependencies`). If nothing asks for it, do not propose it. A choice no rule or ADR settles is named in `## Requirements` with who decides it.
