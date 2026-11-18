# HardSID USB for VICE: design

The decisions are in [`HARDSID-USB-PLAN.md`](HARDSID-USB-PLAN.md), and the code study behind
them is in [`notes/`](notes/) (reports 01–08). This document describes how the work is built.
Where it departs from flipSID it says so and why.

## 1. Layers

```
VICE thread                         library service thread (one per process)        USB
-----------                         ----------------------------------------        ---
sid_store_func -> hardsidusb_store
  shadow[sid][reg] = val
  hsusb_write(sid, clk, reg, val) --- SPSC ring (records) --->  scheduler: drain ring
heartbeat alarm (~1000 cycles)                                  gate, epochs, ref clock,
  hsusb_clock(clk, now_ns, live) --- seqlock ------------->     adapter (tempo, pitch,
  answers hsusb_begin_owed()                                    write gap), trim,
  drains hsusb_log_next() -> log_message                       silence/reset sequences
sound_suspend/resume hook (pause)                               device: packages, fill
  hsusb_clock(..., live = 0)                                    rule, status, reckoning
                                                                transport: IOKit | libusb -> bulk OUT 0x02
                                                                                          <- bulk IN 0x81
```

- **`src/lib/libhardsidusb/`** is plain C99 (plus atomics wrapped in `hsusb_platform.h`)
  with no VICE header. It contains everything about the units: the protocol, the transports,
  the device, the timing core, the service thread and the public API in `hsusb.h`.
  flipSID or another program could use it unchanged.
- **`src/sid/hardsidusb.c`** is the VICE engine. It holds the resources, the command line,
  the snapshot, the register shadow, the heartbeat alarm, the mapping of VICE events to
  epochs, and log forwarding.

## 2. Threads

| Thread | Calls | Rule |
|---|---|---|
| VICE thread (emulation; also the UI on SDL2) | `hsusb_write`, `hsusb_clock`, `hsusb_begin`, `hsusb_stop`, `hsusb_begin_owed`, `hsusb_log_next` | Wait-free or a short mutex at most; never USB |
| GTK UI thread | `hsusb_set_config`, `hsusb_status`, `hsusb_list` (registry/descriptor walk, opens nothing) | Short mutex |
| Main thread at exit | `hsusb_destroy` (quiesce, at most 1 s) | — |
| Service thread (library) | All USB I/O: open, status, packages, abort, close | One thread, as macOS requires (IOKit completions run on the claiming thread's run loop) |

The service thread never calls VICE. Its log lines go into a mutex-protected ring that
the engine drains on the VICE thread, because VICE's `log_*` is not thread-safe outside
GTK3. Threads are pthreads on POSIX and Win32 threads on Windows, so the library builds
with MinGW and MSVC alike.

Priority, as in flipSID: on macOS the time-constraint policy (2 ms period, 0.5 ms
computation); on Windows `THREAD_PRIORITY_HIGHEST` plus a counted `timeBeginPeriod(1)`
while a unit is open (VICE sets the latter only in GTK3), and libusb's IOCP completion
thread is raised to TIME_CRITICAL (flipSID #448); on Linux `SCHED_FIFO` 10 when
`RLIMIT_RTPRIO` allows, else a lower nice.

## 3. The record stream (VICE thread → service)

The stream is a single-producer, single-consumer ring of 16-byte records with a power-of-two
capacity (16,384 records). Kinds:

| Kind | Fields | Meaning |
|---|---|---|
| `WRITE` | cycle, sid (0–9), reg ($00–$18), value | a register write at emulated cycle `cycle` |
| `BEGIN` | cycle, epoch | a new epoch starts at `cycle`; followed by `IMAGE` records |
| `IMAGE` | sid, reg, value | the register image at the BEGIN's cycle (the engine's shadow) |
| `STOP` | epoch | the epoch ends: halt and silence |

`cycle` is VICE's `maincpu_clk` as is (64-bit). It may jump backwards or forwards between
epochs, after a reset or a snapshot load, and only differences within an epoch are used.
A BEGIN with its 25 × N image records goes into the ring whole or not at all. A refused
write is counted, and it makes the library ask for a new BEGIN (`hsusb_begin_owed`).

The heartbeat `(cycle, host_ns, live)` is not a record. It is a seqlock-published latest
value, so a full ring can never hold it back.

## 4. Epochs and the gate

The service plays while the gate is open:
`device ready && epoch begun && clock.live && now − clock.host_ns ≤ stale`, where
`stale = max(50 ms, L)`.

| Event | Engine | Library |
|---|---|---|
| Engine open, config change, device (re)opened, ring overflow, underrun, stale clock | — | sets `begin_owed`; drops the backlog |
| `begin_owed` seen in the heartbeat alarm | `hsusb_begin(clk, shadow)` | halt if anything sounds (abort + silence), then prime: throwaway `04 EE`, restore (frequency, others, control registers last), timeline |
| Machine reset (`sid_reset()`) | shadow cleared; `hsusb_begin(clk, zeros)` | as above, and the restore zeroes the chip |
| Snapshot load | shadow from the snapshot; `hsusb_begin` | as above |
| Pause, menus, monitor (core hook in `sound_suspend()`, or no heartbeat for `stale`) | `hsusb_clock(live = 0)` | gate shuts: abort + silence (`$18` kept) |
| Resume | heartbeat live again | `begin_owed` → BEGIN with the shadow |
| Warp on | live = 0; writes go to the shadow only | gate shuts |
| Warp off | live = 1 | `begin_owed` → BEGIN |
| Engine switch away, exit | `hsusb_stop`, `hsusb_destroy` | quiesce: abort, silence every socket with `$18 = 0`, wait for the queue (at most 1 s), close |

An underrun or a stale clock is not repaired from an image of the library's own. The
library drops what is queued and asks for a BEGIN, and the engine's shadow is by
definition the machine's state "now". This is simpler than flipSID's folding of executed
records (which flipSID needs for seeking), and it loses nothing that a restore wouldn't
also lose.

## 5. Timeline mode: mapping emulated cycles to the unit

Definitions per epoch:

- `rate`: VICE's `cycles_per_sec` (integer: PAL 985248, NTSC 1022730, PAL-N 1023440),
  passed in the config. The Speed setting is handled by the engine: not at 100 %, the
  gate stays shut (silence), as with warp (v1).
- `devHz`: 1,000,000 × (1 + ppm/10⁶); ppm 0 by default.
- The **adapter** converts C64 cycles to device cycles exactly, with a 64-bit
  remainder (no build-up of rounding error), applies the 6-cycle write floor and repays
  it, and with pitch "corrected" rescales the frequency registers (`round(Fn × rate /
  devHz)`, high byte then low).
- `X`: the library's count of device cycles handed to the device in this timeline.
  `X(c) = base_x + adapter(c − c_s) + trim`.
- The device's reckoned position `(est_x, est_ns)` comes from the status reads and dead
  reckoning (flipSID's `position()`), so `play_ns(X) = est_ns + (X − est_x) / devHz`.

**Prime** (gate opens with a BEGIN at cycle `c0`): `c_s = c0`, and the restore is placed
so that `c0` plays at `t_begin + L`, where `t_begin` is the host time at which the BEGIN's
heartbeat said the emulation was at `c0`. The device first gets the delay up to that
moment (filler), then the restore, then the writes.

**Headroom control** (replaces flipSID's audible clock): for each heartbeat
`(c_i, t_i)` the headroom is `h_i = play_ns(X(c_i)) − t_i`, which is how long before
its play time the emulation reached `c_i`. The emulation runs in bursts ahead of real
time, so h ranges from about L (a heartbeat right after a sleep) to L + lead. The
controller keeps the **minimum headroom over the last second** at L:

- `min_h < L − 0.5 ms` (writes are getting close to late): step at once. The difference
  is added to the next op's delay (at most 50,000 cycles per op). It moves the tail of
  the timeline later. This is what corrects the start-up anchor taken mid-burst.
- `min_h > L + 0.5 ms`: slew down by at most 2,000 ppm of the elapsed time, by cutting
  later delays (never under the write floor). This follows a fast sound card or the
  unit's crystal (−46 ppm measured), as flipSID's trim does.
- A write that arrives with `h < 0` is late: it goes out with the write gap alone and
  is counted.

The ±0.5 ms dead band and the 2,000 ppm slew are flipSID's (500 cycles, `trimSlewPpm`).

**Release**: records go to the device as soon as they are drained. Their position is
fixed by their cycle, so there is nothing to hold back. A **filler delay** advances the
timeline up to the latest heartbeat's cycle, so the unit never runs empty through a
stretch without writes. The device's queue is therefore about L + lead deep, and that is
also how long a host stall can be ridden out.

**Packages**: the open package is flushed when it spans `span = clamp(L / 3, 4 ms,
15 ms)` of timeline, when the unit holds less than one span, or when it is full (254
words). At L = 36 ms that is about 80 packages a second (the unit takes about 200 a second
at most: a 512-byte OUT is 3–4 ms on a hub, and a status read about 1 ms).

**Underrun**: the reckoning shows the unit empty while the timeline runs. The library
then drops everything and asks for a BEGIN (counted, logged once a second at most).

## 6. Low-latency mode

This mode follows the legacy DLL driver, without its defects:

- a write whose cycle is more than `gap` (1,000) cycles after the previous write starts a
  **burst**: the open package is flushed, then a throwaway `04 EE`, then the write with
  no delay;
- inside a burst, the delays are the adapter's (tempo and pitch conversion and the write
  floor apply, as in timeline mode);
- the open package is flushed as soon as the heartbeat passes the last write + `gap`
  (the DLL waited for the next burst, a frame later, or for a 50 ms idle timer);
- no trim, no headroom, no underrun counting (the unit idles between bursts by design);
- the gate (pause, warp, stale) and BEGIN restore work as in timeline mode.

Expected latency: one emulation slice plus a service tick plus one USB transfer, at the
cost of host jitter between bursts.

## 7. Sockets

The engine resolves the mapping and passes the library one `sid → socket` table:

- `SidHardSIDUSBSocketChip1..4`: 0 none, 1 6581, 2 8580 (what the socket holds).
- `SidHardSIDUSBSocket1..10` for VICE SID n: −1 off, 0 auto, 1–4 a socket.
- Auto takes SIDs in order. Each gets the lowest free socket whose chip matches the SID's
  model (`SidModel`, `Sid<n>Model`: 6581 or 8580; the 8580D variants count as 8580), then
  the lowest free socket with a chip of the other model (a warning is logged), and with
  none free the SID is not played (logged).
- A fixed socket may be shared with another SID; both are then written to that socket, and a
  warning is logged.
- UPlay: one live socket at a time (relay), so only the first mapped SID plays. Uno: one
  socket. Both are untested.

## 8. The public API (`hsusb.h`)

```c
hsusb_t *hsusb_create(void);                      /* starts the service thread */
void     hsusb_destroy(hsusb_t *h, unsigned budget_ms);
void     hsusb_set_config(hsusb_t *h, const hsusb_config_t *cfg);
void     hsusb_get_status(hsusb_t *h, hsusb_status_t *out);
int      hsusb_list(hsusb_unit_info_t *out, int max);  /* opens nothing; any thread */
int64_t  hsusb_now_ns(void);

/* producer (one thread) */
int      hsusb_write(hsusb_t *h, unsigned sid, uint64_t cycle, uint8_t reg, uint8_t val);
void     hsusb_clock(hsusb_t *h, uint64_t cycle, int64_t host_ns, int live);
int      hsusb_begin(hsusb_t *h, uint64_t cycle, unsigned sids, const uint8_t (*image)[25]);
void     hsusb_stop(hsusb_t *h);
int      hsusb_begin_owed(hsusb_t *h);
int      hsusb_log_next(hsusb_t *h, int *level, char *buf, size_t size);
```

The full header in the library is the reference.

## 9. Files

| File | Content | From flipSID |
|---|---|---|
| `hsusb.h`, `hsusb_service.c` | public API, service thread, open/backoff, quiesce, log ring | `sid_out_service` (reduced) |
| `hsusb_platform.{h,c}` | ns clock, sleep, mutex, condition, thread, atomics, thread priority, Windows 1 ms timer | `thread_priority`, `windows_usb` (timer) |
| `hsusb_protocol.{h,c}` | constants, ops, package encoder (shapes A/B/stream), blocks, status, UPlay/Uno control ops | `protocol` |
| `hsusb_sequences.{h,c}` | silence, reset, test tone | `sidout/sequences` |
| `hsusb_transport.h`, `hsusb_transport_common.c` | the USB seam (ops table), names, location text, owner text | `transport` |
| `hsusb_transport_iokit.c` | macOS: IOKit directly, never libusb | `transport_iokit` |
| `hsusb_transport_libusb.c` | Linux, Windows: libusb 1.0 (≥ 1.0.21, `libusb_init_context` when available) | `transport_libusb` |
| `hsusb_windows.{h,c}` | units libusb can't see (CfgMgr32: no WinUSB, no bandwidth), libusb completion-thread priority | `windows_usb` |
| `hsusb_device.{h,c}` | open sequence, fill rule, partial sends, reckoning, failures | `device` |
| `hsusb_ring.{h,c}` | SPSC record ring | `sid_stream` (reduced) |
| `hsusb_adapter.{h,c}` | tempo, pitch, write floor and debt | `clock_adapter` (any integer clock rate) |
| `hsusb_sched.{h,c}` | gate, epochs, prime/restore, headroom control, low-latency mode, underrun, stuck, wedged | `scheduler` (reduced; new reference clock) |
| `tests/` | standalone unit tests (encoder vectors, status blocks, sequences, adapter, scheduler against a simulated unit) | flipSID's doctest suites, ported |
| `tools/hsusb-probe.c` | list, status, note, silence | `tools/hardsid_probe` |

## 10. VICE touch points

These follow report 01 §14. Core edits are in separate commits:

1. `sound.c`: `sound_suspend()`/`sound_resume()` call `hardsidusb_suspend()`/`hardsidusb_resume()`
   before the `playdev` early return (`#ifdef HAVE_HARDSIDUSB`).
2. `sid/sid.c`: guard USBSID's `usbsid_open()` in `sid_sound_machine_init()` (and its close/reset)
   with `sid_engine_type == SID_ENGINE_USBSID`, so libusb is not initialised on every sound
   init whatever the engine.
