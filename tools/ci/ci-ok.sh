#!/bin/bash
# Verdict of the whole CI workflow, run by the `ci-ok` job of
# .github/workflows/ci.yml. Anything not listed here as allowed fails.
# usage: ci-ok.sh <changes-result> <code> <lint> <ubuntu-debug> <ubuntu-release> <sanitizers> <coverage> <macos> <macos-vulkan> <windows> <windows-vulkan>
set -uo pipefail

echo "ci-ok: changes='${1-}' code='${2-}' lint='${3-}' jobs='${*:4}'"
fail() { echo "ci-ok: FAIL: $*"; exit 1; }

# One result per build job of ci.yml; architecture/ci_ok compares the count.
[ $# -eq 11 ] || fail "expected 11 arguments, got $#"
[ "$1" = success ] || fail "changes did not succeed"
# lint runs on every PR, whatever `code` says.
[ "$3" = success ] || fail "lint did not succeed"
code="$2"; shift 3
case "$code" in true|false) ;; *) fail "code is neither true nor false" ;; esac
for result; do
    # A job may be skipped only when `changes` found nothing to build.
    case "$code:$result" in
        true:success|false:success|false:skipped) ;;
        *) fail "a job ended as '$result' with code=$code" ;;
    esac
done
echo "ci-ok: PASS"
