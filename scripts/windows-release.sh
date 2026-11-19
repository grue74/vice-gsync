#!/usr/bin/env bash
#
# Builds VICE's Windows release zips, with HardSID USB support, from the
# commit checked out (HEAD):
#
#     GTK3VICE-<version>-win64-hardsid-unofficial-<date>.zip
#     SDL2VICE-<version>-win64-hardsid-unofficial-<date>.zip
#
# Run it in an "MSYS2 UCRT64" shell. Set MSYS2 up first with
# scripts/windows-setup-msys2.ps1.
#
# Usage: scripts/windows-release.sh [-o <out dir>] [-d <date>] [-w <work dir>] [GTK3] [SDL2]
#
#   -o  where the zips go (default: dist/ at the top of the repository)
#   -d  date in the names (default: today, YYYYMMDD)
#   -w  build directory (default: /tmp/vice-win-release; emptied first)
#   UIs to build (default: both)
#
# What it does, per UI, like VICE's release workflow (.github/workflows/
# make-release.yml and vice/build/github-actions/build-msys2.sh):
#
#   - exports HEAD's vice/ with git archive, with LF line endings (with
#     core.autocrlf=true a checkout has CRLF, which breaks VICE's generator
#     scripts);
#   - autogen.sh, then configure with the release options from
#     build/github-actions/build-shared.sh, plus --enable-hardsidusb (and
#     stops if configure doesn't report HardSID USB support);
#   - make, make bindist (src/arch/*/make-bindist_win32.sh);
#   - renames the bindist directory to the zip's name and zips it as the
#     bindist script does (zip -r -9).
#
# Only committed changes are built: commit (or stash) first.

set -o errexit
set -o nounset
set -o pipefail

repo=$(cd "$(dirname "$0")/.." && pwd)
out="$repo/dist"
date=$(date +%Y%m%d)
work=/tmp/vice-win-release
uis=()

while [ $# -gt 0 ]; do
    case "$1" in
        -o) out=$2; shift 2 ;;
        -d) date=$2; shift 2 ;;
        -w) work=$2; shift 2 ;;
        GTK3|SDL2) uis+=("$1"); shift ;;
        -h|--help) sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Unknown argument: $1 (see --help)" >&2; exit 1 ;;
    esac
done
[ ${#uis[@]} -gt 0 ] || uis=(GTK3 SDL2)

if [ "${MSYSTEM:-}" != "UCRT64" ]; then
    echo "Run this in an MSYS2 UCRT64 shell (MSYSTEM is '${MSYSTEM:-}')." >&2
    exit 1
fi
for t in git gcc make zip ntldd pkg-config; do
    command -v $t >/dev/null || { echo "Missing $t: run scripts/windows-setup-msys2.ps1." >&2; exit 1; }
done
# --ignore-cr-at-eol: MSYS2's git doesn't read the Windows git's config, so
# with core.autocrlf=true there, every CRLF file would look modified here
if ! git -C "$repo" diff --quiet --ignore-cr-at-eol HEAD -- vice; then
    echo "Note: vice/ has uncommitted changes; they are not in the build (HEAD is)." >&2
fi

commit=$(git -C "$repo" rev-parse --short HEAD)
jobs=$(nproc)
mkdir -p "$out"
out=$(cd "$out" && pwd)

for ui in "${uis[@]}"; do
    w="$work/$ui"
    echo "== $ui: $commit -> $w"
    rm -rf "${w:?}"
    mkdir -p "$w"
    git -C "$repo" -c core.autocrlf=false -c core.eol=lf archive HEAD vice | tar -x -C "$w"
    cd "$w/vice"

    # the release configure options ($ARGS) for this UI
    # shellcheck source=/dev/null
    source build/github-actions/build-shared.sh
    set_configure_options "$ui"
    ARGS="$ARGS --enable-hardsidusb"

    echo "   autogen"
    ./autogen.sh > autogen.log 2>&1 || { tail -20 autogen.log; exit 1; }
    echo "   configure"
    # shellcheck disable=SC2086
    ./configure $ARGS > configure.log 2>&1 || { tail -30 configure.log; exit 1; }
    # the check's own line: the summary at the end leaves HardSID USB (and
    # MIDI, USBSID-Pico) out for the SDL ports on Windows
    grep -q "^checking for HardSID USB support... yes" configure.log \
        || { echo "configure didn't enable HardSID USB:"; grep -i hardsid configure.log; exit 1; }
    echo "   make -j$jobs"
    make -j"$jobs" -s > make.log 2>&1 || { grep -n -i -B2 -A6 "error" make.log | tail -40; exit 1; }
    echo "   make bindist"
    make bindist > bindist.log 2>&1 || { tail -30 bindist.log; exit 1; }

    dist=$(ls -d "${ui}VICE-"*-win64 2>/dev/null | head -1)
    [ -n "$dist" ] || { echo "No ${ui}VICE-*-win64 directory after make bindist." >&2; exit 1; }
    name="$dist-hardsid-unofficial-$date"
    rm -rf "${name:?}"
    mv "$dist" "$name"
    rm -f "$out/$name.zip"
    zip -r -9 -q "$out/$name.zip" "$name"
    echo "   $out/$name.zip"
done

echo
echo "Built from $commit:"
(cd "$out" && sha256sum -- *-hardsid-unofficial-"$date".zip)
