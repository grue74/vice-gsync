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
| 6. Build | Done for macOS; the Windows code compiles and links with MinGW-w64; Windows and Linux builds by the owner (`HARDSID-USB-TESTING.md`) |
| 7. UI and docs | Done: GTK3, SDL2, `vice.texi`, `NEWS`, the library README, the udev rule, the Zadig how-to |
| 8. Hardware tests | macOS and the 4U: done (see the technical document, 6.2). Windows and Linux: to do |
| 9. Review | Done: two independent reviews (library; VICE side), ten findings fixed, regression tests for the library ones |
| 10. Technical document | Done: `HARDSID-USB-TECHNICAL.md` |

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

### 2026-11-18 (evening): on the 4U

- Probe: status, and A4 on each socket (440 Hz, clean silence after).
- The probe left a note droning when the unit's queue was full (a busy
  flush taken for a failure): fixed, the probe always silences before it
  closes.
- vsid played a second and went silent: an empty `-config` file made VICE
  show a modal warning, which stops the emulation; then the default audio
  output (a headset) didn't take samples, which stops it too. The unit went
  silent as designed. Tests now use a tagged config and the Scarlett as
  VICE's output.
- A new epoch every few hundred ms: writes a cycle before their heartbeat
  (read-modify-write, alarms run ahead in `sid_store_chip()`) were taken for
  a clock jump. Fixed (only a step back of more than 64 cycles counts).
- Then: Commando 30 s clean; a digi tune under full CPU load clean at 20, 30
  and 40 ms latency (default kept at 40 until Windows is measured); pause via
  the monitor, warp, low-latency mode, x64sc and x128, quit: all as designed.
  Pitch correction confirmed (register 7168 on PAL: 421.1 Hz).
- The owner asked for favourite sockets per model: SidHardSIDUSBPrefer6581
  and SidHardSIDUSBPrefer8580, ordered lists ("2 3").
- Reviews: library (4 real findings: config re-sent reset the adapter; a
  timeout lost a halt's silence; a BEGIN while playing didn't halt; the
  conversion cost grew with the epoch) and VICE side (6: stale registers
  on an engine switch, the GTK status timer without the main lock, the
  engine accepted on machines it isn't for, the config followed only
  through the sound system, leaked strings, configure on Windows). All
  fixed; switching the engine mid-tune now plays at once (checked on the
  4U).

### 2026-11-18 (night): the owner's first tries

- GTK3: the HardSID USB section made the SID page too tall (the settings
  pages don't scroll): moved to a page of its own, Audio > HardSID USB.
  The settings window's title bar background was missing: not touched by
  this branch, to check against a stock VICE or a bundled `.app`.
- Three "underruns" at the start of a demo: the emulation standing still
  at start-up (unit ran dry, silenced, restarted: correct), but counted as
  underruns. Now counted as stalls, apart.
- The owner's quick tests of x64sc, x128 and vsid: the support works, and
  settings changed mid-run apply as they should.

### 2026-11-18 (late): macOS distributions

- Built `vice-arm64-gtk3-3.10-hardsid-unofficial-2026-11-18.dmg` and
  `vice-arm64-sdl2-...` with VICE's own `make bindistzip` from the Homebrew
  libraries (ad-hoc signed only, on purpose; `dist/`, not in git). They need
  Apple Silicon and macOS 27 (the Homebrew libraries' minimum here). The
  owner will build the Intel ones on an Intel Mac with macOS 26.
- SDL2 didn't start: Homebrew's sdl2 is sdl2-compat, which loads SDL3 at
  runtime, and VICE's bundle script didn't copy it. Fixed in the script.
- GTK3 seemed not to start: a `Directory="inst/share/vice"` (relative, from
  the development command line) had been saved in the owner's vicerc, so the
  app found no ROMs and quit. Removed (backup kept). Not a bundle problem.
- The owner: both GTK3 and SDL2 builds work on this Mac.
- 2SID crackle (What Is Love, 2026-11-19): the 4U's own output matched
  flipSID's, but VICE's sound output (heard together with the unit through
  the same interface) carried ~50 one-sample spikes a second. An existing VICE
  bug shared by every hardware engine: `fakesid_calculate_samples` cleared
  `nr` contiguous samples, ignoring the stereo interleave, so half of each
  2SID stereo buffer kept stale data. Fixed in `sid/sid.c`; the output is now
  all zeros. Write-up and a standalone patch for upstream (trunk r46417):
  `patches/fakesid-stereo-interleave.{md,patch}`.
- The unit in use by another program (flipSID) showed only in the log, and vsid
  looked as if it played. Now the problem goes on the status bar and stays until
  the unit is back ("... playing", fading). Confirmed by the owner (GTK3).
- 3SID and 4SID confirmed by the owner on the 4U, in x64sc and vsid: Resonance 3SID
  (.prg and .sid), Devils ReSIDence 3SID (`DEMOS/A-F`) and Megachase 4SID (.d64
  and .sid).
- macOS packages rebuilt with the click fix and the status bar notices:
  `vice-arm64-{gtk3,sdl2}-3.10-hardsid-unofficial-2026-11-19.dmg` (`dist/`,
  ad-hoc signed; they replace the 2026-11-18 ones).
- SDL vsid's screen turned to sheared garbage when a tune switched the machine
  between PAL and NTSC (Super Mario Bros 2SID is NTSC). A stock VICE bug: the vsid
  text buffer and its placement were set up only once, at startup. Fixed in
  `arch/sdl/ui.c`; confirmed by the owner. Write-up and upstream patch:
  `patches/sdl-vsid-video-standard.{md,patch}`.
- macOS packages rebuilt again with the SDL vsid fix, under the same names
  (`vice-arm64-{gtk3,sdl2}-3.10-hardsid-unofficial-2026-11-19.dmg`, `dist/`,
  ad-hoc signed; they replace the earlier 2026-11-19 ones).

### 2026-11-19: Windows distributions

- Built `GTK3VICE-3.10-win64-hardsid-unofficial-20261119.zip` and
  `SDL2VICE-...` with VICE's own `make bindist`, in MSYS2 UCRT64 (MINGW64 no
  longer has libusb), with the CI's release configure options and
  `--enable-hardsidusb` (outside the repository, not in git). Both start, and
  the HardSID USB engine comes up and reports no unit (none attached there);
  not yet tried with the hardware.
- SDL2 didn't start ("Failed loading SDL3 library"): as on macOS, MSYS2's SDL2
  is sdl2-compat and the Windows bindist script didn't copy `SDL3.dll`. Fixed
  in `arch/sdl/make-bindist_win32.sh`; write-up and a standalone patch for
  upstream (trunk r46417): `patches/bindist-sdl2-compat-sdl3.{md,patch}`.

## Open questions

- Windows: the latency default (40 ms) is to be confirmed by measurement there.
- UPlay and Uno: no unit to test with.
