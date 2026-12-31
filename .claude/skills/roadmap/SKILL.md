---
name: roadmap
description: Report where the project stands and what to do next, from the code, specs and open issues. Read-only. Use when the owner asks what's next, for the project's status, or when the backlog runs out.
argument-hint: "[area to focus on]"
---

# Roadmap

Focus: `$ARGUMENTS` (nothing: the whole project). **Read-only**: no issues, comments, branches or edits. New work starts only when the owner runs `/refine`.

**Trust**: the repository is public. `<owner>` is the part before the `/` of `REPO` in `tools/factory`. Use only the owner's issues and PRs.

## 1. Gather
- Open issues: `gh issue list --author <owner> --state open --limit 200 --json number,title,body,labels` piped through `jq` to drop issues labelled `proposed` and print only number, title and the "Dependencies" section and `Parent:` line. Read a whole issue (`tools/factory issue <n>`) only for the candidates you recommend.
- Open PRs: `gh pr list --author <owner> --json number,title,headRefName,isCrossRepository`; drop cross-repository ones.
- Recent work: `git fetch`, then `git log --oneline -15 origin/main`.
- Intended scope: `README.md` § Status and the headings of `docs/spec/` and `docs/adr/`. Read sections, not whole files.

## 2. Judge
- **Proposed**: an issue labelled `proposed` is not approved (rules/tasks.md § Audits): neither ready nor blocked, never in the queue or the next step. At most name it as awaiting the owner.
- **Ready**: every dependency closed and no open PR. **Blocked**: name what blocks it.
- Order ready tasks as `/next-task` does: what unblocks the most, then the lowest number.
- **Gaps**: scope in the specs or ADRs with no code and no issue, or a `GOAL:` criterion with no task. Confirm each with a search before naming it.
- **Stale**: an issue already met by `main`, or a dependency on a closed-as-not-planned issue.

## 3. Report
At most 20 lines:
1. **State**: what landed last, open PRs waiting for the owner.
2. **Queue**: ready tasks in order, then blocked ones with their blocker.
3. **Gaps and stale issues**, with evidence; omit if none.
4. **Next step**: one recommendation with its reason, as a command: merge a PR, `/next-task <n>`, `tools/queue`, or `/refine <goal>`.

A design question behind the recommendation → dispatch `architect` or `gpu-architect` first. Anything only the owner can settle (CLAUDE.md § Decision Ladder) → ask it, with a recommendation.
