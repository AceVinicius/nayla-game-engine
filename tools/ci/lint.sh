#!/bin/bash
# The CI lint job: shellcheck over every tracked shell script (*.sh or a sh/bash
# shebang), then actionlint over .github/workflows, which runs shellcheck on each
# `run:` block too. pyflakes is off: it depends on what the machine has installed.
# usage: lint.sh <actionlint>
set -euo pipefail

actionlint="${1:?usage: lint.sh <actionlint>}"
cd "$(dirname "${BASH_SOURCE[0]}")/../.."

shebang='^#!.*[/ ](ba)?sh( |$)'
scripts=()
while IFS= read -r file; do
    first=""
    IFS= read -r first <"$file" || true
    if [[ "$file" == *.sh || "$first" =~ $shebang ]]; then scripts+=("$file"); fi
done < <(git ls-files)
# Nothing found means the listing failed, not that there is nothing to check.
[ "${#scripts[@]}" -gt 0 ] || { echo "lint: no shell script found"; exit 1; }

shellcheck --version
echo "lint: shellcheck on ${#scripts[@]} scripts"
shellcheck "${scripts[@]}"
echo "lint: actionlint $("$actionlint" -version | head -n1)"
"$actionlint" -shellcheck shellcheck -pyflakes=
echo "lint: OK"
