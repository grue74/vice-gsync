#!/bin/bash
#
# build.sh - build the GTK3 VICE of vice-gsync on Windows (MSYS2 MINGW64)
#
# Normally started by build.cmd next to it, which opens the MSYS2 MINGW64
# shell. Run it after cloning and again after every `git pull`: it runs
# autogen.sh when the generated build files are missing or older than their
# sources, configures in vice/out/windows (with the options of the releases),
# builds and makes a ready-to-run folder with all DLLs (`make bindist`).
#
# usage: build.cmd [options] [-- extra configure options]
#
#   --deps          install the MSYS2 build packages first (pacman)
#   --no-dist       build only (no ready-to-run folder)
#   --clean         start from an empty build folder (reconfigure everything)
#   --name NAME     folder name suffix: GTK3VICE-3.10-NAME-win64 (default: local)
#   --jobs N        parallel compile jobs (default: number of CPUs)
#   -h, --help      this text
#
# The result: vice/out/windows/GTK3VICE-3.10-local-win64/bin/x64sc.exe
# (the folder is made again on every build: don't run VICE from it while
# building; copy it elsewhere to keep a build).

set -eu

here=$(cd "$(dirname "$0")" && pwd)
vice=$(cd "$here/../.." && pwd)                 # the vice/ folder
builddir="$vice/out/windows"
dist=yes
deps=no
clean=no
name=local
jobs=$(nproc 2>/dev/null || echo 4)
extra=()

# MSYS2 packages: tools, the MINGW64 libraries VICE needs, and the optional
# ones the releases use (MP3, FLAC, Vorbis, GIF, HardSID USB / USBSID-Pico)
pkg_tools="autotools base-devel zip unzip p7zip dos2unix"
pkg_mingw="mingw-w64-x86_64-gcc mingw-w64-x86_64-gtk3 mingw-w64-x86_64-glew
  mingw-w64-x86_64-curl mingw-w64-x86_64-xa65 mingw-w64-x86_64-icoutils
  mingw-w64-x86_64-ntldd mingw-w64-x86_64-pkgconf mingw-w64-x86_64-flac
  mingw-w64-x86_64-giflib mingw-w64-x86_64-lame mingw-w64-x86_64-libvorbis
  mingw-w64-x86_64-mpg123 mingw-w64-x86_64-libusb"

usage() {
    sed -n '3,22p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
    case "$1" in
        --deps) deps=yes ;;
        --no-dist) dist=no ;;
        --clean) clean=yes ;;
        --name) name=$2; shift ;;
        --jobs) jobs=$2; shift ;;
        -h|--help) usage; exit 0 ;;
        --) shift; extra=("$@"); break ;;
        *) echo "build.sh: unknown option '$1' (see --help)" >&2; exit 2 ;;
    esac
    shift
done

step() {
    printf '\n=== %s\n' "$*"
}

# the MINGW64 shell of MSYS2 is needed: Git Bash or the MSYS shell make a
# build without GTK's runtime files (VICE then fails to start)
if [ "${MSYSTEM:-}" != "MINGW64" ]; then
    echo "Run this in the MSYS2 MINGW64 shell (build.cmd does that), not in '${MSYSTEM:-another shell}'." >&2
    exit 1
fi

# --- 1. packages -------------------------------------------------------------

if [ "$deps" = yes ]; then
    step "Installing the MSYS2 build packages"
    # shellcheck disable=SC2086
    pacman -S --noconfirm --needed $pkg_tools $pkg_mingw
fi

# --- 2. tools check ------------------------------------------------------------

step "Checking the tools"
missing=""
for t in autoconf automake make gcc g++ pkg-config flex zip; do
    command -v "$t" >/dev/null 2>&1 || missing="$missing $t"
done
# the 6502 assembler is called xa or xa65 (configure takes either)
if ! command -v xa >/dev/null 2>&1 && ! command -v xa65 >/dev/null 2>&1; then
    missing="$missing mingw-w64-x86_64-xa65"
fi
if ! command -v byacc >/dev/null 2>&1 && ! command -v yacc >/dev/null 2>&1 \
   && ! command -v bison >/dev/null 2>&1; then
    missing="$missing bison"
fi
if command -v pkg-config >/dev/null 2>&1; then
    pkg-config --exists gtk+-3.0 || missing="$missing mingw-w64-x86_64-gtk3"
    pkg-config --exists glew || missing="$missing mingw-w64-x86_64-glew"
fi
if [ -n "$missing" ]; then
    echo "Missing:$missing"
    echo "Run build.cmd --deps (or install them with pacman)."
    exit 1
fi
if ! pkg-config --exists libusb-1.0; then
    echo "Note: libusb not found: HardSID USB and USBSID-Pico support will be left out"
    echo "      (pacman -S mingw-w64-x86_64-libusb, or build.cmd --deps)."
fi
echo "ok"

# --- 3. autogen (generated files missing or out of date) ------------------------

need_autogen=no
if [ ! -x "$vice/configure" ]; then
    need_autogen=yes
elif [ "$vice/configure.ac" -nt "$vice/configure" ] || [ "$vice/autogen.sh" -nt "$vice/configure" ]; then
    need_autogen=yes
elif [ -n "$(find "$vice" -name Makefile.am -newer "$vice/configure" \
                  -not -path "$vice/out/*" -print -quit)" ]; then
    need_autogen=yes
fi
if [ "$need_autogen" = yes ]; then
    step "Running autogen.sh (generates configure)"
    (cd "$vice" && ./autogen.sh)
    clean=yes
else
    step "autogen.sh not needed (configure is up to date)"
fi

# --- 4. configure ------------------------------------------------------------------

if [ "$clean" = yes ] && [ -d "$builddir" ]; then
    step "Emptying $builddir"
    rm -rf "$builddir"
fi
mkdir -p "$builddir"
# the options of the vice-gsync releases (FORK-CHANGES section 7)
opts="--enable-gtk3ui --enable-x64 --disable-html-docs --disable-arch --with-libcurl"
opts="$opts --with-flac --with-vorbis --enable-midi --enable-ethernet --with-gif"
opts="$opts --with-mpg123 --with-fastsid"
if pkg-config --exists libmp3lame 2>/dev/null || [ -f /mingw64/include/lame/lame.h ]; then
    opts="$opts --with-lame --with-static-lame"
fi
if pkg-config --exists libusb-1.0; then
    opts="$opts --enable-hardsidusb"
fi
opts="$opts ${extra[*]:-}"
if [ ! -f "$builddir/Makefile" ] || [ "$(cat "$builddir/.build-sh-options" 2>/dev/null)" != "$opts" ]; then
    step "Configuring in $builddir"
    echo "configure $opts"
    # shellcheck disable=SC2086
    (cd "$builddir" && "$vice/configure" $opts)
    echo "$opts" > "$builddir/.build-sh-options"
else
    step "Already configured (make updates the build files itself when needed)"
fi

# --- 5. build ------------------------------------------------------------------

step "Building with $jobs jobs"
make -C "$builddir" -j"$jobs"

# --- 6. ready-to-run folder ------------------------------------------------------

if [ "$dist" = yes ]; then
    folder="GTK3VICE-3.10-$name-win64"
    step "Making $folder (VICE with its DLLs and data)"
    make -C "$builddir" bindist VICE_VERSION="3.10-$name"
    step "Done"
    echo "Run:  $(cygpath -w "$builddir/$folder/bin/x64sc.exe")"
else
    step "Done (no ready-to-run folder: --no-dist)"
fi
