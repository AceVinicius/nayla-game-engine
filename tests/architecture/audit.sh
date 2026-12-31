#!/bin/bash
# Tests of the scheduled audits (rules/tasks.md § Audits): `factory issues` and
# `propose`, and tools/audit, on a throwaway repository. gh, claude, launchctl
# and uname are stubs; GitHub and launchd are never reached.
# The test rows are functions run by name.
# shellcheck disable=SC2329
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORK="$(mktemp -d)" || exit 1
WORK="$(cd "$WORK" && pwd -P)" || exit 1
trap 'kill "${SLEEPER:-}" 2>/dev/null; rm -rf "${WORK:?}"' EXIT
mkdir "$WORK/bin" || exit 1

# gh: `issue list` answers from $FIX/issues.json (missing: a failed call).
cat >"$WORK/bin/gh" <<'STUB'
#!/bin/bash
q="" prev="" search=""
for a in "$@"; do
    [ "$prev" = -q ] && q="$a"
    [ "$prev" = --search ] && search="$a"
    prev="$a"
done
case "$1 $2" in
    "issue list")
        [ -f "$FIX/issues.json" ] || { echo "HTTP 502" >&2; exit 1; }
        echo "hint: if you need to wait, use events"
        jq -r "$q" "$FIX/issues.json" ;;
    "issue view")
        jq -r "$q" "$FIX/view.json" ;;
    "label list")
        [ -f "$FIX/labels.json" ] || { echo "HTTP 502" >&2; exit 1; }
        # Like gh: with no match it prints nothing and does not run -q.
        found="$(jq -c --arg s "$search" 'map(select(.name | contains($s)))' "$FIX/labels.json")"
        [ "$found" = '[]' ] || jq -r "$q" <<<"$found" ;;
    "issue create")
        printf '%s\0' "$@" >"$FIX/created"
        [ ! -e "$FIX/create-fails" ] || exit 1
        if [ -e "$FIX/slow-create" ]; then
            sleep 1
            echo x >>"$FIX/creates"
            jq '. + [{number: 99, state: "OPEN", title: "new", labels: [{name: "proposed"}]}]' \
                "$FIX/issues.json" >"$FIX/issues.$$" && mv "$FIX/issues.$$" "$FIX/issues.json"
        fi
        echo "https://github.com/owner/repo/issues/99" ;;
    *) echo "stub gh: unexpected call: $*" >&2; exit 1 ;;
esac
STUB
# claude: records its arguments and directory; says what $FIX/says holds.
cat >"$WORK/bin/claude" <<'STUB'
#!/bin/bash
printf '%s\n' "$@" >"$FIX/args"
pwd -P >"$FIX/cwd"
git rev-parse HEAD >"$FIX/head"
if [ -e "$FIX/hang" ]; then
    sleep 60 &
    echo $! >"$FIX/child"
    wait
fi
cat "$FIX/says" 2>/dev/null || echo "audit: done"
exit "$(cat "$FIX/exit" 2>/dev/null || echo 0)"
STUB
cat >"$WORK/bin/launchctl" <<'STUB'
#!/bin/bash
echo "$*" >>"$FIX/launchctl"
[ "$1" != bootstrap ] || [ ! -e "$FIX/bootstrap-fails" ]
STUB
cat >"$WORK/bin/uname" <<'STUB'
#!/bin/bash
cat "$FIX/os" 2>/dev/null || echo Darwin
STUB
printf '#!/bin/sh\nexit 0\n' >"$WORK/bin/cmake"
chmod +x "$WORK"/bin/* || exit 1
export PATH="$WORK/bin:$PATH" FACTORY_REPO=owner/repo GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
export GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@t GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@t
unset CLAUDE_PID FACTORY_OWNER_PID FACTORY_ROOT

fixtures() {
    FIX="$WORK/$1"; export FIX
    REPO="$FIX/repo" HOME="$FIX/home"; export HOME
    mkdir -p "$HOME" "$FIX/tmp" && export TMPDIR="$FIX/tmp" &&
        git init -q --bare -b main "$FIX/origin.git" && git init -q -b main "$REPO" &&
        mkdir -p "$REPO/tools" "$REPO/.claude/skills/audit-qa" &&
        cp "$ROOT/tools/factory" "$ROOT/tools/audit" "$REPO/tools/" &&
        cp "$ROOT/.claude/skills/audit-qa/SKILL.md" "$REPO/.claude/skills/audit-qa/" &&
        git -C "$REPO" add -A && git -C "$REPO" commit -qm i &&
        git -C "$REPO" remote add origin "$FIX/origin.git" && git -C "$REPO" push -q origin main || exit 1
    echo '[]' >"$FIX/issues.json"
    echo '[{"name":"proposed"}]' >"$FIX/labels.json"
}
# issue <number> <state> <title> [label]
issue() {
    jq -nc --argjson n "$1" --arg s "$2" --arg t "$3" --arg l "${4:-}" \
        '{number: $n, state: $s, title: $t, labels: (if $l == "" then [] else [{name: $l}] end)}'
}
issues() { printf '%s\n' "$@" | jq -s . >"$FIX/issues.json"; }
fail() { echo "  $*"; printf '%s\n' "${OUT:-}" | sed 's/^/    out: /'; return 1; }
is() { [ "$RC" -eq "$1" ] || fail "$2: exit $RC, wanted $1"; }
says() { [[ "$OUT" == *"$1"* ]] || fail "output misses '$1'"; }
factory() { OUT="$("$REPO/tools/factory" "$@" 2>&1)"; RC=$?; }
audit() { OUT="$("$REPO/tools/audit" "$@" 2>&1)"; RC=$?; }

BODY=$'## Acceptance\n- [ ] a. Proof: test t\n\n## Dependencies\nNone\n'
propose() { OUT="$(printf '%s' "${2-$BODY}" | "$REPO/tools/factory" propose "$1" - 2>&1)"; RC=$?; }
not_created() { [ ! -e "$FIX/created" ] || fail "$1: an issue was created"; }

issues_lists_every_state_and_label() {
    issues "$(issue 1 OPEN 'a|b' proposed)" "$(issue 2 CLOSED c)"
    factory issues; is 0 list || return 1
    says '#1 [OPEN] [proposed] a|b' && says '#2 [CLOSED] [] c' || return 1
    rm "${FIX:?}/issues.json"
    factory issues; is 2 "gh down"
}
issues_view_shows_the_proposed_label() {
    # shellcheck disable=SC2016 # a jq variable, not shell
    local view='{number: 7, title: "t", state: "OPEN", body: "b", author: {login: "owner"}, labels: $l}'
    jq -n --argjson l '[{"name":"proposed"}]' "$view" >"$FIX/view.json"
    factory issue 7; is 0 proposed || return 1
    says '#7 t [OPEN]' && says 'Labels: proposed' && says 'not approved' || return 1
    jq -n --argjson l '[]' "$view" >"$FIX/view.json"
    factory issue 7; is 0 "no label" || return 1
    [[ "$OUT" != *Labels:* && "$OUT" != *approved* ]] || fail "labels shown for none"
}
propose_adds_label_assignee_and_project() {
    propose 'fix: x'; is 0 create || return 1
    says issues/99 || return 1
    local args; args="$(tr '\0' '\n' <"$FIX/created")"
    OUT="$args"
    for want in $'--label\nproposed' $'--assignee\n@me' $'--project\nNayla Game Engine' \
        $'--title\nfix: x' $'--repo\nowner/repo' 'Proof: test t'; do
        says "$want" || return 1
    done
}
propose_stops_at_the_cap() {
    issues "$(issue 1 OPEN a proposed)" "$(issue 2 OPEN b proposed)" "$(issue 3 CLOSED c proposed)" "$(issue 4 OPEN d)"
    factory propose --room; is 0 room || return 1
    [ "$OUT" = 1 ] || { fail "room is not 1"; return 1; }
    issues "$(issue 1 OPEN a proposed)" "$(issue 2 OPEN b proposed)" "$(issue 3 OPEN c proposed)"
    factory propose --room; is 3 "no room" || return 1
    propose new; is 3 cap || return 1
    says "cap" && not_created cap
}
propose_refuses_a_known_title() {
    issues "$(issue 1 CLOSED 'Fix the Leak')"
    propose ' fix the leak '; is 2 "closed duplicate" || return 1
    says 'already has this title' || return 1
    not_created duplicate
}
propose_unknown_list_is_refusal() {
    rm "${FIX:?}/issues.json"
    propose new; is 2 "gh down" || return 1
    says 'cannot list issues' || return 1
    not_created "gh down" || return 1
    factory propose --room; is 2 "room unknown" || return 1
    jq -n '[range(1000) | {number: ., state: "CLOSED", title: "t\(.)", labels: []}]' >"$FIX/issues.json"
    propose new; is 2 "list may be cut" || return 1
    says 'cannot list issues' || return 1
    not_created "cut list"
}
propose_refuses_a_bad_body_or_title() {
    local body
    for body in '' $'## Dependencies\nNone\n' $'## Acceptance\n- [ ] a\n\n## Dependencies\nNone\n' \
        $'## Acceptance\n- [ ] a. Proof: t\n' $'## Acceptance\n- [ ] a. Proof: t\n## Dependencies\n' \
        $'## Acceptance\n- [ ] a. Proof: t\n## Dependencies\nthe other one\n'; do
        propose new "$body"; is 2 "body '$body'" || return 1
        says 'propose: the body needs' || return 1
        not_created "body '$body'" || return 1
    done
    propose ''; is 2 "empty title" || return 1
    says 'the title must be' || return 1
    propose $'a\nb'; is 2 "two-line title" || return 1
    printf '%s' "$BODY" >"$FIX/body"
    factory propose new "$FIX/body"; is 2 "a file path" || return 1
    says 'usage:' || return 1
    not_created title
}
propose_reports_a_failed_create() {
    : >"$FIX/create-fails"
    propose new; is 2 "create failed" && says 'gh issue create failed'
}

propose_in_parallel_keeps_the_cap() {
    issues "$(issue 1 OPEN a proposed)" "$(issue 2 OPEN b proposed)"
    : >"$FIX/slow-create"
    printf '%s' "$BODY" | "$REPO/tools/factory" propose first - >/dev/null 2>&1 & local a=$!
    printf '%s' "$BODY" | "$REPO/tools/factory" propose second - >/dev/null 2>&1 & local b=$!
    wait "$a"; local ra=$?
    wait "$b"; local rb=$?
    OUT="exits $ra $rb"
    [ "$(grep -c . "$FIX/creates")" = 1 ] || { fail "not exactly one issue created"; return 1; }
    [ "$((ra + rb))" = 3 ] || fail "wanted one success and one cap refusal"
}
propose_lock_of_a_dead_process_is_taken() {
    mkdir -p "$REPO/.git/claims" && echo "999999 long ago" >"$REPO/.git/claims/propose.1" || return 1
    propose new; is 0 "dead holder"
}
propose_refuses_while_the_lock_is_held() {
    sleep 60 >/dev/null 2>&1 & SLEEPER=$!
    FACTORY_OWNER_PID=$SLEEPER "$REPO/tools/factory" claim propose >/dev/null || return 1
    export PROPOSE_WAIT=1
    propose new; is 2 "held" || return 1
    says 'another propose' && not_created held
    local rc=$?
    kill "$SLEEPER"
    return "$rc"
}

sha_file() { echo "$REPO/.git/audit/qa.sha"; }
clean() {
    [ "$(git -C "$REPO" worktree list | wc -l | tr -d ' ')" = 1 ] || { fail "$1: worktree left"; return 1; }
    [ -z "$(ls "$TMPDIR")" ] || { OUT="$(ls "$TMPDIR")"; fail "$1: temp files left"; return 1; }
    [ -z "$(git -C "$REPO" status --porcelain)" ] || fail "$1: the checkout changed"
}
ran() { [ -e "$FIX/args" ] || fail "$1: claude not started"; }
not_ran() { [ ! -e "$FIX/args" ] || fail "$1: claude started"; }
has() { grep -qxF -- "$1" "$FIX/args" || { OUT="$(cat "$FIX/args")"; fail "claude argument '$1' missing"; }; }

audit_runs_origin_main_in_its_own_worktree() {
    git -C "$REPO" switch -qc feature && git -C "$REPO" commit -q --allow-empty -m local || return 1
    audit qa; is 0 run || return 1
    ran run && clean run || return 1
    [ "$(cat "$FIX/head")" = "$(git -C "$REPO" rev-parse origin/main)" ] || { fail "not origin/main"; return 1; }
    [ "$(cat "$FIX/cwd")" != "$REPO" ] || { fail "ran in the checkout"; return 1; }
    [ "$(cat "$(sha_file)")" = "$(git -C "$REPO" rev-parse origin/main)" ] || { fail "sha not recorded"; return 1; }
    ls "$REPO"/.git/audit-logs/*qa.log >/dev/null || return 1
    rm "${FIX:?}/args"
    audit qa; is 0 "second run" || return 1
    says unchanged && not_ran unchanged
}
# The values of $1: what follows it up to the next flag.
values() { awk -v f="$1" '/^--/ { on = ($0 == f); next } on' "$FIX/args"; }
audit_is_least_privilege() {
    audit qa; is 0 run || return 1
    local flag want got
    for flag in --permission-mode=dontAsk --setting-sources=project --tools=Read,Grep,Glob,Bash --model=sonnet; do
        want="${flag#*=}" flag="${flag%%=*}"
        got="$(values "$flag")"
        [ "$got" = "$want" ] && [ "$(grep -cxF -- "$flag" "$FIX/args")" = 1 ] ||
            { fail "$flag is '$got', wanted '$want' once"; return 1; }
    done
    has /audit-qa && has --strict-mcp-config || return 1
    want=$'Read(./**)\nBash(tools/factory issues)\nBash(tools/factory issue *)\nBash(tools/factory rule *)\nBash(tools/factory propose *)'
    got="$(values --allowedTools)"
    [ "$got" = "$want" ] || { OUT="$got"; fail "the allow list changed"; return 1; }
    local a
    got="$(values --disallowedTools)"
    for a in Edit Write NotebookEdit 'mcp__*' 'Bash(git *)' 'Bash(gh *)' 'Bash(tools/factory prove *)'; do
        grep -qxF -- "$a" <<<"$got" || { OUT="$got"; fail "'$a' is not denied"; return 1; }
    done
    ! grep -qE -- '^--(dangerously|allow-dangerously|add-dir|settings)' "$FIX/args" || fail "a flag widens the session"
}
# A command that .claude/settings.json allows and the audit does not need is
# denied: a new allow rule there must not reach the audit.
audit_denies_what_the_project_allows() {
    audit qa; is 0 run || return 1
    local rule cmd deny ok n=0
    values --allowedTools >"$FIX/allowed"
    values --disallowedTools >"$FIX/denied"
    while IFS= read -r rule; do
        cmd="${rule#Bash(}"; cmd="${cmd%:\*)}"
        ! grep -qF "Bash($cmd " "$FIX/allowed" || continue
        ok=0 n=$((n + 1))
        while IFS= read -r deny; do
            deny="${deny#Bash(}"; deny="${deny% \*)}"
            [[ "$cmd " != "$deny "* ]] || ok=1
        done < <(grep '^Bash(' "$FIX/denied")
        [ "$ok" = 1 ] || { fail "$rule is allowed to the audit"; return 1; }
    done < <(jq -r '.permissions.allow[]' "$ROOT/.claude/settings.json" | grep '^Bash(')
    [ "$n" -gt 20 ] || fail "only $n rules checked"
}
audit_failure_records_nothing() {
    echo 1 >"$FIX/exit"
    audit qa; is 1 "claude failed" || return 1
    [ ! -e "$(sha_file)" ] || { fail "sha recorded after a failure"; return 1; }
    clean "failed run" || return 1
    echo 0 >"$FIX/exit"; echo "a command was refused" >"$FIX/says"
    audit qa; is 1 "no done line" || return 1
    [ ! -e "$(sha_file)" ] || fail "sha recorded without the done line"
}
audit_done_must_be_the_last_line() {
    printf 'audit: done\nbut a later command was refused\n' >"$FIX/says"
    audit qa; is 1 "done line not last" || return 1
    [ ! -e "$(sha_file)" ] || { fail "sha recorded"; return 1; }
    printf 'report\naudit: done\n\n  \n' >"$FIX/says"
    audit qa; is 0 "blank lines after it"
}
audit_skips_at_the_cap() {
    issues "$(issue 1 OPEN a proposed)" "$(issue 2 OPEN b proposed)" "$(issue 3 OPEN c proposed)"
    audit qa; is 0 cap || return 1
    says cap && not_ran cap && clean cap
}
audit_unknown_cap_is_an_error() {
    rm "${FIX:?}/issues.json"
    audit qa; is 2 "gh down" || return 1
    says 'how many proposals' || return 1
    not_ran "gh down"
}
audit_needs_the_label() {
    local other
    for other in bug proposed-later; do
        echo "[{\"name\":\"$other\"}]" >"$FIX/labels.json"
        audit qa; is 2 "only the label $other" || return 1
        says 'gh label create proposed' || return 1
        not_ran "no label" && clean "no label" || return 1
    done
    rm "${FIX:?}/labels.json"
    audit qa; is 2 "labels unknown" || return 1
    says 'cannot list labels' && not_ran "labels unknown"
}
# gone <pid>: the process ends within 5 seconds.
gone() { local i; for i in 1 2 3 4 5; do kill -0 "$1" 2>/dev/null || return 0; sleep 1; done; kill "$1"; return 1; }
# Output goes to a file: a surviving child must not keep $(...) open.
audit_stops_a_run_that_takes_too_long() {
    : >"$FIX/hang"
    AUDIT_TIMEOUT=2 "$REPO/tools/audit" qa >"$FIX/out" 2>&1; RC=$?; OUT="$(cat "$FIX/out")"
    is 1 timeout || return 1
    says 'timed out' || return 1
    gone "$(cat "$FIX/child")" || { fail "claude's child survived"; return 1; }
    [ ! -e "$(sha_file)" ] || { fail "sha recorded after a timeout"; return 1; }
    clean timeout
}
audit_interrupted_stops_claude() {
    : >"$FIX/hang"
    "$REPO/tools/audit" qa >"$FIX/out" 2>&1 &
    local pid=$!
    for _ in 1 2 3 4 5 6 7 8 9 10; do [ ! -s "$FIX/child" ] || break; sleep 1; done
    [ -s "$FIX/child" ] || { OUT="$(cat "$FIX/out")"; kill "$pid"; fail "claude not started"; return 1; }
    kill -TERM "$pid"
    gone "$(cat "$FIX/child")" || { fail "claude's child survived"; return 1; }
    wait "$pid"; RC=$?; OUT="$(cat "$FIX/out")"
    is 130 interrupted && clean interrupted
}
audit_skips_while_another_runs() {
    sleep 300 >/dev/null 2>&1 & SLEEPER=$!
    FACTORY_OWNER_PID=$SLEEPER "$REPO/tools/factory" claim audit >/dev/null || return 1
    audit qa; is 0 busy || return 1
    says "another audit" && not_ran busy || return 1
    kill "$SLEEPER"; wait "$SLEEPER" 2>/dev/null
    audit qa; is 0 "lock of a dead audit" || return 1
    ran "after the dead one"
}
audit_needs_origin_and_skill() {
    git -C "$REPO" remote set-url origin "$FIX/gone" || return 1
    audit qa; is 2 "fetch failed" || return 1
    says 'cannot fetch' || return 1
    not_ran "fetch failed" || return 1
    git -C "$REPO" remote set-url origin "$FIX/origin.git" && git -C "$REPO" rm -rq .claude &&
        git -C "$REPO" commit -qm x && git -C "$REPO" push -q origin main || return 1
    audit qa; is 2 "no skill on origin/main" || return 1
    says 'has no audit-qa skill' || return 1
    not_ran "no skill" && clean "no skill"
}
audit_usage_errors() {
    local a
    for a in '' nope 'qa qa' --install '--install nope' '--bogus qa'; do
        # shellcheck disable=SC2086 # split on purpose
        audit $a; is 2 "'$a'" || return 1
        says 'usage:' || return 1
    done
    not_ran usage
}

plist() { echo "$HOME/Library/LaunchAgents/com.nayla.audit-qa.plist"; }
install_writes_a_weekly_launch_agent() {
    audit --install qa; is 0 install || return 1
    OUT="$(cat "$(plist)")" || return 1
    says "<string>$REPO/tools/audit</string>" && says '<string>qa</string>' && says '<key>Weekday</key>' &&
        says "<string>$WORK/bin:" || return 1
    local tool dir
    for tool in gh git cmake; do
        dir="$(dirname "$(command -v "$tool")")"; says "$dir" || return 1
    done
    grep -q "^bootstrap gui/$(id -u) $(plist)\$" "$FIX/launchctl" || { fail "not loaded"; return 1; }
    ! command -v plutil >/dev/null || plutil -lint "$(plist)" >/dev/null || { fail "plist invalid"; return 1; }
    # From a linked worktree, which may be removed, the main checkout is scheduled.
    git -C "$REPO" worktree add -q --detach "$FIX/wt" || return 1
    OUT="$("$FIX/wt/tools/audit" --install qa 2>&1)"; RC=$?; is 0 "from a worktree" || return 1
    grep -qF "<string>$REPO/tools/audit</string>" "$(plist)" || { fail "worktree path scheduled"; return 1; }
    audit --uninstall qa; is 0 uninstall || return 1
    [ ! -e "$(plist)" ] || { fail "plist left"; return 1; }
    grep -q "^bootout gui/$(id -u)/com.nayla.audit-qa\$" "$FIX/launchctl" || { fail "not unloaded"; return 1; }
    audit --uninstall qa; is 0 "uninstall twice"
}
install_refuses_other_hosts() {
    echo Linux >"$FIX/os"
    local mode
    for mode in --install --uninstall; do
        audit "$mode" qa; is 2 "$mode on Linux" || return 1
        says macOS || return 1
    done
    [ ! -e "$HOME/Library" ] && [ ! -e "$FIX/launchctl" ] || fail "something was written on Linux"
}
install_failures_are_errors() {
    : >"$FIX/bootstrap-fails"
    audit --install qa; is 2 "launchctl failed" || return 1
    [ ! -e "$(plist)" ] || { fail "plist left after a failed load"; return 1; }
    mkdir "$FIX/nobin" && ln -s "$(command -v git)" "$(command -v bash)" "$(command -v dirname)" "$(command -v id)" \
        "$WORK/bin/uname" "$WORK/bin/gh" "$WORK/bin/claude" "$FIX/nobin/" || return 1
    OUT="$(PATH="$FIX/nobin" "$REPO/tools/audit" --install qa 2>&1)"; RC=$?
    is 2 "no cmake" || return 1
    says cmake && { [ ! -e "$(plist)" ] || fail "plist written without cmake"; }
}

status=0
for t in $(declare -F | awk '$3 ~ /^(issues|propose|audit|install)_/ {print $3}'); do
    if (fixtures "$t" && "$t"); then echo "ok   $t"; else echo "FAILED $t"; status=1; fi
done
exit $status
