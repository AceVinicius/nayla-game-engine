#!/bin/bash
# Supply chain (issue #178): every `pip install` of the workflows checks digests
# (--require-hashes), so a replaced or added file of a pinned version is not run.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
status=0

fail() { echo "FAIL: $*"; status=1; }

# unpinned <file>...: prints each `pip install` command without --require-hashes.
# Exit: 0 none, 1 some, 3 no `pip install` at all (nothing was checked); awk's
# own errors are 2. Backslash continuations are joined and comments dropped; a
# flag on another line of a folded YAML scalar is reported, not trusted.
unpinned() {
    awk '
        { line = line $0 }
        sub(/\\\r?$/, " ", line) { next }
        {
            sub(/(^|[ \t])#.*/, "", line)
            count = split(line, commands, /[;&|]+/)
            for (i = 1; i <= count; i++) {
                if (commands[i] !~ /(^|[^A-Za-z0-9_-])pip[0-9.]*(\.exe)?["\047]?([ \t]+[^ \t]+)*[ \t]+install([ \t\r]|$)/)
                    continue
                found = 1
                if (commands[i] !~ /[ \t]--require-hashes([ \t\r]|$)/) {
                    print FILENAME ":" FNR ": " commands[i]
                    bad = 1
                }
            }
            line = ""
        }
        END { exit bad ? 1 : found ? 0 : 3 }
    ' "$@"
}

# verdict <status> <name> <line>...: the scan must bite and must not over-report.
verdict() {
    local want="$1" name="$2" rc=0; shift 2
    printf '%s\n' "$@" | unpinned >/dev/null || rc=$?
    [ "$rc" -eq "$want" ] || fail "$name: want $want, got $rc"
}

# shellcheck disable=SC2016 # the samples are literal workflow text
{
    verdict 0 "pinned"           '  "$T/bin/pip" install --require-hashes -r r.txt'
    verdict 0 "continued"        'pip install \' '  --require-hashes -r r.txt'
    verdict 1 "unpinned"         '  "$T/Scripts/pip" install "cmake==1"'
    verdict 1 "pip3 and options" 'python3 -m pip3 --quiet install cmake'
    verdict 1 "second command"   'pip install --require-hashes -r r.txt && pip install x'
    verdict 1 "flag in comment"  'pip install x # --require-hashes'
    verdict 1 "split command"    'pip \' '  install x'
    verdict 3 "only a comment"   '# pip install x'
    verdict 3 "no pip install"   'run: cmake --build build'
}

files=()
while IFS= read -r file; do
    files+=("$file")
done < <(find "$ROOT/.github" -name '*.yml' -o -name '*.yaml')
if [ "${#files[@]}" -eq 0 ]; then
    fail "no workflow under .github"
else
    rc=0
    unpinned "${files[@]}" || rc=$?
    case "$rc" in
        0) ;;
        1) fail "a workflow runs pip install without --require-hashes" ;;
        3) fail "no pip install found in the workflows: nothing was checked" ;;
        *) fail "the scan itself failed (exit $rc)" ;;
    esac
fi

[ $status -eq 0 ] && echo "pip_hashes: OK"
exit $status
