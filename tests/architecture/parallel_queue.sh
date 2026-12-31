#!/bin/bash
# Tests of tools/queue with several sessions, on a throwaway repository. `claim`
# and `ready` are the real tools/factory; gh, claude, pr-wait and gate are stubs
# over one JSON model of the repository. GitHub is never reached.
# The test rows are functions run by name.
# shellcheck disable=SC2329
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORK="$(mktemp -d)" || exit 1
trap 'rm -rf "${WORK:?}"' EXIT
mkdir "$WORK/bin" || exit 1

# The model: $FIX/gh.json {issues, prs}. Pull request 100+N belongs to issue N.
# edit <jq filter>: one writer at a time.
cat >"$WORK/bin/edit" <<'STUB'
#!/bin/bash
while ! mkdir "$FIX/lock" 2>/dev/null; do sleep 0.02; done
jq "$@" "$FIX/gh.json" >"$FIX/gh.tmp" && mv "$FIX/gh.tmp" "$FIX/gh.json"
rmdir "$FIX/lock"
STUB
cat >"$WORK/bin/gh" <<'STUB'
#!/bin/bash
printf '%s\n' "$*" >>"$FIX/log"
echo "hint: if you need to wait, use events" >&2
echo "  - It prints the first event as a JSON line" >&2
q="" prev=""
for a in "$@"; do
    [ "$prev" = -q ] && q="$a"
    prev="$a"
done
reply() { jq "$@" "$FIX/gh.json" | jq -r "$q"; }
merge() { # <pr>: merged, its issue closed, every other open PR now behind main
    edit --argjson n "$1" '(.prs[] | select(.number == $n)).state = "MERGED"
        | (.issues[] | select(.number == $n - 100)).state = "CLOSED"
        | (.prs[] | select(.state == "OPEN" and .mergeStateStatus == "CLEAN")).mergeStateStatus = "BEHIND"'
}
case "$1 $2" in
    "issue list")
        case "$*" in
            *--search*) if [ -e "$FIX/goal-tasks" ]; then echo '[{"number":9}]'; else echo '[]'; fi | jq -r "$q" ;;
            *)
                if [ -e "$FIX/issues-outage" ]; then rm "${FIX:?}/issues-outage"; echo "HTTP 502" >&2; exit 1; fi
                reply '[.issues[] | select(.state == "OPEN")]' ;;
        esac ;;
    "issue view")
        # issue-view-fails: every read fails. issue-view-bad: the numbers of the reads that do.
        echo >>"$FIX/issue-views"
        if [ -e "$FIX/issue-view-fails" ] || grep -qx "$(grep -c '' "$FIX/issue-views")" "$FIX/issue-view-bad" 2>/dev/null; then
            echo "HTTP 502" >&2; exit 1
        fi
        reply --argjson n "$3" '.issues[] | select(.number == $n)' ;;
    "pr list")
        # One failed query once the file $FIX/outage exists and a PR is the owner's.
        if [ -e "$FIX/outage" ] && grep -q '^wait ' "$FIX/events" && [ "$(grep -c '^pr view' "$FIX/log")" -ge 2 ]; then
            rm "${FIX:?}/outage"; : >"$FIX/survived"; echo "HTTP 502" >&2; exit 1
        fi
        reply '[.prs[] | select(.state == "OPEN")]' ;;
    "pr view")
        # The owner merges their PR once the file that $FIX/merge-when.<pr> names exists.
        if [ -f "$FIX/merge-when.$3" ] && [ -e "$FIX/$(cat "$FIX/merge-when.$3")" ]; then
            rm "${FIX:?}/merge-when.${3:?}"; echo "owner merged $3" >>"$FIX/events"; merge "$3"
        fi
        if [ -e "$FIX/recomputing" ]; then
            how="$(cat "$FIX/recomputing")"; rm "${FIX:?}/recomputing"
            [ "$how" != empty ] || exit 1
            edit --argjson n "$3" '(.prs[] | select(.number == $n)).mergeStateStatus = "UNKNOWN"'
            reply --argjson n "$3" '.prs[] | select(.number == $n)'
            edit --argjson n "$3" '(.prs[] | select(.number == $n)).mergeStateStatus = "CLEAN"'
            exit 0
        fi
        echo "$3" >>"$FIX/views"
        seen="$(grep -cx "$3" "$FIX/views")"
        # view-fails.<pr>: never readable. flaps.<pr>: every other read fails, then
        # the owner merges. unknown-views.<pr>: how many reads say UNKNOWN.
        [ ! -e "$FIX/view-fails.$3" ] || exit 1
        if [ -e "$FIX/flaps.$3" ]; then
            [ "$seen" -lt 14 ] || { rm "${FIX:?}/flaps.${3:?}"; echo "owner merged $3" >>"$FIX/events"; merge "$3"; }
            [ $((seen % 2)) = 0 ] || exit 1
        fi
        if [ "$seen" -le "$(cat "$FIX/unknown-views.$3" 2>/dev/null || echo 0)" ]; then
            reply --argjson n "$3" '.prs[] | select(.number == $n) | .mergeStateStatus = "UNKNOWN"'
            exit 0
        fi
        reply --argjson n "$3" '.prs[] | select(.number == $n)' ;;
    "pr merge")
        if [ -e "$FIX/refuse" ]; then echo refused >>"$FIX/events"; echo "GraphQL: real error from the merge" >&2; exit 1; fi
        # One refusal; the next view is what GitHub says while it recomputes.
        if [ -e "$FIX/refuse-once" ]; then
            mv "$FIX/refuse-once" "$FIX/recomputing"; echo refused >>"$FIX/events"; exit 1
        fi
        echo "queue merged $3 $*" >>"$FIX/events"; merge "$3" ;;
    "pr update-branch")
        echo "update $3" >>"$FIX/events"
        # The owner merged it meanwhile: the head never moves.
        if [ -e "$FIX/merged-on-update.$3" ]; then merge "$3"; exit 0; fi
        after=CLEAN
        if [ -e "$FIX/conflict.$3" ]; then after=DIRTY; rm "${FIX:?}/conflict.${3:?}"; fi
        [ ! -e "$FIX/stuck-unknown.$3" ] || { cp "$FIX/stuck-unknown.$3" "$FIX/unknown-views.$3"; after=CLEAN; }
        edit --argjson n "$3" --arg s "$after" '(.prs[] | select(.number == $n)) |=
            (.mergeStateStatus = $s | if $s == "CLEAN" then .headRefOid += "u" else . end)' ;;
    *) echo "stub gh: unexpected call: $*" >&2; exit 1 ;;
esac
STUB
# A session: claims like the skill does, then opens or repairs a PR.
cat >"$WORK/bin/claude" <<'STUB'
#!/bin/bash
prompt="$2"
arg="${prompt#/next-task }"
echo "start $arg" >>"$FIX/events"
export CLAUDE_PID=$$ # as Claude Code does for its tool calls
: >"$FIX/started.${arg#pr }"
if [ -e "$FIX/hang" ]; then
    sleep 300 &
    echo "$! $$" >>"$FIX/children"
    wait
fi
[ ! -e "$FIX/crash" ] || exit 1
# await.<arg> holds a pattern: keep running until the queue has printed it.
if [ -e "$FIX/await.$arg" ]; then
    for _ in $(seq 1 100); do grep -q -- "$(cat "$FIX/await.$arg")" "$FIX/out" && break; sleep 0.05; done
fi
case "$arg" in
    "pr "*) n=$((${arg#pr } - 100)) ;;
    *) n="$arg" ;;
esac
tools/factory claim "$n" || { echo "claim refused"; exit 0; }
# A goal check without gaps closes the goal.
if [ -e "$FIX/goal.$arg" ]; then
    edit --argjson n "$n" '(.issues[] | select(.number == $n)).state = "CLOSED"'
    [ ! -e "$FIX/then-outage" ] || : >"$FIX/issues-outage"
    tools/factory release "$n"; exit 0
fi
# Two independent sessions must be able to run at the same time.
if [ -e "$FIX/barrier" ] && [[ "$arg" != pr* ]]; then
    for _ in $(seq 1 100); do
        [ -e "$FIX/started.1" ] && [ -e "$FIX/started.2" ] && break
        sleep 0.05
    done
    if [ -e "$FIX/started.1" ] && [ -e "$FIX/started.2" ]; then echo "together $arg" >>"$FIX/events"; fi
fi
sleep 0.3
[ ! -e "$FIX/dirty.$arg" ] || echo change >>notes
case "$arg" in
    "pr "*)
        p="${arg#pr }"
        edit --argjson n "$p" '(.prs[] | select(.number == $n)) |=
            (if .mergeStateStatus == "DIRTY" then .mergeStateStatus = "CLEAN" | .headRefOid += "r" else . end)'
        jq -r --argjson n "$p" '.prs[] | select(.number == $n) | .headRefOid' "$FIX/gh.json" >"$FIX/attest.$p" ;;
    *)
        edit --argjson n "$n" '.prs += [{number: ($n + 100), headRefName: "task/\($n)-x", state: "OPEN",
            mergeStateStatus: "CLEAN", headRefOid: "head\($n)", isCrossRepository: false, closingIssuesReferences: []}]'
        echo "head$n" >"$FIX/attest.$((n + 100))" ;;
esac
echo "end $arg" >>"$FIX/events"
tools/factory release "$n"
echo "final report of $arg"
STUB
chmod +x "$WORK/bin"/* || exit 1
export PATH="$WORK/bin:$PATH" FACTORY_REPO=owner/repo GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
export GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@t GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@t
unset CLAUDE_PID FACTORY_OWNER_PID FACTORY_ROOT QUEUE_NO_AUTOMERGE QUEUE_CLAUDE_FLAGS
# Without this stub the queue would start a real, billed Claude session.
[ "$(command -v claude)" = "$WORK/bin/claude" ] || { echo "FAIL claude is not stubbed"; exit 1; }

# pr-wait and gate as stubs; everything else is the real factory.
# shellcheck disable=SC2016 # the stub expands when it runs
STUB_FACTORY='#!/bin/bash
real="$(dirname "$0")/factory.real"
case "$1" in
    pr-wait) echo "wait $2" >>"$FIX/events"
        if [ -e "$FIX/slow" ]; then for _ in $(seq 1 100); do [ -e "$FIX/started.2" ] && break; sleep 0.05; done; fi
        if [ -e "$FIX/fail.$2" ]; then rm "${FIX:?}/fail.${2:?}"; exit 1; fi; echo "PR $2: checks PASS" ;;
    gate)
        echo "gate $2" >>"$FIX/events"
        # gate-fails.<pr> holds the number of the call that cannot be answered, or "all".
        fails="$(cat "$FIX/gate-fails.$2" 2>/dev/null)"
        if [ "$fails" = all ] || [ "$fails" = "$(grep -c "^gate $2\$" "$FIX/events")" ]; then
            echo "gate: cannot read PR $2"; exit 2
        fi
        head="$(jq -r --argjson n "$2" ".prs[] | select(.number == \$n) | .headRefOid" "$FIX/gh.json")"
        if [ -e "$FIX/owner.$2" ]; then echo "gate: owner"; exit 3; fi
        [ "${3:-}" = --class ] || [ "$(cat "$FIX/attest.$2" 2>/dev/null)" = "$head" ] || { echo "gate: owner"; exit 3; }
        echo "gate: auto $head" ;;
    *) exec "$real" "$@" ;;
esac'

# world <name> <issue>:<dependencies>...
world() {
    FIX="$WORK/$1" Q="$WORK/$1/repo"; export FIX; shift
    mkdir "$FIX" && git init -q --bare -b main "$FIX/origin.git" && git init -q -b main "$Q" && mkdir "$Q/tools" &&
        cp "$ROOT/tools/queue" "$Q/tools/queue" && echo notes >"$Q/notes" && cp "$ROOT/tools/factory" "$Q/tools/factory.real" &&
        printf '%s\n' "$STUB_FACTORY" >"$Q/tools/factory" && chmod +x "$Q/tools/factory" &&
        git -C "$Q" add -A && git -C "$Q" commit -qm i && git -C "$Q" remote add origin "$FIX/origin.git" &&
        git -C "$Q" push -qu origin main || exit 1
    local spec
    for spec in "$@"; do
        jq -nc --argjson n "${spec%%:*}" --arg d "${spec#*:}" \
            '{number: $n, title: "TASK: \($n)", state: "OPEN", body: "## Dependencies\n\($d)\n"}'
    done | jq -s '{issues: ., prs: []}' >"$FIX/gh.json" || exit 1
    : >"$FIX/events"; : >"$FIX/log"
}
# open_pr <issue>: a PR that exists before the queue starts, attested.
# shellcheck disable=SC2016 # jq variables, not shell
open_pr() {
    edit --argjson n "$1" '.prs += [{number: ($n + 100), headRefName: "task/\($n)-x", state: "OPEN",
        mergeStateStatus: "CLEAN", headRefOid: "head\($n)", isCrossRepository: false, closingIssuesReferences: []}]'
    echo "head$1" >"$FIX/attest.$(($1 + 100))"
}
# await: waits for the queue started as $!, with a watchdog; sets RC.
await() {
    local pid=$! i=0
    while kill -0 "$pid" 2>/dev/null; do
        i=$((i + 1)); [ "$i" -lt 600 ] || { kill "$pid"; echo "queue hung" >>"$FIX/out"; break; }
        sleep 0.1
    done
    wait "$pid"; RC=$?
}
queue() { QUEUE_POLL=0 "$Q/tools/queue" "$@" >"$FIX/out" 2>&1 & await; }
fail() { echo "  $*"; sed 's/^/    out: /' "$FIX/out"; sed 's/^/    event: /' "$FIX/events"; return 1; }
is() { [ "$RC" -eq "$1" ] || fail "exit $RC, wanted $1"; }
did() { grep -qE -- "$1" "$FIX/events" || fail "missing event '$1'"; }
did_not() { ! grep -qE -- "$1" "$FIX/events" || fail "unwanted event '$1'"; }
count() { [ "$(grep -cE -- "$2" "$FIX/events")" = "$1" ] || fail "'$2' not $1 time(s)"; }
# before <a> <b>: both happened, a first.
before() {
    local a b
    a="$(grep -nE -- "$1" "$FIX/events" | head -1 | cut -d: -f1)"
    b="$(grep -nE -- "$2" "$FIX/events" | head -1 | cut -d: -f1)"
    [ -n "$a" ] && [ -n "$b" ] && [ "$a" -lt "$b" ] || fail "'$1' not before '$2'"
}
no_hints() { ! grep -qE 'hint:|It prints the first' "$FIX/out" || fail "gh hints in the output"; }

parallel_two_independent_issues() {
    world "$1" 1:None 2:None
    : >"$FIX/barrier"
    queue -j 2
    is 0 && count 2 '^together' && count 2 '^queue merged' && count 1 '^update' && count 1 '^start pr ' &&
        did 'queue merged 10[12] .*--squash --match-head-commit head[12]u$' || return 1
    # The updated head was reviewed again before it merged.
    local second
    second="$(grep -m1 '^update' "$FIX/events" | cut -d' ' -f2)"
    before '^update' '^start pr ' && before '^end pr ' "^queue merged $second " || return 1
    grep -q 'final report of 1' "$FIX/out" || fail "no session output" || return 1
    no_hints || return 1
    [ "$(find "$Q/.git/queue-logs" -name '*-issue-[12].log' | grep -c .)" = 2 ] || fail "logs" || return 1
    [ ! -e "$Q/.git/queue.lock" ] || fail "lock left"
}
serial_by_default() {
    world "$1" 1:None 2:None
    queue
    is 0 && count 2 '^queue merged' || return 1
    awk '/^start/ { if (++n > 1) bad = 1 } /^end/ { n-- } END { exit bad }' "$FIX/events" || fail "sessions overlapped"
}
owner_pr_does_not_block() {
    world "$1" 1:None 2:None '3:- #1'
    : >"$FIX/owner.101"
    echo started.2 >"$FIX/merge-when.101"
    queue
    is 0 && did '^queue merged 102' && before '^start 2' '^owner merged 101' && before '^owner merged 101' '^start 3' &&
        did_not '^queue merged 101'
}
owner_pr_is_kept_up_to_date() {
    world "$1" 1:None 2:None
    open_pr 1; : >"$FIX/owner.101"
    echo merge-now >"$FIX/merge-when.101"
    QUEUE_POLL=0 "$Q/tools/queue" -j 2 >"$FIX/out" 2>&1 &
    local pid=$!
    for _ in $(seq 1 150); do [ "$(grep -c '^wait 101' "$FIX/events")" -ge 2 ] && break; sleep 0.1; done
    : >"$FIX/merge-now"
    local i=0
    while kill -0 "$pid" 2>/dev/null; do
        i=$((i + 1)); [ "$i" -lt 600 ] || { kill "$pid"; break; }
        sleep 0.1
    done
    wait "$pid"; RC=$?
    is 0 && did '^queue merged 102' && before '^queue merged 102' '^update 101' && count 2 '^wait 101' &&
        did_not '^start pr 101' && did '^owner merged 101'
}
conflict_goes_to_a_session() {
    world "$1" 1:None
    open_pr 1
    edit '(.prs[0]).mergeStateStatus = "BEHIND"'
    : >"$FIX/conflict.101"
    queue
    is 0 && before '^update 101' '^start pr 101' && did 'queue merged 101 .*--match-head-commit head1r$'
}
a_conflicting_pr_gets_its_session_first() {
    world "$1" 1:None
    open_pr 1
    edit '(.prs[0]).mergeStateStatus = "DIRTY"'
    queue
    is 0 && before '^start pr 101' '^wait 101' && did '^queue merged 101'
}
failed_query_while_waiting_is_retried() {
    world "$1" 1:None
    open_pr 1; : >"$FIX/owner.101"; : >"$FIX/outage"
    echo survived >"$FIX/merge-when.101"
    queue
    is 0 && did '^owner merged 101' && { [ -e "$FIX/survived" ] || fail "no query failed"; }
}
failed_session_stops_the_queue() {
    world "$1" 1:None 2:None
    open_pr 1; : >"$FIX/owner.101"; : >"$FIX/crash"
    queue
    is 2 && count 1 '^start'
}
# gate_outage <world> <call>: the gate fails once while the session for 2 runs.
gate_outage() {
    world "$1" 1:None 2:None
    open_pr 1; : >"$FIX/slow"; echo "$2" >"$FIX/gate-fails.101"
    echo 'cannot read PR 101' >"$FIX/await.2"
    queue -j 2
    is 0 && did '^end 2' && did '^queue merged 101' && did '^queue merged 102' && count 1 '^start 2$'
}
unknown_gate_after_the_checks_is_retried() { gate_outage "$1" 1; }
unknown_gate_before_the_merge_is_retried() { gate_outage "$1" 2; }
unknown_gate_is_retried_a_bounded_number_of_times() {
    world "$1" 1:None
    open_pr 1; echo all >"$FIX/gate-fails.101"
    queue
    is 1 && count 5 '^gate 101' && did_not '^queue merged'
}
unusable_main_lets_running_sessions_finish() {
    world "$1" 1:None 2:None 3:None
    : >"$FIX/barrier"; : >"$FIX/dirty.1"
    echo 'uncommitted changes' >"$FIX/await.2"
    queue -j 2
    is 2 && did '^end 2' && did_not '^start 3'
}
# after_one_refusal <world> <what GitHub then answers>
after_one_refusal() {
    world "$1" 1:None
    open_pr 1; echo "$2" >"$FIX/refuse-once"
    queue
    is 0 && before '^refused' '^queue merged 101'
}
unknown_state_after_a_refused_merge_is_retried() { after_one_refusal "$1" unknown; }
unknown_view_after_a_refused_merge_is_retried() { after_one_refusal "$1" empty; }
unknown_owner_merge_during_an_update_is_no_problem() {
    world "$1" 1:None
    open_pr 1; : >"$FIX/merged-on-update.101"
    edit '(.prs[0]).mergeStateStatus = "BEHIND"'
    queue
    is 0 && did '^update 101' && did_not '^queue merged'
}
unknown_class_gate_keeps_the_pending_review() {
    world "$1" 1:None
    open_pr 1; echo 3 >"$FIX/gate-fails.101" # auto, owner (new head), then --class
    edit '(.prs[0]).mergeStateStatus = "BEHIND"'
    queue
    is 0 && count 1 '^start pr 101' && did 'queue merged 101 .*--match-head-commit head1u$'
}
unknown_pr_that_cannot_be_read_needs_the_owner() {
    world "$1" 1:None
    open_pr 1; : >"$FIX/view-fails.101"
    queue
    is 1 && { grep -q 'PR 101 needs you: cannot read it' "$FIX/out" || fail "no message"; }
}
unknown_reads_count_only_in_a_row() {
    world "$1" 1:None
    open_pr 1; : >"$FIX/owner.101"; : >"$FIX/flaps.101"
    queue
    is 0 && did '^owner merged 101'
}
unknown_state_for_a_short_while_is_waited_out() {
    world "$1" 1:None
    open_pr 1; echo 3 >"$FIX/unknown-views.101"
    queue
    is 0 && did '^queue merged 101'
}
unknown_state_after_an_update_does_not_stall_merges() {
    world "$1" 1:None 2:None
    open_pr 1; open_pr 2; echo 1000 >"$FIX/stuck-unknown.101"
    edit '.prs[].mergeStateStatus = "BEHIND"'
    queue
    is 1 && did '^queue merged 102' && did_not '^queue merged 101' &&
        { grep -q 'PR 101 needs you' "$FIX/out" || fail "no message"; }
}
# goal_world <world>: a goal that is due, and nothing else.
goal_world() {
    world "$1" 1:None
    edit '(.issues[0]).title = "GOAL: g"'
    : >"$FIX/goal-tasks"; : >"$FIX/goal.1"
}
failed_query_after_a_session_is_not_an_empty_list() {
    goal_world "$1"; : >"$FIX/then-outage"
    queue
    is 1 && { grep -q 'issue 1: cannot list issues' "$FIX/out" || fail "no message"; }
}
# Unapproved proposals are no work for the queue, and no reason to fail.
proposed_issues_are_left_to_the_owner() {
    world "$1" 1:None 2:None
    edit '(.issues[] | .labels) = [{name: "proposed"}]'
    queue; wait $!; RC=$?
    is 0 || return 1
    did_not '^start' && { grep -q 'no open issues' "$FIX/out" || fail "proposed issues counted"; }
}
# held <world> <how the PR would need a session> <why it gets none>
held() {
    world "$1" 1:None
    open_pr 1
    case "$2" in
        conflict) edit '(.prs[0]).mergeStateStatus = "DIRTY"' ;;
        checks) : >"$FIX/fail.101" ;;
    esac
    case "$3" in
        proposed) edit '(.issues[0]).labels = [{name: "proposed"}]' ;;
        unknown) : >"$FIX/issue-view-fails" ;;
    esac
    queue
    did_not '^start'
}
# parked: an unapproved PR waits for the owner, which is no failure.
parked() { held "$1" "$2" proposed && is 0 && { grep -q 'PR 101 parked' "$FIX/out" || fail "no message"; }; }
proposed_pr_with_a_conflict_is_parked() { parked "$1" conflict; }
proposed_pr_with_failed_checks_is_parked() { parked "$1" checks; }
unknown_labels_start_no_session() {
    held "$1" conflict unknown && is 1 &&
        { grep -q 'PR 101 needs you: cannot read the labels of issue 1' "$FIX/out" || fail "no message"; }
}
# Two sessions, each after four unreadable answers: only reads in a row count.
unknown_labels_count_only_in_a_row() {
    world "$1" 1:None
    open_pr 1
    edit '(.prs[0]).mergeStateStatus = "DIRTY"'
    : >"$FIX/fail.101"
    printf '%s\n' 1 2 3 4 6 7 8 9 >"$FIX/issue-view-bad"
    queue
    is 0 && count 2 '^start pr 101' && did '^queue merged 101'
}
claimed_last_goal_closes_without_a_problem() {
    goal_world "$1"
    queue
    is 0 && did '^start 1' && { grep -q 'no open issues' "$FIX/out" || fail "no final message"; }
}
failed_checks_get_one_session() {
    world "$1" 1:None
    open_pr 1
    : >"$FIX/fail.101"
    queue
    is 0 && before '^wait 101' '^start pr 101' && count 2 '^wait 101' && did '^queue merged 101'
}
claimed_by_another_session_is_left_alone() {
    world "$1" 1:None 2:None 3:None
    open_pr 1
    sleep 300 >/dev/null 2>&1 &
    local other=$!
    # shellcheck disable=SC2015 # either failed claim must stop the row
    FACTORY_OWNER_PID=$other "$Q/tools/factory" claim 1 >/dev/null &&
        FACTORY_OWNER_PID=$other "$Q/tools/factory" claim 3 >/dev/null || { kill "$other"; return 1; }
    queue -j 2
    kill "$other"
    is 1 && did '^queue merged 102' && did_not '101|^start 1$|^start 3$' && count 1 '^start'
}
max_sessions_is_kept() {
    world "$1" 1:None 2:None
    queue -j 2 1
    is 0 && count 1 '^start [0-9]' && { grep -q 'session limit (1) reached' "$FIX/out" || fail "no limit message"; }
}
refused_merge_keeps_the_real_error() {
    world "$1" 1:None
    open_pr 1; : >"$FIX/refuse"
    queue
    is 1 && count 5 '^refused' && { grep -q 'GraphQL: real error from the merge' "$FIX/out" || fail "error hidden"; } && no_hints
}
failed_session_is_an_error() {
    world "$1" 1:None
    : >"$FIX/crash"
    queue
    is 2 && count 1 '^start'
}
usage_errors() {
    world "$1" 1:None
    local a
    for a in "-j 0" "-j x" "-j" "x"; do
        # shellcheck disable=SC2086 # one word per argument
        queue $a; is 2 && did_not '^start' || return 1
    done
}
interrupt_stops_every_session() {
    world "$1" 1:None 2:None
    : >"$FIX/hang"; : >"$FIX/children"
    set -m # a background job of a script ignores SIGINT otherwise
    QUEUE_POLL=1 "$Q/tools/queue" -j 2 >"$FIX/out" 2>&1 &
    local pid=$!
    set +m
    for _ in $(seq 1 150); do [ "$(grep -c . "$FIX/children")" -ge 2 ] && break; sleep 0.1; done
    [ "$(grep -c . "$FIX/children")" -eq 2 ] || { kill "$pid"; fail "sessions not started"; return 1; }
    kill -INT "$pid"
    wait "$pid"; RC=$?
    is 130 || return 1
    local p survivors=""
    # shellcheck disable=SC2013 # one pid per line, a word each
    for p in $(cat "$FIX/children"); do
        ! kill -0 "$p" 2>/dev/null || { kill "$p"; survivors="$survivors $p"; }
    done
    [ -z "$survivors" ] || { fail "processes survived:$survivors"; return 1; }
    [ ! -e "$Q/.git/queue.lock" ] || fail "lock left"
}

status=0
for t in $(declare -F | awk '{print $3}' | grep -E '^(a|parallel|serial|owner|conflict|failed|claimed|max|proposed|refused|usage|interrupt|unknown|unusable)_'); do
    if ("$t" "$t"); then echo "ok   $t"; else echo "FAILED $t"; status=1; fi
done
exit $status
