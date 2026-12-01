# macOS packaging inherited a development linker path

The first local GTK3 package build compiled, then the shared packager failed
while resolving `@rpath/libunwind.1.dylib`. The shell's `LDFLAGS` selected the
Homebrew LLVM C++ runtime instead of the system runtime.

Repeating the same build with only `LDFLAGS` cleared produced the ad-hoc-signed
DMG. Its packaged `x64sc` and `vsid` returned VICE 3.10 with `--version`, and
`codesign --verify --deep --strict` accepted the packaged `VICE.app`.
`vice/build/github-actions/package-gtk3.py::macos` now clears this linker override
for release packaging.

This establishes version-only packaging on the build machine, not graphics,
audio, or compatibility with older macOS releases. The shared packager's library
resolution for arbitrary custom LLVM installations was not changed or verified.

A direct-from-mounted smoke also once left the read-only volume busy at detach;
no open file was found by a subsequent `lsof` probe, so its cause stayed unproven.
`smoke-package.py` copies the bundle out and detaches its exact read-only mount
before executing the copied binaries. That path passed the same signature and
version checks.
