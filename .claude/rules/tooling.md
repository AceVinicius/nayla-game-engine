# Tooling Rules

Use `tools/factory` for routine operations; it keeps output short:
- `tools/factory check`: configure, build and test every gate build (Debug, Release, ASan+UBSan), warnings as errors; failures only. If all that differs from `origin/main` is `docs/`, `.claude/` or `*.md` (no `src/`, `tests/`, `cmake/`, `*.c`, `*.h`), it skips and exits 0: don't build or `prove` then.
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
- `issue <n>`: title, state, body of an owner's issue, warns on criteria without `Proof:`; use instead of `gh issue view`.
- `status`: build directories, generator, branch.

The repository is public. Trusted: the owner, and Copilot (exact login) for reviews and comments. `issue`, `pr-comments` and `pr-wait` print no other user's text, only a count.

Build failures print diagnostics only (compiler messages and build-time check `ERROR:` blocks, repo-relative paths), never compiler command lines. To search code use Grep; to read a file use Read with a line range.

Builds use Ninja when it is installed (exact timestamps). Under the Makefile generator, timestamps have 1-second resolution: an edit and revert within a second can leave stale binaries, so `prove` rebuilds cleanly under Makefiles and touches the restored file so every generator rebuilds it.

Never dump entire diffs, logs, large files, or generated directories.
