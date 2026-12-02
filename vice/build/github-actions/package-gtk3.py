#!/usr/bin/env python3
import argparse
import os
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "vice"
LINUX_DEPS = (
    "autoconf automake build-essential pkg-config byacc file flex xa65 gawk texinfo xvfb xauth "
    "libgtk-3-dev libglew-dev libpulse-dev libasound2-dev libpng-dev "
    "libusb-1.0-0-dev libcurl4-openssl-dev libevdev-dev libgif-dev "
    "libmpg123-dev libmp3lame-dev libvorbis-dev libflac-dev autoconf-archive"
).split()
MACOS_DEPS = (
    "autoconf automake bison glew gtk+3 pkgconf xa flac giflib lame "
    "libvorbis libpng libusb dos2unix librsvg adwaita-icon-theme"
).split()


def run(*args, cwd=ROOT, env=None):
    print("+", *args, flush=True)
    subprocess.run(args, cwd=cwd, env=env, check=True)


def version():
    configure = (SOURCE / "configure.ac").read_text()
    parts = [
        re.search(rf"m4_define\(vice_version_{part}, (\d+)\)", configure)[1]
        for part in ("major", "minor", "build")
    ]
    return ".".join(parts[:2] if parts[2] == "0" else parts)


def linux(output, name, jobs):
    with tempfile.TemporaryDirectory(prefix="vice-package-") as temporary:
        work = Path(temporary)
        build = work / "build"
        build.mkdir()
        run("bash", "./autogen.sh", cwd=SOURCE)
        run(
            str(SOURCE / "configure"), "--prefix=/usr", "--enable-gtk3ui", "--enable-x64",
            "--enable-option-checking=fatal", "--disable-arch",
            "--disable-html-docs", "--disable-pdf-docs", "--with-fastsid",
            "--enable-midi", cwd=build,
        )
        run("make", f"-j{jobs}", cwd=build)
        stage = work / "stage"
        run("make", f"DESTDIR={stage}", "install-strip", cwd=build)
        package = work / name
        (stage / "usr").rename(package)
        binaries = package / "bin"
        real_binaries = package / "libexec" / "vice"
        real_binaries.mkdir(parents=True)
        for binary in sorted(binaries.iterdir()):
            binary.rename(real_binaries / binary.name)
            binary.write_text(
                '#!/bin/sh\nset -eu\n'
                'root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)\n'
                'export VICE_DATADIR="$root/share/vice"\n'
                f'exec "$root/libexec/vice/{binary.name}" "$@"\n'
            )
            binary.chmod(0o755)
        for document in ("README.md", "FORK-CHANGES.md"):
            shutil.copy2(ROOT / document, package)
        shutil.copy2(SOURCE / "COPYING", package)
        distro = Path("/etc/os-release").read_text()
        runtime = (
            "libgtk-3-0t64 libglew2.2 libpulse0 libasound2t64 libpng16-16t64 "
            "libusb-1.0-0 libcurl4t64 libevdev2 libgif7 libmpg123-0t64 "
            "libmp3lame0 libvorbisfile3 libvorbisenc2 libflac12t64"
            if 'ID=ubuntu' in distro else
            "libgtk-3-0 libglew2.2 libpulse0 libasound2 libpng16-16 "
            "libusb-1.0-0 libcurl4 libevdev2 libgif7 libmpg123-0 "
            "libmp3lame0 libvorbisfile3 libvorbisenc2 libflac12"
        )
        (package / "BUILD-OS.txt").write_text(distro)
        (package / "RUNNING.txt").write_text(
            "Built for the exact Linux distribution release in BUILD-OS.txt.\n"
            "Other releases are unverified and may lack the required library SONAMEs.\n"
            "Install runtime libraries with your distribution package manager:\n"
            f"sudo apt-get install {runtime}\n"
            "Unpack anywhere, then run ./bin/x64sc or ./bin/vsid.\n"
            "Check packaging without opening a window: ./bin/x64sc --version\n"
        )
        with tarfile.open(output / f"{name}.tar.gz", "w:gz") as archive:
            archive.add(package, arcname=name)
        return output / f"{name}.tar.gz"


def macos_archive(image):
    archive_path = image.with_suffix(".tar.gz")
    with tempfile.TemporaryDirectory(prefix="vice-archive-") as temporary:
        mount = Path(temporary) / "mount"
        run("hdiutil", "attach", "-readonly", "-nobrowse", "-mountpoint", str(mount), str(image))
        try:
            app, = mount.glob("*/VICE.app")
            with tarfile.open(archive_path, "w:gz") as archive:
                archive.add(app, arcname=f"{image.stem}/VICE.app")
        finally:
            run("hdiutil", "detach", str(mount))
    return archive_path


def macos(output, name, jobs):
    bison_bin = Path(subprocess.check_output(["brew", "--prefix", "bison"], text=True).strip()) / "bin"
    env = {
        **os.environ,
        "PATH": os.pathsep.join([str(bison_bin), os.environ["PATH"]]),
        "DEPS_PREFIX": subprocess.check_output(["brew", "--prefix"], text=True).strip(),
        "BINDIST_OUTPUT_DIR": str(output),
        "BUILD_JOBS": str(jobs),
        "LDFLAGS": "",
    }
    run("bash", str(SOURCE / "build/macOS/bindist.sh"), str(SOURCE), "--ad-hoc", env=env)
    images = list(output.glob("*.dmg"))
    if len(images) != 1:
        raise RuntimeError(f"expected one macOS image, found {images}")
    images[0].rename(output / f"{name}.dmg")
    return output / f"{name}.dmg"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("output", type=Path)
    parser.add_argument("--install-deps", action="store_true")
    parser.add_argument("--jobs", type=int, default=2)
    args = parser.parse_args()
    system = platform.system()
    arch = {"arm64": "arm64", "aarch64": "arm64", "x86_64": "amd64"}[platform.machine()]
    if system not in ("Linux", "Darwin"):
        parser.error(f"unsupported system: {system}")
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    if args.install_deps:
        if system == "Darwin":
            run("brew", "install", *MACOS_DEPS)
        else:
            sudo = [] if os.geteuid() == 0 else ["sudo", "-n"]
            apt = [*sudo, "apt-get", "-o", "DPkg::Lock::Timeout=300", "-o", "Acquire::Retries=3"]
            run(*apt, "update")
            run(*apt, "install", "-y", "--no-install-recommends", *LINUX_DEPS)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    sha = subprocess.check_output(["git", "rev-parse", "--short=7", "HEAD"], cwd=ROOT, text=True).strip()
    name = f"vice-gsync-{version()}-{'macos' if system == 'Darwin' else 'linux'}-{arch}-{sha}"
    asset = (macos if system == "Darwin" else linux)(output, name, args.jobs)
    run(sys.executable, str(Path(__file__).with_name("smoke-package.py")), str(asset))
    if system == "Darwin":
        archive = macos_archive(asset)
        run(sys.executable, str(Path(__file__).with_name("smoke-package.py")), str(archive))


if __name__ == "__main__":
    main()
