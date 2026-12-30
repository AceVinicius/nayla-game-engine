#!/bin/bash
# Tests of `tools/factory usage` (rules/tooling.md) on fixture transcripts under
# a throwaway HOME. The real transcripts are never read.
set -uo pipefail

FACTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)/tools/factory"
WORK="$(mktemp -d)" || exit 1
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/home" "$WORK/repo" || exit 1
ROOT="$(cd "$WORK/repo" && pwd -P)" || exit 1

export HOME="$WORK/home" TZ=UTC GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
export GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@t GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@t
unset CLAUDE_CONFIG_DIR
git init -q -b main "$ROOT" && git -C "$ROOT" commit -q --allow-empty -m init \
    && git -C "$ROOT" worktree add -q -b other "$WORK/wt" || exit 1

python3 -I - "$HOME/.claude/projects" "$ROOT" <<'PY' || exit 1
import datetime, json, os, re, sys

projects, root = sys.argv[1], sys.argv[2]
munged = re.sub(r"[^A-Za-z0-9]", "-", root)
now = datetime.datetime.now(datetime.timezone.utc)

def at(minutes, base):
    return (base + datetime.timedelta(minutes=minutes)).strftime("%Y-%m-%dT%H:%M:%S.000Z")

def user(ts, text, **more):
    return dict({"type": "user", "timestamp": ts, "message": {"content": text}}, **more)

def reply(ts, mid, inp=0, create=0, read=0, out=0, **more):
    usage = {"input_tokens": inp, "cache_creation_input_tokens": create,
             "cache_read_input_tokens": read, "output_tokens": out}
    return dict({"type": "assistant", "timestamp": ts,
                 "message": {"id": mid, "usage": usage, "content": []}}, **more)

def write(path, rows):
    path = os.path.join(projects, path)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        for row in rows:
            f.write((row if isinstance(row, str) else json.dumps(row)) + "\n")

def agent(session, name, meta, rows):
    write("%s/%s/subagents/%s.jsonl" % (munged, session, name), rows)
    if meta is not None:
        write("%s/%s/subagents/%s.meta.json" % (munged, session, name), [meta])

# A: duplicate message id, bad lines, a two hour gap, an agent whose transcript
# starts five minutes before its first prompt.
a = now - datetime.timedelta(hours=5)
write(munged + "/aaa.jsonl", [
    user(at(0, a), "<command-message>next-task</command-message>\n"
                   "<command-name>/next-task</command-name>\n<command-args>104</command-args>"),
    reply(at(1, a), "m1", inp=10, create=1000, read=9000, out=1),
    "{ not json",
    "[1, 2]",
    {"type": "assistant", "timestamp": "nonsense", "message": "not an object"},
    {"type": "assistant", "message": {"id": "m9", "usage": {"input_tokens": "x"}}},
    reply(at(2, a), "m1", inp=10, create=1000, read=9000, out=2100),
    user(at(122, a), "SECRETWORD go on"),
    reply(at(125, a), "m2", read=30000, out=890),
])
agent("aaa", "agent-1", {"agentType": "c-engineer", "description": "SECRETWORD work"}, [
    {"type": "attachment", "timestamp": at(-3, a)},
    user(at(2, a), "SECRETWORD implement"),
    reply(at(9, a), "s1", read=150000, out=1000),
])
agent("aaa", "agent-2", {"agentType": "reviewer"}, [
    user(at(3, a), "review"), reply(at(5, a), "s2", read=45000)])
agent("aaa", "agent-3", {"agentType": "reviewer"}, [
    user(at(3, a), "review"), reply(at(4, a), "s3", read=39000)])
agent("aaa", "agent-4", None, [
    user(at(3, a), "look"), reply(at(4, a), "s4", read=200000)])

# B: a chat without an issue; newer than A. It repeats A's message m2, as a
# session derived from another one does.
b = now - datetime.timedelta(hours=1)
write(munged + "/bbb.jsonl", [
    user(at(0, b), "SECRETWORD what is this"),
    reply(at(1, b), "m2", read=30000, out=890),
    reply(at(3, b), "b1", read=500, out=7),
])

# C: thirty days old.
c = now - datetime.timedelta(days=30)
write(munged + "/ccc.jsonl", [
    user(at(0, c), "Do issue 55"), reply(at(1, c), "c1", read=1000)])

# D: in a worktree's directory; the issue comes from the branch.
d = now - datetime.timedelta(hours=2)
write(munged + "--claude-worktrees-x/ddd.jsonl", [
    user(at(0, d), "SECRETWORD", gitBranch="task/077-name"),
    reply(at(1, d), "d1", read=2000, gitBranch="task/077-name")])

# Not this checkout.
write(munged + "-2/eee.jsonl", [user(at(0, b), "Do issue 999"), reply(at(1, b), "e1", read=1)])
PY

fail=0
check() { # <name> <extended regex> [text]
    grep -qE -- "$2" <<<"${3-$out}" || { echo "FAIL: $1: no line matches: $2"; fail=1; }
}
refuse() { # <name> <extended regex>
    ! grep -qE -- "$2" <<<"$out" || { echo "FAIL: $1: a line matches: $2"; fail=1; }
}
snapshot() { find "$HOME" -type f -exec cksum {} + | sort; }

before="$(snapshot)"
out="$(FACTORY_ROOT="$ROOT" "$FACTORY" usage 2>&1)" || { echo "FAIL: usage exited $?"; fail=1; }
[ "$(snapshot)" = "$before" ] || { echo "FAIL: usage wrote under HOME"; fail=1; }

# Duplicate id counted once (last record), gap and idle start not counted.
check "session line" '^[0-9-]{10} [0-9:]{5} +/next-task #104 +12m +total 478k$'
check "main" '^ +main +5m +2 steps +ctx 20k/30k +total 43k$'
check "over budget implementer" '^ +c-engineer +7m +1 steps +max ctx 150k ! +total 151k$'
check "over budget reviewer" '^ +reviewer +2m +1 steps +max ctx 45k ! +total 45k$'
check "reviewer in budget" '^ +reviewer +1m +1 steps +max ctx 39k +total 39k$'
check "agent without meta" '^ +\? +1m +1 steps +max ctx 200k +total 200k$'
check "chat label, copied message counted once" ' chat +3m +total 507$'
check "branch in a worktree directory" ' chat #77 +1m +total 2k$'
check "newest first" 'chat \| chat #77 \| /next-task #104 \|' \
    "$(sed -nE 's/^[0-9-]{10} [0-9:]{5} +(.*[^ ]) +[0-9]+m +total.*/\1/p' <<<"$out" | tr '\n' '|' | sed 's/|/ | /g')"
refuse "old session hidden" '#55'
refuse "other checkout" '#999'
refuse "private text" 'SECRETWORD'

out="$(FACTORY_ROOT="$ROOT" "$FACTORY" usage --days 60 2>&1)" || fail=1
check "--days shows older" ' chat #55 +1m +total 1k$'

out="$(FACTORY_ROOT="$WORK/wt" "$FACTORY" usage 2>&1)" || fail=1
check "from a worktree" '/next-task #104'

out="$(HOME="$WORK/empty" FACTORY_ROOT="$ROOT" "$FACTORY" usage 2>&1)" || fail=1
check "no transcripts" 'no sessions'

FACTORY_ROOT="$ROOT" "$FACTORY" usage --days nope >/dev/null 2>&1
rc=$?
[ "$rc" = 2 ] || { echo "FAIL: bad option exits $rc, not 2"; fail=1; }

[ "$fail" = 0 ] && echo "factory usage: OK"
exit "$fail"
