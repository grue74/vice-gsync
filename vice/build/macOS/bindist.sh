#!/bin/bash
set -euo pipefail

function err {
    >&2 echo -e "$@"
    >&2 echo
    exit 1
}

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    err "Usage:\n\t$(basename "$0") <path to VICE source> [--ad-hoc]"
fi

SOURCE="$1"
AD_HOC=false
if [ "$#" -eq 2 ]; then
    [ "$2" = --ad-hoc ] || err "Unknown option: $2"
    AD_HOC=true
fi

if [ ! -d "$SOURCE" ]; then
    err "$SOURCE is not a directory"
fi
if [ -z "${DEPS_PREFIX:-}" ]; then
    err "Missing env DEPS_PREFIX. Set to something like /opt/homebrew, /usr/local, or /opt/local"
fi
if $AD_HOC; then
    export CODE_SIGN_ID="-"
elif [ -z "${CODE_SIGN_ID:-}" ]; then
    err "Missing env CODE_SIGN_ID. Set to something like 'Developer ID Application: <NAME> (<ID>)', try $ security find-identity -v -p codesigning"
fi
if ! $AD_HOC && [ -z "${APPLE_ID_EMAIL:-}" ]; then
    err "Missing env APPLE_ID_EMAIL. Set to your apple ID email address"
fi
if ! $AD_HOC && [ -z "${APPLE_TEAM_ID:-}" ]; then
    err "Missing env APPLE_TEAM_ID. Get it from https://developer.apple.com/account#MembershipDetailsCard"
fi
if ! $AD_HOC && [ -z "${APPLE_NOTARISATION_PASSWORD:-}" ]; then
    err "Missing env APPLE_NOTARISATION_PASSWORD. NOT YOUR APPLE ID PASSWORD. Refer to https://support.apple.com/en-us/102654"
fi

cd "$SOURCE"
SOURCE="$(pwd)"
OUTPUT_DIR="${BINDIST_OUTPUT_DIR:-$SOURCE}"
mkdir -p "$OUTPUT_DIR"
OUTPUT_DIR=$(cd "$OUTPUT_DIR" && pwd)

if [ ! -f configure ]; then
    ./autogen.sh
fi

BUILD_DIR=$(mktemp -d)
trap 'rm -rf "$BUILD_DIR"' EXIT
cd "$BUILD_DIR"
echo "Build Dir: $BUILD_DIR"

#
# Notarisation utility
#

function notarise {
    xcrun notarytool submit \
        --apple-id "$APPLE_ID_EMAIL" \
        --password "$APPLE_NOTARISATION_PASSWORD" \
        --team-id "$APPLE_TEAM_ID" \
        --wait \
        "$1"

    xcrun stapler staple "$1"
}

#
# Build flags
#

BUILD_FLAGS=(
    --enable-x64 \
    --disable-arch \
    --disable-html-docs \
    --enable-cpuhistory \
    --enable-ethernet \
    --enable-midi \
    --enable-parsid \
    --with-fastsid \
    --with-flac \
    --with-gif \
    --with-lame \
    --with-libcurl \
    --with-png \
    --with-resid \
    --with-vorbis \
    --enable-macos-minimum-version=12.0
)
if $AD_HOC; then
    BUILD_FLAGS+=(--enable-option-checking=fatal --disable-pdf-docs)
else
    BUILD_FLAGS+=(--enable-option-checking --enable-pdf-docs)
fi

THREADS=${BUILD_JOBS:-$(sysctl -n hw.ncpu)}

#
# GTK3 build
#

mkdir gtk3
cd gtk3

"$SOURCE/configure" --enable-gtk3ui "${BUILD_FLAGS[@]}"

make -j "$THREADS"
make bindistzip
if ! $AD_HOC; then
    notarise ./*.dmg
fi
mv ./*.dmg "$OUTPUT_DIR"
cd ..

#
# SDL2 build
#

if ! $AD_HOC; then
    mkdir sdl2
    cd sdl2

    "$SOURCE/configure" --enable-sdl2ui "${BUILD_FLAGS[@]}"

    make -j "$THREADS"
    make bindistzip
    notarise ./*.dmg
    mv ./*.dmg "$OUTPUT_DIR"
    cd ..
fi

echo
echo "Looks like it worked."

cd "$SOURCE"
