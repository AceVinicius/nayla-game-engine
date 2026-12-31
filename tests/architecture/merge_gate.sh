#!/bin/bash
# What may merge without the owner: `factory gate` and `attest` against a stub gh,
# and tools/queue merging only what the gate passes. GitHub is never reached.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORK="$(mktemp -d)" || exit 1
trap 'rm -rf "${WORK:?}"' EXIT
mkdir "$WORK/bin" || exit 1

cat >"$WORK/bin/gh" <<'STUB'
#!/bin/bash
args="$*"
printf '%s\n' "${args//$'\n'/ }" >>"$FIX/log"
q="" prev=""
for a in "$@"; do
    [ "$prev" = -q ] && q="$a"
    prev="$a"
done
case "$args" in
    *reviewThreads*) name=threads ;;
    "pr view "*) name=pr ;;
    "issue view "*) name=issue ;;
    *"/pulls/"*"/files"*) name=files ;;
    "api -X POST "*"/statuses/"*) exit 0 ;;
    *"/statuses"*) name=statuses ;;
    *) echo "stub gh: unexpected call: $args" >&2; exit 1 ;;
esac
[ -f "$FIX/$name.json" ] || exit 1
echo "hint: if you need to wait, use events"
echo "  - It prints the first event"
# Without --paginate only the first page of the file list arrives.
if [ "$name" = files ] && [[ "$args" != *--paginate* ]]; then
    jq '.[0:1]' "$FIX/files.json" | jq -r "$q"
else
    jq -r "$q" "$FIX/$name.json"
fi
STUB
chmod +x "$WORK/bin/gh" || exit 1
export PATH="$WORK/bin:$PATH" FACTORY_REPO=owner/repo FIX="$WORK/fix"

SHA=1111111111111111111111111111111111111111
failures=0

# alter <fixture> <jq filter>
alter() { jq "$2" "$FIX/$1.json" >"$FIX/tmp" && mv "$FIX/tmp" "$FIX/$1.json"; }
# file <path> [status] [patch] [changes] [previous]
file() {
    jq -n --arg f "$1" --arg s "${2:-modified}" --arg p "${3:-+x}" --argjson c "${4:-1}" --arg o "${5:-}" \
        '{filename: $f, status: $s, patch: $p, changes: $c} + (if $o == "" then {} else {previous_filename: $o} end)'
}
files() {
    printf '%s\n' "$@" | jq -s . >"$FIX/files.json"
    alter pr ".changedFiles = $#"
}
# thread <resolved> <author>
thread() {
    jq -n --argjson r "$1" --arg l "$2" '{data: {repository: {pullRequest: {reviewThreads: {pageInfo: {hasNextPage: false},
        nodes: [{isResolved: $r, comments: {pageInfo: {hasNextPage: false}, nodes: [{state: "SUBMITTED", author: {login: $l}}]}}]}}}}}' >"$FIX/threads.json"
}
reset() {
    rm -rf "${FIX:?}"; mkdir "$FIX"
    jq -n --arg s "$SHA" '{author: {login: "owner"}, isCrossRepository: false, baseRefName: "main",
        headRefName: "task/7-x", headRefOid: $s, labels: [], isDraft: false, changedFiles: 0, comments: [], reviews: []}' >"$FIX/pr.json"
    jq -n '{author: {login: "owner"}, labels: [], body: "## Acceptance\n- [ ] a. Proof: t"}' >"$FIX/issue.json"
    jq -n '[{context: "auto-review", state: "success", creator: {login: "owner"}}]' >"$FIX/statuses.json"
    thread true owner
    files "$(file src/core/engine.c)"
}
# expect <name> <exit> <text> <factory args>...
expect() {
    local name="$1" want="$2" text="$3" out rc; shift 3
    out="$("$ROOT/tools/factory" "$@" 2>&1)"; rc=$?
    if [ "$rc" != "$want" ] || [[ "$out" != *"$text"* ]]; then
        echo "FAIL $name: exit $rc, wanted $want with '$text':"; echo "$out"
        failures=$((failures + 1))
    fi
}
auto() { expect "$1" 0 "gate: auto $SHA" gate 5; }
owned() { expect "$1" 3 "$2" gate 5; }

reset; auto "source change"
reset; files "$(file src/platform/linux/platform_linux.h)" "$(file main.c)" \
    "$(file tests/unit/test_new.c added)" \
    "$(file tests/unit/CMakeLists.txt modified '+add_test(NAME a COMMAND a)')" \
    "$(file src/gpu/CMakeLists.txt modified '+  vulkan/b.c')"
auto "nested header, added tests, source list"

for p in docs/spec/core/gpu.md .claude/CLAUDE.md tools/factory .github/workflows/ci.yml \
    CMakeLists.txt cmake/Common.cmake tests/check.h \
    tests/architecture/ci_ok.sh src/core/data.bin src/../tools/x.c; do
    reset; files "$(file src/core/engine.c)" "$(file "$p")"; owned "path $p" "protected path: $p"
done
reset; files "$(file src/a/b/c.c renamed '' 0 tools/factory)"; owned "moved in" "moved from tools/factory"
reset; files "$(file tests/unit/test_a.c modified $'-CHECK(x);\n+CHECK(1);')"; owned "weakened test" "removes test lines"
reset; files "$(file tests/unit/test_a.c removed -x)"; owned "removed test" "test removed"
reset; files "$(file tests/unit/CMakeLists.txt modified '+set_tests_properties(a PROPERTIES DISABLED TRUE)')"
owned "disabled test" "beyond registering"
reset; files "$(file src/core/CMakeLists.txt modified '+target_compile_options(core PRIVATE -w)')"
owned "build flags" "beyond the source list"
reset; files "$(file src/core/CMakeLists.txt)"; alter files 'map(del(.patch))'; owned "unreadable build diff" "no diff to inspect"
reset; files "$(file tests/unit/test_a.c)"; alter files 'map(del(.patch))'; owned "unreadable test diff" "no diff to inspect"
reset; files "$(file src/core/engine.c modified +x 401)"; owned "too large" "too large"
reset; files "$(file src/core/engine.c modified +x 400)" "$(file tests/unit/t.c added +x 900)"; auto "tests not counted"
reset; echo '[]' >"$FIX/files.json"; owned "no files" "no changed files"
reset; alter pr '.author.login = "eve"'; owned "other author" "not the owner"
reset; alter pr '.isCrossRepository = true'; owned "fork" "from a fork"
reset; alter pr '.baseRefName = "dev"'; owned "base" "base is not main"
reset; alter pr '.headRefName = "chore/x"'; owned "chore" "branch is not task"
reset; alter pr '.labels = [{name: "owner-review"}]'; owned "PR label" "labelled owner-review"
reset; alter issue '.labels = [{name: "owner-review"}]'; owned "issue label" "labelled owner-review"
reset; alter issue '.labels = [{name: "proposed"}]'; owned "unapproved issue" "labelled proposed"
reset; alter issue '.body = "## Acceptance\n- [ ] a"'; owned "no proof" "without Proof"
reset; echo '[]' >"$FIX/statuses.json"; owned "no review" "no second review"
expect "class skips the review" 0 "gate: auto" gate 5 --class
reset; alter statuses '.[0].creator.login = "eve"'; owned "foreign status" "no second review"
reset; files "$(file src/core/engine.c)" "$(file tools/factory)"; owned "second page" "protected path: tools/factory"
reset; alter pr '.isDraft = true'; owned "draft" "draft"
reset; alter issue '.author.login = "eve"'; owned "foreign issue" "not the owner's"
reset; alter statuses '.[0].context = "other"'; owned "other context" "no second review"
reset; alter statuses '.[0].state = "failure"'; owned "failed review" "no second review"
reset; files "$(file tests/unit/CMakeLists.txt modified '-add_test(NAME a COMMAND a)')"; owned "removed registration" "removes test registration"
reset; files "$(file src/gpu/api.h modified $'-int a;\n+int b;')" "$(file src/core/result.h added)"; auto "public headers"

# A file without a diff is unseen, whatever its kind.
for p in src/new/CMakeLists.txt tests/unit/CMakeLists.txt src/core/a.c tests/unit/test_b.c; do
    reset; files "$(file "$p" added '' 0)"; alter files 'map(del(.patch))'; owned "no diff $p" "no diff to inspect"
done
reset; files "$(file src/core/b.c renamed '' 0 src/core/a.c)"; alter files 'map(del(.patch))'; owned "rename without a diff" "no diff to inspect"
reset; alter pr '.changedFiles = 2'; owned "truncated list" "not all 2 changed files"

# Only the listed line shapes register a test.
reset; files "$(file tests/unit/CMakeLists.txt modified $'+\n+# why\n+add_executable(test_t t.c)\n+nayla_target_warnings(test_t)\n+target_link_libraries(test_t PRIVATE engine_core Threads::Threads)\n+add_test(NAME unit/t COMMAND test_t)')"
auto "test registration"
for line in '#[[' ']]' 'add_compile_options(-w)' 'add_custom_target(x ALL COMMAND y)' \
    'file(DOWNLOAD a b)' 'function(add_test)' 'cmake_language(EVAL CODE x)' \
    'target_link_libraries(t PRIVATE -w)' 'add_test(NAME a COMMAND a) #[['; do
    reset; files "$(file tests/unit/CMakeLists.txt modified "+$line")"; owned "test build: $line" "beyond registering"
done

# A moved paren can swallow a gate call; a test list must not link for the engine.
for line in '-)' '+)' '+  b.c)' '-  a.c)' '+  ../../tests/unit/i.c'; do
    reset; files "$(file src/core/CMakeLists.txt modified "$line")"; owned "paren: $line" "beyond the source list"
done
for line in 'target_link_libraries(t PRIVATE vulkan)' 'target_link_libraries(engine_renderer PRIVATE engine_platform)'; do
    reset; files "$(file tests/unit/CMakeLists.txt modified "+$line")"; owned "test link: $line" "beyond registering"
done

# The owner speaking on the PR holds it.
reset; alter pr '.comments = [{author: {login: "owner"}, body: "no"}]'; owned "owner comment" "owner commented"
reset; alter pr '.reviews = [{author: {login: "owner"}, body: "no"}]'; owned "owner review" "owner commented"
reset; alter pr '.reviews = [{author: {login: "owner"}, body: ""}] | .comments = [{author: {login: "bot"}, body: "x"}]'
auto "thread replies and bot comments do not hold"
reset; thread false owner; owned "owner thread" "unresolved thread"
reset; thread false copilot; auto "unanswered-by-owner thread is pr-wait's"
reset; thread false copilot; alter threads '.data.repository.pullRequest.reviewThreads.nodes[0].comments.nodes += [{state: "SUBMITTED", author: {login: "owner"}}]'
owned "owner reply in a thread" "unresolved thread"
reset; thread false copilot; alter threads '.data.repository.pullRequest.reviewThreads.nodes[0].comments.pageInfo.hasNextPage = true'
owned "cut comments" "unresolved thread"
reset; files "$(file tests/unit/CMakeLists.txt modified '+add_test(NAME a COMMAND a CONFIGURATIONS Never)')"; owned "never-run test" "limited to a configuration"
reset; alter threads '.data.repository.pullRequest.reviewThreads.pageInfo.hasNextPage = true'; expect "cut threads" 2 "cannot read all threads" gate 5

# No criteria is not "all proven".
for body in '' 'text' $'### Acceptance\n- [ ] a' $'## Acceptance\nnone'; do
    reset; jq --arg b "$body" '.body = $b' "$FIX/issue.json" >"$FIX/tmp" && mv "$FIX/tmp" "$FIX/issue.json"
    owned "criteria: $body" "no acceptance criteria"
done
for body in $'## Acceptance\n- [ ] a. Proof: t\n - [ ] b' $'## Acceptance\n- [ ] a\n  - [ ] b. Proof: t' \
    $'## Acceptance\n- [ ] a. Proof: t\n1. [ ] b'; do
    reset; jq --arg b "$body" '.body = $b' "$FIX/issue.json" >"$FIX/tmp" && mv "$FIX/tmp" "$FIX/issue.json"
    owned "unproven: $body" "without Proof"
done
reset; jq --arg b $'## Acceptance\n  - [ ] a\n    - Proof: t' '.body = $b' "$FIX/issue.json" >"$FIX/tmp" && mv "$FIX/tmp" "$FIX/issue.json"
auto "indented criterion with its proof"

for name in $'src/core/a.c\t.h' $'src/core/a.c\n.h'; do
    reset; files "$(file "$name")"; owned "control character" "protected path: name-with-control-characters"
    reset; files "$(file src/core/b.c renamed +x 1 "$name")"; owned "control character, moved" "moved from name-with-control-characters"
done

reset; expect "attest a ref" 2 "not a ref" attest 5 HEAD

for f in pr issue files statuses threads; do
    reset; rm "${FIX:?}/${f:?}.json"; expect "unknown $f" 2 "cannot" gate 5
done

reset; expect "attest" 0 "recorded" attest 5 "$SHA"
grep -q "POST repos/owner/repo/statuses/$SHA" "$FIX/log" || { echo "FAIL attest posts no status"; failures=$((failures + 1)); }
reset; expect "attest stale" 2 "not the reviewed" attest 5 2222222222222222222222222222222222222222
reset; files "$(file tools/factory)"; expect "attest owner PR" 3 "refused" attest 5 "$SHA"
grep -q POST "$FIX/log" && { echo "FAIL attest posted on an owner PR"; failures=$((failures + 1)); }

# The queue merges only on gate exit 0, pinned to the gated commit.
Q="$WORK/repo"
git init -q --bare "$WORK/origin.git" && git init -q "$Q" && git -C "$Q" symbolic-ref HEAD refs/heads/main || exit 1
mkdir "$Q/tools" && cp "$ROOT/tools/queue" "$Q/tools/queue" || exit 1
cat >"$Q/tools/factory" <<'STUB'
#!/bin/bash
case "$1" in
    pr-wait) exit "$(cat "$FIX/ready")" ;;
    claim|release|ready) exit 0 ;;
esac
case "$(cat "$FIX/gate")" in
    0) echo "gate: auto abc123" ;;
    3) echo "gate: owner"; exit 3 ;;
    *) exit 2 ;;
esac
STUB
chmod +x "$Q/tools/factory"
git -C "$Q" add -A && git -C "$Q" -c user.name=t -c user.email=t@t commit -qm i &&
    git -C "$Q" remote add origin "$WORK/origin.git" && git -C "$Q" push -qu origin main || exit 1
cat >"$WORK/bin/gh" <<'STUB'
#!/bin/bash
printf '%s\n' "$*" >>"$FIX/log"
echo "hint: if you need to wait, use events"
case "$1 $2" in
    "pr list") cat "$FIX/open" ;;
    "pr view")
        # An owner PR is merged by the owner while the queue waits.
        echo >>"$FIX/views"
        if { [ "$(cat "$FIX/gate")" = 3 ] || [ "$QUEUE_NO_AUTOMERGE" = 1 ]; } && [ "$(grep -c '' "$FIX/views")" -ge 2 ]; then
            : >"$FIX/open"; echo "MERGED UNKNOWN abc123"
        else
            echo "OPEN CLEAN abc123"
        fi ;;
    "pr merge") : >"$FIX/open" ;;
    "issue list") echo ;;
    "issue view") echo "ok,," ;; # approved: no label
esac
STUB
# Without this stub the queue would start a real, billed Claude session.
cat >"$WORK/bin/claude" <<'STUB'
#!/bin/bash
echo "claude $*" >>"$FIX/log"
STUB
chmod +x "$WORK/bin/claude" || exit 1
[ "$(command -v claude)" = "$WORK/bin/claude" ] || { echo "FAIL claude is not stubbed"; exit 1; }
# queue <name> <gate exit> <queue exit> <yes|no: merges> [QUEUE_NO_AUTOMERGE]
queue() {
    rm -rf "${FIX:?}"; mkdir "$FIX"; echo "7 task/7-x" >"$FIX/open"; echo "$2" >"$FIX/gate"; echo "${6:-0}" >"$FIX/ready"
    local rc merged=no
    QUEUE_NO_AUTOMERGE="${5:-0}" QUEUE_POLL=0 "$Q/tools/queue" >"$FIX/out" 2>&1; rc=$?
    # Any merge attempt counts; a wanted one must be exactly the pinned squash.
    grep -q '^pr merge ' "$FIX/log" && merged=wrong
    grep -qx 'pr merge 7 --repo owner/repo --squash --match-head-commit abc123' "$FIX/log" && merged=yes
    if [ "$rc" != "$3" ] || [ "$merged" != "$4" ]; then
        echo "FAIL $1: exit $rc merged $merged"; cat "$FIX/out"; failures=$((failures + 1))
    fi
}
queue "queue merges an auto PR" 0 0 yes
queue "queue leaves an owner PR" 3 0 no
queue "queue gives up on an unknown gate" 2 1 no
queue "queue with auto-merge off" 0 0 no 1
# An unknown pr-wait result starts no session and merges nothing.
for rc in 8 9 10 12; do
    queue "queue stops on pr-wait $rc" 0 1 no 0 "$rc"
    grep -q '^claude ' "$FIX/log" && { echo "FAIL session after pr-wait $rc"; failures=$((failures + 1)); }
done

# Failing CI (1) and open threads (11) get exactly the fix session.
for rc in 1 11; do
    queue "queue fixes pr-wait $rc" 0 1 no 0 "$rc"
    [ "$(grep -c '^claude -p /next-task pr 7 ' "$FIX/log")" = 1 ] || { echo "FAIL no session after pr-wait $rc"; failures=$((failures + 1)); }
done

[ "$failures" -eq 0 ] || { echo "$failures failure(s)"; exit 1; }
echo "merge gate: all checks passed"
