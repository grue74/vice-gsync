# 07 — flipSID HardSID USB bring-up: lessons, gotchas, verified vs unverified

Sources read (all read-only, under `/Users/nimda/projects/flipsid`):

- `docs/hardsid-bringup-log.md` (690 lines, read in full)
- `docs/hardsid-usb.md` (915 lines, read in full)
- `docs/DESIGN.md`: §2.1 "Underruns under full CPU load" (l. 247–546); §7.3 (l. 5789–8366):
  "Scope and status" (5791), "Scheduler, pacing and the running gate" (6208), "The scheduler
  as built" (6282), "Pitch and calibration as built" (6680), "The UPlay and the Uno as built"
  (7210), "Protocol as we will implement it" (7467), "Clock, tempo, pitch and drift" (7586),
  "Sockets, chips and profiles" (7628), "USB transport and per-platform setup" (7682),
  "The setup help as built" (7742), "The dropout warning as built" (7809), "Failures" (7870),
  "Failures as built" (7884), "Tests without hardware" (8013), "Bring-up checklist" (8044),
  "Effort and task list" (8099); §10 decisions (9392–9440)
- `CHANGELOG.md` HardSID entries (l. 112–139, 210–266, 319, 330)
- `README.md` l. 180–207; `assets/dist/linux/70-hardsid.rules`; `src/ui/hardsid_setup_window.cpp`
  l. 100–175 (Zadig text)
- `src/hardsid/include/flipsid/hardsid/{protocol.h,transport.h,device.h,windows_usb.h}`,
  `src/hardsid/transport_libusb.cpp`, `src/hardsid/transport_iokit.cpp` (grepped),
  `src/core/sidout/include/flipsid/sidout/*.h` (constants), `src/core/sidout/sequences.cpp`
- `tools/hardsid_probe/{main.cpp,commands.cpp(printUsage l.1268),iokit_stage.c,iokit_queue.c}`,
  `tools/hardsid_play/main.cpp` (printUsage l. 89)
- `tests/hardsid_protocol_test.cpp`, `tests/hardsid_device_test.cpp`,
  `tests/hardsid_windows_usb_test.cpp`, `tests/sidout_sim_device.h`, list of `tests/sidout_*_test.cpp`

---

## 0. TL;DR — the ten things that will bite VICE if ignored

1. **Never use libusb on macOS for the 4U.** `libusb_claim_interface` (libusb >= 1.0.28)
   calls `GetEndpointPropertiesV3` on every endpoint, and for the 4U's isochronous endpoints
   that **kernel-panics macOS 26.3.1 .. 26.6.2** (IOUSBHostFamily data abort, `far 0x3`;
   libusb issue #1762). VICE's existing configure links system libusb via pkg-config for
   USBSID — a HardSID path through that libusb on macOS would panic the user's Mac. Use
   IOKit with `IOUSBDeviceInterface182` / `IOUSBInterfaceInterface190`, no pipe-property
   query, pipes by descriptor order (pipe 1 = 0x81 IN, pipe 2 = 0x02 OUT).
2. **`pkgCount` (status 0x18) is NOT a queue length.** It is a running 16-bit count of packages
   received since the last abort/mode block. Fill by the cursors:
   `inUnit = ((circ - play) & 0x1FFF) / 0x200`, send only while `inUnit + n <= 8`.
3. **`pkgCount` wraps: the 65,535th package reads `0xFFFF`**, the same value as "abort in
   progress". A rule "never send while pkgCount == 0xFFFF" stopped the unit for good after
   **16 min 22 s** of continuous play (#423, Windows). Never gate sends on pkgCount; wait out
   only *your own* abort.
4. **Write floor = 6 device cycles**: a delay of 4 or 5 before a write executes as 6 (measured),
   so un-accounted short gaps make the unit run slow (~2 ppm tempo per write/s). Bare delay
   words are exact from 4. Encode `max(delay,6)` before a write and repay the debt from later
   delays.
5. **The unit runs at 1 MHz, not the C64 clock.** Tempo must always be corrected
   (`dev = c64cycles * 1e6 / c64Hz`); pitch correction (`Fn' = round(Fn * c64Hz/1e6)`) is an
   option; PAL uncorrected = +25.73 cents, NTSC = −38.91 cents.
6. **Linux: the 4U's unused isochronous endpoints reserve USB bandwidth from plug-in**
   (0x04 OUT 512 B/ms, 0x83 IN 64 B/ms in its only alt setting). A USB sound card on the same
   root hub then fails `Not enough bandwidth for altsetting` and its stalls starve the 4U.
   Windows instead refuses the second device to start (Code 10 / `CM_PROB_FAILED_START`,
   `0xC000009A`) — only the 4U's power switch frees it.
7. **Windows: libusb's IOCP completion thread runs at normal priority** and every transfer waits
   for it; under load (24 High-class spinners) the 4U played 13–18 % slow. flipSID raises that
   thread to `THREAD_PRIORITY_TIME_CRITICAL`. Also `timeBeginPeriod(1)` while open (2 ms sleeps
   become 15.6 ms otherwise; Windows 11 drops SDL's 1 ms for minimized apps).
8. **macOS: `CFRunLoopRunInMode(mode, 0.002)` can return 170–270 ms late under load** (timeout
   delivered by a libdispatch worker). Use a `CFRunLoopTimer` in the private run-loop mode.
9. **The unit has its own 12 V supply**: it keeps sounding through unplug, crash, host sleep.
   Every exit path must queue the silence (+`$18=0`) and wait for the queue; provide a
   `silence` emergency command; never do USB I/O from a signal handler.
10. **Never hit a full ring** (16 slots): cursors are modulo ring, 16 queued reads as 0. Cap at
    8 and add a host-time "reckoning" guard. Writing into a full ring was never tested.

---

## 1. Kernel panic (macOS) — full details

Source: `docs/hardsid-bringup-log.md` l. 15–21, 227–255; `docs/hardsid-usb.md` l. 870–891;
DESIGN l. 7684–7699, 9401–9406.

- **When**: 2026-10-10 17:11:43, `hardsid_probe open` built with **libusb 1.0.30**.
- **Host**: Mac mini Mac14,3 (M2), **macOS 26.6.2 (25G83), arm64**. 4U on a USB-C hub
  (location 0x00120000 under a "USB2.1 Hub"), full speed.
- **Signature**: "Kernel data abort" in `com.apple.iokit.IOUSBHostFamily`, `far 0x3`, panicked
  task `hardsid_probe`; machine restarted.
- **User stack**: `libusb_claim_interface` → `darwin_claim_interface` → `get_endpoints` →
  `darwin_get_pipe_properties` at `darwin_usb.c:274` = the `GetEndpointPropertiesV3` call after a
  successful `GetPipePropertiesV3`. Already done before it: open, set configuration, interface
  open, `GetNumEndpoints`, at least one `GetPipePropertiesV3`. **Nothing had been sent to the unit.**
- **Root cause (research, from web + this Mac's kernelcache disassembly; not tested beyond runs)**:
  known macOS regression, libusb issue **#1762** "Kernel Panic in libusb_claim_interface on macOS
  Tahoe 26.3.1" (closed as not a libusb bug); also EspoTek Labrador #427 / PR #445. Arrived in
  **26.3.1** (26.3.0 reported fine), still in 26.6.2. Trigger: a **low/full-speed device with an
  isochronous endpoint** in the queried alt setting + `GetEndpointPropertiesV3` on it; the kernel's
  "mult" helper reads a SuperSpeed companion descriptor that isn't there (NULL+3). libusb makes that
  call since **1.0.28**. On the 4U it would be pipe 3 (0x83). Bulk pipes never reach the helper;
  nor do pipe creation and transfer paths.
- **Safe path (runs 1–4, iokit_stage.c)**: `USBDeviceOpen`, `GetConfiguration` (read 0 on a cold
  unit) + `SetConfiguration(1)` (sticky after close), `USBInterfaceOpen` (worked although Brave and
  Spotify held device user clients), `GetNumEndpoints` = 4, `GetInterfaceNumber`,
  `CreateInterfaceAsyncEventSource`, `ReadPipeAsyncTO` / `WritePipeAsyncTO` on pipes 1 and 2.
  **No pipe-property query of any kind.**
- **IOKit gotchas found** (`transport_iokit.cpp`):
  - A matching dictionary with `idVendor` alone finds nothing: match every `IOUSBHostDevice`
    (`IOServiceMatching("IOUSBHostDevice")`, l. 140, 756) and check the vendor yourself.
  - Uses `kIOUSBDeviceInterfaceID182` (l. 163) and `kIOUSBInterfaceInterfaceID190` (l. 470): the
    old interfaces, no V3 property calls.
  - Pipe order = descriptor order (undocumented by Apple; IOUSBFamily fills it that way; Chrome's
    old IOKit backend and libusb's fallback rely on it). A wrong guess gives an I/O error, not a panic.
  - Async transfers with kernel timeouts so a timed-out send still reports its byte count; a
    watchdog `CFRunLoopRunInMode(mode, 0.25)` then `AbortPipe` if the kernel's timeout never comes
    (l. 607–617).
  - `kIOReturnUnderrun` = short read, treated as success (l. 101). Error mapping l. 100–112
    (`ExclusiveAccess`/`NotPermitted`/`NotPrivileged` → Access; `NoDevice`/`NotAttached`/`Offline` → Gone).
  - Refused `USBDeviceOpen`: read registry property `UsbExclusiveOwner` (e.g. `"pid 71004, flipSID"`)
    to name the holder (run 23, verified for another flipSID only).
  - Hotplug via `IOServiceAddMatchingNotification` (ran first in run 18, worked).
  - Apple-silicon laptops ask the user to allow a new accessory (not the Mac mini). Hardened
    runtime/sandbox: unverified; needs an unsandboxed app.
- **If libusb on macOS is ever wanted again**: a force-included header hiding the newer
  `kIOUSBInterfaceInterfaceID550…800` macros makes libusb 1.0.30 fall back to old
  `GetPipeProperties` calls that never reach the helper — **checked by compiling only, never run**.
- **Also from libusb Darwin source reading** (DESIGN l. 7724–7733): `libusb_init_context` (and every
  hotplug arrival) runs `darwin_cache_device_descriptor()` which **opens every device on the bus**
  (`USBDeviceOpenSeize`), sends a GET_DESCRIPTOR control request (1 retry, unsuspend on failure),
  may `SetConfiguration(1)`, and closes. Starting libusb is not "no contact". It also spawns
  thread `org.libusb.device-hotplug`. `libusb_get_configuration` on Darwin returns a cached value
  (stale in long-lived processes).
- Which other macOS versions panic, and which endpoint exactly: unknown. Report to Apple suggested.

**VICE implication**: `src/lib/libhardsidusb` needs an IOKit backend on macOS (C is fine: iokit_stage.c
and iokit_queue.c are plain C99 + IOKit/CoreFoundation, ~400 and ~290 lines). VICE's configure must
not route HardSID through `-lusb-1.0` on Darwin.

---

## 2. Linux USB bandwidth issue (isochronous endpoints)

Source: `docs/hardsid-usb.md` l. 84; DESIGN l. 7809–7869; README l. 194–202; CHANGELOG l. 257–260.

- 4U descriptor (run 1, 46 bytes):
  `09 02 2e 00 01 01 00 c0 69 | 09 04 00 00 04 ff 00 ff 00 | 07 05 81 02 40 00 00 |
  07 05 02 02 40 00 00 | 07 05 83 01 40 00 01 | 07 05 04 01 00 02 01`
  → one interface, **alt 0 only**, class FF/00/FF, self-powered, 210 mA; endpoints 0x81 bulk IN 64,
  0x02 bulk OUT 64, 0x83 iso IN 64 interval 1, **0x04 iso OUT 512** interval 1. bcdUSB 2.00,
  full speed, bcdDevice 0x0001, no serial string.
- Because the iso endpoints are in the only alt setting, **the host controller reserves their
  bandwidth at enumeration**, used or not.
- Found 2026-10-26 on Garuda (Arch, PipeWire 1.6.8, AMD 500 Series chipset xHCI): a Razer USB sound
  card on the same root hub lost its streaming altsetting about once a second
  (`Not enough bandwidth for altsetting 2` in `journalctl -k`), PipeWire rerouted the stream and
  back, and the stalls **starved the 4U's feed** (it follows the audio clock) → "HardSID slows down".
- **Fix that worked**: sound card behind a USB 2.0 hub (own transaction translator), 4U on the root
  port: 115 s, queue ~100 ms, 0 underruns. Other fixes: another controller; or "Play through this
  computer" off → flipSID's null audio device keeps time, no sound card involved.
- Diagnostics given to users: `lsusb -t`, `journalctl -k -b | grep -i 'not enough bandwidth'`.
- flipSID's `DropoutWatch` (`apps/flipsid/device_policy.h`): 4 audio reroutes within 10 s, or 3
  SID-out underruns within 30 s → warning; clears 30 s after the last event. Thresholds are guesses
  from one machine. Whether other controllers share one budget across root ports: unverified.
- Applies to anything isochronous (headset, mic, webcam, a second HardSID). Two 4Us: each on its
  own controller or behind its own USB 2.0 hub.
- **Windows variant** (2026-10-27, same machine, WinUSB): no dropouts; the second to start is refused.
  4U first → Razer open fails "Resource unavailable". Razer first → 4U Code 10,
  `CM_PROB_FAILED_START`, problem status `0xC000009A` STATUS_INSUFFICIENT_RESOURCES, and libusb
  doesn't list it ("not connected"). Unticking frees nothing; **only the 4U's power switch**;
  Windows does not restart it by itself. [UNVERIFIED] start order vs plug order.
- **VICE implication**: this is environment, not code, but VICE docs (vice.texi) should carry the
  explanation, and an underrun counter/log line helps users diagnose. VICE's own sound output via
  a USB sound card is exactly the failure configuration.

---

## 3. Windows driver issues

Sources: `docs/hardsid-usb.md` l. 85, 109; DESIGN l. 5867–5869, 7717, 7793–7807, 7839–7862, 8132;
`src/hardsid/include/flipsid/hardsid/windows_usb.h`; `src/ui/hardsid_setup_window.cpp` l. 120–141;
CHANGELOG l. 131–135, 212–224.

- **Setup**: remove the vendor driver (Device Manager → uninstall with "Delete the driver software
  for this device" ticked) → **reboot** → Zadig (https://zadig.akeo.ie/) → pick "HardSID 4U"
  (USB ID 6581 8580; UPlay 8581, Uno 8582) → WinUSB → Install Driver. **Once per model.**
  If HardSID is missing from Zadig's list the official driver is still installed; **don't** use
  "Options > List All Devices" to get around it (flipSID's explicit advice).
- Verified: Windows 11, 4U with WinUSB via Zadig, from 2026-10-27, confirmed by user 2026-11-10.
  The unit's owner reports ACID64 working this way too (ACID64 on Win11 + WinUSB + USB2 hub is the
  "known good reference").
- **Without WinUSB, libusb doesn't list the unit at all** (Device Manager: `CM_PROB_FAILED_INSTALL`).
  It is NOT an `OpenRefused`; the row just said "Not connected". flipSID added
  `hardsid::unusableUnits()` (CfgMgr32: present `USB\VID_6581&PID_858x` whose driver service isn't
  WinUSB → `UnusableReason::NoDriver`; started-failed with bandwidth → `NoBandwidth`), polled every
  2 s, so it opens once Zadig is done. Whether that pick-up works without restart: not noted.
- **Timer resolution** (#361): `beginFineTimer()`/`endFineTimer()` (counted `timeBeginPeriod(1)`)
  while a unit is open; measured 2 ms sleep = 15.5 ms without, 2.8 ms with. Also opts out of
  Windows 11 dropping the resolution for a minimized/hidden process. Called in `LibusbTransport::open`
  (`transport_libusb.cpp` l. 179) and `close` (l. 241).
- **libusb completion thread** (#448): libusb 1.0.30 `windows_common.c` `windows_iocp_thread`
  completes all transfers at normal priority. `processThreadIds()` before `libusb_init_context()`,
  then `raiseNewCompletionPortThreads(before, 200ms)` lifts new threads waiting on an IOCP
  (`NtQuerySystemInformation`: Waiting/WrQueue, not started in ntdll) to `TIME_CRITICAL`
  (`transport_libusb.cpp` l. 355–378). Measured: 24 High-class spinners → 13–18 % slow, beeps 3.5 s
  off, underruns, `busy` in thousands; with the thread raised → clean. MMCSS "Pro Audio" showed no
  measurable benefit (kept anyway). Linux needs no counterpart (sync transfers reaped on the caller's
  thread).
- **Per-OS clock calibration differs**: same 4U on the same machine read −17 ppm on Windows, −46 ppm
  on Linux/macOS. Late writes first seen on Windows were a Linux clock setting reused. Store the ppm
  per host, or keep it 0 and rely on drift trim.
- Power notices on Windows (`WM_POWERBROADCAST`) / sleep hold (`SetThreadExecutionState`): not built.
- libusb sources on Windows: `os/events_windows.c os/threads_windows.c os/windows_common.c
  os/windows_winusb.c`, `windows_hotplug.c` with `LIBUSB_WINDOWS_HOTPLUG=1`, and `windows_usbdk.c`
  (must stay: `windows_common.c` references its backend unconditionally); link `user32`.
- Future idea (#449, p3): WinUSB directly (overlapped `WinUsb_WritePipe`/`ReadPipe`), no libusb
  helper thread.

---

## 4. Protocol facts (exact constants) — `protocol.h`

| Item | Value |
|---|---|
| VID / PIDs | 0x6581 / 0x8580 4U, 0x8581 UPlay, 0x8582 Uno |
| Config / interface | 1 / 0 |
| Endpoints | OUT 0x02 bulk (packages, blocks), IN 0x81 bulk (status), 64-byte packets; iso 0x04/0x83 unused |
| Timeouts | `transferTimeoutMs = 250`, `pollTimeoutMs = 500`, `pollIntervalUs = 2000` |
| Word | 2 bytes: **data, then command** |
| SID write (4U) | command `(socket << 5) \| reg`, socket 0–3, reg 0x00–0x18 |
| SID write (UPlay/Uno) | `0x80 \| reg` (relay selects chip) — untested |
| Delay | `0xEE` = `data` cycles; `0xEF` = `data*256`; 0 → nothing; <256 `n EE`; low byte 0 `hi EF`; else `hi EF lo EE`; >65,535: `FF EF` words (65,280 each) first |
| End marker | `0xFF 0xFF` |
| `minDelay` | 4 (no EE word under 4; 1–3 padded, debt repaid) |
| `minWriteDelay` | 6 (measured) |
| `maxPairDelay` | 0xFFFF |
| Package | 512 B (`packageSize`), 256 words; shape A ≤ 254 words + `FF FF` + zeros (default, the one verified) |
| Shape B | exactly 256 words, no FF FF (untested on unit) |
| Stream/vendor | full 256-word packages, 4 per 2,048-byte transfer; flush ends FF FF; flush at 255 words filled to 256 (untested on unit) |
| Hi/lo pair | never straddles two packages |
| First word | never `FF FF` except in the two blocks (`FF FF 00 00` = "set mode 0"!) → **never send an empty package** |
| Mode block | `FF FF 01 00` + 508 zeros; skip if `(sysMode & 0x0F) == 1`; poll `sysMode == 0x0081` ≤ 500 ms (measured 3.2 ms) |
| Abort block | `FF FF FF FF` + 508 zeros; only when pkgCount != 0 or cursors/reckoning say queued; poll pkgCount → 0 (reads 0xFFFF first, 0 after 6–12 ms; mode stays 0x0081) |
| Status | 64 B LE: 0x18 pkgCount, 0x1A playCursor, 0x1C circBuffCursor, 0x1E sysMode; 0x12 = 0x2000, 0x16 = 0x07D0 always (meaning unknown); 0x20–0x3F ≈ first 32 bytes of ring slot 0x2000 (inferred) |
| Ring | `ringBase 0x2000`, `ringSize 0x2000` (16 × 512), cursors 0x2000..0x3E00 step 0x200 |
| inUnit | `((circ - play) & 0x1FFF) / 0x200`; cold = 0; idle-after-use = 1 forever |
| Fill | `maxPendingPackages = 8`; idle counts as 1 (takes 7) |
| `ringFreeBytes` | vendor formula; equal cursors → 0x2000 (so full reads as empty) |
| UPlay/Uno power | cmd `0xF0`, bits: 5V off 0x01, reset released 0x02, muted 0x04. On: `F0←4`, 60 ms, `F0←2`, 10 cycles. Off: `F0←6`, 60 ms, `F0←7`. Relay: `0xA0` SID1 / `0xC0` SID2, release `0x80←0`, settle 30,000, interval 250,000 cycles |

Signatures worth mirroring in C (from `protocol.h`):
`constexpr unsigned packagesInUnit(uint16_t play, uint16_t circ)`,
`constexpr bool mayTakePackages(const Status&, unsigned count = 1)`,
`constexpr bool modeNeedsSetting(uint16_t sysMode)`,
`std::optional<Status> parseStatus(span<const uint8_t>)` (nullopt unless exactly 64 bytes),
`Package modeBlock()`, `Package abortBlock()`,
`class PackageEncoder { bool add(const DeviceOp&); std::optional<PackageInfo> take(Package&);
uint64_t debt(); uint64_t heldCycles(); uint64_t rejected(); void reset(); }`,
`struct PackageInfo { uint16_t words, writes; uint64_t cycles; }`.

Status meanings as measured (`hardsid-usb.md` l. 143–169):
- `pkgCount`: running count since last abort/mode block; never decreases; idle unit read 8, 12, 1000.
- `playCursor`: slot of package **executing or executed last**; rests there when empty.
- `circBuffCursor`: where next lands; moves immediately on receive.
- A status read is **live** (read right after send shows circ moved).
- After mode block on cold unit: play 0x3E00, circ 0x2000 (one "in unit"). Abort block takes the slot
  at circ: during 0xFFFF cursors unchanged, then play = that slot, circ one further.
- Timings (on hub): 512-byte OUT 3–4 ms (later ~1.3 ms in run 13), status read ~1 ms.

---

## 5. Timing measurements (all on the user's 4U, macOS 26.6.2 arm64, hub)

| Run | What | Result |
|---|---|---|
| 3 | first status read | 64 B in ~1 ms |
| 5 | mode block | OUT 3.8 ms; 0x0081 3.2 ms later |
| 8 | abort to idle unit | OUT 4 ms; 0xFFFF 1.5 ms later; 0 12 ms after that |
| 10 | abort | 0xFFFF 2.7 ms after block, 0 at 8.7 ms |
| 9 | 1,000 shape-A 5,000-cycle packages (200/s) | 5.002 s, 0 timeouts, 0 partial; "−716 ppm" was **not** a measurement (probe timed against its own reckoning; 1.4 ms start offset) |
| 9 | first delay after abort | play cursor left the first 5,000-cycle package within 1.2 ms (one observation: first delay after abort may not count) → priming starts with a throwaway `04 EE` |
| 13 | hardsid_play Bionic Commando 20 s | 1,340 pkgs (66.7/s), 10,466 writes (521/s, peak 656), 5–6 in unit, lead 92–106 ms, 0 late/underrun/overflow/timeout; OUT ~1.3 ms |
| 14 | drift a vs b (126 writes/pkg at gap 4) | a 14,991.5 µs / 15,000-cycle pkg; b 15,235.8 µs → **1.94 µs per write** |
| 15 | gap 4 / gap 100 / bare delay words | +1.87 µs/write at gap 4; 0.00 at gap 100; bare-word runs spoilt by host stalls (60 ms status gaps) |
| 16 | gap sweep | gap 4 +1.9 µs, gap 5 +0.9 µs, gap ≥6 (6,8,12,20,50,100,255) 0 ±0.1; 256–1000 (EF words) 0; bare delay words 4–300 exact |
| 17 | Kapla Caves (digi) 30 s | 2,802 pkgs (93/s), 351,378 writes (11,678/s), 7 in unit, lead 90–93 ms, 0 late/underrun; clock +140 ppm ±681 |
| 17 | same **with USB journal (F_FULLFSYNC per call)** | **18 % slow**, unit down to 1 package; journal is for bring-up only |
| 18 | app, 24 tune starts / 3 min | 91,667 writes, 0 late/underrun/timeout/dropped/lost; busy 17, aborts 18; queue 97–105 ms vs 100 target |
| 19 | drift a, 40,000 pkgs, 600 s | **999,954.0 cycles/s = −46 ppm** ±66 (true ±35); earlier "+560 ppm" from 30 s runs was noise |
| user | Measure in app | −45 ppm (agrees) |
| 21 | pause→held | 12–13 ms; resume→playing 14 ms; seek fwd unit idle 10 ms |
| 22 | Stereophonik 2SID digi | **23,000 writes/s**; 8-package cap binds: queue 22–25 ms not 100, busy +500/s; resume burst 728 late writes (~4 ms burst) |
| 22 | restart in the tick of its abort | fixed: start within ~10 ms (was 33 ms off before fix) |
| quit | silence all + `$18=0` + wait + close | 45–66 ms |
| sim/doc | abort+silence on pause | ≤ ~15 ms |

Rules of thumb:
- 20 s of music gives the clock only to ±1,300–1,700 ppm; minutes are needed; a clock figure must
  come from **play-cursor steps** against host time, not from the host's reckoned end.
- A 60 ms host stall at 100 ms lead is close to an underrun; the 8-package cap means max lead is
  ~120 ms of sparse music, ~85 ms of digi (each package ≤ 15 ms or 254 words).
- Run 16's three "17–40 % slow" runs were **host stalls** (status reads 60 ms apart), not the unit.

---

## 6. Driver behaviour as implemented (rules VICE's C library should copy)

From `hardsid-usb.md` l. 641–716, DESIGN l. 7493–7510, `device.h`.

- **Open sequence**: open → read configuration, set to 1 **only if not 1** → claim interface 0
  (never detach a kernel driver) → read status → if mode not 1: abort if pkgCount != 0, then mode
  block, poll 0x0081 → abort if pkgCount != 0 → reset every socket that has a chip set (silence +
  reset with `$18 = 0`). Reset retried after Busy or a lone timeout for 500 ms. A warm unit nearly
  always gets the abort (harmless, run 8).
- **Claim**: `Access` or `Busy` (Linux's word for the same) = "in use", **not retried**. Other errors
  tried `claimAttempts = 3`, `claimRetryUs = 20,000` apart. `libusb_open` succeeds while another
  process holds the device; refusal comes at claim.
- **Fill rule**: read status before each transfer; send only while `inUnit + nInTransfer <= 8`; a
  2,048-byte vendor transfer only with ≤ 4 in unit. Driver's own abort polled to its end first.
- **Reckoning** (`reckonGuard`, on): each package gets a host-clock end time as if 1 MHz; tells idle
  from "executing last package" (both read 1); second fill limit (8 pending by reckoning). Corrected
  by every status read: later without limit when unit behind; earlier by at most 1/128 of the time
  since previous read, ≤ 2 ms (`reckonPullDivisor = 128`, `reckonPullMaxUs = 2000`). Reset at every
  claim.
- **Partial send**: a transfer that stopped after 1–511 bytes gets exactly its rest, once; failing
  that → Failed, close, reopen with full sequence. A transfer reporting full length is complete even
  if result is Timeout (Linux cancelled-but-completed path, Darwin adds bytes) → **never send a ZLP**.
  Whether macOS needs clear-halt after timeout: unverified.
- **Timeouts**: one that sent nothing leaves the package for retry; **3 in a row** (`maxTimeoutsInARow`),
  counted separately for status reads and sends → wedged ("switch the HardSID off and on").
- **Wedge by cursor**: >1 package in unit and play cursor still for 500 ms (`schedulerStallNs`);
  driver only reports `cursorStillUs()`, scheduler judges.
- **Stuck** (#423 fallout): primed/playing, nothing sent for 1 s (`schedulerStuckNs`) while every try
  is Busy → abort and prime again in the same tick; log driver state (pkgCount, cursors, reckoning).
- **Unplug**: `Gone` from any call closes; hotplug callback only sets a flag (it can fire inside a
  synchronous bulk transfer on the same thread).
- **Position**: start of the package the play cursor is on; good to one package; never steps back.
- libusb timeout 0 = infinite → clamp to ≥ 1 ms (`boundedTimeout`, `transport_libusb.cpp` l. 61).
- configuration/setConfiguration/claim have no timeout (OS-bounded).
- libusb hotplug registered without `LIBUSB_HOTPLUG_ENUMERATE`; vendor 0x6581, any product.
- Wire-protocol licence note: "independent implementation from protocol facts", single origin
  (vendor client library → JSIDPlay2 `hardsid.js`, Java/Android ports) + one third-party ACID64 USB
  capture. `hardsid.js` has no licence header; vendor code licence unverified; ACID64 GPL-3.0-or-later
  (do not copy its silence/reset sequences into GPL-2 code). Other code: `github.com/pjthulin/hardsid4u`
  (Python, MIT, libusb via Homebrew; its captures match the 4U descriptors byte for byte).

### Silence / reset sequences (flipSID's own, `sequences.cpp`)
- `sequenceWriteGap = 8` cycles between writes (first included); never write `$19–$1F`; no pitch
  correction inside sequences; `$18` only zeroed on open and quit (a volume step clicks on a 6581).
- **Silence** (18 writes/socket): per voice AD=0, SR=0, control = last control & ~gate; then one
  `silenceSettleCycles = 40,000` wait for all sockets (15-bit rate counter ADSR-bug worst case 32,768
  + ~6,000 release); then per voice freq lo/hi = 0, control = 0; optionally `$18 = 0` last.
- **Reset** (15 writes/socket): silence first unless chip image already silent; per voice control =
  test bit 0x08; pulse lo/hi = 0; `$15,$16,$17 = 0`; optional `$18 = 0`; per voice control = 0.
  No second wait (test bit held by the 9 pulse/filter writes ≥ 72 cycles). Locked noise not restored.
- **Test tone**: `$18=0x0F`, voice 1 freq = A4 (Fn 7382 at 1 MHz), PW 0x0800, AD 0x00, SR 0xF0,
  control = waveform|gate; length 1,000,024 cycles; ends with silence + `$18=0`.
- Not judged by ear yet: the 40,000-cycle settle; whether a reset between tunes is needed; pops.

### Scheduler constants (`scheduler.h`) — relevant to VICE's cycle-exact mode
`presentationDelayNs = 30 ms` (P), `queueTargetNs = 100 ms` (D), `packageSpanNs = 15 ms`,
`schedulerTickNs = 2 ms` (10 ms held, 50 ms idle), `staleClockNs = 50 ms`,
`maxClockExtrapolationNs = 20 ms`, `resetIntervalNs = 250 ms`, `schedulerStallNs = 500 ms`,
`schedulerStuckNs = 1 s`, `backlogCapacity = 65,536`, `primeDelayCycles = 4`,
`restoreLeadCycles = 16`, `lateWriteCycles = 1,000`, `trimDeadbandCycles = 500`,
`trimSlewPpm = 2,000`. Clock adapter: `minWriteGap = 6`, `defaultDeviceHz = 1e6`, range 0.5–2 MHz,
exact 64-bit fractional accumulator; PAL = 17,734,475/18 Hz, NTSC = 14,318,180/14 Hz.
Pitch: 16-bit frequency shadow per voice; when scaled hi byte changes: hi, 6 cycles, lo; clamp 0xFFFF
(NTSC Fn ≥ 64080 clamps). Not corrected: envelope rates (PAL +1.5 %), ADSR bug/hard-restart timing,
test-bit/oscillator digis. Drift trim: outside ±500 cycles, move timeline tail by ≤ 2,000 ppm of elapsed
time; tested at +560 ppm (worst error 9 ms) and −700 ppm in sim. Restore after abort: `tune` image
over `chip` image, **control registers last**, frequency registers always restored.

---

## 7. Verified vs unverified (as of the docs)

**Verified on a real 4U** (macOS 26.6.2 arm64 unless noted):
- Descriptors, IOKit open/claim, status read, mode block, abort to idle and to a playing queue
  ("seems to be okay"), shape A at 200 packages/s (5 s, then full tunes), underrun recovery
  (unit takes packages again after running empty), `$18` digi at 8,000/s, 11,700/s and 23,000/s
  (2 sockets).
- Notes from sockets 1 and 2 (6581) by ear; wire index = socket − 1; no "arming" writes needed for MOS chips.
- Write floor 6; bare delay floor 4; EF+EE pairs exact.
- Unit clock −46 ppm (10 min); −45 by in-app Measure; −17 ppm on Windows on the same machine.
- Full app path: tune start/stop/quit/untick, pause/resume/seek/subtune/song end/engine switch, 2SID,
  tick mid-tune — **by log with the speaker off** (runs 20–22); "very successful" by ear in run 18.
- `UsbExclusiveOwner` naming for another flipSID holder.
- Linux udev rule on Garuda (Arch); Linux playback.
- Windows 11 with WinUSB via Zadig; no-driver detection via CfgMgr32; Code 10 bandwidth detection.
- Unplug/replug and power-cycle mid-tune: "seamlessly" by ear (user). 18 minutes continuous play
  after the #423 fix.
- Load tests: Windows (24 threads, libusb thread raise), Linux (Arch zen 7.2, SCHED_FIFO 10/11),
  macOS Intel MacBook Pro i9 (CFRunLoopTimer tick + time-constraint).

**Unverified / never run on a unit**:
- Shapes B and vendor/Stream; `fill` step; 60 s and 10 min `tail`; full-ring write (deliberately never).
- Sockets 3 and 4 (the 8580) individually by ear; left/right channel mapping (manual says SID 1 & 3
  right, 2 & 4 left; mixed out = mono sum).
- Whether a write 4 cycles after another is **lost** (`gap` test); first delay after idle counting;
  start latency (bulk OUT → execution; taken as 0, "1–3 ms" hint); 40,000-cycle settle by ear;
  drone after unplug (step 14); clear-halt need after timeout on macOS.
- Whether `SET_CONFIGURATION` again resets the unit (never done).
- 0x12/0x16/0x20–0x3F meaning.
- Pitch option by ear (beat test); clock offset effect by ear.
- UPlay and Uno: everything (built blind from `hardsid.js`); relay/power words, pops, Zadig per model.
- Two units simultaneously on hardware (tests only); hour-long playlists; unplug on Windows.
- Real system sleep/wake; App Nap effect; `UsbExclusiveOwner` disappearing on holder close;
  other macOS versions (panic scope); Apple silicon under load (#465); hardened runtime.
- Linux distros other than Arch; non-systemd `MODE="0666"` rule.
- Direct port vs hub (step 24).
- TSan runs of stream tests (TSan segfaults on macOS 26).

---

## 8. Hardware test checklist (DESIGN l. 8070–8097; probe commands `hardsid-usb.md` l. 785–800)

| # | Step | Pass |
|---|---|---|
| 0a | Unit unpowered: per socket chip, orientation, voltage jumper (manual: left 8580 / right 6581), filter caps (470 pF 6581 / 22 nF 8580) — **from manual via summariser, check the board** | All match; gates everything |
| 0b | Power without USB: 12 V DC ≥1 A centre positive | DC LED green (red = reversed) |
| 1 | `ioreg -p IOUSB -l` (macOS) / `lsusb` | 6581:8580, bcdDevice 0x0001 |
| 2 | `probe list` (no claim, no BOS/MS OS/string request) | class FF, 4 endpoints as above |
| 3 | `probe open --hold 20` + `probe open` from a 2nd process | claimed (note config set?); 2nd: IN USE at once |
| 4 | `probe status` twice | sysMode 0x0000 cold / 0x0081 warm; ≤1 in unit; reads identical |
| 5 | `probe mode` | 0x0081 ≤ 500 ms |
| 6 | `probe tail` 5,000-cycle × 60 s, then `--delay 15000 --seconds 600` | mode stays 0x0081; never idle; 1 MHz ±0.1 %. Else power-cycle, shape B, vendor. **Gates scheduler constants** |
| 7 | `probe fill` | circ +1 slot, pkgCount +1 per send; all 8 executed; no overfill |
| 8 | `probe note --socket N` each socket | clean note then silence; note send→cursor time |
| 9 | `probe pitch` with 440 Hz sine (`audio_probe`) | Fn 7382: beat < 1 Hz; Fn 7493: ~6.6 Hz |
| 10 | `probe abort` | note stops at 1 s; pkgCount 0; one slot between cursors; mode 0x0081 |
| 11 | `probe underrun` | note holds then stops; no wedge |
| 12 | `probe drift` a and b, 40,000 pkgs each | ppm with sign; (b−a)/(pkgs×126) per write |
| 13 | `probe gap`, `probe digi` | silence then steady tone; clean digi; else `--gap 8` |
| 14 | `probe replug` | Gone ≤ 250 ms; replug reopens; note drone recorded |
| 15 | app: mono PAL 6581 tune | plays; cycles/s within 0.1 %; no underruns; silent stop/quit |
| 16 | pitch on/off with emulation audible | corrected: slow beat; raw: ~6.6 Hz at A4 |
| 17 | pause/resume/seek/subtune/song end/next; compare 6581 vs 8580 profile | correct silences; late writes 0 after first package of epoch |
| 18 | 2SID tune | both chips; plan + mismatch warning shown |
| 19 | `$D418` digi, then pulse-width/test-bit digi | by ear; no overflow |
| 20 | (a) unplug/replug, local audio on and off (b) power off/on (c) second instance (d) audio device removed (e) window hidden 5 min | notices, pause rule, auto-resume, in-use naming, null device, no underruns |
| 21 | sleep/wake mid-tune | silent through sleep; resumes |
| 22 | 30-minute soak | position error within one package (±15 ms), no growth |
| 23 | all four sockets plan; 3SID | heard as planned |
| 24 | direct port instead of hub: steps 3, 6, 12, 15 | same results |

Live-event pre-run (#424, `hardsid-usb.md` l. 507–518): two 4Us each on its own controller; add,
name, calibrate each (3 min); playlist alternating units for an hour; SID switch mid-tune; power off/on
mid-tune; quit while playing → both silent. On the night: disable sleep/screensaver lock, keep same
ports (entry = port), local output off; if a unit goes quiet: pause/play (abort + restart queue) then
power switch.

---

## 9. flipSID tools — candidates for a VICE probe tool

### `tools/hardsid_probe` (C++20, ~3,150 lines incl. `session.cpp` 999, `commands.cpp` 1405, `probe.h` 341)
Usage (`commands.cpp` l. 1268–1323):
```
list                          2  descriptors and port; claims nothing
open [--hold S]               3  configuration and claim only
status                        4  two status reads; nothing sent
mode                          5  mode block if needed, poll 0x0081
tail [--delay C] [--seconds S] 6 silent packages of one delay (5000 cycles, 60 s; min 4000)
fill [--packages N] [--delay C] 7 silent: up to 8 in unit, never more
note --socket N [--fn F] [--wave tri|saw|pulse|noise] [--seconds S]  8 reset, note 1 s, silence
pitch --socket N [--fn F] [--seconds S]  9 A4 (Fn 7382, 10 s) vs 440 Hz sine
abort --socket N             10  note with note-off 5 s away, aborted at 1 s
underrun --socket N [--hold S] 11 note-on, nothing for 2 s, silence
drift [--variant a|b|c] [--socket N] [--packages N] [--gap C]  12 clock; a silent; b writes 0 to $02; c bare delay words
gap --socket N [--gap C] [--seconds S]  13 two writes 4 cycles apart
digi --socket N [--seconds S] 13 1 kHz tone of 8,000 $18 writes/s
replug --socket N [--wait S] 14 held note while cable pulled/replugged
silence [--socket N]             emergency: abort, silence, reset, $18 = 0
relay --socket N                 UPlay relay
power [--seconds S]              UPlay/Uno power on/hold/off
Global: --dry-run --shape a|b|vendor --chips LIST --port P --model 4u|uplay|uno --verbose
Exit: 0 pass, 1 fail, 2 usage, 3 not silenced, 130 stopped
```
Safety design worth copying: `--dry-run` = simulated unit (16-slot ring, exact 1 MHz, virtual clock,
measured status behaviour, starts cold/unconfigured); sounding commands require `--socket`; always
silence on exit incl. SIGINT/SIGTERM/SIGHUP/SIGQUIT/SIGTSTP (Ctrl-Z stops instead of suspending),
SIGPIPE ignored; third Ctrl-C quits at once; abort block only to cut short; output lines prefixed
PASS/FAIL/LISTEN/NOTE DOWN; status printed as 4 named words + hex dump when unnamed bytes change;
stdout line-buffered (unbuffered on Windows: `_IOLBF` is invalid there). `tail`/`drift` time only
**moves of the play cursor**.

Also two raw C bring-up tools (macOS only, journalled with `F_FULLFSYNC` before each call for
post-panic forensics): `iokit_stage.c` (`--journal FILE --upto N [--skip-pipe-props] [--read-status]`,
steps 1–10: find, plug-in, cached descriptors, USBDeviceOpen, Get/SetConfiguration, interface plug-in,
USBInterfaceOpen, GetNumEndpoints, [GetPipeProperties], one ReadPipeTO) and `iokit_queue.c`
(`--journal FILE [--abort-first] [--packages N] [--ms M] [--poll P]`). Build:
`clang -Wall -Wextra -O0 -g -o iokit_stage iokit_stage.c -framework IOKit -framework CoreFoundation`.
Env `FLIPSID_USB_JOURNAL=<file>` does the same in the IOKit transport — never while playing.

**Suggested VICE subset** (C, in `src/lib/libhardsidusb/tools/` or `src/tools/`): `list`, `status`,
`mode`, `note --socket`, `silence`, `drift a` (clock ppm), maybe `tail`, `--dry-run`, `--port`.
These need only the library, no emulator.

### `tools/hardsid_play` (C++20, 1,121 lines; needs libsidplayfp — not portable to VICE as-is)
`hardsid_play [--socket N] [--socket2 N] [--socket3 N] [--subtune N] [--seconds S] [--raw]
[--device-hz F] [--engine resid|residfp|lankila] [--lead-ms 100] [--package-ms 15] [--shape a|b|vendor]
[--roms DIR] [--port P] [--dry-run] [--verbose] FILE.sid`. One thread; unit is the only pacer; per-second
stats: tune time, writes, packages, in unit, busy, late, underruns, lost. Its pacing model ("emulation
kept `lead` ms ahead of the unit's position, paced by the unit") is essentially what VICE's
low-latency/legacy mode would do. Lesson: underrun counter must be armed even if the lead was never
reached (it read 0 in a starving run).

---

## 10. Tests to port as C unit tests

| flipSID file | Lines | Port value |
|---|---|---|
| `tests/hardsid_protocol_test.cpp` | 1506 | **High**: delay words table (l. 193–245), write floor table (l. 247–299), 0 delay, debt repayment, rejected writes, shape A 254 words, span stop, hi/lo no-straddle, shape B / Stream, first word never FF FF, random-stream decode round trip (l. 892), silence for 4 sockets = 1 package, reset = 2 packages, mode/abort blocks, status parse LE, **real unit status blocks** (l. 1233–1307: runs 3, 5, 8, 10 byte-exact), packagesInUnit for all cursor pairs, mayTake, ringFreeBytes, models/power/relay |
| `tests/hardsid_device_test.cpp` | 2842 | **High**: trompeloeil `MockTransport` (l. 53–62: open, configuration, setConfiguration, claim, bulkOut, bulkIn, close) + `FakeClock` + `struct Unit` model (l. 112–186: cold/idle/idleAt, modeBlock, abortBlock/abortDone, receive, finish). Cases l. 316–2752 incl. open on cold unit, warm unit no mode/abort, mode timeout, Access not retried, claim 3 tries, abort before mode, reset retry after Busy, reckoning reset, **pkgCount 16-bit wrap (#423) l. 1114 and l. 2390**, 7-ok/8-busy, ninth package stopped by reckoning, 3 timeouts, unplug, partial-send rest, vendor flush, position never back, foreign queue, queue empty, cursor-still, reckoning vs 0.5 % fast/slow unit, low status can't defeat guard, two 4Us by port |
| `tests/sidout_sim_device.h` | 358 | **High**: simulated unit (254-word packages, cap 8, virtual-clock execution at `rateHz`, abort, `ExecutedWrite{cycle, hostNs, socket, reg, value}`, counters `floorViolations`, `idleStarts`, `mostInUnit`, `holdBusy`, `failNext`) — ideal for testing VICE's timeline/flush-on-gap modes without hardware |
| `tests/sidout_clock_test.cpp` | 407 | delay sum exact over 1e9 cycles PAL/NTSC; Fn 7493→7382; NTSC 64079/64080; ppm offset; hi before lo; floor & repayment |
| `tests/sidout_sequences_test.cpp` | 434 | silence/reset write lists, tone length 1,000,024 cycles |
| `tests/sidout_scheduler_test.cpp` | 1806 | drift trim both ways over 10 / 2 virtual minutes, underrun, digi 12,000 w/s, stale clock, restart in tick of abort — port selectively for the cycle-exact mode |
| `tests/sidout_calibration_test.cpp` | 291 | ClockMeter bound arithmetic (if VICE gets a measure function) |
| `tests/hardsid_windows_usb_test.cpp` | 132 | completion-port thread raise (Windows-only; port if libusb-on-Windows thread fix is copied) |

VICE has no C++/doctest; ports should be plain C with a minimal assert harness, built by `make check`
or a standalone test program under `src/lib/libhardsidusb/tests/`. The mock transport becomes a
function-pointer vtable (`struct hsusb_transport_ops`).

---

## 11. Linux udev rule & setup

`assets/dist/linux/70-hardsid.rules`:
```
# flipSID: lets the logged-in user open the HardSID USB units (4U 6581:8580, UPlay 8581,
# Uno 8582) without root. Install, then replug the unit or reload udev:
#   sudo cp 70-hardsid.rules /etc/udev/rules.d/
#   sudo udevadm control --reload-rules
#   sudo udevadm trigger --subsystem-match=usb --attr-match=idVendor=6581
# Without systemd-logind, TAG+="uaccess" does nothing: use MODE="0666" in its place.
SUBSYSTEM=="usb", ATTR{idVendor}=="6581", ATTR{idProduct}=="858[0-2]", TAG+="uaccess"
```
Numbered 70 (< systemd's 73 where uaccess is acted on). Verified on Garuda only. Without it: open
refused "USB: access denied" (`DeviceFailure::OpenRefused`). VICE: ship as e.g.
`data/linux/70-hardsid-usb.rules` (or in `doc/`), mention in vice.texi. The user said "works on
mac/linux without installing anything" — **on Linux a udev rule (or root) IS required**; flag this.

---

## 12. Licensing / attribution

- Every flipSID HardSID source file carries:
  ```
  // SPDX-License-Identifier: GPL-2.0-or-later
  // SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
  ```
  (32 files counted in src/hardsid, src/core/sidout, tests, tools/hardsid_probe; CMake files use `#`.)
  No LICENSE file at repo root (none found by `ls LICENSE* COPYING*`).
- VICE is GPL-2.0-or-later → compatible. VICE files use **no SPDX**; they use a doxygen header
  (`/** \file x.c \brief ... \author Name <email> */`) plus the "This file is part of VICE ... See
  README for copyright notice ... GPL v2 or later" block (e.g. `src/sid/sid.c` l. 1–30). Suggested
  for ported files: VICE block + `\author Max A. Vilkki a.k.a. codise` + an "Ported from flipSID
  (GPL-2.0-or-later), src/hardsid/…" note; optionally keep the SPDX lines on top (harmless; ask user).
  The user's name/handle in headers is their own choice — confirm wording.
- Third-party: libusb is LGPL-2.1-or-later (flipSID links it statically, pinned 1.0.30, commit `87a5563`);
  VICE already uses system libusb for USBSID. JSIDPlay2 `hardsid.js` has no licence header; vendor
  code licence unverified; ACID64 GPL-3.0-or-later — don't copy its sequences.
- flipSID's own silence/reset sequences were deliberately written from SID behaviour so the binary
  stays GPL-2.0-or-later.

---

## 13. Open risks for the VICE port

1. macOS must not use libusb (panic) — and VICE's existing `--with-libusb` / USBSID path links libusb
   on macOS; ensure HardSID never goes through it there. Also USBSID-Pico users on macOS are fine only
   because that device (presumably) has no iso endpoints — not our concern, but don't share a libusb
   context that claims the 4U.
2. "Nothing to install on Linux" is false: udev rule needed.
3. VICE's sound/timing threads: the 2 ms poll pattern needs fine timers on Windows and a kernel-woken
   tick on macOS; VICE's legacy hs-win32 approach may behave differently under load.
4. Writes 4–5 cycles apart (two STAs) are common in C64 code; cycle-exact mode must apply the 6-cycle
   floor with debt repayment or tempo drifts (2 ppm per write/s; digis up to 2.3 %).
5. Lead is capped by 8 packages (≤ ~120 ms sparse, ~25 ms at 23,000 writes/s) — VICE latency resource
   above that can't be honoured; queue depth must be in packages, not ms.
6. Warp/pause: abort + silence (40 ms settle) + restore (control regs last; notes restart from attack).
   Resume produces a burst of late writes (4–728 seen); expected.
7. pkgCount 16-bit wrap after 65,535 packages (~16 min) — test it explicitly.
8. Host stalls (VICE runs the emulation on the same thread in many UIs) will underrun a ~100 ms queue
   on 60 ms+ stalls; the service should be on its own thread with raised priority.
9. Sleep/wake, unplug while sounding: the unit keeps sounding on its own supply.
10. UPlay/Uno completely untested; recommend exposing 4U first, others marked experimental.
11. Windows: per-model Zadig; no-driver units invisible to libusb (CfgMgr32 lookup needed for a helpful
    message); libusb IOCP thread priority.
12. The flipSID reference is C++20 with std::optional/span/chrono: porting to C99 means re-deriving
    PackageEncoder's carry/debt state machine — the protocol test vectors above are the safety net.
