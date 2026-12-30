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
- `issue <n>`: title, state, body of an owner's issue, warns on criteria without `Proof:`; use instead of `gh issue view`.
- `cleanup`: delete local branches that are all on `origin/main` or in the head of a merged PR (not `main`, not checked out); prints each hash, keeps the rest; exit 1 if something could not be checked.
- `status`: build directories, generator, branch.

The repository is public. Trusted: the owner, and Copilot (exact login) for reviews and comments. `issue`, `pr-comments` and `pr-wait` print no other user's text, only a count.

Ninja is used when installed. Makefile timestamps have 1-second resolution, so `prove` rebuilds cleanly there.
