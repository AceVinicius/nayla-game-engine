# Portable Game Engine

C17/C23 portable game engine with hard boundaries between core, renderer and platform/GPU backends.

```
Core (no OS/GPU deps) ↔ Platform API ↔ OS backends (Windows/Mac/Linux)
                      ↔ GPU API      ↔ graphics backends (Vulkan/D3D12/Metal)
Renderer: GPU API only
```

Switching backends MUST NOT require core/renderer changes.

## Core Invariants

1. **Core**: no OS or GPU SDK headers.
2. **Renderer**: no GPU SDK branching (Vulkan/D3D12/Metal).
3. **Public APIs**: only engine-defined types, never SDK types.
4. **Backend details**: opaque to core and renderer; isolation enforced.
5. **Ownership/lifetime**: explicit; no hidden global state.
6. **Capabilities**: queried, never assumed; graceful degradation.
7. **Architecture changes**: require ADRs; no implementation hacks.

## Decision Ladder

**Decide. Do not ask.** Choosing names, layout, test design, task order and splits, retries, cleanup, and picking among designs that stay inside a subsystem is your job. First check **Owner only** below; otherwise stop at the first step that settles it:

1. **Investigate**: spec rule, ADR, source, tests, git history, upstream docs.
2. **Decide and record**, when a later PR can undo it and it changes no spec, ADR, public API or subsystem boundary (those: step 3): take the simplest option that meets the spec, also when the goal is ambiguous (take the most likely reading). Write `Ruling: <decision> — <why> — <cost if wrong>` in the report and commit body.
3. **Ask a specialist agent** (return `NEEDS_CONTEXT` naming it; the orchestrator dispatches it):
   - a subsystem boundary or public API → `architect`
   - the GPU contract cannot express it → `gpu-architect`
   - a spec contradicts itself or is silent on observable behavior → `spec-writer`
   - a task too big or wrongly sliced → `task-planner`

**Owner only**, however reversible or obvious it looks:
- merging a PR that `tools/factory gate` calls the owner's (`rules/tasks.md` § Auto-merge);
- changing a Core Invariant or reversing an accepted ADR;
- a third-party dependency no accepted ADR names, a cost, credentials or a licence;
- deleting work or data that git cannot restore.

Ask once, with a recommendation, and keep working on what is unblocked. Never ask "should I continue?" or end a report with an offer. The ladder never overrides a permission prompt or a denied action.

## Workflow

```
/refine:    goal → investigate → design (only open questions) → tasks, each criterion with its proof
/next-task: failing test → code → factory check → review → PR + CI → second review → auto-merge or owner
```

- "Investigate", "look into", "evaluate" → `/refine`. "What's next?" → `/roadmap`. "Do issue N" → `/next-task N`.
- `tools/queue [-j N]` (run by the owner) runs `/next-task` per ready issue, up to N at once, and merges what passes the gate, one at a time.
- A standard task costs two agents: one implementer, who also writes the tests, and one `reviewer`.
- One task per session, in dependency order. Sessions may run in parallel; each claims its issue (`tools/factory claim`) before any work and never touches one another live session holds.
- Tools gate, models advise: dependency direction, warnings, sanitizers and CodeQL are checked by tests and CI, never by an agent's opinion alone.

## Orchestrator

The main session is the most expensive context. **Delegate**: code edits, builds and test runs go to the most specialized agent. State lives in GitHub issues and PRs, so restart or `/compact` after a milestone. Edits to `.claude/` and `*.md` outside `docs/` may be made directly.

## Effort & Tokens

- Model and effort come from each agent's frontmatter. Exceptions: small-lane review uses `model: sonnet`; after two failed fix rounds, a fresh agent with `model: opus`; `fable` only if Opus failed and the owner agrees.
- Run `/next-task` sessions on Sonnet (`tools/queue` does). Never switch model mid-session: it re-reads the whole history uncached.
- Every agent lists its `tools`; without a list it inherits every connected tool (#74).
- Budget: ~100k tokens per implementation, ~40k per review. Past that: commit, return `BLOCKED` with what is left (usually: split the task).
- Read only what the task, agent or rule names. Large files by rule ID, section or line range; specs with `tools/factory toc <spec>` and `rule <ID>…`.
- Agents follow `rules/delivery.md`; briefs add only what is task-specific.

## Git

- `main` is protected: always green, changes only through PRs, squash-merged.
- Branches: `task/NNN-short-name` (NNN = issue, created first; PR says `Closes #N`), chores `chore/...`.
- Before a PR: `tools/factory check` green (zero warnings) and a `reviewer` pass. CI must pass.

## Source of Truth

Spec/architecture: `docs/`. Work: GitHub issues. Behavior: source + tests. Decisions: ADRs.

Every issue (tasks and goals) is added to the project and assigned to the GitHub account doing the development, never a hardcoded login: `gh issue create --assignee @me --project "Nayla Game Engine" …`. When starting work on an issue (after `tools/factory claim`): `gh issue edit <n> --add-assignee @me`, and `--remove-assignee` anyone else on it.

## Compact Instructions

Keep: open issue and PR numbers with state, branches, agent names in use, rulings, questions for the owner. Drop tool output, diffs, file contents, finished tasks.
