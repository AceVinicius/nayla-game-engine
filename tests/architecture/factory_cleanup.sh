#!/bin/bash
# Tests of `tools/factory cleanup` (rules/tooling.md) on a throwaway clone. GitHub
# is never reached: origin is a local bare repository and a stub `gh` is on PATH.
# The test rows are functions run by name.
# shellcheck disable=SC2329
set -uo pipefail

FACTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)/tools/factory"
WORK="$(mktemp -d)" || exit 1
trap 'rm -rf "$WORK"' EXIT
mkdir "$WORK/bin" || exit 1

# Answers the closed pulls of main from $FIX/pulls.<page>.json through the -q
# filter, one page without --paginate. A page that is not JSON is a failed request.
cat >"$WORK/bin/gh" <<'STUB'
#!/bin/bash
args="$*" q="" prev="" url="" paginate=""
printf '%s\n' "${args//$'\n'/\\n}" >>"$FIX/log"
for a in "$@"; do
    [ "$prev" = -q ] && q="$a"
    [ "$a" = --paginate ] && paginate=1
    case "$a" in repos/owner/repo/pulls\?*) url="$a&" ;; esac
    prev="$a"
done
if [ "${1:-}" != api ] || [[ "$url" != *[?\&]state=closed\&* ]] || [[ "$url" != *[?\&]base=main\&* ]]; then
    echo "stub gh: unexpected call" >&2; exit 1
fi
for page in "$FIX"/pulls.[0-9].json; do
    jq -r "$q" "$page" || exit 1
    [ -n "$paginate" ] || break
done
STUB
chmod +x "$WORK/bin/gh" || exit 1

export PATH="$WORK/bin:$PATH" FACTORY_REPO=owner/repo GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
export GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@t GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@t

g() { git -C "$FACTORY_ROOT" "$@"; }
# commit_on <branch> <start>: one new commit on <branch>; main stays checked out.
commit_on() {
    g switch -q -C "$1" "$2" && g commit -q --allow-empty -m "$1 $RANDOM" && g switch -q main
}
tip() { g rev-parse "refs/heads/$1"; }

# pull <number> <head oid> [head repository] [merged_at], both as JSON.
pull() {
    jq -nc --argjson n "$1" --arg sha "$2" --argjson repo "${3:-\"owner/repo\"}" \
        --argjson at "${4:-\"2026-01-01T00:00:00Z\"}" '{number: $n, merged_at: $at,
            base: {repo: {full_name: "owner/repo"}},
            head: {sha: $sha, repo: (if $repo == null then null else {full_name: $repo} end)}}'
}
# pulls <page> <pull>...
pulls() { local page="$1"; shift; printf '%s\n' "$@" | jq -s . >"$FIX/pulls.$page.json"; }

# A clone whose branches cover every case, and the closed PRs that GitHub lists:
# 1 squash: head is the local tip. 2 behind, on the second page: the head, one
# commit past the local tip, is only on origin. 3 later: a local commit after the
# merged head. 4 fork: another repository. 5 closed: not merged. 6 orphan: the
# head repository is gone.
fixtures() {
    FIX="$WORK/$1" FACTORY_ROOT="$WORK/$1/clone"; export FIX FACTORY_ROOT
    mkdir "$FIX" && git init -q --bare -b main "$FIX/origin.git" \
        && git clone -q "$FIX/origin.git" "$FACTORY_ROOT" 2>/dev/null || exit 1
    g switch -q -C main && g commit -q --allow-empty -m base && g branch old \
        && g commit -q --allow-empty -m second && g push -q origin main || exit 1
    local b
    for b in squash behind later fork closed orphan open; do
        commit_on "$b" main || exit 1
    done
    # Merged, so only being checked out keeps them.
    g branch current main && g branch tree main || exit 1
    commit_on ahead behind || exit 1
    g push -q origin squash "squash:refs/pull/1/head" "ahead:refs/pull/2/head" \
        "later:refs/pull/3/head" "fork:refs/pull/4/head" \
        "closed:refs/pull/5/head" "orphan:refs/pull/6/head" || exit 1
    pulls 1 "$(pull 1 "$(tip squash)")" "$(pull 3 "$(tip later)")" \
        "$(pull 4 "$(tip fork)" '"other/repo"')" "$(pull 5 "$(tip closed)" '"owner/repo"' null)" \
        "$(pull 6 "$(tip orphan)" null)"
    pulls 2 "$(pull 2 "$(tip ahead)")"
    commit_on later later || exit 1
    # The PR head of `behind` must be fetched: drop every local trace of it.
    g branch -q -D ahead && g reflog expire --expire=now --all && g gc -q --prune=now || exit 1
    g worktree add -q "$FIX/wt" tree && g switch -q current || exit 1
}

run() { OUT="$(bash "$FACTORY" "$@" 2>&1)"; RC=$?; }
fail() { echo "  $*"; printf '%s\n' "$OUT" | sed 's/^/    out: /'; return 1; }
branches() { g for-each-ref --format='%(refname:lstrip=2)' refs/heads | tr '\n' ' '; }
# left <branch>...: exactly these local branches remain.
left() {
    local want
    want="$(printf '%s\n' "$@" | sort | tr '\n' ' ')"
    [ "$(branches)" = "$want" ] || fail "branches: $(branches)- expected: $want"
}
out_has() { grep -qF -- "$1" <<<"$OUT" || fail "output lacks '$1'"; }
ALL="behind closed current fork later main old open orphan squash tree"

cleanup_merged() {
    local squash behind old remote
    squash="$(tip squash)" behind="$(tip behind)" old="$(tip old)"
    remote="$(git -C "$FIX/origin.git" for-each-ref)"
    run cleanup
    [ "$RC" -eq 0 ] || { fail "exit $RC"; return 1; }
    left closed current fork later main open orphan tree \
        && out_has "deleted squash (was $squash)" && out_has "deleted behind (was $behind)" \
        && out_has "deleted old (was $old)" \
        && out_has "kept fork: not merged" && out_has "kept later: not merged" \
        && out_has "kept open: not merged" && out_has "kept closed: not merged" \
        && out_has "kept orphan: not merged" || return 1
    [ -d "$FIX/wt" ] || { fail "worktree removed"; return 1; }
    [ "$(git -C "$FIX/origin.git" for-each-ref)" = "$remote" ] || fail "origin changed"
}
# main is kept even when no worktree has it checked out.
cleanup_keeps_main() {
    run cleanup
    # shellcheck disable=SC2015 # fail is meant for either test failing
    [ "$RC" -eq 0 ] && grep -qw main <<<"$(branches)" || fail "exit $RC or main deleted"
}
# Without the PR list only what origin/main holds is known to be merged.
cleanup_gh_fails() {
    rm "$FIX"/pulls.*.json
    run cleanup
    [ "$RC" -ne 0 ] || { fail "exit 0"; return 1; }
    # shellcheck disable=SC2046,SC2086 # one word per branch
    left $(printf '%s\n' $ALL | grep -vx old)
}
# The first page is answered and lists `squash`: a partial list proves nothing.
cleanup_later_page_fails() {
    echo 'HTTP 502' >"$FIX/pulls.2.json"
    run cleanup
    [ "$RC" -eq 1 ] || { fail "exit $RC"; return 1; }
    # shellcheck disable=SC2046,SC2086 # one word per branch
    left $(printf '%s\n' $ALL | grep -vx old) && out_has "cannot list merged PRs"
}
cleanup_head_fetch_fails() {
    git -C "$FIX/origin.git" update-ref -d refs/pull/2/head || return 1
    run cleanup
    [ "$RC" -ne 0 ] || { fail "exit 0"; return 1; }
    left behind closed current fork later main open orphan tree
}
cleanup_main_fetch_fails() {
    g remote set-url origin "$FIX/missing"
    run cleanup
    [ "$RC" -eq 1 ] || { fail "exit $RC"; return 1; }
    # shellcheck disable=SC2086 # one word per branch
    left $ALL && out_has "cannot fetch origin/main"
}
# The configured refspec does not cover main, as after `clone --single-branch`:
# origin/main must be updated all the same, forward or back.
narrow() { g config remote.origin.fetch "+refs/heads/other:refs/remotes/origin/other"; }
cleanup_narrow_refspec() {
    narrow && commit_on landed main && g push -q origin landed:refs/heads/main || return 1
    [ "$(tip landed)" != "$(g rev-parse refs/remotes/origin/main)" ] || { fail "not stale"; return 1; }
    run cleanup
    [ "$RC" -eq 0 ] || { fail "exit $RC"; return 1; }
    out_has "deleted landed"
}
cleanup_narrow_refspec_rewound() {
    # The push, before the refspec is narrowed, leaves `dropped` in origin/main.
    commit_on dropped main && g push -q origin dropped:refs/heads/main && narrow \
        && git -C "$FIX/origin.git" update-ref refs/heads/main "$(tip old)" || return 1
    run cleanup
    [ "$RC" -eq 0 ] || { fail "exit $RC"; return 1; }
    out_has "kept dropped: not merged"
}
# A stub git fails rev-list for one merged branch: unknown, not "not merged".
cleanup_rev_list_fails() {
    local git squash
    git="$(command -v git)" squash="$(tip squash)"
    mkdir "$FIX/bin" || return 1
    cat >"$FIX/bin/git" <<STUB
#!/bin/bash
case " \$* " in *" rev-list "*" $squash --not "*) exit 128 ;; esac
exec "$git" "\$@"
STUB
    chmod +x "$FIX/bin/git" || return 1
    PATH="$FIX/bin:$PATH" run cleanup
    [ "$RC" -eq 1 ] || { fail "exit $RC"; return 1; }
    left closed current fork later main open orphan squash tree \
        && out_has "kept squash: could not be checked" && out_has "deleted behind"
}

status=0
for t in $(declare -F | awk '$3 ~ /^cleanup_/ {print $3}'); do
    if (fixtures "$t" && "$t"); then echo "ok   $t"; else echo "FAILED $t"; status=1; fi
done
exit $status
