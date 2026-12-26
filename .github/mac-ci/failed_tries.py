#!/usr/bin/env python3
"""Reads what ctest printed with --output-on-failure and shows every failed try with its full output, then the
tests that passed only on a retry and those that had not ended when ctest stopped. A log given with --names-only
counts only for the two lists.

    python3 .github/mac-ci/failed_tries.py [--summary <file>] [--names-only <ctest log>]... [<ctest log>...]"""
import argparse
import re
import sys
from pathlib import Path

START = re.compile(r" +Start +(\d+): (\S+)(?: \(run \d+/\d+\))?")
RESULT = re.compile(r" *(?:\d+/\d+ +)?Test +#(\d+): (\S+) \.+ *(.*?)(?: +(\d+\.\d+) sec)?")
END = re.compile(r"\d+% tests passed\b.*")


class Try:
    def __init__(self, name, outcome, seconds):
        self.name, self.outcome, self.seconds, self.output = name, outcome, seconds, []

    @property
    def passed(self):
        return self.outcome == "Passed"

    @property
    def skipped(self):
        return "***Skipped" in self.outcome or "***Not Run" in self.outcome


def read(text):
    """The tries in the order they ended, and the names of the tests that started and never ended."""
    tries, running, current = [], {}, None
    for line in text.split("\n"):
        if match := START.fullmatch(line):
            running[match[1]] = match[2]
            current = None
        elif (match := RESULT.fullmatch(line)) and running.get(match[1]) == match[2]:
            del running[match[1]]
            current = Try(match[2], match[3], match[4])
            tries.append(current)
        elif END.fullmatch(line):
            current = None
        elif current is not None:
            current.output.append(line)
    return tries, sorted(running.values())


def report(tries):
    """The text about the failed tries, and the names that passed after one."""
    counts, lines, failed, retried = {}, [], set(), set()
    for one in tries:
        counts[one.name] = counts.get(one.name, 0) + 1
        if one.passed or one.skipped:
            if one.passed and one.name in failed:
                retried.add(one.name)
            continue
        failed.add(one.name)
        output = "\n".join(one.output).strip("\n")
        lines += [f"===== {one.name}, try {counts[one.name]}: {one.outcome.replace('***', ' ').strip()}{f' after {one.seconds} s' if one.seconds else ''} =====", output or "(no output)", ""]
    return "\n".join(lines), sorted(retried)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--summary", type=Path, help="file that also gets the lists, without the output")
    parser.add_argument("--names-only", type=Path, action="append", default=[], help="log whose failed tries are already shown elsewhere")
    parser.add_argument("logs", type=Path, nargs="*")
    arguments = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    retried, unfinished = set(), set()
    for log in [*arguments.names_only, *arguments.logs]:
        if not log.exists():
            continue
        tries, running = read(log.read_text(encoding="utf-8", errors="replace"))
        text, passed_later = report(tries)
        if log not in arguments.names_only:
            print(f"{log}: " + ("every failed try\n\n" + text if text else "no failed try"))
        retried.update(passed_later)
        unfinished.update(running)
    lists = []
    for title, names in (("passed only on a retry", retried), ("had not ended when ctest stopped", unfinished)):
        if names:
            lists += [f"### {len(names)} tests {title}", *(f"- `{name}`" for name in sorted(names))]
    print("\n".join(lists) if lists else "No test needed a retry to pass")
    if lists and arguments.summary:
        with arguments.summary.open("a", encoding="utf-8") as out:
            out.write("\n".join(lists) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
