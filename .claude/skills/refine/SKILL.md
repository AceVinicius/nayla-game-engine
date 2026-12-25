---
name: refine
description: Turn a goal into a GOAL issue with checkable acceptance criteria and ready task issues. Run before /next-task when no issue exists yet.
disable-model-invocation: true
argument-hint: "<goal in plain words>"
---

# Refine

Goal: `$ARGUMENTS`. You are the orchestrator (CLAUDE.md § Orchestrator). Running this skill is the owner's go-ahead to create issues for this goal, not to start the work.

1. **One small task?** (rules/tasks.md § Lanes) Create that one issue yourself from the `task` template and stop. No GOAL issue, no agents.
2. **Otherwise dispatch `task-planner`** with the goal in the owner's words. It checks what exists, then returns the outcome, non-goals, acceptance criteria with their proofs, and the design questions it could not settle. It creates nothing yet.
3. **Settle the questions** with the decision ladder: `architect` or `gpu-architect` for design, `spec-writer` for observable behavior the specs do not define. Ask the owner only what step 4 of the ladder lists, all in one message with a recommendation each.
4. **`SendMessage` the answers to the same planner.** It creates the issue `GOAL: <outcome>` (outcome, non-goals, acceptance criteria) and the task issues, each with `Parent: #<goal>`. A spec or ADR that must change first is its own task, and the others depend on it.

Final report, at most 10 lines: the GOAL issue, the tasks in order with their lane, the rulings made, and `/next-task <numbers>` to start.
