#!/bin/bash
# Tests of `tools/factory cleanup` (rules/tooling.md) on a throwaway clone. GitHub
# is never reached: origin is a local bare repository and a stub `gh` is on PATH.
set -uo pipefail

FACTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)/tools/factory"
WORK="$(mktemp -d)" || exit 1
trap 'rm -rf "$WORK"' EXIT
mkdir "$WORK/bin" || exit 1

# Answers `pr list` from $FIX/prs.json through the -q filter and fails without it.
cat >"$WORK/bin/gh" <<'STUB'
#!/bin/bash
args="$*" q="" prev=""
printf '%s\n' "${args//$'\n'/\\n}" >>"$FIX/log"
for a in "$@"; do
    [ "$prev" = -q ] && q="$a"
    prev="$a"
done
case "$args" in
    "pr list "*"--state merged"*"--base main"*) [ -f "$FIX/prs.json" ] && jq -r "$q" "$FIX/prs.json" ;;
    *) echo "stub gh: unexpected call" >&2; exit 1 ;;
esac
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

# A clone whose branches cover every case, and the merged PRs that GitHub lists:
# 1 squash: head is the local tip. 2 behind: the head, one commit past the local
# tip, is only on origin. 3 later: a local commit after the merged head.
# 4 fork: cross-repository.
fixtures() {
    FIX="$WORK/$1" FACTORY_ROOT="$WORK/$1/clone"; export FIX FACTORY_ROOT
    mkdir "$FIX" && git init -q --bare -b main "$FIX/origin.git" \
        && git clone -q "$FIX/origin.git" "$FACTORY_ROOT" 2>/dev/null || exit 1
    g switch -q -C main && g commit -q --allow-empty -m base && g branch old \
        && g commit -q --allow-empty -m second && g push -q origin main || exit 1
    local b
    for b in squash behind later fork open; do
        commit_on "$b" main || exit 1
    done
    # Merged, so only being checked out keeps them.
    g branch current main && g branch tree main || exit 1
    commit_on ahead behind || exit 1
    g push -q origin squash "squash:refs/pull/1/head" "ahead:refs/pull/2/head" \
        "later:refs/pull/3/head" "fork:refs/pull/4/head" || exit 1
    jq -n --arg a "$(tip squash)" --arg b "$(tip ahead)" --arg c "$(tip later)" --arg d "$(tip fork)" \
        '[[1, $a, false], [2, $b, false], [3, $c, false], [4, $d, true]]
         | map({number: .[0], headRefOid: .[1], isCrossRepository: .[2]})' >"$FIX/prs.json"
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
ALL="behind current fork later main old open squash tree"

cleanup_merged() {
    local squash behind old remote
    squash="$(tip squash)" behind="$(tip behind)" old="$(tip old)"
    remote="$(git -C "$FIX/origin.git" for-each-ref)"
    run cleanup
    [ "$RC" -eq 0 ] || { fail "exit $RC"; return 1; }
    left current fork later main open tree \
        && out_has "deleted squash (was $squash)" && out_has "deleted behind (was $behind)" \
        && out_has "deleted old (was $old)" \
        && out_has "kept fork: not merged" && out_has "kept later: not merged" \
        && out_has "kept open: not merged" || return 1
    [ -d "$FIX/wt" ] || { fail "worktree removed"; return 1; }
    [ "$(git -C "$FIX/origin.git" for-each-ref)" = "$remote" ] || fail "origin changed"
}
# main is kept even when no worktree has it checked out.
cleanup_keeps_main() {
    run cleanup
    [ "$RC" -eq 0 ] && grep -qw main <<<"$(branches)" || fail "exit $RC or main deleted"
}
# Without the PR list only what origin/main holds is known to be merged.
cleanup_gh_fails() {
    rm "$FIX/prs.json"
    run cleanup
    [ "$RC" -ne 0 ] || { fail "exit 0"; return 1; }
    # shellcheck disable=SC2046,SC2086 # one word per branch
    left $(printf '%s\n' $ALL | grep -vx old)
}
cleanup_head_fetch_fails() {
    git -C "$FIX/origin.git" update-ref -d refs/pull/2/head || return 1
    run cleanup
    [ "$RC" -ne 0 ] || { fail "exit 0"; return 1; }
    left behind current fork later main open tree
}
cleanup_main_fetch_fails() {
    g remote set-url origin "$FIX/missing"
    run cleanup
    [ "$RC" -eq 1 ] || { fail "exit $RC"; return 1; }
    # shellcheck disable=SC2086 # one word per branch
    left $ALL && out_has "cannot fetch origin/main"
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
    left current fork later main open squash tree \
        && out_has "kept squash: could not be checked" && out_has "deleted behind"
}

status=0
for t in $(declare -F | awk '$3 ~ /^cleanup_/ {print $3}'); do
    if (fixtures "$t" && "$t"); then echo "ok   $t"; else echo "FAILED $t"; status=1; fi
done
exit $status
