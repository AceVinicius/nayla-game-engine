#!/usr/bin/env bash
# Starts a headless Weston and exports XDG_RUNTIME_DIR and WAYLAND_DISPLAY to
# later workflow steps (ADR-012 Decision 5, PLATFORM-101). Fails if its socket
# does not appear within ~5s.
set -eu
# mktemp -d creates the directory 0700, as XDG_RUNTIME_DIR must be.
runtime="$(mktemp -d "$RUNNER_TEMP/wayland.XXXXXX")"
socket=wayland-ci
# --no-config: no weston.ini from the image changes the run.
XDG_RUNTIME_DIR="$runtime" weston --backend=headless --socket="$socket" --no-config --idle-time=0 \
  >"$RUNNER_TEMP/weston.log" 2>&1 &
for _ in $(seq 50); do
  if [ -S "$runtime/$socket" ]; then
    echo "XDG_RUNTIME_DIR=$runtime" >> "$GITHUB_ENV"
    echo "WAYLAND_DISPLAY=$socket" >> "$GITHUB_ENV"
    exit 0
  fi
  sleep 0.1
done
echo "Weston did not create $runtime/$socket" >&2
cat "$RUNNER_TEMP/weston.log" >&2
exit 1
