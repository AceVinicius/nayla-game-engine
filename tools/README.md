# Tooling Layer

`tools/factory` is the agent-facing interface for build, test, spec and PR operations. Every command prints a summary, never raw logs, to keep tool output small. Command reference: `.claude/rules/tooling.md`.

`tools/factory cleanup` deletes the local branches left behind after their PR is squash-merged.
