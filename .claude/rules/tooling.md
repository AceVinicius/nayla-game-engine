# Tooling Rules

Use `tools/factory` for routine operations:
- `tools/factory check`: configure, build and test every gate build (Debug, Release, ASan+UBSan), warnings as errors; failures only. `ctest` runs in parallel; tests labelled `host_only` (the tooling shell tests) run in Debug only. If all that differs from `origin/main` is `docs/`, `.claude/` or `*.md` (no `src/`, `tests/`, `cmake/`, `*.c`, `*.h`), it skips and exits 0: don't build or `prove` then.
- `check`, `build` and `test` pick the GPU backend from the host (`vulkan` if CMake finds Vulkan, else `none`) and print it.
- `check --ref <branch|commit>`: the same on a temporary worktree (reviewers).
- `toc <spec.md>`: headings with line numbers and rule IDs.
- `rule <ID>...`: print those `**<ID>` paragraphs of `docs/`; use instead of reading a spec.
- `prove <file> <patch-cmd> <test-regex>`: inject, rebuild, test, restore; proves a check bites.
- `build {debug|release|sanitize}`, `test {unit|contract|integration|architecture|all}`.
- `pr-wait <pr>`: wait for CI and Copilot (one review per PR); exit 0 only if green, reviewed, all answered; else 1 CI failed, 8 CI unknown, 9 no review, 10 head moved, 11 unanswered, 12 threads unknown.
- `gate <pr> [--class]`: exit 0 if the PR may auto-merge, 3 with reasons if it is the owner's (`rules/tasks.md` § Auto-merge); `--class` skips the review record.
- `attest <pr> <sha>`: record the second review's `READY` on that head.
- `pr-comments <pr>`: threads to answer or fix.
- `pr-answer <pr> <id> fixed <sha>|declined "<reason>" ...`: reply to and resolve Copilot threads.
- `issue <n>`: title, state, labels, body of an owner's issue, warns on criteria without `Proof:`; use instead of `gh issue view`.
- `issues`: number, state, labels and title of every issue of the owner.
- `propose <title> -` (body on stdin): create a `proposed` issue (`rules/tasks.md` § Audits); refused at 3 open ones of the audit's role, on a title already used, or when the list cannot be read; one `propose` runs at a time. The body needs `## Acceptance` with `Proof:` and `## Dependencies`. It runs only in the worktree of `tools/audit`, which names the role. `propose --room`: how many more (exit 3: none; fails without the label: `gh label create proposed`, once).
- `claim|release <n>`: this session's local lock on issue `n`, shared by all worktrees; exit 3: another live session holds it. A dead session's claim can be taken. The owner is `CLAUDE_PID` (in a terminal, set it per command, never `export` it: `FACTORY_OWNER_PID=$$ tools/factory claim 7`).
- `ready [--goals]`: issues that can start now (dependencies closed, no open PR, unclaimed), best first; `--goals`: goals due for their check. Anything unknown is not ready.
- `cleanup`: delete local branches that are all on `origin/main` or in the head of a merged PR (not `main`, not checked out); prints each hash, keeps the rest; exit 1 if something could not be checked.
- `usage [--days N]`: token use and active time per session and subagent of this checkout and its worktrees, from the local transcripts (default 3 days); `!` marks a context over budget. Read-only, prints no prompt text; needs python3.
- `status`: build directories, generator, branch.

`tools/audit [--dry-run] [--force] <role>` (`qa`, `security`, `lead`, `agent`): a propose-only headless session on origin/main, least privilege (only `agent` may run `usage`), 3 open proposals per role, stopped after an hour (`AUDIT_TIMEOUT` seconds). Needs the label `proposed` (`gh label create proposed`); skips if main is unchanged, the cap is reached or an audit runs (an installed job waits for that one instead, `AUDIT_LOCK_WAIT` seconds; reinstall jobs installed before). `--dry-run` creates and records nothing and needs no label; `--force` runs on an unchanged `main`. `--install`/`--uninstall <role>`: weekly macOS LaunchAgent, owner runs it. `AUDIT_STATE_DIR` moves the recorded commits (CI: `docs/audit-github-actions.md`). Logs in `.git/audit-logs/`.

`tools/queue [-j N] [max-sessions]` (the owner runs it): logs in `.git/queue-logs/`. It keeps open PRs up to date with `main`; an updated PR needs a new second review.

The repository is public. Trusted: the owner, and Copilot (exact login) for reviews and comments. `issue`, `pr-comments` and `pr-wait` print no other user's text, only a count.

Ninja is used when installed. Makefile timestamps have 1-second resolution, so `prove` rebuilds cleanly there.
