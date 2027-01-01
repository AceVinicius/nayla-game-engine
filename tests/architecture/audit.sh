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
cp "$(git rev-parse --absolute-git-dir)/audit-run" "$FIX/run" 2>/dev/null
# A session that reassigns the variables propose might go by.
if [ -e "$FIX/reassigns" ]; then
    AUDIT_ROLE="$(cat "$FIX/reassigns")" AUDIT_DRY_RUN=
    export AUDIT_ROLE AUDIT_DRY_RUN
fi
# What a session would file: one propose per title in $FIX/proposes.
if [ -e "$FIX/proposes" ]; then
    while IFS= read -r title; do
        printf '## Acceptance\n- [ ] a. Proof: t\n\n## Dependencies\nNone\n' |
            tools/factory propose "$title" - >>"$FIX/proposed" 2>&1
        echo "$?" >>"$FIX/proposed"
    done <"$FIX/proposes"
fi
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
unset CLAUDE_PID FACTORY_OWNER_PID FACTORY_ROOT AUDIT_ROLE AUDIT_DRY_RUN AUDIT_STATE_DIR AUDIT_TIMEOUT AUDIT_LOCK_WAIT
ROLES="qa security lead agent"

fixtures() {
    FIX="$WORK/$1"; export FIX
    REPO="$FIX/repo" HOME="$FIX/home"; export HOME
    mkdir -p "$HOME" "$FIX/tmp" && export TMPDIR="$FIX/tmp" &&
        git init -q --bare -b main "$FIX/origin.git" && git init -q -b main "$REPO" &&
        mkdir -p "$REPO/tools" "$REPO/.claude/skills" &&
        cp "$ROOT/tools/factory" "$ROOT/tools/audit" "$REPO/tools/" &&
        cp -R "$ROOT"/.claude/skills/audit-* "$REPO/.claude/skills/" && cp "$ROOT/.claude/audit.md" "$REPO/.claude/" &&
        git -C "$REPO" add -A && git -C "$REPO" commit -qm i &&
        git -C "$REPO" remote add origin "$FIX/origin.git" && git -C "$REPO" push -q origin main || exit 1
    echo '[]' >"$FIX/issues.json"
    echo '[{"name":"proposed"}]' >"$FIX/labels.json"
    as qa
}
# as <role> [<dry run file>]: what tools/audit writes for the session, here for $REPO.
as() { printf '%s\n%s\n' "$1" "${2:-}" >"$REPO/.git/audit-run"; }
# issue <number> <state> <title> [label] [body]
issue() {
    jq -nc --argjson n "$1" --arg s "$2" --arg t "$3" --arg l "${4:-}" --arg b "${5:-}" \
        '{number: $n, state: $s, title: $t, body: $b, labels: (if $l == "" then [] else [{name: $l}] end)}'
}
# proposal <number> <role>: an open proposal of that role.
proposal() { issue "$1" OPEN "p$1" proposed $'text\r\n\r\n<!-- audit-role: '"$2"$' -->\r'; }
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
propose_cap_is_per_role() {
    issues "$(proposal 1 qa)" "$(proposal 2 qa)" "$(proposal 3 qa)" "$(proposal 4 security)"
    factory propose --room; is 3 "qa full" || return 1
    as security; factory propose --room; is 0 security || return 1
    [ "$OUT" = 2 ] || { fail "security room is not 2"; return 1; }
    propose new; is 0 "security files while qa is full"
}
# Proposals of the pilot carry no marker.
propose_counts_an_unmarked_proposal_as_qa() {
    issues "$(issue 1 OPEN a proposed)"
    factory propose --room
    [ "$OUT" = 2 ] || { fail "not counted for qa"; return 1; }
    as lead; factory propose --room
    [ "$OUT" = 3 ] || fail "counted for lead"
}
# The marker propose appends wins over one the session wrote in the body.
propose_marks_the_role_of_the_audit() {
    as lead
    propose new "$BODY"$'\n## Review\n<!-- audit-role: qa -->\n'; is 0 create || return 1
    OUT="$(tr '\0' '\n' <"$FIX/created")"
    [ "$(grep '^<!-- audit-role' <<<"$OUT" | tail -n 1)" = '<!-- audit-role: lead -->' ] || { fail "marker"; return 1; }
    issues "$(issue 1 OPEN a proposed $'<!-- audit-role: qa -->\n\n<!-- audit-role: lead -->')"
    factory propose --room
    [ "$OUT" = 2 ] || fail "the last marker does not decide"
}
propose_needs_a_known_role() {
    local role
    for role in '' 'q a' 'Qa' zzz '../audit-qa'; do
        as "$role"
        propose new; is 2 "role '$role'" || return 1
        says 'not an audit' && not_created "role '$role'" || return 1
        factory propose --room; is 2 "room, role '$role'" || return 1
    done
    rm "${REPO:?}/.git/audit-run"
    AUDIT_ROLE=qa propose new; is 2 "no audit file" || return 1
    says 'not an audit' && not_created "no audit file"
}
propose_ignores_the_environment() {
    as security "$FIX/dry"
    AUDIT_ROLE=qa AUDIT_DRY_RUN='' propose new; is 0 dry || return 1
    says 'dry run' && not_created environment || return 1
    grep -q 'audit-role: security' "$FIX/dry" || fail "role from the environment"
}
propose_refuses_a_secret() {
    local name
    for name in GH_TOKEN GITHUB_TOKEN CLAUDE_CODE_OAUTH_TOKEN; do
        export "$name=s3cr3t-$name"
        propose new "$BODY"$'\n## Review\n'"x s3cr3t-$name y"; is 2 "$name in the body" || return 1
        says "$name" && not_created "$name in the body" || return 1
        [[ "$OUT" != *s3cr3t* ]] || { fail "$name printed"; return 1; }
        propose "leak s3cr3t-$name"; is 2 "$name in the title" || return 1
        not_created "$name in the title" || return 1
        export "$name="
    done
    propose new; is 0 "empty values match nothing"
}
propose_refuses_a_title_of_another_role() {
    issues "$(proposal 1 security)"
    propose P1; is 2 "title of another role" || return 1
    says 'already has this title' && not_created duplicate
}
propose_dry_run_creates_nothing() {
    as qa "$FIX/dry"
    echo '[]' >"$FIX/labels.json"
    factory propose --room; is 0 "room without the label" || return 1
    [ "$OUT" = 3 ] || { fail "room is not 3"; return 1; }
    propose 'first' ''; is 2 "bad body" || return 1
    propose 'first'; is 0 dry || return 1
    says 'dry run' && not_created dry || return 1
    OUT="$(cat "$FIX/dry")"
    says 'would create: first' && says 'Proof: test t' && says 'audit-role: qa' || return 1
    propose 'First'; is 2 "same title twice" || return 1
    propose second; is 0 second || return 1
    propose third; is 0 third || return 1
    propose fourth; is 3 "the cap counts dry proposals" || return 1
    factory propose --room; is 3 "no room" || return 1
    not_created "dry run"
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

sha_file() { echo "$REPO/.git/audit/${1:-qa}.sha"; }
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
    local role flag want got a
    for role in $ROLES; do
        audit --force "$role"; is 0 "$role" || return 1
        for flag in --permission-mode=dontAsk --setting-sources=project --tools=Read,Grep,Glob,Bash --model=sonnet; do
            want="${flag#*=}" flag="${flag%%=*}"
            got="$(values "$flag")"
            [ "$got" = "$want" ] && [ "$(grep -cxF -- "$flag" "$FIX/args")" = 1 ] ||
                { fail "$role: $flag is '$got', wanted '$want' once"; return 1; }
        done
        has "/audit-$role" && has --strict-mcp-config || return 1
        want=$'Read(./**)\nBash(tools/factory issues)\nBash(tools/factory issue *)\nBash(tools/factory rule *)\nBash(tools/factory propose *)'
        [ "$role" != agent ] || want+=$'\nBash(tools/factory usage *)'
        got="$(values --allowedTools)"
        [ "$got" = "$want" ] || { OUT="$got"; fail "$role: the allow list changed"; return 1; }
        got="$(values --disallowedTools)"
        for a in Edit Write NotebookEdit 'mcp__*' 'Bash(git *)' 'Bash(gh *)' 'Bash(tools/factory prove *)'; do
            grep -qxF -- "$a" <<<"$got" || { OUT="$got"; fail "$role: '$a' is not denied"; return 1; }
        done
        if [ "$role" = agent ]; then
            ! grep -qF 'factory usage' <<<"$got" || { fail "usage is denied to agent"; return 1; }
        else
            grep -qxF 'Bash(tools/factory usage *)' <<<"$got" || { OUT="$got"; fail "$role: usage is not denied"; return 1; }
        fi
        ! grep -qE -- '^--(dangerously|allow-dangerously|add-dir|settings)' "$FIX/args" ||
            { fail "$role: a flag widens the session"; return 1; }
    done
}
audit_writes_the_role_and_no_dry_run() {
    AUDIT_ROLE=qa AUDIT_DRY_RUN="$FIX/inherited" audit security; is 0 run || return 1
    OUT="$(cat "$FIX/run")" || return 1
    [ "$OUT" = security ] || fail "not the role of this run, or a dry run"
}
audit_session_cannot_change_role_or_dry_run() {
    local other
    printf 'one\ntwo\n' >"$FIX/proposes"
    issues "$(proposal 1 lead)" "$(proposal 2 lead)"
    for other in zzz qa; do
        echo "$other" >"$FIX/reassigns"
        audit --dry-run --force lead; is 0 "reassigned to $other" || return 1
        not_created "reassigned to $other" || return 1
        OUT="$(cat "$FIX/proposed")"
        [ "$(grep -cx 0 <<<"$OUT")" = 1 ] && [ "$(grep -cx 3 <<<"$OUT")" = 1 ] ||
            { fail "$other: the cap of lead did not hold"; return 1; }
        rm "${FIX:?}/proposed"
    done
    OUT="$(cat "$REPO"/.git/audit-logs/*-lead.log)"
    says 'audit-role: lead'
}
audit_every_role_has_a_skill() {
    local role
    for role in $ROLES; do
        OUT="$(cat "$ROOT/.claude/skills/audit-$role/SKILL.md" 2>&1)"
        says "name: audit-$role" && says 'disable-model-invocation: true' && says '.claude/audit.md' || return 1
    done
    OUT="$(cat "$ROOT/.claude/audit.md")"
    says 'audit: done' || return 1
    audit nope; is 2 "unknown role" && says "roles: $ROLES)"
}
audit_cap_of_one_role_does_not_stop_another() {
    issues "$(proposal 1 qa)" "$(proposal 2 qa)" "$(proposal 3 qa)"
    audit qa; is 0 "qa full" || return 1
    says cap && not_ran cap || return 1
    audit security; is 0 security || return 1
    ran security
}
audit_dry_run_records_and_creates_nothing() {
    echo '[]' >"$FIX/labels.json"
    printf 'one\ntwo\n' >"$FIX/proposes"
    audit --dry-run lead; is 0 dry || return 1
    ran dry && clean dry && not_created dry || return 1
    [ ! -e "$(sha_file lead)" ] || { fail "sha recorded"; return 1; }
    OUT="$(cat "$REPO"/.git/audit-logs/*-lead.log)"
    says 'audit: done' && says 'would create: one' && says 'would create: two' && says 'audit-role: lead' || return 1
    [ -z "$(ls "$REPO"/.git/audit-logs/*.proposals 2>/dev/null)" ] || fail "proposals file left"
}
# The session runs origin/main's factory: one that knows no dry run would create.
audit_dry_run_needs_a_factory_that_knows_it() {
    printf '#!/bin/sh\necho 3\n' >"$REPO/tools/factory" &&
        git -C "$REPO" commit -qam old && git -C "$REPO" push -q origin main &&
        cp "$ROOT/tools/factory" "$REPO/tools/factory" || return 1
    audit --dry-run qa; is 2 "old factory" || return 1
    says 'knows no dry run' && not_ran "old factory" || return 1
    audit qa; is 0 "a real run does not need it"
}
audit_failed_dry_run_keeps_the_proposals() {
    echo one >"$FIX/proposes"
    echo 1 >"$FIX/exit"
    audit --dry-run qa; is 1 failed || return 1
    OUT="$(cat "$REPO"/.git/audit-logs/*-qa.log)"
    says 'would create: one'
}
audit_force_ignores_an_unchanged_main() {
    audit qa; is 0 first || return 1
    rm "${FIX:?}/args"
    audit --force qa; is 0 forced || return 1
    ran forced || return 1
    rm "${FIX:?}/args"
    audit --dry-run qa; is 0 "dry without force" || return 1
    says unchanged && not_ran unchanged || return 1
    audit --dry-run --force qa; is 0 "dry forced" || return 1
    ran "dry forced"
}
# What a CI runner needs: Linux, and a state directory it can cache.
audit_takes_the_state_directory_from_the_environment() {
    echo Linux >"$FIX/os"
    export AUDIT_STATE_DIR="$FIX/cache/state"
    audit qa; is 0 run || return 1
    [ "$(cat "$AUDIT_STATE_DIR/qa.sha")" = "$(git -C "$REPO" rev-parse origin/main)" ] || { fail "sha not there"; return 1; }
    [ ! -e "$(sha_file)" ] || { fail "sha in the git directory too"; return 1; }
    rm "${FIX:?}/args"
    audit qa; is 0 "second run" || return 1
    says unchanged && not_ran unchanged
}
# A command that .claude/settings.json allows and the audit does not need is
# denied: a new allow rule there must not reach the audit.
audit_denies_what_the_project_allows() {
    local role
    for role in $ROLES; do
        audit --force "$role"; is 0 "$role" || return 1
        denies_the_rest || return 1
    done
}
denies_the_rest() {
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
gone() { for _ in 1 2 3 4 5; do kill -0 "$1" 2>/dev/null || return 0; sleep 1; done; kill "$1"; return 1; }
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
# launchd starts every job missed during sleep at once: a scheduled run waits.
audit_scheduled_run_waits_for_the_lock() {
    sleep 60 >/dev/null 2>&1 & SLEEPER=$!
    FACTORY_OWNER_PID=$SLEEPER "$REPO/tools/factory" claim audit >/dev/null || return 1
    AUDIT_LOCK_WAIT=30 "$REPO/tools/audit" qa >"$FIX/out" 2>&1 &
    local pid=$!
    sleep 2
    kill -0 "$pid" 2>/dev/null && [ ! -e "$FIX/args" ] ||
        { OUT="$(cat "$FIX/out")"; kill "$SLEEPER"; fail "did not wait"; return 1; }
    # main moves while it waits: the run takes the commit after the lock.
    git -C "$REPO" commit -q --allow-empty -m later && git -C "$REPO" push -q origin main || return 1
    kill "$SLEEPER"; wait "$SLEEPER" 2>/dev/null
    wait "$pid"; RC=$?; OUT="$(cat "$FIX/out")"
    is 0 "after the wait" || return 1
    ran "after the wait" || return 1
    [ "$(cat "$(sha_file)")" = "$(git -C "$REPO" rev-parse main)" ] || fail "not the commit after the lock"
}
audit_wait_for_the_lock_is_bounded() {
    sleep 60 >/dev/null 2>&1 & SLEEPER=$!
    FACTORY_OWNER_PID=$SLEEPER "$REPO/tools/factory" claim audit >/dev/null || return 1
    local start=$SECONDS
    AUDIT_LOCK_WAIT=2 audit qa; is 0 "gave up" || return 1
    kill "$SLEEPER"
    [ $((SECONDS - start)) -ge 2 ] || { fail "did not wait"; return 1; }
    says "another audit" && not_ran "gave up" || return 1
    AUDIT_LOCK_WAIT=soon audit qa; is 2 "not a number"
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
    for a in '' nope 'qa qa' --install '--install nope' '--bogus qa' --dry-run '--install --dry-run qa' \
        '--uninstall --force qa' '--install --uninstall qa' 'qa --force'; do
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
# One lock serves every audit: two at the same hour would skip one.
install_gives_each_role_its_own_day() {
    local role day=0
    for role in $ROLES; do
        day=$((day + 1))
        audit --install "$role"; is 0 "$role" || return 1
        OUT="$(cat "$HOME/Library/LaunchAgents/com.nayla.audit-$role.plist")" || return 1
        says "<key>Weekday</key><integer>$day</integer>" || return 1
        # The default timeout of every role: the others can all be ahead of it.
        says '<key>AUDIT_LOCK_WAIT</key><string>14400</string>' || return 1
    done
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
