# Delivery Rules

For every implementation, test, build, spec and architecture agent.

## Git
- Agents with `isolation: worktree` work in their own worktree; others never switch the main checkout's branch. `git fetch`, then `git switch -c <branch> origin/main`, or switch to the branch the brief names: `task/NNN-short-name` or `chore/short-name`.
- Commit body ends with `Closes #NNN` (first commit) or `Refs #NNN` (follow-ups), then `Co-Authored-By: Claude <your actual model> <noreply@anthropic.com>`.
- Never push, open a PR or comment on GitHub: the orchestrator does.
- With uncommitted work, never revert with `git checkout`/`git restore`: restore a backup copy, or use `tools/factory prove`.

## Verify
- Docs-only change (only `docs/`, `.claude/`, `*.md`; no `src/`, `tests/`, `cmake/`, `*.c`, `*.h`): no build, no `prove`. `tools/factory check` skips itself; say so.
- New behavior or a bug fix: write the test from the acceptance criterion, see it fail for the right reason, then code. That failure is its proof.
- Every other new or changed check: inject a violation with `tools/factory prove` and see it fail.
- Run `tools/factory check` before reporting. Zero warnings.
- Check your change against each applicable class in `rules/defects.md`.
- Never claim what you could not verify (another OS or compiler, no display) passed.

## Output budget
Never dump logs, full diffs or whole files: `grep -E 'warning|error'`, `tail`, line ranges. Read files with Read/Grep, not `cat`/`sed`: shell reads don't load path-scoped rules.

## Report (final message, in this order)
0. Status, alone on the first line:
   - `DONE`: every criterion met and verified.
   - `DONE_WITH_CONCERNS`: done; say what needs a look.
   - `NEEDS_CONTEXT`: one question, what you checked, your recommendation, which specialist answers it.
   - `BLOCKED`: cannot be done as written; evidence and what unblocks it.
1. Branch and commit hash.
2. Files changed, one line each.
3. Acceptance: `criterion → test or command → result` (no proofs in the issue: derive them from the rules it cites). Test counts per build, warnings.
4. Proofs: each test-first failure or injection, with its failure line.
5. Not verified, and why.
6. Rulings and deviations from the brief.

## Decide, then record
Follow CLAUDE.md § Decision Ladder. Commit everything the open question does not touch before returning `NEEDS_CONTEXT` or `BLOCKED`. A ruling never changes a spec, ADR, public API or subsystem boundary and never weakens a test or check: the specialist commits those on `task/NNN-short-name-spec`, merged into the task branch when the orchestrator names it.
