# HardSID USB support for VICE — plan

This branch (`hardsid-usb`) adds a new SID engine, **HardSID USB**, to VICE. It talks to
HardSID USB units (the 4U, the UPlay and the Uno) directly over USB, with no vendor
driver or `hardsid.dll`:

- **macOS**: IOKit directly, with nothing to install. libusb is not used on macOS because its
  interface claim panicked the macOS 26 kernel with a 4U (flipSID's bring-up,
  `docs/hardsid-usb.md` there).
- **Linux**: libusb 1.0, plus a udev rule (`uaccess`) so a normal user can open the unit.
- **Windows**: libusb 1.0 with WinUSB bound to the unit by Zadig, in place of the vendor
  driver.

The reference implementation is the HardSID driver of
[flipSID](https://gitlab.com/dahliazone/c64/flipsid) (GPL-2.0-or-later, by the same
author), which is reused and ported here. Progress is tracked in
[`HARDSID-USB-PROGRESS.md`](HARDSID-USB-PROGRESS.md).

## Repository layout

- `main`: VICE's official git mirror of SVN trunk (`github.com/VICE-Team/svn-mirror`),
  unchanged. The remote `upstream` points there for rebasing.
- `hardsid-usb`: the work. Everything meant for upstream VICE lives under `vice/`. Files
  at the repository root, such as this plan, the progress log and the technical write-up,
  are for this fork only.

## Decisions (from the interview of 2026-11-18)

| Topic | Decision |
|---|---|
| Engine | A separate SID engine "HardSID USB" beside HardSID and USBSID; the legacy HardSID engine is untouched |
| Naming | `hardsidusb`: `src/sid/hardsidusb.c`, `src/lib/libhardsidusb/`, `--enable-hardsidusb`, resources `HardSIDUSB*` |
| Library | A self-contained C99 library, `src/lib/libhardsidusb`, with no VICE dependencies (logging and time through callbacks), so other programs (flipSID, sidplayfp, trackers) can share it later. Its canonical home is in this tree for now |
| Transports | IOKit on macOS; libusb on Linux and Windows |
| Models | 4U (tested in flipSID), UPlay and Uno (ported, untested: documented as such) |
| Units | One unit in v1; each VICE SID (1–8) has a socket setting (1–4 on a 4U), default SID n → socket n |
| Pitch | "Corrected" by default (delays scaled from the machine clock to the unit's 1 MHz, so the tempo stays right); "raw" as an option |
| Timing | Two modes: **cycle-exact** (every write at its emulated cycle on a timeline a set latency behind the emulation, with drift trim; latency resource, default from measurement, aim 30–50 ms) and **low latency** (like the legacy DLL driver: deltas inside a burst, gaps over ~1 ms collapsed, flushed at once) |
| Warp, pause | Abort the unit's queue and silence the chips; on resume write the registers back (control registers last) and rejoin the timeline. The legacy engine does nothing here |
| Reset, stop | Abort, silence, reset sequence |
| Snapshots | Save the register state; on load, write it back as a resume |
| Unplug | Silence and a log/status message; reopened at the next reset or settings change (no hotplug thread in v1) |
| UI | GTK3 and SDL2 settings, command-line options, `doc/vice.texi`, `NEWS` |
| Linux | Ship a udev rule and document it |
| Windows | A Zadig how-to; a log hint when the unit is bound to the vendor driver |
| Upstream | Written to upstream quality (VICE style, C99, autotools), though personal use (VICE on Windows) comes first |
| Commits | No Co-Authored-By trailer; the documentation states that the work was done with Claude (Claude Opus 5.5) |

### Second round (after the code study)

| Topic | Decision |
|---|---|
| Resource names | VICE's convention: `SidHardSIDUSB*` (e.g. `SidHardSIDUSBLatency`, `SidHardSIDUSBSocket1`..), with `-hsusb*` options; the engine is labelled "HardSID USB" and the legacy "HardSID" is left as it is |
| Engine id | `SID_ENGINE_HARDSIDUSB = 9` (`SID_HARDSIDUSB = 2304`) |
| Machines | x64sc, x64, xscpu64, x128 and vsid. Not offered on the VIC-20/Plus4/PET SID carts, CBM-II or DTV in v1 (their SID clock differs from the CPU clock) |
| Pitch | "Corrected" is the default: frequency registers are rescaled to the unit's 1 MHz, giving the true C64 pitch. "Raw" writes them unchanged (PAL 25.7 cents sharp, NTSC 38.9 cents flat). Tempo is always converted to real time, in both timing modes |
| Sockets | Each VICE SID: Auto, socket 1–4 or Off. Auto picks a socket by the SID model asked for (`SidModel`, `SidNModel`) from a chip-per-socket setting (Grue's 4U: 6581, 6581, 6581, 8580). The default is Auto |
| SID count | VICE allows up to 10 SIDs; one unit has at most 4 sockets, and the extra SIDs are not played (logged) |
| Latency | Chosen by measurement on the 4U (the lowest with no underruns under stress), aiming for 30–50 ms; range 10–200 ms. VICE's emulation runs ~20 ms (macOS) to ~32 ms (Windows/Linux) ahead of real time |
| Core edits | Allowed, in small separate commits: a hook so that pause, menus and warp silence the unit at once; and a fix so that USBSID-Pico no longer opens libusb on every sound init whatever the engine (it can disturb the 4U on macOS) |
| Headers | VICE's doxygen `\file`/`\author` block and GPL boilerplate. The author is Max A. Vilkki a.k.a. codise, with "ported from flipSID" and a note that the code was written with Claude Opus 5.5 (Anthropic) for clarity about its origin (an authorship note, not a copyright claim) |
| Linux | A udev rule (or root) is needed; it is shipped and documented. "Nothing to install" holds on macOS, and on Windows after Zadig |
| Threads | All USB I/O runs on one service thread owned by the library. The emulation thread only stamps writes into a lock-free ring. A heartbeat alarm publishes (cycle, host time, warp) |

## Phases

1. **Repository**: clone the mirror, push `main`, create `hardsid-usb`.
2. **Understand**: parallel reads of VICE's SID engines (USBSID as the template), build,
   UI, timing and threading, and of flipSID's driver, scheduler and bring-up lessons.
3. **Design**: the library's C API, the split between library and engine, the timing
   model in VICE (how `maincpu_clk` maps to host time, the service thread), resources,
   and the build. Reviewed before any code is written.
4. **Library**: `libhardsidusb`, consisting of the protocol encoder and status parser, the
   transports (IOKit, libusb), the device (open sequence, fill rule, abort, silence,
   reset, UPlay relay, Uno power) and the scheduler (timeline, latency, drift trim,
   pitch). Unit tests run against a simulated unit, and a small probe tool is included.
5. **Engine**: `src/sid/hardsidusb.c` and its driver glue, resources, command line,
   snapshot, warp/pause/reset hooks, and both timing modes.
6. **Build**: `configure.ac` and `Makefile.am`, macOS frameworks, libusb on Linux/Windows,
   and bundling in the bindist scripts.
7. **UI and docs**: GTK3, SDL2, `vice.texi`, `NEWS`, the udev rule and the Zadig how-to.
8. **Hardware tests**: on this Mac with the 4U, listening through the Scarlett's inputs
   3+4 and measuring the latency and jitter, to pick the default latency. Then Windows and
   Linux runs by the user.
9. **Review**: an adversarial code review, then fixes.
10. **Technical document**: the codebase and its technical choices
    (`HARDSID-USB-TECHNICAL.md`, with the library's README for upstream).

## Open questions

Kept in the progress file as they come up.
