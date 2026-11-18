# 02 - VICE build system map for `libhardsidusb` / `--enable-hardsidusb`

Checkout: `/Users/nimda/projects/vice-hardsid-libusb/vice` (branch `hardsid-usb`, HEAD `c99863fe97`, on top of upstream `83095dcbf3`).
Git toplevel is the parent dir `/Users/nimda/projects/vice-hardsid-libusb` (upstream svn-mirror layout: `vice/` subdir + `.github/workflows/`).
All paths below are relative to `vice/` unless they start with `.github/`.

---

## 1. Language / compiler / style requirements

### 1.1 C standard and C++
- `configure.ac:205` `AC_PROG_CC([cc gcc clang])`, `:208` `AC_PROG_CC_C99`, `:209-210` hard error if no C99 compiler.
- `configure.ac:211-215`: `-std=c99` is deliberately **not** forced (commented out, "breaks some code depending on POSIX/BSD functions"). So C files compile in the compiler default mode (gnu17 for current gcc/clang). C99 is the floor; C11 features (e.g. `<stdatomic.h>`) work in practice but are not guaranteed by VICE policy.
- `configure.ac:218-219` `AC_PROG_CXX` + `AX_CXX_COMPILE_STDCXX([11], [noext], [mandatory])` - C++11 is mandatory and C++ is used in the tree (reSID, reSIDfp, `src/lib/libusbsiddrv/*.cpp`). So C++ is *allowed*, but our plan (C99 library) needs no C++ and avoids forcing `LINKCC='$(CXX)'` (`configure.ac:1912/1938/2009/2034/3364`, already CXX when reSID is on anyway).
- `configure.ac:221` `AC_PROG_OBJC` (macOS ObjC available; not needed - IOKit is a plain C API).

### 1.2 Warning flags (apply to everything compiled with `AM_CFLAGS = @VICE_CFLAGS@`, including `src/lib/*`)
`configure.ac:252-282` probes and adds (each only if the compiler accepts it):
```
-W -Wall -Wextra -Wformat -Wformat-signedness -Wformat-pedantic -Wformat-security -Wshadow
-Wpointer-arith -Wmissing-prototypes -Wstrict-prototypes -Wuninitialized
-Wmissing-field-initializers -Wunreachable-code -Wmacro-redefined
-Werror=implicit-function-declaration -Wundef -Wfatal-errors -fdiagnostics-absolute-paths
-Wshorten-64-to-32 -Wdiscarded-qualifiers -Wno-unknown-pragmas -Wunused-but-set-variable
```
`configure.ac:288-296` (default, unless `--enable-extra-warnings`): `-Wno-sign-compare -Wno-ignored-qualifiers -Wno-unused-parameter`.
Windows branch additionally `configure.ac:887-891`: `-Wall -Wno-unused-parameter -Wno-sign-compare`.
macOS: `configure.ac:1034-1035` `-Wno-deprecated-declarations` (useful: `kIOMasterPortDefault`, IOUSBLib deprecations won't warn), `:1024-1026` `-mmacosx-version-min=$enable_macos_minimum_version` (CI uses 15.0; default = SDK/host default, probed at `:1003-1011`).
Default optimisation `VICE_CFLAGS="-g -O3"` (`:45`), `-O0` with `--disable-optimization`.
Consequences for new code: every non-static function needs a prototype (`-Wmissing-prototypes`), `(void)` param lists (`-Wstrict-prototypes`), no `#if UNDEFINED_MACRO` (`-Wundef`), explicit casts for 64->32 narrowing on clang (`-Wshorten-64-to-32`), and the first warning aborts (`-Wfatal-errors`). Not `-Werror` globally.

### 1.3 Coding guidelines (`doc/coding-guidelines.txt`)
- `:27-29` **3rd party libraries in `src/lib/` do not have to follow the VICE code style** ("could be replaced/updated at any time"). So `src/lib/libhardsidusb` may keep its own style and its own platform detection (`__APPLE__`, `_WIN32`, `__linux__`) - important if the lib is shared with flipSID.
- For everything outside `src/lib` (i.e. `src/sid/hardsidusb.c`, `src/hardsidusb.h`, UI code):
  - `:175-176` no `//` comments, C comments only (also in C99 code).
  - `:182-184` 4-space indent, no tabs; `:190` no trailing whitespace; `:196-` ASCII only.
  - `:221-222` `<stdint.h>` types.
  - `:224-` K&R "cuddled" braces except function bodies; `:265`/`:318` always braces for if/for.
  - `:342-376` naming: `struct foo_s`, `typedef ... foo_t`, `enum foo_e`, `union foo_u`, uppercase macros/enum constants.
  - `:392-399` UI ifdef symbols only `USE_SDLUI USE_SDL2UI USE_GTK3UI USE_HEADLESSUI`.
  - `:403-422` OS symbols only `WINDOWS_COMPILE`, `UNIX_COMPILE` > `LINUX_COMPILE`/`MACOS_COMPILE`/`BSD_COMPILE`..., `BEOS_COMPILE`; never `_WIN32` etc. in VICE proper. Note: on macOS **both** `UNIX_COMPILE` and `MACOS_COMPILE` are defined (`configure.ac:3428` + `:1047`).
  - `:425-426`/`:456-470` arch-specific code belongs in `src/arch/shared`, platform ifdefs in common code need a justifying comment. => keeping all platform code inside `src/lib/libhardsidusb` keeps `src/sid/hardsidusb.c` ifdef-free (except `HAVE_HARDSIDUSB`).
  - `:437-444` header guards `VICE_*_H` (e.g. `VICE_HARDSIDUSB_H`).
  - `:480-488` Doxygen docblocks on public functions; document features in `doc/vice.texi`.

### 1.4 CI style check (`make stylecheck`, run in CI)
`Makefile.am:40-45` runs `build/github-actions/check-lastline.sh`, `check-spaces.sh`, `check-tabs.sh`. All three use `CHECK_PATH=./src/` and `PRUNE_PATH='./src/lib/*'`:
- tabs: `*.c *.h *.cc *.m` (not Makefile.am) - `check-tabs.sh:9`
- trailing spaces: `*.c *.h *.cc *.m Makefile.am` - `check-spaces.sh:9`
- last line newline: same set - `check-lastline.sh:12`
=> `src/lib/libhardsidusb/**` is exempt; `src/sid/hardsidusb.c`, `src/hardsidusb.h`, UI files and **every Makefile.am outside src/lib** must have no trailing spaces and end with newline (tabs in Makefile.am are fine/required).

---

## 2. configure.ac: existing SID-hardware / libusb / IOKit logic

### 2.1 Option registration (mandatory: CI uses `--enable-option-checking=fatal`)
- `m4/vice_args.m4:55-59` `VICE_ARG_ENABLE_LIST` = `AC_ARG_ENABLE` + appends to `vice_arg_enable_list`; `:120-163` `VICE_ARG_LIST_CHECK` rejects any `--enable-*/--disable-*/--with-*/--without-*` not in the lists (called at `configure.ac:3951`).
- Existing SID options `configure.ac:99-103`:
  ```
  VICE_ARG_ENABLE_LIST(catweasel, [  --enable-catweasel      enables CatWeasel (PCI/Zorro/Clockport SID card) support])
  VICE_ARG_ENABLE_LIST(hardsid,   [  --disable-hardsid       disables HardSID support])
  VICE_ARG_ENABLE_LIST(parsid,    [  --enable-parsid         enables ParSID support])
  ```
- libusb option `configure.ac:145-146`: `VICE_ARG_WITH_LIST(libusb, [  --without-libusb        disable libusb support [[default=no]]])`.
- **Quirk**: there is no `--enable-usbsid` option, yet the code tests `$enable_usbsid` (`:813`, `:836`, `:3075`). It is always empty => "not no" => USBSID is auto-enabled whenever libusb is found. Passing `--disable-usbsid` would be *rejected* by option checking. On Windows `--without-libusb` is **not honoured** (the Windows branch keys on `enable_usbsid`, `:813`).
- Whitespace in help strings is significant (2 spaces before option, column alignment; comment `:76-78`).

### 2.2 Summary variables
`configure.ac:440-512` initialises `*_SUPPORT="no "` (with trailing space!), e.g. `:464 HAVE_LIBUSB_SUPPORT="no "`, `:465 HAVE_USBSID_SUPPORT="no "`, `:466 HAVE_HARDSID_SUPPORT="no "`, `:458 HAVE_CATWEASELMKIII_SUPPORT`, `:475 HAVE_PARSID_SUPPORT`, `:455 HAS_HIDMGR_SUPPORT`. Summary print at `:3795-3802`:
```
if test x"$real_arch" = "xUnix" -o x"$real_arch" = "xOSX" -o x"$real_arch" = "xWin32"; then
    echo "MIDI support                 : $HAVE_MIDI_SUPPORT (--enable/disable-midi)"
    echo "USBSID-Pico support          : $HAVE_USBSID_SUPPORT"
fi
if test x"$real_arch" != "xOSX" -a x"$real_arch" != "xBeOS"; then
    echo "Catweasel MK3 support        : ..."
    echo "HardSID support              : $HAVE_HARDSID_SUPPORT (--enable/disable-hardsid)"
fi
```
and `:3900` `echo "libusb support : $HAVE_LIBUSB_SUPPORT (--with/-without-libusb)"`.
Note `real_arch` (`:3677-3697`): Linux/BSD = `Unix`, macOS = `OSX`, **Windows GTK3 = `Unix`** ("Win32-GTK3 (treated as Unix)"); Windows SDL never gets `Win32` either in current code paths. So the USBSID line is printed for all three relevant platforms.

### 2.3 Host detection (which branch runs where)
- `configure.ac:443-449` `is_unix=no is_unix_macosx=no is_unix_linux=no is_win32=no is_win32_gtk3=no is_beos=no`.
- `:674-677` (inside a `case "$host_os"` near BSD handling) `mingw32*) is_win32=yes`. => MSYS2/mingw builds (GTK3 and SDL) take the **Windows branch** at `:794`.
- `:1320-1327` GTK3 on mingw also sets `host_os=mingw32-gtk3; is_win32_gtk3=yes` and `LIBS="$LIBS -static-libgcc"`.
- `:977-981` darwin: `is_unix=yes is_unix_macosx=yes is_unix_x11=yes`; `:1047 AC_DEFINE(MACOS_COMPILE)`.
- `:1086-1094` other unix: `is_unix=yes`, linux: `AC_DEFINE(LINUX_COMPILE)`, `AM_CONDITIONAL(LINUX_COMPILE, true)`, `is_unix_linux=yes`.
- Automake conditionals for OS (`:3422-3466`): unix (incl. macOS): `UNIX_COMPILE=true`, `WINDOWS_COMPILE=false` (unless gtk3-win which never reaches here), `MACOS_COMPILE=true` only on mac. `is_win32`: `WINDOWS_COMPILE=true UNIX_COMPILE=false MACOS_COMPILE=false` (`:3447-3462`). `LINUX_COMPILE` default false `:521`.
- `PKG_PROG_PKG_CONFIG` + hard error if missing: `:555-559`.

### 2.4 Windows branch (`configure.ac:794-892`)
- `:803-808` global Windows libs:
  - x86_64: `LIBS="$LIBS -lwinmm -lntdll -ld2d1 -ld3d11 -lavrt -lws2_32"`
  - i686: `LIBS="$LIBS -lwinmm -lntdll -ld2d1 -ld3d11 -lavrt -lwsock32 -lmingwex -lmsvcrt"`
  => **winmm (timeBeginPeriod) and avrt are already linked on every Windows build**; `cfgmgr32` is not.
- libusb detection `:812-831`:
  ```
  if test x"$enable_usbsid" != "xno" ; then
    PKG_PROG_PKG_CONFIG
    WIN32_USBSID_HEADER_PRESENT=yes
    AC_CHECK_HEADERS(libusb-1.0/libusb.h,,[WIN32_USBSID_HEADER_PRESENT=no],)
    if test x"$WIN32_USBSID_HEADER_PRESENT" = "xyes"; then
      AC_CHECK_LIB(usb-1.0, libusb_init,[LIBS="-lusb-1.0 $LIBS"; USBSID_LIB_PRESENT=yes],,)
      if test x"$PKG_CONFIG" != "x" -a x"$USBSID_LIB_PRESENT" = "xyes"; then
        PKG_CHECK_MODULES(LIBUSB, [libusb-1.0], HAVE_LIBUSB_SUPPORT="yes")
        ...
          VICE_CFLAGS="$VICE_CFLAGS $LIBUSB_CFLAGS";
          VICE_CPPFLAGS="$VICE_CPPFLAGS $LIBUSB_CFLAGS";
  ```
- USBSID enable `:833-847`: `AM_CONDITIONAL(HAVE_USBSID, false)` then if libusb: `AC_DEFINE([HAVE_USBSID],,[Support for USBSID])`, `HAVE_USBSID_SUPPORT="yes"`, `AM_CONDITIONAL(HAVE_USBSID, true)`.
- `:849-852` legacy `HAVE_HARDSID` always defined on Windows unless `--disable-hardsid` (it is the `hardsid.dll` loader `src/arch/shared/hwsiddrv/hs-win32-dll.c`).

### 2.5 macOS branch (`configure.ac:983-1082`)
- `:1052-1054` `MAC_CCPFLAGS=""`, `MAC_LDFLAGS="-headerpad_max_install_names"`, `MAC_FRAMEWORKS="-framework CoreText -framework CoreServices -framework AppKit -framework CoreGraphics"`.
- `:1058-1075` MacPorts (`/opt/local`) and Homebrew (`/opt/homebrew` on arm64, `/usr/local` on x86) include (`-isystem`) and lib (`-L ... -Wl,-rpath,...`) paths.
- `:1077-1081` `CPPFLAGS/VICE_CPPFLAGS += MAC_CCPFLAGS`, `LDFLAGS/VICE_LDFLAGS += MAC_LDFLAGS`, **`LIBS="$LIBS $MAC_FRAMEWORKS"`** - this is how frameworks are linked globally. CoreServices is an umbrella that re-exports CoreFoundation, but IOKit is **not** in the global list.
- `:1269-1271`, `:1579-1582` OpenGL framework added the same way (`LIBS="$LIBS -framework OpenGL"`).
- `:2847-2885` CoreAudio/AudioToolbox/AudioUnit/CoreMIDI go via `SOUND_LIBS` / `LIBS` with `AC_TRY_LINK`.
- **IOKit precedent (joystick HID)** `:2249-2270`, only for GTK3 on mac (not SDL/headless):
  ```
  if test x"$is_unix_macosx" = "xyes" -a x"$enable_sdl1ui" != "xyes" -a x"$enable_sdl2ui" != "xyes" -a x"$enable_headlessui" != "xyes"; then
    if test x"$enable_hidmgr" != "xno" ; then
      AC_CHECK_HEADER(IOKit/hid/IOHIDManager.h,,)
      if test x"$ac_cv_header_IOKit_hid_IOHIDManager_h" = "xyes" ; then
        AC_MSG_CHECKING(whether we can link the (mac) IOHIDManager)
        old_LIBS="${LIBS}"
        LIBS="$LIBS -framework IOKit -framework CoreServices"
        AC_TRY_LINK([#include <IOKit/hid/IOHIDManager.h>],
                    [IOHIDManagerCreate(NULL,0)],
                    [AC_MSG_RESULT(yes);
                     JOY_LIBS="-framework IOKit -framework CoreServices";
                     HAS_HIDMGR_SUPPORT="yes";
                     JOYSTICK_DRIVERS="$JOYSTICK_DRIVERS joystick_osx.o";],
                    [AC_MSG_RESULT(no); LIBS=${old_LIBS}])
        LIBS="${old_LIBS}"
  ...
  AC_SUBST(JOY_LIBS)
  ```
  => pattern: test-link with a temporary `LIBS`, restore, export via a dedicated `AC_SUBST` variable that is put on the link line (`@JOY_LIBS@` in `emu_extlibs`). **SDL2/headless mac builds do not get IOKit today**, so hardsidusb must add it itself.
- `:1028-1036` `-Wno-deprecated-declarations` on mac.
- `:985-993` `ARFLAGS -S`, `RANLIB -no_warning_for_no_symbols` (empty archives OK).

### 2.6 Unix (Linux/BSD/macOS) branch for SID hw (`configure.ac:2898-3088`)
- `:2899 if test x"$is_unix" = "xyes"` - **runs on macOS too**.
- `:2901-2910` CPU gate: on non-x86 (`arm64` Macs, ARM Linux) `enable_parsid=no enable_hardsid=no enable_catweasel=no`. Our new variable must be a *different* name (`enable_hardsidusb`) and must not be placed inside this gate.
- `:2912-3049` legacy HardSID/ParSID/Catweasel (`linux/hardsid.h`, ioperm, libieee1284, pciutils).
- libusb detection `:3051-3070` (identical to Windows but keyed on `with_libusb`):
  ```
  if test x"$with_libusb" != "xno" ; then
    PKG_PROG_PKG_CONFIG
    UNIX_USBSID_HEADER_PRESENT=yes
    AC_CHECK_HEADERS(libusb-1.0/libusb.h,,[UNIX_USBSID_HEADER_PRESENT=no],)
    if test x"$UNIX_USBSID_HEADER_PRESENT" = "xyes"; then
      AC_CHECK_LIB(usb-1.0, libusb_init,[LIBS="-lusb-1.0 $LIBS"; USBSID_LIB_PRESENT=yes],,)
      if test x"$PKG_CONFIG" != "x" -a x"$USBSID_LIB_PRESENT" = "xyes"; then
        PKG_CHECK_MODULES(LIBUSB, [libusb-1.0], HAVE_LIBUSB_SUPPORT="yes")
        ... VICE_CFLAGS += $LIBUSB_CFLAGS; VICE_CPPFLAGS += $LIBUSB_CFLAGS
  ```
- USBSID enable `:3072-3086` (same as Windows).
- Facts about this libusb detection that matter for us:
  - **No minimum version** is requested (`PKG_CHECK_MODULES(LIBUSB, [libusb-1.0], ...)`).
  - Linking is via the **global `LIBS`** (`-lusb-1.0` from `AC_CHECK_LIB`), *not* `$(LIBUSB_LIBS)` (that is computed but unused). So every binary incl. c1541/tools gets `-lusb-1.0`.
  - `LIBUSB_CFLAGS` (typically `-I/usr/include/libusb-1.0`, `-I/opt/homebrew/include/libusb-1.0`, `-I/ucrt64/include/libusb-1.0`) goes into the **global** `VICE_CFLAGS`/`VICE_CPPFLAGS`, so `#include <libusb.h>` works everywhere (USBSID does exactly this: `src/lib/libusbsiddrv/USBSID.cpp:28`).
  - On macOS with Homebrew/MacPorts libusb installed, libusb is found and linked (for USBSID). Our macOS path must not *use* it (kernel panic risk, flipSID `docs/hardsid-bringup-log.md:230-256`), but its presence is harmless.
  - PKG_CHECK_MODULES has no "not found" action => it would `AC_MSG_ERROR` if header+lib are found but the `.pc` is not (edge case, existing behaviour).

### 2.7 pthread
- `configure.ac:1749-1754` `-pthread` is added to `VICE_CFLAGS/CXXFLAGS/LDFLAGS` **only for GTK3** (`USE_VICE_THREAD`). SDL1/SDL2/headless builds get no explicit `-pthread`.
- `src/log.c:51-78` log locking only under `USE_VICE_THREAD`; in SDL builds `log_message()` is **not thread-safe**.
- USBSID uses pthreads/std::thread in all UIs and relies on implicit availability (glibc >= 2.34 has pthread in libc; macOS libSystem; mingw libstdc++ pulls winpthread). `USBSID.h:98-104` has a note about `<pthread.h>` on CLANG64/CLANGARM64 MSYS2.

### 2.8 Other details
- `configure.ac:784-785` `AM_CONDITIONAL(HAVE_CATWEASELMKIII, false)`, `AM_CONDITIONAL(HAVE_PARSID, false)` - VICE style: declare false unconditionally, flip to true later (duplicate `AM_CONDITIONAL` calls are accepted).
- `configure.ac:3590-3665` `AC_CONFIG_FILES`: includes `src/arch/shared/hwsiddrv/Makefile` (`:3599`), `src/lib/Makefile`, `src/lib/libusbsiddrv/Makefile` (`:3636`), `src/sid/Makefile`. New: `src/lib/libhardsidusb/Makefile`.
- `_WIN32_WINNT` / `WINVER` are not defined anywhere (configure.ac, vice.h). mingw-w64 headers default to 0x0A00 in current MSYS2, but a lib using `CM_Get_DevNode_PropertyW` / `DEVPKEY_*` (Vista+) should define/verify it locally.
- `src/vicefeatures.c:231-261` feature table: `HAVE_HARDSID` entry (`:232`), `HAVE_USBSID` entry (`:256-261`) - add `HAVE_HARDSIDUSB` there.

---

## 3. Makefiles

### 3.1 `src/lib/Makefile.am` (whole file, 40 lines)
```
SUBDIRS = p64 linenoise-ng libzmbv md5
if HAVE_USBSID
SUBDIRS += libusbsiddrv
endif
if HAVE_RESIDFP
SUBDIRS += libresidfp
endif
AM_CFLAGS = @VICE_CFLAGS@
AM_CXXFLAGS = @VICE_CXXFLAGS@
noinst_HEADERS = opencbm.h
.PHONY: libp64 ... libusbsiddrv
if HAVE_USBSID
libusbsiddrv:
	(cd libusbsiddrv; $(MAKE))
endif
...
install installdirs: SUBDIRS := $(filter-out libresidfp, $(SUBDIRS))
```
Conditional `SUBDIRS +=` inside `if` makes automake put the dir in `DIST_SUBDIRS` automatically (needed so `make dist` is identical for all configs, see 6.2).

### 3.2 `src/lib/libusbsiddrv/Makefile.am` (template for a vendored lib)
```
AM_CPPFLAGS = @VICE_CPPFLAGS@ @ARCH_INCLUDES@ -I$(top_builddir)/src -I$(top_srcdir)/src -I$(top_srcdir)/src/lib/libusbsiddrv
AM_CFLAGS = @VICE_CFLAGS@
AM_CXXFLAGS = @VICE_CXXFLAGS@ -Wno-unused-variable -I$(top_srcdir)/src/lib/libusbsiddrv
AM_LDFLAGS = @VICE_LDFLAGS@
noinst_LIBRARIES = libusbsiddrv.a
USBSIDDRIVER =
USBSIDDRIVER += USBSID.o USBSIDInterface.o USBSID_Manager.o USBSIDManagerInterface.o
EXTRA_libusbsiddrv_a_SOURCES = USBSIDInterface.cpp USBSID.cpp USBSID_Manager.cpp USBSIDManagerInterface.cpp
EXTRA_DIST = USBSID.h USBSIDInterface.h USBSID_Manager.h USBSIDManagerInterface.h
libusbsiddrv_a_SOURCES =
noinst_HEADERS = USBSID.h ...
libusbsiddrv_a_LIBADD = $(USBSIDDRIVER)
```
VICE idiom: all sources in `EXTRA_*_SOURCES` (always distributed), the objects actually built chosen through an object list in `*_LIBADD` (conditionals select objects). Note: `LICENSE`, `README.md`, `NOTICE.md` of libusbsiddrv are *not* in EXTRA_DIST (existing omission - do list ours).

### 3.3 `src/arch/shared/hwsiddrv/Makefile.am` (164 lines)
- `:3-12` AM_CPPFLAGS incl. `-I$(top_srcdir)/src/sid`, `-I$(top_srcdir)/src/arch/shared`.
- `:20-25` `if HAVE_USBSID AM_CPPFLAGS += -I$(top_srcdir)/src/lib/libusbsiddrv` (also wrongly added to AM_LDFLAGS).
- `:33-55` `if WINDOWS_COMPILE HWSIDDRIVERS += hardsid-win32-drv.o hs-win32-dll.o` (+ catweasel/parsid/usbsid objects under their conditionals).
- `:64-86` `if UNIX_COMPILE HWSIDDRIVERS += hardsid-unix-drv.o`, `if LINUX_COMPILE hs-unix-linux.o`, usbsid `usbsid-unixwin-drv.o us-unixwin-device.o`.
- `:90-112` EXTRA sources/headers; `:117` `libhwsiddrv_a_SOURCES =`; `:120` `libhwsiddrv_a_LIBADD = $(HWSIDDRIVERS)`.
- USBSID layering: `src/sid/usbsid.c` -> `src/arch/shared/hwsiddrv/usbsid-unixwin-drv.c` -> `us-unixwin-device.c` -> `src/lib/libusbsiddrv`. For HardSID USB the platform split lives inside the lib, so **no hwsiddrv shim is required**; `src/sid/hardsidusb.c` can call the lib directly (allowed since the lib is self-contained and the ifdefs live in src/lib).

### 3.4 `src/sid/Makefile.am` (72 lines)
- `:11-21` AM_CPPFLAGS: `@VICE_CPPFLAGS@ @ARCH_INCLUDES@ @RESIDFP_INCLUDES@ @RESID_INCLUDES@ @RESID_DTV_INCLUDES@ -I$(top_builddir)/src -I$(top_srcdir)/src -I$(top_srcdir)/src/lib/libresidfp/src/ -I$(top_srcdir)/src/joyport` -> **no `-I src/lib`**, add one for the lib header.
- `:30-49` `libsid_a_SOURCES` lists `catweaselmkiii.c fastsid.c hardsid.c parsid.c usbsid.c residfp.cc sid-*.c sid.c ...` - always compiled, contents guarded by `#ifdef HAVE_xxx` (e.g. `sid/usbsid.c:33 #ifdef HAVE_USBSID`). Add `hardsidusb.c` here the same way.
- `:63 libsid_dtv_a_SOURCES = $(libsid_a_SOURCES)` - the file is also compiled into `libsid_dtv.a` (x64dtv), so the lib must be on x64dtv's link line too (it is, via `driver_libs`).

### 3.5 `src/Makefile.am` (1667 lines) - link lines
- `:1-5` `LINK = @LINKCC@ @VICE_CFLAGS@ @VICE_LDFLAGS@ $(LDFLAGS) -o $@` (CXX if reSID).
- `:38-83` `SUBDIRS` has `sid` (`:61`) **before** `arch` and `lib` (`:74-75`) - order of recursive build doesn't matter for archives because of the explicit rebuild rules below, but note it.
- `:128-156` top AM_CPPFLAGS has `-I$(top_srcdir)/src/lib/` (`:146`), so root files (e.g. `vicefeatures.c`) could `#include "libhardsidusb/xxx.h"`.
- `:158-` `noinst_HEADERS` (alphabetical) contains `usbsid.h` (`:271`) and `hardsid.h` -> add `hardsidusb.h`.
- `:573-576`
  ```
  if HAVE_USBSID
  usbsiddrv_lib = $(top_builddir)/src/lib/libusbsiddrv/libusbsiddrv.a
  endif
  hwsiddrv_lib = $(top_builddir)/src/arch/shared/hwsiddrv/libhwsiddrv.a
  ```
- `:631` `common_libs = @ARCH_LIBS@ @LIBOBJS@`
- `:637` `emu_extlibs = @UI_LIBS@ @SDL_EXTRA_LIBS@ @SOUND_LIBS@ @JOY_LIBS@ @GFXOUTPUT_LIBS@ @ZLIB_LIBS@ @DYNLIB_LIBS@ @ARCH_LIBS@ $(archdep_lib) $(linenoise_ng_lib)` <- add `@HARDSIDUSB_LIBS@` here.
- `:639` `driver_libs = $(joyport_lib) $(samplerdrv_lib) $(sounddrv_lib) $(mididrv_lib) $(socketdrv_lib) $(hwsiddrv_lib) $(gfxoutputdrv_lib) $(printerdrv_lib) $(diskimage_lib) $(fsdevice_lib) $(tape_lib) $(fileio_lib) $(serial_lib) $(core_lib)`
- `:641-643` `if HAVE_USBSID driver_libs += $(usbsiddrv_lib) endif` <- add `HAVE_HARDSIDUSB` the same way.
- `:664-686` `vsid_libs` is an explicit list (does not use `driver_libs`); `:688-690` `if HAVE_USBSID vsid_libs += $(usbsiddrv_lib)` <- add same for vsid.
- Per-emulator: `x64sc_libs` `:778-813`, `x64sc_LDADD = $(x64sc_libs) $(emu_extlibs) @TFE_LIBS@ @NETPLAY_LIBS@ $(X64SC_RES)` (`:815`); `x128_LDADD` `:999`; same shape for x64 `:757`, x64dtv `:879`, xscpu64 `:937`, xvic `:1055`, xpet `:1110`, xplus4 `:1173`, xcbm2 `:1229`, xcbm5x0 `:1285`, vsid `:698`. `*_DEPENDENCIES = $(*_libs)`.
- Static archive order verified for all emulators: `$(sid_lib)`/`$(sid_dtv_lib)` precedes `$(driver_libs)` (x64 738/740, x64sc 796/798, x64dtv 859/861, xscpu64 919/921, x128 979/981, xvic 1038/1039, xpet 1091/1092, xplus4 1151/1152, xcbm2 1210/1211, xcbm5x0 1267/1268; vsid 667/689). Appending the lib to `driver_libs`/`vsid_libs` resolves `libsid.a -> libhardsidusb.a`; the platform libs in `emu_extlibs` come after both. The lib must not call back into VICE archives (use a callback for logging) to keep ordering trivial.
- `c1541_LDADD` `:1338-1341` doesn't include SID libs; nothing to do.
- Explicit archive rebuild rules `:1531-1538`:
  ```
  if HAVE_USBSID
  $(usbsiddrv_lib):
  	@echo "making all in lib/libusbsiddrv"
  	@(cd lib/libusbsiddrv && $(MAKE))
  endif
  ```
  <- add an identical `$(hardsidusb_lib):` rule.

### 3.6 UI makefiles
- `src/arch/gtk3/widgets/Makefile.am:198` `sidsoundwidget.c` (USBSID UI is inside it, ifdef'd at `sidsoundwidget.c:215, 314, 613`). New widget file(s) need entries in both the `.c` list (~`:198`) and header list (~`:376`).
- `src/arch/sdl/Makefile.am` - SDL menus: `src/arch/sdl/menu_sid.c:319-404, 1037, 1156, 1180, 1204, 1236, 1289, 1344` (USBSID); likely no Makefile change unless new file.
- Neither UI makefile has `-I src/lib`; UIs should use a VICE-side header (`src/hardsidusb.h`) and resources, not the lib header.

---

## 4. Existing HAVE_USBSID / HAVE_HARDSID touch points (for a complete integration checklist)
`src/sid/sid.c:705,762,780,1255,1265,1318,1334,1366,1392,1437,1440`; `src/sid/sid-resources.c:42,111,115,151,159,488,506,557,636,647,720,728,832,848,893,907` (resources `SidHardSIDMain/Right` `:639-641`, `SidUSBSIDReadMode/AudioMode/DiffSize/BufferSize` `:649-655`); `src/sid/sid-cmdline-options.c:50,58,116,131,154,294,308,512,532,599,619,720,726`; `src/sid/sid-cmdline-options.h`; `src/sid/sid-snapshot.c:812,920,977,994,1042,1065,1152,1168`; `src/sid/sid.h:43-49` engine enum (`SID_ENGINE_USBSID = 7`, `SID_ENGINE_RESIDFP` = 8), `:68-77` `*_NUM_SIDS`; `src/vicefeatures.c:232,256`; `src/usbsid.h`, `src/hardsid.h`; `doc/vice.texi:13039` (SidEngine list), `:13104-13133` (USBSID resources), `:13318-13327` (cmdline engine list).

Naming note: existing SID resources are prefixed `Sid` + engine (`SidHardSIDMain`, `SidUSBSIDBufferSize`). The planned `HardSIDUSB*` breaks that convention; **`SidHardSIDUSB*` would match VICE** (decision for user).
Symbol namespace: `hardsid_*`, `hardsid_drv_*`, `hs_dll_*`, `hs_linux_*` are taken (`src/hardsid.h:37-58`, hwsiddrv). Use `hardsidusb_*` for the VICE engine and a distinct prefix for the lib (e.g. `hsusb_*`); avoid `hs_*`.

---

## 5. libusb version

- VICE requests **no minimum** (`PKG_CHECK_MODULES(LIBUSB, [libusb-1.0], ...)`).
- USBSID (C++) uses `libusb_init` (+ commented-out `libusb_init_context`, `USBSID.cpp:1684-1686`), `libusb_set_option` (1.0.22), `libusb_dev_mem_alloc/free` (1.0.21), `libusb_get_port_numbers` (1.0.16) - effective floor ~1.0.22.
- flipSID reference vendors **libusb 1.0.30** (`/Users/nimda/projects/flipsid/lib/libusb/libusb/version.h`, `lib/info.txt:7`) and calls `libusb_init_context(&context, nullptr, 0)` (`src/hardsid/transport_libusb.cpp:364`) => needs **1.0.27** (`LIBUSB_API_VERSION 0x0100010A`). Also uses `libusb_interrupt_event_handler` (1.0.21, 0x01000105), hotplug API, `libusb_get_device_speed`, `libusb_get_port_numbers`.
- API version table (from libusb.h): 1.0.21=0x01000105, 1.0.22=0x01000106, 1.0.23=0x01000107, 1.0.24=0x01000108, 1.0.25/26=0x01000109, 1.0.27/28=0x0100010A, 1.0.29=0x0100010B, 1.0.30=0x0100010C.
- Distro reality: Ubuntu 22.04 = 1.0.25, Debian 12 = 1.0.26, Ubuntu 24.04 = 1.0.27, current MSYS2/Homebrew = 1.0.29+.
- Recommendation: in the C port `#if defined(LIBUSB_API_VERSION) && LIBUSB_API_VERSION >= 0x0100010A` use `libusb_init_context`, else `libusb_init` + `libusb_set_option(ctx, LIBUSB_OPTION_LOG_LEVEL, ...)`; require `>= 1.0.21` only for hardsidusb (do not change the USBSID check) - e.g. a separate `PKG_CHECK_MODULES([HSUSB_LIBUSB], [libusb-1.0 >= 1.0.21], ...)` or a compile test for `LIBUSB_API_VERSION >= 0x01000105`.

---

## 6. CI and packaging

### 6.1 GitHub workflows (repo root `.github/workflows/`)
- `build-main-on-push.yml`:
  - `:117-160` "Style check, Test Headless, Build Documentation" on ubuntu-latest: apt deps without libusb; `./configure --enable-option-checking=fatal --enable-headlessui --enable-html-docs --enable-pdf-docs --without-alsa --without-png --without-pulse`; `make stylecheck`; `make`. => with auto-detect, hardsidusb would be **off** here (no libusb-dev); an explicit `--enable-hardsidusb` here would fail.
  - `:192-344` Windows MSYS2 (matrix `UCRT64/ucrt-x86_64`, etc.), installs `mingw-w64-$arch-libusb` (`:235, 272, 309`) and `ntldd`; build via `vice/build/github-actions/build-msys2.sh` -> `build-shared.sh` `ARGS` (`build-shared.sh:7-25`: `--disable-arch --disable-pdf-docs --enable-catweasel --enable-cpuhistory --enable-ethernet --enable-midi --enable-parsid --with-flac --with-gif --with-lame --with-libcurl --with-libieee1284 --with-mpg123 --with-png --with-portaudio --with-unzip-bin --with-vorbis`, plus `--enable-option-checking=fatal`, `:53`).
  - `:399-466` Debian packages (GTK3/SDL2/SDL1/headless) on ubuntu-latest with `libusb-1.0-0 libusb-1.0-0-dev libusb-dev` (`:455-457`); `build-deb.sh`.
  - `:532-600` macOS (`macos-15`, `--enable-macos-minimum-version=15.0`), `SHARED_DEPS` includes `libusb` (`:534`); explicit configure list (`:577-594`), then `make bindistzip`.
- `check-make-dist.yml`: configures with several UIs, `make dist`, builds from the tarball, and `compare-dists.sh` **fails if the dist file lists differ between configs** => all new sources/headers/docs must be distributed unconditionally (EXTRA_ sources / EXTRA_DIST), never only under `if HAVE_HARDSIDUSB`.
- To exercise the feature in CI, add `--enable-hardsidusb` to `build-shared.sh` ARGS (Windows+deb) and the macOS configure list; leave the headless style job on auto.

### 6.2 Windows bindist (`src/arch/gtk3/make-bindist_win32.sh`, `src/arch/sdl/make-bindist_win32.sh`)
- GTK3 `:137-139`: `cp \`ntldd -R $BUILDPATH/bin/x64sc.exe|gawk '/\\\\bin\\\\/{print $3;}'|cygpath -f -\` $BUILDPATH/bin` - copies every non-system DLL x64sc.exe depends on => `libusb-1.0.dll` is bundled automatically (already the case for USBSID). `cfgmgr32.dll`, `winmm.dll` live in `C:\Windows\System32` and are filtered out (path doesn't contain `\bin\`). Only x64sc.exe is scanned; fine since all emulators share driver_libs.
- SDL `:141-142` same via ntldd, fallback objdump `:152-178`.
- No changes needed. Zadig/WinUSB is a user-side step (docs only).

### 6.3 macOS bindist (`src/arch/shared/make-bindist_osx.sh`, 861 lines; wrappers `src/arch/gtk3/make-bindist_osx.sh`, `src/arch/sdl/make-bindist_osx.sh`, `build/macOS/bindist.sh`)
- `:153-162` `find_thing_libs`: `otool -L` minus `/usr/lib/` and `/System/Library/` => IOKit/CoreFoundation are not copied (correct). Homebrew libusb dylib gets bundled only because USBSID links it.
- `:596-660` rpath rewriting (`install_name_tool -change ... @rpath/...`, `-add_rpath @executable_path/../lib`).
- `:738-780` codesign: ad-hoc or `--options runtime` (hardened runtime) with **no entitlements file**. IOKit USB user-client access from a non-sandboxed hardened-runtime app needs no entitlement (`com.apple.security.device.usb` is App Sandbox only) - nothing to add; flag as "verify on a notarised build".
- No changes needed for hardsidusb.

### 6.4 Linux packaging
- `build/debian/control.gtk3` `Depends:` list has **no `libusb-1.0-0`** although CI links libusb (existing gap; becomes more visible with hardsidusb). Consider adding.
- No udev rules are installed anywhere in VICE (`data/` has none). flipSID needs a `uaccess` udev rule for non-root access; decide whether VICE ships one (e.g. `data/udev/` or doc-only).

### 6.5 Build howtos (`doc/building/*`)
None mention libusb: `Linux-GTK3-Howto.txt:20-53` apt list, `macOS-Howto.txt:28-52` (port/brew), `Windows-MinGW-GTK3-Howto.txt:79-94` pacman list, `:192-205` optional libs. Add `libusb-1.0-0-dev` / `mingw-w64-*-libusb` lines and the `--enable-hardsidusb` note; macOS needs nothing extra.

---

## 7. Exactly what to add for `--enable-hardsidusb`

### 7.1 configure.ac
1. Option, next to the other SID options (`configure.ac:99-103`, alphabetical after `hardsid`):
   ```
   VICE_ARG_ENABLE_LIST(hardsidusb,            [  --disable-hardsidusb    disables HardSID USB (4U/UPlay/Uno, direct USB) support])
   ```
   (help text wording depends on chosen default; keep the 2-space + column-27 alignment.)
2. Init summary var near `:466`: `HAVE_HARDSIDUSB_SUPPORT="no "`.
3. One platform-agnostic block **after** both libusb detections, i.e. after the unix block ends (`configure.ac:3088`, before `AC_TYPE_SIGNAL`). At that point `HAVE_LIBUSB_SUPPORT` is final on Windows (set at `:820`) and Unix (`:3059`):
   ```
   dnl HardSID USB (HardSID 4U/UPlay/Uno driven directly over USB, src/lib/libhardsidusb)
   dnl macOS: IOKit + CoreFoundation (libusb is not used, see the lib's README)
   dnl Linux/BSD/Windows: libusb-1.0 (Windows: WinUSB bound with Zadig), Windows also cfgmgr32
   HARDSIDUSB_LIBS=""
   hardsidusb_ok=no
   if test x"$enable_hardsidusb" != "xno"; then
     if test x"$is_unix_macosx" = "xyes"; then
       AC_CHECK_HEADER([IOKit/usb/IOUSBLib.h], [hardsidusb_hdr=yes], [hardsidusb_hdr=no])
       if test x"$hardsidusb_hdr" = "xyes"; then
         AC_MSG_CHECKING([whether we can link IOKit USB for HardSID USB])
         old_LIBS="$LIBS"
         LIBS="$LIBS -framework IOKit -framework CoreFoundation"
         AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <IOKit/IOKitLib.h>
   #include <IOKit/usb/IOUSBLib.h>]],
                                          [[CFMutableDictionaryRef d = IOServiceMatching(kIOUSBDeviceClassName); CFRelease(d);]])],
                        [AC_MSG_RESULT([yes]); hardsidusb_ok=yes
                         HARDSIDUSB_LIBS="-framework IOKit -framework CoreFoundation"],
                        [AC_MSG_RESULT([no])])
         LIBS="$old_LIBS"
       fi
     elif test x"$HAVE_LIBUSB_SUPPORT" = "xyes"; then
       dnl optional: version gate for the lib (see report section 5)
       PKG_CHECK_MODULES([HSUSB_LIBUSB], [libusb-1.0 >= 1.0.21], [hardsidusb_ok=yes], [hardsidusb_ok=no])
       if test x"$is_win32" = "xyes" -o x"$is_win32_gtk3" = "xyes"; then
         AC_CHECK_HEADERS([cfgmgr32.h], [], [hardsidusb_ok=no], [#include <windows.h>])
         dnl winmm (timeBeginPeriod) is already in LIBS for all Windows builds (configure.ac:803-808)
         HARDSIDUSB_LIBS="-lcfgmgr32"
       fi
     fi
     if test x"$hardsidusb_ok" = "xyes"; then
       AC_DEFINE(HAVE_HARDSIDUSB,,[Support for HardSID USB (4U/UPlay/Uno over libusb/IOKit).])
       HAVE_HARDSIDUSB_SUPPORT="yes"
     elif test x"$enable_hardsidusb" = "xyes"; then
       AC_MSG_ERROR([HardSID USB support requested but IOKit (macOS) or libusb-1.0 (Linux/Windows) was not found])
     fi
   fi
   AM_CONDITIONAL(HAVE_HARDSIDUSB, test x"$hardsidusb_ok" = "xyes")
   AC_SUBST(HARDSIDUSB_LIBS)
   ```
   Notes: `--without-libusb` on Unix disables hardsidusb on Linux (not on macOS). On Windows `--without-libusb` is ignored by existing code (quirk, see 2.1) - optionally make the new block respect `with_libusb` there. If the lib uses a worker thread in SDL/headless builds, also add `-pthread` (or `AX_PTHREAD`) when `hardsidusb_ok=yes` on Linux, since VICE only adds it for GTK3 (`:1752-1754`); on Windows prefer Win32 threads in the lib to avoid depending on winpthread.
4. `AC_CONFIG_FILES` (near `:3636`): add `src/lib/libhardsidusb/Makefile`.
5. Summary (`:3795-3798` block): `echo "HardSID USB support          : $HAVE_HARDSIDUSB_SUPPORT (--enable/disable-hardsidusb)"` (that block covers Unix/OSX/Win32-GTK3; the legacy HardSID line `:3800-3802` hides OSX so don't put it there).

### 7.2 `src/lib/Makefile.am`
```
if HAVE_HARDSIDUSB
SUBDIRS += libhardsidusb
endif
...
.PHONY: libhardsidusb
if HAVE_HARDSIDUSB
libhardsidusb:
	(cd libhardsidusb; $(MAKE))
endif
```

### 7.3 New `src/lib/libhardsidusb/Makefile.am` (sketch; file names illustrative)
```
## Makefile.am for `libhardsidusb.a' (HardSID 4U/UPlay/Uno USB driver)
AM_CPPFLAGS = @VICE_CPPFLAGS@ -I$(top_srcdir)/src/lib/libhardsidusb
AM_CFLAGS = @VICE_CFLAGS@
AM_LDFLAGS = @VICE_LDFLAGS@

noinst_LIBRARIES = libhardsidusb.a

HSUSB_OBJS = hsusb_protocol.o hsusb_device.o hsusb_timeline.o hsusb_thread.o
if MACOS_COMPILE
HSUSB_OBJS += hsusb_transport_iokit.o
else
HSUSB_OBJS += hsusb_transport_libusb.o
if WINDOWS_COMPILE
HSUSB_OBJS += hsusb_windows.o
endif
endif

EXTRA_libhardsidusb_a_SOURCES = \
	hsusb_protocol.c hsusb_device.c hsusb_timeline.c hsusb_thread.c \
	hsusb_transport_iokit.c hsusb_transport_libusb.c hsusb_windows.c
libhardsidusb_a_SOURCES =
noinst_HEADERS = hardsidusb_lib.h hsusb_internal.h ...
EXTRA_DIST = README.md COPYING CMakeLists.txt 99-hardsid.rules
libhardsidusb_a_LIBADD = $(HSUSB_OBJS)
```
(Keep any flipSID-side `CMakeLists.txt` in `EXTRA_DIST` if the lib is shared. Note there is no MSVC/CMake build of VICE proper to worry about; `--enable-cmake` (`configure.ac:3667-3669`, `cmake-bootstrap.sh`) is a dev convenience generated from Makefiles.)

### 7.4 `src/sid/Makefile.am`
- add `hardsidusb.c` (and `hardsidusb.h` if kept there) to `libsid_a_SOURCES` (`:30-49`), always compiled, body under `#ifdef HAVE_HARDSIDUSB`.
- add `-I$(top_srcdir)/src/lib/libhardsidusb` (or `-I$(top_srcdir)/src/lib`) to AM_CPPFLAGS (`:11-21`).

### 7.5 `src/Makefile.am`
```
if HAVE_HARDSIDUSB
hardsidusb_lib = $(top_builddir)/src/lib/libhardsidusb/libhardsidusb.a
endif
...
emu_extlibs = ... @JOY_LIBS@ @HARDSIDUSB_LIBS@ ...       (line 637)
if HAVE_HARDSIDUSB
driver_libs += $(hardsidusb_lib)                          (after line 643)
endif
if HAVE_HARDSIDUSB
vsid_libs += $(hardsidusb_lib)                            (after line 690)
endif
if HAVE_HARDSIDUSB
$(hardsidusb_lib):
	@echo "making all in lib/libhardsidusb"
	@(cd lib/libhardsidusb && $(MAKE))
endif                                                     (next to line 1531)
```
plus `hardsidusb.h` in `noinst_HEADERS` (alphabetical near `hardsid.h`/`:271`) if a VICE-side header lives in `src/`.
No `-lusb-1.0` needed (already in global `LIBS`).

### 7.6 Per platform result
| Platform | Compile | Link | Bundling |
|---|---|---|---|
| macOS (GTK3/SDL2/headless) | `hsusb_transport_iokit.c` + common; `<IOKit/usb/IOUSBLib.h>`, `<IOKit/IOCFPlugIn.h>`, `<CoreFoundation/CoreFoundation.h>` | `@HARDSIDUSB_LIBS@` = `-framework IOKit -framework CoreFoundation` (needed: IOKit not in `MAC_FRAMEWORKS`, and `JOY_LIBS` IOKit is GTK3-only) | nothing (system frameworks excluded by `find_thing_libs`) |
| Linux | `hsusb_transport_libusb.c` + common; `#include <libusb.h>` via global `LIBUSB_CFLAGS` | `-lusb-1.0` already in `LIBS`; maybe `-pthread` for SDL/headless | deb `Depends` should gain `libusb-1.0-0`; udev rule decision |
| Windows mingw (UCRT64/MINGW64, GTK3/SDL2) | libusb transport + `hsusb_windows.c` (`windows.h`, `initguid.h`, `devpkey.h`, `cfgmgr32.h`, `timeapi.h`) | `-lusb-1.0` in `LIBS`, `-lwinmm` already in `LIBS` (`:803-808`), add `-lcfgmgr32` | `libusb-1.0.dll` auto-copied by ntldd; system DLLs not copied |

---

## 8. Open risks / decisions
1. **libusb version**: flipSID code uses `libusb_init_context` (>= 1.0.27); Ubuntu 22.04/Debian 12 ship 1.0.25/1.0.26. Port must fall back to `libusb_init` + `libusb_set_option` via `LIBUSB_API_VERSION`. Decide the declared minimum (suggest 1.0.21).
2. **Threads**: VICE adds `-pthread` and thread-safe logging only for GTK3. A worker thread (libusb event loop / IOKit CFRunLoop / timeline pump) in SDL2 builds must not call `log_message()` from that thread unsynchronised; lib should report via a callback queued to the emu thread, or VICE side must lock. Thread API in C99: pthreads on macOS/Linux, Win32 threads on Windows (or winpthreads). Atomics: C11 `<stdatomic.h>` works with gcc/clang default modes but is beyond VICE's stated C99 floor; alternatives are `__atomic_*` builtins or mutexes.
3. **Default on/off**: USBSID is silently auto-on when libusb exists. Choose: hardsidusb auto (on by default on macOS always, Linux/Windows when libusb found) vs opt-in `--enable-hardsidusb`. The headless CI style job has no libusb, so auto-mode keeps it green; opt-in would need CI changes (`build-shared.sh`, macOS configure list).
4. **Option checking**: the option must be registered with `VICE_ARG_ENABLE_LIST` or CI's `--enable-option-checking=fatal` fails. Do not rely on `--disable-usbsid` (doesn't exist).
5. **make dist parity**: `check-make-dist.yml` + `compare-dists.sh` require identical tarballs across configs - list every lib file unconditionally (EXTRA_ sources / EXTRA_DIST), including README/COPYING/rules.
6. **Resource naming**: VICE convention is `Sid<Engine>...` (`SidHardSIDMain`, `SidUSBSIDBufferSize`); planned `HardSIDUSB*` deviates - suggest `SidHardSIDUSB*`.
7. **Symbol clashes**: reserve `hardsidusb_*` for VICE engine and a separate lib prefix (not `hs_`, not `hardsid_`), since legacy `hardsid_*`/`hs_dll_*`/`hs_linux_*` coexist (legacy HardSID stays enabled by default on Windows and x86 Linux).
8. **Windows headers**: `_WIN32_WINNT` not set by VICE; lib should set it (>= 0x0600) before `windows.h` for `CM_Get_DevNode_PropertyW`/`DEVPKEY_Device_*`, or rely on mingw-w64 default 0x0A00. CLANG64/CLANGARM64 MSYS2 envs (see `USBSID.h:98-104`) are untested.
9. **macOS**: `-Wno-deprecated-declarations` already on; `kIOMasterPortDefault` vs `kIOMainPortDefault` (12+) - CI min version 15.0, but default min version is probed from SDK; use `MACH_PORT_NULL`/`0` to sidestep. Hardened runtime/notarisation without entitlements should be fine for IOKit USB (verify). Homebrew libusb still gets linked for USBSID; do not let the hardsidusb lib touch it on macOS.
10. **Sharing with flipSID**: lib in `src/lib/` is exempt from VICE style and may use its own `__APPLE__`/`_WIN32` detection; both projects are GPL-2.0-or-later. A shared C99 lib would need a tiny CMake file for flipSID and the Makefile.am above for VICE; flipSID is C++20 and links vendored static libusb 1.0.30, VICE links system libusb - the lib must compile against both (API-version guards).
11. **Packaging gaps**: deb control lacks `libusb-1.0-0`; no udev rule shipped by VICE; build howtos don't mention libusb.
