# Portable Game Engine

C17/C23 portable game engine with hard architectural boundaries between core, renderer, and platform/GPU backends.

## Core Invariants

1. **Core**: no OS or GPU SDK headers.
2. **Renderer**: no GPU SDK branching (Vulkan/D3D12/Metal).
3. **Public APIs**: only engine-defined types, never SDK types.
4. **Backend details**: opaque to core and renderer; isolation enforced.
5. **Ownership/lifetime**: explicit; no hidden global state.
6. **Capabilities**: queried, never assumed; graceful degradation.
7. **Architecture changes**: require ADRs; no implementation hacks.

## Architecture

**Two hard boundaries:**

```
Core (C code, no OS/GPU deps) ↔ Platform API ↔ OS Backends (Windows/Mac/Linux)
                           ↔ GPU API ↔ Graphics Backends (Vulkan/D3D12/Metal)
Renderer (GPU API only, no SDK types)
```

All subsystems are portable; switching backends MUST NOT require core/renderer changes.

## Agents & Specialization

**Architecture layer** (`architect`, `gpu-architect`, `spec-writer`, `task-planner`)
- Design decisions, cross-subsystem impacts, contract specification, task decomposition

**Implementation layer** (`c-engineer`, `platform-engineer`, `gpu-backend-engineer`, `renderer-engineer`, `build-engineer`)
- Code, builds, backends; follow contracts without redesigning

**Validation layer** (`test-engineer`, `performance-engineer`, `reviewer`)
- Cross-subsystem test suites, performance, final review

**→ Always use the most specialized agent for the task.**

## Context Loading

Load only:
1. This file
2. Assigned agent definition
3. Assigned task
4. Rules explicitly referenced by task/agent
5. Required specs/source files

**Do NOT load unrelated docs** — narrow context is a feature.

## Decision Ladder

Agents decide. First check step 4: a case on that list goes to the owner before anyone acts on it, however reversible or obvious it looks. Everything else starts at step 1; climb one step only when the step before did not settle it:

1. **Investigate**: spec rule, ADR, source, tests, git history, upstream docs. Most questions end here.
2. **Decide and record**: several valid options and the choice can be undone in a later PR → take the simplest one that meets the spec, and write `Ruling: <decision> — <why> — <cost if wrong>` in the report and commit body.
3. **Ask a specialist agent**, not the owner. An agent returns `NEEDS_CONTEXT` naming the specialist; the orchestrator dispatches it and passes the answer back.
   - two or more designs that change a subsystem boundary or public API → `architect`
   - GPU contract cannot express it → `gpu-architect`
   - spec contradicts itself or is silent on observable behavior → `spec-writer`
   - task too big or wrongly sliced → `task-planner`
4. **Ask the owner** only for:
   - merging a PR;
   - changing a Core Invariant or reversing an accepted ADR;
   - a new third-party dependency, a cost, credentials or a licence;
   - deleting work or data that git cannot restore;
   - a goal that no available evidence settles, where a wrong guess wastes the task.

Ask once, with a recommendation, and continue with other unblocked work meanwhile. Never ask "should I continue?". The ladder never overrides a permission prompt or a denied action.

## Workflow Stages

```
/refine:    Goal → Design (only if a question is open) → Tasks, each criterion with its proof
/next-task: Failing test → Code → factory check → Review (contract, security, quality) → PR + CI → owner merges
            last task of a goal merged → Goal check
```

- A standard task costs two agents: one implementer, who also writes the tests, and one `reviewer`. Add a specialist only when a question or a cross-subsystem test suite needs it.
- Small tasks take a shorter path (`rules/tasks.md` § Lanes).
- Tools gate, models advise: dependency direction, warnings, sanitizers and CodeQL are checked by tests and CI, never by an agent's opinion alone.

Independent tasks run in parallel (one agent per task, each in its own worktree); dependent ones run in order.

## Effort & Tokens

- **Models**: set in each agent's frontmatter, with `effort`; never rely on the session's model.

  | Work | Model | Effort |
  |---|---|---|
  | Architecture, GPU contract | Opus | high |
  | Specs, planning, review | Opus | medium |
  | Implementation, tests, build | Sonnet | medium |
  | Review of a small-lane task | Sonnet (`model: sonnet` on the call) | medium |
  | Orchestrating `/next-task` | Sonnet is enough | medium |

- **Stuck tasks**: after two failed fix rounds, start a fresh agent of the same type with `model: opus` on the Agent call. Use `fable` only when Opus also failed and the owner agrees.
- **Tools**: every agent lists its `tools`. Without a list it inherits every connected tool and pays for them on each step (issue #74).
- **Per-task budget**: ~100k tokens for an implementation task, ~40k for a review. Past that, commit, stop and return `BLOCKED` with what is left; usually the task needs splitting.
- **Delivery**: every agent follows `rules/delivery.md` (git, verification, output budget, report format). Briefs add only what is task-specific.
- **Large files**: read by rule ID, section or line range; never load full diffs, logs or whole specs. Specs: `tools/factory toc <spec>` then `tools/factory rule <ID>…`; read a whole spec only when the task is a spec review.

## Orchestrator

The main session is the most expensive context: every step re-reads its whole history. Measured: one session ran 3 days and about 20 PRs at a median 0.5M tokens per step, more than all its subagents together.
- **Delegate, don't do.** No code edits, builds or test runs here. Review fixes go back to the implementer (`SendMessage`), not into the orchestrator's hands. Allowed here: git/gh plumbing, `tools/factory pr-wait`, merges the owner asked for.
- **Parallel**: dispatch independent tasks (no shared files, no "blocked by") in one message, at most 3 implementers. One task needs one implementer: do not split it across agents, because coordination costs more than it saves.
- **Keep the session short.** State lives in GitHub issues and PRs, so a restart loses nothing. Start a new session (or `/compact`) after each milestone or every 3–4 merged PRs, and whenever context passes ~200k.
- **Briefs**: the issue number plus only what the issue does not already say; agents read it with `tools/factory issue <n>`.
- **Workflow**: `/refine <goal>` turns a goal into issues; `/next-task` runs issues from selection to a reviewed, green PR.

## Compact Instructions

Keep: open issue and PR numbers with their state, branch names, agent names still in use, rulings, and questions waiting for the owner. Drop: tool output, diffs, file contents, finished tasks.

## Git Workflow

- `main` is protected: always green, changes only through PRs.
- One branch per task: `task/NNN-short-name` (NNN = GitHub issue number). Chores: `chore/...`.
- Create the issue first (`task-planner`, issue template `task`); the PR body says `Closes #N`.
- Before opening a PR: `tools/factory check` green (Debug + Release, zero warnings; run by the implementer, or by the reviewer via `check --ref`) and a `reviewer` pass.
- CI must pass. Squash-merge; the branch is deleted on merge.

## Source of Truth

- Spec/architecture → `docs/`
- Work definition → GitHub issues
- Current behavior → source + tests
- Decisions → ADRs
