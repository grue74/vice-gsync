# 03: VICE UI, command line and documentation surface for SID engine settings

Tree: `/Users/nimda/projects/vice-hardsid-libusb/vice` (branch `hardsid-usb`, HEAD `c99863fe97`, trunk base `83095dcbf3`). Read only; nothing was modified.
All paths below are relative to `vice/` unless absolute.

---

## 0. Key facts up front

1. **The engine list is not UI code.** GTK3 and SDL2 both build their engine/model selector from
   `sid_get_engine_model_list()` in `src/sid/sid-resources.c:864`. To add a "HardSID USB" entry you
   add a `sid_engine_model_t` table there. Neither UI needs a per-engine change to *select* the engine.
2. **Per-engine options are hand-written in each UI.** GTK3: `src/arch/gtk3/widgets/sidsoundwidget.c`
   (USBSID is the only hardware engine that has options; HardSID has a `/* FIXME: HardSID options are missing */`
   at line 1235). SDL2: `src/arch/sdl/menu_sid.c` (the `VICE_SDL_USBSID_OPTIONS` macro, pasted into all 7 machine SID menus).
3. **There are no SID uiactions.** `src/arch/shared/uiactions.h` has only `ACTION_PSID_*` (vsid transport) and
   the settings-dialog actions. No hotkey work is needed.
4. **VICE supports 10 SIDs, not 8.** `SOUND_SIDS_MAX 10` (`src/sound.h:121`), `SID_MACHINE_MAX_SID_C64/C128 10`
   (`src/sid/sid.h:119,121`), and resources `Sid2Model`..`Sid10Model` and `Sid2AddressStart`..`Sid10AddressStart` exist.
   So per-SID socket resources should be **1..10**, not 1..8 (or be explicitly capped, see §9).
5. **Resource naming convention: every SID resource starts with `Sid`.** Examples: `SidEngine`, `SidModel`,
   `SidHardSIDMain`, `SidHardSIDRight`, `SidUSBSIDReadMode`, `SidResid*`, `Sid%dModel`. The plan's `HardSIDUSB*` breaks
   this. The convention-following form is `SidHardSIDUSB*`. This is a decision for the user (§10).
6. **Next free engine id is 9.** The `enum` in `src/sid/sid.h:42-50` has `FASTSID=0, RESID=1, CATWEASELMKIII=2, HARDSID=3,
   PARSID=4` (and implicitly 5 and 6 for LPT2/3), `USBSID=7, RESIDFP=8`. So `SID_ENGINE_HARDSIDUSB = 9` and
   `SID_HARDSIDUSB = (SID_ENGINE_HARDSIDUSB << 8) = 2304`.
7. **Docs are machine-checked.** `doc/checkdoc.mak` and `doc/checkdoc.c` compare `-help` output and `-dumpconfig` against
   `@findex` and `@vindex` in `doc/vice.texi`. `gtk3-resources.py` compares the `$VICERES` comments in GTK sources against `@vindex`.
   Every new resource needs a `@vindex` and a `$VICERES` line. Every new option needs a `@findex`.

---

## 1. Engine identity: where "HardSID USB" must be added (core, shared by all UIs)

### 1.1 `src/sid/sid.h`
- Lines 42-50, the enum:
  ```c
  enum {
      SID_ENGINE_FASTSID = 0,
      SID_ENGINE_RESID,
      SID_ENGINE_CATWEASELMKIII,
      SID_ENGINE_HARDSID,
      SID_ENGINE_PARSID,      /* CAUTION: actually 3 engines, one per LPT */
      SID_ENGINE_USBSID = 7,
      SID_ENGINE_RESIDFP
  };
  ```
  Add `SID_ENGINE_HARDSIDUSB = 9` after `SID_ENGINE_RESIDFP`, with an explicit value so it can't drift.
- Lines 56-77: per-engine `#define SID_ENGINE_*_NUM_SIDS`. Add
  `#define SID_ENGINE_HARDSIDUSB_NUM_SIDS 4` (one 4U has 4 sockets), or 10 if several VICE SIDs may share a socket (§9).
- Lines 101-113: combined engine/model constants. Add `#define SID_HARDSIDUSB (SID_ENGINE_HARDSIDUSB << 8)`.
- Line 266: `struct sid_engine_model_s { char *name; int value; };`. Line 284: `sid_get_engine_model_list()`.

### 1.2 `src/sid/sid-resources.c`
- Lines 110-120: per-engine static resource storage (`sid_hardsid_main`, `sid_usbsid_*`). New statics go here.
- `set_sid_engine()` at lines 122-178: a `switch` whitelist of compiled-in engines. Add `#ifdef HAVE_HARDSIDUSB case SID_ENGINE_HARDSIDUSB: #endif`.
  Otherwise `SidEngine=9` is rejected with -1.
- Lines 488-538: setter functions (`set_sid_hardsid_main`, `set_sid_usbsid_*`). These are templates for the new setters.
  Note that `set_sid_usbsid_audiomode` passes `sid_usbsid_readmode` (line 518), an existing copy/paste bug. Don't copy it.
- Lines 544-567, `sid_set_enable()`: has a strange `#ifdef HAVE_USBSID` branch that forces USBSID on enable. Leave it alone,
  but don't add a HardSID USB branch there.
- Lines 611-633, `common_resources_int[]`: `SidEngine`, `SidFilters`, `SidModel` (the positions are hardcoded: `[0]` and `[2]`).
- Lines 636-645, `hardsid_resources_int[]` (`/* FIXME: resources are not documented */`):
  ```c
  { "SidHardSIDMain", 0, RES_EVENT_STRICT, (resource_value_t)0, &sid_hardsid_main, set_sid_hardsid_main, NULL },
  { "SidHardSIDRight", 1, RES_EVENT_NO, NULL, &sid_hardsid_right, set_sid_hardsid_right, NULL },
  ```
- Lines 647-659, `usbsid_resources_int[]`: `SidUSBSIDReadMode` 0, `SidUSBSIDAudioMode` 0, `SidUSBSIDDiffSize` 64,
  `SidUSBSIDBufferSize` 8192. All are `RES_EVENT_NO`.
- `sid_common_resources_init()` at line 693: HardSID resources are registered **only if `hardsid_available()`** (lines ~720-726).
  USBSID resources are registered **always** when compiled (lines ~728-732). **Recommendation: register HardSID USB resources always**
  (the USBSID pattern). With the HardSID pattern, a vicerc written with the unit plugged in gives "unknown resource" errors when
  the unit is absent, and the cmdline options disappear.
- A per-SID resource template exists at lines ~670-690 (`sid_chip_model_resources_int[]` plus `sid_chip_model_resources_init()`,
  which loops `chipno = 1 .. SOUND_SIDS_MAX-1` and calls `lib_msprintf("Sid%dModel", chipno + 1)` and `resources_register_int`).
  Copy it for the per-SID socket resources, starting at chipno 0.
- Line 763: `static sid_engine_model_t *sid_engine_model_list[22];`. There are 13 entries today plus 1 for HardSID USB, so the size is fine.
- Lines ~772-855: per-engine tables, for example:
  ```c
  #ifdef HAVE_USBSID
  static sid_engine_model_t sid_engine_models_usbsid[] = {
      { "USBSID-Pico", SID_USBSID },
      { NULL, -1 }
  };
  #endif
  ```
  Add `sid_engine_models_hardsidusb[] = { { "HardSID USB", SID_HARDSIDUSB }, { NULL, -1 } };`.
  The legacy entry is named `"HardSID"`. Use a name that clearly differs (for example "HardSID USB" or "HardSID 4U/UPlay/Uno (USB)").
- `sid_get_engine_model_list()` at lines 864-916: each hardware engine is added under `if (xxx_available())`.
  For HardSID USB, **decide whether to gate on a unit being plugged in** (§10). Note how each UI calls this function:
  - GTK3 calls it each time the SID settings page is built, so a hot-plugged unit shows up the next time the dialog opens.
  - SDL2 calls it **once** at startup (`uisid_menu_create()`, `src/arch/sdl/menu_sid.c:1383`), so a unit plugged in later never appears.
  - The cmdline help string is also built once (§2).
  If the `available()` call opens USB (USBSID's `usbsid_available()` calls `usbsid_open()`!), menu building has a side effect
  and a cost. **Recommendation:** have `hardsidusb_available()` return 1 whenever it is compiled in (or do a cheap enumeration
  that never opens the unit), and report "no unit found" at open time.
- `sid_check_engine_model()` at line 919: hardware engines accept any model (`case SID_ENGINE_HARDSID: ... return 0;`).
  Add `case SID_ENGINE_HARDSIDUSB:`. Note: choosing the engine in either UI calls `sid_set_engine_model(engine, 0)`, so
  **`SidModel` is forced to 0 (6581)**, because the list value is `engine<<8 | 0`. That is harmless for hardware, but SidModel
  then says nothing about the real chip (relevant to vsid auto socket selection, §6).
- `sid_set_engine_model()` at line 963 sets `SidEngine` then `SidModel`.

### 1.3 `src/sid/sid.c` (engine plumbing, listed here because the UI depends on it)
- Lines 1239-1270 (switch in the engine hook selection), 1288-1345 (`sid_read_func`/`sid_store_func` per engine),
  `sid_engine_set()` at 1351-1405 (open/close on engine change; `if (xxx_open() < 0) return -1;`),
  1434-1442 (`*_set_machine_parameter(clock_rate)`), and `sid_engine_get_max_sids()` at 1455-1484 (add a case, otherwise it returns -1).
- `sid_engine_get_max_sids()` and `sid_machine_engine_get_max_sids()` are **not used by any UI**. The GTK "Extra SIDs" spin
  always allows up to `SOUND_SIDS_MAX-1` (sidsoundwidget.c:695-725). Nothing in the UI stops the user from setting 9 extra SIDs on a 4-socket unit.

### 1.4 `src/vicefeatures.c` (feature list, shown by `-features` and GTK "Compile time features")
Lines 231-261 hold the hardware SID entries. Add:
```c
/* (all) */
    { "HAVE_HARDSIDUSB", "Support for HardSID USB (4U, UPlay, Uno) without a vendor driver.",
#ifndef HAVE_HARDSIDUSB
        0 },
#else
        1 },
#endif
```
GTK `src/arch/gtk3/uicompiletimefeatures.c:124-127` reads `vice_get_feature_list()`, so the GTK page needs no change.

---

## 2. Command line (`src/sid/sid-cmdline-options.c`)

- Line 79, `engine_match[]` (names for `-sidenginemodel`): pattern
  `{ "1792", SID_USBSID }, { "usbsid", ... }, { "usbs", ... }, { "us", ... }`. The HardSID entries are `"768"/"hardsid"/"hard"/"hs"`.
  Add for HardSID USB: `{ "2304", SID_HARDSIDUSB }, { "hardsidusb", ... }, { "hsusb", ... }, { "hsu", ... }`.
  The lookup is exact string compare (lines 181-207), so the aliases must not clash. `"hs"` is taken.
- Line 155, `us_setparam()`: dead code (the USBSID options are `SET_RESOURCE`). Don't copy it.
- Lines 209-224, `sidengine_cmdline_options[]`: `-sidenginemodel` (CALL_FUNCTION), `-sidengine` (SET_RESOURCE "SidEngine"),
  and `-sidmodel`. Their descriptions are filled at init from the builders below.
- Lines 294-306, `hardsid_cmdline_options[]` (`/* FIXME: options are not documented */`): `-hardsidmain`, `-hardsidright`.
- Lines 308-326, `usbsid_cmdline_options[]`: the pattern for new options:
  ```c
  { "-usreadmode", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
    NULL, NULL, "SidUSBSIDReadMode", NULL,
    "<1 or 0>", "Enable USBSID-Pico read mode (disables cycled writing & digiplay)" },
  ```
- Lines 363-388: per-SID template `sid_chip_model_cmdline_options[]` plus `sid_chip_model_cmdline_options_init()`
  (`lib_msprintf("-sid%dmodel", chipno + 1)`, `lib_msprintf("Sid%dModel", ...)`). Copy it for the per-SID socket options.
- `build_sid_cmdline_option()` at 465-557: appends `", 1792: USBSID-Pico"` under `usbsid_available()`. Add `", 2304: HardSID USB"`
  **before the ReSIDfp block** (the list is in engine-number order).
- `build_sid_engine_cmdline_option()` at 559-644: appends `", 7: USBSID-Pico"` and then `", 8: ReSIDfp"`. Add `", 9: HardSID USB"` **after ReSIDfp**.
- `sid_cmdline_options_init()` at 687-783: USBSID options are registered unconditionally (`#ifdef HAVE_USBSID`). HardSID options
  only `if (hardsid_available())`. Register the new options unconditionally (to match the resources, §1.2).
- `sid_cmdline_options_shutdown()`: frees the built strings. Any per-SID strings that are allocated must be freed there.
- SIDTYPE: `sid_cmdline_options_init(SIDTYPE_SID)` is called by c64, c64sc, scpu64, c128, vsid, cbm2 and cbm5x0.
  `SIDTYPE_SIDCART` is used by plus4, vic20 and pet sidcart. `SIDTYPE_SIDDTV` is used by x64dtv. All share the same engine list.

### Proposed option set (names follow the `-hardsid*`/`-us*` precedent)
| Option | Resource (convention-following name) | Arg / values |
|---|---|---|
| `-hardsidusbdevice <location>` | `SidHardSIDUSBDevice` (string) | `""` = first unit found; else the USB location `"1-2.3"` (bus-port.port) |
| `-hardsidusbsocket1 .. -hardsidusbsocket10 <n>` | `SidHardSIDUSBSocket1..10` (int) | 1..4 = socket; 0 = not played (or "auto", §10). Default SID n -> socket n for n<=4, else 0 |
| `-hardsidusbpitch <mode>` | `SidHardSIDUSBPitch` (int) | 0 = corrected (default), 1 = raw |
| `-hardsidusbtiming <mode>` | `SidHardSIDUSBTiming` (int) | 0 = cycle exact (default?), 1 = low latency |
| `-hardsidusblatency <ms>` | `SidHardSIDUSBLatency` (int) | e.g. 10..250 ms, default from measurement (plan: 30-50) |
| optional `-hardsidusbclockppm <ppm>` | `SidHardSIDUSBClockPpm` (int) | -2000..2000, default 0 (flipSID's `clockPpm`) |

The 4U has **no USB serial string** (`/Users/nimda/projects/flipsid/src/hardsid/include/flipsid/hardsid/transport.h:129-130`:
"The 4U has no serial string, so this is all that tells two units apart"). Device selection must therefore be by **USB location**
(`UsbDeviceInfo::location()`, `"1-2.3"`, or `"1"` when no port path), with `""` meaning the first unit found, as in flipSID's `"port"` setting.
The location changes if the unit moves to another port. Document this.

Booleans could use the `-x/+x` pair style (`-sidfilters`/`+sidfilters`, `CMDLINE_ATTRIB_NONE` with `(void *)1` and `(void *)0`),
for example `-hardsidusbrawpitch/+hardsidusbrawpitch`. An int mode with a value is more future-proof and matches `-residsamp`.

---

## 3. GTK3

### 3.1 Where the SID page lives
- The settings tree in `src/arch/gtk3/uisettings.c` has a node `{ "SID", "sid", settings_soundchip_widget_create, NULL }` under Audio
  for every machine (lines 971, 1103, 1229, 1366, 1502, 1631, 1756, 1881, 2004) and in `main_nodes_vsid[]` (line 875).
  The sidcart machines also have `settings_sidcart_widget_create` (lines 806, 842, 1473).
- `src/arch/gtk3/widgets/settings_soundchip.c:42-47` just `return sid_sound_widget_create();`.
- `src/arch/gtk3/widgets/sidenginemodelwidget.c`: `GtkWidget *sid_engine_model_widget_create(void)` (lines ~95-140) builds one
  radio per `sid_get_engine_model_list()` entry, with value `(engine<<8)|model` as `GINT_TO_POINTER`. The toggle handler `on_radio_toggled`
  (lines ~55-90) calls `sid_set_engine_model()` and then `extra_callback(engine, model)`, set by
  `void sid_engine_model_widget_set_callback(void (*callback)(int, int))`. **No change is needed for a new engine.**
  Caveat: the whole widget, including `on_radio_toggled`, is compiled only `#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)`.
  With no software engine it returns an empty grid. This is fine in practice.
- `$VICERES` header comment: `SidModel all`, `SidEngine all`.

### 3.2 `src/arch/gtk3/widgets/sidsoundwidget.c` (1263 lines): the file to extend
- Lines 26-73: the `$VICERES` block. USBSID entries are at 49-53:
  ```
   * These are related to USBSID
   * $VICERES SidUSBSIDReadMode           all
  ```
  Add a "These are related to HardSID USB" block with `$VICERES SidHardSIDUSBDevice all`, `...Pitch`, `...Timing`, `...Latency`,
  `...Socket1` .. `...Socket10` (and ClockPpm if added). Use `-x64dtv -xvic -xplus4 -xpet -xcbm5x0 -xcbm2` instead of `all`
  if the resources are limited to C64/C128/vsid (§10).
- Lines 215-237, `#ifdef HAVE_USBSID`: `static const vice_gtk3_radiogroup_entry_t us_diffsizes_radio[]` and `us_buffsizes_radio[]`.
  These are templates for the pitch and timing radio tables:
  ```c
  static const vice_gtk3_radiogroup_entry_t hsusb_pitch_radio[] = {
      { "Corrected (tempo follows the emulated clock)", 0 },
      { "Raw (registers as written)", 1 },
      { NULL, -1 }
  };
  ```
- Lines 314-321: file-static widget handles (`us_switches`, `us_diffsizes`, `us_buffsizes`). Add `hsusb_grid` (or several).
- Lines 395-431, `update_filter_widgets()`: shows the ReSID/ReSIDfp sliders per engine and model with `gtk_widget_set_visible(...)`.
  It is called on SID count and model changes.
- Lines 443-558, `static void engine_model_changed_callback(int engine, int model)`: the engine-change hook. It hides and shows the
  ReSID/ReSIDfp widgets, calls `mixer_widget_sid_type_changed()` and, for vsid, `vsid_mixer_widget_update()`.
  **It never touches the USBSID widgets.** `us_*` get their sensitivity only once, at creation (lines 1245-1247:
  `gtk_widget_set_sensitive(us_switches, current_engine == SID_ENGINE_USBSID)`). Switching the engine to or from USBSID while the dialog
  is open leaves them stale (an existing upstream bug). **The new HardSID USB widgets must be updated in
  `engine_model_changed_callback()` too**, with `gtk_widget_set_visible(hsusb_grid, engine == SID_ENGINE_HARDSIDUSB)`.
  Note that this whole callback is inside the `#if defined(HAVE_FASTSID)...` block (lines 385-558).
- Lines 613-688: `create_us_switches_widget()`, `create_us_diffsizes_widget()` and `create_us_buffsizes_widget()`. Each is
  `gtk_grid_new()` + `label_helper("<b>...</b>")` + `vice_gtk3_resource_*_new(...)`. `label_helper()` is at lines 369-376.
- Lines 690-755: `create_num_sids_widget()` (`vice_gtk3_resource_spin_int_new("SidStereo", 0, max_sids - 1, 1)`, plus an
  `on_sid_count_changed` that calls `update_sid_addresses_sensitivity()`) and `create_extra_sid_widgets(int sid, GtkWidget *widgets[3])`
  (label, `vice_gtk3_resource_combo_hex_new_list("SID%dAddressStart"...)`, `vice_gtk3_resource_combo_int_new_sprintf("Sid%dModel", sid_chip_models, sid + 1)`).
- Lines 872-914, `create_sid_address_widgets()`: a table of the **extra** SIDs only (SID #2..#10), 3 columns per block, two blocks when there are more than 6.
  Socket mapping needs SID #1 too, so either:
  (a) add a 4th column "Socket" to this table plus a separate SID #1 row (this touches shared layout code and the `extra_sid_widgets[SOUND_SIDS_MAX][3]` array at line 331), or
  (b) **recommended:** a separate "HardSID USB" frame with its own table "SID #1..#N -> Socket combo", with sensitivity driven by
  `SidStereo`. Hook `on_sid_count_changed` (line 360) to update it as well.
- Lines 1091-1263, `GtkWidget *sid_sound_widget_create(void)`: layout row plan. Engine radios are at (0,0), the sampling radios at (1,0),
  "Extra SIDs" at (2,0), the address table at (0,row 1, width 3), the filter checkbox, the ReSID sliders at rows+1..+2, and the ReSIDfp
  widgets at row+1..+4. USBSID is at `row + 5`, columns 0..2 (lines 1237-1248):
  ```c
  /* FIXME: HardSID options are missing */

  #ifdef HAVE_USBSID
      us_switches = create_us_switches_widget();
      ...
      gtk_grid_attach(GTK_GRID(grid), us_switches, 0, row + 5, 1, 1);
  ```
  Put HardSID USB at `row + 6`, width 3, after `gtk_widget_show_all(grid)` call `gtk_widget_set_no_show_all()` (as the ReSID grids do),
  and set visibility at the end next to `update_filter_widgets()`.

### 3.3 GTK base widgets to use (`src/arch/gtk3/widgets/base/`)
- `vice_gtk3_resource_radiogroup_new(const char *resource, const vice_gtk3_radiogroup_entry_t *entries, GtkOrientation)`
  (resourceradiogroup.h:39): pitch and timing.
- `vice_gtk3_resource_spin_int_new(const char *resource, int lower, int upper, int step)` (resourcespinbutton.h:38): latency in ms.
  `vice_gtk3_resource_spin_int_set_fake_digits()` is available. For ppm, also a spin.
- `vice_gtk3_resource_combo_int_new_sprintf(const char *fmt, const vice_gtk3_combo_entry_int_t *entries, ...)` (resourcecombobox.h:43):
  per-SID socket, `"SidHardSIDUSBSocket%d"`. The entries type is `{ char *name; int id; }` terminated by `VICE_GTK3_COMBO_ENTRY_INT_LIST_END`.
  For a UPlay (2 sockets) or Uno (1), rebuild the entries or use `vice_gtk3_resource_combo_int_append()`.
- `vice_gtk3_resource_combo_str_new(const char *resource, NULL)` + `vice_gtk3_resource_combo_str_append(combo, id, label)` +
  `vice_gtk3_resource_combo_str_sync(combo)`: the device list, exactly the pattern of `src/arch/gtk3/widgets/settings_ethernet.c:56-115`
  (`create_driver_combo`/`create_device_combo` with `rawnet_enumadapter_open()`).
  **Gotcha:** `resourcecombobox.c:~803` says "`id` and `value` must both be non-NULL and non-empty". So `""` ("first unit found")
  can't be a combo id. Either use a sentinel value such as `"auto"` for the resource default, or hand-roll a `GtkComboBoxText` for
  this one control. Decide the resource's "auto" spelling with that in mind (§10).
  Enumeration needs a library call that lists units **without opening them**, callable while the engine is closed (and while it is
  open, without disturbing it). Add a "Refresh" button and a status line ("HardSID 4U at 1-2.3, sockets 1-4 / not found / bound to the
  vendor driver (Windows)").
- `vice_gtk3_resource_check_button_new(resource, label)`: for any boolean.
- `vice_gtk3_grid_new_spaced_with_label(column_spacing, row_spacing, label, columns)`: a framed section, as used at line 889.

### 3.4 Other GTK places that check the engine
- `src/arch/gtk3/widgets/mixerwidget.c:195-330`, `mixer_widget_sid_type_changed()`: shows the ReSID/ReSIDfp sliders only for those engines.
  A hardware engine falls through with everything hidden. **No change needed.** (Optional: hide the SID part of the mixer entirely.)
- `src/arch/gtk3/widgets/vsidmixerwidget.c:340-440`: `gtk_widget_set_sensitive(main_grid, engine == RESID || engine == RESIDFP)`.
  The grid is insensitive for hardware. **No change needed.**
- `src/arch/gtk3/widgets/Makefile.am:196` (sources) and `:374` (headers): add an entry only if a new widget file is created
  (for example `hardsidusbwidget.c`). Keeping the code inside `sidsoundwidget.c` avoids this. A separate file is cleaner given its size.
- Status bar: there is no SID engine indicator. If a "unit missing / unplugged" indicator is wanted, that is new UI (`uistatusbar.c`), not a pattern to follow.

---

## 4. SDL2 (`src/arch/sdl/menu_sid.c`, 1454 lines)

- Lines 45-65, `custom_SidModel_callback`: radio for an engine/model value. `sid_set_engine_model(selected >> 8, selected & 0xff)`.
- `uisid_menu_create()` at line 1383: builds `sid_model_menu` from `sid_get_engine_model_list()` **once** and stores it in `.data` of
  `sid_c64_menu[0]`, `sid_c128_menu[0]`, `sid_cbm2_menu[0]`, `sid_dtv_menu[0]`, `sid_vic_menu[1]`, `sid_pet_menu[1]`, `sid_plus4_menu[1]`
  (the "CAUTION: position is hardcoded" entries). The new engine appears automatically. `uisid_menu_shutdown()` is at 1444.
  It is called from each `x*_ui.c` (`x64_ui.c:280`, `x128_ui.c:285`, `vsidui.c:534`, ...).
- The ReSIDfp profile submenu uses the sentinel `.data = (ui_callback_data_t)0xdeadc0de` (line 284), patched in `uisid_menu_create()`
  by scanning each menu. Adding entries before or after it is safe, but don't reuse that sentinel value.
- Lines 319-404, `#ifdef HAVE_USBSID`: `UI_MENU_DEFINE_TOGGLE(SidUSBSIDReadMode)`, `UI_MENU_DEFINE_RADIO(SidUSBSIDDiffSize)`, radio arrays
  `us_diffsize_menu[]` and `us_buffsize_menu[]` (`MENU_ENTRY_RESOURCE_RADIO`, `.data = (ui_callback_data_t)32`), and
  `# define VICE_SDL_USBSID_OPTIONS` (4 entries: TOGGLE, TOGGLE, SUBMENU `submenu_radio_callback`, SUBMENU).
  The macro is expanded into all 7 menus: c64 1037-1039, c128 1156-1158, cbm2 1180-1182, dtv 1204-1206, vic 1236-1238, pet and plus4 similarly.
- Lines 804-838, `#define SID_MODEL_MENU(sid_nr)`: `UI_MENU_DEFINE_RADIO(Sid##sid_nr##Model)` plus a static radio array, expanded for 2..10.
  This is the template for `SID_HSUSB_SOCKET_MENU(n)` with entries "Not played" (0) and "Socket 1".."Socket 4".
- Helper macros (`src/arch/sdl/menu_common.h:72-106`): `UI_MENU_DEFINE_TOGGLE`, `_RADIO`, `_STRING` (`MENU_ENTRY_RESOURCE_STRING`, text input dialog),
  `_INT` (`MENU_ENTRY_RESOURCE_INT`, numeric text input via `sdl_ui_menu_int_helper`, menu_common.c:218), and
  `_SLIDER(resource, min, max)` (as used by ReSID). `SDL_MENU_ITEM_TITLE("...")`, `SDL_MENU_ITEM_SEPARATOR`, `SDL_MENU_LIST_END`.
- Device list: `MENU_ENTRY_DYNAMIC_SUBMENU` with a callback that fills a static `ui_menu_entry_t[]` each time it opens.
  Pattern: `src/arch/sdl/menu_ethernet.c:127-170` (`ETHERNET_DRIVER_dynmenu_callback`: enumerate, `lib_strdup` the strings, a
  "No Drivers Present" `MENU_ENTRY_TEXT` fallback, free the old strings on re-entry, `return submenu_radio_callback(activated, param);`).
  Add an "Automatic (first unit)" radio entry. A `UI_MENU_DEFINE_STRING(SidHardSIDUSBDevice)` free-text entry also works as a fallback.
- **Recommendation:** don't append 15+ items to each flat SID menu. Add one entry, `{ "HardSID USB settings", MENU_ENTRY_SUBMENU, submenu_callback, (ui_callback_data_t)hardsidusb_menu }`,
  through a `VICE_SDL_HARDSIDUSB_OPTIONS` macro. Its submenu holds: Device (dynamic), Timing (radio), Pitch (radio), Latency (INT or SLIDER),
  [Clock ppm (INT)], and "SID 1 socket".."SID 10 socket" (radio submenus).
- Where the SID menus are reached: `menu_c64model.c:211-216,358-362,442,613` (C64 and SCPU "SID settings", with the custom callback that shows
  the current model from `sid_c64_menu[0].data`), `menu_c128hw.c:268-272` (`sid_c128_menu`), and `vsidui.c:413-417` (`sid_c64_menu`).

---

## 5. Machines: which emulators see the engine
- The engine list is global (`sid_get_engine_model_list()` filters only on `HAVE_*`, `*_available()` and DTV for ReSID-DTV).
  So "HardSID USB" would appear in xvic, xplus4 and xpet (SID cart), xcbm2/xcbm5x0 and x64dtv too, unless filtered by `machine_class`
  in `sid_get_engine_model_list()` (the DTV precedent at line ~868: `if (machine_class == VICE_MACHINE_C64DTV)`).
- The user asked for C64/C128. x64, x64sc, xscpu64, x128 and vsid share `sid_c64_menu`/`sid_c128_menu`, `SIDTYPE_SID` and the "C64/128-specific" texi node.
  Decide whether to (a) allow all machines (the engine is clock-agnostic if pitch correction uses the machine clock, which is cheap to support),
  or (b) restrict to the C64 family, C128 and vsid. With (b), register the resources only for those machines too, and use the `$VICERES` emu lists.

---

## 6. VSID
- GTK: `main_nodes_vsid[]` "SID" -> same `sid_sound_widget_create()`. Nothing vsid-specific is needed beyond the mixer note (§3.4).
  `engine_model_changed_callback` already calls `vsid_mixer_widget_update()`.
- SDL: `vsidui.c:413-417` "SID settings" -> `sid_c64_menu`. The new macro or submenu appears there automatically.
- **Tune-driven SID setup**, `src/c64/psid.c:848-905`: at each tune load vsid sets `SidStereo = sid_num-1`, `Sid%dAddressStart`,
  and, unless `PSIDKeepEnv`, `SidModel` and `Sid%dModel` from the header (6581/8580/unknown -> SAME_AS_FIRST).
  Consequences for HardSID USB:
  1. 2SID/3SID tunes raise `SidStereo` to 1 or 2. The socket mapping must already cover SID #2/#3 (the default SID n -> socket n works on a 4U).
     On a UPlay (relay, one socket at a time) or an Uno, SID #2 has no socket. Define the behaviour (drop the writes, log it).
  2. The tune's model is written into `SidModel`/`SidNModel`, but a hardware socket has a fixed chip. flipSID has "Auto" (the lowest socket of
     the tune's model, from a per-socket "what chip is here" setting). This would need **per-socket chip model resources**
     (`SidHardSIDUSBSocketChip1..4`: none/6581/8580) plus a socket value "auto". It's worth asking whether v1 wants this (§10).
  3. `PSIDKeepEnv` (`ACTION_PSID_OVERRIDE_TOGGLE`, texi §VSID resources around line 18777) keeps the user's settings.
- vsid uses `SIDTYPE_SID` and `sid_resources_init()` (`src/c64/vsid.c:118,158`). The resources and options appear with no extra work.

---

## 7. Documentation

### 7.1 `doc/vice.texi`: exact nodes and anchors
- Node chain (lines): `@node C64/128-specific` 10160 -> `@node VIC-II settings, SID settings, C64 cartridges, C64/128-specific` 12347 ->
  **`@node SID settings, C64 I/O extension settings, VIC-II settings, C64/128-specific` 12763** (`@subsection SID settings`, an itemize of
  user-facing explanations with `@cindex`, then `@menu * SID resources:: * SID options:: @end menu` at 12842-12845) ->
  **`@node SID resources, SID options, SID settings, SID settings` 12847** (`@subsubsection SID resources`, `@table @code` ... `@end table` at **13135**) ->
  **`@node SID options,  , SID resources, SID settings` 13138** (`@subsubsection SID command-line options`, `@end table` at **13454**) ->
  `@node C64 I/O extension settings, C64 system ROM settings, SID settings, C64/128-specific` 13457.
- Entries to edit:
  - **13036-13039**, `@vindex SidEngine`: the list
    `(0: FastSID, 1: ReSID, 2: Catweasel MKIII, 3: HardSID, 4: ParSID Port 1, 5: ParSID Port 2, 6: ParSID Port 3, 7: USBSID-Pico, 8: ReSIDfp)`.
    Append `, 9: HardSID USB`.
  - **13303-13321**, `@findex -sidenginemodel`: add the line `HardSID USB: 2304/hardsidusb/hsusb/hsu,` after `ReSIDfp 8580 + digiboost ...`
    (the list ends with `)` on the residfp8580d line, so move the paren) or after USBSID, to keep numeric order.
  - **13323-13327**, `@findex -sidengine`: `(FastSID: 0, ReSID: 1, DTVSID: 2, HardSID: 3, ..., USBSID-Pico: 7, ReSIDfp: 8)`. Append `, HardSID USB: 9`.
    (An upstream doc bug: it says `DTVSID: 2` where the code means Catweasel. You could fix it in passing.)
  - New resources: insert before `@end table` at **13135**, after `@vindex SidUSBSIDBufferSize` (13127-13133).
  - New options: insert before `@end table` at **13454**, after `@findex -usbuffsize` (13447-13452).
  - Optional prose: add `@cindex HardSID USB` `@item` entries to the itemize in `SID settings` (12769-12840). Or, better, add a new
    `@node HardSID USB, , SID options, SID settings` (setup: macOS nothing to install; Linux udev rule `uaccess`; Windows Zadig WinUSB;
    location strings; the two timing modes; latency; pitch; the warp/pause behaviour; tested models). That needs: `@menu` 12842 gets `* HardSID USB::`,
    the `SID options` node line 13138 gets next = `HardSID USB` (`@node SID options, HardSID USB, SID resources, SID settings`), and
    the new node gets `@subsubsection HardSID USB`.
  - Mentions of `SidEngine` elsewhere (14035, 14769, 15196) are cross-references in other machine sections and don't need changes.
    Line 20827 "SID engine must be reSID" is unrelated.
  - Credits and history: line ~38058 has "Added USBSID-Pico hardware SID support." (a contributor/history list). Add a similar line if wanted.
    The plan says the documentation should state the work was done with Claude.
- **Format** (from `doc/Documentation-Howto.txt:54-120` and the surrounding entries):
  ```texinfo
  @vindex SidHardSIDUSBLatency
  @item SidHardSIDUSBLatency
  Integer specifying how far, in milliseconds, the HardSID USB unit plays behind the
  emulation in the cycle-exact timing mode (x64, x64sc, xscpu64, x128 and vsid only).
  (@code{10-250}, default 40)
  ```
  Per-SID groups use several `@vindex` lines, then `@item First` + `@itemx Rest...`, the same as `Sid2Model..Sid10Model` (13013-13033).
  Options:
  ```texinfo
  @findex -hardsidusblatency
  @item -hardsidusblatency <milliseconds>
  Set the latency of the cycle-exact timing mode (@code{SidHardSIDUSBLatency}).
  ```
  Booleans: `@findex -x, +x` / `@item -x` / `@itemx +x` / `(@code{R=1}, @code{R=0})`. Texinfo needs `@@` for `@` and `@{ @}` for braces.
- The tooling: `doc/checkdoc.mak` (`make -f checkdoc.mak full`, which runs each emu with `-help` and `-console -default -dumpconfig`) and
  `gtk3-resources.py` (the `$VICERES` regex `\$VICERES\s+(\w+)\s+(.*)` versus texi `\@vindex\s+(\w+)`).
  Every new resource needs `@vindex`, `$VICERES` and a GTK widget. Every option needs `@findex`.

### 7.2 `NEWS`
- Format: top-level `* Changes in Vice 3.10` (line 26; this is the upcoming release section, still being edited: commit `14c7442fa7`
  "Update NEWS with a few macOS things"), with `** general` (line 52) / `** C64 fixes` / ... / `** GTK fixes` (196) / `** Windows fixes` (208) /
  `** Mac fixes` (214) subsections underlined with `----------`, and `- ` bullets wrapped at about 80 columns.
- USBSID precedent at line 78, under `** general`: `- added support for USBSID-Pico`. Add under `** general`, for example:
  `- added the HardSID USB SID engine: HardSID 4U, UPlay and Uno over USB without the vendor driver (IOKit on macOS, libusb on Linux, WinUSB via Zadig on Windows)`.
  Optionally add a `** Buildsystem` note (`--enable-hardsidusb`). That section exists for 3.8 (line 324) but not yet for 3.10.

### 7.3 Man pages, readmes and other resource lists
- There are no man pages in the tree (no `*.1`).
- `doc/readmes/Readme-SDL2.txt` and `Readme-SDL.txt` don't list SID resources.
- `doc/building/*.txt` (Linux-GTK3-Howto, Windows-MinGW-GTK3-Howto, macOS-Howto, SDL-Howto) don't mention usbsid or libusb. If libusb becomes
  a dependency for Linux and Windows builds, add it to the package lists in Linux-GTK3-Howto.txt and Windows-MinGW-GTK3-Howto.txt (MSYS2
  `mingw-w64-*-libusb`). This is a build-report topic.
- There is no udev rule anywhere in `data/` or `doc/` today. A new file (for example `data/udev/99-hardsid-usb.rules` or `doc/...`) plus install
  rules would be new ground. No precedent was found for USBSID.
- `doc/snapshots-extract.sh:395` lists `#src/sid/usbsid.c` (snapshot module inventory). Add `src/sid/hardsidusb.c` if it gets a snapshot module.

---

## 8. Concrete "to add" lists

### 8.1 Engine "HardSID USB"
- [ ] `sid.h`: `SID_ENGINE_HARDSIDUSB = 9`, `SID_ENGINE_HARDSIDUSB_NUM_SIDS`, `SID_HARDSIDUSB`
- [ ] `sid-resources.c`: `set_sid_engine` case; `sid_engine_models_hardsidusb[]`; `sid_get_engine_model_list()` add (gating decision); `sid_check_engine_model` case
- [ ] `sid.c`: hook switch, read/store funcs, `sid_engine_set` open/close, machine parameter, `sid_engine_get_max_sids` case
- [ ] `sid-cmdline-options.c`: `engine_match[]` aliases `2304/hardsidusb/hsusb/hsu`; both help builders (`2304: HardSID USB`, `9: HardSID USB`)
- [ ] `vicefeatures.c`: `HAVE_HARDSIDUSB` entry
- [ ] `vice.texi` 13039, 13318ff, 13327; `NEWS` line ~78

### 8.2 Per-SID socket resources
- [ ] `SidHardSIDUSBSocket1..SidHardSIDUSBSocket10` (int, `RES_EVENT_NO`; default n for n<=4, else 0), registered in a loop like `sid_chip_model_resources_init()`
- [ ] Options `-hardsidusbsocket1..10` in a loop like `sid_chip_model_cmdline_options_init()`
- [ ] GTK: a "SID #n -> Socket" table (combo int per SID, sensitivity by `SidStereo`; entries limited to the unit's socket count when known)
- [ ] SDL: `SID_HSUSB_SOCKET_MENU(n)` radio arrays 1..10 inside the HardSID USB submenu
- [ ] texi: one grouped `@vindex`x10 / `@item`+`@itemx` entry and one grouped `@findex`x10 entry
- [ ] `$VICERES` x10 lines

### 8.3 Latency
- [ ] `SidHardSIDUSBLatency` int ms (range, e.g. 10..250; default from the hardware test, phase 8). The setter must be live-safe (the engine thread reads it) or apply at next resync
- [ ] `-hardsidusblatency <ms>`; GTK spin (`vice_gtk3_resource_spin_int_new`), insensitive in the low-latency mode; SDL `UI_MENU_DEFINE_INT` or `_SLIDER`; texi

### 8.4 Pitch mode
- [ ] `SidHardSIDUSBPitch` int 0 corrected / 1 raw; `-hardsidusbpitch`; GTK radiogroup; SDL radio submenu; texi
- [ ] optional `SidHardSIDUSBClockPpm` (-2000..2000) only if the calibration is ported (flipSID `clockPpm`, docs/hardsid-usb.md:235, 371-394)

### 8.5 Timing mode
- [ ] `SidHardSIDUSBTiming` int 0 cycle exact / 1 low latency (legacy-like, as in `arch/shared/hwsiddrv/hs-win32-dll.c`); `-hardsidusbtiming`; GTK radiogroup (toggles latency sensitivity); SDL radio; texi

### 8.6 Device selection
- [ ] `SidHardSIDUSBDevice` string, default `""` or `"auto"` (see the GTK combo gotcha, §3.3); value = USB location `"bus-port.port..."` (no serial on the 4U)
- [ ] Library API: `enumerate(list of {model, location, vid/pid, state such as "Windows vendor driver bound"})` without opening the unit
- [ ] GTK: combo (Auto + enumerated) + Refresh button + status label; SDL: `MENU_ENTRY_DYNAMIC_SUBMENU` (menu_ethernet.c pattern) + a free-text fallback
- [ ] `-hardsidusbdevice <location>`; texi with the location format explained
- [ ] Changing it while open: close and reopen (setter -> engine reopen)

---

## 9. Risks and pitfalls found
1. **10 SIDs, not 8**: the resources and UI must cover `SOUND_SIDS_MAX` = 10, or the engine must log and ignore SIDs above its limit.
   Nothing in the UI caps `SidStereo` by engine (`sid_engine_get_max_sids` is unused). With 5+ SIDs on one 4U, several SIDs must map to the
   same socket or be dropped. Define both.
2. **Naming**: `HardSIDUSB*` breaks the `Sid*` resource prefix convention. `SidHardSIDUSB*` is likely to be asked for upstream. The option
   prefix precedent is `-hardsid*` / `-us*`.
3. **Availability gating** (§1.2): following `hardsid_available()` makes resources and options disappear when the unit is unplugged
   (vicerc errors), and SDL never sees a hot-plugged unit. USBSID's `usbsid_available()` opens the device as a side effect. Don't do that.
4. **Engine-change UI refresh**: the existing USBSID widgets aren't updated on an engine change (a bug). The new widgets must hook
   `engine_model_changed_callback()`, which exists only `#if defined(HAVE_FASTSID) || ... HAVE_RESIDFP`.
5. **GTK string combo can't hold an empty id** (resourcecombobox.c ~803). This affects the default "first unit" value.
6. **SidModel is forced to 0** when a hardware engine is selected in either UI (the list value has model 0). vsid then overwrites it per tune.
   SidModel is meaningless for hardware unless the socket chips are described.
7. **Engine id 9 vs upstream**: if upstream adds another engine first, the number clashes. Keep the explicit `= 9` and rebase-check.
8. **Global engine list**: without a `machine_class` filter, the engine shows in xvic, xpet, xplus4, xcbm2 and x64dtv, and the SDL options
   macro must then go into those menus too (all 7 menus get USBSID today).
9. **The cmdline help is built once at init**, so the help text depends on `*_available()` at startup.
10. **Docs are checked by tools**: missing `@vindex`, `@findex` or `$VICERES` lines show up in `checkdoc` and `gtk3-resources.py` runs.
11. **Existing upstream doc bug**: the `-sidengine` texi list says "DTVSID: 2" (it's Catweasel), and the ParSID aliases differ from the code
    (texi `parsid1/par1/lpt1`, code `parsid/par/lpt`). Fix these only if you choose to.
12. **`set_sid_usbsid_audiomode` passes `sid_usbsid_readmode`** (sid-resources.c:518). This is an upstream bug. Don't copy the block blindly.

---

## 10. Interview questions for the user (UI and docs)
1. Resource prefix: `SidHardSIDUSB*` (VICE convention) or `HardSIDUSB*` (plan)? Option prefix: `-hardsidusb*`?
2. Engine label in the selector: "HardSID USB", "HardSID 4U/UPlay/Uno (USB)", or other? Should the legacy entry be renamed "HardSID (vendor driver)" to avoid confusion? (That would change upstream text.)
3. Should the engine always be listed when compiled in, or only when a unit is detected at startup or dialog open?
4. Which machines: only x64/x64sc/xscpu64/x128/vsid, or every emulator with a SID (VIC-20/Plus4/PET SID cart, CBM-II, DTV)?
5. SIDs beyond the unit's sockets (VICE allows 10): drop with a log line, or allow several SIDs on one socket? Should socket value 0 mean "not played"?
6. Describe the chips per socket (none/6581/8580) and offer a socket value "Auto" (tune's model, for vsid), as in flipSID? Or v1 = fixed mapping only?
7. Device selection value: USB location string (no serial exists) with "" or "auto" for the first unit. Is that acceptable? Should the GTK UI show a live device list with Refresh, or is a text entry enough?
8. Latency range and default (ms), and is changing it live required, or applied at the next resync?
9. Default timing mode: cycle exact or low latency? Should latency be hidden or greyed out in low-latency mode?
10. Port the clock ppm offset and calibration ("Measure") to VICE, or leave it out of v1?
11. Status feedback: is a log line enough for "unit not found / unplugged / Windows vendor driver bound", or do you want a GTK status bar indicator or a dialog?
12. Docs: a dedicated `@node HardSID USB` subsection (setup for macOS/Linux udev/Windows Zadig) in vice.texi, or only resource and option entries plus a separate README? Where should the udev rule file live and be installed?
13. Should the upstream doc and resource bugs found (§9 items 4, 11, 12) be fixed in this branch or left alone?
