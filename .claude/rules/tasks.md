---
paths:
  - ".github/ISSUE_TEMPLATE/**"
---

# Task Rules

A task is a GitHub issue created from the `Task` template. It defines:
- primary agent;
- required/optional context, citing spec **rule IDs or sections**, not whole documents;
- dependencies (also as GitHub "blocked by" links), under `## Dependencies`: list items starting with `#N`, or `None` alone or followed by `.` or `(a note)`, which must not name a blocker. `tools/factory ready` skips an issue it cannot read;
- objective;
- requirements;
- acceptance criteria, each with its proof (this is the test plan);
- trust boundary: the untrusted input the task handles (files, OS or display-server data, environment), or "none";
- lane;
- non-goals;
- review requirement.

## Context Budget

Prefer:
- 1 task;
- 1–2 domain rules;
- the spec rules the task implements (by ID), not the whole spec;
- specific source files.

Size a task so one agent finishes it in about 100k tokens (CLAUDE.md § Effort & Tokens). Bigger means split it.

Split, design tasks included, when any of these holds:
- more than 5 requirements;
- more than one kind of work: product code, build or CI, checks and gates, ADR, spec amendment (tests and docs of the same change do not count);
- more than about 8 required files and specs to read.

A piece must land green on its own; if it cannot, keep the task whole and say why in the issue.

Do not duplicate specification text inside tasks. See CLAUDE.md § Decision Ladder.

## Ready for an agent

A task that leaves choices open costs a round trip. Before creating it, settle or name each open choice: "agent decides", or the rule or ADR that decides it.

Each acceptance criterion names its proof: a test name, a command, or an injection that must fail. "Meets ADR-012 follow-up 4" is not checkable; list what it requires. A task with a trust boundary has at least one criterion for malformed input.

A task that adds or changes a test, test script, CI step or gate also has a criterion that it cannot pass without checking anything; its proof is an injection (subject skipped, missing or not run) that must fail. A new test seen failing first (`rules/delivery.md` § Verify) already meets this, unless it can skip itself.

An older issue without proofs is not sent back: the implementer derives them (`rules/delivery.md` § Report).

## Lanes

**Small** needs all of: about 50 changed lines or fewer outside tests; no change to a public header, spec, ADR, CI, build gate or `tools/`; trust boundary "none"; no open design question. No planner or specialist, and the reviewer runs on Sonnet.

**Standard** is everything else. When in doubt, standard. If the diff outgrows the small lane, it is reviewed as standard.

## Auto-merge

`tools/factory gate` decides, not an agent; `tools/queue` merges. A PR is auto only when all hold:
- the owner's `task/NNN-*` PR to `main`, neither it nor its issue labelled `owner-review`, its issue not labelled `proposed`, at least one criterion, each with a `Proof:`;
- no comment or review text by the owner on the PR, and no unresolved thread the owner wrote in (so commenting holds a PR);
- only these paths: `src/` (public headers included), `main.c`, `README.md`, `tests/{unit,contract,integration,platform}/`;
- in `src/**/CMakeLists.txt`, only lines holding a source file name and no `)` or `..` change; in tests, lines are only added, and in their `CMakeLists.txt` only one-line `add_executable`, `add_test`, `target_link_libraries` (a `test_*` target to engine libraries), `nayla_target_warnings`, source names and comments;
- every changed file is listed with its diff;
- at most 400 changed lines outside `tests/`;
- a second review said `READY` on the head commit (`tools/factory attest`).

So specs, ADRs, build, CI, gates, tools, agent config and architecture tests are always the owner's.

## Audits

`tools/audit <role>` runs a scheduled agent (`.claude/skills/audit-<role>/`: `qa`, `security`, `lead`, `agent`) that files its findings with `tools/factory propose`, labelled `proposed`, at most 3 open per role. **`proposed` means not approved**: the owner approves by removing the label (or rejects by closing the issue). Until then `ready` and `tools/queue` skip it and `gate` keeps its PR for the owner. An agent never removes the label or starts such an issue on its own.

## Goals

A `GOAL:` issue holds an outcome, non-goals and acceptance criteria; its tasks say `Parent: #<goal>`. It is never dispatched as a task.
