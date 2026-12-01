#!/usr/bin/env python3
import argparse
import platform
import shutil
import subprocess
import tempfile
from pathlib import Path


def run(*args, cwd=None):
    subprocess.run(args, cwd=cwd, check=True)


def smoke(directory, binaries):
    prefix = ("xvfb-run", "-a") if platform.system() == "Linux" else ()
    for name in ("x64sc", "vsid"):
        run(*prefix, str(binaries / name), "--version", cwd=directory)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("asset", type=Path)
    args = parser.parse_args()
    asset = args.asset.resolve()
    with tempfile.TemporaryDirectory(prefix="vice-smoke-") as temporary:
        work = Path(temporary)
        if asset.name.endswith(".tar.gz") and platform.system() == "Linux":
            run("tar", "-xzf", str(asset), "-C", str(work))
            directory, = work.iterdir()
            smoke(directory, directory / "bin")
        elif asset.suffix == ".dmg" and platform.system() == "Darwin":
            mount = work / "mount"
            run("hdiutil", "attach", "-readonly", "-nobrowse", "-mountpoint", str(mount), str(asset))
            try:
                app, = mount.glob("*/VICE.app")
                unpacked = work / "unpacked"
                shutil.copytree(app.parent, unpacked, symlinks=True)
            finally:
                run("hdiutil", "detach", "-force", str(mount))
            app = unpacked / "VICE.app"
            run("codesign", "--verify", "--deep", "--strict", str(app))
            smoke(unpacked, app / "Contents/Resources/bin")
        else:
            parser.error(f"cannot smoke {asset.name} on {platform.system()}")


if __name__ == "__main__":
    main()
