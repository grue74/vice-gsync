# HardSID USB for VICE — progress

The plan is in [`HARDSID-USB-PLAN.md`](HARDSID-USB-PLAN.md). Newest entries last.

This work is being done with Claude Code, using the Claude Opus 5.5 model, under the
direction of and with testing by the repository owner.

## Status

| Phase | State |
|---|---|
| 1. Repository | `main` mirrored from VICE-Team/svn-mirror (trunk at `83095dcbf3`, 2026-11-15); branch `hardsid-usb` created |
| 2. Understand | Done: eight reports in `notes/` (01–07 and a critic pass, 08) |
| 3. Design | Done: `HARDSID-USB-DESIGN.md` |
| 4. Library | Done (`vice/src/lib/libhardsidusb`); 2.9 million checks in its standalone tests pass, against a simulated 4U |
| 5. Engine | Done (`vice/src/sid/hardsidusb.c`); builds with no warnings (GTK3 and SDL2, macOS) |
| 6. Build | Done for macOS (configure, Makefiles); Windows and Linux to build by the owner |
| 7. UI and docs | GTK3 and SDL2 done; `vice.texi`, `NEWS`, udev rule, Zadig how-to still to do |
| 8. Hardware tests | — |
| 9. Review | — |
| 10. Technical document | — |

## Log

### 2026-11-18

- Interviewed the owner; the decisions are in the plan.
- Findings before the design:
  - VICE's legacy HardSID engine uses `hardsid.dll` on Windows (`hs-win32-dll.c`) and
    `/dev/sid` on Linux (`hs-unix-linux.c`, for the old PCI/ISA cards), and has nothing
    for macOS.
  - The legacy USB path sends each write with its cycle delta, but a gap over 1,000 cycles
    becomes 0 and flushes. Timing is therefore exact only inside bursts; frame-to-frame
    timing follows VICE's host-paced emulation slices. There is no pitch correction.
  - On pause the legacy engine is not told anything, so a held note keeps sounding. In
    warp the writes stream through unthrottled.
  - USBSID-Pico (commit `de510b20c7`) is the template for a libusb-based engine:
    `--with-libusb`, `src/lib/libusbsiddrv`.
- Cloned the mirror, set the remotes (`upstream` = GitHub mirror, `origin` = GitLab) and
  created `hardsid-usb`.

- Test rig on the development Mac: Grue's HardSID 4U (USB `6581:8580`, location
  `0x00120000`). Sockets: 1 = 6581, 2 = 6581, 3 = 6581, 4 = 8580. Its audio goes to a
  Focusrite Scarlett 8i6 on inputs 3+4 (48 kHz), for listening and for measurements. The
  owner played it with flipSID first: it works, and flipSID is closed again, so the USB
  interface is free.

### 2026-11-18 (later)

- Library ported in parallel (protocol, sequences, platform; IOKit; libusb and
  Windows; the device and a simulated 4U), with the timing core (adapter,
  ring, scheduler, service) written new for VICE.
- Windows code compile-checked with MinGW-w64 (64 and 32 bit) against
  libusb 1.0.30 and the old 1.0.21/1.0.25 headers; a test exe links.
- Scheduler tests found and fixed real problems before any hardware:
  - the first epoch aborted the open sequence's chip reset;
  - an underrun (the emulation stalled longer than the latency) left the
    last note sounding: it now silences;
  - a new low-latency burst or a prime could follow a still-playing write
    by 4 cycles (the unit needs 6);
  - the position estimate drifted by up to a package (13 ms); it is now the
    envelope of the status reads' lower bounds with a measured rate:
    writes play within 1 us of track + latency, within 2 ms with a unit
    500 ppm off.
- `hsusb-probe` (tools/) lists the 4U from the registry: endpoints 0x81,
  0x02, 0x83, 0x04 in that order, location 0-1.2.

## Open questions

- Audio capture: iTerm2 needs the microphone permission, and that means restarting iTerm2.
  Do it at a quiet point before the hardware tests (phase 8), with no workflow or push
  running.
