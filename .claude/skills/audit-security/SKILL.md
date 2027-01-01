---
name: audit-security
description: Security audit of origin/main, run by tools/audit. Finds hardening gaps in code and CI/CD by reading, and files them as `proposed` issues. Never edits code.
disable-model-invocation: true
---

# Security audit

Read `.claude/audit.md` first and follow it. Find hardening work: a defence that is missing, not a way to attack what is there.

## Hunt
- Code: untrusted input (files, OS and display-server data, environment) and memory safety (`.claude/rules/defects.md`); compiler and linker hardening (`cmake/`).
- CI/CD: workflow permissions, actions and downloads not pinned by SHA or digest, untrusted text in `run:` blocks, secrets reachable by a fork's pull request.
- `tools/` and `.claude/settings.json`: what an agent or a script may do beyond its need.

A finding names `file:line` and what the missing defence would stop.

**The issue and your report are public.** If someone could exploit it today, do not file it and do not describe it: name only the file in your report.
