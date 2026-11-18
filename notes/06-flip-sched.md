# 06: Porting spec for flipSID's scheduling and timing layer (HardSID USB -> VICE)

Sources read (all read-only). Paths are relative to `/Users/nimda/projects/flipsid` unless they say otherwise:

| Area | Files |
|---|---|
| Device boundary | `src/core/sidout/include/flipsid/sidout/sid_device.h` (121 lines), `device_op.h` (74) |
| Clock adapter (tempo, pitch, write gap) | `sidout/include/.../clock_adapter.h` (140), `src/core/sidout/clock_adapter.cpp` (170) |
| Scheduler (timeline, gate, trim) | `sidout/include/.../scheduler.h` (374), `src/core/sidout/scheduler.cpp` (1391) |
| Silence/reset sequences | `sequences.h` (126), `sequences.cpp` (187) |
| Socket plan | `socket_plan.h` (119), `socket_plan.cpp` (130) |
| Stream (render -> service ring) | `sid_stream.h` (310), `sid_stream.cpp` (249) |
| Write ops helper | `write_ops.h` (64), `write_ops.cpp` (40) |
| Calibration | `clock_calibration.h` (148), `clock_calibration.cpp` (187) |
| Service thread | `sid_out_service.h` (477), `sid_out_service.cpp` (1347) |
| Write tee | `src/core/engines/write_tee.cpp` (335), `include/flipsid/engines/sid_write_sink.h` |
| Player side | `src/core/player/session.cpp:103-121,270`, `src/core/player/renderer.cpp:971-1009` |
| Priority | `src/platform/thread_priority.cpp` (321), `include/flipsid/platform/thread_priority.h` (113) |
| USB thread/timer details | `src/hardsid/windows_usb.cpp:272-327`, `src/hardsid/include/flipsid/hardsid/windows_usb.h:30-60`, `src/hardsid/transport_libusb.cpp:316-378`, `src/hardsid/transport_iokit.cpp:688-717,743,769` |
| Design | `docs/DESIGN.md` §7.3 (lines 5789-8365, especially "Modules and data flow" 5989, "Scheduler, pacing and the running gate" 6208, "The scheduler as built" 6282, "The service as built" 6350, "The transport as built" 6570, "Pitch and calibration as built" 6680, "Clock, tempo, pitch and drift" 7586, "Failures" 7870); §2.1 "Underruns under full CPU load" (247-549) |
| VICE (for the mapping) | `/Users/nimda/projects/vice-hardsid-libusb/vice/src/sid/hardsid.c`, `sid/sid.c:1255-1345,1431-1443`, `arch/shared/hwsiddrv/hs-win32-dll.c:66-70,145-176,270-308`, `sound.c:1676-1730,1857-1866`, `vsync.c:496-523`, `arch/gtk3/ui.c:2662-2716`, `c64/c64.h:35-54` |

All flipSID sources carry `SPDX-License-Identifier: GPL-2.0-or-later` with the same author ("Max A. Vilkki a.k.a. codise"). That licence fits VICE (GPL-2.0-or-later), so a port or a shared library raises no licence problem.

---

## 1. The architecture in one picture

```
render thread (libsidplayfp)                service thread (one, raised priority)          USB
---------------------------                 -------------------------------------          ---
sidemu::writeReg (mutes/filter mask)
 -> WriteTeeEmu::write()  stamps getTime(EVENT_CLOCK_PHI1)
 -> Session::SidSink::onWrite()  cycle - frame0Cycle
 -> SidStreamWriter::write()  ----SPSC ring 16384 x 16 B---->  Scheduler::drainStream()
Renderer::publishSidClock() ----TripleBuffer<SidClock>----->  stream.latestClock()
Session::refill() -> writer.clock(cycle) (Clock records)       gate / release / ClockAdapter /
worker: stream.requestReset()  ----atomic counter-------->     trim / sequences
                                <---atomic generation---- requestBegin()
                                                               SidDevice::submit/flush/abort/poll
                                                               -> HardSidDevice (512 B packages)  -> bulk OUT 0x02
                                                                                                  <- bulk IN 0x81 status
```

Layering rule from DESIGN 5989-6030: `core/sidout` (stream, scheduler, adapter, sequences, plan, service) has no USB and no libsidplayfp type. `SidDevice` is the only way down to the driver. `Scheduler` is pure logic with the time passed in. `SidOutService` is the thread around it.

---

## 2. Constants (exact values, where defined)

| Name | Value | Where | Meaning |
|---|---|---|---|
| `presentationDelayNs` (P) | 30,000,000 | scheduler.h:49 | device runs stream cycle C when the audible clock reads C + P |
| `queueTargetNs` (D) | 100,000,000 | scheduler.h:51 | how far ahead of that the device queue is kept |
| `packageSpanNs` | 15,000,000 | scheduler.h:53 | a package spans at most 15 ms of timeline (=> `spanCycles_` 15,000 at 1 MHz) |
| `schedulerTickNs` | 2,000,000 | scheduler.h:56 | wake while primed or anything is in flight |
| `schedulerHeldTickNs` | 10,000,000 | scheduler.h:57 | wake while held (paused) or ended |
| `schedulerIdleTickNs` | 50,000,000 | scheduler.h:58 | wake with nothing to play |
| `staleClockNs` | 50,000,000 | scheduler.h:60 | no fresh SidClock this long while running: gate shuts (silence) |
| `maxClockExtrapolationNs` | 20,000,000 | scheduler.h:62 | audible clock carried on from its stamp by at most this |
| `resetIntervalNs` | 250,000,000 | scheduler.h:64 | at most one reset per 250 ms |
| `schedulerStallNs` | 500,000,000 | scheduler.h:66 | more than one package and a still cursor this long: wedged |
| `schedulerStuckNs` | 1,000,000,000 | scheduler.h:69 | nothing sent for 1 s while every try is Busy: abort and re-prime (#423) |
| `backlogCapacity` | 65,536 records | scheduler.h:70 | the scheduler's own record ring (power of 2) |
| `primeDelayCycles` | 4 | scheduler.h:73 | throwaway first delay of a primed timeline (`04 EE` on the wire) |
| `restoreLeadCycles` | 16 C64 cycles | scheduler.h:76 | restore's first write after the timeline start |
| `lateWriteCycles` | 1,000 device cycles | scheduler.h:80 | a write this late (or later) counts as late |
| `trimDeadbandCycles` | 500 | scheduler.h:83 | drift errors within ±500 device cycles are left alone |
| `trimSlewPpm` | 2,000 | scheduler.h:84 | trim moves the timeline by at most 2,000 ppm of the time that passed |
| `trimStepMax` | 50,000 | scheduler.cpp:35 | the most one op's delay grows by |
| `trimBudgetMax` | 200.0 cycles | scheduler.cpp:37 | trim allowance doesn't pile up |
| `trimFloor` | `minWriteGap` (6) | scheduler.cpp:33 | trim never cuts a delay below this |
| outbox | 2,048 `DeviceOp` | scheduler.h:335 | ops converted but not yet taken by the device |
| staged | 1,024 `SidRecord` | scheduler.h:317 | drain buffer |
| `minWriteGap` | 6 device cycles | clock_adapter.h:49 | measured on a 4U: 4 and 5 run as 6; from 6 up the unit is exact |
| `minDeviceDelay` | 4 | sid_device.h:59 | shortest delay without a write |
| `defaultDeviceHz` | 1,000,000.0 | clock_adapter.h:50 | |
| `minDeviceHz`/`maxDeviceHz` | 500,000 / 2,000,000 | clock_adapter.h:53-54 | accepted calibrated range |
| `maxOpsPerWrite` | 2 | clock_adapter.h:56 | a frequency write can become hi+lo |
| `maxChips` | 3 | clock_adapter.h:44 | the tune's SIDs (VICE needs up to 8, see §15) |
| `maxSockets` | 4 | device_op.h:20 | |
| `lastWriteRegister` | 0x18 | device_op.h:23 | $19-$1F are never written |
| `sequenceWriteGap` | 8 | sequences.h:37 | spacing inside silence/reset/test sequences |
| `silenceSettleCycles` | 40,000 | sequences.h:41 | the wait inside the silence (ADSR delay-bug bound 32,768 + ~6,000 release) |
| `silenceWritesPerSocket` / `resetWritesPerSocket` | 18 / 15 | sequences.h:42-43 | |
| `streamCapacity` | 16,384 records (262,144 B) | sid_stream.h:140 | render -> service ring |
| `streamMarkerReserve` | 128 | sid_stream.h:142 | writes refused while fewer free |
| `maxMarkerRecords` | 1 + 3*25 = 76 | sid_stream.h:144 | |
| `maxPendingPackages` | 8 | hardsid/protocol.h:168 | the driver's fill cap (unit says busy above 8 of 16) |
| `shapeAMaxWords` | 254 | protocol.h:156 | the driver closes a package at 254 words |
| `transferTimeoutMs` / `pollTimeoutMs` | 250 / 500 | protocol.h:86-87 | |
| `sidOutShutdownBudget` | 1,000 ms | sid_out_service.h:263 | |
| `serviceIdleWaitNs` | 1 s | :265 | the longest a blocked service sleeps |
| `notConnectedRetryNs` | 2 s | :267 | `find()` retry with no hotplug event |
| `reopenBackoffNs` | {250 ms, 1 s, 4 s} | :279 | after a failure, then only on an event |
| `reopenForgiveNs` | 10 s | :281 | open this long resets the backoff |
| `inUseRecheckNs` | 2 s | :285 | |
| `hostStallNs` | 2 s | :289 | a wait this late = host stood still (sleep): silence, close, reopen |
| `wakeGraceNs` | 5 s | :292 | |
| `healthLogIntervalNs` / `troubleLogIntervalNs` | 5 s / 1 s | :293-294 | |
| `closePoll` | 3 ms | sid_out_service.cpp:22 | poll spacing while quiescing |
| `testToneCycles` / `testTonePackageCycles` / `testToneQueueCycles` | 1,000,000 / 15,000 / 60,000 | :220-223 | socket test tone |
| calibration | package 15,000, queue 8 x 15,000, default 180 s, poll 2 ms, storable bound <= 50 ppm, skip first 2 moves | clock_calibration.h | |

---

## 3. How emulated writes are timestamped

1. **The tee** (`write_tee.cpp:141-157`, `WriteTeeEmu::write`): for `addr < 25` it updates a 25-byte shadow and, while the tee is live, calls
   `sink.onWrite(m_chip, eventScheduler->getTime(libsidplayfp::EVENT_CLOCK_PHI1), addr, data)`. `data` has already been masked by `sidemu::writeReg` (voice mutes, filter off). Then the inner (emulating) chip gets `poke()`. The emulation keeps running for the local sound, register reads (OSC3/ENV3 come from the inner chip, `read()` 125-135) and the visuals.
2. **The session sink** (`session.cpp:103-121`): `streamCycle = cycle > frame0Cycle ? cycle - frame0Cycle : 0`. `frame0Cycle = teeCycle(builder)` is taken at the end of `Session::create()` (`session.cpp:270`). The result is an **absolute 64-bit stream cycle within a session**, so a dropped record can never shift the timeline (DESIGN 6111).
3. **The writer** (`SidStreamWriter::write(chip, cycle, reg, value)`) pushes a `SidRecord{cycle, Write, chip, reg, value, arg=epoch}` (16 bytes, `sid_stream.h:85-94`). It is wait-free. It is refused while fewer than 128 slots are free; a refusal counts in `lostRecords()` and sets `syncOwed`, so the render loop sends a `Sync` snapshot next time round.
4. **Clock records** (`writer.clock(cycle)` after each rendered chunk) raise the "rendered up to" bound, which the scheduler uses for filler delays through silent stretches.
5. **Linearity** was measured over 10 minutes: engine cycles stay within 0.54-0.63 frames of frames x cyclesPerFrame (DESIGN 6204-6206). So the audible clock maps frames to cycles linearly.

**Record layout** (sid_stream.h:63-80):

| kind | cycle | chip | reg | value | arg |
|---|---|---|---|---|---|
| Write | of the write | 0-2 | $00-$18 | data | epoch |
| Clock | rendered up to | - | - | - | epoch |
| Begin / Sync | of the snapshot | chips 1-3 | models, 2 bits a chip | - | epoch |
| Snapshot (x25 per chip) | marker's | 0-2 | $00-$18 | data | format.clockMilliHz (chip 0 $01/$02 carry tune tag and subtune) |
| End | the end | - | - | - | epoch |
| Stop | - | - | - | - | epoch |

A marker goes into the ring whole or not at all (26/51/76 records). Epoch 0 means "no Begin yet". `begin()` raises the epoch even when the marker doesn't fit, and stays owed. The service asks for a Begin with `requestBegin()` (generation counter). The worker asks for a reset with `requestReset()` (counter).

---

## 4. The audible clock, P and D ("the timeline runs N ms behind")

### 4.1 What is published
`SidClock { uint32 epoch; bool running; uint64 cycle; int64 hostNs; }` (sid_stream.h:127-135). It goes through a `TripleBuffer`, once per render loop (every 1-10 ms), from `Renderer::publishSidClock()` (renderer.cpp:971-1009):

- `audible = ring.readPosition() - latencyFrames`. This is what the listener hears: the frames the audio device has read, minus what it still holds.
- `cycle = sidCycleOfFrame(segment.session, sessionFrame)` of the located segment of the current lineage. Before the device reaches the lineage, `cycle` waits at the lineage's first frame with `running = false`.
- `running = !paused && !held`. It also needs the ring's flush applied. It stays true through an engine-switch hand-over (`handingOver`, the #310 fix).
- `cycle = max(cycle, sidClockCycle_)`: the clock never steps back.
- `hostNs = hostNowNs()` (steady_clock ns). The scheduler's clock must be the same clock (`SidOutService::Clock`, sid_out_service.h:298-301).

### 4.2 How the scheduler reads it
`audibleNow()` (scheduler.cpp:625-631):
```cpp
age = clamp(nowNs - clock.hostNs, 0, maxClockExtrapolationNs /*20 ms*/);
return clock.cycle + llround(age * c64Hz / 1e9);
```
`presentationCycles_ = llround(c64Hz * 30 ms)` and `queueTargetCycles_ = llround(c64Hz * 100 ms)`. Both are computed per epoch in `startEpoch()` (scheduler.cpp:409-412) from the exact C64 rational.

### 4.3 The release rule (scheduler.cpp:907-952)
```
bound = min(audibleNow() - P + D, rendered_)     // in C64 stream cycles
if endSet_: bound = min(bound, endCycle_)
convert every backlog record with cycle <= bound (outbox room permitting)
if bound > lastCycle_: adapter.fill(bound) -> filler delay (trimmed), lastCycle_ = bound
if endSet_ && bound >= endCycle_: enqueue silence, ending_ = true
```
So the device is fed up to **D - P = 70 ms** past where it should be playing ("audible - P"), but never past what the emulation has rendered. The filler delay keeps the device's timeline running through stretches with no writes, so the device never idles. In flipSID the emulation runs up to 150 ms ahead of the audible clock (the audio ring), so `rendered` is rarely the binding term. **In VICE it always will be (§13.2).**

### 4.4 The timeline ("X") and prime (scheduler.cpp:794-847)
X is the scheduler's own count of device cycles handed to `submit()`. `offset_` converts it to the device's `sentCycles()` and changes after an abort (`resyncPosition`, 1106-1116).

`prime()`:
1. It needs `outboxRoom() >= primeOps` (`1 + 3*(19 + 3*2*2) = 94`, scheduler.cpp:41).
2. `startX = x_ + outboxCycles()`. The new timeline goes behind anything still queued (a silence or a reset).
3. If `startX > estX_` (something is in flight), it does one `device.poll()` + `observeDevice()` for a fresh position.
4. `foldAllSent()`: everything handed over counts as executed into the `tune_` image.
5. `aheadNs = max(startX - estX_, 0) * 1e9 / deviceHz`; `fromNs = max(nowNs_, estNs_)` (the abort-time correction, #310 run 22: without it the unit sat 33 ms late); `primeNs_ = fromNs + aheadNs`.
6. `audibleThen = audibleNow() + (primeNs_ - nowNs_) * c64Hz / 1e9`.
7. `pushOp(delayOp(4))` (the throwaway), then `adapterBaseX_ = startX + 4` and `startCycle_ = audibleThen - P_cycles + 4`. "The device is at adapterBaseX_ when the audible clock reads startCycle_ + P."
8. `adapter_.start(startCycle_)`. Trim state is zeroed, `lastCycle_ = startCycle_ + 16`, and `restore(lastCycle_)` runs.
9. `primed_ = mapValid_ = true`, `chipsReset_ = false`. A pending reset is skipped and counted. `++primes`.

Mapping back: `streamAtX(x) = startCycle_ + (x - adapterBaseX_ - trim_) * c64Hz / deviceHz` (1230-1238). `foldExecuted()` uses it to move records the device has executed from the backlog into `tune_` (1241-1259).

---

## 5. Clock adapter: tempo, pitch and the write gap (clock_adapter.cpp)

### 5.1 Tempo (always corrected)
`configure(clock, deviceHz, pitch)` (33-47):
```cpp
deviceMilliHz_ = llround(deviceHz * 1000);
ratioNum_ = deviceMilliHz_ * c64.denominator;   // PAL den 18, NTSC den 14
ratioDen_ = c64.numerator * 1000;               // PAL 17,734,475; NTSC 14,318,180
```
`advanceTo(c)` (76-92) does `ideal_ += (step*ratioNum_ + remainder_) / ratioDen_`, keeps the remainder, and goes in steps of `2^27` C64 cycles so the product stays inside 64 bits. **No rounding error builds up.** A cycle that goes backwards is counted (`behind_`, `worstBehind_`) and treated as the previous cycle.

| Clock | C64 Hz (exact) | delay factor dev/c64 | freq factor | pitch error if raw |
|---|---|---|---|---|
| PAL | 17,734,475/18 = 985,248.611 | x1.0149723 | x0.9852486 | +25.73 cents (1.5 % sharp) |
| NTSC | 14,318,180/14 = 1,022,727.143 | x0.9777779 | x1.0227271 | -38.91 cents (2.2 % flat) |

(DESIGN 7601-7606.) Tempo is right in both pitch modes.

### 5.2 Pitch (option, default Corrected)
`scaleFrequency(fn)` (66-74): `scaled = (2*fn*ratioDen_ + ratioNum_) / (2*ratioNum_)`, which is `round(fn * c64Hz / deviceHz)`, clamped to 0xFFFF. Raw returns `fn`.
Check values: PAL A4 Fn 7493 -> 7382 (440.00 Hz at 1 MHz; raw = 446.6 Hz). NTSC Fn 64079 -> 0xFFFF (clamps).

`write()` (115-154): registers $00/$01, $07/$08 and $0E/$0F get a per-chip, per-voice 16-bit shadow of the tune's value (`tuneFrequency_`) and of what the chip holds (`chipFrequency_`). The register the tune wrote always goes out. The other byte goes out only if scaling changed it. When both go out, **high first, then low**, a write gap apart (`sendHigh`/`sendLow`, 143-153). Pitch is wrong between the two bytes for ~6 cycles. Not corrected: envelope rates (PAL 1.5 % fast), hard-restart and ADSR-bug timing, test-bit/oscillator digis, up to 1 LSB of rounding (DESIGN 7611-7614).

### 5.3 The write gap and the debt (emit(), 97-113)
```cpp
delay = ideal_ > emitted_ ? ideal_ - emitted_ : 0;
if (sinceWrite_ < minWriteGap) delay = max(delay, minWriteGap - sinceWrite_);
if (delay != 0 && delay < minWriteGap) delay = minWriteGap;   // device would round up anyway: one account
delay = min(delay, UINT32_MAX);
emitted_ += delay; sinceWrite_ = 0;
```
`debt() = emitted_ - ideal_`: what the gap added and later delays haven't given back yet. Later delays come out that much shorter, which repays it. `fill(c)` (156-168) emits a delay-only op up to `c` if at least `minWriteGap` cycles are missing; otherwise the remainder goes into the next op. `sinceWrite_` carries filler time, so a filler counts toward the gap. `start()` zeroes the frequency shadows (what a reset leaves), so **a new timeline always rewrites the frequency registers** (restore does that, §7.2).

### 5.4 Pure helper `writesToOps()` (write_ops.h)
Converts a span of `TuneWrite` into ops plus a final filler to `endCycle`. The scheduler doesn't use it. It suits a stand-alone path such as VICE's low-latency mode (§13.4).

---

## 6. Packaging, flushing and the device's fill rule

- `pump()` (1030-1071) hands outbox ops to `device_.submit()` one at a time. If an op's delay would make the open (unsent) package span more than `spanCycles_` (15 ms), it splits the delay: `room` goes as a `delayOp`, then `flush()`. It doesn't split when the remainder would fall under the floor (`minWriteGap` for a write, 4 for a delay). In that case the package runs a little over. Busy stops the pump; the op stays in the outbox.
- `flushTail()` (1075-1089) sends the open package when not primed, or ending, or `unsent >= spanCycles_`, or when the unit holds less than one span (`sentX() - estX_ < spanCycles_`).
- The driver closes a package at 254 words. It only sends while the unit then holds at most 8 packages by its two cursors (`maxPendingPackages`). The vendor reports busy above 8 of 16. At digi rates this cap binds before D: the 2SID test at 23,000 writes/s ran with a 22-25 ms queue (DESIGN 6611).
- `account()` (1017-1026): `x_ += delay`. For a valid write it updates `chip_[socket][reg]`, sets the `known_` bit, sets `inFlight_[socket] = true` and increments `writesSent`.

---

## 7. Images, restore, abort

### 7.1 Three register images (scheduler.h:324-332)
- `tune_[chip]`: the tune's registers at the device's position (folded from executed records).
- `head_[chip]`: the registers after the last record taken from the stream. A same-format `Sync` is diffed against this (`syncEpoch`, 555-579).
- `chip_[socket]` + `known_[socket]` (bitmask of 25 registers): what each socket's chip last got (silence and reset included). After an abort, sockets with writes in flight get `known_ = 0` (`markUnknown`, 634-642) and are rewritten in full.

### 7.2 Restore, control registers last (852-901)
Per chip on its socket:
1. Each voice: freq HI then LO, always (the adapter restarts with frequency 0).
2. Every other register (not control, not frequency) that `differs` (unknown, or `chip_ != tune_`).
3. Then, for all chips, each voice's control register ($04/$0B/$12) if it differs, so a voice gets its gate after the rest is in place.

Sounding notes restart from their attack: a hardware limit (DESIGN 6219).

### 7.3 Abort (646-687)
`abortQueue()`: `foldExecuted()`; `sendIndex_ = execIndex_` (unexecuted records go back to "waiting"); the outbox is dropped; `primed_ = ending_ = mapValid_ = false`; `trimPending_ = 0`. If nothing is in flight by the reckoning (`x_ <= estX_`), it does **no USB I/O**. Otherwise `++aborts`, `markUnknown()`, `device_.abort()`. A Timeout sets `abortPending_`, and nothing else goes out until `finishAbort()` succeeds on a later tick. On Ok, `resyncPosition(true)` moves `estNs_` forward by `abortTookUs()`: the abort block and its poll take 6-12 ms on a 4U.

`halt()` = `abortQueue()` + `enqueueSilence(Keep, false)`.

---

## 8. Reckoned position, drift measurement and trim

### 8.1 Dead reckoning (1119-1142)
`advanceReckoning(now)`: `estX_ += elapsed_ns * deviceMilliHz_ / 1e12`, with a remainder, in steps of at most 1 s, and never past `sentX()`.

### 8.2 Correction from the status (1147-1181)
Only when `statusSerial()` moved: `reading = position() - offset_`. If `reading > estX_`, it raises `estX_` (the device is at the executing package's start or further). If the reading moved since the previous one, the device was not at `reading` at the previous read, so `estX_ <= reading + (now - previousNs) * deviceHz`, which caps it. It always clamps to `sentX()`. If `stalledUs() * 1000 >= 500 ms`, the unit is lost as wedged. The status is read only when a package is due (67-125 times a second), not every tick (DESIGN 6262-6265). The estimate is good to about one package (15 ms).

### 8.3 The trim (1274-1309)
```
if (!primed_ || ending_ || now < primeNs_) return;
trimBudget_ = min(200, trimBudget_ + elapsedNs*1e-9 * deviceHz * 2000e-6);   // ~2000 cycles/s
streamCycles = audibleNow() - P_cycles - startCycle_;          // where the device *should* be, in C64 cycles since prime
target = adapterBaseX_ + llround(streamCycles * deviceHz / c64Hz) + trim_;
error  = estX_ - target;                 // + : device ahead (writes early)
status.driftCycles = error;
effective = error - trimPending_;
wanted = effective beyond the ±500 deadband (sign kept, deadband subtracted);
step = clamp(wanted, ±(int)trimBudget_); trimPending_ += step; trimBudget_ -= |step|;
```
`trimOp()` (979-996) applies `trimPending_` to the **next ops' delays**: filler and converted writes, not restore or sequences. A positive value adds delay (at most 50,000 per op; a zero-delay write only grows if the result is at least 6). A negative value cuts delay down to the floor of 6. The trim moves the timeline's tail; already-queued ops are not touched. Tested at +560 ppm for 10 virtual minutes (worst error 9 ms) and at -700 ppm. After a #310 restart it settles within 10 ms (DESIGN 6302-6305, 6603-6604).

### 8.4 The measured clock (service, sid_out_service.cpp:1215-1239)
`measure()` anchors on the first `position()` step while Playing. It restarts on any prime, abort or underrun, and keeps the last step. `measuredHz = (end - anchor) / (endNs - anchorNs)`. It is published after at least 1 s and is good to 0.1 % after about 30 s. It goes into the health line ("999718.2 device cycles/s over 42 s").

---

## 9. clockPpm, deviceHz and calibration

- `SchedulerConfig::deviceHz = 1e6 * (1 + ppm/1e6)` (scheduler.h:100-101). The ppm is per entry, typed (±2,000) or measured, and 0 by default. The user's unit measured -46 ppm (run 19), which the trim absorbs anyway (DESIGN 6743, 7588-7597).
- The value feeds both the adapter's delay ratio and pitch scaling, plus the reckoning (`deviceMilliHz_`) and `spanCycles_`.
- A change mid-tune (`configure()`, 81-117): if sockets, deviceHz or pitch differ, the scheduler halts (abort + silence), clears the backlog, and calls `requestBegin()`. The tune restarts as a new epoch where it is heard: notes restart after about 34-40 ms. A change only to "Play on"/defaults that leaves the plan's sockets unchanged does nothing audible.
- **Calibration** (`ClockMeter`/`ClockCalibration`, clock_calibration.h): the unit is opened with **no** socket, so nothing is reset. Packages of one 15,000-cycle delay go out while the unit holds fewer than 8 (120 ms). The status is read every 2 ms. A boundary's time is an interval: after the start of the last read showing the old position, before the end of the read showing the new one. Rate = cycles between an early and a late boundary over the time between interval midpoints. Bound = half of both widths over that time. The pair with the smallest bound is picked from the first 32 and last 32 boundaries. The first 2 moves are skipped. If the unit ran empty, timing restarts. A result is offered only if its bound is at most 50 ppm and figure plus bound stays within ±2,000 ppm. Default run 180 s (about ±20 ppm expected). The OPEN item at DESIGN 6750-6755: the probe's `drift` figure may read fast by its read-asymmetry.

---

## 10. Late writes, underruns, stuck and wedged units, stale clock, overflow

| Event | Detection | Handling | Code |
|---|---|---|---|
| Late write | `adapter.debt() + behind >= 1000` where `behind = max(lastCycle_ - record.cycle, 0)` (record older than the last filler or than the timeline start) | sent with the write gap alone, `++lateWrites` | `convert()` 954-976 |
| Underrun | primed, not ending, `sentX() > primeX_` and `sentX() <= estX_` (by the reckoning), then one `poll()` confirms `queueEmpty()` | `++underruns`, `primed_ = false`, `prime()` again **without** an abort (a new timeline from now; the frequency registers get rewritten) | `checkUnderrun()` 1185-1202 |
| Stuck (#423) | primed and `sentCycles()` unchanged for 1 s while `busy` rose | save `stateText()`, `++stuckRestarts`, `abortQueue()`; prime follows in the same tick | `checkStuck()` 1209-1228 |
| Wedged | `stalledUs() >= 500 ms` (more than one package, still cursor), or 3 timeouts in a row (driver) | `lost(Failed, wedged=true)`; the service shows "not responding: switch the HardSID off and on" | 1178-1180; service 696-724 |
| Stale clock | `now - clock.hostNs > 50 ms` while `running` | gate shuts (`wantPlay()` false) -> `halt()`; restore and prime when fresh clocks return | `wantPlay()` 617-622 |
| Backlog full (65,536) | `appendWrite` | drop, `++backlogOverflows`, `requestBegin()` once (`overflowed_`) | 593-613 |
| Stream ring full | writer | refused, `lostRecords++`, Sync owed | sid_stream.h:246-253 |
| Records of another epoch, malformed or stray Snapshots | `processRecord`/`processStaged` | `++droppedRecords` | 277-374 |
| Late writes at resume | the unit runs P behind the audio, so a pause cuts about 30 ms of tune that comes back at resume older than the new timeline | go out with the gap alone, counted late (4-13 on Commando, 728 on a 23 kHz digi). OPEN: merge them into the restore image instead | DESIGN 6615-6621 |

`wantPlay()` in full: `deviceUp_ && !abortPending_ && live_ && !needBegin_ && !stopped_ && !ended_ && plan_.plays() && clock_.epoch == epoch_ && clock_.running && now - clock_.hostNs <= 50 ms`. **This one gate replaces separate cases for pause, holds, stop and a lost audio device** (DESIGN 6234-6236).

---

## 11. Transport operations (DESIGN 6570-6640, measured on the unit, speaker off)

| Operation | What happens | Measured |
|---|---|---|
| Pause | `running` false -> abort + silence (`$18` kept) | held 7-17 ms after the command |
| Resume | restore (control last), resend what the abort took back, prime | playing after 13-34 ms |
| Seek | the hold shuts the gate, `Stop` ends the epoch, the fast-forward isn't live (nothing of it is sent), then `Begin` + snapshot at the target; **no reset** | idle after 10-12 ms; then emulation time plus 60-130 ms |
| Stop / subtune / load | silence at the hold; the worker's `requestReset()` -> one reset while loading (rate-limited 250 ms, skipped if the chips are already reset and untouched, `chipsReset_`); `Begin` at cycle 0; start when `running` returns | playing 154-162 ms after the command |
| Song end | `End(cycle)`: records after it are kept but not released; silence queued right behind the end; `Ending -> Ended`. A later `Sync` revokes it (abort, the next prime restores) | |
| Engine switch, same format | `Sync`: only registers that differ from `head_` are appended as writes at the snapshot cycle. No abort | |
| Format change (model or clock) | `Sync` handled like a `Begin`: abort, silence, plan again, restore from the snapshot, no reset | 34-40 ms gap |
| Device (re)open | `deviceOpened()` drains the ring (the run-22 double-start fix), `requestBegin()`, assumes every set socket reset with `$18=0` | |
| Quit | `quiesce()`: abort, silence **every** socket with `$18 = 0`, wait for the queue, close | 45-63 ms |

Two-phase start (DESIGN 6245-6260): the reset runs while the worker loads, behind the hold's silence. The start runs when `running` goes true: about 41 ms after a sounding tune, under 1 ms after a stop or pause.

---

## 12. Silence, reset and mute sequences (sequences.cpp)

All writes are 8 device cycles apart, the first included (`Writer`, 57-73). The sequences bypass the clock adapter: no pitch correction, device cycles as given. Registers above $18 are never written. `$18` is only touched with `VolumeRegister::Zero` (open and quit).

**Silence** (`appendSilence`, 75-105), for every listed socket at once:
1. Per socket, per voice v (base 0/7/14): `AD(v)=0`, `SR(v)=0`, `CTRL(v) = lastControl & ~0x01` (gate off only, so the envelope releases at the fastest rate instead of clicking).
2. One wait of 40,000 cycles before the next write.
3. Per socket, per voice: `FREQLO=0`, `FREQHI=0`, `CTRL=0` (stops the 6581 waveform leak at envelope 0); then `$18=0` if Zero.
Total: 18 writes a socket (+1), about 40.6 ms on four sockets. `SocketState.control` comes from `chip_` (`socketStateFromImage`, 133-149). It is 0 if unknown, so the waveform stops at once.

**Reset** (`resetSequence`): the silence for sockets not yet `silent`, then per socket: `CTRL(v)=0x08` (test bit) for all 3 voices; `PWLO/PWHI=0` x3; `$15,$16,$17 = 0`; (`$18=0` if Zero); `CTRL(v)=0` x3. 15 writes (+1). The test bit is held by the 9 writes in between (72+ cycles). A locked noise LFSR is deliberately not restored (it would take 58,000 cycles on a 6581, 9.8 s on an 8580).

**Mute unplayed sockets** (`muteUnplayedSockets`, scheduler.cpp:537-550): at every epoch start, a socket with a chip set that the plan doesn't use and whose `$18` isn't known to be 0 gets `writeOp(8, socket, 0x18, 0)` behind the halt's silence. This stops its idle noise leaking into the mix. A volume step clicks once per move on a 6581; the playing socket is never touched this way.

**Test tone** (`testToneSequence`, 169-185): `$18=0x0F`, freq 7382 (A4 at 1 MHz), PW `$0800`, AD 0, SR `$F0`, CTRL `$21`. The service holds it for 1,000,000 cycles in 15,000-cycle packages with at most 60,000 queued, then silence with `$18=0`.

**UPlay/Uno** (`SidDevice::liveSockets()`/`connectOps()`, sid_device.h:68-80; scheduler 510-531): a unit that sounds one socket at a time gets relay/power control ops (about 250 ms) before the planned socket plays. Built blind and untested.

---

## 13. Service thread structure and wake cadence

### 13.1 flipSID as built (sid_out_service.cpp)
- **One thread** owns the provider (USB host), the `SidDevice` and the `Scheduler`. On macOS the IOKit host is bound to this thread's run loop, so `provider.start()` runs on the thread.
- `run()` (248-390): it raises priority first (`TimeCriticalThread({periodUs=2000, computationUs=500})`) and logs it. Then it loops:
  1. Under the mutex: take quit/suspend/config/test/list requests.
  2. `applySuspend`, `applyConfig`, unit list, tests (tone, calibrate, status run between ticks; while one runs nothing else plays).
  3. A tune start (the reset counter moved) while InUse or Failed is a reason to retry the open.
  4. If configured and not open: `tryOpen()` on an arrival, a tune start, the backoff expiring, or the in-use recheck.
  5. If open: `tickDevice(now)` = `scheduler.tick()`; NoDevice -> `deviceLost()`; state = Playing if Starting/Playing/Ending, else Ready; `measure()`; `logHealth()`.
  6. `publish()` (status copy under the mutex).
  7. `waitNs = scheduler.nextWakeNs() - now` (2/10/50 ms), else the retry time, clamped to `[0, 1 s]`. `priority.setMmcss(state == Playing)`. `events = provider.wait(waitNs)` (the hotplug wait doubles as the sleep). `lateNs = now - before - waitNs` feeds `worstWakeLateNs_`; at 2 s or more, `hostStalled()` silences, closes and reopens (a sleep without a notice).
- `nextWakeNs()` (`updateStatus`, 1383-1388): `active = primed || outbox || abortPending || resetPending || staged || queued > 0` -> +2 ms; Held/Ended -> +10 ms (keeps a resume inside P); else +50 ms. **The stream has no wake-up**, so a pause is noticed by polling.
- `closeDevice(deadline)` (727-769): loop `quiesce()` until Ok, sleeping 3 ms; then `poll()` every 3 ms until `queueEmpty()`; close. It logs "closed ..., every socket silent with $18 = 0 (N ms)", or a WARN "WITHOUT a confirmed silence ... hardsid_probe silence, or the unit's power switch".
- Failures and backoff (DESIGN 6385-6394): Gone -> NotConnected, retry every 2 s or on an arrival; Failed -> reopen at 250 ms, 1 s, 4 s, then only on an event; InUse -> owner text and a 2 s recheck where the OS names the owner (macOS `UsbExclusiveOwner`).
- `suspend()`/`resume()` for system sleep: silence, close, hold off, reopen on wake with a 5 s grace.

### 13.2 USB-side timing details the port must keep
- **macOS** (`transport_iokit.cpp:688-717`): the 2 ms wait is ended by a `CFRunLoopTimer` in the thread's own run-loop mode (`onTick` -> `CFRunLoopStop`), **not** by `CFRunLoopRunInMode`'s timeout. That timeout is a libdispatch timer whose handler runs on a time-sharing worker, and under load it woke the thread 170-270 ms late and ran the 4U's queue dry (#463, DESIGN §2.1 rows at 242-246: worst wake fell to 1.1-1.4 ms).
- **Windows** (`windows_usb.cpp:272-288`): `timeBeginPeriod(1)` while a unit is open (counted begin/end), plus `SetProcessInformation(ProcessPowerThrottling, IGNORE_TIMER_RESOLUTION)` so Windows 11 keeps 1 ms with the window minimized. Without it, every 2 ms wait rounds to 15.6 ms (#361).
- **Windows libusb completion thread** (#448; `windows_usb.h:41-50`, `transport_libusb.cpp:355-378`): libusb 1.0.30 completes every transfer on its own IOCP thread at normal priority. Before `libusb_init_context()` the code snapshots the process's thread ids. Afterwards it raises new threads that wait on an I/O completion port and don't start in ntdll to `THREAD_PRIORITY_TIME_CRITICAL`, waiting up to 200 ms for the thread to appear. It logs "libusb's completion thread at TIME_CRITICAL". This was **the** fix under load (24 spinners at High class: 13-18 % slow and thousands of busy before, clean after; MMCSS made no measurable difference, DESIGN §2.1 ~line 323-335).
- **Linux**: no counterpart is needed. A synchronous transfer is reaped by the waiting thread (`linux_usbfs.c reap_for_handle`). `libusb_event` only watches netlink for hotplug.

---

## 14. Thread priorities (thread_priority.cpp)

| OS | Service thread | Notes |
|---|---|---|
| macOS | `pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE)` first (the fallback), then `THREAD_TIME_CONSTRAINT_POLICY` with period 2,000 µs, computation 500 µs, constraint = period, preemptible, converted with `mach_timebase_info` (161-174, 232-252). **For the thread's life**: once a thread has had the policy it can't take a QoS again (EPERM). No privileges needed. Log text: "time-constraint 2/0.5 ms" or "... (time-constraint refused, error N)". | The kernel demotes a thread that overruns its computation budget, so the budget must cover the worst tick |
| Windows | `SetThreadPriority(THREAD_PRIORITY_HIGHEST)` for life; MMCSS `AvSetMmThreadCharacteristicsW(L"Pro Audio")` **only while Playing** (`setMmcss(state == Playing)` before every wait), reverted with `AvRevertMmThreadCharacteristics`. After one refusal it never retries (293-319). Needs `avrt` linked. Plus `timeBeginPeriod(1)` and the libusb completion-thread raise (§13.2) | MMCSS has system-wide effects (NetworkThrottlingIndex, timer resolution), hence playing-only |
| Linux | `SCHED_FIFO \| SCHED_RESET_ON_FORK` at priority 10, only if `RLIMIT_RTPRIO` is unlimited or at least 11 (`realtimeAllowed()`, 54-61, so miniaudio's callback can have 11 above it). Otherwise lower the nice via `setpriority(PRIO_PROCESS, gettid)` to `max(20 - RLIMIT_NICE, -11)`. Otherwise default. Log: "SCHED_FIFO 10", "nice -11 (no RLIMIT_RTPRIO)", "default priority, nice N (...)" | rtkit (D-Bus) not done (#458). No `RLIMIT_RTTIME` guard |

Rationale (DESIGN §2.1): a busy machine can keep a normal-priority thread off the CPU longer than the unit's 100 ms queue lasts. On Linux, 48 busy loops at nice -11 starved the default-priority threads (gaps up to 392 ms, stale clock); with SCHED_FIFO 10/11 the result was clean (DESIGN 418-426). flipSID also raises its **producer** (render thread, and miniaudio's null-device thread that acts as the HardSID's clock when local audio is off) for the same reason. **In VICE the producer is VICE's emulation thread, whose priority this layer doesn't own** (risk R3).

---

## 15. Health stats and log lines (sid_out_service.cpp:1255-1345)

`SchedulerStatus` fields (scheduler.h:136-175): state, deviceResult, wedged, staleClock, running, epoch, format, plan, writesSent, lateWrites, underruns, droppedRecords, backlogOverflows, aborts, silences, resets, switches, resetsSkipped, primes, busy, stuckRestarts, timeouts, backlog, unsentOps, queuedCycles, driftCycles, trimCycles, clockAgeNs, latencyNs. The service adds lostRecords, opens, losses, measuredHz and measuredSeconds.

Log lines (exact formats):
- New epoch: `sid out: tune %u: %.3f Hz, SID 1 (6581) on socket 1, SID 2 (8580) on socket 2 (other model)`, plus a WARN for mismatches or drops.
- State change: `sid out: scheduler %s -> %s%s` (`" (stale clock)"`).
- Stuck: `sid out: the unit took nothing for 1000 ms while the tune played, so it was aborted and started again (%llu so far); the unit: <stateText>`.
- Trouble, at most once per second when a counter moved: `sid out: since the last such line: late writes +%llu (%llu), underruns +%llu (%llu), backlog overflows +%llu, timeouts +%llu, stream records lost +%llu; since the last playing line, worst wake %.1f ms late, clock %.1f ms old`.
- Every 5 s while Playing: `sid out: playing: %.1f device cycles/s over %.0f s; queue %.0f ms, drift %lld cycles, trim %lld; writes %llu, late %llu, underruns %llu, busy %llu, timeouts %llu, aborts %llu, dropped %llu, lost %llu; worst wake %.1f ms late, clock %.1f ms old`. Queue ms = `queuedCycles * 1000 / deviceHz`.
- Priority at thread start: `sid out: service thread at %s while playing`.

The UI shows these figures in the Debug window (formerly the health line). The dropout warning (`DropoutWatch`): 3 underruns within 30 s -> "HardSID keeps running dry" (DESIGN 7809-7830).

---

## 16. Mapping to VICE: emulation is the producer

### 16.1 What changes in principle
| flipSID | VICE |
|---|---|
| Writes come from libsidplayfp on the render thread, which runs **up to 150 ms ahead** of the audible clock (audio ring) | Writes come from the CPU emulation (`sid_store_func` -> engine store, sid.c:1318-1322) on the VICE thread. VICE syncs to host time **every 2 ms of emulated time** (`vsync_do_end_of_line`, `microseconds_between_sync = 2000`, vsync.c:498), or is paced by the sound device's buffer (`sound_flush()` return, vsync.c:523). So the emulation is only about 2 ms (tick sync) to one sound buffer (20-30 ms default `SOUND_SAMPLE_BUFFER_SIZE`, sound.h:107-111) ahead of real time |
| "Audible clock" = sound card read position, with a host stamp | There is no audible SID stream. The reference is **the emulated clock against host time** (`maincpu_clk` sampled with a monotonic ns timestamp) |
| Release bound `min(audible - P + D, rendered)`; `rendered` rarely binds | `rendered` = the emulation's current clock **always binds**. The device queue can never be deeper than the latency L (minus one emulation slice). **D and P collapse into one number: the latency resource** |
| Tune-level events (load, subtune, seek, song end) | Machine-level events: reset, snapshot load, pause, warp, speed change, engine/model change, SID count or address change |
| Up to 3 SIDs, plan by model, defaults, per-tune choices, several units | Up to 8 VICE SIDs (`SID_ENGINE_HARDSID_NUM_SIDS`); user maps each VICE SID to a socket or none. No auto plan needed (it could be the default when no mapping is set) |
| PAL/NTSC exact rationals (985,248.611 / 1,022,727.143) | VICE emulates at **integer** `cycles_per_sec` (PAL 985248, NTSC/NTSC-old 1022730, PAL-N/Drean 1023440; c64.h:35-54, c128.h:32-38), passed in through `sid_set_machine_parameter(clock_rate)` (sid.c:1431-1443). The adapter must take any rational or integer Hz, not snap to PAL/NTSC (flipSID's `startEpoch()` snaps, scheduler.cpp:403-410) |

### 16.2 The reference clock in VICE (the core new piece)
In timeline mode the device should execute VICE cycle C at `T(C) + L`, where `T(C)` is the host time at which the emulation reached C *on its ideal real-time track*.

Proposal:
1. The engine stamps every write with `cycle = maincpu_clk - base_clk` (the epoch's base, so cycles start near 0 per epoch, as flipSID's frame0 subtraction does).
2. The engine publishes `(cycle_now, host_ns_now, running)` from a VICE alarm every about 1 ms of emulated time (about 985 cycles, on `maincpu_alarm_context`, self-contained in `sid/hardsidusb.c`). It also emits a `Clock(cycle_now)` record there ("rendered up to"). An alternative is a hook at the end of `vsync_do_end_of_line()` after its sleep, which is the best-aligned point but touches vsync.c.
3. The emulation runs each 2 ms slice in a burst and then sleeps, so a sample taken mid-burst has the emulation *ahead* of its ideal track by up to one slice (more under sound-buffer pacing). The library should **smooth**: keep `offset_k = cycle_k / hz - t_k`, take the **lower envelope** over a sliding window (about 200-500 ms; the samples taken right after a sleep are on the ideal track), and follow it slew-limited. flipSID's deadband (±500 cycles) and 2,000 ppm slew already filter a ±2 ms jitter well (budget about 4 cycles per 2 ms tick), so a simple windowed minimum is enough. This is the "audibleNow()" replacement.
4. Extrapolation clamp (20 ms) and stale-clock (50 ms) carry over. The stale threshold should be `max(50 ms, L)`, because a stalled emulation is noticed within the latency anyway.
5. Release bound in VICE: `min(ref(now) - L + Dmax, rendered)` with Dmax about 150 ms only as a cap; in practice `rendered` binds. The scheduler code needs no change if VICE's `ref` is passed as "audible" with P = L and D = Dmax. **Queue depth ≈ L - slice.**
6. **Rate**: at 100 % speed with tick sync, emulated cycles per host second = `cycles_per_sec` exactly. With sound sync, the sound card's crystal adds about ±100 ppm, well inside the 2,000 ppm trim. **Custom speed (Speed resource ≠ 100, or a slow host)** is outside the trim. Recommendation: shut the gate (silence) when the emulation is not at a "sensible" speed, mirroring `sound_not_sensible_speed_to_play()` (sound.c:1713), and resync with a snapshot when it returns. Alternatively, scale the adapter's delay ratio by the measured speed (tempo follows, pitch stays) as an option later.

### 16.3 VICE events -> flipSID markers
| VICE event | Hook (VICE source) | Marker / action |
|---|---|---|
| Engine opened, device (re)opened, mapping changed | engine `open` / resource setters | `Begin{format, snapshot from the engine's shadow regs}` (VICE already keeps `sidbuf[0x20*HS_MAXSID]`, hardsid.c:69,111-120). Library `requestBegin()` -> engine polls `begin_owed()` in the alarm and answers with a Begin |
| Machine reset | engine `reset(psid, cpu_clk)` (sid.c `sid_reset`) | `request_reset()` + `Begin` with zeroed registers at the current clk |
| Snapshot load | engine `state_write` | `Stop`, then `Begin` + snapshot at the new `maincpu_clk` (clk may jump) |
| Pause | `pause_loop()` calls `sound_suspend()` every pause iteration (arch/gtk3/ui.c:2662-2683) | publish `running=false` -> gate shuts -> abort + silence; on unpause, running -> restore + prime (registers written back, control last) |
| Warp on/off | `sound_set_warp_mode()` -> `sound_suspend()`/`sound_resume()` (sound.c:1857-1866) | warp on: `running=false`, the engine **stops streaming writes** (only updates its shadow), sends `Stop`. Warp off: `Begin` + snapshot at the current clk (same as flipSID's seek: "nothing of the fast-forward is sent") |
| Stop/quit/engine switch away | engine `close` | service `quiesce()`/shutdown: abort, silence all sockets with `$18=0`, wait at most 1 s, close |
| Monitor entry, modal stalls | (no hook) | stale clock -> silence; resume via restore |

Pause and warp hooks: `sound_suspend()` returns early when `!snddata.playdev` (sound off), so any hook must sit **before** that return, or live in sid.c or a vsync callback. The stale-clock rule is a no-VICE-change fallback for pause: it adds about 50 ms delay, and the unit still goes silent.

### 16.4 Low-latency "legacy-like" mode (like hs-win32-dll.c)
The legacy DLL path (hs-win32-dll.c:270-308): `elapsed = (maincpu_clk - lastaccess_clk) & 0xffff`. If elapsed is above 1000 (`HARDSID_FLUSH_CYCLES`), it flushes and sets elapsed = 0. It sends `HardSID_Write(dev, elapsed, reg, val)`, splitting into 0xFFFF delays, then flushes when needed. A 50 ms idle `SetTimer` callback (`HARDSID_FLUSH_MS`, 166-175) does a soft flush. Timing inside a burst is cycle-exact; between bursts it is set by host arrival. Note the DLL sends **C64 cycles as 1 MHz cycles**: tempo within a burst is 1.5 % fast on PAL, and pitch is never corrected.

Proposed library mode `HSUSB_TIMING_LOWLATENCY`:
- Per write in the service thread: `delta = cycle - lastWriteCycle`. If no previous write or `delta > gapCycles` (resource, default 1000), start a new burst: flush the open package, then send `delayOp(4)` (the throwaway, since after idle the first delay may not count; the same fact as `primeDelayCycles`), then the write with delay 0. Otherwise the write gets the adapter-converted delay (so tempo/pitch correction and the 6-cycle gap still apply; `writesToOps()` fits here).
- Flush the open package as soon as the **emulated** clock (`Clock` records or published clock) passes `lastWriteCycle + gapCycles`. Don't wait for the next write (the DLL waits up to a frame) or for 50 ms idle. Also flush at 254 words. This gives latency of about one emulation slice (2 ms) + service wake + one USB frame.
- No drift trim, no restore needed while running. Pause/warp still silence, and resume writes back registers.
- Underruns are the normal state here (the device idles between bursts). Don't count or warn about them.
- Risk: a long continuous burst (digi, gaps always under 1000 cycles) is played at the device's pace while produced at the emulation's pace. A slower emulation makes the device run dry mid-burst (jitter). A faster one grows the queue until the 8-package cap -> busy -> backlog. The DLL had the same weakness. A safeguard is to force a resync when the queue exceeds, say, 20 ms.

### 16.5 Service thread in VICE
- The library owns one pthread (VICE already links pthreads on all ports; `main.c` uses `pthread_create`). It needs the same 2/10/50 ms cadence, the provider wait as the sleep, the 1 s shutdown budget and the reopen/backoff logic.
- In low-latency mode the producer should be able to **wake** the service (a semaphore or condvar signal at most once per alarm/slice, not per write) so a burst goes out without waiting for the 2 ms tick. libusb: `libusb_interrupt_event_handler`. IOKit: `CFRunLoopStop`/`CFRunLoopWakeUp` on the service thread's loop.
- Priorities: port `TimeCriticalThread` as C (`hsusb_thread_raise(period_us=2000, comp_us=500)`, `hsusb_thread_mmcss(bool)`), plus `timeBeginPeriod(1)` and the Windows libusb completion-thread raise. On mingw this needs `-lavrt -lwinmm`, and toolhelp/NtQueryInformationThread for the start-address test.
- Status to the UI: a mutex-protected copy (as `publish()`), polled by GTK3/SDL UI timers. Log through a callback that VICE maps to `log_message(hardsidusb_log, ...)`. The service thread may log; the producer (VICE thread inside a store) must not block.

### 16.6 Split: reusable C library vs VICE engine

**`src/lib/libhardsidusb` (no VICE headers):**
1. `protocol` + `transport_libusb.c` / `transport_iokit.c` + `device.c` (the `SidDevice` contract as a vtable struct: `open(mask)`, `close`, `ready`, `submit(ops,n,&accepted)`, `flush`, `abort`, `abort_took_us`, `poll`, `position`, `sent_cycles`, `status_serial`, `queue_empty`, `stalled_us`, `socket_count`, `live_sockets`, `connect_ops`, `state_text`). Covered by another report.
2. Pure timing core, fully unit-testable with a simulated device (port `tests/sidout_sim_device.h` and `sidout_scheduler_test.cpp`, 1,806 lines):
   - `hsusb_adapter_*` (ClockAdapter, generalised to any `num/den` C64 clock plus the calibrated device mHz).
   - `hsusb_seq_silence/reset/test_tone`.
   - `hsusb_sched_*` (Scheduler) with these changes: chip->socket map passed in config instead of `makePlan()` (drop TuneChoice, defaults, units, `elsewhere`); `maxChips` up to 8 (sockets 4); reference-clock input from the smoother; low-latency mode as a second release strategy; keep the gate, images, restore, abort, prime, trim, underrun/stuck/wedge, quiesce and status.
   - `hsusb_clock_meter` + calibration (for a "Measure" button; optional in v1).
   - `hsusb_refclock_*` (new: the windowed lower-envelope smoother of (cycle, ns) pairs).
3. Stream: SPSC ring of 16-byte records (16,384), latest-clock via seqlock or triple buffer, counters (begin generation, reset requests, lost). Producer API is wait-free. Needs C11 `<stdatomic.h>` or `__atomic` builtins (see R6).
4. Service: the thread, provider (find, open, backoff, hotplug wait), quiesce/close, suspend/resume, health log, priority, Windows timer.
5. Public API sketch:
```c
typedef struct hsusb_service hsusb_service_t;
typedef enum { HSUSB_TIMING_TIMELINE, HSUSB_TIMING_LOWLATENCY } hsusb_timing_t;
typedef enum { HSUSB_PITCH_CORRECTED, HSUSB_PITCH_RAW } hsusb_pitch_t;
typedef struct {
    int      active;
    char     port[32];                 /* "" = first unit found */
    uint8_t  socket_chip[4];           /* 0 none, 1 6581, 2 8580 */
    uint8_t  sid_socket[8];            /* VICE SID n -> 0-3, 0xFF none */
    uint64_t c64_hz_num, c64_hz_den;   /* e.g. 985248/1 */
    int32_t  clock_ppm;                /* +-2000 */
    hsusb_pitch_t  pitch;
    hsusb_timing_t timing;
    uint32_t latency_ms;               /* timeline mode: L */
    uint32_t gap_cycles;               /* low-latency mode: 1000 */
} hsusb_config_t;

int  hsusb_service_create(hsusb_service_t **out, void (*log)(void *, int level, const char *), void *user);
void hsusb_service_set_config(hsusb_service_t *, const hsusb_config_t *);
void hsusb_service_status(hsusb_service_t *, hsusb_status_t *out);
void hsusb_service_shutdown(hsusb_service_t *, unsigned budget_ms);   /* abort, silence $18=0, close */

/* producer side, VICE thread, wait-free */
int64_t hsusb_now_ns(void);
int  hsusb_write(hsusb_service_t *, unsigned sid, uint64_t cycle, uint8_t reg, uint8_t val);
int  hsusb_begin(hsusb_service_t *, uint64_t cycle, unsigned sids, const uint8_t regs[][25]);
int  hsusb_sync (hsusb_service_t *, uint64_t cycle, unsigned sids, const uint8_t regs[][25]);
int  hsusb_stop (hsusb_service_t *);
void hsusb_clock(hsusb_service_t *, uint64_t cycle, int running, int64_t host_ns);
int  hsusb_begin_owed(hsusb_service_t *);
int  hsusb_sync_owed(hsusb_service_t *);
void hsusb_request_reset(hsusb_service_t *);
```

**`src/sid/hardsidusb.c` (VICE engine):** the resources and cmdline (`HardSIDUSB*`: enable, port, socket chips, SID->socket map, pitch, timing mode, latency, gap, clock ppm); `sid_engine` hooks (open, close, store, read, reset, state read/write) wired in sid.c beside `SID_ENGINE_HARDSID`. Its jobs:
- stamp `maincpu_clk - base`;
- keep the shadow registers (read of $00-$18 from the shadow; OSC3/ENV3 can't be read back from the HardSID, which is a known limitation shared with the old driver);
- run the 1 ms clock alarm (publish, Clock record, answer begin/sync owed);
- detect pause/warp/speed through the hooks;
- keep `base_clk` and epoch on reset or snapshot;
- translate status to the UI and the log.
GTK3/SDL2 UI and vice.texi are covered by another report.

### 16.7 Share the library with flipSID?
It is feasible and licence-clean (same author, GPL-2.0-or-later). flipSID's `Scheduler` is tied to its player model: tune/subtune `TuneChoice`, `SocketDefaults`, units, `End` semantics, and a stream with tune tags. A shared C core would hold protocol + transport + device + adapter + sequences + scheduler core + calibration. flipSID would keep its plan and stream glue in C++ around it and re-run its 9,218 lines of sidout/hardsid tests against the C core. Recommendation: write libhardsidusb as a C library whose API flipSID *could* adopt (keep the pure core free of VICE types), and port tests from flipSID. Deciding whether flipSID actually switches is a separate, later choice.

---

## 17. Open risks and questions

- **R1: Latency vs robustness in timeline mode.** In VICE the queue depth is about L, not flipSID's 100 ms, so any host stall over L in the emulation or service thread underruns. flipSID needed 100 ms plus priority raises plus the #463/#448 fixes to be clean under load. A default L is needed (suggest 50 ms, range about 20-500 ms). Ask the user.
- **R2: The reference clock's jitter in VICE.** 2 ms slices under tick sync, up to a sound fragment under sound sync, and VICE's "sync to host refresh" modes (if present) may run at a non-nominal rate. The smoother (lower envelope) is new code with no flipSID precedent; it needs a simulated test. Also decide whether to align with VICE's audio (emulation minus the sound buffer) or with the emulation/video. The proposal aligns with emulation time plus L.
- **R3: Producer priority.** flipSID raises its producer threads. VICE's emulation thread runs at normal priority, and a starved VICE thread gives stale clocks -> silence and note restarts. Out of scope for the library; maybe document it.
- **R4: Speed ≠ 100 % and warp.** Proposed: gate shut + snapshot resync. Alternatively follow the speed by scaling the delays. Ask the user.
- **R5: x128 2 MHz/fast mode and the Z80.** Confirm that `maincpu_clk` counts SID-clock (1 MHz-ish) cycles in every x128 mode before stamping with it. Unverified.
- **R6: "C99" vs atomics and threads.** The SPSC ring needs C11 atomics or GCC/clang `__atomic` builtins. configure.ac has `-std=c99` commented out (line 215), so gnu11 or later is the effective default, but this has to be decided. The IOKit transport is plain C (CoreFoundation/IOKit APIs), which is fine.
- **R7: Clock rationals.** VICE's integer Hz differ from the exact PAL value by 0.62 ppm. Use VICE's own `cycles_per_sec`, because VICE paces by it. The adapter's PAL/NTSC snap must go, and PAL-N/Drean (1,023,440) must work.
- **R8: More than 4 VICE SIDs** map onto 4 sockets. The extras are dropped with a warning. A UPlay can sound only 1 at a time (relay, untested).
- **R9: Low-latency mode in continuous bursts** (digis) can drift or underrun mid-burst (§16.4). It needs a queue cap and resync rule.
- **R10: Late writes at resume** (flipSID OPEN, about 30 ms of tune at P). In VICE the same happens with about L ms. Possible fix: merge them into the restore image.
- **R11: Not heard yet in flipSID.** Many paths (pause click, resume sound, model-switch gap, trim constants #316, UPlay/Uno, Release-build timing) were verified only by logs or a simulated unit (DESIGN 6662-6667). The VICE port inherits these unknowns.
- **R12: The Windows libusb completion-thread raise** relies on thread enumeration heuristics (an IOCP wait, not starting in ntdll). That is fragile across libusb versions, and VICE may bundle a different libusb (1.0.30 assumed). The alternative is direct WinUSB (#449, not built).
- **R13: Pause detection without touching VICE core** relies on the 50 ms stale clock. That makes pause about 50 ms slower to silence and puts a 10 ms held tick in the service. A hook in sound_suspend/resume or sid.c is cleaner but touches core files. Ask the user whether core hooks are acceptable.
