#!/usr/bin/env bash
# Runs contract/platform_window, or another test that prints its window's native
# type, printing its output, and fails unless its windows had the expected native
# type: a run that fell back to, or was not forced onto, another window system
# must not pass.
# usage: window-conformance.sh <build-dir> <native type, e.g. WAYLAND or X11> [test regex [prefix]]
# prefix: what the line ends with before the type; the application logs
# "surface created: ".
set -uo pipefail

[ $# -ge 2 ] && [ $# -le 4 ] || { echo "usage: window-conformance.sh <build-dir> <native type> [test regex [prefix]]" >&2; exit 2; }
status=0
output="$(ctest --test-dir "$1" -R "${3:-^contract/platform_window$}" -V 2>&1)" || status=$?
printf '%s\n' "$output"
[ "$status" -eq 0 ] || exit "$status"

if ! grep -qE "${4:-native window type: }$2\$" <<<"$output"; then
  echo "window-conformance: FAIL: the run did not report native window type $2" >&2
  exit 1
fi
# libdecor only prints these, then carries on without decorations (libdecor
# 0.2.5, src/libdecor.c init_plugins and libdecor_new), so the test still passes
# while the cairo plugin of ADR-012 Decision 5 is not the one running.
if grep -E "No plugins found|Failed to load plugin|Couldn't open plugin directory" <<<"$output" >&2; then
  echo "window-conformance: FAIL: libdecor did not load its plugin" >&2
  exit 1
fi
