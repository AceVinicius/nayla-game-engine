#!/usr/bin/env python3
"""Line and branch totals of the engine sources (src/, main.c), as Markdown.

usage: coverage.py <build-dir>, after a --coverage build and its test run.

A source compiled into several objects counts once: a line or branch is covered
if any object ran it. Every .gcno is read, so an object no test ran counts as
not covered. JSON format: https://gcc.gnu.org/onlinedocs/gcc/Invoking-Gcov.html
"""
import json
import pathlib
import subprocess
import sys


def main(build):
    root = pathlib.Path(__file__).resolve().parents[2]
    lines = {}
    branches = {}
    for notes in sorted(pathlib.Path(build).resolve().rglob("*.gcno")):
        report = json.loads(subprocess.check_output(
            ["gcov", "--json-format", "--stdout", "--branch-probabilities", str(notes)]))
        for entry in report["files"]:
            path = (pathlib.Path(report["current_working_directory"]) / entry["file"]).resolve()
            if not path.is_relative_to(root):
                continue
            name = path.relative_to(root).as_posix()
            if not (name.startswith("src/") or name == "main.c"):
                continue
            for line in entry["lines"]:
                key = (name, line["line_number"])
                lines[key] = lines.get(key, False) or line["count"] > 0
                for index, branch in enumerate(line["branches"]):
                    key = (name, line["line_number"], index)
                    branches[key] = branches.get(key, False) or branch["count"] > 0
    # No data is a broken build or run, never a 0% report.
    if not any(lines.values()) or not branches:
        sys.exit("coverage: no coverage data for src/")
    print("## Coverage (ubuntu, Debug; src/ and main.c)\n")
    print("| Kind | Covered | Total | Percent |\n|---|---:|---:|---:|")
    for kind, seen in (("Lines", lines), ("Branches", branches)):
        covered = sum(seen.values())
        print(f"| {kind} | {covered} | {len(seen)} | {100 * covered / len(seen):.1f}% |")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: coverage.py <build-dir>")
    main(sys.argv[1])
