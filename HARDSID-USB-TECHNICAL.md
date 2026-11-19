# HardSID USB for VICE: technical document

This document describes the codebase of the `hardsid-usb` branch and the technical
choices behind it: what was built, how it works, why it is built that way, how it was
tested and what is known about its limits. The decisions themselves are in
[`HARDSID-USB-PLAN.md`](HARDSID-USB-PLAN.md), the design as planned in
[`HARDSID-USB-DESIGN.md`](HARDSID-USB-DESIGN.md), the course of the work in
[`HARDSID-USB-PROGRESS.md`](HARDSID-USB-PROGRESS.md), and the study of VICE and flipSID
that came first in [`notes/`](notes/).

**Authorship.** Designed and directed by Max A. Vilkki a.k.a. codise, who also wrote
flipSID, from which the driver is ported. The code and the documents were written with
Claude Code, using the Claude Opus 5.5 model (Anthropic); the work, its tests on the
hardware and its decisions were checked by the owner.

## 1. What it is

A new SID engine for VICE, **HardSID USB**, that plays the emulated SIDs on the real
chips of a HardSID USB unit: the **4U** (four sockets), the **UPlay** (two sockets, one
live at a time) and the **Uno** (one socket). It talks to the unit directly over USB:

| System | How | Setup |
|---|---|---|
| macOS | IOKit | none |
| Linux | libusb 1.0 | a udev rule (`70-hardsid.rules`) |
| Windows | libusb 1.0 over WinUSB | WinUSB bound to the unit with Zadig instead of the vendor's driver |

VICE already had a "HardSID" engine, but it goes through the vendor's `hardsid.dll` on
Windows and a `/dev/sid` kernel driver for the old PCI and ISA cards on Linux, and has
nothing for macOS. That engine is left as it is.

The engine is offered in x64sc, x64, xscpu64, x128 and vsid: the machines whose SID runs
at the CPU's clock.

## 2. The parts

```
vice/src/
  sid/hardsidusb.c          the engine: resources, command line, shadow, heartbeat,
  hardsidusb.h                epochs, sockets, snapshot, log forwarding (VICE code)
  sid/sid.c, sid-*.c        engine wiring (small, #ifdef HAVE_HARDSIDUSB)
  sound.c                   the pause/menu/warp hook (two lines)
  arch/gtk3/widgets/sidsoundwidget.c, arch/sdl/menu_sid.c    settings UIs
  lib/libhardsidusb/        the library: everything about the units (no VICE code)
    hsusb.h                 public API
    hsusb_service.c         service thread, open/retry/close, log queue
    hsusb_sched.c           scheduler: epochs, gate, timeline, low-latency mode
    hsusb_adapter.c         machine cycles to the unit's clock, pitch, write floor
    hsusb_ring.c            producer-to-service ring
    hsusb_device.c          the unit: open sequence, fill rule, reckoning, failures
    hsusb_protocol.c        wire format: package encoder, blocks, status
    hsusb_sequences.c       silence, reset, test tone
    hsusb_transport*.c      USB seam; IOKit (macOS), libusb (Linux, Windows)
    hsusb_windows.c         Windows: CfgMgr32 hints, libusb thread priority
    hsusb_platform.c        clock, threads, locks, atomics, thread priority
    tests/                  standalone tests, a simulated 4U
    tools/hsusb-probe.c     list, status, note, silence
```

Size: the library is about 7,500 lines of C (2,300 of them tests and the simulated
unit); the VICE side about 1,300 lines, most of it `hardsidusb.c` and the two UIs.

### 2.1 Why a library, and why C99

The unit logic lives in a library with no VICE header in it, for three reasons:

1. **Boundary.** USB, threads and timing are kept away from VICE's code; the engine is
   a thin client of a small API (`hsusb.h`, about 20 functions).
2. **Testability.** The library builds and is tested on its own, against a simulated
   unit, in under a second.
3. **Reuse.** Other programs can use it unchanged: flipSID could replace its C++ driver
   with it, and so could players and trackers that today depend on the vendor's DLL.

C99 rather than flipSID's C++20 because VICE is C (its only vendored C++ library,
libusbsiddrv, is an exception that brings a C++ link into every emulator). Atomics are
wrapped (`__atomic` builtins, `Interlocked*` on MSVC), and threads are pthreads on POSIX
and Win32 threads on Windows, so the library builds with MinGW (VICE's Windows
toolchain) and with MSVC (flipSID's).

It is vendored in VICE's tree like VICE's other libraries in `src/lib`. Its canonical
home is this tree for now.

### 2.2 Why not libusb on macOS

flipSID's bring-up found that libusb's interface claim (libusb 1.0.28 and later) panics
the macOS 26 kernel with these units: the claim asks IOKit for the properties of every
endpoint, and for the 4U's isochronous endpoints that dereferences a missing SuperSpeed
companion descriptor (libusb issue #1762). The IOKit transport never asks for pipe
properties: pipe numbers are taken from the endpoint descriptors' order. It also uses
`USBDeviceOpen` (not `Seize`), so another program that has the unit is reported by name
("in use by flipSID (pid 1234)") instead of being thrown off.

A related fix went into VICE's USBSID-Pico engine (a separate commit): it called
`libusb_init()` on every sound initialisation whatever the engine, and on macOS libusb's
initialisation opens every USB device for its descriptors.

## 3. Threads

| Thread | What it does |
|---|---|
| VICE's emulation thread | Engine calls: stores, reads, the heartbeat alarm, resets, epochs. Producer side of the library: never blocks on USB |
| GTK UI thread | Resource setters (configuration), status line, unit list |
| Library service thread | All USB I/O, the scheduler. Raised to real-time priority |

All USB I/O happens on one thread because macOS delivers a claimed interface's
completions to the run loop of the thread that claimed it, and because a USB transfer
can block for up to 250 ms (a poll loop for 500 ms), which must never stall the
emulation or, through VICE's main lock, the UI.

The producer side is wait-free: register writes, heartbeats and epoch markers go into
one single-producer, single-consumer ring of 24-byte records (16,384 of them). One ring
for all three keeps them in order: a heartbeat can't overtake the writes before it. The
service thread's log lines wait in a small queue under a mutex, and the engine passes
them to VICE's log from the emulation thread, because VICE's log isn't thread-safe
outside GTK3 builds.

Service thread priority, as flipSID found it needed on loaded machines:
- macOS: the time-constraint policy (2 ms period, 0.5 ms computation);
- Windows: `THREAD_PRIORITY_HIGHEST`, a counted `timeBeginPeriod(1)` while a unit is
  open (otherwise every 2 ms wait becomes 15.6 ms), and libusb's own completion thread
  raised to `THREAD_PRIORITY_TIME_CRITICAL` (flipSID #448: under load it starved, and
  the unit ran dry whatever the service thread's priority);
- Linux: `SCHED_FIFO` 10 when `RLIMIT_RTPRIO` allows it, else a lower nice.

## 4. Timing

### 4.1 The unit

A HardSID unit executes a stream of 2-byte words from a 16-slot ring of 512-byte
packages: `n EE` waits n cycles, `n EF` waits n × 256, `value cmd` writes a register
(`cmd = socket << 5 | reg` on a 4U), `FF FF` ends a package. Its chips are clocked at
1 MHz. It has no notion of "now": everything is a delay after the previous word, so the
host decides when things happen by how it fills the delays, and by when it sends the
packages. Its status block tells where it is (a play cursor and a write cursor in the
ring), with the resolution of a package.

Measured facts the code depends on (flipSID's bring-up, confirmed here):
- a write takes 6 cycles at least, whatever the delay before it;
- an EE word under 4 cycles isn't taken;
- at most 8 packages may be queued (the vendor's busy threshold at half the ring),
  counted from the two cursors; the package counter in the status block wraps after
  65,535 packages and must not be used for this (flipSID #423);
- a status read takes about 1 ms, a 512-byte package 3-4 ms on a hub.

### 4.2 Cycles to the unit's clock (the adapter)

Device cycles = machine cycles × device Hz / machine Hz, in 64-bit integers with the
remainder kept, so no rounding error builds up however long it plays. The machine's
clock is VICE's own integer (`cycles_per_sec`: PAL 985248, NTSC 1022730, PAL-N
1023440), because that is the rate VICE paces its emulation by.

Pitch: a chip's oscillator frequency is register × clock / 2^24, so the same register
plays 1.5 % sharp at 1 MHz on PAL (+25.7 cents) and 2.2 % flat on NTSC (-38.9 cents).
With pitch "corrected" (the default), the three frequency register pairs are rescaled
by machine Hz / 1 MHz; the byte written always goes out, the other one only when the
scaling changed it, high byte first. Measured on the 4U: register 7168 on PAL played
421.1 Hz, where the C64 plays 420.9 Hz (raw would be 427.2 Hz).

The 6-cycle write floor is applied here (one account, so the encoder never adds a debt
of its own), and the cycles it adds are taken back from later delays.

### 4.3 The timeline (cycle-exact mode)

The problem: the emulation doesn't run at a steady pace. VICE emulates in bursts and
sleeps between them; by default it is paced by the audio device and runs 20 ms (macOS)
to 32 ms ahead of what is heard, in bursts of 1-3 ms. Stamping writes with host time
would carry that jitter onto the chips; stamping them with emulated cycles and playing
them on a fixed schedule doesn't. The schedule has to follow the emulation in the long
run (its rate is the sound card's crystal, not the host clock nor the unit's).

How it is done:

- **Heartbeat.** An alarm in VICE's CPU alarm context runs every 1,000 cycles and
  sends (cycle, host time, live). "Live" is false when the emulation doesn't run in
  real time: warp, a speed other than 100 %, or a suspend from `sound_suspend()`
  (pause, menus, the monitor).
- **Epoch.** A timeline starts at a BEGIN: a cycle c0 and the register image of every
  SID at c0 (the engine's shadow). It plays c0 at the BEGIN's host time plus the
  latency L, after whatever is still queued (a silence).
- **Placement.** Cycle c is device cycle base + adapter(c - c0) + trim. Fillers carry
  the timeline on through stretches without writes, up to the latest heartbeat, so the
  unit never runs empty while the emulation runs.
- **Where the unit is.** Every status read gives a lower bound: the unit was at least at
  the start of the package executing, at the read's time. Carried on at the unit's
  rate, every bound stays a bound; the latest of the last two seconds' bounds is the
  estimate. The rate is measured from bounds seconds apart (the 4U measured within a
  few ppm of 1 MHz; the estimate wanders by up to a few hundred ppm over 4-s windows,
  well inside what the headroom control absorbs). This replaced an earlier dead
  reckoning corrected once a package, which drifted by up to a package (13 ms).
- **Headroom control.** For each heartbeat, headroom = the host time its cycle will play
  minus the host time the emulation reached it. The smallest headroom of the last
  second is held at L: if it falls more than 1 ms below, later delays grow by the
  difference at once (the timeline steps later; nothing is late); if it is more than
  1 ms above, they shrink by at most 2,000 ppm of the time passed (10,000 ppm in an
  epoch's first two seconds). This follows the emulation's real pace, a fast or slow
  sound card, and the unit's crystal, and absorbs a BEGIN taken mid-burst.
- **Packages.** The open package is sent when it spans more than L/3 (4-15 ms) of
  timeline, when the unit holds less than that, or when it is full.

The unit thus plays every write at its emulated cycle on the emulation's real-time
track, L behind. Against the simulated unit this holds to within 1 µs; with a unit
500 ppm off, within 2 ms over ten minutes.

### 4.4 Low-latency mode

Like VICE's older DLL driver, without its defects: writes closer than 1,000 cycles form
a burst, timed exactly inside (adapter delays, the write floor); a burst gets a
throwaway delay plus the write gap and is sent as soon as the heartbeat has passed its
end. The DLL waited for the next burst, a frame later, and sent raw C64 cycles as 1 MHz
cycles. Latency is a service tick plus a USB transfer; the timing between bursts
follows the host.

### 4.5 The gate: pause, warp, stalls, underruns

The unit plays while: the device is open, an epoch has begun, the heartbeat is live,
and the latest heartbeat is younger than max(50 ms, L). When the gate shuts, the
library aborts the unit's queue and silences the chips: per voice attack/decay and
sustain/release to 0, the gate bit cleared (the envelope releases instead of clicking),
a 40,000-cycle wait (the ADSR delay bug's worst case plus the release), then frequency
and control to 0. Then it asks for a new BEGIN, and the engine sends one with its shadow
when the emulation is live again: the registers are written back (frequencies first,
control registers last), and the tune goes on. A note that sounded restarts from its
attack: a chip can't be put back into the middle of an envelope.

An underrun (the unit ran dry: the emulation stalled longer than L) silences the chips
too, so a note can't drone on until the next epoch.

The hook in `sound_suspend()` makes a pause heard at once; without it the stale
heartbeat would catch it after 50 ms (or L). On the 4U, entering the monitor dropped
the level from -27 dB to -48 dB within a quarter of a second, and leaving it brought the
music back at once; 5 s of warp (11 minutes emulated) stayed silent and the tune went
on from where the emulation was.

### 4.6 Epochs and VICE's clock

VICE's `maincpu_clk` is 64 bits and never wraps, but it goes back to 6 at every reset
and jumps on a snapshot load. The engine starts a new epoch when the clock goes back by
more than 64 cycles; smaller steps back are normal (a read-modify-write instruction
stores once at clk - 1, and `sid_store_chip()` runs alarms due a cycle or two ahead
before it stores). Treating those as jumps restarted the timeline every few hundred ms
in the first run on the 4U.

### 4.7 Latency default

Measured on the 4U on macOS, a digi tune (9,300 writes a second) with all 8 cores busy,
25 s at each latency: no late write, no underrun, no halt at 20, 30 or 40 ms; the
smallest headroom left was 5.4, 16.1 and 32.1 ms. The default is 40 ms because Windows
(15.6 ms timer granularity unless raised, a 32 ms default sound buffer) hasn't been
measured; 30 ms is safe on a Mac.

## 5. VICE integration

- **Engine identity.** `SID_ENGINE_HARDSIDUSB = 9`, listed as "HardSID USB 6581" (2304)
  and "HardSID USB 8580" (2305), like ReSID's two entries, so the SID model survives
  choosing the engine: the model picks the socket when a SID's socket is "auto".
- **Open never fails for a missing unit.** The engine's open only starts the library's
  service thread; the unit is found and opened in the background, and looked for again
  every 2 s. A `SidEngine` in vicerc is read before VICE's log exists and before its
  emulation thread runs; a failing open would also lose the setting.
- **The unit stays open** while the sound system is set up again (VICE closes and opens
  its sound on many setting changes, and vsid on every tune with another SID count);
  it is closed, silently, when the engine is switched away or VICE exits
  (`sound_close()` while `archdep_is_exiting()`, with an `atexit()` fallback).
- **Reads** of $00-$18 return the shadow; $19-$1F return -1, so VICE's own fallback
  gives the paddles and a pseudo-random OSC3/ENV3, as for the other hardware engines.
- **Sockets.** Each VICE SID (up to 10) plays on socket 1-4, off, or auto. Auto takes
  the first free socket of the favourite list for the SID's model
  (`SidHardSIDUSBPrefer6581`, `SidHardSIDUSBPrefer8580`, e.g. "2 3"), else the lowest
  free socket holding its model, else one with the other model (logged). The model is
  the machine's (`SidModel`, `Sid2Model`...; vsid sets them from each tune). A socket
  with no chip is never written to. The engine looks at the SID count and the models
  every 64 heartbeats, so a change is followed whatever set it.
- **Choosing the engine while a program plays** starts the unit from VICE's own SID
  registers, so the music goes on (checked on the 4U).
- **Snapshots** keep each SID's 25 registers in a `SIDHARDSIDUSB` module; loading one
  starts an epoch from them.
- **Settings.** GTK3: a HardSID USB section on the SID page (unit, from the units
  plugged in; timing; latency; pitch; the chip in each socket; where SIDs 1-4 play; a
  status line refreshed twice a second). SDL2: a submenu in the C64 and C128 SID
  menus. Command line: `-hsusb*`. All documented in `vice.texi`.
- **Status bar.** The legacy hardware engines open their device once, when the engine
  is chosen; if that fails they log a line and the setting is refused, so VICE quietly
  stays on the engine it had (usually reSID). HardSID USB stays selected and keeps
  trying, so it tells the user instead: when the unit can't be played (not connected,
  in use by another program, failed) the reason goes on the status bar and stays
  there, and when the unit is back a "ready"/"playing" line fades out
  (`ui_display_statustext()`, from the heartbeat, only on a change). GTK3 shows it;
  SDL2's `ui_display_statustext()` is a stub, so there it's the log and the Status
  item of the settings menu.
- **Build.** `--disable-hardsidusb`; on by default where IOKit (macOS) or libusb-1.0
  (Linux, Windows) is found. macOS links IOKit and CoreFoundation, Windows CfgMgr32 and
  WinMM, Linux `-pthread` (VICE adds it only for GTK3).

## 6. Testing

### 6.1 Without hardware

`make -C vice/src/lib/libhardsidusb/tests` runs six suites, about 2.9 million checks:

| Suite | What |
|---|---|
| protocol | flipSID's encoder vectors, byte-exact status blocks from its bring-up runs, the fill rule, #423 |
| sequences | silence, reset, test tone |
| adapter | tempo and pitch arithmetic, the write floor and its repayment, flipSID's vectors and VICE's clocks |
| device | the open sequence, refusals, unplug, timeouts, partial sends, the 65,535-package wrap, reckoning |
| ring | order, all-or-nothing pushes, index wrap, two threads |
| scheduler | a minute of a tune checked write by write against track + L; an early anchor; units 500 ppm fast and slow for ten minutes; raw and corrected pitch; pause and restore order; a stalled emulation; low-latency bursts; a configuration change; unplug; quiesce |

The simulated 4U (`tests/mock_transport.c`) executes the packages it receives on a fake
clock and counts anything the real unit might not survive (ring overflow, protocol
errors, writes under the 6-cycle floor). These tests found four real problems before
the first hardware run: the first epoch aborted the open's chip reset; an underrun left
a note sounding; a burst or a prime could follow a still-playing write by 4 cycles;
and the position estimate drifted by up to a package.

### 6.2 On the 4U (macOS 27, arm64)

With the 4U's output recorded on a Focusrite Scarlett's inputs 3+4:

| Test | Result |
|---|---|
| `hsusb-probe status` | opens, mode 0x0081, closes |
| A4 on each socket | 440 Hz on all four, -30 dB (6581s), -33 dB (8580), clean silence after |
| vsid, Commando, 30 s | plays throughout; no late write, no underrun; headroom held at about 39.5 ms; the unit's clock measured -1 to -14 ppm |
| Digi tune under full CPU load, L = 20/30/40 ms | no late write, underrun or halt |
| Monitor (pause) for 3 s | silent within 0.25 s; plays again at once on leaving |
| Warp for 5 s | silent; plays from the right place after |
| Low-latency mode, digi tune | plays, about 11 ms queued |
| x64sc and x128, a note POKEd from BASIC | 421.1 Hz from register 7168 (corrected pitch) |
| Quit | the unit silent with $18 = 0 after exit |

Problems found on the hardware and fixed: the probe tool left a note droning when the
unit was busy (now it always silences before closing); a write a cycle before its
heartbeat restarted the timeline (4.6). Found and not ours: a VICE start-up dialog (an
empty `-config` file) and an audio output that stops taking samples both stall the
emulation, and the unit then goes silent as designed.

### 6.3 Reviews

Two independent reviews read the code without the author's conclusions: one of the
library's concurrency and timing, one of the VICE integration. Their confirmed
findings were all fixed: giving the same configuration again restarted the clock
adapter mid-epoch; a USB timeout during a halt lost the silence; a BEGIN during play
didn't halt the old timeline; the cycle conversion's cost grew with the epoch's length;
an engine chosen mid-tune started from an empty register shadow; the GTK status timer
read the library's handle without VICE's main lock; the engine could be forced onto
machines it isn't for; the configuration was followed only through the sound system;
string resources leaked; configure on Windows tied HardSID USB to USBSID-Pico. The
library ones have regression tests that fail without the fix.

### 6.4 Not yet tested

- Windows and Linux on hardware (the code compiles with MinGW-w64 64- and 32-bit and
  links against libusb 1.0.30; the libusb transport is flipSID's, which has run on
  both).
- The UPlay and the Uno (no unit available; built from JSIDPlay2's code).
- Two units at once; a unit unplugged while playing (simulated only); system sleep.
- Snapshots on hardware; 2SID and 3SID tunes on hardware (simulated only).

## 7. Known limitations

- The unit plays L behind VICE's own audio and video (40 ms by default).
- After VICE crashes or is killed (SIGTERM isn't caught by VICE), the unit keeps its
  last registers; it is reset when it is opened again, or with `hsusb-probe silence`.
- $1B/$1C can't be read from the chips over USB.
- A speed other than 100 % silences the unit (v1); following the speed would be
  possible with a scaled adapter rate.
- One unit per VICE; more SIDs than sockets aren't played.
- The UPlay's relay-release word (0x80) is byte-identical to a SID write of $00 on that
  model; it comes from the reference code and has never run on a unit.
- The emulation thread's priority is VICE's; a starved emulation thread shows up as a
  stale heartbeat (silence) rather than as late writes.

## 8. Possible next steps

- Windows and Linux test runs, then the latency default per platform.
- Share the library with flipSID (its tests would run against the C core).
- Follow speeds other than 100 % (tempo scaled, pitch kept).
- Hotplug notifications instead of the 2-s re-list.
- Offer the engine on the VIC-20, Plus/4 and PET SID cartridges (their SID clock differs
  from the CPU clock, so tempo and pitch need separate rates).
- Upstream: the two small core changes (the pause hook and the USBSID fix) can go on
  their own; the engine is self-contained.
