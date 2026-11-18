# 04 — VICE timing, pacing and threading (for a cycle-exact HardSID USB timeline)

Source: `/Users/nimda/projects/vice-hardsid-libusb/vice` (branch `hardsid-usb`), read only.
All paths below are relative to `vice/src/` unless stated. Line numbers are from this checkout.

---

## 0. TL;DR

* **Emulation is paced by the audio device, not by the host clock** (default on every
  desktop platform). `vsync_do_end_of_line()` runs every raster line (63/65 cycles,
  ~64 µs) and calls `sound_flush()`, which blocks in 1 ms sleeps until the audio device
  has room for a whole fragment. The emulator therefore runs **ahead of wall-clock by
  the audio buffer fill (20 ms default on macOS, ~32 ms elsewhere)**, in bursts of
  roughly one fragment / one 1 ms sleep (~650–2,600 cycles). Long-term its rate follows
  the **sound card's crystal**, not the host monotonic clock (tens of ppm off).
* With no timing-source audio device (Sound off, dummy/file devices, Speed < 50 %),
  pacing switches to host-tick sleeping every raster line after a 2 ms check, so lead
  is ~0 and jitter is the sleep overshoot.
* **`CLOCK` is `uint64_t`** (`types.h:61`), so `maincpu_clk` never overflows. But it is
  **not monotonic**: every CPU reset sets `maincpu_clk = 6` (`maincpu.c:438`,
  `mainc64cpu.c:644`), and snapshot load sets it to the saved value. **`tick_t` is
  `uint32_t` µs** (`arch/shared/archdep_tick.h:41-44`) and wraps every ~71.6 min, so it
  can't be the engine's time base. Use our own 64-bit ns clock.
* **There is no SID-engine hook for pause, resume, warp or stalls.** The idiom
  everywhere is `vsync_suspend_speed_eval(); sound_suspend();`, and both act only on
  vsync and the audio device. Reset and engine open, init or close *do* reach the SID
  layer through `sid_sound_machine_*()` in `sid/sid.c`, which is where USBSID already
  hooks in. Recommendation: a **heartbeat alarm** in the maincpu alarm context, plus
  stale-heartbeat detection in the service thread. It catches pause, menus, monitor,
  dialogs and UI stalls with no core changes. Warp is read with `vsync_get_warp_mode()`.
* **USB I/O must run on a dedicated service thread.** Engine entry points are called
  from the VICE thread *and* from the GTK UI thread: snapshot load from the file dialog
  or while paused, engine switch from settings, and `sound_close()` at exit after the
  VICE thread was joined. Blocking USB calls on the VICE thread stall the UI through
  the mainlock. IOKit async needs a run loop the VICE thread doesn't have. The SDL UI
  is single-threaded, so the emulation thread is also the UI thread there.
* **Map clk to host time from measured (clk, host_ns) beacons, not from nominal
  cycles_per_sec alone.** Anchor on the *late envelope* (emulation arrival time + L),
  re-anchor on every discontinuity, and trim drift slowly. Speed ≠ 100 % is handled
  automatically by measuring. Frame skipping doesn't matter: VICE always executes every
  cycle and skips only rendering, and only in warp.

---

## 1. Time types and clocks

| Item | Where | Facts |
|---|---|---|
| `CLOCK` | `types.h:61` | `typedef uint64_t CLOCK;` `CLOCK_MAX = ~0`. No clk_guard or overflow handling exists any more. `alarm_context_time_warp()` exists (`alarm.c:79`) but no caller resets the clock through it. |
| `maincpu_clk` | `maincpu.h:59` (`extern CLOCK maincpu_clk;`), defined in `maincpu.c:246`, `c64/c64cpusc.c:38` (x64sc) | Advanced by the CPU core. **Set to 6 on every CPU reset**: `maincpu.c:425-446` `cpu_reset()` → `maincpu_clk = 6; CPU_ADDITIONAL_RESET(); machine_reset();` (same at `mainc64cpu.c:632-651` for x64sc). Restored from the snapshot by `maincpu_snapshot_read_module()` (`SMR_CLOCK(m, &maincpu_clk)`, `maincpu.c:902`, `mainc64cpu.c:972`). |
| C128 2 MHz | `vicii/vicii-clock-stretch.c:35-58` `vicii_clock_add()` | In fast mode `maincpu_clk` still counts **1 MHz** cycles; half cycles go to `vicii.half_cycles`. SID writes are always in the 1 MHz domain, so no special case is needed. |
| `tick_t` | `arch/shared/archdep_tick.h:33-66` | `#define TICK_PER_SECOND (MICRO_PER_SECOND)`; `typedef uint32_t tick_t;` → **wraps every 4294.97 s (71.6 min)**. `tick_now()` comes from `QueryPerformanceCounter` (Windows), `mach_absolute_time` (macOS), `CLOCK_MONOTONIC_RAW` (Linux) (`archdep_tick.c:83-114`). `tick_sleep()` uses a waitable timer (Windows, no HIGH_RESOLUTION flag) or `nanosleep` (`archdep_tick.c:116-202`). `tick_now_after()` fixes ±1 tick across CPUs on Windows. |
| Windows timer resolution | `arch/shared/archdep_exit.c:171-178` `archdep_set_main_thread()` | `timeBeginPeriod(1); SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);` (this file is the GTK3 path), so 1 ms sleeps are possible on Windows. |

**Engine rule:** keep a private `uint64_t now_ns()` (`mach_absolute_time` /
`clock_gettime(CLOCK_MONOTONIC)` / QPC) inside the library. Never use `tick_t` for
anything longer than a few seconds. Never read `maincpu_clk` from the service thread:
it is a non-atomic 64-bit value, torn on 32-bit builds. Publish it instead.

### 1.1 Machine clock rates (how cycles_per_sec is known)

| Machine / sync | cycles/s | cycles/line | lines | cycles/frame | frames/s |
|---|---|---|---|---|---|
| C64 PAL (`c64/c64.h:35-40`) | 985248 | 63 | 312 | 19656 | 50.1245 |
| C64 NTSC (`c64/c64.h:42-46`) | 1022730 | 65 | 263 | 17095 | 59.826 |
| C64 NTSC old (`c64/c64.h:48-52`) | 1022730 | 64 | 262 | 16768 | 60.99 |
| C64 PAL-N (`c64/c64.h:54-60`) | 1023440 | 65 | 312 | 20280 | 50.47 |
| C128 PAL (`c128/c128.h:32-36`) | 985248 | 63 | 312 | 19656 | 50.12 |
| C128 NTSC (`c128/c128.h:38-42`) | 1022730 | 65 | 263 | 17095 | 59.83 |

How it is propagated:

* `machine_change_timing()` (`c64/c64.c:1390-1440`, `c128/c128.c:~1340-1370`) sets
  `machine_timing.*`, then calls
  `vsync_set_machine_parameter(rfsh_per_sec, cycles_per_sec)`,
  `sound_set_machine_parameter(cycles_per_sec, cycles_per_rfsh)` and
  **`sid_set_machine_parameter(cycles_per_sec)`** (`sid/sid.c:1432-1443`: today it
  forwards to `catweaselmkiii_`, `hardsid_` and `usbsid_set_machine_parameter`). That
  is the hook for the engine's "C64 clock changed" event.
* Getters: `long machine_get_cycles_per_second(void)` and
  `long machine_get_cycles_per_frame(void)` (`machine.h:133,136`; `c64/c64.c:1374-1382`).
* `sound_set_machine_parameter()` sets `sid_state_changed = TRUE`, so the next
  `sound_flush()` calls `sid_init()` → `sid_sound_machine_init(psid, speed, cycles_per_sec)`
  for every chip (`sound.c:1063-1100`, `sid/sid.c:703-709`).

---

## 2. Pacing: vsync.c and sound.c in detail

### 2.1 Call sites

`vsync_do_end_of_line()` (`vsync.c:496-641`) is called **once per raster line** by the
video chip's raster draw alarm: `viciisc/vicii.c:438` (x64sc), `vicii/vicii.c:1261`
(x64, x128), plus `vsync_do_vsync()` once per frame (`viciisc/vicii.c:443/451`,
`vicii/vicii.c:1266/1307`). Both run on the emulation ("VICE") thread, inside the CPU
loop's alarm dispatch.

### 2.2 `vsync_do_end_of_line()` step by step

```c
tick_between_sync = tick_per_second() / (1000000 / 2000);   /* 2 ms */
can_yield_to_ui   = mainlock_is_vice_thread();
tick_based_sync_timing = sound_flush();                     /* line 523: ALWAYS, every line */
...
if (sync_reset) { re-anchor last_sync_*, sync_target_tick = now; return; }   /* 541-553 */
if (tick_now - last_sync_tick >= 2 ms) {                    /* 559 */
    if (warp_enabled) { mainlock_yield(); }                 /* no sleeping at all in warp */
    else {
        sync_target_tick += tick_per_second() * (clk - last_sync_clk) / emulated_clk_per_second;
        ticks_until_target = sync_target_tick - tick_now;
        if (ticks_until_target < 1 s) {
            if (tick_based_sync_timing) mainlock_yield_and_sleep(ticks_until_target);  /* 601 */
        } else if (behind by > 1 s) {
            log_warning("Sync is %.3f ms behind"); sync_reset = true;               /* 610-611 */
        } else { mainlock_yield(); }
    }
    joystick(); mousedrv_poll();
    last_sync_tick = tick_now;   /* NB: taken BEFORE the sleep */
    last_sync_clk  = clk;
}
```

* `emulated_clk_per_second = cycles_per_sec * cpu_percent / 100.0` (`vsync.c:311-312`),
  with `cpu_percent` from the `Speed` resource (negative = fps target:
  `100 * (-speed) / refresh_frequency`).
* `last_sync_tick` is captured before the sleep, so after a sleep the next line
  re-enters the sync block straight away. In tick-based mode the sleep then repeats
  **every raster line** in ~64 µs steps, so host-time tracking is fine-grained.
* `vsync_suspend_speed_eval()` (`vsync.c:365-371`) sets `sync_reset = true` and calls
  `network_suspend()`. It is called on pause, warp toggle, speed change, sound open and
  close, reset (`vsync_reset_hook`), monitor entry, jam, snapshot traps and SDL menus.
  It is the de facto "timing discontinuity" notification, but only vsync sees it.

### 2.3 `sound_flush()` (`sound.c:1494-1673`): where the real pacing happens

1. On GTK3, it returns at once if not on the VICE thread (`sound.c:1508-1512`).
2. It handles `playback_enabled`, `sound_state_changed` (close and reopen) and
   `sound_playdev_reopen`.
3. It calls `sound_run_sound()`, which generates samples up to `maincpu_clk`. For a
   hardware engine it is `fakesid`, which outputs zeros (`sid/sid.c:1578-1581`), so the
   **audio device keeps pacing the emulation with silence** while the HW engine is
   active. Drive, datasette and cartridge sounds are still mixed in.
4. If `sid_state_changed`, it calls `sid_init()` (speed or timing change).
5. **In warp** (`sound.c:1548`) it drops the buffer and returns, with no blocking.
6. **Speed < 50 %** (`sound_not_sensible_speed_to_play()`, `sound.c:1051-1061`): it
   suspends the device, drops the buffer and returns `true`, so pacing falls to host
   ticks.
7. `nr = bufptr - bufptr % fragsize` (whole fragments only). Then
   **`while (!warp_mode_enabled)`** (`sound.c:1601`): it reads `bufferspace()`. If at
   least one fragment fits, it writes inside `mainlock_yield_begin()/end()` and breaks.
   Otherwise it calls **`mainlock_yield_and_sleep(tick_per_second() / 1000)`** (1 ms,
   `sound.c:1643`) and tries again. Devices without `bufferspace` (pulse) block inside
   `write()` (`pa_simple_write`).
8. It returns `!sound_is_timing_source` (`sound.c:1672`), which tells vsync whether to
   sleep on host ticks.

`is_timing_source` per driver (the last field of `sound_device_t`, `sound.h:210`):
**true**: alsa, coreaudio, dx, pulse, sdl, wmm. **false**: sun/netbsd, dummy, dump, fs,
wav, voc, iff, aiff, mp3, flac, ogg, soundmovie. Default device order
(`sound.c:84-140`): pulse > alsa > coreaudio > sun > dx > wmm > beos > sdl > dummy.

### 2.4 Fragment and buffer sizes (defaults)

`sound.h:104-113`:

```c
#if defined(MACOS_COMPILE)
#define SOUND_SAMPLE_RATE 48000
#define SOUND_SAMPLE_BUFFER_SIZE 20            /* ms */
#define SOUND_FRAGMENT_SIZE SOUND_FRAGMENT_VERY_SMALL
#else
#define SOUND_SAMPLE_RATE 48000
#define SOUND_SAMPLE_BUFFER_SIZE 30            /* ms */
#define SOUND_FRAGMENT_SIZE SOUND_FRAGMENT_MEDIUM
#endif
#define SOUND_SAMPLE_MAX_BUFFER_SIZE 350       /* VSID default */
```

`fragment_divisor[] = {32, 16, 8, 4, 2, 1}` (`sound.c:550-557`). The computation is in
`sound_open()` (`sound.c:1208-1219`):

```c
fragsize = speed / (int)rfsh_per_sec / fragment_divisor[fragment_size];
if (channels <= pdev->max_channels) fragsize *= channels;
fragsize = next power of two;
fragnr   = (int)((speed * bufsize_s + fragsize - 1) / fragsize);
```

| Platform default | fragment | buffer | notes |
|---|---|---|---|
| macOS, PAL, mono: 48000/50/32 = 30 → 32 frames | **0.67 ms** | 30 × 32 = 960 → **20 ms** | 2 SIDs (stereo out): 64, 1.33 ms |
| macOS, NTSC: 48000/59/32 = 25 → 32 | 0.67 ms | 20 ms | |
| Linux/Win, PAL, mono: 48000/50/8 = 120 → 128 | **2.67 ms** | 12 × 128 = 1536 → **32 ms** | stereo: 256, 5.3 ms |

Resources: `SoundBufferSize` (ms, `sound.c:725`), `SoundFragmentSize` (0–4),
`SoundSampleRate`, `SoundEmulateOnWarp` (default 1, `sound.c:733`;
cmdline `-soundwarpmode`), `Sound` (default 1), `Speed` (`vsync.c:210`, default 100),
`InitialWarpMode`. The real values are logged at open:
`"Opened device `%s', speed %dHz, fragment size %.2fms, buffer size %.2fms"`
(`sound.c:1266-1272`). Ask testers for this line.

At open, `sound_open()` pre-fills the device with `bufferspace() - fragsize` of silence
(`sound.c:1283-1292`). So right after an open, a resume (the device was suspended or
drained) or a sync reset, the emulator first **bursts** to refill 20–32 ms of audio in
a few ms of host time.

### 2.5 Answer (1): how bursty is emulation relative to wall clock?

* **Audio-paced (normal case).** The VICE thread runs flat out until the device is full,
  then sits in 1 ms sleeps at the next raster line's `sound_flush()`. Steady state:
  - **Lead:** emulated time is ahead of audible time by the device fill, between
    `bufsize - fragsize` and `bufsize`: **~19–20 ms on macOS, ~29–32 ms on Linux and
    Windows** by default (pulse's `tlength` is the same size, `soundpulse.c:71-72`).
  - **Burst size:** about max(one fragment, one 1 ms sleep plus overshoot). That is
    **~650–1,300 cycles on macOS and ~2,600 cycles elsewhere**, produced in tens to a
    couple of hundred µs of host time (x64sc runs ~5–20× real time on a modern CPU).
  - **Arrival jitter** of a write (host time of the store minus its ideal time):
    typically 1–3 ms. It grows with Windows timer granularity (1 ms after
    `timeBeginPeriod(1)`) and scheduling delays.
  - **Slope:** the audio card's sample clock. Host-clock ppm error is invisible to VICE
    but **visible to us**, and the HardSID crystal is a third clock.
* **Host-tick paced** (Sound off, a non-timing device, Speed < 50 %). After the first
  2 ms check it sleeps toward `sync_target_tick` every raster line. Lead is ~0, and
  jitter is the sleep overshoot (tens of µs on Linux and macOS, up to 1–2 ms on Windows).
* **Warp:** no sleeping, only `mainlock_yield()` every 2 ms. Emulation runs at many
  times real time, so writes arrive far too fast and must be dropped or silenced.
* **Stalls** (clk frozen while wall time runs):
  - pause (§3.1);
  - SDL menus (CPU trap, the whole UI runs inside it, `arch/sdl/uimenu.c:958-1008`);
  - monitor;
  - snapshot and other dialogs (trap loops in `arch/gtk3/uisnapshot.c:254-266`);
  - UI handlers holding the mainlock (any GTK resource change, settings dialogs; tens
    to hundreds of ms when heavy dialogs are built);
  - sound device reopen (resource changes, snapshot load);
  - disk or drive operations (`drive/drive.c:675` `sound_suspend()`);
  - jam dialog (`machine.c:128-129`);
  - host preemption.

  After a stall the audio device has drained, so emulation **bursts ahead** to refill
  it. If behind by more than 1 s, vsync logs "Sync is … behind" and re-anchors.
* **Speed ≠ 100 %:** `sound_set_relative_speed()` (`sound.c:1837-1855`) changes
  `speed_percent` and sets `sid_state_changed`. `sid_init()` then renders at
  `speed = sample_rate*100/speed_factor` (`sound.c:1081`), so the audio device paces
  emulation at `cycles_per_sec * speed/100`. Between 50 % and the maximum, audio stays
  the pacer; below 50 %, host ticks take over.
* **Frame skipping:** not a factor. `vsync_should_skip_frame()` (`vsync.c:643-684`)
  skips *rendering* only, and only in warp (10 fps cap). Every emulated cycle always
  runs.

---

## 3. Hooks for pause / resume / warp / reset / snapshot / stalls

### 3.1 Pause

* **GTK3** (`arch/gtk3/ui.c`):
  - `ui_pause_enable()` (`2700-2717`, UI thread, takes the mainlock) sets
    `is_paused = 1` and calls `vsync_on_vsync_do(pause_loop, NULL)`.
  - `pause_loop()` (`2662-2683`) then runs on the VICE thread at the **end of the next
    frame** (`vsync_do_vsync` → `execute_vsync_callbacks`). Each iteration calls
    `vsync_suspend_speed_eval(); sound_suspend(); joystick(); mousedrv_poll();
    ui_pause_loop_iteration()` (a `mainlock_yield_and_sleep(1/60 s)`), then reschedules
    itself.
  - `ui_pause_disable()` (`2723-2736`) sets `is_paused = 0`. Emulation continues from
    the same clk, and the next end-of-line takes the `sync_reset` branch.
  - Frame advance is `vsyncarch_advance_frame()` → pause off, then pause on again in
    `vsyncarch_postsync()` (`arch/gtk3/vsyncarch.c:46-60`), so one frame is emulated
    while "paused".
* **SDL** (`arch/sdl/uipause.c:45-79`): `ui_pause_enable()` sets `is_paused = 1` and
  calls `interrupt_maincpu_trigger_trap(pause_trap)`. The trap runs
  `vsync_suspend_speed_eval(); sound_suspend(); while (ui_pause_loop_iteration());`
  (`SDL_Delay(10)`).
* `int ui_pause_active(void)` exists in both UIs (`arch/gtk3/ui.h:130`, SDL `ui.h`), but
  it is an arch header and not good to include from `sid/`.
* **No SID-engine callback** on pause or resume. `sound_suspend()` (`sound.c:1676-1703`)
  only fades and suspends the *playback device*, and returns at once if no device is
  open. `sound_resume()` is not called on unpause; `sound_flush()` calls it on every
  flush (`sound.c:1560`).
* **Pitfall:** `vsync_on_vsync_do()` can't be used for a per-frame engine hook. The
  `while (callback_queue->size)` loop in `execute_vsync_callbacks()` (`vsync.c:124-144`)
  runs a callback that reschedules itself again at once, an endless loop. That is how
  `pause_loop` *is* the pause, because it sleeps every iteration. One-shot use (for
  example "resync at the next frame") is fine. The queue also runs at machine reset
  (`vsync_reset_hook()`, `vsync.c:373-378`).

### 3.2 Warp

* Setter: `void vsync_set_warp_mode(int val)` (`vsync.c:186-194`) sets `warp_enabled`
  and calls `sound_set_warp_mode()` (→ `sound_suspend()` / `sound_resume()`,
  `sound.c:1857-1866`) and `vsync_suspend_speed_eval()`. It also flags a thread priority
  update: on macOS the VICE thread leaves realtime scheduling in warp
  (`arch/shared/macOS-util.m:160-171`).
* Getter: **`int vsync_get_warp_mode(void)`** (`vsync.c:196-199`, `vsync.h:57`), a
  plain static int that is cheap to poll from the engine on the VICE thread.
* Callers:
  - GTK actions `arch/gtk3/actions-speed.c:90` and `ui.c:2780` (UI thread, under the
    mainlock via `ui_action_dispatch_impl()`, `ui.c:1186-1203`);
  - `arch/gtk3/widgets/settings_speed.c:66-68`;
  - SDL `arch/sdl/actions-speed.c:49`;
  - **autostart** `autostart.c:823` (VICE thread). `AutostartWarp` defaults to **1**
    (`autostart.c:410`), so almost every autostart runs a warp phase;
  - `vsync_init()` from `InitialWarpMode` or `-warp`.
* In warp with `SoundEmulateOnWarp=1` (the default), `sound_run_sound()` still runs.
  Hardware engines bypass sound entirely (§4), so **writes keep arriving at warp speed**.
  The engine must check warp itself.

### 3.3 Reset

Chain on the VICE thread, at the next CPU cycle loop after `machine_trigger_reset()`
(`machine.c:218-230`, async via the CPU's reset flag):

```
cpu_reset()                      maincpu.c:425  / mainc64cpu.c:632
  maincpu_clk = 6;               <-- clk goes BACKWARDS
  machine_reset()                machine.c:248
    machine_specific_reset()     c64/c64.c:1261 / c128/c128.c:1208
      sid_reset()                sid/sid.c:593
        sound_reset()            sound.c:1478   (fclk/wclk/lastclk = maincpu_clk; bufptr = 0)
          for each chip channel with psid != NULL:
            sound_machine_reset(psid, maincpu_clk)
              -> sid_sound_machine_reset(psid, cpu_clk)   sid/sid.c:777
                   sid_engine.reset(); usbsid_reset(true)  <-- USBSID's hook (#ifdef)
        memset(siddata, 0)
    ...
    vsync_reset_hook()           -> execute_vsync_callbacks(); vsync_suspend_speed_eval()
    first reset only: machine_powerup()
```

* `MACHINE_RESET_MODE_POWER_CYCLE` additionally calls `machine_powerup()` first.
* **Alarms are not cleared on reset.** Every module re-arms its own. An engine alarm left
  pending at, say, clk 50,000,000 won't fire until the new clock gets back there, so the
  engine **must re-arm in its reset hook** (USBSID does this in `us_device_reset()`,
  `arch/shared/hwsiddrv/us-unixwin-device.c:113-132`).
* `sid_sound_machine_reset()` is called **once per SID channel**, and only while the
  sound device is open (psid exists). It has to be idempotent.

### 3.4 Snapshot load

`c64_snapshot_read()` (`c64/c64-snapshot.c:103-158`; C128 `c128/c128-snapshot.c:95-145`):

1. `maincpu_snapshot_read_module()` sets **`maincpu_clk` to the saved value**: an
   arbitrary jump, forward or back.
2. `sid_snapshot_read_module()` (`sid/sid-snapshot.c:~270-410`) does, for SID 0:
   `resources_set_int("SidStereo")`, **`sound_close()`**, `resources_set_int("Sound")`,
   **`set_sid_engine_with_fallback(saved_engine)`**, which
   **switches the engine to whatever the snapshot was saved with** (fallback FastSID).
   A ReSID snapshot loaded while HardSID USB is active therefore closes our engine.
   Then `memcpy(siddata)` and **`sound_open()`**.
3. The per-SID extended module (`sid/sid-snapshot.c:1060-1120`) calls the engine's
   `state_write` if `intended_sid_engine == current`. Otherwise it **replays the 32
   registers with `sid_store()` / `sidN_store()`** at the restored clk, which gives a
   free register write-back.
4. `sound_snapshot_finish()` (`sound.c:1874-1877`, `snddata.lastclk = maincpu_clk`).
5. On failure, `machine_trigger_reset()`.

**Threads.** Quickload and quicksave run as a CPU trap on the VICE thread
(`arch/gtk3/uisnapshot.c:322-350`). The **file-dialog load runs
`machine_read_snapshot()` on the GTK UI thread** (`uisnapshot.c:209-222`). Meanwhile the
VICE thread is parked in `load_snapshot_trap()`'s `mainlock_yield_and_sleep(1/60 s)`
loop (`uisnapshot.c:254-266`), or in the pause loop when paused (`uisnapshot.c:361-366`
calls the impl directly). Engine code therefore runs on a thread other than the VICE
thread. Calls are still serialized: the VICE thread is parked and doesn't emulate.

### 3.5 Engine lifecycle hooks that do exist (the USBSID precedent)

All in `sid/sid.c`; HardSID USB would add `#ifdef HAVE_HARDSIDUSB` branches next to them:

| Function | Line | When / thread |
|---|---|---|
| `int sid_engine_set(int engine)` | 1351-1409 | `SidEngine` resource setter (`sid/sid-resources.c:122-179`, then `sound_state_changed = 1`). UI thread under the mainlock (settings), VICE thread (cmdline at init, quickload), UI thread (dialog snapshot load). Opens or closes the HW device. |
| `set_sound_func()` | 1283-1342 | Routes `sid_read_func` / `sid_store_func` to the engine. HW engines go **direct**, not through `sound_store()`. |
| `sid_sound_machine_init(psid, speed, cycles_per_sec)` | 703-709 | `sid_init()` on sound open and on every speed or timing change (`sid_state_changed`). VICE thread. USBSID calls `usbsid_open()` here. `speed` = `sample_rate*100/speed%`, so it encodes the speed factor. |
| `sid_sound_machine_close(psid)` | 711-765 | `sound_close()`: device reopen, `Sound=0`, snapshot load, **exit** (`machine_shutdown()`, `machine.c:384`, on the **main thread after the VICE thread was joined**, `arch/gtk3/gtk3main.c:95-112`). USBSID calls `usbsid_close()`. Per chip. |
| `sid_sound_machine_reset(psid, cpu_clk)` | 777-785 | §3.3. |
| `sid_sound_machine_cycle_based()` | 1236-1272 | HW engines return 0. |
| `sid_set_machine_parameter(clock_rate)` | 1432-1443 | PAL/NTSC change. |
| `sid_engine_get_max_sids()` | 1455-1490 | UI limits. |
| `sid_state_read/write` + `sid/sid-snapshot.c` per-engine module | 1411-1430; snapshot 797-960 | Snapshot. |

`Sound=0` disables HW SIDs too: `set_playback_enabled()` → `sound_machine_enable()` →
`sid_sound_machine_enable()` → `set_sound_func()` routes to `sid_write_off`
(`sound.c:602-609`, `sid/sid.c:1344-1349`).

### 3.6 Store path timing (what clk a write carries)

`sid_store_chip()` (`sid/sid.c:311-327`):

```c
siddata[chipno][addr] = byte;
machine_handle_pending_alarms(maincpu_rmw_flag + 1);
if (maincpu_rmw_flag) { maincpu_clk--; sid_store_func(addr, lastsidread, chipno); maincpu_clk++; }
sid_store_func(addr, byte, chipno);
```

* RMW instructions produce **two writes one cycle apart** (old value at clk-1, then the
  new one). The timeline must accept 1-cycle gaps and spread them to the HardSID's
  minimum write gap.
* x64sc: the store happens before the clock increment (exact cycle). x64 and x128 use
  the older core, with ±1 cycle constant offsets. Reads on non-SC machines do
  `maincpu_clk++` around `sid_read_func` (`sid/sid.c:270-280`).
* Monitor writes to $D4xx also go through this path, at a frozen clk.

### 3.7 Recommended hook strategy

1. **Heartbeat alarm** (self-contained, as USBSID does):
   `alarm_new(maincpu_alarm_context, "hardsidusb", cb, NULL)` (`alarm.h:96`), re-armed in
   the callback every N cycles. N = 1 raster line (63) is cheap. ~1,000 cycles (1 ms) is
   enough. The callback signature is `void cb(CLOCK offset, void *data)`, where offset =
   how late it was dispatched. In the callback:
   - publish `{clk = maincpu_clk - offset, host_ns = now_ns(), warp = vsync_get_warp_mode()}`;
   - flush the producer batch to the service thread.

   Re-arm in `reset`, `init`, `state_write` and `engine_set`, because the clock can jump
   (§3.3, §3.4). Also re-arm lazily from `store()` if `maincpu_clk` < last seen clk.
2. **Service-thread watchdog.** No heartbeat for > X ms (for example 20–50 ms; flipSID
   uses a 50 ms stale clock) means a stall (pause, menu, monitor, dialog, UI lock or
   host hiccup): abort the queued timeline and silence. When beacons resume: restore the
   register image and re-prime.
3. **Discontinuity detection on the producer side.** clk < last clk (reset, snapshot),
   clk jumping far forward (snapshot), warp on or off (polled), or
   `sid_sound_machine_init` (speed, timing, device reopen): emit a `RESYNC` marker into
   the queue.
4. **Optional, small and upstream-friendly core hook:** a call such as
   `sid_timing_discontinuity()` at the end of `vsync_suspend_speed_eval()`
   (`vsync.c:365`). One line catches pause, warp, speed, monitor, jam, snapshot traps,
   SDL menus, sound reopen and reset at the moment they happen, not 20–50 ms later. It
   is optional, because the heartbeat already covers all of these.

---

## 4. Threads, the mainlock, and answer (3): where to do USB I/O

### 4.1 The threading model

* **GTK3 only** gets `USE_VICE_THREAD` (`configure.ac:1749-1755`: `AC_DEFINE(USE_VICE_THREAD)`,
  `-pthread` in VICE_CFLAGS, CXXFLAGS and LDFLAGS). The **SDL1/2 and headless UIs are
  single-threaded**: emulation, UI and menus share one thread, and the mainlock macros
  turn into no-ops (`mainlock.h:58-73`, where `mainlock_yield_and_sleep` is
  `tick_sleep`).
* VICE thread: created in `main.c:553-573` (8 MB stack), runs `vice_thread_main()` →
  `mainlock_set_vice_thread()` → `maincpu_mainloop()` (`main.c:588-660`). macOS puts it
  in the **time-constraint (realtime) class** with computation 0, constraint 1/60 s, and
  back to normal in warp (`macOS-util.m:160-171`; helpers `move_pthread_to_*` are
  `static` there and not reusable).
* GTK main thread: UI, plus the render thread (`arch/gtk3/render_thread.c`, a GThreadPool).
* **Mainlock** (`mainlock.c`): a plain mutex `main_lock` that the VICE thread owns
  except inside `mainlock_yield_begin()/end()`:
  - `mainlock_yield()`: `vsync.c` every ≥2 ms;
  - `mainlock_yield_and_sleep()`: vsync sleeps, `sound_flush()` 1 ms waits, pause,
    traps;
  - the window around every `playdev->write()` (`sound.c:1618-1640`).

  The UI calls `mainlock_obtain()` / `mainlock_release()`. Every locked GTK signal
  handler (`arch/gtk3/vice_gtk3_locking.c`), resource widget (`resourcewidgetmediator.c`)
  and UI action (`ui.c:1186-1203`) does. The UI only gets in at those yield points, and
  **while the UI holds the lock the VICE thread is blocked**. `mainlock_obtain()` on the
  VICE thread is a bug (`mainlock.c:206-221`).
* No general thread abstraction exists in VICE. Only `main.c` (VICE thread) and
  `lib/libusbsiddrv/USBSID.cpp` (its own pthread, `pthread_setname_np`, cond-var wakeups;
  `USBSID.cpp:780-870`) create threads. USBSID builds use libusb and pthreads
  unconditionally. Under SDL builds, `-pthread` is not added by configure: a build
  risk to check.

### 4.2 Engine entry points by thread

| Entry | Thread(s) |
|---|---|
| `store` / `read` | VICE thread normally; **UI thread** during dialog snapshot load (register replay, §3.4) |
| `init`, `reset`, alarm callback | VICE thread (reset is also reachable from a UI-thread snapshot load *failure* → `machine_trigger_reset` is async, so the reset itself runs on the VICE thread) |
| `engine_set` (open/close) | UI thread under the mainlock (settings), VICE thread (cmdline, trap), UI thread (snapshot dialog) |
| `close` at exit | **Main thread after the VICE thread was joined** (`gtk3main.c:95-112`) |
| warp change | UI thread (actions) or VICE thread (autostart) |

### 4.3 Verdict: a separate service thread does all USB I/O

Reasons:

1. **Blocking costs.**
   - libusb bulk transfers block up to their timeout. flipSID's transfer timeout is
     250 ms, and the abort block plus its poll take 6–12 ms.
   - The vendor's busy back-pressure (more than 8 of 16 packages) needs waiting.
   - Any of that on the VICE thread stops emulation **and the UI**, which waits for the
     mainlock. It would also distort VICE's own pacing (vsync would see a stall and
     re-anchor) and cause audio underruns.
2. **IOKit.** The flipSID notes say "the IOKit host and its transports are bound to the
   run loop of the thread that uses them". The VICE thread has no CFRunLoop. The GTK
   main thread has one, but it is the UI thread and blocked by emulation.
3. **Multiple caller threads** (§4.2). A service thread with a queue makes the engine's
   public API thread-agnostic. `close` becomes "signal, then join with a budget".
4. **SDL single thread.** Without a service thread, USB stalls would freeze the SDL
   menus too, and timing would follow the UI.
5. **Precedent.** USBSID's default mode (`readmode == 0`) is exactly this: a ring buffer
   plus a driver thread (`us-unixwin-device.c:172-183`, `writeringcycled_USBSID`).

Shape of the engine:

* **Producer side (VICE thread, at most one at a time):** append
  `{clk, chip, reg, val}` to a local batch. Publish it to an SPSC ring or a mutex-guarded
  queue from the heartbeat alarm, and also when the batch fills.
  - The library is C99, so it has no C11 atomics. Use a pthread mutex (uncontended,
    ~25 ns; a 16 kHz digi is ~12k writes/s, negligible), or compiler builtins behind a
    small portability header.
  - Producer calls are serialized by mainlock handoff or by the parked VICE thread
    (§3.4). They are not on a fixed thread, so don't rely on thread-local state.
  - Never block: on overflow, drop and count, then force a resync.
* **Service thread:** owns the USB context (libusb or IOKit run loop), the timeline,
  the register images (tune and chip), drift trim, silence and restore. It ticks
  every 2 ms while playing and sleeps longer when idle (flipSID's `nextWakeNs()`).
  - Priority: on macOS, its own time-constraint policy (VICE's helper is static).
  - On Windows, `THREAD_PRIORITY_TIME_CRITICAL`. `timeBeginPeriod(1)` is already set
    process-wide on GTK.
  - On Linux, try `SCHED_FIFO` or rtkit and ignore failure.
* **Read (`$D41B/$D41C/$D419/$D41A`):** the existing HardSID engine answers write-only
  registers from a shadow and calls the driver for the others (`sid/hardsid.c:98-109`).
  A synchronous USB read on the emulation thread can't be cycle-exact with a delayed
  timeline anyway. Answer from the shadow and emulate OSC3/ENV3 approximately, or
  return 0, as the HardSID USB DLL path does (`hs-win32-dll.c:261-268` only reads on
  non-USB hardware). This is an open choice for the user.

---

## 5. Answer (4): mapping maincpu_clk to host time robustly

### 5.1 What not to do

* Don't use `t = (clk - clk0) / cycles_per_sec` with a single anchor taken at the first
  write:
  - emulation bursts up to a whole audio buffer ahead after every resume or open
    (§2.4), so an anchor taken during a burst makes later writes late;
  - emulation's long-term rate is the sound card's clock, so a fixed nominal rate
    drifts;
  - Speed ≠ 100 % changes the rate;
  - reset and snapshot load make clk jump.
* Don't use `tick_t` (32-bit wrap) or VICE's `vsync` internals (`sync_target_tick` is
  static).

### 5.2 Recommended model

Let beacons `b_i = (clk_i, host_i)` come from the heartbeat (§3.7), and stores carry
clk. Keep a timeline epoch `E = {clk_a, host_a, rate}` so that
`play_host(clk) = host_a + (clk - clk_a) / rate + L`.

1. **Epoch start (resync).** Do this after a reset, snapshot, warp end, pause end,
   stall end, speed or timing change, engine open, or underrun.
   - Wait for beacons again.
   - Set `rate` = nominal `cycles_per_sec * speed%/100`. Speed comes from
     `resources_get_int("Speed")` (negative = fps target; convert with
     `machine_get_cycles_per_frame()`) or from the `speed` argument of
     `sid_sound_machine_init`. Measuring it over the first 100–200 ms also works.
   - Anchor on the **late envelope**. Emulation is early during the refill burst, so
     take `host_a/clk_a` from the beacon with the **largest**
     `host_i - (clk_i - clk_a)/rate` over a short settle window (≈ one audio buffer,
     20–32 ms), or simply
     `host_a = first beacon host + (SoundBufferSize ms)`. Mute until the first write's
     play time.
   - Prime the device like flipSID: throwaway `04 EE`, register restore with control
     registers last, then a delay to the first write's play time.
2. **Latency L** (resource `HardSIDUSBLatency`, ms). It must cover:
   - the emulation's arrival jitter after the envelope anchor (≈ 1–3 ms typical, more
     on Windows or a loaded host);
   - the service tick (2 ms);
   - the USB package span (flipSID: 15 ms or 254 words);
   - the device queue position.

   flipSID used P = 30 ms (presentation delay) with D = 100 ms queue target, and the
   audio ring as the pacer. In VICE the emulation is only ~20–32 ms ahead of audible,
   not 150 ms, so a **default L of about 30–40 ms** gives roughly the same feel. Make L
   ≥ SoundBufferSize to keep the HW SID in step with VICE's own audio (drive sounds,
   digimax). Expose it and log late-write counts.
3. **Drift trim.** Error = (envelope arrival time of recent beacons + margin) minus
   `play_host(clk) - L`. The VICE side's slope is the sound card's clock, and the
   device side is the HardSID crystal (pitch corrected or raw).
   - Slew `rate` and the epoch tail slowly. flipSID: dead band ±500 cycles, at most
     2,000 ppm, applied by adding or cutting delays and never going under the write
     gap.
   - If the envelope ever crosses `play_host - L - safety` (writes would be late),
     push the anchor later at once (a step).
   - Reading device position from the status block is optional (flipSID reads it when
     a package is due).
4. **Discontinuities** must end the epoch, not trim it:
   - clk going backwards;
   - a forward jump bigger than the wall time elapsed × rate × 2 (for example after a
     snapshot);
   - heartbeat staleness;
   - the warp flag;
   - an `init` or `set_machine_parameter` call;
   - a beacon later than the epoch by more than, say, 250 ms (host hiccup).

   Each one means: abort, silence (flipSID: 40,000 cycles plus 18 writes per socket),
   restore and prime.
5. **Warp:** silence at warp on. While in warp, keep updating the register image only
   (no USB writes). At warp off, restore the image (controls last) and start a new
   epoch.
6. **Legacy low-latency "flush-on-gap" mode** (as `hs-win32-dll.c:270-308`):
   - each write carries `elapsed = (clk - lastaccess_clk) & 0xffff`;
   - after more than `HARDSID_FLUSH_CYCLES = 1000` cycles of gap the delay is dropped
     (0) and a flush is forced;
   - a 1 ms Windows timer flushes after `HARDSID_FLUSH_MS = 50` ms idle
     (`hs-win32-dll.c:66-67, 166-176`).

   This mode needs no host-time mapping. It relies on the device queue being short and
   on emulation arriving roughly in real time, and the audio-paced emulation's 20–32 ms
   lead and ~1–3 ms burst size show up directly as timing jitter in that mode. Its
   latency is lowest, but it isn't cycle-exact across bursts. USBSID does something
   similar: `us_delay()` deltas plus a per-raster flush alarm
   (`us-unixwin-device.c:257-274, 370-383`).

### 5.3 Speed, frame skip and timing source summary

| Situation | Pacer | Lead | What the engine sees | Mapping action |
|---|---|---|---|---|
| Normal, audio device is a timing source | Audio card | 20–32 ms | Bursts of ~0.7–2.7 ms of cycles | Envelope anchor + trim |
| Sound off, or a non-timing device (dummy, wav…) | Host ticks per raster line | ~0 | Smooth; jitter is the sleep overshoot | Same model, small envelope |
| `Sound=0` | — | — | HW engine disabled (`sid_write_off`) | Nothing to do |
| Speed 50 %…N % | Audio card at speed% | Same | Rate = nominal × speed% | New epoch on change (`sid_state_changed` → `init`) |
| Speed < 50 % | Host ticks; audio muted | ~0 | Slow writes | Play stretched, or silence (a product decision) |
| Warp | None | Unbounded | Writes much faster than real time | Silence and image only |
| Frame skip | n/a | n/a | No effect; all cycles run | None |
| Pause, menu, monitor, dialogs | Stopped | Audio drains | No heartbeat | Silence on stale; restore on resume |

---

## 6. Open risks and questions

1. **Stall detection latency vs. silence.** Heartbeat staleness needs ~20–50 ms to call
   a pause, and during that time the HW plays out what's queued (up to L). Either live
   with it (flipSID reports up to ~12 ms before abort) or add the one-line hook in
   `vsync_suspend_speed_eval()`.
2. **Snapshot load switches the engine** to the one saved in the snapshot
   (`set_sid_engine_with_fallback`). Snapshots saved with HardSID USB need their own
   module name ("SIDHARDSIDUSB…") and engine ID, or they'll fall back to FastSID on
   builds without the engine. Snapshots from other engines will switch away from
   HardSID USB. Ask the user whether HardSID USB should "stick", which would change
   `sid-snapshot.c` behaviour.
3. **Engine close on every sound reopen.** `sound_close()` calls
   `sid_sound_machine_close()` on any sound resource change, a snapshot load or `Sound`
   toggling. USBSID closes the USB device there. For us, prefer "silence and keep open"
   on `sound_close`, and a real close only on `engine_set` away or at shutdown. That
   avoids re-enumerating, and the IOKit exclusive-open problems flipSID hit.
4. **Exit runs on the main thread after the VICE thread joined.** The shutdown budget
   (abort, silence, join, about 1 s as in flipSID) delays VICE's exit. Close must be safe
   if the service thread is mid-transfer.
5. **SDL builds:** single thread, no `-pthread` from configure. Confirm pthreads
   (mingw winpthreads, glibc) or use SDL threads for the service thread.
6. **Audio-card clock vs. host clock vs. HardSID crystal.** Three clocks. The trim has
   to absorb ±100 ppm plus the pitch-correction ratio (raw mode: the HardSID's 1 MHz vs
   PAL 985,248 Hz is +1.5 %; corrected mode adjusts the delays).
7. **RMW double writes** 1 cycle apart, and digis at about 12k writes/s, against the
   HardSID write floor (flipSID measured the write gap and floor; see
   `docs/hardsid-usb.md` "The write floor").
8. **SID reads are not cycle-exact** with a delayed timeline. OSC3/ENV3 readers (some
   tunes and random-number routines) will differ. POT registers are handled in
   `sid_read_chip()` before the engine (`sid/sid.c:240-266`), so paddles and mice still
   work.
9. **Multiple SIDs:** up to 8–10 VICE SIDs (`SOUND_SIDS_MAX 10`) map onto 4U sockets.
   Every VICE SID channel calls `reset`, `init` and `close` once.
10. **Autostart warp is on by default**, so silence followed by restore will happen on
    almost every autostart. The restore must produce no click: control registers last,
    and gate handling as in flipSID.
11. **Event recording, history and netplay** (`network.c` calls `sound_suspend` at
    `502/579/740`) are more stalls. The heartbeat covers them.
12. **x64 vs x64sc** store timing offsets (±1 cycle) and C128 fast mode are harmless,
    because the clock is always 1 MHz units.
