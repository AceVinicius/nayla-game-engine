#!/bin/bash
# Verdict of the whole CI workflow, run by the `ci-ok` job of
# .github/workflows/ci.yml. Anything not listed here as allowed fails.
# usage: ci-ok.sh <changes-result> <code> <job-result>...
set -uo pipefail

echo "ci-ok: changes='${1-}' code='${2-}' jobs='${*:3}'"
fail() { echo "ci-ok: FAIL: $*"; exit 1; }

[ $# -ge 3 ] || fail "missing arguments"
[ "$1" = success ] || fail "changes did not succeed"
code="$2"; shift 2
case "$code" in true|false) ;; *) fail "code is neither true nor false" ;; esac
for result; do
    # A job may be skipped only when `changes` found nothing to build.
    case "$code:$result" in
        true:success|false:success|false:skipped) ;;
        *) fail "a job ended as '$result' with code=$code" ;;
    esac
done
echo "ci-ok: PASS"
