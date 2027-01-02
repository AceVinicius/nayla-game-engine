#!/bin/bash
# The token of CI (issue #177): every job of every workflow has an explicit
# `permissions` declaration, and no checkout leaves the token on disk for the
# code of a pull request to read.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORKFLOWS="$ROOT/.github/workflows"
status=0

fail() { echo "FAIL: $*"; status=1; }

# One workflow: prints a line per problem, then "checkouts <count>". It reads the
# layout these files use (jobs at 2 spaces, steps at 6); anything else that
# names a job or a checkout is reported, not skipped.
read -r -d '' SCAN <<'AWK'
function close_step() {
    if (checkout && !safe) print name ":" checkout ": checkout without 'persist-credentials: false'"
    checkout = 0; safe = 0; in_with = 0; in_step = 0
}
function close_job() {
    if (job != "" && !top && !own) print name ": job " job " has no permissions declaration"
    job = ""; own = 0
}
/^[ ]*(#.*)?$/ { next }
/^      - / { close_step(); in_step = 1; sub(/^      - (&[^ ]+)?/, "       ") }
/^ ? ? ? ? ?[^ ]/ { close_step() }
/^[^ ]/ { close_job(); in_jobs = /^jobs:/ }
/^(    )?permissions:.*write-all/ { print name ":" NR ": write-all limits nothing" }
/^permissions:/ { top = 1 }
in_jobs && /^  [^ ]/ {
    close_job(); jobs++
    if ($0 !~ /^  [A-Za-z0-9_-]+:[ ]*(#.*)?$/) print name ":" NR ": unreadable job line"
    job = $1; sub(/:.*/, "", job)
}
in_jobs && /^    permissions:/ { own = 1 }
/^ ? ? ? ? ? ? ? ?[^ ]/ { in_with = /^        with:[ ]*(#.*)?$/ }
in_with && /^          persist-credentials: false[ ]*(#.*)?$/ { safe = 1 }
tolower($0) ~ /actions\/checkout@/ {
    checkouts++
    if (in_step) checkout = NR
    else print name ":" NR ": checkout outside a readable step"
}
END {
    close_step(); close_job()
    if (!jobs) print name ": no job found"
    print "checkouts " checkouts + 0
}
AWK

# scan <directory>: prints why its workflows fail; silent if they pass.
scan() {
    local file name out top found=0 checkouts=0
    for file in "$1"/*.yml "$1"/*.yaml; do
        [ -f "$file" ] || continue
        found=1 name="${file##*/}"
        out="$(awk -v name="$name" "$SCAN" "$file")" || { echo "$name: awk failed"; continue; }
        printf '%s\n' "$out" | grep -v '^checkouts '
        checkouts=$((checkouts + $(printf '%s\n' "$out" | sed -n 's/^checkouts //p')))
        # CI needs to read the repository and nothing else; a job that needs
        # more declares it on itself.
        if [ "$name" = ci.yml ]; then
            top="$(awk '/^[ ]*(#.*)?$/ { next } /^[^ ]/ { on = /^permissions:/ } on' "$file")"
            [ "$top" = $'permissions:\n  contents: read' ] \
                || echo "ci.yml: the workflow permissions are not exactly 'contents: read'"
        fi
    done
    [ $found -eq 1 ] || { echo "no workflow found"; return; }
    [ "$checkouts" -gt 0 ] || echo "no checkout step found"
}

why="$(scan "$WORKFLOWS")"
[ -z "$why" ] || fail "$why"

# The scan must bite: each broken copy of the workflows is reported.
tmp="$(mktemp -d)" || exit 1
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/empty" "$tmp/broken" || exit 1

# rejects <reason> <workflow> <sed script>...: the scan of a copy of the
# workflows, with the script applied to <workflow> ('*': all), says <reason>.
rejects() {
    local reason="$1" target="$2" file; shift 2
    cp "$WORKFLOWS"/*.yml "$tmp/broken/" || exit 1
    # shellcheck disable=SC2231 # '*' must expand
    for file in "$tmp"/broken/$target; do
        sed "$@" "$file" >"$tmp/edited" && cp "$tmp/edited" "$file" || exit 1
    done
    case "$(scan "$tmp/broken")" in
        *"$reason"*) ;;
        *) fail "not reported: $reason ($target $*)" ;;
    esac
}

rejects "job lint has no permissions" ci.yml -e '/^permissions:/,/contents:/d'
rejects "job analyze has no permissions" codeql.yml -e '/^    permissions:/,/security-events:/d'
rejects "write-all limits nothing" codeql.yml -e 's/^    permissions:$/    permissions: write-all/'
rejects "not exactly 'contents: read'" ci.yml -e 's/^  contents: read/  contents: write/'
rejects "checkout without" codeql.yml -e '/persist-credentials:/d'
rejects "checkout without" ci.yml -e 's/persist-credentials: false/persist-credentials: true/'
rejects "no checkout step found" '*' -e 's|actions/checkout@|actions/renamed@|'
case "$(scan "$tmp/empty")" in
    "no workflow found") ;;
    *) fail "a directory without workflows was accepted" ;;
esac

[ $status -eq 0 ] && echo "workflow_token: OK"
exit $status
