#!/bin/bash
# Tests of `tools/factory claim|release|ready` (rules/tooling.md): which session
# holds an issue and which issues can start. GitHub is never reached.
# The test rows are functions run by name.
# shellcheck disable=SC2329
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORK="$(mktemp -d)" || exit 1
: >"$WORK/pids"
# shellcheck disable=SC2046 # one word per process
trap 'kill $(cat "$WORK/pids") 2>/dev/null; rm -rf "${WORK:?}"' EXIT
mkdir "$WORK/bin" || exit 1

# gh answers from $FIX/*.json through the -q filter; a missing file is a failed call.
cat >"$WORK/bin/gh" <<'STUB'
#!/bin/bash
q="" prev=""
for a in "$@"; do
    [ "$prev" = -q ] && q="$a"
    prev="$a"
done
case "$*" in
    "issue list "*"--search"*) n="$*"; n="${n#*Parent: #}"; name="closed.${n%%\"*}" ;;
    "issue list "*) name=issues ;;
    "issue view "*) name="state.$3" ;;
    "pr list "*) name=prs ;;
    *) echo "stub gh: unexpected call: $*" >&2; exit 1 ;;
esac
[ -f "$FIX/$name.json" ] || { echo "HTTP 502" >&2; exit 1; }
echo "hint: if you need to wait, use events" >&2
jq -r "$q" "$FIX/$name.json"
STUB
chmod +x "$WORK/bin/gh" || exit 1
export PATH="$WORK/bin:$PATH" FACTORY_REPO=owner/repo GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
export GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@t GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@t
unset CLAUDE_PID FACTORY_OWNER_PID FACTORY_ROOT

# A live process to own a claim; sets PID.
sleeper() { sleep 300 >/dev/null 2>&1 & PID=$!; echo "$PID" >>"$WORK/pids"; }
stop_sleeper() { kill "$1" && wait "$1" 2>/dev/null; return 0; }
dead_pid() { sleep 0 & PID=$!; wait "$PID"; }
fixtures() {
    FIX="$WORK/$1"; export FIX
    REPO="$FIX/repo"
    mkdir "$FIX" && git init -q -b main "$REPO" && mkdir "$REPO/tools" && cp "$ROOT/tools/factory" "$REPO/tools/" &&
        git -C "$REPO" add -A && git -C "$REPO" commit -qm i && git -C "$REPO" worktree add -q -b other "$FIX/wt" || exit 1
    sleeper; A=$PID
    sleeper; B=$PID
}
# as <pid> <factory args>...
as() { local pid="$1"; shift; OUT="$(FACTORY_OWNER_PID="$pid" "$REPO/tools/factory" "$@" 2>&1)"; RC=$?; }
fail() { echo "  $*"; printf '%s\n' "${OUT:-}" | sed 's/^/    out: /'; return 1; }
is() { [ "$RC" -eq "$1" ] || fail "$2: exit $RC, wanted $1"; }

claim_exclusive_and_shared() {
    as "$A" claim 7; is 0 "first claim" || return 1
    as "$A" claim 7; is 0 "own claim again" || return 1
    as "$B" claim 7; is 3 "held" || return 1
    REPO="$FIX/wt" as "$B" claim 7; is 3 "held, seen from a worktree" || return 1
    as "$B" claim 007; is 3 "leading zeros" || return 1
    as "$B" release 7; is 3 "release by another session" || return 1
    as "$B" claim 7; is 3 "still held" || return 1
    as "$B" claim 8; is 0 "another issue" || return 1
    as "$A" release 7; is 0 "release" || return 1
    as "$B" claim 7; is 0 "claim after release" || return 1
}
claim_owner_comes_from_claude() {
    OUT="$("$REPO/tools/factory" claim 7 2>&1)"; RC=$?; is 2 "no session process" || return 1
    OUT="$(CLAUDE_PID="$A" "$REPO/tools/factory" claim 7 2>&1)"; RC=$?; is 0 "CLAUDE_PID" || return 1
    as "$B" claim 7; is 3 "held by CLAUDE_PID" || return 1
    dead_pid
    as "$PID" claim 9; is 2 "claim for a process that is gone" || return 1
    as "$A" claim x; is 2 "not a number"
}
claim_stale_is_reclaimable() {
    as "$A" claim 7; is 0 claim || return 1
    stop_sleeper "$A"
    as "$B" claim 7; is 0 "owner exited" || return 1
    # The same pid with another start time is another process (pid reuse).
    echo "$B long ago" >"$REPO/.git/claims/7.2" || return 1
    sleeper
    as "$PID" claim 7; is 0 "pid reused"
}
claim_unreadable_record_is_held() {
    as "$A" claim 7; is 0 claim || return 1
    echo garbage >"$REPO/.git/claims/7.1"
    as "$B" claim 7; is 3 "unknown record"
}
# race <issue>: 12 sessions claim at once; exactly one may win.
race() {
    local i pids=() jobs=() won=0 lost=0
    for i in $(seq 0 11); do sleeper; pids+=("$PID"); done
    for i in $(seq 0 11); do
        (while [ ! -e "$FIX/go.$1" ]; do :; done
         FACTORY_OWNER_PID="${pids[i]}" "$REPO/tools/factory" claim "$1" >/dev/null 2>&1) &
        jobs+=($!)
    done
    : >"$FIX/go.$1"
    for i in $(seq 0 11); do
        wait "${jobs[i]}"
        case $? in 0) won=$((won + 1)) ;; 3) lost=$((lost + 1)) ;; esac
    done
    [ "$won" = 1 ] && [ "$lost" = 11 ] || fail "issue $1: $won won, $lost refused of 12"
}
claim_race_free_issue() { race 1 && race 2 && race 3; }
claim_race_stale_claim() {
    local n
    for n in 1 2 3; do
        sleeper; as "$PID" claim "$n"; is 0 claim || return 1
        stop_sleeper "$PID"
        race "$n" || return 1
    done
}

# issue <number> <title> <body>
issue() { jq -nc --argjson n "$1" --arg t "$2" --arg b "$3" '{number: $n, title: $t, body: $b}'; }
deps() { printf 'text\r\n\r\n## Dependencies\r\n%s\r\n\r\n## Objective\r\nsee #99\r\n' "$1"; }
state() { echo "{\"state\":\"$2\"}" >"$FIX/state.$1.json"; }
world() {
    local n
    {
        issue 10 "TASK: unmet" "$(deps '- #11')"
        issue 11 "TASK: none" "$(deps 'None.')"
        issue 12 "TASK: met" "$(deps '- #1, #2 (done)')"
        issue 13 "TASK: half met" "$(deps $'- #1\n- #10')"
        issue 14 "TASK: prose" "$(deps '- the header from the other task')"
        issue 15 "TASK: no section" "## Objective"
        issue 16 "TASK: empty section" "$(deps '')"
        issue 17 "TASK: has a PR by branch" "$(deps '- None')"
        issue 18 "TASK: has a PR by Closes" "$(deps '- None')"
        issue 19 "TASK: dependency query fails" "$(deps '- #5')"
        issue 20 "GOAL: due" "no section"
        issue 21 "GOAL: with an open task" "no section"
        issue 22 "TASK: child" "$(printf 'Parent: #21\n\n%s' "$(deps '- #11')")"
        issue 23 "TASK: unblocks two" "$(deps 'None')"
        issue 24 "TASK: after 23" "$(deps '- #23')"
        issue 25 "TASK: also after 23" "$(deps '- #23')"
        issue 26 "GOAL: no task yet" "no section"
    } | jq -s . >"$FIX/issues.json"
    jq -n '[{headRefName: "task/017-x", isCrossRepository: false, closingIssuesReferences: []},
        {headRefName: "chore/y", isCrossRepository: false, closingIssuesReferences: [{number: 18}]},
        {headRefName: "task/11-fork", isCrossRepository: true, closingIssuesReferences: []}]' >"$FIX/prs.json"
    state 1 CLOSED; state 2 CLOSED; state 10 OPEN; state 11 OPEN; state 23 OPEN
    for n in 20 21; do echo '[{"number":1}]' >"$FIX/closed.$n.json"; done
    echo '[]' >"$FIX/closed.26.json"
}
# listed <factory args>: the issue numbers printed on stdout.
listed() { LIST="$(FACTORY_OWNER_PID="$A" "$REPO/tools/factory" "$@" 2>"$FIX/err" | awk '{printf "%s ", $1}')"; RC=$?; }
want() { [ "$RC" -eq 0 ] && [ "$LIST" = "$1" ] || { OUT="$(cat "$FIX/err")"; fail "exit $RC, listed '$LIST', wanted '$1'"; }; }

ready_lists_only_what_can_start() {
    world
    # 23 unblocks two, 11 two (10 and 22); then 12, which unblocks none.
    listed ready; want "11 23 12 "
}
ready_skips_claimed_issues() {
    world
    as "$B" claim 11; is 0 claim || return 1
    listed ready; want "23 12 " || return 1
    stop_sleeper "$B"
    listed ready; want "11 23 12 "
}
ready_goals_lists_due_goals() {
    world
    listed ready --goals; want "20 " || return 1
    rm "${FIX:?}/closed.20.json"
    listed ready --goals; want ""
}
# The convention of rules/tasks.md: "None" alone, or followed by "." or "(note)".
ready_none_line_with_a_blocker_is_not_ready() {
    local n=30 line
    # shellcheck disable=SC2016 # backticks are part of the issue text
    for line in 'None' '- none' 'None. **Blocks #34** (Win32), which needs MSVC.' \
        '- None (#79 also edits `tools/factory`, in other functions)' 'None (foundational task).' \
        'None, except #5' 'None yet, blocked by #5' 'None. Blocked by #5.' 'None (after #5)' 'None besides #5'; do
        n=$((n + 1))
        issue "$n" "TASK: $n" "$(deps "$line")"
    done | jq -s . >"$FIX/issues.json"
    echo '[]' >"$FIX/prs.json"
    listed ready; want "31 32 33 34 35 " || return 1
    OUT="$(cat "$FIX/err")"
    for n in 36 37 38 39 40; do
        grep -q "issue $n skipped" "$FIX/err" || { fail "issue $n skipped without a word"; return 1; }
    done
}
# An issue labelled `proposed` is not approved (rules/tasks.md § Audits).
ready_never_lists_proposed() {
    world
    jq 'map(if .number == 11 or .number == 20 then .labels = [{name: "proposed"}] else . end)' \
        "$FIX/issues.json" >"$FIX/tmp" && mv "$FIX/tmp" "$FIX/issues.json" || return 1
    listed ready; want "23 12 " || return 1
    listed ready --goals; want "" || return 1
    # An open proposal does not hold its goal's check back (next-task § 6).
    world
    jq 'map(if .number == 22 then .labels = [{name: "proposed"}] else . end)' \
        "$FIX/issues.json" >"$FIX/tmp" && mv "$FIX/tmp" "$FIX/issues.json" || return 1
    listed ready --goals; want "20 21 " || return 1
    # A rejected proposal is not a finished task of the goal.
    world
    echo '[{"number":1,"labels":[{"name":"proposed"}]}]' >"$FIX/closed.20.json"
    listed ready --goals; want ""
}
ready_unknown_is_not_ready() {
    local f
    world
    rm "${FIX:?}/state.1.json"
    listed ready; want "11 23 " || return 1
    for f in issues prs; do
        world; rm "${FIX:?}/${f:?}.json"
        listed ready
        [ "$RC" -ne 0 ] && [ -z "$LIST" ] || { fail "no $f: exit $RC, listed '$LIST'"; return 1; }
    done
}

status=0
for t in $(declare -F | awk '$3 ~ /^(claim|ready)_/ {print $3}'); do
    if (fixtures "$t" && "$t"); then echo "ok   $t"; else echo "FAILED $t"; status=1; fi
done
exit $status
