#!/usr/bin/env bash
# THROWAWAY (#166): never merged. Answers the spike's questions on this Mac:
# versions, the GPU tests as they are and with the two fixes, per driver, and
# the present probe. Every line a comment may quote goes to stdout.
set -euo pipefail

cd "$(dirname "$0")/../.."
prefix="$(brew --prefix)"
out="$(mktemp -d)"
moltenvk="$prefix/etc/vulkan/icd.d/MoltenVK_icd.json"
lavapipe="$prefix/share/vulkan/icd.d/lvp_icd.aarch64.json"
kosmickrisp="$prefix/share/vulkan/icd.d/kosmickrisp_mesa_icd.aarch64.json"
policy=tests/gpu/CMakeLists.txt
cp "$policy" "$out/policy.orig"
trap 'cp "$out/policy.orig" "$policy"' EXIT

driver_json() {
  case "$1" in
    moltenvk) echo "$moltenvk" ;;
    lavapipe) echo "$lavapipe" ;;
    kosmickrisp) echo "$kosmickrisp" ;;
  esac
}
section() { printf '\n===== %s =====\n' "$*"; }

section "versions"
sw_vers
uname -m
sysctl -n machdep.cpu.brand_string
system_profiler SPDisplaysDataType | grep -E 'Chipset|Metal Support|Resolution' || true
cc --version | head -1
cmake --version | head -1
brew list --versions vulkan-headers vulkan-loader vulkan-validationlayers mesa molten-vk llvm spirv-tools
echo "driver manifests:"
ls "$prefix"/etc/vulkan/icd.d "$prefix"/share/vulkan/icd.d
echo "validation layer manifest:"
grep library_path "$prefix/share/vulkan/explicit_layer.d/VkLayer_khronos_validation.json"

# configure_build <dir> <build type> <linker flags> [cmake args...]
configure_build() {
  local dir="$1" type="$2" flags="$3"
  shift 3
  LDFLAGS="$flags" cmake -S . -B "$dir" -DCMAKE_BUILD_TYPE="$type" -DNAYLA_GPU_BACKEND=vulkan \
    -DCMAKE_COMPILE_WARNING_AS_ERROR=ON "$@" >"$out/configure.log" 2>&1 || { cat "$out/configure.log"; return 1; }
  cmake --build "$dir" --parallel >"$out/build.log" 2>&1 || { grep -E 'error|warning' "$out/build.log"; return 1; }
  echo "build $dir ($type, LDFLAGS='$flags'): OK, warnings: $(grep -c 'warning:' "$out/build.log" || true)"
}

# gpu_tests <dir> <label> [VAR=value...]: the GPU tests; never stops the script.
gpu_tests() {
  local dir="$1" label="$2" rc=0
  shift 2
  env "$@" ctest --test-dir "$dir" -R 'contract/gpu_' -V >"$out/ctest.log" 2>&1 || rc=$?
  echo "--- tests [$label] exit=$rc: $(grep -E '% tests passed' "$out/ctest.log" || echo 'no summary')"
  grep -E '\*\*\*|^[[:space:]]+[0-9]+ - contract' "$out/ctest.log" || true
  # One line per distinct adapter and validation state.
  grep -E '^[0-9]+: (adapter [0-9]|validation:)' "$out/ctest.log" | sed 's/^[0-9]*: /    /' | sort -u || true
}

section "Q1, Q3: Debug build as the branch is, no environment variable"
configure_build build-asis Debug ""
gpu_tests build-asis "as-is"
echo "--- one test as-is, with the loader's own report:"
env VK_LOADER_DEBUG=error ./build-asis/tests/gpu/test_gpu_instance 2>&1 |
  grep -E 'dlopen|failed to load|vkCreateInstance|FAIL' | cut -c1-400 || true
echo "--- as-is with VK_LAYER_PATH (what the Homebrew caveat says):"
env VK_LAYER_PATH="$prefix/opt/vulkan-validationlayers/share/vulkan/explicit_layer.d" \
  ./build-asis/tests/gpu/test_gpu_instance 2>&1 | grep -E 'vkCreateInstance|FAIL|validation:' || true
echo "--- as-is with DYLD_LIBRARY_PATH:"
env DYLD_LIBRARY_PATH="$prefix/lib" ./build-asis/tests/gpu/test_gpu_instance 2>&1 |
  grep -E 'vkCreateInstance|FAIL|validation:|adapter' || true

rpath="-Wl,-rpath,$prefix/lib"
section "Q1: fix 1 (rpath to the Homebrew lib directory) alone"
configure_build build-debug Debug "$rpath"
gpu_tests build-debug "rpath, all drivers"
ctest --test-dir build-debug -R 'contract/gpu_validation_error' -V 2>&1 |
  grep -E 'usage is zero|VUID|FAIL' | sort -u | cut -c1-300 || true

section "Q2: which adapters a run sees and how one is selected"
for select in "" "VK_DRIVER_FILES=$moltenvk" "VK_DRIVER_FILES=$lavapipe" "VK_DRIVER_FILES=$kosmickrisp" \
  'VK_LOADER_DRIVERS_SELECT=*lvp*' 'VK_LOADER_DRIVERS_SELECT=*MoltenVK*'; do
  echo "--- ${select:-no variable}"
  env ${select:+"$select"} ./build-debug/tests/gpu/test_gpu_instance 2>&1 | grep -E '^adapter|FAIL' || true
done

section "Q1: fix 2 (the VUID the layer of this version reports), Debug, per driver"
sed -i '' 's/VUID-vkGetPhysicalDeviceImageFormatProperties-usage-requiredbitmask"/VUID-vkGetPhysicalDeviceImageFormatProperties-usage-"/' "$policy"
git diff --stat -- "$policy"
configure_build build-debug Debug "$rpath"
for d in moltenvk lavapipe kosmickrisp; do
  gpu_tests build-debug "debug, $d" VK_DRIVER_FILES="$(driver_json "$d")"
done

section "Q1: Release and sanitize, both fixes, per driver"
configure_build build-release Release "$rpath"
sanitize="-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"
configure_build build-sanitize Debug "$rpath" -DCMAKE_C_FLAGS="$sanitize" -DCMAKE_OBJC_FLAGS="$sanitize"
for d in moltenvk lavapipe kosmickrisp; do
  gpu_tests build-release "release, $d" VK_DRIVER_FILES="$(driver_json "$d")"
  gpu_tests build-sanitize "sanitize, $d" VK_DRIVER_FILES="$(driver_json "$d")"
done

section "Q4-Q6: present probe"
failed=""
clang -fobjc-arc -Wall -Wextra -Werror -Wno-deprecated-declarations -I"$prefix/include" tools/spike/present_probe.m \
  -o "$out/probe" -L"$prefix/lib" -lvulkan "$rpath" -framework Cocoa -framework QuartzCore
for d in moltenvk lavapipe kosmickrisp; do
  for mode in frames abandon exhaust; do
    echo "--- probe [$d] [$mode]"
    rc=0
    env VK_DRIVER_FILES="$(driver_json "$d")" ${CI:+SPIKE_CAPTURE=1} "$out/probe" "$mode" 2>&1 | cut -c1-400 || rc=$?
    echo "probe [$d] [$mode] exit=$rc"
    [ "$rc" -eq 0 ] || failed="$failed $d/$mode"
  done
done

section "the probe can fail: no driver"
rc=0
env VK_DRIVER_FILES=/nonexistent.json "$out/probe" 2>&1 || rc=$?
echo "probe with no driver exit=$rc"
if [ "$rc" -eq 0 ]; then echo "the probe did not fail" && exit 1; fi
echo "SPIKE DONE; probe runs that failed:${failed:- none}"
[ -z "$failed" ]
