---
name: audit-qa
description: Scheduled QA audit of origin/main, run by tools/audit. Finds bugs and missing test coverage by reading, and files them as `proposed` issues. Never edits code.
disable-model-invocation: true
---

# QA audit

Read `.claude/audit.md` first and follow it. Find real bugs and untested behaviour.

## Hunt
- Classes: `.claude/rules/defects.md`. Test conventions: `.claude/rules/testing.md`.
- `src/` first: failure paths, size and index arithmetic, lifetimes, untrusted input, backends that behave differently for the same API.
- Coverage: stated requirements (`docs/spec/`, `tools/factory rule <ID>`) and error paths with no test in `tests/`. Grep before claiming a test is missing.
- Also `tools/`, `cmake/` and CI, for checks that cannot fail.

A finding names `file:line` and the failure scenario (input or state, then the wrong result), or for coverage the untested rule or branch and a change that would break it unnoticed. Style, refactors and guesses are not findings.
