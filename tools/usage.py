"""Token use and time per Claude Code session: `tools/factory usage`.

Reads the transcripts of one checkout and its worktrees and writes nothing.
Their format is undocumented, so anything unexpected is skipped. No prompt text
is printed: only issue and PR numbers, slash command names and agent types.
"""

import argparse
import datetime
import json
import os
import re
import statistics
import subprocess

IDLE = 600  # seconds: a longer silence is not work (the longest tool call)
# Max context per agent (CLAUDE.md, "Effort & Tokens").
BUDGETS = {"reviewer": 40000}
IMPLEMENTER, IMPLEMENTER_BUDGET = "-engineer", 100000
TOKENS = ("input_tokens", "cache_creation_input_tokens", "cache_read_input_tokens", "output_tokens")
BUILTINS = {"/clear", "/compact", "/model", "/effort", "/config"}


def text_of(row):
    """The text of a prompt; None for tool results and injected records."""
    message = row.get("message")
    content = message.get("content") if isinstance(message, dict) else None
    origin = row.get("origin")
    if row.get("isMeta") or (isinstance(origin, dict) and origin.get("kind") not in (None, "human")):
        return None
    if isinstance(content, list):
        blocks = [b for b in content if isinstance(b, dict)]
        if any(b.get("type") == "tool_result" for b in blocks):
            return None
        content = " ".join(str(b.get("text", "")) for b in blocks)
    return content if isinstance(content, str) else None


class Transcript:
    """One .jsonl file: a session's main thread or one subagent."""

    def __init__(self, path):
        self.times, self.usage, self.branches, self.prompts, self.title = [], {}, [], [], ""
        self.parents = set()  # sessions this one says it comes from
        with open(path, encoding="utf-8", errors="replace") as lines:
            for line in lines:
                try:
                    row = json.loads(line)
                except (ValueError, RecursionError):
                    continue
                if not isinstance(row, dict):
                    continue
                if row.get("type") == "custom-title":
                    self.title = str(row.get("customTitle", ""))
                self.add_parents(row)
                if row.get("type") not in ("user", "assistant"):
                    continue
                # Time counts from the first prompt, not from what precedes it.
                try:
                    stamp = str(row.get("timestamp")).replace("Z", "+00:00")
                    self.times.append(datetime.datetime.fromisoformat(stamp).timestamp())
                except ValueError:
                    pass
                if isinstance(row.get("gitBranch"), str):
                    self.branches.append(row["gitBranch"])
                if row["type"] == "user":
                    text = text_of(row)
                    if text and not text.startswith("<local-command"):
                        self.prompts.append(text)
                else:
                    self.add_usage(row.get("message"))

    def add_parents(self, row):
        """A copied record names its source in forkedFrom; a derived-from
        record lists the sessions behind this one (and may list itself)."""
        named = [row.get("forkedFrom")]
        if row.get("type") == "derived-from" and isinstance(row.get("sessions"), list):
            named += row["sessions"]
        for item in named:
            if isinstance(item, dict):
                parent = item.get("sessionId", item.get("id"))
                if isinstance(parent, str):
                    self.parents.add(parent)

    def add_usage(self, message):
        """One entry per message id; the last record of a message wins."""
        if not isinstance(message, dict):
            return
        mid, usage = message.get("id"), message.get("usage")
        if not isinstance(mid, str) or not isinstance(usage, dict):
            return
        counts = [usage.get(k) if isinstance(usage.get(k), int) else 0 for k in TOKENS]
        if any(counts):
            self.usage[mid] = counts

    def take(self, seen):
        """(context, total) per step not already counted: a resumed or derived
        session repeats the messages of its source."""
        steps = [(sum(c[:3]), sum(c)) for mid, c in self.usage.items() if mid not in seen]
        seen.update(self.usage)
        return steps


def active_seconds(times):
    times = sorted(times)
    return sum(b - a for a, b in zip(times, times[1:]) if b - a <= IDLE)


def agent_meta(path):
    try:
        with open(path[: -len(".jsonl")] + ".meta.json", encoding="utf-8", errors="replace") as f:
            meta = json.load(f)
    except (OSError, ValueError, RecursionError):
        return "?", ""
    if not isinstance(meta, dict):
        return "?", ""
    kind = meta.get("agentType")
    kind = kind if isinstance(kind, str) and re.fullmatch(r"[\w:.-]{1,60}", kind) else "?"
    return kind, str(meta.get("description", ""))


def label(main, agents):
    """Slash command (or "chat") and the issues or PR the session names."""
    command, args = "chat", ""
    for text in main.prompts:
        found = re.search(r"<command-name>(/[\w:-]{1,40})</command-name>", text) \
            if text.startswith("<command-") else None
        if found and found[1] in BUILTINS:
            continue
        if found:
            command = found[1]
            given = re.search(r"<command-args>(.*?)</command-args>", text, re.S)
            args = given[1].strip() if given else ""
        break

    numbers = []

    def issues(pattern, text):
        for n in re.findall(pattern, text, re.I):
            if "#" + n not in numbers:
                numbers.append("#" + n)

    pr = re.fullmatch(r"pr[ -]#?(\d+)", args) or re.fullmatch(r"pr-(\d+)", main.title)
    if pr:
        numbers.append("PR #" + pr[1])
    issues(r"^#?(\d+)$", args)
    issues(r"^issue-(\d+)$", main.title)
    for transcript in [main] + [a[2] for a in agents]:
        for branch in transcript.branches:
            issues(r"^task/0*(\d+)", branch)
    mention = r"(?:\bissue\s+#?|\bTASK-0*|(?<!PR )(?<![\w&])#)(\d{1,5})\b"
    if main.prompts:
        issues(mention, main.prompts[0])
    for _, description, _transcript in agents:
        issues(r"(?:\bissue\s+#?|\bTASK-0*)(\d{1,5})\b", description)
    extra = ["+%d" % (len(numbers) - 4)] if len(numbers) > 4 else []
    return " ".join([command] + numbers[:4] + extra)


def worktrees(checkout):
    """The checkout and every worktree git lists for it, wherever it is."""
    try:
        listed = subprocess.run(["git", "-C", checkout, "worktree", "list", "--porcelain"],
                                capture_output=True, check=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return [checkout]
    lines = listed.decode("utf-8", "replace").splitlines()
    return [checkout] + [line[len("worktree "):] for line in lines if line.startswith("worktree ")]


def find_sessions(projects, checkout):
    """Session id to (main files, subagent files), over the directories of the
    checkout and its worktrees; the prefix also finds removed ones."""
    names = [re.sub(r"[^A-Za-z0-9]", "-", path) for path in worktrees(checkout)]
    sessions = {}
    try:
        entries = os.listdir(projects)
    except OSError:
        return sessions
    for entry in entries:
        if entry not in names and not entry.startswith(names[0] + "--claude-worktrees-"):
            continue
        base = os.path.join(projects, entry)
        for top, _, files in os.walk(base):
            for f in files:
                if not f.endswith(".jsonl"):
                    continue
                parts = os.path.relpath(os.path.join(top, f), base).split(os.sep)
                if len(parts) == 1:
                    sessions.setdefault(f[: -len(".jsonl")], ([], []))[0].append(os.path.join(top, f))
                elif len(parts) > 2 and parts[1] == "subagents":
                    sessions.setdefault(parts[0], ([], []))[1].append(os.path.join(top, f))
    return sessions


def load(mains, subs, cutoff):
    """The session, or None if it was last written before the cutoff."""
    if max(os.path.getmtime(p) for p in mains + subs) < cutoff:
        return None
    main = Transcript(mains[0]) if mains else None
    for path in mains[1:]:  # one session, filed in two directories
        more = Transcript(path)
        main.times += more.times
        main.usage.update(more.usage)
        main.branches += more.branches
        main.prompts += more.prompts
        main.title = main.title or more.title
        main.parents |= more.parents
    agents = [(*agent_meta(p), Transcript(p)) for p in sorted(subs)]
    if main is None:
        return None
    times = main.times + [t for a in agents for t in a[2].times]
    if not times or max(times) < cutoff:
        return None
    return min(times), times, main, agents


def oldest_first(sessions):
    """Ids in the order that owns a shared message: a derived session starts
    with its source's records, so both may start at the same instant. Then the
    one with fewer known ancestors is the source; failing that, the one that
    ended first."""
    def ancestors(sid):
        found, todo = {sid}, [sid]
        while todo:
            new = sessions[todo.pop()][2].parents & sessions.keys() - found
            found |= new
            todo += new
        return len(found) - 1

    return sorted(sessions, key=lambda s: (sessions[s][0], ancestors(s), max(sessions[s][1]), s))


def short(n):
    if n >= 1000000:
        return "%.1fM" % (n / 1000000)
    return "%dk" % round(n / 1000) if n >= 1000 else str(n)


def minutes(seconds):
    return "%dm" % round(seconds / 60)


def report(session, seen):
    """The session's lines and total, or None if it used no tokens."""
    start, times, main, agents = session
    steps = main.take(seen)
    total = sum(t for _, t in steps)
    lines = []
    if steps:
        contexts = [c for c, _ in steps]
        lines.append("  %-20s %5s %4d steps  ctx %s/%s  total %s" % (
            "main", minutes(active_seconds(main.times)), len(steps),
            short(int(statistics.median(contexts))), short(max(contexts)), short(total)))
    for kind, _, transcript in sorted(agents, key=lambda a: min(a[2].times, default=0)):
        own = transcript.take(seen)
        if not own:
            continue
        peak, spent = max(c for c, _ in own), sum(t for _, t in own)
        total += spent
        budget = BUDGETS.get(kind, IMPLEMENTER_BUDGET if kind.endswith(IMPLEMENTER) else None)
        lines.append("  %-20s %5s %4d steps  max ctx %s%s  total %s" % (
            kind, minutes(active_seconds(transcript.times)), len(own), short(peak),
            " !" if budget and peak > budget else "", short(spent)))
    if not lines:
        return None
    when = datetime.datetime.fromtimestamp(start).strftime("%Y-%m-%d %H:%M")
    head = "%s  %s  %s  total %s" % (when, label(main, agents), minutes(active_seconds(times)), short(total))
    return [head] + lines, total


def main():
    parser = argparse.ArgumentParser(prog="factory usage")
    parser.add_argument("checkout", help=argparse.SUPPRESS)
    parser.add_argument("--days", type=int, default=3, help="sessions active in the last N days (default 3)")
    options = parser.parse_args()
    if not 0 < options.days <= 36500:
        parser.error("--days must be between 1 and 36500")

    config = os.environ.get("CLAUDE_CONFIG_DIR") or os.path.expanduser("~/.claude")
    cutoff = datetime.datetime.now().timestamp() - options.days * 86400
    found = find_sessions(os.path.join(config, "projects"), options.checkout)
    loaded = {}
    for sid, (mains, subs) in found.items():
        try:
            session = load(mains, subs, cutoff)
        except OSError:  # removed or unreadable while we look
            continue
        if session:
            loaded[sid] = session

    seen, reports = set(), []
    for sid in oldest_first(loaded):
        result = report(loaded[sid], seen)
        if result:
            reports.append(result)
    if not reports:
        print("usage: no sessions in the last %d days" % options.days)
        return
    for lines, _ in reversed(reports):
        print("\n".join(lines))
    print("\n%d sessions, last %d days, total %s. Time is active (gaps over %d min not counted); "
          "ctx is median/max; ! is over budget." % (
              len(reports), options.days, short(sum(t for _, t in reports)), IDLE // 60))


if __name__ == "__main__":
    main()
