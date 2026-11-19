# HardSID USB for VICE: building and trying it on Windows and Linux

What has run on hardware so far is macOS with a 4U. This page is for the first runs on
Windows (MSYS2) and Linux. Keep the volume low at first, and the 4U's power switch
within reach: if a note keeps sounding, `hsusb-probe silence` (below) or the switch
stops it.

## Windows (MSYS2, 64-bit, GTK3)

### Once: the driver

VICE's HardSID USB engine talks to the unit through WinUSB, not the vendor's driver:

1. Device Manager: uninstall the HardSID's driver, with "Delete the driver software
   for this device" ticked. Reboot.
2. Zadig (https://zadig.akeo.ie): Options > List All Devices, pick "HardSID 4U"
   (USB ID 6581 8580), choose **WinUSB**, "Replace Driver" (or "Install Driver").
3. Unplug the unit and plug it back in.

Programs that use the vendor's `hardsid.dll` won't see the unit after this (Zadig can
put the vendor's driver back the same way).

### Once: MSYS2

From PowerShell, in the repository:

    powershell -ExecutionPolicy Bypass -File scripts\windows-setup-msys2.ps1

It installs MSYS2 with winget if it isn't there (to `C:\msys64`), updates it and
installs the build packages, for the **UCRT64** environment: the MINGW64 repository
no longer has libusb. Safe to run again.

### Build

The release zips, GTK3 and SDL2, as VICE's release workflow makes them (its configure
options, `make bindist`) plus HardSID USB, from the commit checked out. In an
**MSYS2 UCRT64** shell:

    git clone -b hardsid-usb git@gitlab.com:dahliazone/c64/vice-hardsid-libusb.git
    cd vice-hardsid-libusb
    scripts/windows-release.sh            # or: scripts/windows-release.sh GTK3

The zips (`GTK3VICE-3.10-win64-hardsid-unofficial-<date>.zip`, `SDL2VICE-...`) go to
`dist/`. They are self-contained, `libusb-1.0.dll` included: unzip anywhere.
`scripts/windows-release.sh --help` for the options.

For a development build instead, in `vice/`:

    ./autogen.sh
    ./configure -C --enable-gtk3ui --disable-pdf-docs
    make -j8

(`configure` should say `checking for HardSID USB support... yes (libusb)`.)

The probe tool, for the steps below, in a configured `vice/` (the development build's,
or the release script's, `/tmp/vice-win-release/GTK3/vice`):

    make -C src/lib/libhardsidusb/tools

### Try it

The probe is in the build tree (`src/lib/libhardsidusb/tools/hsusb-probe.exe`), VICE
in the unzipped folder:

1. `hsusb-probe list`: the unit and its location. If it says "unusable unit ... no
   WinUSB driver", go back to Zadig.
2. `hsusb-probe status`: open, mode 0x0081, close. No sound.
3. `hsusb-probe note 1`, `note 2`, `note 3`, `note 4`: a second of A4 on each socket.
4. `x64sc` with the HardSID USB engine:

        x64sc -sidenginemodel 2304 -hsusbchip4 2

   (Grue's unit: sockets 1-3 6581, socket 4 8580.) Or in Settings > Audio > SID:
   engine "HardSID USB 6581"; the HardSID USB section shows the unit's status.
5. `vsid` with a tune, `-sidenginemodel 2304`, then 2305 with an 8580 tune: the 8580
   tune should play on socket 4.
6. Pause (Alt+P), the settings dialog, warp (Alt+W): silence, then on again.
7. With `set VICE_HARDSIDUSB_DEBUG=1` before starting VICE, its log (Help > Show log,
   or `-logfile vice.log`) gets a health line every 5 s:

        HardSID USB: playing: writes ..., late 0, underruns 0, ...; queue ... us,
        headroom ... us (worst ...), ...

   `late` and `underruns` should stay 0. Please send the log of a few minutes of a
   tune, and one with something heavy running beside it.
8. The latency: try `-hsusblatency 30` and `-hsusblatency 20` with a digi tune
   (`MUSICIANS/M/Mahoney/Kapla_Caves.sid`) and the CPU busy; tell which still shows no
   late writes or underruns.

## Linux

### Once

    sudo cp vice/src/lib/libhardsidusb/70-hardsid.rules /etc/udev/rules.d/
    sudo udevadm control --reload-rules
    sudo udevadm trigger --subsystem-match=usb --attr-match=idVendor=6581

Packages: VICE's usual build dependencies (see `doc/building/Linux-GTK3-Howto.txt`)
and libusb-1.0's development package (`libusb-1.0-0-dev` on Debian and Ubuntu,
`libusb1-devel` on Fedora, `libusb` on Arch).

### Build and try

    cd vice-hardsid-libusb/vice
    ./autogen.sh
    ./configure --enable-gtk3ui
    make -j8
    make -C src/lib/libhardsidusb/tools
    src/lib/libhardsidusb/tools/hsusb-probe list

then the same steps as on Windows (`src/x64sc`, `src/vsid`).

If the probe says "no permission: install the udev rule", the rule isn't in place.
If the unit stutters while a USB sound card plays: see the README's note on USB
bandwidth (the sound card behind a USB 2.0 hub, the 4U on a port of its own).

## The library's own tests (any system)

    make -C vice/src/lib/libhardsidusb/tests

They need no unit: about 2.9 million checks against a simulated 4U.
