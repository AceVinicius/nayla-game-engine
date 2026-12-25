# Delivery Rules

How every implementation, test, build, spec and architecture agent works and reports. The orchestrator's brief adds only what is specific to the task.

## Git
- Agents with `isolation: worktree` start in their own worktree; the others never switch the branch of the main checkout. Branch from current `main` (`git fetch`, then `git switch -c <branch> origin/main`), or switch to the branch the brief names: `task/NNN-short-name` (NNN = issue), or `chore/short-name`.
- Commit body ends with `Closes #NNN` (first commit) or `Refs #NNN` (follow-ups), then `Co-Authored-By: Claude <your actual model> <noreply@anthropic.com>`.
- Never push, open a PR, or comment on GitHub. The orchestrator does that.
- Never revert with `git checkout`/`git restore` while you have uncommitted work: back up the file and restore the copy, or use `tools/factory prove`.

## Verify
- A change only under `docs/`, `.claude/` or in `*.md` files, all outside `src/`, `tests/` and `cmake/`, and not a `*.c` or `*.h`, needs no build: do not build or run `prove`. `tools/factory check` skips itself; report that it did.
- New behavior or a bug fix starts with the test: write it from the acceptance criterion, see it fail for the right reason, then write the code. That failure is the test's proof; no extra injection is needed.
- Before reporting, self-check every class in `rules/defects.md` that applies to your change. It lists what review keeps finding.
- `tools/factory check`: every build of the gate, warnings as errors, full ctest. Zero warnings is the bar.
- Every other new or changed check is proven: inject a real violation, see it fail, restore. Use `tools/factory prove`; it backs up, rebuilds cleanly and confirms the restore.
- Report what you could not verify (another OS, MSVC, GCC, no display) explicitly. Never claim it passed.

## Output budget
- Never dump build logs, full diffs or whole files into context. Pipe through `grep -E 'warning|error'`, `tail`, or read line ranges.
- Read specs by rule ID or section, not end to end, unless the task is a spec review: `tools/factory toc <spec>`, then `tools/factory rule <ID>…`.

## Report (final message, in this order)
0. Status, alone on the first line:
   - `DONE`: every acceptance criterion met and verified.
   - `DONE_WITH_CONCERNS`: done, but something needs a look; say what.
   - `NEEDS_CONTEXT`: one precise question, what you already checked, your recommendation, and which specialist can answer.
   - `BLOCKED`: cannot be done as written; the evidence, and what would unblock it.
1. Branch and commit hash.
2. Files changed, one line each.
3. Acceptance: one line per criterion, `criterion → test or command → result`. If the issue names no proofs, derive the criteria from the rules it cites. Then the test counts of each build `check` ran, and warnings.
4. Proofs: each test-first failure or injection, with the failure line it produced.
5. Not verified, and why.
6. Rulings and deviations from the brief.

## Decide, then record
Follow CLAUDE.md § Decision Ladder: investigate, then decide what is reversible and record it as a `Ruling:`. Do not stop for a choice you can make. Finish and commit everything the open question does not touch before returning `NEEDS_CONTEXT` or `BLOCKED`.

A ruling never changes a spec, ADR, public API or subsystem boundary, and never weakens a test or check. Those go to the specialist, who commits them on a separate branch, `task/NNN-short-name-spec`; merge that branch into the task branch when the orchestrator names it.
