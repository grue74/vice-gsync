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
    for name in ("x64", "x64sc", "vsid"):
        run(*prefix, str(binaries / name), "--version", cwd=directory)


# Ref: https://svn.code.sf.net/p/vice-emu/code/testprogs/SID (busvalue, osc3-wave0); each exits 0 via -debugcart
# when the SID reads match the chosen engine. The testbench runs every test with -warp.
SID_READS_IN_WARP = {"busvalue.prg": 5500000, "osc3-wave0.prg": 15000000}


def sid_reads_in_warp(directory, binaries):
    testprogs = Path(__file__).resolve().with_name("testprogs")
    for name, cycles in SID_READS_IN_WARP.items():
        run("xvfb-run", "-a", str(binaries / "x64sc"), "-default", "-warp", "-debugcart", "-console",
            "-sounddev", "dummy", "-limitcycles", str(cycles), str(testprogs / name), cwd=directory)


def check_metal_library(library, work):
    renderer = Path(__file__).resolve().parents[2] / "src/arch/gtk3"
    probe = work / "metal-library-test"
    run("xcrun", "--sdk", "macosx", "clang", "-fblocks", "-DVICE_METAL_TEST",
        "-DGL_SILENCE_DEPRECATION", "-Wall", "-Wextra", "-Werror", f"-I{renderer}",
        str(renderer / "tests/metal_crt.m"), str(renderer / "metal_renderer_macos.m"),
        "-framework", "Cocoa", "-framework", "Metal", "-framework", "QuartzCore",
        "-framework", "OpenGL", "-o", str(probe))
    run(str(probe), "--library-only", str(library))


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
            sid_reads_in_warp(directory, directory / "bin")
        elif asset.name.endswith(".tar.gz") and platform.system() == "Darwin":
            run("tar", "-xzf", str(asset), "-C", str(work))
            app, = work.glob("*/VICE.app")
            run("codesign", "--verify", "--deep", "--strict", str(app))
            smoke(work, app / "Contents/Resources/bin")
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
            metallib = app / "Contents/Resources/share/vice/Metal/vice.metallib"
            if not metallib.is_file() or metallib.stat().st_size == 0:
                raise RuntimeError("package is missing its prebuilt Metal shaders")
            check_metal_library(metallib, work)
            run("codesign", "--verify", "--deep", "--strict", str(app))
            smoke(unpacked, app / "Contents/Resources/bin")
        else:
            parser.error(f"cannot smoke {asset.name} on {platform.system()}")


if __name__ == "__main__":
    main()
