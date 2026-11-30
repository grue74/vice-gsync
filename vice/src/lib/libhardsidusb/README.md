# libhardsidusb

Real SID chips in HardSID USB units (the **4U**, the **UPlay** and the **Uno**),
driven directly over USB, with no vendor driver and no `hardsid.dll`. VICE's
"HardSID USB" SID engine is built on it.

- **macOS**: IOKit directly. Nothing to install.
- **Linux**: libusb 1.0 (1.0.21 or later), plus a udev rule so that a normal
  user may open the unit.
- **Windows**: libusb 1.0, with the WinUSB driver bound to the unit by Zadig
  in place of the vendor's driver.

Only the 4U has run on hardware. The UPlay and the Uno are supported from the
reference code (JSIDPlay2) and have never run on a unit: reports are welcome.

The library is plain C99 with no VICE dependency, so other programs can use
it; `hsusb.h` is its whole public API.

## Setting up the unit

### macOS

Nothing: plug the unit in. Only one program can have the unit at a time; the
log names the program that has it ("in use by flipSID (pid 1234)").

libusb is never used on macOS: its interface claim (libusb 1.0.28 and later)
asks for the properties of the unit's isochronous endpoints, which panicked
the kernel of macOS 26.3.1 to 26.6.2 (libusb issue #1762).

### Linux

Install the udev rule `70-hardsid.rules` (in this directory), then replug the
unit:

    sudo cp 70-hardsid.rules /etc/udev/rules.d/
    sudo udevadm control --reload-rules
    sudo udevadm trigger --subsystem-match=usb --attr-match=idVendor=6581

Without the rule (or root) the log says "the unit couldn't be opened: ... (no
permission: install the udev rule 70-hardsid.rules)".

The 4U declares two isochronous endpoints it doesn't use, and their bandwidth
is reserved from the moment it is plugged in. A USB sound card on the same
USB controller can then run short of bandwidth ("Not enough bandwidth for
altsetting" in the kernel log), and its stalls can starve the 4U too. The
remedy that worked: the sound card behind a USB 2.0 hub, the 4U on a port of
its own.

### Windows

The vendor's driver has to go, and WinUSB takes its place, once per model
(the 4U, the UPlay and the Uno are three entries in Zadig):

1. In Device Manager, uninstall the HardSID's driver ("Delete the driver
   software for this device" ticked), and reboot.
2. Run Zadig (https://zadig.akeo.ie), choose Options > List All Devices, pick
   the "HardSID 4U" (USB ID 6581 8580), choose **WinUSB** and press
   "Replace Driver" (or "Install Driver").
3. Plug the unit out and in.

Programs that use the vendor's `hardsid.dll` no longer see the unit then
(VICE's old "HardSID" engine, which used that DLL, is gone from the Windows
build); programs that use WinUSB (VICE's
"HardSID USB" engine, ACID64, flipSID) do. Zadig can put the vendor's driver
back the same way.

When the unit is plugged in but can't be used, the log says why: "has no
WinUSB driver" (step 2 is needed), or "couldn't start it for lack of USB
bandwidth" (see the Linux note above: a USB sound card on the same controller).

## Using it in VICE

Choose the SID engine "HardSID USB 6581" or "HardSID USB 8580" (Settings >
Audio > SID; `-sidenginemodel 2304` or `2305`) in x64sc, x64, xscpu64, x128 or
vsid. The model chosen is the model the machine asks for: with a socket set
to "auto", it picks a socket holding that model.

| Resource | Option | Meaning |
|---|---|---|
| `SidHardSIDUSBDevice` | `-hsusbdevice` | The unit's USB location ("0-1.2"), or `auto` for the first unit found |
| `SidHardSIDUSBTiming` | `-hsusbtiming` | 0: cycle exact (every write at its emulated cycle, `SidHardSIDUSBLatency` behind the emulation); 1: low latency (each burst of writes as soon as it is complete) |
| `SidHardSIDUSBLatency` | `-hsusblatency` | 10-200 ms, default 40 |
| `SidHardSIDUSBPitch` | `-hsusbpitch` | 0: corrected (the unit clocks its chips at 1 MHz, so PAL music would play 25.7 cents sharp and NTSC 38.9 cents flat; the frequency registers are rescaled); 1: raw. The tempo is right either way |
| `SidHardSIDUSBClockPPM` | `-hsusbppm` | The unit's clock against 1 MHz, -2000 to 2000 ppm (it is measured and followed anyway) |
| `SidHardSIDUSBSocketChip1`..`4` | `-hsusbchip1`..`4` | The chip in each socket: 0 none, 1 6581, 2 8580 |
| `SidHardSIDUSBSocket1`..`10` | `-hsusbsid1`..`10` | Where SID n plays: -1 off, 0 auto (a free socket holding its model), 1-4 a socket |
| `SidHardSIDUSBPrefer6581`, `SidHardSIDUSBPrefer8580` | `-hsusbprefer6581`, `-hsusbprefer8580` | The sockets a SID of that model on auto tries first, in order ("2 3"); then any socket holding the model, then the other model. Empty: the lowest socket holding the model. Sockets 1-4, each once; anything else is refused |

A 4U wired 6581, 6581, 6581, 8580, playing an 8580 tune on socket 4 in vsid:

    vsid -sidenginemodel 2305 -hsusbchip4 2 tune.sid

The same unit, with the 6581 in socket 2 as the favourite (socket 3 next) for
6581 music, whatever the machine or the tune asks for:

    x64sc -sidenginemodel 2304 -hsusbchip4 2 -hsusbprefer6581 "2 3"

What to expect:

- The unit is opened when the engine is chosen, and found again every 2 s
  while it isn't plugged in; choosing the engine never fails for a missing
  unit.
- Pause, the menus, the monitor and warp silence the unit within a few
  milliseconds; on resume the registers are written back (control registers
  last) and playing goes on. Sounding notes restart from their attack: a chip
  can't be put back into the middle of an envelope.
- The emulation is paced by the audio device: if that device stops taking
  samples, the emulation stops, and so does the unit.
- VICE's own audio and the unit's are not in step: the unit plays the
  latency behind the emulation.
- $1B and $1C (OSC3, ENV3) can't be read back over USB in time. VICE answers
  them from a silent FastSID that gets the same writes (noise from voice 3
  and its envelope behave like a SID's); the other hardware engines still give
  VICE's pseudo-random value.
- A machine with more SIDs than the unit has sockets plays the extra SIDs on
  no socket (logged).
- The unit keeps its registers while it has power. After VICE crashes or is
  killed, the last note may sound on until the unit is opened again (the open
  resets every socket), or run `hsusb-probe silence`.

`VICE_HARDSIDUSB_DEBUG=1` in the environment adds the library's debug lines
to VICE's log: epochs, halts with their reasons, and a health line every 5 s
(writes, late writes, underruns, the queue, the headroom, the trim, the
unit's measured clock).

## How it works

The library runs one service thread that does all of the USB I/O (macOS
requires one thread for a claimed interface). The emulation stamps every
register write with its cycle and puts it in a lock-free ring, with a
heartbeat (cycle, host time, live) every 1,000 cycles. The service thread:

- converts cycles to the unit's 1 MHz clock exactly (any machine clock,
  integer arithmetic with a remainder), with the unit's 6-cycle write floor;
- places each write on a timeline that runs the latency behind the
  emulation's real-time track. The track is taken from the heartbeats, and a
  headroom control keeps the earliest heartbeat of the last second the
  latency ahead of its play time: a step later at once when writes come close
  to late, a slow slew (2,000 ppm) back when there is more than enough;
- knows where the unit is from the lower bounds its status reads give, carried
  on at the unit's measured rate (within about a millisecond);
- packs the writes into the unit's 512-byte packages, keeping at most 8 of its
  16 slots full (by its two cursors, never by its package count, which wraps);
- silences the chips on a pause, a stall or an underrun, and starts a new
  timeline when the emulation runs again.

`HARDSID-USB-DESIGN.md` and `HARDSID-USB-TECHNICAL.md` in the repository
this branch comes from have the details.

## Files

| File | |
|---|---|
| `hsusb.h`, `hsusb_service.c` | The public API and the service thread |
| `hsusb_sched.{h,c}` | The scheduler: epochs, the gate, the timeline, low-latency mode |
| `hsusb_adapter.{h,c}` | Emulated cycles to the unit's clock, pitch, the write floor |
| `hsusb_ring.{h,c}` | The producer-to-service record ring |
| `hsusb_device.{h,c}` | The unit: open sequence, fill rule, reckoning, failures |
| `hsusb_protocol.{h,c}` | The wire format: package encoder, blocks, status |
| `hsusb_sequences.{h,c}` | Silence, reset, test tone |
| `hsusb_transport.h`, `hsusb_transport_common.c` | The USB seam |
| `hsusb_transport_iokit.c` | macOS |
| `hsusb_transport_libusb.c`, `hsusb_windows.{h,c}` | Linux and Windows |
| `hsusb_platform.{h,c}` | Clock, threads, locks, atomics, thread priority |
| `tests/` | Standalone tests against a simulated 4U: `make -C tests` |
| `tools/hsusb-probe.c` | `list`, `status`, `note <socket>`, `silence`: `make -C tools` |
| `70-hardsid.rules` | The Linux udev rule |

## Origin

Ported from the HardSID USB driver of flipSID
(https://gitlab.com/dahliazone/c64/flipsid) by its author, Max A. Vilkki
a.k.a. codise, with the help of Claude Opus 5.5 (Anthropic). The protocol's
evidence: the vendor's client library and everything that descends from it,
one USB capture of ACID64 driving a 4U, and flipSID's measurements on a 4U.

GPL-2.0-or-later, as VICE.
