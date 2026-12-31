#!/bin/bash
# Tests of the GPU backend tools/factory builds (rules/tooling.md): vulkan when
# CMake finds Vulkan on the host, else none, and every command says which.
# The test rows are functions run by name.
# shellcheck disable=SC2329
set -uo pipefail

FACTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)/tools/factory"
WORK="$(mktemp -d)" || exit 1
trap 'rm -rf "$WORK"' EXIT
mkdir "$WORK/bin" || exit 1

# The stub cmake: a configure of FACTORY_ROOT records the backend it was given in
# the cache; any other configure is the probe, answered from $STUB_BACKEND.
cat >"$WORK/bin/cmake" <<'STUB'
#!/bin/bash
[ "$1" = --build ] && exit 0
src="" dir="" backend="" prev=""
for a in "$@"; do
    case "$prev" in -S) src="$a" ;; -B) dir="$a" ;; esac
    case "$a" in -DNAYLA_GPU_BACKEND=*) backend="${a#*=}" ;; esac
    prev="$a"
done
if [ "$src" = "$FACTORY_ROOT" ]; then
    mkdir -p "$dir" && echo "NAYLA_GPU_BACKEND:STRING=$backend" >"$dir/CMakeCache.txt"
else
    [ -n "$STUB_BACKEND" ] || { echo "stub cmake: probe failed" >&2; exit 1; }
    echo "-- nayla-gpu-backend=$STUB_BACKEND"
    exit "${STUB_PROBE_RC:-0}"
fi
STUB
printf '#!/bin/sh\necho "100%% tests passed, 0 tests failed out of 1"\n' >"$WORK/bin/ctest"
chmod +x "$WORK/bin/cmake" "$WORK/bin/ctest" || exit 1

# run <backend the probe finds> <args>...: sets OUT and RC. A fresh project
# unless KEEP=1.
run() {
    local found="$1"; shift
    [ "${KEEP:-}" = 1 ] || { rm -rf "$WORK/root"; mkdir "$WORK/root" || exit 1; }
    OUT="$(PATH="$WORK/bin:$PATH" FACTORY_ROOT="$WORK/root" STUB_BACKEND="$found" bash "$FACTORY" "$@" 2>&1)"
    RC=$?
}

fail() { echo "  $*"; printf '%s\n' "$OUT" | sed 's/^/    out: /'; return 1; }
# says <backend> <lines>: exit 0, that many lines naming it, debug built with it.
says() {
    [ "$RC" -eq 0 ] || { fail "exit $RC"; return 1; }
    [ "$(grep -c "gpu backend: $1" <<<"$OUT")" -eq "$2" ] || { fail "expected $2 line(s) naming $1"; return 1; }
    grep -qx "NAYLA_GPU_BACKEND:STRING=$1" "$WORK/root/cmake-build-debug/CMakeCache.txt" || fail "debug was not built with $1"
}

build_names_backend() {
    run vulkan build debug && says vulkan 1 || return 1
    run none build debug && says none 1
}
check_names_backend() {
    run vulkan check && says vulkan 3 || return 1
    run none check && says none 3
}
test_names_backend() {
    run vulkan test all && says vulkan 1 || return 1
    run none test all && says none 1
}
# A build directory made before Vulkan was installed (or removed) is rebuilt.
test_rebuilds_on_change() {
    run none build debug || return 1
    KEEP=1 run vulkan test all && says vulkan 1
}
# A probe that cannot run is an error, never a quiet "none".
probe_failure_fails() {
    run "" build debug
    [ "$RC" -ne 0 ] || { fail "exit 0"; return 1; }
    [ ! -e "$WORK/root/cmake-build-debug/CMakeCache.txt" ] || fail "configured anyway"
}
# Nor is an answer printed by a CMake that then fails, here with a build directory
# that matches it.
probe_status_counts() {
    run vulkan build debug || return 1
    STUB_PROBE_RC=1 KEEP=1 run vulkan test all
    [ "$RC" -ne 0 ] || fail "exit 0"
}
# The probe itself, with the real CMake, against a made-up Vulkan installation.
probe_finds_vulkan() {
    local prefix="$WORK/prefix"
    mkdir -p "$prefix/include/vulkan" "$prefix/lib" \
        && touch "$prefix/include/vulkan/vulkan.h" "$prefix/lib/libvulkan.so" "$prefix/lib/libvulkan.dylib" || return 1
    OUT="$(VULKAN_SDK="" CMAKE_PREFIX_PATH="$prefix" bash -c '. "$1" status >/dev/null && host_backend && echo "$GPU_BACKEND"' _ "$FACTORY" 2>/dev/null)"
    [ "$OUT" = vulkan ] || fail "expected vulkan"
}

status=0
for t in build_names_backend check_names_backend test_names_backend test_rebuilds_on_change \
    probe_failure_fails probe_status_counts probe_finds_vulkan; do
    if ("$t"); then echo "ok   $t"; else echo "FAILED $t"; status=1; fi
done
exit $status
