# Windows SDL2 bindist: `SDL3.dll` missing with sdl2-compat (`make-bindist_win32.sh`)

A packaging bug in stock VICE, found while making the Windows release zips of this
fork, with a standalone fix for upstream:
[`bindist-sdl2-compat-sdl3.patch`](bindist-sdl2-compat-sdl3.patch).

| | |
|---|---|
| File | `vice/src/arch/sdl/make-bindist_win32.sh` (run by `make bindist` and `make bindistzip`) |
| Cause | outside VICE: MSYS2's `SDL2` package is now `sdl2-compat` (2.32.74 here), SDL2's API implemented on SDL3 |
| Patch base | trunk r46417 (this repository's `main`) |
| Fixed in this fork | commit `f245f778c8` on `hardsid-usb` |
| Affects | the SDL2 port's Windows bindist, native (MSYS2) and cross builds, whenever the SDL2 it's built against is sdl2-compat. Not the GTK3 port, which doesn't use SDL |

## Symptom

`make bindistzip` succeeds and the zip looks complete, but every emulator in it
stops at start-up with a message box, titled "Error":

    Failed loading SDL3 library.

No window opens and no log is written. On the build machine the same `.exe` works
from the build tree, because there `SDL3.dll` is on the `PATH`
(`/ucrt64/bin`), so the problem only shows once the zip is unpacked somewhere else.

Seen with MSYS2 UCRT64 (2026-11), `mingw-w64-ucrt-x86_64-sdl2-compat 2.32.74-5` and
`mingw-w64-ucrt-x86_64-sdl3 3.4.20-1`.

## Cause

`sdl2-compat` is a `SDL2.dll` that provides the SDL2 API and forwards it to SDL3.
It doesn't link against SDL3: it opens `SDL3.dll` at run time with `LoadLibrary()`.
So `SDL3.dll` is in no import table: not in `x64sc.exe`'s, not in `SDL2.dll`'s.

The bindist script finds the DLLs to bundle by walking import tables:

- native (MSYS2): `ntldd -R $BINDIST_DIR/x64sc.exe`;
- cross: `$OBJDUMP -p` on `x64sc.exe`, then on each DLL copied (`get_dll_deps`).

Both find `SDL2.dll` and neither can find `SDL3.dll`, which is left out.

## Fix

After the DLLs are copied: if the bundled `SDL2.dll` names `SDL3.dll` (sdl2-compat
does, for its `LoadLibrary()` call; a real SDL2 doesn't), copy `SDL3.dll` from the
directory `SDL2.dll` came from, with its own dependencies (`ntldd -R` natively,
`get_dll_deps` when cross-building). If it isn't there, stop with an error: a
bindist that can't start is worse than none.

```sh
if test -e $BINDIST_DIR/SDL2.dll && grep -q -a "SDL3.dll" $BINDIST_DIR/SDL2.dll; then
  if test -n "$sdl2dir" -a -e "$sdl2dir/SDL3.dll"; then
    echo "SDL2.dll is sdl2-compat, copying SDL3.dll from $sdl2dir"
    cp $sdl2dir/SDL3.dll $BINDIST_DIR
    ...
```

`sdl2dir` is taken from the list of DLLs each branch copied, so it's MSYS2's
`$MINGW_PREFIX/bin` natively, or whichever of the cross toolchain's directories
`SDL2.dll` was found in. A build against a real SDL2 is not affected: the `grep`
doesn't match and nothing changes.

## Checked

- Native, MSYS2 UCRT64: the SDL2 bindist of this fork, from `make bindist` with the
  fix, has exactly the files of the zip that had `SDL3.dll` added by hand (91
  files), and its `x64sc` starts and runs (`-limitcycles`), with the HardSID USB
  engine too. Without the fix: the error above.
- Cross branch: not run on a cross toolchain (none here). Its part of the script
  was run on its own, with the real `SDL2.dll` and `SDL3.dll` in a stand-in
  sysroot: `SDL3.dll` copied and `get_dll_deps` called; with `SDL3.dll` taken
  away, the error and exit status 1.
- `sh -n` on the script; `git apply --check` and `patch -p1 --dry-run` succeed on
  this repository's `main` (trunk r46417).

## Applying the patch

The patch is against trunk r46417, with paths from the trunk root
(`vice/src/arch/sdl/make-bindist_win32.sh`):

```sh
# SVN working copy of trunk
svn patch bindist-sdl2-compat-sdl3.patch
# or
patch -p1 < bindist-sdl2-compat-sdl3.patch

# git mirror
git am bindist-sdl2-compat-sdl3.patch     # with the message
git apply bindist-sdl2-compat-sdl3.patch  # without it
```

## The same on macOS

Homebrew's `sdl2` is sdl2-compat too, and the macOS bundle script had the same gap
(`libSDL3` not bundled). That was fixed in this fork earlier, in commit
`9ef20079dc` ("macOS bindist: bundle libSDL3 when libSDL2 is sdl2-compat"). This
patch is the Windows counterpart, and the two can go upstream together.

## Other ways around it

- Build against a real SDL2 (for example SDL's own 2.x MinGW development package)
  instead of MSYS2's `SDL2`.
- Copy `SDL3.dll` into the bindist by hand, as was done for the first zips.

## Two more things the current MSYS2 needed

Not part of the patch, but they'll meet anyone following
`doc/building/Windows-MinGW-GTK3-Howto.txt` today:

- The MINGW64 repository no longer has `libusb`, `xa65` or `libieee1284`; the
  release zips of this fork were built in UCRT64 (`mingw-w64-ucrt-x86_64-*`), which
  the bindist scripts handle as they are (`$MINGW_PREFIX`).
- `base-devel` no longer brings `flex` and `bison`, and `configure` also wants
  `dos2unix`, `iconv` and `texinfo` (`makeinfo`) from the MSYS repository, and
  `libpcap` (for the headers) with `--enable-ethernet`.

The investigation and the patch were done with Claude Opus 5.5 (Anthropic) in
Claude Code, together with the author.
