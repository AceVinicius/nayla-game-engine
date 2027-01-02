#!/bin/bash
# The CI gate (issue #87): tools/ci/ci-ok.sh accepts only the allowed results,
# and the `ci-ok` job of ci.yml needs, and passes to it, every other job.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
GATE="$ROOT/tools/ci/ci-ok.sh"
WORKFLOW="$ROOT/.github/workflows/ci.yml"
status=0

fail() { echo "FAIL: $*"; status=1; }

# verdict <pass|fail> <name> [argument]...
verdict() {
    local want="$1" name="$2" got=pass rc=0; shift 2
    "$GATE" "$@" >/dev/null 2>&1 || rc=$?
    # 1 is the gate's "no"; anything else (missing script, shell error) is not a verdict.
    case "$rc" in 0) ;; 1) got=fail ;; *) got="exit $rc" ;; esac
    [ "$got" = "$want" ] || fail "$name: want $want, got $got"
}

#        want  name                       changes   code    lint      job results
verdict pass "all success"                success   true    success   success success success success success success success success
verdict pass "success with code=false"    success   false   success   success success success success success success success success
verdict pass "skipped with code=false"    success   false   success   skipped skipped skipped skipped skipped skipped skipped skipped
verdict fail "one failure"                success   true    success   success failure success success success success success success
verdict fail "one failure, code=false"    success   false   success   skipped failure skipped skipped skipped skipped skipped skipped
verdict fail "one cancelled"              success   true    success   success success success success cancelled success success success
verdict fail "one cancelled, code=false"  success   false   success   cancelled skipped skipped skipped skipped skipped skipped skipped
verdict fail "skipped with code=true"     success   true    success   success skipped success success success success success success
verdict fail "changes failed"             failure   true    success   success success success success success success success success
verdict fail "changes skipped"            skipped   false   success   skipped skipped skipped skipped skipped skipped skipped skipped
verdict fail "empty changes"              ""        true    success   success success success success success success success success
verdict fail "lint failed"                success   true    failure   success success success success success success success success
verdict fail "lint skipped, code=false"   success   false   skipped   skipped skipped skipped skipped skipped skipped skipped skipped
verdict fail "empty lint"                 success   true    ""        success success success success success success success success
verdict fail "empty code"                 success   ""      success   success success success success success success success success
verdict fail "unknown code"               success   yes     success   success success success success success success success success
verdict fail "unknown result"             success   true    success   success maybe success success success success success success
verdict fail "unknown result, code=false" success   false   success   skipped maybe skipped skipped skipped skipped skipped skipped
verdict fail "empty result"               success   true    success   success "" success success success success success success
verdict fail "empty result, code=false"   success   false   success   "" skipped skipped skipped skipped skipped skipped skipped
verdict fail "no arguments"
verdict fail "no code"                    success
verdict fail "no lint"                    success   true
verdict fail "no job results"             success   true    success
verdict fail "one result omitted"         success   true    success   success success success success success success success
verdict fail "one omitted, code=false"    success   false   success   skipped skipped skipped skipped skipped skipped skipped
verdict fail "one result too many"        success   true    success   success success success success success success success success success

# The job keys under `jobs:`. A line at that depth which is not a plain key
# prints as "?", so the comparison below fails instead of missing a job.
jobs_of() {
    awk '/^jobs:/ { in_jobs = 1; next }
         in_jobs && /^[^ #]/ { in_jobs = 0 }
         in_jobs && /^  [^ #]/ {
             if ($0 ~ /^  [A-Za-z0-9_-]+:[ ]*(#.*)?$/) { sub(/:.*/, ""); sub(/^  /, ""); print }
             else print "?"
         }' "$1"
}

# wired <workflow>: prints why the gate does not cover every job; silent if it does.
wired() {
    local block jobs needs job var run want
    block="$(awk '/^  ci-ok:/ { on = 1; next } on && /^(  )?[^ #]/ { on = 0 } on' "$1")"
    [ -n "$block" ] || { echo "no ci-ok job"; return; }
    printf '%s\n' "$block" | grep -qx '    if: always()' || echo "ci-ok lacks 'if: always()'"
    jobs="$(jobs_of "$1" | grep -vx 'ci-ok' | sort)"
    needs="$(printf '%s\n' "$block" | sed -n 's/^    needs: \[\(.*\)\]$/\1/p' | tr -d ' ' | tr ',' '\n' | sort)"
    [ -n "$jobs" ] && [ "$jobs" = "$needs" ] \
        || echo "ci-ok needs [${needs//$'\n'/ }], the other jobs are [${jobs//$'\n'/ }]"
    # Without a YAML comment: an argument written there is never passed.
    run="$(printf '%s\n' "$block" | sed -n 's|^ *run: tools/ci/ci-ok\.sh ||p' | sed 's/[[:space:]]#.*//')"
    # The script reads `changes`, its `code` output and `lint` first, in that order.
    want=""
    for var in 'needs\.changes\.result' 'needs\.changes\.outputs\.code' 'needs\.lint\.result'; do
        var="$(printf '%s\n' "$block" | sed -n "s/^ *\([A-Z_]*\): \${{ $var }}$/\1/p")"
        want="$want\"\$${var:-?}\" "
    done
    case "$run " in "$want"*) ;; *) echo "ci-ok.sh arguments must start with: $want" ;; esac
    for job in $needs; do
        [ "$job" = changes ] && continue
        var="$(printf '%s\n' "$block" | sed -n "s/^ *\([A-Z_]*\): \${{ needs\.$job\.result }}$/\1/p")"
        case " $run " in
            *" \"\$${var:-?}\" "*) ;;
            *) echo "ci-ok does not pass the result of $job to ci-ok.sh" ;;
        esac
    done
}

why="$(wired "$WORKFLOW")"
[ -z "$why" ] || fail "$why"

# The script takes exactly as many results as the workflow has build jobs.
# shellcheck disable=SC2046 # one argument per job
verdict pass "one result per job of ci.yml" success true success \
    $(jobs_of "$WORKFLOW" | grep -vxE 'changes|lint|ci-ok' | sed 's/.*/success/')

# The wiring check must bite: a job nobody listed, and an argument that is only
# in a comment.
broken="$(mktemp)" || exit 1
trap 'rm -f "$broken"' EXIT
{ cat "$WORKFLOW" && printf '\n  extra:\n    runs-on: ubuntu-latest\n'; } >"$broken" || exit 1
case "$(wired "$broken")" in
    *"the other jobs are"*extra*) ;;
    *) fail "an extra job in the workflow was not reported" ;;
esac
# shellcheck disable=SC2016 # sed matches the literal $WINDOWS
sed '/run: tools\/ci\/ci-ok/s/ "\$WINDOWS"/ # "$WINDOWS"/' "$WORKFLOW" >"$broken" || exit 1
case "$(wired "$broken")" in
    *"result of windows"*) ;;
    *) fail "a commented-out argument was counted" ;;
esac

[ $status -eq 0 ] && echo "ci_ok: OK"
exit $status
