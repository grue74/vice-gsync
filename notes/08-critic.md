# 08: Completeness critic over reports 01-07

Inputs: reports 01-07 in this folder, the plan and progress files at the repository root
(`/Users/nimda/projects/vice-hardsid-libusb/HARDSID-USB-PLAN.md`, `HARDSID-USB-PROGRESS.md`), VICE at
`/Users/nimda/projects/vice-hardsid-libusb/vice` (branch `hardsid-usb`, HEAD `c99863fe97`), flipSID at
`/Users/nimda/projects/flipsid` (HEAD `9d070d7`). Everything was read only. VICE paths are relative to `vice/src/`
unless they say otherwise.

Sections: 1 contradictions between reports (resolved), 2 open claims I checked in the source,
3 new findings that no report covers, 4 technical decisions the design can make without the owner (with a
recommendation), 5 questions only the owner can answer, 6 what still has to be read during design.

---

## 1. Contradictions between reports, resolved from source

| # | Claim | Where | Verdict |
|---|---|---|---|
| C1 | "VICE already links pthreads on all ports; `main.c` uses `pthread_create`" | 06 §16.5 | **Wrong.** `pthread_create` sits under `#ifdef USE_VICE_THREAD` (`main.c:41,110,554-581`), and `USE_VICE_THREAD` plus `-pthread` are set only for GTK3 (`configure.ac:1750-1754`). SDL2 and headless builds are single-threaded and get no `-pthread`. 02 §2.7 and 04 §4.1 are right. |
| C2 | "VICE's macOS build already links IOKit/CoreFoundation for other things" | 05 §9.7 | **Wrong.** The global `MAC_FRAMEWORKS` holds CoreText, CoreServices, AppKit and CoreGraphics only (`configure.ac:1054`). IOKit arrives only through `JOY_LIBS` and only for GTK3 with hidmgr (`configure.ac:2249-2270`). The engine must add `-framework IOKit -framework CoreFoundation` itself, as 02 §7.1 says. |
| C3 | "VICE may already set timer resolution on Windows" | 05 §10.3.3, 04 §1 | **Only GTK3.** `timeBeginPeriod(1)` and `HIGH_PRIORITY_CLASS` are set in `archdep_set_main_thread()` (`arch/shared/archdep_exit.c:149-178`), and its only caller is `arch/gtk3/gtk3main.c:68`. A Windows **SDL2** build runs on the default 15.6 ms timer, so the library must do its own counted `timeBeginPeriod(1)`/`timeEndPeriod(1)` while a unit is open (as flipSID does). |
| C4 | "Up to 8 VICE SIDs" (`sid_socket[8]`, "SID 1-8") | 06 §16.1/§16.6, plan | VICE has **10** (`SOUND_SIDS_MAX 10`, `sound.h:121`). Snapshots cover only SIDs 1-8, though: the replay loop in `sid-snapshot.c:1095-1117` stops at `sid8_store`. The owner has to decide (Q4). |
| C5 | "No LICENSE file at flipSID's root" | 07 §12 | **Wrong.** `/Users/nimda/projects/flipsid/COPYING` is GPL v2, and `README.md:273` says GPL-2.0-or-later. Licence compatibility is confirmed. |
| C6 | "Use `tick_now()`/`tick_sleep()` as the library clock" | 05 §7.9 | It conflicts with 04 §1: `tick_t` is `uint32_t` µs and wraps every 71.6 min, and the library must have no VICE headers anyway. Use the library's own 64-bit monotonic ns clock (`mach_absolute_time`, `clock_gettime(CLOCK_MONOTONIC)`, QPC). |
| C7 | Anchor rule: "late envelope" (04 §5.2) vs "lower envelope of `cycle/hz - t`" (06 §16.2) | 04, 06 | **The same rule.** min(cycle/hz − t) is max(t − cycle/hz): anchor on the latest-arriving beacon. No conflict. |
| C8 | Legacy DLL: "flush after the write" (01) vs "flushes and sets elapsed = 0" (06) | 01 §9, 06 §16.4 | 01 is exact (`arch/shared/hwsiddrv/hs-win32-dll.c:285-309`). A gap over 1000 cycles sends **this** write with delay 0 and then calls `HardSID_SoftFlush`. The rest of the burst stays in the DLL until the next burst's first write, or until the 50 ms `SetTimer` idle flush (`:166-175`). Legacy latency is therefore about one frame for every write after the first of a burst. Also, `& 0xffff` is applied **before** the 1000 test, so a gap of 65,536+500 cycles reads as 500 and is not flushed. Note the DLL's own naming: `GetProcAddress("HardSID_Flush")` is the hard abort and `"HardSID_SoftFlush"` is the flush (`:128-130`). |
| C9 | "The VICE latency resource above ~120 ms (8 packages) can't be honoured" | 07 §13.5 | **Too strong.** The timeline is delay-encoded, so any L can be honoured. Records past the device's 8-package room just wait in the host backlog. What the 8-package cap limits is the **stall tolerance** (device queue depth, ~25 ms at 23k writes/s, ~120 ms sparse), not L. 06 §6 says the same. |
| C10 | Emulation lead: "~2 ms (tick sync)" (06 §16.1) vs "20-32 ms audio buffer" (04 §2.5) | 04, 06 | 04 is right for the default (audio device is the timing source). 06's 2 ms applies only with Sound off or a non-timing sound device. The lead also grows with the user's `SoundBufferSize`. vsid uses the same default as the others (`sound.c:660-668`: 350 ms only if the resource is set to 0 or less). |

---

## 2. Open claims checked in the source (now closed)

1. **x128 2 MHz and Z80 (06 R5): closed.** `maincpu_clk` stays in 1 MHz units in every C128 mode. VIC-II fast mode adds half cycles (`vicii/vicii-clock-stretch.c`), and the Z80 core uses `#define CLK maincpu_clk` with its own `z80_half_cycle` accumulator (`c128/z80.c:46,104-163`). SCPU64 does the same: `maincpu_clk` is the 985,248 Hz C64 clock (`scpu64/scpu64.h:36`) and the 20 MHz part is clock-stretch bookkeeping. No special case is needed.
2. **The alarm context exists when vicerc opens the engine.** `machine_early_init()` creates `maincpu_alarm_context` (`machine.c:292-295`) at `main.c:426`, before `init_resources()` (`:433`), `resources_load(vicerc)` (`:480`) and `initcmdline_check_args` (`:512`). `alarm_new()` at open time is therefore safe. It is armed before `maincpu_clk` is reset, so re-arm on reset (04 §3.3).
3. **But vicerc opens the engine before the log system exists.** `resources_load()` (`main.c:480`) runs **before** `log_init()` (`:493`), on the main thread, before the VICE thread is created (`:554-575`). A `SidEngine=9` in vicerc runs `sid_engine_set()`, so the open happens before logging and before the thread exists. Recommendation: `hardsidusb_open()` only starts the library's service thread and returns 0. The USB open happens asynchronously on that thread, so a missing unit never makes `SidEngine` fail (this also fixes 01 §2.4 "engine choice lost") and nothing logs before `log_init`.
4. **`-help` exits without `machine_shutdown()` doing anything** (`machine.c:349-352`: `if (!machine_init_was_called) return;`). vicerc is not loaded when help is requested (`main.c:478`), so the engine is not opened in that case. A failed `init_main()` (`main.c:550`) after a vicerc open would leave the service thread running until process exit. That is harmless (nothing was played), but close idempotently from an `atexit`-safe path, or accept it.
5. **Exit order.** `machine_shutdown()`: `resources_save` → `machine_specific_shutdown()` (where `sid_cmdline_options_shutdown()` runs) → `sound_close()` (`machine.c:384`) → … → `resources_shutdown()` → `machine_maincpu_shutdown()`. There is no SID-specific shutdown hook. The final close has to come from `sound_close()` → `sid_sound_machine_close()` (with a "final" test) or from a new call. Shutdown runs on the GTK main thread after the VICE thread was joined (04 §4.2). The 1 s quiesce budget delays exit.
6. **Reset hook: use `sid_reset()`, not `sid_sound_machine_reset()`.** `sid_reset()` (`sid/sid.c:592-603`) is called once per machine reset by every `machine_specific_reset()` and runs even when the sound device failed to open. `sid_sound_machine_reset()` runs once **per channel**, and only when a `psid` exists. After `sound_error()` (`sound.c:949-962`) only `playback_enabled` is cleared, so `sid_enable`/`set_sound_func` still route writes to the hardware, but `sid_sound_machine_reset` no longer runs. Add one `#ifdef HAVE_HARDSIDUSB hardsidusb_reset(); #endif` in `sid_reset()`, plus clk-went-backwards detection in `store()` as a fallback.
7. **Store path details.** `sid_store_chip()` masks `addr &= 0x1f` and passes $19-$1F through to the engine (`sid/sid.c:311-327`). The engine must drop `addr > 0x18` (flipSID `isValid`: a socket-3 write to $0E would encode as `0xEE`, a delay word). The RMW dummy write at `clk-1` is confirmed.
8. **Read path.** A return of `< 0` from the engine's read makes `sid_read_chip()` use its fallback: $19/$1A → 0xFF, **$1B/$1C → `maincpu_clk % 256`**, else 0 (`sid/sid.c:283-294`). So the engine can return the shadow for $00-$18 (legacy behaviour, `sid/hardsid.c:98-109`) and **-1 for $1B/$1C**, which gives a pseudo-random OSC3/ENV3 for free. POT is chip 0 only, and only `#ifdef HAVE_MOUSE`.
9. **Snapshot behaviour, exact.** (a) The extended-module reader replays registers **only when the saved engine differs from the current one** (`sid-snapshot.c:1095-1117`). With the same engine it opens the engine's module, so an engine with no `case` gets **no** write-back. (b) The replay goes 0..31 in register order, so control registers are **not** last, and $19-$1F are included. (c) Only SIDs 1-8. (d) An engine missing from `sid_snapshot_module_name()` gets the name `SIDEXTENDED`. Recommendation: own module name `HARDSIDUSB` (`SIDHARDSIDUSB7` is 14 characters, which fits the 16 limit), using `SMR_*` in the reader. After load, the engine does its own restore from `sid_get_siddata()` (controls last) instead of relying on the generic replay. The snapshot also sets `SidStereo`, `Sound`, `SidModel`, `Sid%dAddressStart` and calls `sound_close()`/`sound_open()` (`:293-334`), so it must not close the USB device.
10. **Speed.** `Speed` is the configured value, not a measured one (`vsync.c:168-183` → `sound_set_relative_speed`). `bool sound_not_sensible_speed_to_play(void)` is public (`sound.h:259`, `< 50 %`). The engine can read `resources_get_int("Speed")` or the `speed` argument of `sid_sound_machine_init()`.
11. **SID carts run on a different clock (adds detail to 01 §8).** On xplus4, xvic and xpet, `maincpu_clk` runs at the machine clock (Plus4 1,773,447 / 1,789,772 Hz, `plus4/plus4.h:31,38`), while the emulated SID clock depends on `SidClock`: "C64 clock" → `sid_sound_machine_init()`, native → `init_vbr(..., factor 1800/1750/1125/1015)` (`plus4/cart/plus4-sidcart.c:57-68`, `vic20/cart/vic20-sidcart.c:72`, `pet/pet-sidcart.c:48`). **Tempo** must convert machine cycles to device cycles with the machine rate. **Pitch** correction would have to use the SID clock (the machine rate × factor/1000 or the C64 clock). These two are equal only on C64/C128/vsid/SCPU/DTV/CBM-II. This makes restricting v1 to the C64 family (Q3) much simpler.
12. **USB enumeration for a GTK device combo.** The empty-string id limit is confirmed (`arch/gtk3/widgets/base/resourcecombobox.c:681,803`). Use `"auto"` as the resource default, or hand-roll the combo.
13. **log.c is unlocked outside GTK3** (`log.c:51-77`). The service thread must never call VICE's `log_*` directly in SDL2/headless builds. Queue messages in the library and drain them from the VICE-thread heartbeat alarm, or take a library-side lock **and** call `log_*` only from the VICE side.
14. **VICE has no top-level test harness.** The only `check_PROGRAMS` is `src/lib/libresidfp/tests`, under libresidfp's **own nested configure** (`src/lib/libresidfp/configure.ac:196`, `ENABLE_TEST`). Ported unit tests and the probe tool need their own route: a standalone `tests/Makefile`/CMake inside `src/lib/libhardsidusb` that is not built by VICE, or a new configure conditional.
15. **No SPDX in VICE sources** (confirmed by grep over `src/`). 07's header suggestion stands.

---

## 3. New findings no report covers

### N1. On macOS, USBSID's libusb touches the 4U repeatedly while HardSID USB holds it
When no USBSID-Pico is attached, `usbsid_is_open` stays < 0, so **every** `usbsid_available()` call (`sid/usbsid.c:135-148`) and **every** `sid_sound_machine_init()` call (`sid/sid.c:703-709`, unconditional, once per SID channel, on every sound open, speed change, PAL/NTSC change and vsid SID-count change) runs `usbsid_open()` → `LIBUSB_Setup()` → `libusb_init()` … `libusb_exit()` (`lib/libusbsiddrv/USBSID.cpp:1684,1752`). On Darwin, `libusb_init` runs `darwin_cache_device_descriptor()` for every USB device. That function calls **`USBDeviceOpenSeize`** and sends GET_DESCRIPTOR (flipSID's vendored copy: `lib/libusb/libusb/os/darwin_usb.c:1174-1215`), and it can `SetConfiguration(1)` on a descriptor that looks broken. `sid_get_engine_model_list()` also calls `usbsid_available()` each time the GTK SID page is built. The VICE macOS CI and Homebrew builds have libusb, so USBSID is compiled in.
Risk: our IOKit session has the 4U open while another context in the same process issues `USBDeviceOpenSeize`. Whether that is refused (likely `kIOReturnExclusiveAccess`, harmless), steals the device, or glitches the stream is **unverified**. It is not the panic path (that needs an interface claim), but it has to be checked on the hardware.
Options: (a) a hardware test in phase 8: play, then open the settings dialog and toggle PAL/NTSC; (b) fix upstream bug 01 §11.1 in this branch by guarding the `usbsid_open()` in `sid_sound_machine_init()` with `sid_engine_type == SID_ENGINE_USBSID`, a small upstream-friendly patch; (c) leave it. This needs the owner's go-ahead to touch USBSID (Q11).

### N2. flipSID builds Windows with MSVC, VICE with MinGW
`CMakePresets.json:78-88` sets `CMAKE_C_COMPILER`/`CMAKE_CXX_COMPILER` to `cl` for the Windows presets. `cmake/flipsid_warnings.cmake` uses `/W4` (and `/WX` optionally), or `-Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wimplicit-fallthrough` with optional `-Werror`. A library shared with flipSID must therefore compile as **MSVC C** (`/std:c11`) as well as MinGW gcc, clang and Linux gcc under VICE's flags (`-Wmissing-prototypes -Wstrict-prototypes -Wshorten-64-to-32 -Wundef -Wfatal-errors`).
Consequences: no pthreads on Windows (use Win32 threads and `CRITICAL_SECTION`/`SRWLOCK`/`CONDITION_VARIABLE` under `_WIN32` everywhere, which also removes the winpthread dependency in VICE); no `__atomic` builtins on MSVC (use `Interlocked*`). A small `hsusb_atomic.h`/`hsusb_thread.h` keeps the code C99 in syntax. No VLAs, no `__attribute__` without a macro, no `<stdatomic.h>` on MSVC unless `/experimental:c11atomics`. The NT-internals completion-thread hack declares its own structs anyway, so it ports to both.

### N3. "Pitch: corrected/raw" means two different things in the plan and in flipSID
The plan's table says "Corrected by default (delays scaled from the machine clock to the unit's 1 MHz, so the tempo stays right); raw as an option". That reads as "raw = delays not scaled". In flipSID, **tempo is always corrected** and "pitch" only scales the frequency registers (06 §5.1-5.2). Raw delays (C64 cycles sent as 1 MHz cycles, which is what the legacy DLL does) make the unit run 1.5 % fast on PAL. That is impossible in the cycle-exact timeline mode: it would drift 15 ms per second against the emulation. It is only possible in the low-latency mode. The owner must confirm the meaning (Q1).

### N4. Low-latency mode: tempo inside a burst
The legacy DLL sends raw C64 deltas inside a burst, so a burst runs 1.5 % fast on PAL and 2.2 % slow on NTSC. 06 §16.4 proposes adapter-converted delays (tempo correct, 6-cycle floor kept). This is a small behaviour difference from "like the legacy driver" and needs the owner's choice (Q2).

### N5. The 4U's stereo outputs and the owner's chips
The 4U's chip sockets are wired to stereo outputs. The manual (07 §7, unverified) says sockets 1 and 3 go right and 2 and 4 go left, and the mixed output is a mono sum. The owner's unit has sockets 1-3 = 6581 and 4 = 8580 (progress log). The default "SID n → socket n" plays every 8580 tune on a 6581 and sends a 2SID tune to R/L. Whether to offer "auto by `SidModel`/`Sid%dModel`" (vsid sets them from the PSID header, `c64/psid.c:848-905`), with per-socket chip resources, is a v1 scope question (Q5).

### N6. The GTK settings dialog, monitor writes and the stale clock
UI handlers holding the mainlock park the VICE thread for tens to hundreds of ms while heavy dialogs are built (04 §2.5). With a 50 ms stale-heartbeat rule, opening Settings will audibly silence the unit and restart notes (abort, silence, restore). In the same way, monitor writes to $D4xx while the monitor is open land at a frozen clk with the gate shut: they update the image only and are heard at resume. Both are acceptable but should be documented, or the stale threshold should be tied to L (06 §16.2.4: `max(50 ms, L)`).

### N7. CI does not run on GitLab
The repository's CI is `.github/workflows/*` (GitHub Actions). The `origin` remote is GitLab, where none of it runs. The owner's first use is VICE on Windows (plan, "Upstream" row), so someone has to produce Windows builds: the owner in MSYS2, a `.gitlab-ci.yml` (fork-only, at the repository root), or a push to a GitHub fork (Q9).

### N8. Device enumeration from the UI thread vs the one-thread rule
flipSID's contract is that one thread uses a host and its transports (macOS run-loop binding). A GTK "Refresh" or SDL dynamic menu runs on the UI thread. Either the service thread performs the listing on request (a request/answer under the library mutex), or the library offers a stateless `hsusb_list()` that opens nothing. On macOS that is registry-only (`IOServiceMatching("IOUSBHostDevice")` + `idVendor`), and on libusb it uses a separate short-lived context. On Linux and Windows a short-lived libusb context is cheap. On macOS **never** use libusb for this (the panic), and the registry-only walk is safe from any thread.

### N9. Plus4, CBM-II and DTV get the engine for free unless filtered
This repeats 03 §5 but adds N1 and §2.11: with a machine filter in `sid_get_engine_model_list()` (precedent `machine_class == VICE_MACHINE_C64DTV`), the sidcart clock problem and `sid_set_enable()`'s forced-USBSID bug (01 §11.3) stay out of v1.

---

## 4. Technical decisions the design can make (recommendations, no owner input needed)

1. `hardsidusb_open()` is asynchronous (§2.3): it starts the service thread and returns 0. The USB open, retry and "not found" messages come from the thread through the log queue.
2. Keep the USB session open across `sound_close()`/`sound_open()`. Close only on an engine switch away or at the final shutdown (`sound_close` at exit, detected by `archdep_is_exiting()` or by a new explicit call).
3. Reset via `sid_reset()` (§2.6). Silence and restore on `sid_sound_machine_enable(0/1)`. Use the heartbeat alarm plus a stale-clock gate for pause, monitor and menus. Poll `vsync_get_warp_mode()` from the alarm and from `store()`. Leave `vsync.c` and `sound.c` untouched unless the owner allows one hook (Q10).
4. The library's own 64-bit ns clock (C6). The library's own `timeBeginPeriod(1)` on Windows (C3). Win32 threads on Windows and pthreads elsewhere (N2).
5. Read: shadow for $00-$18, -1 for $1B/$1C (§2.8).
6. Drop writes to $19-$1F and to chips without a socket, and count them. Log once per epoch which VICE SIDs are not played.
7. Snapshot: own `HARDSIDUSB` module, `SMR_*` in the reader, restore from `siddata` with controls last (§2.9).
8. Library prefix `hsusb_`, engine prefix `hardsidusb_`, engine id `SID_ENGINE_HARDSIDUSB = 9` (explicit), cmdline aliases `2304/hardsidusb/hsusb` (`hs`/`hardsid` are taken).
9. Tests and probe tool: a standalone build inside `src/lib/libhardsidusb/tests` and `/tools` (CMake, plus a plain Makefile), not part of VICE's autotools build. The sources still go in `EXTRA_DIST` for `make dist` parity (02 §6.1).
10. Library build files: `Makefile.am` for VICE and `CMakeLists.txt` for flipSID and others, both in the library folder. A nested configure like libresidfp is not needed.

---

## 5. Questions for the owner (hardware owner)

The decisions already recorded in the plan are not repeated here. Each item says why it can't be settled from the source.

1. **Pitch "raw"** (N3): does raw mean flipSID's meaning (frequency registers unscaled, tempo always right; the only workable choice in cycle-exact mode), or the legacy meaning (delays unscaled too, 1.5 % fast on PAL; possible only in low-latency mode)?
2. **Low-latency mode tempo** (N4): convert in-burst deltas to 1 MHz (tempo right, better than legacy), or send raw C64 deltas exactly like the legacy DLL? Should low-latency also flush as soon as the emulated clock passes the gap (06 §16.4), instead of waiting for the next burst like the DLL (about one frame of extra latency, C8)?
3. **Machines:** only x64, x64sc, xscpu64, x128 and vsid, or also the xvic, xplus4 and xpet SID carts, CBM-II and DTV? The SID-cart clocks complicate pitch correction (§2.11).
4. **SID count:** VICE allows 10 SIDs (the plan says 1-8). Offer socket settings for all 10 (snapshots keep only 8), or cap at 8? Can two VICE SIDs share one socket, or does "last one wins / refused" apply? Should 0 or "off" be a valid socket value?
5. **Socket chips and auto mapping** (N5): describe the chips per socket (your unit: 1-3 6581, 4 8580) and offer an "auto by SID model" socket choice, for vsid in particular? Or a fixed mapping only in v1? Is the manual's stereo wiring (1 and 3 right, 2 and 4 left) right on your unit?
6. **Latency alignment:** should the hardware SID line up with VICE's own audio output (drive sounds, Digimax/SFX expander, the 20-30 ms sound buffer), which means L ≥ SoundBufferSize? Or should it be as early as possible? What range is acceptable for the latency resource (proposed 10-250 ms, default from the phase-8 measurement)?
7. **Speed ≠ 100 % (not warp):** silence the unit (gate shut, like warp), or follow the speed (tempo scaled, pitch kept)? Low-latency mode follows the speed automatically.
8. **UPlay and Uno:** do you have either unit for a test? If not, ship them as "untested", hidden behind a resource, or leave them out of v1?
9. **Windows builds** (N7): will you build in MSYS2 yourself (which environment: UCRT64? GTK3 or SDL2?), or should the branch get a `.gitlab-ci.yml` that produces Windows binaries (fork-only file)?
10. **Core hooks:** is a one-line hook in `vsync_suspend_speed_eval()` or `sound_suspend()` acceptable? It silences on pause within a few ms instead of the 50 ms stale-clock delay. The alternative is a pure engine-side heartbeat with no core changes.
11. **USBSID side effects** (N1, 01 §11): may this branch fix the USBSID-Pico bugs that interfere with us, starting with the unconditional `usbsid_open()` in `sid_sound_machine_init()`? That one runs `libusb_init` (which opens every device on macOS) many times during play. Or should USBSID stay untouched, with only a test on your Mac?
12. **Resource prefix:** `HardSIDUSB*` (plan) or `SidHardSIDUSB*` (VICE convention, likely to be asked for upstream)? Engine label: "HardSID USB", or "HardSID 4U/UPlay/Uno (USB)"? Rename the legacy entry to "HardSID (vendor driver)"?
13. **Settings-dialog silence** (N6): is it OK that opening the GTK settings (or the SDL menu, or the monitor) silences the unit and restarts notes on return?
14. **File headers:** VICE header block with "Ported from flipSID", author "Max A. Vilkki a.k.a. codise"? Keep the SPDX lines from flipSID or drop them? (VICE uses no SPDX.)
15. **Commit trailer:** the plan says "no Co-Authored-By trailer", while this session's harness reminder asks for one. The owner's recorded decision should win. Confirm.

---

## 6. Still to read during design (not covered by any report)

- `src/arch/gtk3/widgets/sidsoundwidget.c` `engine_model_changed_callback()` in full, and `on_sid_count_changed()` (only summarised).
- `src/arch/shared/hwsiddrv/us-unixwin-device.c` open/close error paths, and `usbsid_drv_open()`'s return value when no Pico is present (inferred from `usbsid.c` to be -1; confirm before relying on N1's "every call").
- flipSID `src/core/sidout/sid_out_service.cpp` `closeDevice()`/`quiesce()` and `tests/sidout_sim_device.h` line by line before porting the scheduler (06 summarises them).
- flipSID `src/hardsid/transport_iokit.cpp:688-717,769-797` (the CFRunLoopTimer tick) before writing the IOKit service loop.
- The current MSYS2 libusb version and whether its Windows backend still completes transfers on a single IOCP thread (decides whether the NT-internals priority hack is needed with VICE's stock libusb). This can't be checked offline.
