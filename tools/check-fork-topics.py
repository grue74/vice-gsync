#!/usr/bin/env python3
import argparse
import re
import subprocess
import sys
from collections import Counter

ROW = re.compile(r"^\| `(upstream/[^`]+)` \| `([0-9a-f]{10,40})` \|")


def git(*args):
    return subprocess.run(["git", *args], text=True, capture_output=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("rev", nargs="?", default="HEAD")
    args = parser.parse_args()
    listing = git("for-each-ref", "--format=%(refname:lstrip=3) %(objectname)",
                  "refs/remotes/origin/upstream/").stdout.split()
    tips = dict(zip(listing[::2], listing[1::2]))
    record = git("show", f"{args.rev}:FORK-CHANGES.md").stdout
    matches = [m.groups() for m in map(ROW.match, record.splitlines()) if m]
    rows = dict(matches)
    errors = [f"FORK-CHANGES.md has {count} rows for {branch}"
              for branch, count in sorted(Counter(b for b, _ in matches).items()) if count > 1]
    if not rows:
        errors.append("FORK-CHANGES.md has no recorded topic commits")
    for branch, commit in sorted(rows.items()):
        if git("merge-base", "--is-ancestor", commit, args.rev).returncode != 0:
            errors.append(f"{branch} recorded commit {commit} is not merged into {args.rev}")
    for branch, tip in sorted(tips.items()):
        if git("merge-base", "--is-ancestor", tip, args.rev).returncode != 0:
            errors.append(f"{branch} tip {tip[:10]} is not merged into {args.rev}")
        if branch not in rows:
            errors.append(f"{branch} has no FORK-CHANGES.md row")
        elif not tip.startswith(rows[branch]):
            errors.append(f"{branch} row names {rows[branch]}, branch tip is {tip[:10]}")
    for error in errors:
        print(error, file=sys.stderr)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
