#!/bin/bash
#
# build.sh - build (and install) the GTK3 VICE of vice-gsync on Linux
#
# Run it after cloning and again after every `git pull`: it runs autogen.sh
# when the generated build files are missing or older than their sources,
# configures in vice/out/linux (not in the source tree) and builds.
#
# usage: vice/build/linux/build.sh [options] [-- extra configure options]
#
#   --deps          install the build packages first (Debian / Ubuntu / Mint:
#                   apt-get, asks for your sudo password); other distributions
#                   get the list of what to install
#   --prefix DIR    install into DIR (default: ~/.local, no root needed)
#   --no-install    build only; run the emulators from the build folder
#   --clean         start from an empty build folder (reconfigure everything)
#   --jobs N        parallel compile jobs (default: number of CPUs)
#   -h, --help      this text
#
# Examples:
#   vice/build/linux/build.sh --deps        first build on Ubuntu
#   vice/build/linux/build.sh               after `git pull`
#   vice/build/linux/build.sh -- --enable-x64 --enable-ethernet

set -eu

here=$(cd "$(dirname "$0")" && pwd)
vice=$(cd "$here/../.." && pwd)                 # the vice/ folder
builddir="$vice/out/linux"
prefix="$HOME/.local"
install=yes
deps=no
clean=no
jobs=$(nproc 2>/dev/null || echo 4)
extra=()

# Debian / Ubuntu packages. Required: the first group; the second adds
# features (HardSID USB and USBSID-Pico need libusb, MIDI needs ALSA, ...).
apt_required="autoconf automake build-essential pkg-config byacc flex xa65 gawk
  texinfo libgtk-3-dev libglew-dev libpulse-dev libasound2-dev libpng-dev"
apt_optional="libusb-1.0-0-dev libcurl4-openssl-dev libevdev-dev libgif-dev
  libmpg123-dev libmp3lame-dev libvorbis-dev libflac-dev autoconf-archive"

usage() {
    sed -n '3,22p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
    case "$1" in
        --deps) deps=yes ;;
        --prefix) prefix=$2; shift ;;
        --no-install) install=no ;;
        --clean) clean=yes ;;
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

# --- 1. packages -------------------------------------------------------------

if [ "$deps" = yes ]; then
    step "Installing the build packages"
    if command -v apt-get >/dev/null 2>&1; then
        # shellcheck disable=SC2086
        sudo apt-get install -y $apt_required
        # optional ones one by one: a missing package (older release) is skipped
        for p in $apt_optional; do
            sudo apt-get install -y "$p" || echo "  (optional package $p not available, skipped)"
        done
    else
        echo "No apt-get here. Install the equivalents of these with your package manager:"
        echo "  required: $(echo $apt_required)"
        echo "  optional: $(echo $apt_optional)"
        echo "then run this script again without --deps."
        exit 1
    fi
fi

# --- 2. tools check ------------------------------------------------------------

step "Checking the tools"
missing=""
for t in autoconf automake make gcc g++ pkg-config flex; do
    command -v "$t" >/dev/null 2>&1 || missing="$missing $t"
done
# the 6502 assembler is called xa or xa65 (configure takes either)
if ! command -v xa >/dev/null 2>&1 && ! command -v xa65 >/dev/null 2>&1; then
    missing="$missing xa65"
fi
if ! command -v byacc >/dev/null 2>&1 && ! command -v yacc >/dev/null 2>&1 \
   && ! command -v bison >/dev/null 2>&1; then
    missing="$missing byacc"
fi
if command -v pkg-config >/dev/null 2>&1; then
    pkg-config --exists gtk+-3.0 || missing="$missing libgtk-3-dev"
    pkg-config --exists glew || missing="$missing libglew-dev"
fi
if [ -n "$missing" ]; then
    echo "Missing:$missing"
    echo "On Debian / Ubuntu: run this script with --deps (or install them yourself)."
    exit 1
fi
if command -v pkg-config >/dev/null 2>&1 && ! pkg-config --exists libusb-1.0; then
    echo "Note: libusb-1.0 development files not found: HardSID USB and USBSID-Pico"
    echo "      support will be left out (Ubuntu: libusb-1.0-0-dev)."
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
    clean=yes       # new configure: configure the build folder again
else
    step "autogen.sh not needed (configure is up to date)"
fi

# --- 4. configure ------------------------------------------------------------------

if [ "$clean" = yes ] && [ -d "$builddir" ]; then
    step "Emptying $builddir"
    rm -rf "$builddir"
fi
mkdir -p "$builddir"
# the options this configuration was made with: a change configures again
opts="--prefix=$prefix --enable-gtk3ui --with-fastsid --enable-midi --disable-html-docs --disable-pdf-docs ${extra[*]:-}"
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

# --- 6. install ----------------------------------------------------------------

if [ "$install" = yes ]; then
    step "Installing into $prefix"
    if [ -w "$prefix" ] || { [ ! -e "$prefix" ] && mkdir -p "$prefix" 2>/dev/null; }; then
        make -C "$builddir" install
    else
        sudo make -C "$builddir" install
    fi
    step "Done"
    echo "Run:  $prefix/bin/x64sc"
    case ":$PATH:" in
        *":$prefix/bin:"*) echo "      (or just x64sc: $prefix/bin is on your PATH)" ;;
        *) echo "      Add $prefix/bin to your PATH to start it as x64sc." ;;
    esac
else
    step "Done (not installed)"
    echo "Run:  $builddir/src/x64sc -directory $vice/data"
fi
