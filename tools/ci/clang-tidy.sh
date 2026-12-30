#!/usr/bin/env bash
# Runs clang-tidy (.clang-tidy) over the engine sources a build compiles.
# Usage: clang-tidy.sh <build-dir>   (configured with CMAKE_EXPORT_COMPILE_COMMANDS=ON
# and built, so generated headers exist). CLANG_TIDY overrides the binary;
# CLANG_TIDY_ARGS adds arguments (split on spaces). Sources come from the compile
# database: only the selected platform backend is analyzed. Exits non-zero on any finding.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
tidy="${CLANG_TIDY:-clang-tidy}"
db="${1:?usage: clang-tidy.sh <build-dir>}/compile_commands.json"
[ -f "$db" ] || { echo "clang-tidy.sh: no $db" >&2; exit 1; }
"$tidy" --version | grep -i version

files=()
while IFS= read -r f; do
  case "$f" in "$root"/src/*|"$root"/main.c) files+=("$f") ;; esac
done < <(sed -n 's/^ *"file": "\(.*\)",\{0,1\}$/\1/p' "$db" | sort -u)
# An empty list means the database was not understood, not that the code is clean.
[ "${#files[@]}" -gt 0 ] || { echo "clang-tidy.sh: no engine sources in $db" >&2; exit 1; }

echo "analyzing ${#files[@]} files"
printf '  %s\n' "${files[@]#"$root"/}"
# shellcheck disable=SC2086 # CLANG_TIDY_ARGS is a word list
printf '%s\0' "${files[@]}" | xargs -0 -P 4 -n 1 \
  "$tidy" -p "$(dirname "$db")" --quiet ${CLANG_TIDY_ARGS:-}
echo "clang-tidy: OK"
