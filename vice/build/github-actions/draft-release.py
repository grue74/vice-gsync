#!/usr/bin/env python3
import argparse
import os
import re
import subprocess
import tempfile
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("assets", type=Path)
    parser.add_argument("tag")
    args = parser.parse_args()
    if not re.fullmatch(r"v\d+\.\d+(?:\.\d+)?-gsync-[A-Za-z0-9.-]+", args.tag):
        parser.error("expected a v<version>-gsync-<suffix> tag")
    sha = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    version = args.tag[1:].split("-gsync-", 1)[0]
    assets = [
        args.assets / f"vice-gsync-{version}-{system}-{arch}-{sha[:7]}.{extension}"
        for system, arch, extension in (
            ("macos", "arm64", "dmg"),
            ("macos", "arm64", "tar.gz"),
            ("linux", "arm64", "tar.gz"),
            ("linux", "amd64", "tar.gz"),
        )
    ]
    for asset in assets:
        if not asset.is_file():
            parser.error(f"missing release asset: {asset}")
    repo = os.environ["GITHUB_REPOSITORY"]
    permalink = f"https://github.com/{repo}/blob/{sha}"
    upstream = "https://github.com/VICE-Team/svn-mirror"
    subprocess.run(["git", "fetch", "--no-tags", f"{upstream}.git", "main"], check=True)
    base = subprocess.check_output(["git", "merge-base", "HEAD", "FETCH_HEAD"], text=True).strip()
    base_date = subprocess.check_output(["git", "show", "-s", "--format=%cs", base], text=True).strip()
    notes = f"""VICE {version} (upstream main of {base_date}) with this fork's changes, GTK3 UI.
Base upstream commit: [{base}]({upstream}/commit/{base}).

What this fork is about: [README]({permalink}/README.md).
Every change, what and why: [FORK-CHANGES.md]({permalink}/FORK-CHANGES.md).
Built from commit {sha} on the Mac Mini's self-hosted runners.

## macOS arm64

Open the DMG and copy its VICE folder to Applications. Run x64sc.app or vsid.app.
The applications are ad-hoc signed, not notarized. After the first blocked launch,
use System Settings → Privacy & Security → Open Anyway for the app you trust.
Packaging can be checked without opening a window with
`VICE.app/Contents/Resources/bin/x64sc --version` from the copied folder.

The macOS tarball contains the same signed VICE.app for Homebrew installation:
`brew tap muhmi/vice-gsync`, `brew trust muhmi/vice-gsync`, then
`brew install vice-gsync`. Run `vice-gsync --console --help` without a window.

## Linux arm64 and amd64

The arm64 build is native on the Mini's Linux runner (Ubuntu 24.04).
The amd64 build is compiled and executed in Debian 12 under Rosetta on the Mini.
Unpack the tarball anywhere, install the runtime libraries listed in RUNNING.txt,
then run `./bin/x64sc` or `./bin/vsid` from its unpacked directory.
Use `./bin/x64sc --version` for a window-free packaging check.
These are tarballs rather than AppImages so distribution graphics and audio
drivers remain system-managed and the installed files and dependencies are explicit.

The GPU CRT shader uses the OpenGL renderer; see the README for platform details.
"""
    with tempfile.TemporaryDirectory(prefix="vice-release-") as temporary:
        notes_file = Path(temporary) / "notes.md"
        notes_file.write_text(notes)
        subprocess.run(
            [
                "gh", "release", "create", args.tag, "--repo", repo,
                "--draft", "--verify-tag", "--target", sha,
                "--title", f"vice-gsync {version} (Linux and macOS testing)",
                "--notes-file", str(notes_file), *map(str, assets),
            ],
            check=True,
        )


if __name__ == "__main__":
    main()
