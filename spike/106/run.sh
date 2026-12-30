#!/usr/bin/env bash
# THROWAWAY (issue #106). usage: run.sh build | nodisplay | plain | asan
# `plain` and `asan` need DISPLAY (Xvfb) and WAYLAND_DISPLAY (headless Weston).
set -u
here="$(cd "$(dirname "$0")" && pwd)"
out="${RUNNER_TEMP:?}/spike"
failed=0
summary=()

build() {
  set -e
  mkdir -p "$out"
  local protocols
  protocols="$(pkg-config --variable=pkgdatadir wayland-protocols)"
  for p in xdg-shell viewporter; do
    wayland-scanner client-header "$protocols/stable/$p/$p.xml" "$out/$p-client-protocol.h"
    wayland-scanner private-code "$protocols/stable/$p/$p.xml" "$out/$p-protocol.c"
  done
  local sources=("$here/spike.c" "$out/xdg-shell-protocol.c" "$out/viewporter-protocol.c")
  local flags=(-std=gnu17 -g -O1 -Wall -Wextra -I"$out")
  local libs=(-lvulkan -lwayland-client -lX11 -ldl)
  cc "${flags[@]}" "${sources[@]}" -o "$out/spike" "${libs[@]}"
  cc "${flags[@]}" -fsanitize=address -fno-omit-frame-pointer "${sources[@]}" -o "$out/spike-asan" "${libs[@]}"
}

# run <name> <accepted exit codes> <command...>
run() {
  local name="$1" accepted="$2" rc
  shift 2
  echo "::group::$name"
  SPIKE_TAG="$name" timeout -s KILL 90 "$@" 2>&1
  rc=$?
  echo "[$name] exit=$rc"
  echo "::endgroup::"
  summary+=("$name exit=$rc")
  case " $accepted " in
    *" $rc "*) ;;
    *) failed=1; summary+=("$name UNEXPECTED exit (accepted: $accepted)") ;;
  esac
}

# The scenarios, run by both builds. $1 prefix, $2 binary, $3 extra exit codes.
scenarios() {
  local p="$1" bin="$2" extra="$3"
  local ok="0 $extra"
  # 124 (a named step hung) is an answer in these, not a broken run.
  local observe="0 124 $extra"

  run "$p wayland info" "$ok" "$bin" wayland info
  run "$p x11 info" "$ok" "$bin" x11 info
  for mode in fifo mailbox; do
    run "$p wayland present $mode" "$ok" "$bin" wayland present "$mode"
    run "$p x11 present $mode" "$ok" "$bin" x11 present "$mode"
  done
  run "$p wayland nocommit" "$ok" "$bin" wayland nocommit
  for mode in fifo mailbox; do
    run "$p wayland stopped-paced $mode" "$observe" "$bin" wayland stopped-paced "$mode"
    run "$p wayland stopped-unpaced $mode" "$observe" "$bin" wayland stopped-unpaced "$mode"
    run "$p wayland stopped-destroy $mode" "$observe" "$bin" wayland stopped-destroy "$mode"
    run "$p wayland minimize $mode" "$observe" "$bin" wayland minimize "$mode"
  done
}

finish() {
  echo "=== summary"
  printf '%s\n' "${summary[@]}"
  exit "$failed"
}

case "${1:-}" in
  build)
    build
    ;;
  nodisplay)
    # No compositor and no X server: the program must fail and name the step.
    empty="$(mktemp -d "$RUNNER_TEMP/empty.XXXXXX")" || exit 1
    for target in wayland x11; do
      log="$(env -u DISPLAY -u WAYLAND_SOCKET XDG_RUNTIME_DIR="$empty" WAYLAND_DISPLAY=wayland-absent \
        SPIKE_TAG="no-server $target" timeout -s KILL 30 "$out/spike" "$target" info 2>&1)"
      rc=$?
      printf '%s\n' "$log"
      echo "[no-server $target] exit=$rc"
      [ "$rc" -eq 1 ] && printf '%s\n' "$log" | grep -q 'FAIL step=' || failed=1
    done
    exit "$failed"
    ;;
  plain)
    weston --version
    Xvfb -version 2>&1 | head -5
    dpkg-query -W -f='${Package} ${Version}\n' mesa-vulkan-drivers weston libwayland-client0 libvulkan1
    scenarios plain "$out/spike" ""
    run "plain wayland validation" 0 env SPIKE_VALIDATION=1 "$out/spike" wayland present mailbox
    # The protocol trace: who sends frame, attach and commit, and in which order.
    echo "::group::trace"
    SPIKE_TAG=trace WAYLAND_DEBUG=client timeout -s KILL 60 "$out/spike" wayland trace mailbox 2>&1 |
      grep -E '^\[trace\]|wl_surface[@#][0-9]+\.(frame|attach|commit)|wl_callback[@#][0-9]+\.done' |
      tail -40
    echo "[trace] exit=${PIPESTATUS[0]}"
    echo "::endgroup::"
    finish
    ;;
  asan)
    # 23 = LeakSanitizer, 66 = AddressSanitizer: both are answers to question 6,
    # printed in full above the exit line.
    export ASAN_OPTIONS=detect_leaks=1:exitcode=66:fast_unwind_on_malloc=0
    export LSAN_OPTIONS=exitcode=23:print_suppressions=1
    run "asan leak-canary" 23 "$out/spike-asan" wayland leak
    scenarios asan "$out/spike-asan" "23 66"
    for window in wayland x11; do
      run "asan keep-driver $window" "0 23 66" env SPIKE_KEEP_DRIVER=1 "$out/spike-asan" "$window" present mailbox
      run "asan validation $window" "0 23 66" env SPIKE_VALIDATION=1 SPIKE_KEEP_DRIVER=1 "$out/spike-asan" "$window" present mailbox
    done
    finish
    ;;
  *)
    echo "usage: $0 build|nodisplay|plain|asan" >&2
    exit 2
    ;;
esac
