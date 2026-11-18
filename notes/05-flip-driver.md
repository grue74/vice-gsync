# 05: Porting spec for flipSID's HardSID USB driver to C99 (`vice/src/lib/libhardsidusb`)

Sources read in full (flipSID HEAD `9d070d7`, 2026-11-17; licence GPL-2.0-or-later, same as VICE):

| File | Lines | Role |
|---|---|---|
| `src/hardsid/CMakeLists.txt` | 48 | Build: which transport per platform, link libs |
| `src/hardsid/include/flipsid/hardsid/protocol.h` | 376 | Constants, `Model`, `PackageEncoder`, `Status`, fill rule |
| `src/hardsid/protocol.cpp` | 377 | Encoder, blocks, status parse, power/relay sequences |
| `src/hardsid/include/flipsid/hardsid/transport.h` | 197 | The seam: `UsbTransport`, `UsbHost`, `UsbDeviceInfo` |
| `src/hardsid/transport.cpp` | 91 | Names, `location()`, `exclusiveOwnerText()` |
| `src/hardsid/transport_iokit.cpp` | 807 | macOS: IOUSBLib directly, no libusb |
| `src/hardsid/transport_libusb.cpp` | 381 | Linux/Windows: libusb 1.0.30, sync transfers |
| `src/hardsid/include/flipsid/hardsid/windows_usb.h` + `windows_usb.cpp` | 63 + 401 | CfgMgr32 unusable-unit detection, 1 ms timer, libusb IOCP thread priority |
| `src/hardsid/include/flipsid/hardsid/device.h` + `device.cpp` | 337 + 776 | `HardSidDevice`: open sequence, fill rule, reckoning, failures |
| `src/hardsid/include/flipsid/hardsid/provider.h` + `provider.cpp` | 32 + 322 | Unit discovery / hotplug wait for flipSID's service (mostly not needed in VICE) |
| `src/hardsid/include/flipsid/hardsid/sid_device.h` + `sid_device.cpp` | 63 + 51 | Adapter to flipSID's `SidDevice` (connectOps, close → powerOff) |
| `src/core/sidout/include/flipsid/sidout/device_op.h` | 74 | `DeviceOp` (delay + write) |
| `src/core/sidout/include/flipsid/sidout/sequences.h` + `sequences.cpp` | 126 + 187 | Silence / reset / test-tone register sequences |
| `docs/hardsid-usb.md` (protocol inventory, status, driver behaviour, panic) | 915 | Measured facts |
| `docs/DESIGN.md` §7.3 ("Protocol as we will implement it", "USB transport and per-platform setup", "UPlay and Uno as built") | | Rationale |
| `docs/hardsid-bringup-log.md` (runs 0-3, panic research, run 23) | 690 | Evidence |

Notation: `P:123` = `protocol.h` line 123, `Pc:` = `protocol.cpp`, `T:` = `transport.h`, `Tc:` = `transport.cpp`, `IK:` = `transport_iokit.cpp`, `LU:` = `transport_libusb.cpp`, `W:`/`Wc:` = `windows_usb.h/.cpp`, `D:`/`Dc:` = `device.h/.cpp`, `S:`/`Sc:` = `sequences.h/.cpp` (all under `/Users/nimda/projects/flipsid/src/...`).

---

## 0. Layering and what to port

```
flipSID                          libhardsidusb (proposed C99)
-------------------------------  ---------------------------------------------
sidout::DeviceOp (device_op.h)   hsusb_op_t
hardsid::protocol (no I/O)       hsusb_protocol.c/.h   (pure, unit-testable)
sidout::sequences                hsusb_sequences.c/.h  (pure)
hardsid::UsbTransport/UsbHost    hsusb_transport.h     (C vtable struct)
  transport_iokit.cpp            hsusb_transport_iokit.c   (__APPLE__)
  transport_libusb.cpp           hsusb_transport_libusb.c  (!__APPLE__)
  windows_usb.cpp                hsusb_windows.c           (_WIN32)
hardsid::HardSidDevice           hsusb_device.c/.h     (open seq, fill rule, reckoning)
hardsid::HardSidOutput           thin: folded into hsusb_device (powerOff on close, relayOps)
hardsid::provider                NOT ported as-is; VICE needs only "find unit by location/first of model"
sidout::Scheduler/ClockAdapter   NOT in this report: lives in VICE's sid/hardsidusb.c
```

The library must stay **free of VICE headers** if flipSID is to share it (see section 12).

---

## 1. Constants (exact)

### 1.1 Identity, USB topology (`P:42-87`)

| Name (flipSID) | Value | Notes |
|---|---|---|
| `vendorId` | `0x6581` | |
| `productId4U` | `0x8580` | measured |
| `productIdUPlay` | `0x8581` | from JSIDPlay2 `hardsid.js` only, never run |
| `productIdUno` | `0x8582` | same |
| `usbConfiguration` | `1` | |
| `usbInterface` | `0` | |
| `endpointOut` | `0x02` | bulk, packages and command blocks |
| `endpointIn` | `0x81` | bulk, 64-byte status |
| `endpointIsoOut` | `0x04` | isochronous, unused (512 B/ms) |
| `endpointIsoIn` | `0x83` | isochronous, unused (64 B/ms) |
| `usbPacketSize` | `64` | full speed |
| `transferTimeoutMs` | `250` | every bulk transfer |
| `pollTimeoutMs` | `500` | every poll loop (mode, abort, reset queueing) |

Descriptor facts (DESIGN 7.3 table): bcdUSB 2.00, full speed, class FF/00/FF, 1 configuration, bcdDevice 0x0001, **no serial string**, self-powered, 210 mA. Endpoint descriptor order on the unit: `0x81` bulk IN 64, `0x02` bulk OUT 64, `0x83` iso IN 64, `0x04` iso OUT 512 (hardsid-usb.md, bring-up step 2). Location is the only thing that tells two units apart.

Model helpers (`P:49-75`):
- `modelOf(pid)`: 8580→FourU, 8581→UPlay, 8582→Uno, else none.
- `socketCount`: 4 / 2 / 1. `liveSocketCount`: 4 / 1 / 1 (UPlay relay connects one at a time).

### 1.2 Words (`P:89-117`)

A word is 2 bytes: **data first, then command**.

| Name | Value | Meaning |
|---|---|---|
| `commandDelayLow` | `0xEE` | wait `data` cycles |
| `commandDelayHigh` | `0xEF` | wait `data * 256` cycles |
| `commandEnd` | `0xFF` | `FF FF` = end of package (or command at offset 0) |
| SID write (4U) | `(socket << 5) \| reg` | socket 0-3, reg 0x00-0x18 (never reaches 0xEE/EF/FF since 3<<5|0x18 = 0x78) |
| SID write (UPlay/Uno) | `0x80 \| reg` | relay chooses chip (`P:114-117`) |
| `minDelay` | `4` | no EE word below 4 cycles (vendor note) |
| `minWriteDelay` | `6` | measured runs 14-16: a delay+write takes max(delay,6) |
| `maxPairDelay` | `0xFFFF` | one hi/lo pair |
| `maxHighDelay` (Pc:15, private) | `0xFF00` | `FF EF` = 65,280 cycles |

Register range guard: `sidout::lastWriteRegister = 0x18`, `sidRegisterCount = 25`, `maxSockets = 4` (`device_op.h:20-24`). `isValid(op)` = `!op.write || (!op.control && op.socket < 4 && op.reg <= 0x18)` (`device_op.h:59-62`). **Critical**: a write to socket 7 reg 0x0E would be `0xEE` = a delay word; never let unchecked values reach the encoder.

### 1.3 UPlay/Uno control words (`P:119-150`, untested on hardware)

| Name | Value |
|---|---|
| `commandPower` | `0xF0`, data bits: `powerOffBit 0x01`, `resetReleasedBit 0x02`, `muteBit 0x04` |
| `commandRelaySid1` | `0xA0` |
| `commandRelaySid2` | `0xC0` |
| `commandRelayRelease` | `0x80` (same bytes as a write of 0 to $00, sent unpowered) |
| `powerSettleCycles` | `60000` |
| `relaySettleCycles` | `30000` |
| `powerLeadCycles` | `5000` |
| `relayIntervalCycles` | `250000` (one relay switch per 250 ms) |
| `maxControlOps` | `10` |

### 1.4 Packages and ring (`P:152-170`)

| Name | Value |
|---|---|
| `packageSize` | `512` (one ring slot) |
| `wordsPerPackage` | `256` |
| `shapeAMaxWords` | `254` (room for `FF FF` + at least one zero word) |
| `vendorTransferSize` | `2048` (4 packages) |
| `ringSize` | `0x2000` (8192 B = 16 slots) |
| `ringPackages` | `16` |
| `ringBase` | `0x2000`; cursors run `0x2000..0x3E00` step `0x200`, wrap |
| `maxPendingPackages` | `8` (half ring; vendor busy threshold; full ring never tested) |

### 1.5 Status (`P:294-301`)

| Name | Value |
|---|---|
| `statusSize` | `64` |
| `statusOffsetPkgCount` | `0x18` (LE16) |
| `statusOffsetPlayCursor` | `0x1A` |
| `statusOffsetCircBuffCursor` | `0x1C` |
| `statusOffsetSysMode` | `0x1E` |
| `sysModeReady` | `0x0081` |
| `pkgCountAborting` | `0xFFFF` |

Unknown words: 0x12 always `0x2000`, 0x16 always `0x07D0`; 0x20-0x3F appear to mirror first 32 bytes of ring slot 0x2000 (inferred).

### 1.6 Device-level timing (`D:97-108`)

| Name | Value |
|---|---|
| `claimAttempts` | `3` |
| `claimRetryUs` | `20000` |
| `pollIntervalUs` | `2000` |
| `maxTimeoutsInARow` | `3` (counted separately for IN and OUT) |
| `reckonPullDivisor` | `128` |
| `reckonPullMaxUs` | `2000` |

IOKit: `abortGraceMs = 1000` (`IK:54`), private run-loop mode `"org.flipsid.hardsid.usb"` (`IK:46`; rename e.g. `"org.vice.hardsidusb"`), `neverFires = 1e11` s (`IK:788`). Provider: `pollChunk = 250 ms` (`provider.cpp:25`). Windows: `statusInsufficientResources = 0xC000009A` (`Wc:40`).

Sequences (`S:37-43`): `sequenceWriteGap = 8`, `silenceSettleCycles = 40000`, `silenceWritesPerSocket = 18`, `resetWritesPerSocket = 15`, `maxSequenceOps = 4*(18+15+1) = 136`, `testToneControl = 0x21`, `testToneFrequency = 7382`. Scheduler (not ported here but relevant): `primeDelayCycles = 4` (throwaway first delay after idle, `scheduler.h:71-73`), `minWriteGap = 6` (`clock_adapter.h:49`), `schedulerStallNs = 500 ms`, `schedulerStuckNs = 1 s`, `resetIntervalNs = 250 ms`, `trimDeadbandCycles = 500`, `trimSlewPpm = 2000`.

---

## 2. The op type (`device_op.h:26-72`)

```cpp
struct DeviceOp { uint32_t delay; uint8_t socket; uint8_t reg; uint8_t value; bool write = true; bool control = false; };
writeOp(delay, socket, reg, value)  -> {delay, socket, reg, value, true,  false}
delayOp(delay)                      -> {delay, 0, 0, 0,                false, false}
controlOp(delay, command, data)     -> {delay, 0, command, data,       true,  true}
```
"Wait `delay` device cycles (1 MHz), then write". Control ops count as writes for delay floors; `isValid()` rejects them so they never become a SID register.

**C99**:
```c
typedef struct hsusb_op_s {
    uint32_t delay;
    uint8_t socket, reg, value;
    uint8_t flags;            /* HSUSB_OP_WRITE 0x01, HSUSB_OP_CONTROL 0x02 */
} hsusb_op_t;
static inline hsusb_op_t hsusb_write_op(uint32_t d, uint8_t s, uint8_t r, uint8_t v);
static inline hsusb_op_t hsusb_delay_op(uint32_t d);
static inline hsusb_op_t hsusb_control_op(uint32_t d, uint8_t cmd, uint8_t data);
static inline int hsusb_op_valid(const hsusb_op_t *op);
uint64_t hsusb_ops_total_delay(const hsusb_op_t *ops, size_t n);
```
Avoid C99 `bool` in a struct shared with C++? `_Bool`/`<stdbool.h>` is fine in C99 and maps to C++ `bool` ABI on all target compilers; flags byte is simplest anyway.

---

## 3. Package encoder (`P:172-271`, `Pc:11-276`)

### 3.1 Shapes (`P:173-185`)
- **A** (default, the only one measured on hardware): up to 254 words, then `FF FF`, then zeros to 512 bytes.
- **B**: exactly 256 words, no `FF FF`; a part-filled package is filled by splitting delay words into >=4-cycle words; if not enough delay, 4-cycle words "on credit" (debt). Empty package filled needs 1,024 cycles.
- **Stream (vendor)**: full packages 256 words, no `FF FF`, sent four at once (2,048 B); a flush (part-filled) ends with `FF FF` + zeros and goes as a shorter transfer (512-1536 B). A flush of exactly 255 words is filled to 256 like B so `FF FF` is never a package's last word.

Recommend VICE ports **all three** (cheap, pure) but exposes only A by default; B/Stream untested on hardware.

### 3.2 State (`P:257-270`)
```
uint8_t  buffer_[512]; size_t words_; uint16_t writes_; uint64_t cycles_;
uint64_t carry_;   // delay still to emit before the held write
uint64_t debt_;    // cycles added by floors not yet repaid
uint64_t rejected_;
uint8_t  heldData_, heldCommand_; bool hasHeldWrite_; bool full_;
shape_, nextShape_, model_
```

### 3.3 Rules, exactly as coded

`capacity()` (`Pc:56-60`): 254 for shape A, 256 otherwise.

`add(op)` (`Pc:130-163`):
1. If `full_` return false (nothing taken; caller must `take()` first).
2. `floor = op.write ? 6 : 4`.
3. If `delay != 0 && delay < floor`: if it is a write, `debt += floor - delay; delay = floor`. (A bare delay of 1-3 gets its floor later in `emitCarry`.)
4. Else if `debt > 0 && delay > floor`: `paid = min(debt, delay - floor); delay -= paid; debt -= paid` (repayment, never below floor).
5. `carry_ = delay`.
6. If write: accept when `control ? model != FourU : (isValid(op) && op.socket < socketCount(model))`. Accepted: hold it (`heldCommand = control ? op.reg : writeCommand(model, socket, reg)`, `heldData = op.value`). Else `++rejected_` (delay is kept, write dropped).
7. `advance()`; return true. An accepted op is never handed back; what did not fit opens the next package.

`emitCarry()` (`Pc:71-109`), loop while `carry_ > 0`:
- `room = capacity - words`; if 0 return false.
- If `carry > 0xFFFF`: put `FF EF`, `cycles += 0xFF00`, `carry -= 0xFF00`; continue. (Remainder after peeling is always >= 256, so it never needs the floor.)
- `high = carry >> 8; low = carry & 0xFF`.
- **No straddling**: if `high && low && room < 2`: put one EE word of `part = min(0xFF, carry - 4)` cycles; `carry -= part`; continue (rest, >=4, is re-encoded in the next package).
- If `high`: put `high EF`.
- If `low`: `sent = max(low, 4)`; put `sent EE`; `debt += sent - low` (the 1-3 floor; e.g. `0x0102` → `01 EF 04 EE`).
- `carry = 0`.

`advance()` (`Pc:113-128`): `emitCarry()` false → `full_ = true`. Then if a write is held and `words == capacity` → `full_ = true`; else put it, `++writes`.

`take(out)` (`Pc:234-263`): if `words == 0` return none (**never send an empty package**: first word `FF FF` would be a "set mode" command). If shape B, or `words == 255` (only possible in Stream), and `words < 256` → `fillToCapacity()`. Else if `words < 256` → append `FF FF` (rest of buffer already zero). Copy out 512 bytes, return `{words, writes, cycles}`; clear buffer; `shape = nextShape`; `advance()` (pushes held-over carry/write into the new package).

`fillToCapacity()` (`Pc:179-232`): `need = 256 - words`. Walk words **backwards**; each delay word's `splitRoom = cycles < 8 ? 0 : cycles/4 - 1`; collect room from the back until `need` is met, `first` = the earliest word touched (gets only `firstExtra`). Rebuild from `first`: each split word becomes `extra+1` words, each the largest value leaving 4 cycles per later word (`budget = rest - 4*after`; `>=256` → `min(budget>>8,0xFF) EF`, else `budget EE`); assert `rest == 0`. If still `need > 0`: append `04 EE` words, `cycles += 4`, `debt += 4` each.

`reset()` (`Pc:265-276`): clears buffer, words, writes, cycles, carry, debt, held write, full; `shape = nextShape`. (Does **not** clear `rejected_`.)

`setShape(s)`: `nextShape = s`; if `words == 0` also `shape = s`.

Accessors: `empty()` (`words==0`), `full()`, `words()`, `debt()`, `heldCycles()` (=carry), `rejected()`.

### 3.4 C99 mapping
```c
typedef enum { HSUSB_SHAPE_A, HSUSB_SHAPE_B, HSUSB_SHAPE_STREAM } hsusb_shape_t;
typedef enum { HSUSB_MODEL_4U, HSUSB_MODEL_UPLAY, HSUSB_MODEL_UNO } hsusb_model_t;
typedef struct { uint16_t words, writes; uint64_t cycles; } hsusb_package_info_t;
typedef struct hsusb_encoder_s { uint8_t buffer[512]; size_t words; ... } hsusb_encoder_t;
void   hsusb_encoder_init(hsusb_encoder_t *e, hsusb_shape_t s, hsusb_model_t m);
void   hsusb_encoder_set_shape(hsusb_encoder_t *e, hsusb_shape_t s);
int    hsusb_encoder_add(hsusb_encoder_t *e, const hsusb_op_t *op);           /* 1 taken, 0 full */
size_t hsusb_encoder_add_many(hsusb_encoder_t *e, const hsusb_op_t *ops, size_t n);
int    hsusb_encoder_take(hsusb_encoder_t *e, uint8_t out[512], hsusb_package_info_t *info); /* 0 = nothing */
void   hsusb_encoder_reset(hsusb_encoder_t *e);
```
C++ features to replace: `std::array` → `uint8_t[512]`; `std::optional<PackageInfo>` → int return + out param; `std::span` → ptr+count; `std::min/max<T>` → local static inline `u64min`; `assert` → keep `<assert.h>`; `const Package old = buffer_` copy in `fillToCapacity` → `memcpy` to a local 512-byte array (stack OK); default member initialisers → `_init()`; `operator==` → not needed (tests may `memcmp`). The encoder never allocates: keep that.

---

## 4. Command blocks and status (`P:273-374`, `Pc:278-315`)

- `modeBlock()` = 512 bytes: `FF FF 01 00` + zeros ("set mode 1"). Skip when `(sysMode & 0x0F) == 1` (`modeNeedsSetting`, `P:330-333`). Then poll for `sysMode == 0x0081`; measured 3.2 ms.
- `abortBlock()` = `FF FF FF FF` + zeros. Sent only when `pkgCount != 0` **or** the queue isn't empty by cursors/reckoning (`Dc:600-609`, #423: pkgCount is 16-bit and wraps). Then poll `pkgCount` back to 0: reads `0xFFFF` at once, 0 after 6-12 ms; cursors move only then; mode stays 0x0081. After either block the cursors read "one package in the unit" (the block's own slot).
- `parseStatus(bytes)`: exactly 64 bytes, else none (short read = transport failure, `DeviceFailure::ShortStatus`). LE16 at the four offsets; keep all 64 raw.
- `packagesInUnit(play, circ) = ((circ - play) & 0x1FFF) / 0x200` (executing one included; idle warm unit = 1; cold = 0).
- `mayTakePackages(status, n) = packagesInUnit + n <= 8` — **by cursors only**; not by pkgCount (#423: refusing on pkgCount 0xFFFF after 65,535 packages, 16 min 22 s, stopped the unit for good).
- `ringFreeBytes(play, circ)`: vendor arithmetic, informational only (`P:360-369`).

C99: `void hsusb_mode_block(uint8_t out[512]); void hsusb_abort_block(uint8_t out[512]);`, `typedef struct { uint16_t pkg_count, play_cursor, circ_cursor, sys_mode; uint8_t raw[64]; } hsusb_status_t; int hsusb_parse_status(const uint8_t *b, size_t n, hsusb_status_t *out);`, static inline `hsusb_packages_in_unit`, `hsusb_may_take_packages`, `hsusb_mode_needs_setting`. Replace `constexpr` functions by `static inline`; integer promotion caveat: `(uint16_t)(circ - play) & 0x1FFF` must be done as `unsigned` arithmetic (`((unsigned)circ - (unsigned)play) & 0x1FFFu`) — the C++ code relies on promotion to int then mask, which gives the same result; keep the mask.

---

## 5. UPlay relay and Uno power sequences (`Pc:317-375`, untested)

`powerWord(off, resetReleased, muted)` = bit0 | bit1 | bit2.

- `powerOnOps` (Uno at open, before the reset): `delay(4)`, `control(5000, F0, 0x04)` (5 V on, reset held, muted), `control(60000, F0, 0x02)` (reset released, unmuted), `delay(10)`. 4 ops.
- `powerOffOps` (UPlay/Uno at close): `control(5000, F0, 0x06)` (muted), `control(60000, F0, 0x07)` (5 V off). 2 ops. Sent and flushed, **not waited for** (`Dc:154-167`).
- `relayOps(socket 0|1)` (UPlay before a tune that changes socket; first tune after open always switches): `delay(4)`, `control(0, F0, 0x06)`, `control(60000, F0, 0x07)`, `control(30000, socket==0 ? A0 : C0, 0)`, `control(30000, 80, 0)`, `control(30000, F0, 0x04)`, `control(60000, F0, 0x02)`, `delay(10)`, `delay(250000 - used)`. 9 ops; resets the chip.
- Encoder accepts control ops only when model != 4U (`Pc:152`).

In VICE: UPlay has 2 sockets but only one live; a 2SID config should be refused or mapped to one socket. Note DESIGN: the reference's UPlay close never ran due to a typo; flipSID powers it off anyway.

C99: plain functions writing into `hsusb_op_t out[HSUSB_MAX_CONTROL_OPS]`, returning count.

---

## 6. Silence and reset sequences (`sequences.h/.cpp`, in `src/core/sidout`)

Our own (not copied from another player; GPL clean). Rules: writes 8 cycles apart (first included), $19-$1F never written, $18 only touched on open/quit, no pitch correction (device cycles).

`SocketState { uint8_t socket; uint8_t control[3]; bool silent; }` (`S:51-61`). `socketStateFromImage(socket, image[25])`: `control[v] = image[v*7+4]`; `silent` = all of freq lo/hi, control, AD, SR of all three voices are 0 (`Sc:133-149`).

`validSockets` drops sockets >= 4 and duplicates, keeps caller order (`Sc:40-55`).

**Silence** (`appendSilence`, `Sc:75-105`), for each socket: per voice `AD=0`, `SR=0`, `control = control[v] & ~0x01` (gate off only) → 9 writes; then **one** 40,000-cycle wait (as the next write's delay) for all sockets together; then per socket per voice `freqLo=0`, `freqHi=0`, `control=0` (9 writes), then `$18=0` if `VolumeRegister::Zero`. 18 writes/socket (+1). 40.6 ms on four sockets.

**Reset** (`resetSequence`, `Sc:159-167`): silence (VolumeRegister::Keep) for non-`silent` sockets only, then per socket: control=0x08 (test bit) ×3 voices; pulse lo/hi = 0 ×3 voices; $15,$16,$17 = 0; $18=0 if Zero; control=0 ×3. 15 writes/socket (+1). Open uses `resetSequence(all chosen sockets with control=0, silent=false, VolumeRegister::Zero)` → about 41 ms on the unit's timeline (`Dc:298-312`).

**Test tone** (`Sc:169-185`): $18=0x0F, freq=7382 (A4 at 1 MHz), PW=0x0800, AD=0x00, SR=0xF0, control=0x21. Useful for a VICE "test socket" UI button (optional).

`OpSequence` = fixed `std::array<DeviceOp,136>` + size, never allocates.

For VICE: the warp/pause "silence then write-back/resync" feature can reuse `silenceSequence(sockets, Keep)` and then re-emit VICE's SID register shadow. The `control[]` gate-only clear requires VICE to pass its last-written $04/$0B/$12 per SID (VICE has them in its sid register shadow).

C99: `typedef struct { hsusb_op_t ops[136]; size_t size; } hsusb_seq_t; void hsusb_silence_seq(const hsusb_socket_state_t *s, size_t n, int zero_volume, hsusb_seq_t *out); void hsusb_reset_seq(...); void hsusb_test_tone_seq(uint8_t socket, hsusb_seq_t *out);`. The `Writer` class becomes two local variables (`next_delay`, pointer). `std::initializer_list` loop at `Sc:141` → a static const uint8_t array.

---

## 7. The device: open sequence, fill rule, failures (`device.h/.cpp`)

### 7.1 States, results, failures (`D:58-91`)
- `DeviceState`: Closed, Claimed, Ready, NotConnected, InUse, Failed.
- `DeviceResult` (sidout): Ok, Busy, Timeout, Gone, InUse, Failed, NotOpen.
- `DeviceFailure`: None, OpenRefused, Configuration, Claim, Transfer, ShortStatus, ModeTimeout, AbortTimeout, PartialSend, NotResponding ("not responding: switch the HardSID off and on"), QueueStuck. Texts at `Dc:71-88` — reuse verbatim in VICE log.

### 7.2 `claim()` step by step (`Dc:181-260`)
1. `close()`; reset `lastUsb_`, both timeout counters, `hasStatus_`, `configurationWasSet_/Read_`; `forgetQueue()` (reckoning starts from nothing: a power cycle while closed is invisible).
2. `transport.open()`:
   - NotFound/Gone → state NotConnected, result Gone.
   - Access **and** `exclusiveOwner()` non-empty → InUse (macOS refuses the second `USBDeviceOpen`; registry names the owner).
   - other non-Ok → Failed/OpenRefused (Linux: no udev rule; nothing to close).
3. `transport.configuration(&cfg)`: Gone → gone(); error → Failed/Configuration.
4. If `cfg != 1`: `setConfiguration(1)` (macOS leaves a cold unit unconfigured; sticky after close). Gone → gone(); Access/Busy → InUse; else error → Failed/Configuration. Never re-set when already 1 (whether that resets the unit is unknown).
5. `claim(0)` up to 3 attempts, 20 ms apart: Ok → Claimed; Access/Busy → InUse (not retried); Gone → gone(); else after 3 → Failed/Claim. **Never detach a kernel driver.**

### 7.3 `open(params)` (`Dc:262-351`)
1. `claim()`.
2. `encoder = PackageEncoder(params.shape, model)`; `reckonGuard = params.reckonGuard` (default true).
3. `readStatusNow()`.
4. `modeFromStatus()`: if mode low nibble != 1: `abortFromStatus()` first (vendor order: no mode block into a non-empty queue), send mode block, poll every 2 ms up to 500 ms for `sysMode == 0x0081` (else Failed/ModeTimeout).
5. `abortFromStatus()`: skip only if `pkgCount == 0 && queueEmpty()`; else send abort block, poll every 2 ms up to 500 ms for `pkgCount == 0` (else Failed/AbortTimeout); on success `forgetQueue()`. A warm unit nearly always gets this (pkgCount never decreases on its own); harmless on idle unit (run 8).
6. State Ready.
7. If any socket in `params.sockets`: build `resetSequence(sockets, Zero)`; for Uno prepend `powerOnOps`. Submit + flush in a loop; retry on Busy/Timeout every 2 ms up to 500 ms (else Failed/QueueStuck).
8. Inside open, a lone Timeout is converted to Failed/Transfer (no half-open device) (`Dc:273-276`).

### 7.4 `readStatusNow()` (`Dc:355-414`)
- `bulkIn(0x81, 64 bytes, 250 ms)`; `++statusReads`. Gone → gone(); Timeout → `timedOut(inTimeouts_)` (3 in a row → Failed/NotResponding); other error → Failed/Transfer; parse failure → Failed/ShortStatus. Reset `inTimeouts_`.
- Cursor-still tracking: "moved" if first status, or <=1 package in unit (now or before), or play cursor changed → `cursorMovedUs_ = now`.
- `correctReckoning(now, sinceLast)` (7.7).
- Position: `pending = min(packagesInUnit, sentCount)`; if `pending == 1 && reckonedPending() == 0` → 0; `queued = sum(sent_[last pending].cycles)`; `position_ = max(position_, cyclesSent - queued)` (never back); `queuedCycles_ = cyclesSent - position_`.

### 7.5 Sending (`Dc:514-552`, partial-send rule)
`sendBytes(bytes)`: `bulkOut(0x02, bytes, 250 ms)`; `++transfersOut`.
- Gone → gone().
- `transferred == len` → Ok **whatever the result code** (a timeout can fire as the last packet is ACKed: Linux usbfs surplus path, Darwin reports bytes of a timed-out transfer). Never send a zero-length rest.
- `transferred == 0`: Timeout → `timedOut(outTimeouts_)` (packages stay pending for retry); else Failed/Transfer.
- Partial: `++partialSends`; send exactly the rest once; Ok+full → Ok; else Failed/PartialSend (ring would be misaligned; recovery = full open sequence).

### 7.6 Fill rule and staging (`Dc:650-760`)
- `transferPackages()` = 4 for Stream, else 1.
- `submit(ops)`: requires Ready (else NotOpen). If a transfer is already due (`pendingPackages == transferPackages`) → `sendPending()` first; on non-Ok return with `accepted = 0`. Then add ops; when encoder refuses → `stage(false)`; on non-Ok return with `accepted` so far (accepted ops are never handed back, also on Busy).
- `flush()`: `stage(true)`; with nothing to send it does no USB I/O.
- `stage(flushing)`: loop { if transfer full or (flushing && pending && encoder empty) → `sendPending()`; if encoder not full and not (flushing && encoder not empty) → Ok; `take()` into `pending_ + n*512`, store info, `++pendingPackages` }.
- `sendPending()`: **read status** (once per due transfer); Busy if `!mayTakePackages(status, count)` or `(reckonGuard && reckonedPending() + count > 8)` (`++busy`); else `sendBytes(pending, count*512)`; on Ok `noteSent()` each and clear pending.
- `noteSent(info, now)`: stats; `reckonedEndUs = max(reckonedEndUs, now) + info.cycles` (1 cycle = 1 us); push `{cycles, endUs}` into `sent_[16]` (shift left when full).
- `hasUnsent()`, `discardUnsent()` (no I/O), `abort()` (drop unsent, read status, `abortFromStatus`).
- `waitEmpty(timeoutMs)`: poll status every 2 ms until `queueEmpty()`.
- `queueEmpty()` = `packagesInUnit() <= 1 && reckonedPending() == 0`.

### 7.7 Reckoning correction (`Dc:420-462`)
- Unit behind (`inUnit >= 2`): `waiting = min(inUnit-1, sentCount)`; `first = sentCount - waiting`; `startUs = sent[first].endUs - sent[first].cycles`; if `startUs < now` shift all `sent[first..]` and `reckonedEndUs` by `now - startUs` (no limit).
- Unit ahead (`inUnit >= 1 && sentCount > inUnit`): `lag = sent[sentCount-inUnit-1].endUs - now`; `pull = min(lag, min(sinceLast/128, 2000))`; if `pull > 0` subtract from every future `endUs` and `reckonedEndUs`.
- `reckonedPending()` = count of `sent[i].endUs > now`.
- `cursorStillUs()` = `hasStatus && packagesInUnit > 1 ? statusUs - cursorMovedUs : 0` (caller applies the 500 ms wedge limit).

### 7.8 Close / powerOff (`Dc:154-177`, `sid_device.cpp:39-43`)
`close()` releases and closes the transport if open, drops unsent, state Closed. **No transfer**: silence is the caller's job before close. `HardSidOutput::close()` = `powerOff()` (UPlay/Uno only) then `close()`.

### 7.9 C99 mapping
- `class HardSidDevice` → `typedef struct hsusb_device_s hsusb_device_t;` opaque, `hsusb_device_create(hsusb_transport_t *t, const hsusb_clock_t *clk)` / `_destroy`. All fixed-size arrays (`pending_[2048]`, `pendingInfo_[4]`, `sent_[16]`) as members. Nothing allocates after create.
- `DeviceClock` virtual (`D:46-53`) → `typedef struct { int64_t (*now_us)(void *ctx); void (*sleep_us)(void *ctx, int64_t us); void *ctx; } hsusb_clock_t;` with a default implementation: `clock_gettime(CLOCK_MONOTONIC)`/`nanosleep` on POSIX, `QueryPerformanceCounter`/`Sleep` on Windows (`mach_absolute_time` optional on macOS). In VICE the caller may pass a wrapper over `tick_now()`/`tick_sleep()` (`src/arch/shared/archdep_tick.h:57,66`). Injectable clock is what makes the device testable with a mock transport.
- The `ended` lambda (`Dc:273`) → a static helper `open_step_result(dev, r)`.
- `std::array<bool,4>` sockets → `unsigned socket_mask` (bit n = socket n).
- `std::copy` shift in `noteSent` → `memmove`.
- `std::max/min` of int64 → static inline helpers.
- `SubmitResult {result, accepted}` → return result, `size_t *accepted` out param.
- `const char*` name functions port as-is.

---

## 8. The transport seam (`transport.h`)

### 8.1 Interface
```cpp
enum class UsbResult { Ok, Timeout, Gone, Access, Busy, NotFound, Stall, Error };
struct UsbTransfer { UsbResult result; size_t transferred; };   // transferred valid even on non-Ok
enum class UsbHold { Unknown, Free, Held, Absent };
struct UsbHolder { UsbHold hold; std::string owner; };
class UsbTransport {
  open(); configuration(int&); setConfiguration(int); claim(int iface);
  bulkOut(ep, span<const u8>, timeoutMs); bulkIn(ep, span<u8>, timeoutMs);
  close() noexcept;                 // safe when nothing open; reusable afterwards
  exclusiveOwner() const;           // after a refused open (macOS registry)
  holder() const;                   // who holds it, without opening
};
struct UsbDeviceInfo { vid, pid, bcdDevice, bcdUsb, class/sub/proto, configurations, speed,
  bus, address, ports[7], portCount, hasConfiguration, configurationValue, interfaces,
  interfaceClass/Sub/Proto, selfPowered, maxPowerMa, endpoints[8]{address,attributes,maxPacketSize},
  endpointCount; location() -> "bus-p1.p2..." };
class UsbHost {
  list(vector<UsbDeviceInfo>&);     // all VID 0x6581 devices, opens nothing
  transport(location) -> unique_ptr<UsbTransport>;   // "" = first supported unit
  unusable() -> vector<UnusableUnit>;                // Windows only
  hotplugSupported(); pollHotplug(timeoutMs) -> {arrived, left}; wake();  // wake is the only cross-thread call
};
createUsbHost(std::string& error);
```
Threading contract (`T:10-11`): one thread uses a host and its transports; only `wake()` is cross-thread. On macOS this is a hard requirement (run loop of the claiming thread delivers completions).

Timeouts: transfers bounded; `configuration/setConfiguration/claim` have no timeout in either backend (OS-bounded only).

`exclusiveOwnerText` (`Tc:40-64`): strip control chars, cut at 64, trim spaces; `"pid 71004, flipSID"` → `"flipSID (pid 71004)"`.
`location()` (`Tc:66-74`): `"<bus>"` then `-p1` then `.p2...`. On macOS bus = top byte of `locationID`, ports = nibbles from bit 20 down until 0 (`IK:211-222`). **Location strings differ between libusb and IOKit** (macOS uses IOKit's bus numbering, e.g. `0-1.2`), fine since each platform has one backend.

### 8.2 C99 mapping
```c
typedef enum { HSUSB_OK, HSUSB_TIMEOUT, HSUSB_GONE, HSUSB_ACCESS, HSUSB_BUSY,
               HSUSB_NOT_FOUND, HSUSB_STALL, HSUSB_ERROR } hsusb_usb_result_t;
typedef struct { hsusb_usb_result_t result; size_t transferred; } hsusb_xfer_t;
typedef struct hsusb_transport_ops_s {
    hsusb_usb_result_t (*open)(void *self);
    hsusb_usb_result_t (*configuration)(void *self, int *value);
    hsusb_usb_result_t (*set_configuration)(void *self, int value);
    hsusb_usb_result_t (*claim)(void *self, int iface);
    hsusb_xfer_t (*bulk_out)(void *self, uint8_t ep, const uint8_t *data, size_t n, unsigned ms);
    hsusb_xfer_t (*bulk_in)(void *self, uint8_t ep, uint8_t *data, size_t n, unsigned ms);
    void (*close)(void *self);
    void (*exclusive_owner)(void *self, char *buf, size_t n);   /* may be NULL */
    int  (*holder)(void *self, char *owner, size_t n);          /* may be NULL */
    void (*destroy)(void *self);
} hsusb_transport_ops_t;
typedef struct hsusb_transport_s { const hsusb_transport_ops_t *ops; } hsusb_transport_t; /* backends embed this first */
```
Host: `hsusb_host_t *hsusb_host_create(char *err, size_t n); int hsusb_host_list(hsusb_host_t*, hsusb_devinfo_t *out, int max); hsusb_transport_t *hsusb_host_transport(hsusb_host_t*, const char *location); int hsusb_host_unusable(hsusb_host_t*, hsusb_unusable_t *out, int max); int hsusb_host_poll_hotplug(hsusb_host_t*, unsigned ms, int *arrived, int *left); void hsusb_host_wake(hsusb_host_t*); void hsusb_host_destroy(hsusb_host_t*);`
C++ features: virtual classes → ops tables; `std::unique_ptr` → create/destroy pairs; `std::string` → `char location[32]` / `char owner[128]` fixed buffers; `std::vector` → caller array + max; `std::string_view` → `const char*`; `operator==` defaults → drop or `memcmp`.

---

## 9. IOKit transport (macOS) (`transport_iokit.cpp`)

### 9.1 Why not libusb (hardsid-usb.md "The claim panics macOS", bring-up "Research on the panic")
- libusb 1.0.30 `libusb_claim_interface` → `darwin_claim_interface` → `get_endpoints` → `darwin_get_pipe_properties` (`darwin_usb.c:274`) → `GetEndpointPropertiesV3` → kernel data abort in `com.apple.iokit.IOUSBHostFamily` (far 0x3), machine restarted (macOS 26.6.2, arm64).
- Known macOS regression (libusb issue #1762, since macOS 26.3.1): full/low-speed device with an **isochronous endpoint**, `GetEndpointPropertiesV3` reads a missing SuperSpeed companion descriptor (NULL+3). libusb does this since 1.0.28. On the 4U: pipe 3 (0x83).
- **Implication for VICE**: VICE's configure already detects libusb for USBSID (`configure.ac:816-821, 3052-3060`). On macOS the HardSID USB engine must **not** use libusb at all. Even `libusb_init` on Darwin opens every bus device briefly (`USBDeviceOpenSeize` + GET_DESCRIPTOR) — harmless, but VICE's USBSID driver initialising libusb in the same process is a separate concern, not a panic (panic needs claim of the HardSID interface).
- Escape hatch noted (compiled only, not run): force-include a header hiding `kIOUSBInterfaceInterfaceID550..800` so libusb falls back to old `GetPipeProperties`. Not recommended.

### 9.2 Rule: never call `GetPipeProperties`, `GetPipePropertiesV3`, `GetEndpointProperties`, `GetEndpointPropertiesV3` (`IK:12-14`)
Pipe numbers = 1-based index of the endpoint descriptors in the cached configuration descriptor (pipe 1 = 0x81, pipe 2 = 0x02). Undocumented by Apple but how IOUSBFamily fills its list; Chrome's old backend and libusb's fallback rely on it; runs 3-10 agree. Wrong guess = I/O error, not panic.

### 9.3 Enumeration (`IK:138-312`)
- `IOServiceMatching("IOUSBHostDevice")` with **no** vendor key (idVendor alone matches nothing), iterate, check `idVendor` registry property (`IORegistryEntryCreateCFProperty`, CFNumber SInt32) before making any plug-in, so other devices are untouched.
- `deviceInterface(service)`: `IOCreatePlugInInterfaceForService(kIOUSBDeviceUserClientTypeID, kIOCFPlugInInterfaceID)` → `QueryInterface(kIOUSBDeviceInterfaceID182)` → `IOUSBDeviceInterface182**`; release plugin.
- `describe()`: `GetDeviceVendor/Product/ReleaseNumber/Class/SubClass/Protocol/NumberOfConfigurations/Speed/Address/LocationID`, `bcdUSB` from registry, `GetConfigurationDescriptorPtr(0)` and walk bytes: config (total len `[2..3]`, interfaces `[4]`, value `[5]`, self-powered `[7]&0x40`, maxPower `[8]*2`), first interface descriptor (type 4) class/sub/proto, endpoint descriptors (type 5) of the first interface only: address `[2]`, attributes `[3]`, maxPacket `[4..5]`. No open, no request to device.
- `defaultPort = MACH_PORT_NULL` (equals `kIOMainPortDefault`/`kIOMasterPortDefault`; builds for macOS 11).

### 9.4 Open/claim (`IK:371-520`)
- `open()`: iterate, pick first supported pid matching location (or any); read `UsbExclusiveOwner` registry string **before** opening; `USBDeviceOpen(device)` (not `Seize`). Succeeds while browsers etc. hold device user clients; refused (`kIOReturnExclusiveAccess` → Access) when another process has it open — then `owner_` = registry owner, e.g. `"pid 71004, flipSID"` (run 23, verified for another flipSID only).
- `configuration()`: `GetConfiguration(&u8)`. `setConfiguration()`: `SetConfiguration(u8)`.
- `claim(iface)`: release previous; `CreateInterfaceIterator` with all-DontCare request; per service `IOCreatePlugInInterfaceForService(kIOUSBInterfaceUserClientTypeID)` → `QueryInterface(kIOUSBInterfaceInterfaceID190)` → `GetInterfaceNumber`, keep match. None → NotFound (unconfigured unit has no interface). `USBInterfaceOpen`. `CreateInterfaceAsyncEventSource(&source)`; `runLoop = CFRunLoopGetCurrent()` (retained); `CFRunLoopAddSource(runLoop, source, privateMode)`. Pipe table from `info_.endpoints[]` order.
- `close()`: remove source from run loop (source owned by interface, not released), release run loop, `USBInterfaceClose` + `Release`, `USBDeviceClose` + `Release`.

### 9.5 Transfers (`IK:579-621`): async API used synchronously
- `ReadPipeAsyncTO` / `WritePipeAsyncTO(iface, pipe, buf, size, noDataTimeout=t, completionTimeout=t, onTransferDone, &completion)`; `t = max(timeoutMs,1)` (0 = infinite to IOKit).
- Why async: only the completion callback reports the bytes moved by a **timed-out** transfer (needed by the partial-send rule). Kernel enforces the timeout.
- Wait: `while (!done) CFRunLoopRunInMode(privateMode, 0.25, true)`; after `timeout + 1000 ms` grace, `AbortPipe(pipe)` once; an aborted `kIOReturnAborted` maps to Timeout. Completion struct is on the stack, so the function cannot return before the callback ran.
- Callback: stores result + `(uintptr_t)arg0` byte count, sets done, `CFRunLoopStop(CFRunLoopGetCurrent())`.
- Result mapping (`IK:97-121`): Success/**Underrun**→Ok; `kIOUSBTransactionTimeout`/`kIOReturnTimeout`→Timeout; NoDevice/NotAttached/Offline→Gone; ExclusiveAccess/NotPermitted/NotPrivileged→Access; `kIOUSBPipeStalled`→Stall; `kIOUSBUnknownPipeErr`→NotFound; else Error.
- **Thread constraint**: the event source is on the claiming thread's run loop; every transfer must run on that same thread. Open question whether macOS needs ClearPipeStall after a timeout (unverified).

### 9.6 Holder and hotplug (`IK:343-369`, `IK:634-797`)
- `holder()`: registry-only (vid, pid, locationID, `UsbExclusiveOwner`), safe to poll every 2 s beside another program's stream → Absent/Free/Held.
- Hotplug: `IONotificationPortCreate`, add its run-loop source to the private mode on the first polling thread; `IOServiceAddMatchingNotification(kIOFirstMatchNotification / kIOTerminatedNotification, IOServiceMatching("IOUSBHostDevice"))`; drain iterators at setup (arms them; existing devices are not news). Callbacks only drain and set `arrived_`/`left_` if any service has the HardSID vendor id (they can fire during a transfer wait on the same thread).
- `pollHotplug(ms)`: uses a repeating `CFRunLoopTimer` in the private mode set to fire at now+ms (a kernel timer port, because the run loop's own timeout is a dispatch timer that was starved 170 ms under load while the thread was real-time); afterwards reset to `neverFires`. `wake()`: `CFRunLoopStop` on the stored run loop (atomic pointer).
- Journal (`IK:56-95`): `FLIPSID_USB_JOURNAL=<file>` writes BEGIN/END around each IOKit call with `F_FULLFSYNC` — a panic crash trail; never on a playing path (made Kapla Caves run 18 % slow). Port optionally as `VICE_HARDSIDUSB_JOURNAL`.

### 9.7 C99 mapping
IOKit and CoreFoundation are C APIs: the file ports almost 1:1 (it is already C-style COM calls `(*dev)->Fn(dev, ...)`). Replace: `class` → struct with ops table; `std::string location_/owner_` → `char[32]`/`char[128]`; `std::array<uint8_t,8> pipes_` → array; `std::atomic<CFRunLoopRef>` → plain pointer written once before any `wake()` (or `__atomic_store_n`); lambda-initialised static journal fd → `static int fd = -2;` lazy; `reinterpret_cast/static_cast` → C casts; `UsbDeviceInfo info;` default-init → `memset`. Link `-framework IOKit -framework CoreFoundation` (VICE's macOS build already links these for other things; to confirm in configure). `__attribute__((format(printf,1,2)))` is fine in clang C.

---

## 10. libusb transport (Linux, Windows) (`transport_libusb.cpp`)

### 10.1 Behaviour
- **Synchronous** `libusb_bulk_transfer` on the caller's thread with `max(timeout,1)` ms (0 would mean infinite) (`LU:60-64, 244-257`). There is no async path in flipSID's libusb backend; the "completion thread" exists only inside libusb on Windows (10.3).
- `transferred` returned even on error (Linux: a cancelled-on-timeout URB can still complete fully → treat full length as success).
- Result mapping (`LU:34-46`): SUCCESS→Ok, TIMEOUT→Timeout, NO_DEVICE→Gone, ACCESS→Access, BUSY→Busy, NOT_FOUND→NotFound, PIPE→Stall, else Error.
- `describe()` (`LU:86-140`): device descriptor copy libusb holds; `libusb_get_port_numbers` (up to 7); `libusb_get_active_config_descriptor`, falling back to config 0 when unconfigured; first interface altsetting 0 class and endpoints. No string/BOS/MS OS descriptor requests (BOS would stall on this bcdUSB 2.00 device).
- `open()`: `libusb_get_device_list`, first supported pid at location, `libusb_open` (succeeds even if another program has it; refusal shows at claim as ACCESS, or BUSY on Linux). Never `libusb_detach_kernel_driver`, never `set_auto_detach`. On success `beginFineTimer()` (Windows). `close()`: `libusb_release_interface` (ignore failure), `libusb_close`, `endFineTimer()`.
- Host: `libusb_init_context(&ctx, NULL, 0)` (**1.0.27+ API**; for older system libusb use `libusb_init`). Hotplug if `libusb_has_capability(LIBUSB_CAP_HAS_HOTPLUG)`: `libusb_hotplug_register_callback(ctx, ARRIVED|LEFT, 0 /*no ENUMERATE*/, 0x6581, ANY, ANY, cb, self, &h)`. Callback only sets atomic flags (it can run inside a synchronous bulk transfer on the same thread; any libusb call there would be re-entrant). `pollHotplug` = `libusb_handle_events_timeout_completed(ctx, &tv, NULL)`; `wake()` = `libusb_interrupt_event_handler(ctx)` (probably does not cancel a sync transfer). Windows `hotplug` requires flipSID's own build flag `LIBUSB_WINDOWS_HOTPLUG=1` (DESIGN table) — **stock libusb on Windows has no hotplug**, so VICE must fall back to re-listing.
- Linux setup: udev rule `SUBSYSTEM=="usb", ATTR{idVendor}=="6581", ATTR{idProduct}=="858[0-2]", TAG+="uaccess"` (`/Users/nimda/projects/flipsid/assets/dist/linux/70-hardsid.rules`; `MODE="0666"` without systemd-logind). Without it: open → ACCESS → Failed/OpenRefused; VICE should print a hint.
- `NOMINMAX` before `<libusb.h>` on Windows (it includes `<windows.h>`; full windows.h needed for `timeval`) (`LU:17-24`).

### 10.2 C99 mapping
libusb is C: near-direct port. `std::atomic<bool>` flags (`LU:351-352`) → C99 has no atomics: use `volatile int` set from the callback (same-thread in the sync-transfer case; on Linux libusb may run hotplug callbacks from its event-handling thread only when someone handles events, which is our thread) or `__atomic_exchange_n` / `InterlockedExchange` wrappers. `std::vector<unsigned long>` thread-id snapshot → fixed array (e.g. 256) or malloc'd. `std::string error` → `char *err, size_t n` with `libusb_error_name(code)`.

### 10.3 Windows specifics (`windows_usb.h/.cpp`)
1. **Why libusb can't see some units** (`Wc:4-10`): libusb's Windows backend lists only devices it can open. Two invisible cases found on Windows 11 (2026-10-27):
   - No WinUSB (no driver, or the vendor's driver): `CM_PROB_FAILED_INSTALL` → `UnusableReason::NoDriver`. Remedy: remove vendor driver, reboot, Zadig → WinUSB, once per model (4U/UPlay/Uno are separate Zadig entries).
   - WinUSB bound but failed to start: `CM_PROB_FAILED_START` with `DEVPKEY_Device_ProblemStatus == STATUS_INSUFFICIENT_RESOURCES (0xC000009A)` → `NoBandwidth`: the 4U's unused iso endpoints reserve full-speed bandwidth on the host controller from plug-in; a USB sound card on the same controller can starve it (or vice versa). Linux showed the same ("Not enough bandwidth for altsetting"); remedy: sound card behind a separate USB 2.0 hub (own TT), 4U on root port.
2. **cfgmgr32 use** (`Wc:43-137, 330-399`): `CM_Get_Device_ID_List_SizeW/ListW(L"USB", CM_GETIDLIST_FILTER_ENUMERATOR|CM_GETIDLIST_FILTER_PRESENT)`; parse `USB\VID_6581&PID_xxxx\...` (case-insensitive, 4 hex digits then `\` so interface children are skipped); `CM_Locate_DevNodeW`; `CM_Get_DevNode_Registry_PropertyW(CM_DRP_SERVICE)` compared to `L"WinUSB"`; `CM_Get_DevNode_Status` (`DN_HAS_PROBLEM`, `DN_STARTED`, problem code); `CM_Get_DevNode_PropertyW(DEVPKEY_Device_ProblemStatus)` (needs `<initguid.h>` before `<devpkey.h>` in exactly one TU). `usbAudioBesideHardSid()`: for started HardSIDs find the host controller (`CM_Get_Parent` up to the first non-`USB\` ancestor), then list `usbaudio*` service devnodes on the same controller (friendly name or devdesc, UTF-8 via `WideCharToMultiByte`) — a dropout warning. Link `cfgmgr32`. All pure C APIs.
3. **1 ms timer** (`W:30-37`, `Wc:272-288,325-328`): Windows rounds sleeps to 15.6 ms by default; the driver polls every 2 ms. `timeBeginPeriod(1)` per open / `timeEndPeriod(1)` per close (counted), plus once `SetProcessInformation(ProcessPowerThrottling, CONTROL=IGNORE_TIMER_RESOLUTION, STATE=0)` so Windows 11 keeps 1 ms while minimised (guarded by `#if defined(PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION)`). Link `winmm`. VICE may already set timer resolution (check `arch/shared/archdep_tick.c` on Windows); counted begin/end is harmless.
4. **libusb completion-thread priority** (`W:40-51`, `Wc:139-323`, `LU:361-377`): libusb's Windows backend completes every transfer on its own IOCP thread (`windows_iocp_thread`, normal priority); on a loaded machine it starved and the 4U's queue ran dry regardless of the caller's priority (#448). Fix: snapshot this process's thread ids (`NtQuerySystemInformation(SystemProcessInformation=5)`, hand-declared structs with `static_assert` sizes 0x50/0x100 on 64-bit, 0x40/0xb8 on 32-bit, grow buffer on `0xC0000004`), call `libusb_init_context`, then for up to 200 ms (5 ms steps) find new threads waiting on a kernel queue (`threadState == 5 && waitReason == 15 /*WrQueue*/`) that do **not** start in ntdll (`NtQueryInformationThread(ThreadQuerySetWin32StartAddress=9)` + `VirtualQuery` AllocationBase == ntdll, to skip thread-pool workers), and `SetThreadPriority(THREAD_PRIORITY_TIME_CRITICAL)`. Logs "1 raised" as expected.
   C99: replace `static_assert` with a negative-array-size typedef trick or `_Static_assert` if the compiler accepts it (C11; MSVC/MinGW both do); `std::vector<uint64_t>` buffer → `malloc/realloc`; `std::find` → loop; `static const auto query = reinterpret_cast<...>(GetProcAddress(...))` → function-pointer typedef + lazy static. **Risk**: this is a hack on undocumented NT structures; in VICE it should be optional and well-isolated. VICE's Windows build is MinGW (msys2) — MinGW's `winternl.h` differs, which is why flipSID declares its own structs.

---

## 11. Failure handling summary (what VICE must surface)

| Event | Detected by | Device result/state | VICE action (proposal) |
|---|---|---|---|
| Not plugged in | open NotFound | Gone / NotConnected | log; engine silent; retry on reopen |
| Unplug while playing | any call Gone | Gone / NotConnected, transport closed | log once; drop writes; optional hotplug reopen |
| Another program has it (macOS) | `USBDeviceOpen` Access + registry owner | InUse; text "in use by flipSID (pid N)" | log with owner |
| Another program has it (Linux/Win) | claim ACCESS/BUSY | InUse | log |
| No permission (Linux udev) | open ACCESS, no owner | Failed/OpenRefused | log udev hint |
| No driver / no bandwidth (Windows) | cfgmgr32 | (unit not in list) | log Zadig / bandwidth hint |
| Single timeout | transfer Timeout, 0 bytes | Timeout (still open; packages kept) | retry later |
| 3 timeouts in a row (per direction) | counters | Failed/NotResponding | "switch the HardSID off and on" |
| Partial send then failure | sendBytes | Failed/PartialSend | full reopen |
| Mode/abort poll > 500 ms | poll loops | Failed/ModeTimeout/AbortTimeout | full reopen |
| Cursor still > 500 ms with >1 package | `cursorStillUs()` | (caller judges) | treat as wedged |
| Busy > 1 s while playing | scheduler (`schedulerStuckNs`) | — | abort + re-prime |
| Unit keeps sounding after crash/unplug | own 12 V supply | — | open sequence aborts + resets; VICE should silence on close |

---

## 12. Sharing one library between VICE and flipSID

Feasible if the C99 library has: no VICE headers, no global state except optional journal/timer refcount, injected clock, transport ops table (so flipSID's doctest mocks can implement `hsusb_transport_ops_t`), pure protocol/sequences units. flipSID would wrap it in thin C++ (`extern "C"` headers with `#ifdef __cplusplus`). What does **not** belong in the shared lib: flipSID's scheduler/clock adapter/service/provider (C++20, app-specific), and VICE's resource/UI glue. Licence: both GPL-2.0-or-later, same author; header SPDX lines can stay. Note VICE already vendors a C++ library in `src/lib/libusbsiddrv` (Makefile.am uses `AM_CXXFLAGS`), so a C++ vendored lib is precedented — but C99 keeps the build simpler and matches the plan.

Proposed file layout under `vice/src/lib/libhardsidusb/`: `hsusb.h` (public API), `hsusb_protocol.{c,h}`, `hsusb_sequences.{c,h}`, `hsusb_device.{c,h}`, `hsusb_transport.h`, `hsusb_transport_common.c` (names, location, owner text), `hsusb_transport_iokit.c`, `hsusb_transport_libusb.c`, `hsusb_windows.{c,h}`, `Makefile.am`, `README.md`/`NOTICE` (provenance: ported from flipSID `src/hardsid` at `9d070d7`).

---

## 13. Open risks and questions for the user

1. **Threading in VICE**: flipSID's driver blocks (up to 250 ms per transfer, up to 500 ms per poll loop, 2 ms poll sleeps) and must run all USB calls on **one thread** (macOS run-loop binding). VICE's SID write path runs on the emulation thread; blocking there stalls emulation. A dedicated driver thread with a lock-free op ring (VICE side or inside the lib) is likely needed; open/close must also run on that thread on macOS.
2. **Timing model**: the device has no "write now"; everything is delay-encoded on a 1 MHz timeline with a ~100 ms lead (5-7 packages) and the fill rule. The "legacy-like low-latency flush-on-gap mode" means sending small part-filled shape-A packages often: each costs a status read (~1 ms) + OUT (3-4 ms on a hub) — max ~200 packages/s measured; latency floor ~5-15 ms. Throughput at 11,700 writes/s measured only with full packages.
3. **Untested on hardware**: shapes B and Stream; UPlay/Uno entirely (power/relay words from JSIDPlay2 only); full-ring writes (never do); `gap` (is a write 4 cycles after another lost?); unplug behaviour; Linux/Windows libusb backend ran (4U plays on Garuda and Windows 11) but no formal bring-up log there.
4. **libusb version**: flipSID pins 1.0.30 and uses `libusb_init_context` (1.0.27+). VICE links system libusb (pkg-config). Use `libusb_init` fallback via `LIBUSB_API_VERSION` check. Windows hotplug needs a non-default libusb build; plan for list polling.
5. **macOS**: must never touch the HardSID via libusb; the IOKit backend needs `-framework IOKit -framework CoreFoundation` in VICE's configure for the GTK3/SDL macOS builds; Apple-silicon laptops may prompt "allow accessory". Pipe numbering assumption is undocumented.
6. **Windows NT-internals hack** (thread priority) is fragile and MinGW-sensitive; maybe make it a compile-time option or drop initially.
7. **`libusb_get_configuration` on Darwin is cached** (irrelevant once macOS uses IOKit) — on Linux it is live.
8. **pkgCount wrap (#423)**: never gate on pkgCount; already reflected in the device logic — keep the guard when porting.
9. **First delay after idle/abort may not count** (run 9 hint): start each primed timeline with a throwaway `delay(4)` (flipSID `primeDelayCycles`).
10. Sharing with flipSID implies flipSID would need to switch its `src/hardsid` to the C library and rerun its doctest suite — a separate decision for the user.
