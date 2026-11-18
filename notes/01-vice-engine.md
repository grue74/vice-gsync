# 01 — How a hardware SID engine is integrated in VICE (USBSID-Pico and HardSID as templates)

Tree: `/Users/nimda/projects/vice-hardsid-libusb/vice` (git root is one level up; paths in `git show` are `vice/...`).
Branch `hardsid-usb`, base `83095dcbf3` (trunk 2026-11-15). All line numbers are for the current tree, not the commit.
Read-only analysis; nothing was modified.

---

## 0. TL;DR for the HardSID USB engine

* A hardware engine in VICE is **not** a `sid_engine_t` (those are the software synths). For hardware engines, `sid.c` keeps the
  sound system on `fakesid_hooks` (silent samples) and routes register I/O directly through two function pointers,
  `sid_read_func(addr, chipno)` and `sid_store_func(addr, val, chipno)`, set in `set_sound_func()`. The engine reads
  `maincpu_clk` itself to get timing. Nothing in the API passes a timestamp.
* The device lifetime is driven by `sid_engine_set()` (engine switch, including at startup when `SidEngine` is loaded from vicerc).
  USBSID also opens on every `sid_sound_machine_init()` and closes on every `sid_sound_machine_close()`, which you should **not** copy.
* VICE never tells hardware engines about **warp, pause, monitor, jam or dialogs**. All of them call `sound_suspend()` / `sound_resume()`,
  so those are the natural places for one new hook.
* `sid_set_machine_parameter(clock_rate)` is called by c64/c64sc/scpu64/c128/vsid/vic20/pet/c64dtv `machine_change_timing()`, but **not by
  plus4 or cbm5x0/cbm2**, and it can run **before** the engine is open (the setter for `MachineVideoStandard` runs before `sid_resources_init()`).
  Cache the value in the front-end and also take `cycles_per_sec` from `sid_sound_machine_init()`.
* USBSID does cycle-exact timing **on the device**: each write carries a 16-bit delta in CPU cycles, goes into a host ring buffer, and a pthread worker
  sends it as libusb bulk transfers. Flushes come from a VICE alarm at raster rate. The host does no wall-clock scheduling of its own.
* Free engine id: **9** (`SID_ENGINE_HARDSIDUSB = 9`, combined engine/model value `9 << 8 = 2304`). 0–4, 7 and 8 are taken, and 5–6 are historically ParSID ports 2 and 3.
* Several **existing upstream bugs** in the USBSID integration must not be copied (see §11).

---

## 1. Engine identifiers and constants — `src/sid/sid.h`

```c
/* sid.h:42-50 */
enum {
    SID_ENGINE_FASTSID = 0,
    SID_ENGINE_RESID,          /* 1 */
    SID_ENGINE_CATWEASELMKIII, /* 2 */
    SID_ENGINE_HARDSID,        /* 3 */
    SID_ENGINE_PARSID,         /* 4  CAUTION: actually 3 engines, one per LPT (5,6 reserved, see vice.texi) */
    SID_ENGINE_USBSID = 7,
    SID_ENGINE_RESIDFP         /* 8 */
};
#define SID_ENGINE_DEFAULT 99
```
* Per-engine max SIDs (`sid.h:58-77`): FASTSID 8, RESID 8, RESIDFP 8, CATWEASELMKIII 2, **HARDSID 2**, PARSID 1, **USBSID 4**.
  These are used only by `sid_engine_get_max_sids()` and `sid_machine_engine_get_max_sids()` (`sid.c:1455-1534`). **No UI uses them**,
  and `SidStereo` is not limited per engine (see §6).
* Combined engine/model values (`sid.h:101-113`): `SID_HARDSID (3<<8 = 768)`, `SID_USBSID (7<<8 = 1792)`, `SID_RESIDFP_6581 = 2048` and so on.
  The new one would be `#define SID_HARDSIDUSB (SID_ENGINE_HARDSIDUSB << 8)` = **2304**.
* Machine maximums (`sid.h:119-139`): C64/C128/VSID **10** (SOUND_SIDS_MAX = 10, `sound.h:121`), C64DTV 1, VIC20 1, PLUS4 1, PET 1, CBM5x0 1, CBM6x0 0.
* `struct sid_engine_s` (`sid.h:248-263`): open/init/close/read/store/reset/calculate_samples/dump_state/state_read/state_write, used only for software engines.
* Public API we hook: `sid_engine_set(int)`, `sid_set_machine_parameter(long)`, `sid_sound_machine_{open,init,init_vbr,close,reset,enable}`,
  `sid_get_engine_model_list()`, `sid_set_engine_model()`, `sid_get_chip_model(chipno)` (`sid.h:242-299`).

### Engine headers (pattern to copy)
`src/usbsid.h` (top-level `src/`, **not** `src/sid/`):
```c
#ifdef HAVE_USBSID
#include "sid-snapshot.h"
#define US_MAXSID 4
int  usbsid_open(void);            int  usbsid_close(void);
void usbsid_reset(bool us_reset);
int  usbsid_read(uint16_t addr, int chipno);
void usbsid_store(uint16_t addr, uint8_t val, int chipno);
void usbsid_set_machine_parameter(long cycles_per_sec);
void usbsid_set_audiomode(int); void usbsid_set_readmode(int); void usbsid_restart_ringbuffer(void);
void usbsid_set_buffsize(int);  void usbsid_set_diffsize(int);
/* driver layer (arch/shared/hwsiddrv) */
int usbsid_drv_available(void); int usbsid_drv_open(void); int usbsid_drv_close(void);
void usbsid_drv_reset(bool); int usbsid_drv_read(uint16_t,int); void usbsid_drv_store(uint16_t,uint8_t,int);
void usbsid_drv_set_machine_parameter(long); ... set_audiomode/readmode/restart_ringbuffer/buffsize/diffsize
void usbsid_state_read(int chipno, struct sid_us_snapshot_state_s *);
void usbsid_state_write(int chipno, struct sid_us_snapshot_state_s *);
void usbsid_drv_state_read(...); void usbsid_drv_state_write(...);
#endif
int usbsid_available(void);   /* always declared (dc98f7df38 fixed a missing prototype) */
```
`src/hardsid.h` has the same layout: `HS_MAXSID 2`, `hardsid_{open,close,reset,read,store,set_machine_parameter,set_device}`,
`hardsid_drv_*`, `hardsid_state_{read,write}(int, struct sid_hs_snapshot_state_s *)`, and `int hardsid_available(void)` outside the `#ifdef`.
Note that `src/Makefile.am:271` lists `usbsid.h` in `noinst_HEADERS`, while `hardsid.h` sits in the same list.

---

## 2. `src/sid/sid.c` — where the engine plugs in

### 2.1 Function pointers and the read/store path
```c
/* sid.c:76-88 */
static sid_engine_t sid_engine;                      /* sound-system hooks (fakesid for HW engines) */
static uint8_t siddata[SOUND_SIDS_MAX][32];          /* shadow of every write, used by peek + snapshot */
static int  (*sid_read_func)(uint16_t addr, int chipno);
static void (*sid_store_func)(uint16_t addr, uint8_t val, int chipno);
static int  (*sid_dump_func)(int chipno);
static int sid_enable, sid_engine_type = -1;
```
* `sid_read_chip(addr, chipno)` (`sid.c:232-300`): `addr &= 0x1f`; `machine_handle_pending_alarms(0)`; POT X/Y ($19/$1a) on chip 0 are handled by
  VICE itself (mouse/paddles) and **never reach the engine**. For x64sc/xscpu64 it calls `sid_read_func` directly. For all others it does
  `maincpu_clk++` → `sid_read_func` → `maincpu_clk--` (reads happen before the clock increment). If the return value is < 0, a fallback is used ($19/$1a → 0xff,
  $1b/$1c → `maincpu_clk & 0xff`, else 0). The result goes to `lastsidread`.
* `sid_store_chip(addr, byte, chipno)` (`sid.c:311-327`): `siddata[chipno][addr] = byte`; `machine_handle_pending_alarms(maincpu_rmw_flag + 1)`.
  **On RMW instructions it sends a dummy write of `lastsidread` at `maincpu_clk-1`** and then the real write, so the hardware sees two writes one cycle apart (accurate).
* Address decode (`sid.c:340-568`): `sid_read/sid_store/sid_peek` compare `addr` against `sidN_address_start/end` gated by `sid_stereo >= N-1`,
  otherwise chip 0. `sid2_read..sid10_read` and `sid2_store..sid10_store` macros map to `chipno = N-1`. `sid_peek_chip` returns `siddata` (no HW access).
* `sid_reset()` (`sid.c:593-604`): `sound_reset()` and `memset(siddata,0)`. It is called from every machine's `machine_specific_reset()` (c64.c:1279, c128.c:1218,
  vsid.c:269, scpu64.c:940, vic20.c:1058, plus4.c:911, pet.c:782, cbm2.c:726, cbm5x0.c:802, c64dtv.c:795).

### 2.2 Sound-system hooks
* `sid_sound_machine_set_engine_hooks()` (`sid.c:608-638`): `sid_engine = fakesid_hooks`, replaced only for FASTSID/RESID/RESIDFP. So HW engines produce silence
  through `fakesid_calculate_samples` (`memset(pbuf,0,2*nr)`).
* `sid_sound_machine_open(chipno)` (`sid.c:640-646`) → `sid_engine.open(siddata[chipno], chipno)`.
* `sid_sound_machine_init_vbr(psid, speed, cycles_per_sec, factor)` (`sid.c:698-701`) has **no** HW hook. It is used by the plus4/vic20/pet SID carts in "native clock" mode.
* `sid_sound_machine_init(psid, speed, cycles_per_sec)` (`sid.c:703-709`):
  ```c
  #ifdef HAVE_USBSID
      usbsid_open();            /* unconditional, whatever the engine! called once per SID channel */
  #endif
      return sid_engine.init(psid, speed, cycles_per_sec, 1000);
  ```
* `sid_sound_machine_close(psid)` (`sid.c:711-765`): frees temp buffers, then `#ifdef HAVE_USBSID usbsid_close(); #endif`. It is called once per channel.
* `sid_sound_machine_reset(psid, cpu_clk)` (`sid.c:777-783`): `sid_engine.reset()` and then `usbsid_reset(true)` ("called when the STOP button is pressed"), once per channel.
* `sid_sound_machine_cycle_based()` (`sid.c:1236-1272`): HW engines return 0, so the sound system uses the sample-based path with `clkstep`.
* `sid_sound_machine_channels()` (`sid.c:1274`) returns `SidStereo + 1`.

### 2.3 `set_sound_func()` (`sid.c:1283-1342`)
```c
sid_read_func = sid_read_off; sid_store_func = sid_write_off; sid_dump_func = NULL;
if (sid_enable) {      /* == "Sound" resource (playback enabled) */
    ... FASTSID/RESID/RESIDFP -> sound_read/sound_store/sound_dump
#ifdef HAVE_HARDSID
    if (sid_engine_type == SID_ENGINE_HARDSID) { sid_read_func = hardsid_read; sid_store_func = hardsid_store; sid_dump_func = NULL; }
#endif
#ifdef HAVE_USBSID
    if (sid_engine_type == SID_ENGINE_USBSID)  { sid_read_func = usbsid_read;  sid_store_func = usbsid_store;  sid_dump_func = NULL; }
#endif
}
```
**Consequence:** with `Sound=0` (`sid_sound_machine_enable(0)`, called from `sound.c:607 set_playback_enabled` → `c64sound.c:557 sound_machine_enable`),
writes stop reaching the hardware, so the chip keeps whatever note it was playing. The new engine should silence on disable and write the registers back on enable.

### 2.4 `sid_engine_set(engine)` (`sid.c:1351-1408`) — device open/close on engine change
```c
#ifdef HAVE_USBSID
    if (engine == SID_ENGINE_USBSID && sid_engine_type != SID_ENGINE_USBSID) {
        if (usbsid_open() < 0) return -1;     /* failure makes the resource set fail */
    }
    if (engine != SID_ENGINE_USBSID && sid_engine_type == SID_ENGINE_USBSID) {
        usbsid_close();
    }
#endif
    sid_engine_type = engine;
    set_sound_func();
    return 0;
```
It is called from `set_sid_engine()` (resource setter, `sid-resources.c:167`) and from `sid_set_enable()` (`sid-resources.c:544-568`).
**Startup:** loading `SidEngine` from vicerc runs this, so the HW device opens during resource init, before sound init.
**If open fails, `SidEngine` stays at its old or default value.** With `SaveResourcesOnExit`, the user's engine choice is then lost when the unit was unplugged at startup.

### 2.5 `sid_set_machine_parameter(clock_rate)` (`sid.c:1432-1443`)
It calls `catweaselmkiii_`, `hardsid_` (empty body, `hardsid.c:122`) and `usbsid_set_machine_parameter(clock_rate)`, **for all compiled engines whatever the selection**.
Call sites: `c64.c:1435`, `c128.c:1369`, `scpu64.c:1089`, `vsid.c:417`, `vic20.c:1187`, `pet.c:894`, `c64dtv.c:917`, all inside `machine_change_timing()`.
**Not called** by `plus4/plus4.c` (`machine_change_timing` at 1000), `cbm2/cbm2.c:889` or `cbm2/cbm5x0.c:925`.
Ordering: on c64 `machine_change_timing()` runs from `set_sync_factor()` (`c64-resources.c:379-405`, `MachineVideoStandard`) inside `c64_resources_init()`,
which precedes `sid_resources_init()` (`c64.c:~801`). So it can run before any engine is opened.
USBSID's driver drops the value when it is not open (`usbsid_drv_set_machine_parameter` checks `use_us_device`) and never reapplies it on open.

### 2.6 Snapshot glue
`sid_state_read/write(channel, sid_snapshot_state_t*)` (`sid.c:1411-1430`) go through `sid_engine.state_*`, which is the software path only.
HW engines are handled in `sid-snapshot.c` (§5).

---

## 3. `src/sid/sid-resources.c`

* Includes (`:34-49`): `hardsid.h` (always), `parsid.h` (under ifdef), `usbsid.h` under `#ifdef HAVE_USBSID`.
* Statics (`:110-120`): `sid_engine`, `sid_hardsid_main`, `sid_hardsid_right`, `sid_usbsid_{readmode,audiomode,buffsize,diffsize}`.
* `set_sid_engine(val)` (`:122-179`): maps `SID_ENGINE_DEFAULT` → RESIDFP, then RESID, then FASTSID; a `switch` whitelists the compiled engines (`case SID_ENGINE_USBSID:` under `#ifdef HAVE_USBSID`, `:159-161`).
  Anything else returns -1. It calls `sid_engine_set()`, stores `sid_engine`, and sets `sound_state_changed = 1`, which causes a full sound close and reopen at the next `sound_flush()`.
* HardSID resources (`:636-645`), **registered only if `hardsid_available()`** (`:720-726`). This probes or opens the device at resource registration time.
  If no unit is present, the resources do not exist and any vicerc entry gives "unknown resource":
  ```c
  { "SidHardSIDMain",  0, RES_EVENT_STRICT, (resource_value_t)0, &sid_hardsid_main,  set_sid_hardsid_main,  NULL },
  { "SidHardSIDRight", 1, RES_EVENT_NO,     NULL,               &sid_hardsid_right, set_sid_hardsid_right, NULL },
  ```
  The setters call `hardsid_set_device(chipno 0/1, device)` (`:488-504`).
* USBSID resources (`:647-659`) are **registered unconditionally** (`:728-732`):
  ```c
  { "SidUSBSIDReadMode",   0,    RES_EVENT_NO, NULL, &sid_usbsid_readmode,  set_sid_usbsid_readmode,  NULL },
  { "SidUSBSIDAudioMode",  0,    RES_EVENT_NO, NULL, &sid_usbsid_audiomode, set_sid_usbsid_audiomode, NULL },
  { "SidUSBSIDDiffSize",   64,   RES_EVENT_NO, NULL, &sid_usbsid_diffsize,  set_sid_usbsid_diffsize,  NULL },
  { "SidUSBSIDBufferSize", 8192, RES_EVENT_NO, NULL, &sid_usbsid_buffsize,  set_sid_usbsid_buffsize,  NULL },
  ```
  The setters (`:506-538`) push the value into the driver right away and **do no validation**. The setters run on the **UI thread with the mainlock held**
  (GTK signal handlers are wrapped by `vice_locking_g_signal_connect`, `arch/gtk3/vice_gtk3_locking.c`), so the emulation thread is parked but it is not the vice thread.
* **Naming convention:** every existing resource is prefixed `Sid...` (`SidHardSIDMain`, `SidUSBSIDReadMode`, `SidResidSampling`).
  The planned `HardSIDUSB*` breaks this convention. Upstream style would be `SidHardSIDUSB...`, for example `SidHardSIDUSBSocket1..10`, `SidHardSIDUSBPitch`,
  `SidHardSIDUSBTiming` and `SidHardSIDUSBLatency`. **Decision needed.**
* `RES_EVENT_*`: hardware settings use `RES_EVENT_NO` (not recorded in event history or netplay). `SidEngine` is `RES_EVENT_STRICT`.
* `sid_common_resources_init()` (`:693-735`) patches `common_resources_int[0]` (SidEngine) and `[2]` (SidModel) factory values. **The positions are hardcoded** ("CAUTION" comments `:612,630`).
  Do not insert entries before them.
* `sid_set_model` / `sid_chip_model` (`:251-322`): `SidModel` and `Sid2Model..Sid10Model` (registered per chip, `:668-691`, with `SID_MODEL_SAME_AS_FIRST = -1`).
  HW engines ignore them today. `sid_get_chip_model(chipno)` (`:277-284`) could drive an "auto socket by model" feature.
* `sid_set_enable(value)` (`:541-569`, **only `#ifdef HAVE_RESID`**) is called by the SID carts of plus4/vic20/pet:
  ```c
  #ifdef HAVE_FASTSID
      if (val) { sid_engine_set(SID_ENGINE_FASTSID); } else
  #endif
  #ifdef HAVE_USBSID
      if (val) { sid_engine_set(SID_ENGINE_USBSID); } else      /* <-- added by de510b20c7 */
  #endif
      { sid_engine_set(sid_engine); }
  ```
  **Upstream bug:** in a default build (FastSID off) with libusb, enabling a SID cart in xplus4/xvic/xpet forces the **USBSID** engine while `SidEngine` still holds the user's engine.
  Do **not** add a branch for our engine. The `else { sid_engine_set(sid_engine); }` path already reopens the configured engine.
* Engine list for the UIs (`:762-917`): `static sid_engine_model_t *sid_engine_model_list[22]` (currently at most 13 entries used, room for ours).
  The USBSID entry `{ "USBSID-Pico", SID_USBSID }` is added only `if (usbsid_available())` (`:907-911`). HardSID likewise checks `hardsid_available()` (`:893-897`).
  **Both GTK3 and SDL build their engine menus only from this list**, so adding an entry here is enough for selection. GTK calls it each time the settings
  dialog is built, so `*_available()` must be cheap and must not open devices.
* `sid_check_engine_model(engine, model)` (`:919-961`): HW engines (`CATWEASELMKIII, HARDSID, PARSID, USBSID`) return 0 for any model, so the new engine must be added to that `case` list.
  `sid_set_engine_model()` (`:963-973`) sets `SidEngine` and then `SidModel`.

---

## 4. `src/sid/sid-cmdline-options.c` (+ `.h`)

* `engine_match[]` (`:79-150`), exact `strcmp`, name → combined value:
  HardSID `{"768","hardsid","hard","hs"}`, USBSID `{"1792","usbsid","usbs","us"}` (`:131-136`). Proposal for ours: `{"2304","hardsidusb","hsusb"}`.
  **"hs" and "hardsid" are taken.**
* `sid_common_set_engine_model()` (`:181-207`) → `sid_set_engine_model(temp>>8, temp&0xff)`.
* `-sidenginemodel`, `-sidengine`, `-sidmodel` (`:209-240`). The help strings are built dynamically by `build_sid_cmdline_option()` (`:465-557`),
  which appends `", 1792: USBSID-Pico"` **only if `usbsid_available()`**, and `build_sid_engine_cmdline_option()` (`:559-644`), which appends `", 7: USBSID-Pico"`.
  This means **the device is probed while the command line is being registered**, which also happens for `-help`.
* HardSID options (`:294-306`): `-hardsidmain/-hardsidright <device>` → `SidHardSIDMain/Right`, registered only if `hardsid_available()` (`:727-733`) ("FIXME: options are not documented").
* USBSID options (`:308-326`), registered unconditionally (`:720-724`):
  ```c
  { "-usreadmode",  SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS, NULL, NULL, "SidUSBSIDReadMode",   NULL, "<1 or 0>", "Enable USBSID-Pico read mode (...)" },
  { "-usaudiomode", ... "SidUSBSIDAudioMode",  ... },
  { "-usdiffsize",  ... "SidUSBSIDDiffSize",   ... "<number divisable by 8>", ... },
  { "-usbuffsize",  ... "SidUSBSIDBufferSize", ... },
  ```
  For a boolean, VICE convention would be a `-foo`/`+foo` pair with `SET_RESOURCE, CMDLINE_ATTRIB_NONE, (resource_value_t)1/0`. USBSID did not follow it.
* `int us_setparam(const char*, void*)` (`:154-179`, prototype in `sid-cmdline-options.h`) is **dead code** (never referenced). Do not copy it.
* `sid_cmdline_options_init(sid_type)` (`:687-...`): the stereo/extra-SID options (`-sidextra`, `-sidNaddress`, `-sidNmodel`) are registered only for machines other than DTV/VIC20/PLUS4/PET/CBM5x0/CBM6x0.
* `sid_cmdline_options_shutdown()` frees the help strings. It is called from every machine's `machine_specific_shutdown` (c64.c:1338, c128.c:1266, vsid.c:300 and so on).

---

## 5. `src/sid/sid-snapshot.c` (+ `.h`)

* State structs (`sid-snapshot.h`):
  ```c
  /* :111 */ typedef struct sid_hs_snapshot_state_s {
      uint8_t regs[32]; uint32_t hsid_main_clk; uint32_t hsid_alarm_clk; uint32_t lastaccess_clk;
      uint32_t lastaccess_ms; uint32_t lastaccess_chipno; uint32_t chipused; uint32_t device_map[4];
  } sid_hs_snapshot_state_t;
  /* :127 */ typedef struct sid_us_snapshot_state_s {
      uint8_t regs[0x20 * 4]; CLOCK usid_main_clk; CLOCK usid_alarm_clk; uint8_t lastaccess_chipno;
  } sid_us_snapshot_state_t;
  ```
* Layout: per SID `i < SidStereo+1` there is a "simple" module `SID`/`SID2`..`SID8` (v1.6, `:141-235`: count, address, per-chip model, Sound, **SidEngine as a BYTE**, SidModel, 32 regs
  from `siddata`) and an "extended" module named `SID<ENGINE>[n]` (v1.4, `SNAP_MAJOR/MINOR_EXTENDED 1/4`, `:958-959`).
  `sid_snapshot_module_name()` (`:963-1007`) maps the engine to a string ("HARDSID", "USBSID", ...). The new engine needs a case, for example "HARDSIDUSB".
  `SNAPSHOT_MODULE_NAME_LEN` is 16 (`snapshot.h:34`), so "SIDHARDSIDUSB9" (14 characters) fits.
* HardSID writer and reader (`:812-869`): `SMW_BA(regs,32)`, `SMW_DW` ×6, `SMW_DWA(device_map,4)`. The reader accepts v1.2 with 2 map entries and v≥1.3 with 4.
  `hardsid_state_read` copies `sidbuf` → regs and then `hardsid_drv_state_read`.
* USBSID writer and reader (`:910-955`): `SMW_BA(regs, 0x20*4)`, `SMW_QW(main_clk)`, `SMW_QW(alarm_clk)`, `SMW_B(chipno)`.
  **Upstream bug:** `sid_snapshot_read_us_module()` uses the **`SMW_*` write macros** instead of `SMR_*` (`:941-946`), so loading a USBSID snapshot writes into the file
  and the state comes back as garbage. Use `SMR_*` in ours. Also, `usbsid_state_read` copies only 32 bytes into a `0x20*4` buffer and writes all 128,
  of which 96 are uninitialised stack.
* Engine dispatch: `sid_snapshot_write_module_extended()` (`:1009-1078`, `case SID_ENGINE_USBSID:` at `:1065`) and `sid_snapshot_read_module_extended()`
  (`:1080-1185`, case at `:1168`). If `intended_sid_engine != current SidEngine`, the reader skips the extended module and **replays the 32 `siddata` bytes
  through `sid_store/sid2_store..sid8_store`** (`:1093-1121`; sid9/sid10 are not handled). For an HW engine this is effectively the register write-back.
* `set_sid_engine_with_fallback()` (`:50-59`): if `SidEngine` from the snapshot cannot be set (for example our unit is absent), it falls back to **FASTSID**, which fails when FastSID is not compiled.
  After that the engine stays as it was.
* Snapshot load can move `maincpu_clk` **backwards** (USBSID handles `maincpu_clk < usid_main_clk` as a "sync reset" in `us_delay()`). Our timeline must survive clock jumps.
* `doc/snapshots-extract.sh:394-395` lists `src/sid/hardsid.c` and `src/sid/usbsid.c` under "FIXME: writes data to a (top)module". The new front-end belongs there.
  The texi snapshot section is generated from the comment tables (`/* SIDUSBSID 1.4 snapshot module format: ... */`, `:910-918`).

---

## 6. Chip numbering and multi-SID

* `chipno` = VICE SID index 0..9 (`SidStereo` 0..9 → 1..10 SIDs, `set_sid_stereo` at `sid-resources.c:203-223` checks only `0 ≤ val ≤ SOUND_SIDS_MAX-1`).
  It is forced to 0 on DTV/VIC20/PLUS4/PET/CBM5x0/CBM6x0.
* Extra SID I/O (`c64/c64sound.c:330-420`, `SIDx_CHECK_RANGE`, `machine_sid2_enable`): C64 extra SIDs anywhere in `$d400-$dfe0` (prio HIGH in `$d400-$d7e0`).
  C128 in `$d400-$d4e0` or `$d700-$dfe0` (plus `c128mem.c:d7xx_store` at `~1243`). Registered as io_sources that call `sidN_store`.
* **No engine limit is enforced.** A user can set 10 SIDs with a 2-SID engine. Engines drop `chipno >= MAX` silently (`usbsid_store`: `chipno < US_MAXSID`; `hardsid_store`: `chipno < HS_MAXSID`).
  HardSID maps chip 0/1 → device numbers through `SidHardSIDMain/Right` (`hs_dll_set_device`, `device_map[4]`). USBSID packs `addr + chipno*0x20` and leaves mapping to the device firmware.
* For us: socket resource per VICE SID (1..10, a value of 0 = "off"/unmapped, 1..4 = 4U socket). Decide what happens when two VICE SIDs map to the same socket (reject in the setter, or last one wins).
  Plan says "SID 1–8"; VICE supports **10**.
* PSID/vsid (`c64/psid.c:851-900`): tune load sets `SidStereo = sid_num-1`, `SidNAddressStart` and `SidModel/SidNModel`, then `machine_trigger_reset(POWER_CYCLE)` (`psid.c:802`, `vsid.c:428`).
  A `SidStereo` change causes `sound_state_changed` → **full `sound_close()`/`sound_open()`** → `sid_sound_machine_close()` ×N and `init()` ×N.
  With USBSID this closes and reopens the USB device on every tune change with a different SID count. **Do not tie the USB session to sound open/close.**

---

## 7. Lifecycle — when VICE calls what

| Event | Call chain | What USBSID does | HardSID (legacy) |
|---|---|---|---|
| Startup, resource registration | `sid_resources_init` → `sid_common_resources_init` | registers resources; nothing opened | `hardsid_available()` → `hardsid_open()`: **device opened** just to decide whether to register resources |
| Startup, cmdline registration | `sid_cmdline_options_init` → `build_sid_*_cmdline_option` | `usbsid_available()` → `usbsid_open()`: **device opened** (and left open) | `hardsid_available()` |
| vicerc `SidEngine=N` / UI engine change | `set_sid_engine` → `sid_engine_set` | `usbsid_open()` when switching to it, `usbsid_close()` when leaving | `hardsid_open/close` |
| Timing (PAL/NTSC) | `machine_change_timing` → `sid_set_machine_parameter` and `sound_set_machine_parameter` (→ `sid_state_changed` → `sid_init()` → `sid_sound_machine_init` ×N) | `setclockrate_USBSID` if open; dropped otherwise | no-op |
| Sound open | `sound_open` → `sid_open` (`sound.c:1033`) → `sid_sound_machine_open` ×N; `sid_init` (`sound.c:1063-1100`) → `sid_sound_machine_init(psid, speed, cycles_per_sec)` ×N | `usbsid_open()` ×N, **even when another engine is active** | — |
| Sound close (any sound setting change, `SidStereo` change, `Sound=0`, exit) | `sound_close` (`sound.c:1361`) → `sid_close` → `sid_sound_machine_close` ×N | `usbsid_close()` ×N | — |
| Machine reset (soft/hard, autostart, vsid tune) | `machine_specific_reset` → `sid_reset` → `sound_reset` (`sound.c:1478-1492`) → `sid_sound_machine_reset` ×N | `usbsid_reset(true)`: reset ring buffer, reset all registers, reset device | `hardsid_reset()` is **never called** by the core (only `hs-unix-linux.c:116` on open) |
| `Sound=0/1` | `set_playback_enabled` → `sound_machine_enable` → `sid_sound_machine_enable` → `set_sound_func` | writes cut off (to `sid_write_off`) | same |
| Warp on/off | `vsync_set_warp_mode` (`vsync.c:186`) → `sound_set_warp_mode` (`sound.c:1857`) → `sound_suspend()` / `sound_resume()` | **nothing**: writes stream to the device at warp speed | nothing |
| Pause (GTK `pause_loop`, `arch/gtk3/ui.c:2662`; SDL `uipause.c:57`), monitor entry (`monitor.c:3182`), CPU jam (`machine.c:129`), snapshot dialogs (`uisnapshot.c`), netplay (`network.c`) | `sound_suspend()` (pause_loop calls it on every iteration); `sound_resume()` is called from every `sound_flush()` (`sound.c:1560`) | **nothing**: the device keeps playing its buffer and then holds the last state | nothing |
| Per raster line | `vsync_do_end_of_line` → `sound_flush()` (`vsync.c:523`) | — (uses its own alarm) | — |
| Exit | `machine_shutdown` → `sound_close()` (`machine.c:384`), before `machine_maincpu_shutdown()` | `usbsid_close()` via `sid_sound_machine_close` | **no close**: the device is left as it was |

Notes:
* `sound_suspend()` returns early when `!snddata.playdev` (`sound.c:1678`) and `sound_resume()` returns early when `!playdev` or the speed is not sensible (`<50%`, `sound.c:1712`).
  A hook for our engine must sit **before** those returns, or needs its own predicate. Alternatives: poll `vsync_get_warp_mode()` (`vsync.h:57`) and `ui_pause_active()`
  (`uiapi.h`) from the engine, or keep a wall-clock watchdog in the library thread. During pause, `sound_flush()` is **not** called (emulation is stopped), so polling from the flush path cannot detect pause.
* `sound_state_changed` (resource changes such as SidEngine, sample rate, device) → `sound_close()` at the next flush, then reopen in `sound_run_sound()`.
* GTK threading: emulation runs on the "vice thread". The UI thread holds the mainlock while it runs resource setters (`mainlock.h`; GTK signals are wrapped in `vice_gtk3_locking.c`).
  `sound_flush()` early-exits when not on the vice thread (`sound.c:1510-1514`). Our library's worker thread must synchronise only with itself and the front-end.
* Alarms: USBSID and Linux HardSID use `alarm_new(maincpu_alarm_context, "usbsid", handler, NULL)` and `alarm_set(alarm, clk)`. The handler signature is
  `static void h(CLOCK offset, void *data)`. Alarms must be destroyed before `machine_maincpu_shutdown()`. `CLOCK` is `uint64_t` (`types.h:61`), so there is no wraparound.

---

## 8. Per-machine behaviour

| Emulator | SIDs | Clock fed to HW | Notes |
|---|---|---|---|
| x64 | 1..10 | `sid_set_machine_parameter` (C64 PAL 985248 / NTSC 1022730 / NTSC-old / PAL-N) | reads use `maincpu_clk+1` |
| x64sc, xscpu64 | 1..10 | same; SCPU64 `maincpu_clk` is the 1 MHz C64 clock (`SCPU64_PAL_CYCLES_PER_SEC 985248`) | no `+1` adjustment on reads (`sid.c:269-273`) |
| x128 | 1..10 (`$d400-$d4e0`, `$d700-$dfe0`) | `sid_set_machine_parameter` (985248) | `maincpu_clk` stays 1 MHz-based in 2 MHz/Z80 mode (verify) |
| vsid | 1..10 (PSID/websid) | `vsid.c:417` | tune load: SidStereo/addresses/models change → sound close/reopen + power-cycle reset |
| x64dtv | 1 | `c64dtv.c:917` | HW engines can be selected (`sid_check_engine_model` does not check the machine) |
| xvic (SID cart `$9800`/`$9c00`) | 1 | `vic20.c:1187` (1108405 PAL) | `sidcart_sound_machine_init` uses `init_vbr(...,1125)` when `SidClock`=VIC clock → **our hook in `sid_sound_machine_init` is skipped** |
| xpet (SID cart) | 1 | `pet.c:894` (1000000) | `sid_set_enable()` on cart enable |
| xplus4 (SID cart `$fd40`/`$fe80`) | 1 | **none** (`plus4.c` does not call `sid_set_machine_parameter`); `maincpu_clk` runs at **1773447 / 1789772** | `sidcart_clock` 1 = C64 clock via `sid_sound_machine_init`, 0 = Plus4 clock via `init_vbr(...,1800/1750)`. Pitch correction must use the real `maincpu_clk` rate (from `sid_sound_machine_init` `cycles_per_sec`, or `machine_get_cycles_per_second()`) |
| xcbm5x0 | 1 (`$da00`) | **none** (`cbm5x0.c` does not call it) | CBM5x0 985248 |
| xcbm2 (6x0) | `SID_MACHINE_MAX_SID_CBM6x0 = 0` in UI terms, though the machine resets and inits the SID | **none** | |

Safest route: the engine front-end keeps `cycles_per_sec`, updated by `sid_set_machine_parameter()` **and** by `sid_sound_machine_init()`/`init_vbr()`, with
`machine_get_cycles_per_second()` as a fallback. It needs this for "pitch corrected" (machine clock → the unit's 1 MHz) and for cycles → host µs.

---

## 9. Driver layer — `src/arch/shared/hwsiddrv/`

### USBSID
* `usbsid-unixwin-drv.c` (151 lines): a thin `usbsid_drv_*` → `us_device_*` glue gated by `static int use_us_device`.
* `us-unixwin.h`: `US_MAXSID 4`, prototypes `us_device_open/close/reset(bool)/read/store`, `CLOCK us_delay(void)`, `us_set_machine_parameter`, `us_device_available`,
  `us_set_readmode/audiomode/buffsize/diffsize`, `us_restart_ringbuffer`, `us_device_state_read/write`.
* `us-unixwin-device.c` (401 lines), key points:
  * state: `sids_found` (-1 closed / 0 probing / >0 found), `readmode`, `audiomode`, `buffsize`, `diffsize`, `sid_registers[0x20*4]`, `usid_main_clk`, `usid_alarm_clk`, `usid_alarm`, `raster_rate`, `USBSIDitf usbsid`.
  * `us_device_open()` (`:134-200`): `create_USBSID()`; reads the resources **directly** (`resources_get_int("SidUSBSID...")`); `init_USBSID(usbsid, threaded, cycles)`:
    readmode 0 → `(true,true)` (thread + cycled writes, "Digitunes only play with threaded cycles"); readmode 1 → `(false,false)` (synchronous, reads allowed).
    Then `setstereo`, `alarm_new(maincpu_alarm_context,"usbsid",...)`, `getnumsids`, `us_device_reset(false)`.
  * `us_delay()` (`:257-274`): `cycles = maincpu_clk - usid_main_clk`, minus 1 for the device overhead, folded `while (cycles > 0xffff) cycles -= 0xffff` (**modulo, so long gaps are lost**). It resyncs if the clock went backwards.
  * `us_device_store()` (`:276-299`): readmode 0 → `writeringcycled_USBSID(usbsid, addr|chip<<5, val, (uint16_t)cycles)`; readmode 1 → `write_USBSID` (sync).
  * `us_device_read()` (`:222-255`): real USB read only in readmode 1, otherwise it returns the shadow register. It has `US_READ_TIMING 1` instrumentation that **logs every 20000 reads** (left enabled upstream).
  * `usbsid_alarm_handler()` (`:370-383`): every `raster_rate` cycles, if at least `raster_rate` cycles passed since the last write it calls `setflush_USBSID()` and resyncs `usid_main_clk = maincpu_clk - offset`.
  * `us_device_reset(bool)` (`:113-132`): re-arms the alarm; with `true` it resets the ring buffer, resets all registers and resets the device.
  * `us_device_close()`: `mute_USBSID`, `close_USBSID`, `alarm_destroy`.

### HardSID (legacy)
* `hardsid-win32-drv.c` → `hs-win32-dll.c` (351 lines): `LoadLibrary("HARDSID.DLL")`, `HardSID_Lock(0..3)`, a Win32 `SetTimer` 1 ms timer (`ftimerproc`)
  that `HardSID_SoftFlush`es 50 ms (`HARDSID_FLUSH_MS`) after the last access.
  `hs_dll_store()` (`:283-320`): `elapsed = (maincpu_clk - lastaccess_clk) & 0xffff`; **if > 1000 (`HARDSID_FLUSH_CYCLES`) → elapsed = 0 and flush after the write**;
  `HardSID_Write(device_map[chipno], elapsed, reg, val)`. (The `while (elapsed > 0xffff)` delay loop is dead because of the mask.) USB reads are not supported (returns 0).
  `hs_dll_reset()` (`:139-159`): AbortPlay, vol 0, `Sleep(300)`, zero regs 0..0x19, flush. `MAXSID 4`, but front-end `HS_MAXSID 2`. This is the "low latency / flush-on-gap" reference.
* `hardsid-unix-drv.c` → `hs-unix-linux.c` (needs `<linux/hardsid.h>`, `/dev/sid`, ISA/PCI only, `MAXSID 1`): an alarm every 50000 cycles (`HARDSID_DELAY_CYCLES`) sends `HSID_IOCTL_DELAY`.
  Writes are `write(fd, ((cycles&0xffff)<<16)|(addr<<8)|val)` with 0xffff delay ioctls for long gaps. That makes it cycle-exact with long-gap handling, in the kernel driver.
* `Makefile.am`: objects are added per platform (`WINDOWS_COMPILE` / `UNIX_COMPILE` / `LINUX_COMPILE` / `BEOS_COMPILE`), with `EXTRA_libhwsiddrv_a_SOURCES` and `EXTRA_DIST` lists
  and `libhwsiddrv_a_LIBADD = $(HWSIDDRIVERS)`. The USBSID objects appear in both the WINDOWS and the UNIX branch (the conditionals are mutually exclusive:
  on mingw `is_unix` is never set, `configure.ac:3422-3460`). It also adds `-I$(top_srcdir)/src/lib/libusbsiddrv` to CPPFLAGS/CXXFLAGS and, by mistake, LDFLAGS ("# TESTING").
  On macOS `UNIX_COMPILE` is true and `MACOS_COMPILE` is also available (`configure.ac:3438-3443`).

---

## 10. Timing, threads and buffers — what USBSID actually does

* **Cycle-exact:** yes, but **on the device**. Each write is `(reg, val, uint16 delta-cycles)` in a host ring buffer (`USBSID_WriteRingCycled`, `USBSID.cpp:1103`).
  The Pico firmware replays deltas with its own clock. Default ring is 8192 bytes, `diff_size` 64 (the thread drains when `RingDiff > diff_size` or on flush).
* **Thread:** one pthread per device (`_USBSID_Thread`, `USBSID.cpp:780-828`) with `pthread_cond_timedwait` and synchronous `libusb_bulk_transfer(EP_OUT)` (`:508`).
  In non-threaded mode it uses async `libusb_submit_transfer` + `libusb_handle_events_completed`. The library is C++ (`std::chrono`, pthread).
* **Flush:** a VICE alarm in `maincpu_alarm_context` at "raster rate" cycles (`getrasterrate_USBSID`) calls `setflush_USBSID()` when idle for at least one raster period.
  The library also has `USBSID_WaitForCycle()` with `steady_clock` for some sync paths (`USBSID.cpp:609,625,739`).
* **Host pacing:** none of its own. VICE's emulation pace comes from the **audio device** (the fakesid silent stream; `sound_flush` blocks until a fragment
  fits, `sound.c:1601-1645`) or the host tick when the device is not a timing source. Bursts are therefore audio-fragment sized, and the host-side jitter (fragment, often 10–20 ms) is
  absorbed by the device buffer. **There is no latency target and no drift trim.** The audio-device clock drifts against the unit's 1 MHz clock, and the USBSID buffer absorbs the drift until it under- or overflows.
  This is why our "cycle-exact timeline with latency + drift trim" mode is new ground in VICE.
* **Pitch:** USBSID sends the machine clock to the device (`setclockrate_USBSID(cycles_per_sec)`). HardSID 4U has a fixed 1 MHz per socket, so our "corrected" mode has to scale deltas on the host.
* **Warp/pause:** no handling at all (§7). In warp, all writes are queued at warp rate, which floods the ring and delays the sound by seconds after warp ends.
  On pause the device holds the last register state, so notes keep sounding. Reset (`usbsid_reset(true)`) is the only silence path.

---

## 11. Upstream defects in the USBSID/HardSID integration — do NOT replicate

1. `sid_sound_machine_init()` opens USBSID unconditionally whatever the selected engine (`sid.c:705-707`), and `sid_sound_machine_close()` closes it unconditionally (`sid.c:762-764`).
   It runs N times per sound init and close.
2. `usbsid_available()` opens the device as a side effect (`usbsid.c:135-148`) at cmdline and help time and on every engine-list rebuild. `us_device_available()` logs on every call.
3. `sid_set_enable()` forces the USBSID engine when a SID cart is enabled (`sid-resources.c:557-561`).
4. `set_sid_usbsid_audiomode()` passes `sid_usbsid_readmode` instead of the audiomode value (`sid-resources.c:518`).
5. The snapshot reader uses `SMW_*` instead of `SMR_*` (`sid-snapshot.c:941-946`). The state struct is partly uninitialised.
6. `sid_set_machine_parameter()` before open is dropped and never reapplied. Plus4 and CBM-II never call it.
7. `us_delay()` folds long gaps modulo 0xffff (`us-unixwin-device.c:269-271`). The legacy DLL masks `& 0xffff` and then zeroes gaps over 1000 cycles.
8. `--enable-usbsid` / `--disable-usbsid` is **not declared** (`enable_usbsid` is tested at `configure.ac:813,836,3075` but never declared with `VICE_ARG_ENABLE_LIST`), so passing it makes
   `VICE_ARG_LIST_CHECK` (`configure.ac:3951`, `m4/vice_args.m4`) reject the option. CI runs with `--enable-option-checking=fatal` (`build/github-actions/build-shared.sh:53`).
   The only switch is `--without-libusb` (`configure.ac:145-146`, added by `ecb9337f76`).
9. The GTK USBSID widgets' sensitivity is set only when the dialog is created (`sidsoundwidget.c:1246-1248`), not in `engine_model_changed_callback()` (`:443-...`).
10. The first commit included generated `Makefile` and `Makefile.in` in `src/lib/libusbsiddrv` (removed later in `155520eca1`). Do not commit generated files.
11. `hwsiddrv/Makefile.am` adds include paths to `AM_LDFLAGS` ("# TESTING").
12. The `us_setparam()` cmdline helper is dead code.

---

## 12. Build-system integration (template from USBSID)

### configure.ac
* Options: `VICE_ARG_ENABLE_LIST(hardsid, ...)` at `:100`, and `VICE_ARG_WITH_LIST(libusb, [--without-libusb ...])` at `:145-146`.
  **New:** `VICE_ARG_ENABLE_LIST(hardsidusb, [  --enable-hardsidusb     enable HardSID USB (4U/UPlay/Uno) support])`. It must be declared or option checking rejects it.
* Summary vars at `:465-466` (`HAVE_USBSID_SUPPORT="no "`), and `AC_CONFIG_FILES`/`AC_OUTPUT` list at `:~3636` (`src/lib/libusbsiddrv/Makefile`). The new `src/lib/libhardsidusb/Makefile` must be added there.
* Windows branch (`:780-848`): `PKG_PROG_PKG_CONFIG`; `AC_CHECK_HEADERS(libusb-1.0/libusb.h)`; `AC_CHECK_LIB(usb-1.0, libusb_init, [LIBS="-lusb-1.0 $LIBS"])`;
  `PKG_CHECK_MODULES(LIBUSB, [libusb-1.0])` → `VICE_CFLAGS/VICE_CPPFLAGS += $LIBUSB_CFLAGS`; then `AM_CONDITIONAL(HAVE_USBSID, false)` … `AC_DEFINE([HAVE_USBSID])`, `AM_CONDITIONAL(HAVE_USBSID, true)`.
  On Windows it tests `enable_usbsid` (undeclared); on Unix `with_libusb` (`:3052`). The Unix block (`:3051-3086`) lives inside `if test x"$is_unix" = "xyes"`, which **includes macOS** (`:979`).
* So libusb detection already exists and sets `HAVE_LIBUSB_SUPPORT=yes`. We can reuse it on Linux and Windows: `HAVE_HARDSIDUSB` = enable_hardsidusb and (macOS, or libusb found).
  On macOS we need `-framework IOKit -framework CoreFoundation`. The existing IOKit check for joysticks is at `:2254-2262` (`JOY_LIBS="-framework IOKit -framework CoreServices"`, only when hidmgr is enabled).
  `MAC_FRAMEWORKS` is at `:1054` (CoreText, CoreServices, AppKit, CoreGraphics). Add our own `AC_CHECK_HEADER(IOKit/usb/IOUSBLib.h)` and append to `LIBS` (or to a new subst used by our lib).
* Summary echo at `:~3796` (`"USBSID-Pico support : $HAVE_USBSID_SUPPORT"`) → add a "HardSID USB support" line.
* Note `configure.ac:2898-2917`: the legacy HardSID, ParSID and Catweasel are disabled on non-x86 CPUs. Our engine must **not** depend on that block (Apple Silicon).

### Makefiles
* `src/Makefile.am`: `noinst_HEADERS += usbsid.h` (`:271`); `if HAVE_USBSID usbsiddrv_lib = $(top_builddir)/src/lib/libusbsiddrv/libusbsiddrv.a endif` (`:573-575`);
  `driver_libs += $(usbsiddrv_lib)` (`:641-643`, after `$(hwsiddrv_lib)` so that static link order works); `vsid_libs += $(usbsiddrv_lib)` (`:688-690`);
  make rule `$(usbsiddrv_lib): cd lib/libusbsiddrv && $(MAKE)` (`:1531-1535`). Every emulator except c1541 links `$(driver_libs)` (`:740,798,861,921,981,1039,1092,1152,1211,1268`).
  vsid has its own list (`:664-686`) including `$(hwsiddrv_lib)`.
* `src/lib/Makefile.am`: `SUBDIRS = p64 linenoise-ng libzmbv md5` plus `if HAVE_USBSID SUBDIRS += libusbsiddrv endif`, and a `.PHONY` convenience target.
* `src/lib/libusbsiddrv/Makefile.am`: `noinst_LIBRARIES = libusbsiddrv.a`, objects through `libusbsiddrv_a_LIBADD` + `EXTRA_..._SOURCES` (the VICE idiom), `noinst_HEADERS`, `-Wno-unused-variable`.
  Ours is C99, so plain `libhardsidusb_a_SOURCES = ...` with per-platform transport files under `if MACOS_COMPILE` / `else` would work, as would the `LIBADD` idiom for conditional objects.
* `src/sid/Makefile.am:37`: `usbsid.c` added to `libsid_a_SOURCES`, unconditionally (the file is `#ifdef`'d inside, with a stub `usbsid_available()` returning 0 in the `#else`).
* `src/arch/shared/hwsiddrv/Makefile.am`: conditional objects + `EXTRA_libhwsiddrv_a_SOURCES` + `EXTRA_DIST` for headers (§9).
* CI: `.github/workflows/build-main-on-push.yml` and `make-release.yml` install `mingw-w64-*-libusb` and `libusb-1.0-0-dev` (`bce070a623`). macOS CI `SHARED_DEPS` includes `libusb`.
  `build/github-actions/build-shared.sh` sets the configure flags (add `--enable-hardsidusb` if it is off by default).
* Bindists: `src/arch/gtk3/make-bindist_win32.sh` collects DLLs automatically with `ntldd -R` (`:139`), so `libusb-1.0.dll` is picked up. On macOS IOKit is a system framework and nothing needs bundling.

### Other touch points
* `src/vicefeatures.c:256-261`: `{ "HAVE_USBSID", "Enable USBSID support", #ifndef HAVE_USBSID 0 }, #else 1 }, #endif`. HardSID is at `:232-238`. Add `HAVE_HARDSIDUSB`.
* `doc/vice.texi`: `SidEngine` resource list (`:13036-13039`, now "... 7: USBSID-Pico, 8: ReSIDfp"); resource `@vindex` entries in "SID resources" (`@node` `:12847`); `-sidenginemodel` value list (`:~13306-13320`);
  `-sidengine` list (`:13326-13327`); cmdline `@findex` entries in "SID options" (`@node` `:13138`); the contributors list (`:~37554`, "LouD").
  `doc/checkdoc.c` and `checkdoc.mak` cross-check texi against `-help` and `-dumpconfig`, so every resource and option needs an entry.
* `NEWS:78`: "- added support for USBSID-Pico".
* GTK resource comments (`$VICERES SidUSBSIDReadMode all`, `sidsoundwidget.c:49-53`) are scraped by documentation tools. Add `$VICERES` lines for ours.

---

## 13. UI integration

### GTK3 (`src/arch/gtk3/widgets/sidsoundwidget.c`)
* Engine selection: `sidenginemodelwidget.c` builds radio buttons from `sid_get_engine_model_list()` (`:124`). The toggle handler sets `SidEngine` + `sid_set_engine_model()` and then
  `extra_callback(engine, model)` (`:52-92`). That callback is `engine_model_changed_callback()` in `sidsoundwidget.c:443`.
* USBSID widgets (`:215-235` radio tables, `:314-321` statics, `:613-690` `create_us_switches_widget/create_us_diffsizes_widget/create_us_buffsizes_widget` built with
  `vice_gtk3_resource_check_button_new()` and `vice_gtk3_resource_radiogroup_new()`, attached in `sid_sound_widget_create()` at `:1237-1248` on grid row `row + 5`, sensitive only if the current engine is USBSID).
  There is also "/* FIXME: HardSID options are missing */" (legacy HardSID has no GTK UI).
* For ours: add widgets for socket per SID (could join the per-extra-SID row `extra_sid_widgets[n][3]`, `:331`, label/address/model), pitch, timing mode and latency.
  Update sensitivity and visibility **in `engine_model_changed_callback()` and `on_sid_count_changed()`** (`:362`).
* `mixerwidget.c:195-310` and `vsidmixerwidget.c` only react to RESID/RESIDFP. For an HW engine the reSID sliders are hidden, which is correct.

### SDL (`src/arch/sdl/menu_sid.c`)
* Engine menu built dynamically in `uisid_menu_create()` (`:1383-1410`) from `sid_get_engine_model_list()` → `custom_SidModel_callback` (`:45-66`).
* USBSID: `UI_MENU_DEFINE_TOGGLE(SidUSBSIDReadMode)` etc. (`:319-323`), radio submenus (`:325-381`), macro `VICE_SDL_USBSID_OPTIONS` (`:383-402`) inserted into **every** machine menu:
  `sid_c64_menu` (`:1037`), `sid_c128_menu` (`:1156`), `sid_cbm2_menu` (`:1180`), `sid_dtv_menu` (`:1204`), `sid_vic_menu` (`:1236`), `sid_pet_menu` (`:1289`), `sid_plus4_menu` (`:1344`).
  Do the same with `VICE_SDL_HARDSIDUSB_OPTIONS`.

---

## 14. Complete list of files touched by the USBSID work (checklist)

**de510b20c7 "added support for USBSID-Pico" (32 files):**
1. `vice/configure.ac`: libusb detection (Windows and Unix), `HAVE_USBSID` define and conditional, `AC_OUTPUT` Makefile, summary line
2. `vice/doc/vice.texi`: SidEngine list, 4 resources, `-sidenginemodel`/`-sidengine` lists, 4 options, contributor
3. `vice/src/Makefile.am`: `usbsid.h` header, `usbsiddrv_lib`, `driver_libs`, `vsid_libs`, build rule
4. `vice/src/arch/gtk3/widgets/sidenginemodelwidget.c`: whitespace only
5. `vice/src/arch/gtk3/widgets/sidsoundwidget.c`: USBSID option widgets
6. `vice/src/arch/sdl/menu_sid.c`: USBSID option menus in all machine SID menus
7. `vice/src/arch/shared/hwsiddrv/Makefile.am`: objects, sources, include path
8. `vice/src/arch/shared/hwsiddrv/us-unixwin-device.c` (new): device layer, alarm, cycle deltas
9. `vice/src/arch/shared/hwsiddrv/us-unixwin.h` (new)
10. `vice/src/arch/shared/hwsiddrv/usbsid-unixwin-drv.c` (new): `usbsid_drv_*` glue
11. `vice/src/lib/Makefile.am`: SUBDIRS
12. `vice/src/lib/libusbsiddrv/LICENSE` (new)
13. `vice/src/lib/libusbsiddrv/Makefile` (new, generated by mistake, later removed)
14. `vice/src/lib/libusbsiddrv/Makefile.am` (new)
15. `vice/src/lib/libusbsiddrv/Makefile.in` (new, generated by mistake, later removed)
16. `vice/src/lib/libusbsiddrv/README.md` (new)
17. `vice/src/lib/libusbsiddrv/USBSID.cpp` (new)
18. `vice/src/lib/libusbsiddrv/USBSID.h` (new)
19. `vice/src/lib/libusbsiddrv/USBSIDInterface.cpp` (new): C wrapper
20. `vice/src/lib/libusbsiddrv/USBSIDInterface.h` (new)
21. `vice/src/sid/Makefile.am`: `usbsid.c`
22. `vice/src/sid/parsid.c`: comment only
23. `vice/src/sid/sid-cmdline-options.c`: engine names, options, help strings
24. `vice/src/sid/sid-cmdline-options.h`: `us_setparam` prototype (dead)
25. `vice/src/sid/sid-resources.c`: resources, engine whitelist, engine list, check_engine_model, `sid_set_enable`
26. `vice/src/sid/sid-snapshot.c`: module name, write/read
27. `vice/src/sid/sid-snapshot.h`: `sid_us_snapshot_state_t`
28. `vice/src/sid/sid.c`: include, init/close/reset hooks, cycle_based, `set_sound_func`, `sid_engine_set`, `sid_set_machine_parameter`, max sids
29. `vice/src/sid/sid.h`: `SID_ENGINE_USBSID = 7`, `SID_ENGINE_USBSID_NUM_SIDS 4`, `SID_USBSID`
30. `vice/src/sid/usbsid.c` (new): front-end
31. `vice/src/usbsid.h` (new)
32. `vice/src/vicefeatures.c`: feature entry

**Follow-ups:**
* `bce070a623` (CI): `.github/workflows/build-main-on-push.yml`, `.github/workflows/make-release.yml` (install libusb)
* `412cf320fe`: `hwsiddrv/us-unixwin-device.c`, `lib/libusbsiddrv/USBSID.{cpp,h}`, `USBSIDInterface.{cpp,h}` (driver init fix)
* `dc98f7df38`: `src/sid/usbsid.c`, `src/usbsid.h` (`usbsid_available()` prototype outside `#ifdef`, stub in `#else`)
* `df46531a02` (macOS fix): `USBSID.{cpp,h}`, `USBSIDInterface.{cpp,h}`, `src/sid/usbsid.c` (1 line)
* `f1924a5ddd`: `USBSID.cpp` (suppress startup error message, issue #2219)
* `ecb9337f76`: `configure.ac` (`--without-libusb`), `src/resid/configure.in`
* `a19679a633`: `us-unixwin-device.c`, `USBSID.{cpp,h}`, `USBSIDInterface.{cpp,h}`
* `7f2c114e52`: `us-unixwin-device.c`, `lib/libusbsiddrv/{LICENSE,Makefile.am,NOTICE.md,README.md,USBSID.cpp,USBSID.h,USBSIDInterface.*,USBSIDManagerInterface.*,USBSID_Manager.*}` (multi-board manager)
* `155520eca1`: removed generated Makefiles
* Also mentioning USBSID: `NEWS:78`, `doc/snapshots-extract.sh:395`

### Checklist mapped to the new engine (proposed names)
| # | File | Change |
|---|---|---|
| 1 | `configure.ac` | `VICE_ARG_ENABLE_LIST(hardsidusb, ...)`; `HAVE_HARDSIDUSB_SUPPORT="no "`; macOS IOKit/CoreFoundation check and link; reuse the libusb detection on Linux/Windows; `AC_DEFINE(HAVE_HARDSIDUSB)`, `AM_CONDITIONAL(HAVE_HARDSIDUSB)` (initialise it to false on all paths); `AC_OUTPUT src/lib/libhardsidusb/Makefile`; summary echo |
| 2 | `src/lib/Makefile.am` | `if HAVE_HARDSIDUSB SUBDIRS += libhardsidusb` |
| 3 | `src/lib/libhardsidusb/*` (new) | C99 library + `Makefile.am` + README + LICENSE (GPL-2.0+); IOKit transport under `MACOS_COMPILE`, libusb otherwise; no VICE headers |
| 4 | `src/Makefile.am` | `noinst_HEADERS += hardsidusb.h`; `hardsidusb_lib`; `driver_libs +=` and `vsid_libs +=` (after `hwsiddrv_lib`); build rule |
| 5 | `src/hardsidusb.h` (new) | front-end API: `hardsidusb_open/close/reset/read/store/set_machine_parameter/suspend/resume/available/state_read/state_write`; `int hardsidusb_available(void)` outside the ifdef |
| 6 | `src/sid/hardsidusb.c` (new) + `src/sid/Makefile.am` | front-end with shadow regs per VICE SID, socket map, `cycles_per_sec` cache, stub `available()` in the `#else` |
| 7 | `src/arch/shared/hwsiddrv/hsusb-drv.c` (+ `.h`) + `Makefile.am` | optional glue, or call the lib directly from the front-end. Other engines split front-end and drv, but because our lib is portable, a single layer is acceptable |
| 8 | `src/sid/sid.h` | `SID_ENGINE_HARDSIDUSB = 9` (explicit), `SID_ENGINE_HARDSIDUSB_NUM_SIDS 4`, `SID_HARDSIDUSB (… << 8)` |
| 9 | `src/sid/sid.c` | include; `set_sound_func` case; `sid_engine_set` open/close; `sid_set_machine_parameter`; `sid_sound_machine_cycle_based` case; `sid_engine_get_max_sids` case; **engine-guarded** hooks in `sid_sound_machine_init`/`init_vbr` (clock only), `sid_sound_machine_reset` (once, not ×N), `sid_sound_machine_enable` (silence/restore) |
| 10 | `src/sound.c` (or `vsync.c`/ui pause) | new: hook for suspend/resume (warp, pause, monitor, jam) placed before the `playdev` early returns, or engine-side polling plus a watchdog. **Decision** |
| 11 | `src/sid/sid-resources.c` | resources (always registered), whitelist case, engine list entry (cheap `available()` or always listed), `sid_check_engine_model` case; no `sid_set_enable` branch |
| 12 | `src/sid/sid-cmdline-options.c` | `engine_match` `{"2304","hardsidusb","hsusb"}`; help string entries (`2304: HardSID USB`, `9: HardSID USB`); options table |
| 13 | `src/sid/sid-snapshot.{c,h}` | `sid_hsusb_snapshot_state_t`; module name "HARDSIDUSB"; write/read with `SMR_*`; write-back on load |
| 14 | `src/vicefeatures.c` | `HAVE_HARDSIDUSB` entry |
| 15 | `src/arch/gtk3/widgets/sidsoundwidget.c` | widgets + `$VICERES` comments + sensitivity in `engine_model_changed_callback` |
| 16 | `src/arch/sdl/menu_sid.c` | `VICE_SDL_HARDSIDUSB_OPTIONS` in the 7 machine menus |
| 17 | `doc/vice.texi` | SidEngine list (`9: HardSID USB`), resources, options, engine-model lists, contributor/credits |
| 18 | `NEWS` | entry |
| 19 | `doc/snapshots-extract.sh` | add `src/sid/hardsidusb.c` to the FIXME list |
| 20 | `build/github-actions/build-shared.sh` (+ workflows if needed) | `--enable-hardsidusb` |
| 21 | udev rule + Zadig doc (new files, e.g. `vice/data/...` or `doc/`) | |

---

## 15. Open risks and questions for the design phase

1. **Hook for warp/pause** needs a small change outside `src/sid/` (`sound_suspend/resume` or `vsync_set_warp_mode` + `ui_pause_*`). Without it there is no reliable pause detection, because `sound_flush` stops during pause.
2. **Device lifetime vs sound open/close:** open on `sid_engine_set`. Do not close on `sid_sound_machine_close` (it runs ×N on every sound reconfiguration and vsid tune change). Shutdown needs an explicit close; `machine_shutdown` → `sound_close()` is the only existing path.
   Either detect the final close (`archdep_is_exiting()`), or add a `sid_engine_shutdown()` call.
3. **Engine open failure semantics:** if `sid_engine_set` returns -1 when the unit is missing, the `SidEngine` choice is lost from vicerc. The plan says "reopen at next reset or settings change", so open should succeed (with a warning) and retry later.
4. **Clock source:** Plus4 and CBM-II never call `sid_set_machine_parameter`; the Plus4 `maincpu_clk` is 1.77 MHz; the VIC20/Plus4 native-clock path uses `init_vbr`. Calls may come before open. Cache the value and use `sid_sound_machine_init` and `machine_get_cycles_per_second()` too.
5. **Clock discontinuities:** snapshot load (backwards), reset, and possibly netplay/event-history rewind. The timeline must resync and not stall.
6. **Read semantics:** `sid_read_chip` calls the engine for $1b/$1c (OSC3/ENV3) and $00-$18 (write-only, legacy returns shadow). Real reads over USB are not possible on the 4U (the legacy DLL returns 0 on USB).
   Return the shadow, or emulate $1b/$1c like `sid_read_off` (`maincpu_clk & 0xff`). Some tunes or detection routines read $1b.
7. **RMW double writes** at clk-1 and clk reach the engine, and the timeline must keep their order. Two writes in the same or adjacent cycles: check the 4U minimum write spacing (flipSID docs).
8. **`SidStereo` is not limited by engine** (up to 10 SIDs). The socket mapping must drop or merge extras. Decide behaviour for duplicate socket assignments. The plan's "1–8" should be "1–10".
9. **`Sound=0`** silently disconnects writes (`set_sound_func`), so a silence and resync hook is needed in `sid_sound_machine_enable()`.
10. **Resource naming:** VICE uses `Sid...` prefixes, so `SidHardSIDUSB*` is preferable to the planned `HardSIDUSB*`. Engine cmdline names must avoid `hs` and `hardsid`.
11. **Coexistence with the legacy HardSID engine on Windows:** both can be compiled. `hardsid_available()` loads `HARDSID.DLL` at startup. With WinUSB bound by Zadig the DLL will not see the unit, and vice versa. Both engines should log a clear hint.
12. **Threading:** resource setters run on the UI thread under the mainlock, and the emulation writes on the vice thread. The library worker thread must have its own lock or a lock-free queue. Do not call VICE APIs (log, resources) from the worker thread.
13. **`--enable-hardsidusb` default:** decide on or off. CI uses `--enable-option-checking=fatal`, so the option must be declared with `VICE_ARG_ENABLE_LIST`.
14. **macOS link flags:** IOKit/CoreFoundation are not linked by default unless hidmgr is on. Add them explicitly when `HAVE_HARDSIDUSB` is set on macOS.
