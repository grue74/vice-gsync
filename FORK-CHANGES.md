# vice-gsync: changes to VICE in this fork

This fork (`grue74/vice-gsync`) is upstream VICE (`VICE-Team/svn-mirror`,
`main`) plus the changes below. Each section says **what** was changed and
**why**. `main` is kept as upstream `main` with these branches merged in (later
work, such as the x64 CPU turbo, is committed on `main` directly):

| Branch              | Contents                                                        |
|---------------------|-----------------------------------------------------------------|
| `gtk3-smooth-video` | DirectX smooth video, CPU turbo (x64sc), reSIDfp fix, CMake/MSVC build |
| `ultimate-uci`      | Ultimate Command Interface (UCI) emulation, netsid warp capture |
| `gpu-crt-shader`    | GPU CRT shader render filter (section 13)                       |

To update from upstream: `git fetch upstream && git merge upstream/main`.

### Topic sets in `muhmi/vice-gsync`

`muhmi/vice-gsync` `main` contains these topic commits in addition to
`grue74/vice-gsync` `main`. Topic names identify the recorded commits after their
merged branches are removed.
`python3 tools/check-fork-topics.py` (run in CI) verifies that every recorded
commit is an ancestor of the checked commit and each topic has one row. Any
fetched `origin/upstream/*` branch must also be merged and match its recorded row.

| Topic | Recorded commit | Change | Upstream |
|---|---|---|---|
| `upstream/macos-build` | `1ad5130649` | macOS build installs and selects Homebrew bison | not offered |
| `upstream/repo-hygiene` | `deeedf4155` | Ignore in-tree configure and make output | not offered |
| `upstream/ci` | `bdaaa045ed` | Lint fixes for the existing workflows, actions pinned to revisions | not offered |
| `upstream/macos-packaging` | `a2adcc9de3` | Headless ad-hoc signed GTK3 macOS bindist; slash-safe Git ref directory names | not offered |
| `upstream/macos-pacing` | `f5380dece8` | macOS OpenGL frame pacing, doubling and `VICE_PRESENT_STATS` logging | not offered |
| `upstream/metal-renderer` | `f032931212` | Native macOS Metal renderer and presentation tracer (on macos-pacing) | not offered |
| `upstream/macos-crt-selection` | `1fb38d2db1` | GPU CRT shader selects OpenGL instead of Metal (on metal-renderer) | not offered |
| `upstream/live-preferences` | `25085b95a6` | Live shader, pacing and doubling preferences (on macos-crt-selection) | not offered |
| `upstream/feature-test` | `575b014363` | `tools/gsync-feature-test.py` resource checks and guided visual captures (on live-preferences) | not offered |

---

## 1. GTK3 / DirectX: smooth video for VRR (G-Sync) and CRT beam simulation

Files: `src/arch/gtk3/directx_renderer_impl.cc/.h`, `directx_renderer.c`,
`render_queue.h`, `src/video.h`, `src/video/video-resources.c`,
`src/video/video-cmdline-options.c`,
`src/arch/gtk3/widgets/canvasrendervsyncwidget.c`

**Why:** on Windows with a G-Sync / FreeSync display, scrolling in the GTK3
build was jerky, both windowed and fullscreen. The emulator is paced by the
audio device, so frames reach the renderer in bursts (with DirectSound the
write cursor moves in ~10 ms steps, so frames arrive 10/20/30 ms apart).
Presenting each frame the moment it arrives gives an uneven picture,
especially on a variable refresh rate display, which shows every frame as
soon as it is presented.

**What:**

- **Flip model swap chain** (3 buffers, tearing allowed when VSync is off).
  The old bitblt model can't do variable refresh rate in a window or in
  borderless fullscreen.
- **Frame pacing** (VSync on): frames are presented on a steady clock at the
  emulated frame rate instead of when they arrive. The clock is only ever
  slewed, never stepped. The latency it keeps covers the worst frame arrival
  plus draw time over the last 30 s, and latency that isn't needed is
  trimmed every 5 s. GPU work is flushed before each wait.
- **Frame doubling:** each frame is presented twice when the display is at
  least 2.2x the emulated rate. This keeps a VRR display away from its
  minimum refresh rate (50 Hz PAL is close to many panels' 48 Hz floor).
- **Render queue of 4 backbuffers** on Windows, so a burst of frames isn't
  dropped.
- **CRT beam simulation (rolling scan):** each emulated frame is shown as
  several subframes, and a D3D11 pixel shader lights the rows as a simulated
  beam passes them. On a fast display this gives CRT-like motion clarity
  without the flashing of plain black frame insertion. Two settings:
  persistence (how long a row stays lit) and phosphor decay (afterglow).
- **Swap chain retry:** when no swap chain can be created (for example with
  no interactive desktop), the D3D device is kept and the swap chain is
  retried every 500 ms. Before this change everything was recreated every
  frame, which used a whole CPU core and slowed the emulator to ~0.3x.

**Settings:** Settings > Host > Display (Windows only; the other renderers
don't support them). Per-chip resources and command line options:
`<CHIP>CRTBeamSim`, `<CHIP>CRTBeamPersistence` (0-100 %, default 50),
`<CHIP>CRTBeamDecay` (0-100 %, default 25). Pacing, doubling and CRT
simulation work only with **VSync on**.

Notes: for VRR in a window, the VICE window has to be focused (Windows
composes unfocused windows at the fixed refresh rate). The `wmm` sound
driver delivers frames more evenly than `dx`, so it needs less latency.

**Linux (and other X11 systems), new and less tested:** the frame pacing and
frame doubling now also exist in the OpenGL renderer
(`src/arch/gtk3/opengl_pacing.c/.h`, used by `opengl_renderer.c`; the render
queue has 4 backbuffers on X11 and macOS). It is the same
method as on Windows, with POSIX timers; the display refresh rate comes from
GTK. Built and run under WSL (WSLg, 60 Hz, no real VSync): presents were
spread by ±0.18 ms instead of ±5.8 ms without pacing, for about 9 ms more
latency. Not yet tried on a real Linux desktop or with VRR there, so it
should work on Linux now, but isn't confirmed. VRR on Linux usually needs
fullscreen and driver/compositor support. CRT beam simulation is still
Windows only.

**macOS:** `./configure --enable-gtk3ui` selects the native Metal renderer
(`vice/src/arch/gtk3/metal_renderer_macos.m`) by default, without a backend
configure option. CPU palette and video-filter rendering feed an RGBA8 nearest
pipeline loaded from the packaged `Metal/vice.metallib`, or compiled at startup
from the installed `Metal/nearest.metal` and `Metal/generated/*.metal`. Aspect,
mirroring, clockwise rotation and backing-pixel layout are per canvas. Metal
scaling is nearest-neighbor; GL's bicubic and interlaced scaler paths are not
Metal shader modes. The GPU CRT shader (section 13) runs its afterglow,
horizontal and vertical halation blur, and screen passes on Metal. Selecting
it at startup or while running retains Metal and its pacing/doubling scheduler.
History advances once per emulated frame ID, including during frame doubling;
resizing the emulated frame or switching back from the plain picture clears it.

Metal initialization checks the device, command queue, bundled shader and
pipelines. Any initialization failure selects the existing OpenGL backend and
logs one line naming the failure and that OpenGL is used. GL/GLEW remain build
dependencies. A nil drawable is transient unavailability, not a fallback
trigger. GPU-owned uploads and callback-owned submission records outlive CPU
backbuffer reuse and canvas teardown.

The four-buffer FIFO assigns monotonically increasing frame IDs. Metal uses
the same `opengl_pacing.c` scheduler as GL, with explicit clock, nominal period
and queue capacity; GPU readiness returns to the worker with that submission's
planned, completion and draw times. Timed whole-frame presents use Mach host
seconds; no progressive frames are blended. Both Metal and OpenGL support
live frame pacing and doubling controls in Settings > Display > Host display:
`<CHIP>FramePacing` (0 = arrival, 1 = paced, default 1) and
`<CHIP>FrameDoubling` (0 = off, 1 = automatic, 2 = forced,
3 = renderer default: OpenGL automatic, Metal off; default 3).
Command-line options: `-/+VICIIframepacing`, `-VICIIframedoubling 0|1|2|3`.
Pacing and doubling require VSync and are bypassed during warp. Automatic
doubling requires a display at least 2.2 times the emulated frame rate;
forced doubling requests repeats even when the display rate is unknown.
Metal uses two drawables normally and three while frame doubling is active;
doubling on Metal requires explicitly choosing Automatic or Forced.

`VICE_PRESENT_STATS=<file>` writes Metal CSVs to `<file>.canvas<N>.csv`, with
frame/present IDs, GPU completion, actual `presentedTime` and explicit
unavailable, unpresented or unresolved statuses. Positive actual timestamps
are distinct from submit returns. The analyzer prints actual coverage and
mean new-frame interval divided by nominal; `--max-interval-ratio` makes that
comparison an acceptance check. Repeats do not count as new content and redraws
reset interval tracking.

**macOS OpenGL fallback/reference:** pacing and doubling are always included,
as on Windows DirectX and X11, with 4 backbuffers and no configure option.
Pacing and doubling run with VSync on, outside warp mode. The
wait is `mach_wait_until()` without spinning, as Apple asks of real-time
threads ([TN2169](https://developer.apple.com/library/archive/technotes/tn2169/_index.html));
the refresh rate is `NSScreen.maximumFramesPerSecond` (macOS 12+).

**Present stats, all OpenGL builds:** with `VICE_PRESENT_STATS=<file>` set,
every present is logged to `<file>` as CSV and a 5 s summary goes to the
VICE log; `src/arch/gtk3/present_stats.py <file> [<file> ...]` prints the
interval statistics and a histogram:

    VICE_PRESENT_STATS=paced.csv x64sc -VICIIvsync -autostart scroll.prg
    python3 src/arch/gtk3/present_stats.py --display-hz 144 paced.csv

Measured windowed on an M5 Pro MacBook Pro and Samsung Odyssey G70D
(3840x2160, maximum 144 Hz), VSync on, a PAL program scrolling every frame.
Three runs per build, first 10 s skipped. The historical fixed-144 Hz CSVs
retain 50.3–50.5 s each; Variable-refresh runs retain 60.1–60.3 s each.
Ranges below cover all three runs, including the fixed-rate background-load
outlier. "Arrival" is the previous default, without pacing; "paced" includes
doubling.

| Display / build | Call interval p1–p99 (ms) | Call sd (ms) | Return sd (ms) | Mean latency (ms) |
|---|---|---|---|---|
| Fixed 144 Hz / arrival | 18.87–20.96 | 0.308–0.453 | 0.704–1.017 | 1.04–1.17 |
| Fixed 144 Hz / paced | 13.89–25.63 | 0.041–1.184 | 1.034–1.689 | 3.00–4.29 |
| Variable / arrival | 18.83–21.00 | 0.367–0.439 | 0.833–0.989 | 1.11–1.21 |
| Variable / paced | 19.944–20.045 | 0.046–0.050 | 0.641–0.830 | 2.99–3.68 |
| Variable / paced, doubling disabled control | 19.944–20.334 | 0.045–0.051 | 0.578–0.792 | 3.13–3.61 |

Variable-refresh paced return intervals average 19.954–19.955 ms; their
p1–p99 envelope is 16.721–23.018 ms. They cluster near the PAL period rather
than a 13.89/20.83 ms two/three-refresh grid. Arrival-mode returns also
average near 19.95 ms, and historical fixed-rate returns were not locked to
that grid either. These are CPU-side `flushBuffer` + `glFinish` returns,
not scanout timestamps: NSOpenGL cannot establish whether the panel follows
the paced cadence. Adaptive-Sync requirements are described by
[Apple](https://support.apple.com/en-us/102144).

All retained Variable-refresh runs have zero late (>1.5 PAL frames) or dropped
frames. Pacing tightens call timing and reduces return jitter here, at the
cost of about 2 ms latency. Doubling adds one repeat per new frame but has
no demonstrated benefit in these measurements: return jitter is slightly
higher than the no-doubling control, with overlapping latency ranges. Panel
low-framerate compensation and actual motion smoothness remain unmeasured.

Display rate selects doubling, not emulation speed:
`opengl_pacing_schedule()` uses `vsync_get_refresh_frequency()` (the machine
rate, supplied by its caller) and completed-frame timestamps. `vsync_set_machine_parameter()` and
`vsync_do_end_of_line()` in `src/vsync.c` keep emulated cycles and audio
timing independent of the display. Completed-frame rates are
50.113–50.114 Hz in the fixed-rate data and 50.113–50.114 Hz with Variable
refresh, with the same 48 kHz CoreAudio configuration. The status-bar FPS
and audible output were not independently captured.

Native GPU pixel/lifetime tests and the plain-C scheduler simulation run with
`SDKROOT="$(xcrun --show-sdk-path)" make -C vice/src/arch/gtk3/tests OUT="$(tmx artifact path evidence metal-tests)" metal`.
The `check` target runs the off-platform simulation, DX/GL expected-diff check
and real-time analyzer regressions, plus the `threads` target's two-canvas
worker-replacement regression after configuring the GTK3 build.
`python3 tools/gsync-feature-test.py` checks video resources and saved settings
without a window; `--visual` guides on-screen shader, pacing and VRR checks.
`make render-check` (macOS, no window) runs the tests' `crt` target below:
the renderer and its CRT pipelines, from shader source and from the packaged
library, draw offscreen and are read back.
`make render-check-window` needs an unlocked console and opens short emulator
windows (`X64SC=` selects another fork binary such as an app bundle's
`Contents/Resources/bin/x64sc`) and
checks from logs, present statistics and `scrsh` shader captures that Metal
initialises and presents every frame in the emulator, the GPU CRT shader
captures and changes with its parameters, frame pacing waits for targets and
forced doubling repeats frames. Neither sees the display's scanout or VRR
behaviour.
`make sanitize-test` builds a headless clang ASan+UBSan x64sc under
`vice/out/sanitize` and runs C64 suites of VICE's testprogs testbench (r46514)
against it, comparing results with the testbench's upstream r45942 x64sc results.
A fork build compiled with
`CFLAGS=-DVICE_RENDERER_TEST OBJCFLAGS=-DVICE_RENDERER_TEST` supports
`bun vice/src/arch/gtk3/tests/metal_fallback.ts <binary> <installed-data>`:
each injected initialization failure must select GL and pass exact RGBA
readback through the existing GL upload/draw functions.

---

## 2. x64 and x64sc: Ultimate 64 style CPU turbo

Files: `src/c64/c64turbo.c/.h` (shared: settings, registers, IEC slowdown,
snapshot), `src/c64/c64cpusc.c` + `src/mainc64cpu.c` (x64sc CPU core),
`src/c64/c64cpu.c` (x64 CPU core), `src/dma.c/.h`, `src/c64/c64.c`,
`src/c64/c64-snapshot.c`, `src/c64/Makefile.am`,
`src/arch/gtk3/uisettings.c`, `src/arch/gtk3/widgets/settings_cputurbo.c/.h`,
`src/arch/gtk3/widgets/Makefile.am`, status bar: `src/arch/gtk3/uistatusbar.c/.h`,
`src/arch/gtk3/widgets/statusbarspeedwidget.c`,
`src/arch/gtk3/widgets/statusbarledwidget.c/.h`, `src/arch/gtk3/c64ui.c`,
`src/arch/gtk3/c64scui.c`

**Why:** to run software with only the CPU faster, as the Ultimate 64 does,
while staying as compatible as possible. Warp mode speeds up the whole
machine, so video, timers and sound speed up with it. This turbo speeds up
only the 6510. It is in both C64 emulators: x64sc for accuracy, x64 for
testing that doesn't need cycle-exact timing (x64 is about 30 % faster at
1 MHz; at high turbo speeds the two are about as fast, because most of the
time then goes into the CPU).

**What:**

- CPU speeds of 1-48 MHz, using the U64 speed table
  (1, 2, 3, 4, 5, 6, 8, 10, 12, 14, 16, 20, 24, 32, 40, 48 MHz).
- `maincpu_clk` still counts 1 MHz system cycles, so VIC-II, CIA, SID and
  drives keep their timing. Only the CPU's cycles are divided:
  - **x64sc:** an integer divisor in the per-cycle `CLK_INC`
    (`c64cpusc.c`). IRQ/NMI delays are counted in CPU cycles. Cycle exact.
  - **x64:** the x64 core adds an instruction's cycles in steps (`CLK_ADD`),
    so `c64cpu.c` accumulates them as CPU cycles and advances the system
    clock once per `TurboSpeed` of them (the same idea as the C128's 2 MHz
    mode). `REWIND_FETCH_OPCODE` (ROM traps, JAM) goes through the same
    accumulator. Not cycle exact: interrupts can be taken a couple of system
    cycles late.
- **I/O stays at 1 MHz:** an access to `$D000-$D7FF` or `$DC00-$DFFF` (when
  mapped in) waits for the next system cycle (x64sc: with BA high) and takes
  a whole system cycle, as on the U64. Colour RAM and cartridge ROM run at
  full speed.
- **Registers** (handled in the CPU's I/O path rather than in the VIC-II
  code, which is shared with xscpu64 and x128):
  - `$D031` speed index (bits 0-3), bit 7 = badlines off
  - `$D030` bit 0 = turbo on (enable-bit mode; reads back `$FE | on`)
  - `$D07A` / `$D07B` = normal speed / turbo (SuperCPU compatible)
- **Badlines off** option: the CPU keeps running while the VIC-II fetches
  (about 7 % faster). x64sc ignores BA; x64 skips the VIC-II's cycle
  stealing (`dma_maincpu_steal_disabled` in `dma.c`).
- **IEC slowdown** (a VICE-only heuristic, on by default): IEC bus activity
  drops the CPU to 1 MHz for 1000 cycles. Without it, KERNAL and
  JiffyDOS loads hang at high speeds, because their timing loops are
  CPU-timed. What counts as activity: a write to `$DD00` or `$DD02` that
  changes ATN, CLK or DATA out (bits 3-5), a read of `$DD00` that sees
  CLK or DATA in (bits 6-7) change since the last read, and any `$DD01`
  access (parallel cables). Switching the VIC-II bank through `$DD00`
  (read, change bits 0-1, write back) keeps the turbo speed while the bus is
  quiet (since 2026-12-05; before, every `$DD00` access slowed down). Once
  slowed down, other `$DD00` accesses keep it at 1 MHz for up to 20000
  cycles (about a frame) after the last line change, so a fast loader that
  reads the same bits for a while (a run of `$00` bytes) doesn't speed up in
  the middle of a block, but a loop that switches banks all the time can't
  hold the CPU at 1 MHz for ever. Measured at 48 MHz (x64 and x64sc, a loop
  counting passes per frame): read `$DD00` 3 -> 14, switch the bank 2 -> 9
  (the same as with the slowdown off), toggle CLK or ATN stays 2 (1 MHz);
  KERNAL, JiffyDOS and trap loads still work.
- Snapshot module `C64TURBO` (optional when reading, so older snapshots
  still load).

**Settings:** Settings > Machine > CPU turbo (x64 and x64sc, GTK3 only; no
SDL menu). Resources and options:

| Resource           | Option                                   | Meaning                                            |
|--------------------|------------------------------------------|----------------------------------------------------|
| `TurboMode`        | `-turbomode <0-3>`                       | 0 off, 1 manual, 2 U64 registers (`$D031`), 3 enable bit (`$D030`) |
| `TurboSpeed`       | `-turbospeed <MHz>`                      | speed in manual mode (default 4)                   |
| `TurboBadlines`    | `-turbobadlines` / `+turbobadlines`      | keep badline timing (default on)                   |
| `TurboIECSlowdown` | `-turboiecslowdown` / `+turboiecslowdown`| 1 MHz after IEC access (default on)                |

**Status bar** (x64 and x64sc): a **Turbo** tick box next to "CRT" switches
the turbo on and off. Off sets `TurboMode` to 0; on brings back the mode used
before (manual if there was none in this session). A **turbo:** LED next to
"warp:" is lit while the CPU actually runs faster than 1 MHz. It goes dark
during IEC transfers (IEC slowdown), when a program sets 1 MHz through the
registers, and in enable-bit mode until a program sets `$D030` bit 0; its
tooltip shows the speed or the reason. Clicking the LED opens Settings >
Machine > CPU turbo (like the drive LEDs' "Configure drives"); the LED
widget got a click callback for this (`statusbar_led_widget_set_click_callback()`,
clickable without toggling). Changes made in the settings dialog,
by a snapshot or from the monitor show up in both. The C64 UI init hands the
status bar a function (`c64turbo_get_state()`), so the other emulators get
neither widget.

Note: x64 isn't built by default; configure with `--enable-x64`.

Measured with a BASIC loop that counts iterations for 60 jiffies (the
results vary by about 1 % from run to run):

| Speed               | x64sc  | x64   |
|---------------------|--------|-------|
| off                 | 110-111 | 110-111 |
| 4 MHz               | 443    | 448   |
| 20 MHz (registers)  | 2304-2341 | 2319 |
| 48 MHz              | 5508-5594 | 5577 |
| 48 MHz, badlines off| 5886   | 5893  |

KERNAL (true drive), JiffyDOS and virtual-device (trap) loads work at
48 MHz with the IEC slowdown on in both emulators. Without it they fail
(a hang or ?DEVICE NOT PRESENT).
Not tested yet: other fastloaders and tape turbos. The read-back values of
the upper bits of `$D030` and of bits 4-6 of `$D031` are guesses.

---

## 3. C64: Ultimate Command Interface (UCI) emulation, for netsid

Files: `src/c64/cart/ultimate_uci.c/.h`, `src/c64/cart/c64carthooks.c`,
`src/c64/cart/Makefile.am`, `src/cartridge.h`, `src/sound.c`, `src/socket.c`,
settings page: `src/arch/gtk3/widgets/settings_ultimateuci.c/.h`,
`src/arch/gtk3/uisettings.c`, `src/arch/gtk3/widgets/Makefile.am`

**Why:** to run netsid, and other software that uses the 1541 Ultimate-II /
Ultimate 64 command interface, in VICE.

**What:**

- An I/O-only device at `$DF1C-$DF1F` (like the RTC or Digimax cartridges),
  modelled on Ultimate firmware v3.15a:
  - DOS target with an in-memory file system
  - network target with real TCP sockets on the host
  - control target (`GET_HWINFO`, `LOAD_CONFIG`)
- Resources: `UltimateUCI`, `UltimateUCILoadConfig`, `UltimateUCITempFS`,
  `UltimateUCIMAC` (default `02:55:43:49:00:01`), `UltimateUCIProduct`
  (default `Ultimate 64 Elite`). Options: `-uci` / `+uci`, `-ucimac`,
  `-uciproduct`, ...
- **Settings page:** Settings > Cartridges > Ultimate Command Interface
  (x64, x64sc, x128, xscpu64): the on/off box, product name, MAC and IP
  address (applied on Enter; an invalid address is refused and the old one
  comes back), the firmware detail switches and the socket read wait. The
  options are greyed out while the interface is off.
- `sound.c`: in warp mode, samples keep going to a file sound device (wav)
  and to the recording device, so a netsid capture made in warp mode is
  complete. Normally VICE drops sound in warp.
- Network target closer to the firmware:
  - UDP sockets (`OPEN_UDP`): one WRITE sends one datagram, one READ returns
    one; a too-long datagram is cut ("04,DATAGRAM TRUNCATED"), an empty one
    reads as 0 bytes (`-uciemptyclose`: closes the socket, as in 3.15a)
  - `READ_SOCKET` with nothing waiting stays busy up to 40 ms like the
    firmware's receive timeout, counted in C64 cycles and ended early by an
    arriving packet (`-ucireadwait <ms>`, 0 = answer at once)
  - the firmware's errno values (lwIP through newlib): refused connect 104,
    no answer 113, a broken TCP connection reports its error to the next
    READ/WRITE and then 128 (ENOTCONN), a bad handle 9
  - `-uciip ip[/netmask[/gateway]]`, `SET_IPADDR`; the address outlives a
    C64 reset, as on the Ultimate
- `socket.c`: a failed connect keeps its error code (`closesocket()` cleared
  it on Windows), and name lookups start the network first (on Windows
  `gethostbyname` failed until some socket had been opened).

---

## 4. reSIDfp: no `std::call_once`

Files: `src/lib/libresidfp/src/FilterModelConfig6581.cpp`,
`FilterModelConfig8580.cpp`

**Why:** on MinGW, `std::call_once` calls through a null pointer in
profile-instrumented (PGO) builds, so the PGO+LTO build crashed on startup.

**What:** `getInstance()` uses a function-local static instead. C++11
guarantees that it is initialised once and thread safely, so behaviour is
unchanged.

With LTO+PGO, warp speed was 13-24 % higher than a plain `-O3` build
(Karateka +13 %, a SID album +18 %, the 48 MHz turbo +24 %).

---

## 5. CMake / Visual Studio (MSVC + vcpkg) build

Files: `CMakeLists.txt`, `CMakePresets.json`, `vcpkg.json`, `build/msvc/`,
`.gitignore`, `src/arch/headless/videoarch.h`

**Why:** so VICE can be built, debugged and edited in Visual Studio. The
autotools build stays the main build.

**What:** a CMake build for x64, x64sc, x128 and xscpu64 with the SDL2 or
headless UI. vcpkg provides the dependencies, and every download is pinned
by hash. `src/arch/headless/videoarch.h` no longer has an empty struct
(that's a GCC extension that MSVC rejects). See `vice/build/msvc/README.md`
for requirements, presets and options.

---

## 6. reSIDfp: mismatched filter capacitors C1/C2

Files: `src/lib/libresidfp/src/Integrator.h`, `Integrator6581.cpp`,
`Integrator8580.cpp`, `Filter.h`, `Filter6581.h`, `Filter8580.h`, `SID.cpp/.h`,
`src/sid/residfp.cc/.h`, `src/sid/sid-resources.c`,
`src/sid/sid-cmdline-options.c`, `src/sid/sid.h`,
`src/arch/gtk3/widgets/sidsoundwidget.c`, `src/arch/gtk3/widgets/mixerwidget.c`,
`src/arch/gtk3/widgets/vsidmixerwidget.c`

**Why:** the SID filter integrates on two external capacitor pairs: C1
(CAP1A/B, lowpass integrator) and C2 (CAP2A/B, bandpass integrator). The
datasheet assumes a matched pair, but Commodore fitted 10 % ceramics (470 pF on
6581 boards, 22 nF on 8580 boards), so real boards differ. Both reSID and
reSIDfp used one value for both capacitors.

**What:**

- Each reSIDfp integrator has its own capacitor value: the charge it adds per
  cycle is scaled by 1/C (`Integrator::setCapacitor`, `charge()`).
  `SID::setFilterCapacitors(c1, c2)` sets both, for the 6581 and the 8580.
- In the linear model the cutoff goes with 1/sqrt(C1*C2) and Q with
  sqrt(C2/C1). With 10 % parts: up to about ±10 % cutoff (both caps off the
  same way) and ±10 % Q (opposite ways).
- **Live:** a change only bumps a counter; each chip picks the new values up
  before its next sound buffer. No SID re-init, so it can be changed while a
  tune plays.
- Resources `SidResidFilterC1`, `SidResidFilterC2`: deviation from nominal in
  0.1 % (-200..200 = ±20 %), for all reSIDfp chips. Options `-residfilterc1`,
  `-residfilterc2`.
- GTK3: Settings > Audio > SID, block "ReSIDfp filter capacitors C1/C2": a
  slider and an exact value per cap, a reset button, and presets **Random
  board** (two 10 % parts, normal distribution with the tolerance at 2 sigma),
  **Most resonance** (C1 -10 %, C2 +10 %), **Least resonance** and **Matched
  pair**.
- The mixer under the emulated screen (status bar) has C1 and C2 sliders too,
  shown when reSIDfp is the engine; its Reset button sets a matched pair.
- VSID's main window has a full SID panel in place of its three-slider mixer:
  engine and model, filter on/off, every filter slider of the current engine
  and model (reSID passband/gain/bias; reSIDfp curve, range, combined
  waveforms, old 2200 pF caps), C1 and C2 with the four presets, and "Reset
  sliders to defaults". It rebuilds itself when the engine or model changes.
- **6581 DAC kink:** the 6581 cutoff DAC is an R-2R ladder with a 2R/R ratio
  of 2.20 (not 2.00) and no termination, so the cutoff drops at the FC bit
  carries (255/256, 511/512, 1023/1024). Resource `SidResid6581DacRatio`
  (x1000, 1900..2600, default 2200; option `-resid6581dacratio`), applied
  live, with a "DAC kink (2R/R)" slider on the VSID panel, on the
  Settings > Audio > SID page (reSIDfp 6581 block) and in the status-bar
  mixer (reSIDfp, 6581 only; Reset sets 2.200). Measured at FC
  1016 -> 1024 (filter curve 0.25): 2.00 smooth (+1.7 %), 2.20 -12 %,
  2.40 -24 %. Library: `Dac::kinkedDac(..., ratio2R)`,
  `FilterModelConfig6581::setDacRatio`, `SID::setFilter6581DacRatio`; the
  SID filter parameters are now initialised (`new Params()`).
- **6581 snake resistor:** the long "snake" transistor beside each integrator's
  cutoff transistor (W/L 1/115, about 0.9 MOhm) carries the current when the
  cutoff transistor is nearly off, so it sets the floor of the cutoff curve.
  Resource `SidResid6581Snake` (W/L scale x1000, 250..4000, default 1000;
  option `-resid6581snake`), per chip, applied live; "Snake resistor" slider
  on the VSID panel. Measured (default curve): x0.5 / x1 / x2 / x4 give
  181 / 322 / 600 / 1113 Hz at FC 0 and 16.1 / 16.2 / 16.4 / 16.8 kHz at
  FC 1920. Library: `Integrator6581::setSnakeScale`,
  `SID::setFilter6581SnakeScale`.
- **Snake current without integer steps** (2026-12-01): the snake current
  factor (`getNormalizedCurrentFactor<13>`) was only ~18-19 and truncated to
  an integer, so the snake current moved in ~5 % steps; FilterRange (which
  sets uCox) and the snake scale changed the sound in jumps (18 -> 19
  exactly between FilterRange 459 and 460: 0.109 dB on the filter test's
  cutoff steps against 0.015 per 2 units elsewhere). Now the factor is taken
  at 2^19 (below 65536 even at uCox 40, 330 pF caps and snake x10) with a
  64-bit product, shifted back by 6 (`Integrator6581::solve`). Measured on
  the filter test: the change per FilterRange unit is even (+0.004 to
  +0.006 dB), and known changes are recovered to 0.1 unit; warp speed
  unchanged (16.2x vs 16.3x). The sound at a given setting moves by up to one
  old step, so fitted profiles are within that of their old values.
- **Resonance strength** (both models): the resonance ladder gain (1/Q) is
  divided by it. Resource `SidResidResonanceStrength` (x1000, 250..4000,
  default 1000; option `-residresonancestrength`). Measured: 8580 Q scales
  exactly (x0.5 / x2: 2.58 -> 1.28 / 5.05 at resonance 15); 6581 Q x1.33 at
  resonance 10 for x2, no effect at resonance 15 (the 6581 ladder gain is
  zero there).
- **6581 op-amp gain**: the measured op-amp curve is made steeper or flatter
  around its working point (4.54 V; end points kept). The 6581's low op-amp
  gain makes the integrators lossy and limits Q (about 1.75 at resonance 15).
  Resource `SidResid6581OpampGain` (x1000, 500..2500, default 1000; option
  `-resid6581opampgain`). Measured at resonance 15: x1.5 / x2 give Q 2.24 /
  2.49 and a peak about 4 dB higher, but the cutoff also roughly doubles at
  x2; above about x2.5 the peak drops again.
- Both rebuild tables shared by all chips of a model (about 50 ms), so VICE
  applies them on the sound side once the value has been still for 0.2 s.
  Library: `FilterModelConfig6581/8580::setResonanceStrength`,
  `FilterModelConfig6581::setOpampGain` (with `buildOpampRev` split out of
  the base constructor), `SID::setFilterResonanceStrength`,
  `SID::setFilter6581OpampGain`. Sliders for the snake, resonance strength
  and op-amp gain on the VSID panel, on Settings > Audio > SID (6581 block:
  snake, op-amp gain; both models: resonance strength) and in the status-bar
  mixer (reSIDfp only; the 6581 ones only with a 6581).
- **6581 resonance Q**: scales Q at every resonance value, 15 and 0
  included, without moving the cutoff. The Vhp->Vbp integrator runs 1/q as
  fast and the Vbp->Vlp one q times as fast; the cutoff follows the product
  of the two rates, Q their ratio (in the linear model Q ~ sqrt(C2/C1)/k).
  This is what a C2 > C1 cap mismatch does, but as a property of the chip
  model, so fits to a real chip don't have to push the board caps to
  unrealistic values. Resonance strength can't do it on the 6581: its ladder
  gain is zero at resonance 15, and it also raises the bandpass peak.
  Resource `SidResid6581ResonanceQ` (x1000, 500..2000, default 1000; option
  `-resid6581resonanceq`), per chip and live like the caps. Library:
  `Filter6581::setResonanceQ`, `SID::setFilter6581ResonanceQ` (the
  integrator capacitor clamp is widened to x0.25..x4 so caps and Q combine).
  Sliders on the VSID panel, Settings > Audio > SID and the status-bar mixer.
  Checked against three recordings of a real 6581R4 (one tune at resonance
  15, one at 0): matched caps with Q x1.106 score the same as the fitted
  C1 -10 % / C2 +10 % (3.627 vs 3.628, every tune within 0.001), and a refit
  with the caps held at 0 % found nothing better.
- **6581 wave offset**: the zero level of the 6581 waveform DAC, as a raw
  12 bit DAC input (reSIDfp default 0x380 = 896). It sets the DC level of
  the voices going into the filter and mixer, so it moves the filter
  working point (its distortion) and the level of volume register writes
  (digis, clicks). reSIDfp had `setOffset6581(0..1)` (0x380..0x580, "TODO
  determine a reasonable range") but VICE never called it. Resource
  `SidResid6581WaveOffset` (384..1792, default 896; option
  `-resid6581waveoffset`), per chip and live; `SID::setOffset6581Value`
  rebuilds the waveform DAC table only when the value changes. Sliders on
  the VSID panel, Settings > Audio > SID and the status-bar mixer; saved
  in own filter settings.
- **6581 summer spread** (distortion with several voices in the filter):
  the filter's input op-amp (the summer) has one input transistor per
  input (each filtered voice, the lowpass and the resonance feedback), and
  each conducts about (Vddt - v_k)^2. reSIDfp's summer table treats them
  as one transistor fed the average input, but sum (b - v_k)^2 =
  n (b - avg)^2 + sum (v_k - avg)^2: the spread of the inputs is missing,
  and it grows with the number of different voices in the filter.
  `Filter::spreadSummerIndex` adds it back per sample (the effective input
  vi' with (b - vi')^2 = (b - avg)^2 + strength * spread / n, then the
  existing table). Resource `SidResid6581SummerSpread` (x1000, 0..2000,
  default 0 = the classic model, bit-identical; option
  `-resid6581summerspread`), per chip and live. Found with a 6581R4
  recording of Gloria (Mitch & Dane): all three voices through the
  bandpass at resonance 15, where the real chip got 2-4 dB quieter than
  reSIDfp at a high cutoff and louder at a low one; its one-voice lowpass
  part matched already. Without the spread the fit could only follow it
  by moving the wave offset to its limit (1784), which broke the tunes
  with fewer filtered voices.
- **6581 mixer spread** (mixed filter modes, 2026-12-08): the same
  correction for the audio mixer, whose table also treats its "on" inputs
  (unrouted voices and the selected filter outputs) as one transistor.
  Applied per sample when the mixer has two or more inputs
  (`Filter::spreadIndex`, shared with the summer spread). Resource
  `SidResid6581MixerSpread` (x1000, 0..2000, default 0 = bit-identical;
  option `-resid6581mixerspread`), per chip and live; sliders next to the
  summer spread; part of the chip profiles (a profile without it sets 0).
  Found with the fork's SID test program 18 (a sawtooth through LP, BP,
  HP and their mixes, on four real 6581s): the chips mix LP+BP, LP+HP and
  all three modes quieter than the model, and their all-modes notch is
  deeper (chip 13: 10.2 dB below the parts' power sum, the model 7.9).
  "6581R4AR 3488 grue map" was refitted with it (0.45, with voice range,
  summer spread and the cutoff map; warm tunes 2.839 -> 2.721 against
  "6581R4AR 3488 grue") and approved by ear. New profile "6581 1185 grue
  map" (chip 6) refitted the same way (mixer spread 1.0; warm tunes 2.289
  -> 2.095 against "6581 1185 grue", better on 17 of 18), also approved by
  ear; the other profiles keep 0 until they are refitted.
  2026-12-09: "6581R4AR 3488 grue map" polished against period doubling.
  The model sometimes dropped Wizball's lead an octave (a half-frequency
  undertone; reported for a 6581R3 4383 at
  https://locu64.github.io/wizball-4383-report/); real chips never show it
  in test program 17. A penalty for that undertone in the fit moved the
  snake, voice range, summer spread and knots a little: warm tunes 2.721
  -> 2.691 (better on 11 of 18), Wizball's undertone bursts weaker (-20
  -> -35 dB re the lead at 11-13 s; the one at 5 s -26 -> -30, the real
  chip -60), approved by ear.
- **6581 voice range**: the swing of the voice signals at the filter
  summer and the mixer, as a multiple of reSIDfp's 1.5 V (its source says
  "FIXME should theoretically be ~3,571V"). Resource
  `SidResid6581VoiceRange` (x1000, 500..3000, default 1000; option
  `-resid6581voicerange`), shared by all chips, live (per sample, no
  tables); voice voltages are now clamped to the op-amp range so a large
  swing clips instead of wrapping around the tables. The fits want less,
  not more: x0.79. Both new settings have sliders on the VSID panel and
  Settings > Audio > SID, and are saved in own filter settings and set by
  the profiles.
- **6581 cutoff curve shape, with a graph**: nine knots that move the
  cutoff DAC voltage at FC 0, 256, ..., 1792, 2047 (linear in between, in
  mV; positive raises the cutoff there), on top of the model's curve, so
  a chip whose curve has a different shape (not just a shifted or
  stretched one) can be matched. Resources `SidResid6581CurveK0..K8`
  (-1000..1000, default 0; options `-resid6581curvek0..k8`), per chip and
  live, saved in own filter settings. Library: `Filter6581::setCurveShape`
  adds the offsets inside `FilterModelConfig6581::getDAC` (clamped below
  Vddt), so DAC ratio and curve changes keep them. The graph (VSID panel and
  Settings > Audio > SID, 6581 only) plots cutoff against FC for the
  playing chip, with and without the shape, and the knots can be dragged
  (double click = 0, "Flat" = all 0). The cutoff comes from
  `Filter6581::estimateCutoffs`: copies of the integrators get a full-level
  step at resonance 15 and the first half period of the bandpass ringing
  is timed. That matches a full-level noise measurement of the cutoff within
  about 15 %; low in the curve the 6581 cutoff also depends on the signal
  level (the ringing slows down as it decays). It is computed on the sound
  thread, 8 points per buffer, so playback is never held up for long.
  The graph also shows the reSIDfp default curve as a fixed grey line,
  and samples both sides of every cutoff DAC carry (FC 255/256, 511/512,
  ...) so the DAC kink steps show.
  The mixer under the screen doesn't get the graph (no room).
- **Slider guide**: [reSIDfp-6581-filter-guide.html](reSIDfp-6581-filter-guide.html)
  shows, with measured curves, which 6581 slider moves which part of the
  cutoff curve (snake = floor, range = everything, curve = where it opens,
  op-amp = the middle, DAC kink = the steps, knots = one spot) and why,
  which sliders leave the curve alone, and a tuning order.
- **Own filter settings** ("My settings" on the VSID panel, "My filter
  settings" on Settings > Audio > SID): save every filter value (reSID and
  reSIDfp sliders, C1/C2, DAC ratio, snake, resonance strength, op-amp gain,
  resonance Q, wave offset, curve shape, combined waveforms, old caps, filter on/off; not the engine or
  model) under a name, load it by choosing it from the list, delete it. A
  value missing from a saved setting (saved before that slider existed) is
  set to its default on loading, so a setting always sounds the same. Both places share
  one list, stored in `sidfilter-presets.txt` in the VICE configuration
  directory, one line per preset (`widgets/sidfilterpresets.c`).
- **6581 chip profiles** (Settings > Audio > SID, "ReSIDfp 6581 profile",
  and the VSID panel, "6581 profile", with reSIDfp and a 6581; one shared
  list in `widgets/sidfilterpresets.c`):
  upstream's list of 58 composer names, each of which only set the filter
  range, is replaced by full profiles: **reSIDfp default**, **6581R3**
  (fitted to F1 Simulator, Lightforce and Shades; snake resistor set by ear
  to x0.50), **6581R3 Spijkerhoek** (fitted to a 6581R1 recording of Edwin
  van Santen's Spijkerhoek alone: score 2.17 against 2.30 for 6581R3 and
  2.64 for the defaults), **6581R3 (5 tunes)** (all five 6581R1 recordings:
  F1 Simulator, Lightforce, Shades, Spijkerhoek and Martin Galway's Wizball
  #4; mean 2.76 against 3.02 for 6581R3 and 3.08 for the defaults; voice
  range x1.95, snake x2.31), **6581R3 Wizball** (Wizball alone: 3.47
  against 4.62; one voice through all three filter outputs at resonance 15.
  The recording plays 2.6 % slower than the HVSC rip at the same pitch, so
  the fit tools now find large tempo differences and stretch the
  recording's spectrogram, not its audio), **6581R4 Barbarian** (Richard
  Joseph's Barbarian #3: 2.57 against 2.85 for 6581R4; its recording's
  tempo wanders, so a tempo-mode alignment is judged on the scored first
  50 s), **6581R4** (fitted to Hard Track, Dune's K Remix
  and BMX Kidz #4), **6581R4 Hard Track** and **6581R4 Distorted**
  (a filter driven hard: Anal'ogue and Ode to C64 by Jeff, Gloria by Mitch &
  Dane; summer spread 0.73, voice range x0.79: score 2.57 against 2.90 for
  the best fit without the two new settings and 3.16 for 6581R4. On Hard
  Track, Dune and BMX the spread doesn't help, so it is a profile of its
  own, not a new 6581R4). A profile sets every reSIDfp 6581 filter
  value (curve, range, DAC kink, snake, op-amp gain, resonance Q and
  strength, wave offset, combined waveforms, C1/C2, curve knots); values it
  doesn't name go to their defaults. Not the 8580 or reSID values. The
  sliders on the page follow the chosen profile. Why: the old list was too
  long to be usable and ignored every newer tunable.
- **6581R4AR chip 13** chip profile (2026-12-03, branch
  `residfp-6581-model`): a real MOS 6581R4AR 3488 recorded on an Ultimate
  64, fitted to the frame-exact filter test, a loud resonance test and Hard
  Track and Gloria recorded on that chip, all together. It uses the new
  process settings (cutoff DAC span x1.75, op-amp load, FilterRange 700 with
  the snake compensating) and turns off the waveform DAC saturation. Filter
  test 5.50 -> 2.30 dB; whole songs on nine real 6581R4 recordings of other
  chips 5.77 -> 4.23 dB (defaults -> this profile). Write-up:
  http://voidhole.com/~grue/sidtest/model.html. Profiles now also set the
  newer 6581 values (DAC slope, Vth offset, op-amp load, volume divisor,
  output stage, voice DC, summer shift, DAC saturation), and "My settings"
  presets store them.
- **6581 0784 chip 18** chip profile (2026-12-03, branch
  `residfp-chip18-0784`): a real MOS 6581 0784 (Korea), recorded by
  Trurl with the released test disk on a C64 board 250407 rev C.
  A very dark chip (cutoff ~260 Hz up to FC ~600, 2 kHz at FC ~1150, ~19 kHz
  at the top; the profile tops out near 16 kHz); the same chip as Antti
  Lankila's 2008 "6581 0784" cutoff curve, which the recording follows closely. Built on the 1983-85 chips' shared
  circuit, Vth +200 mV, FilterRange 700 with the snake compensating (a low
  FilterRange made it dark too, but capped the cutoff at ~8 kHz), no
  waveform DAC saturation. Filter test 8.96 -> 1.91 dB; the chip's real
  Alien (Paul Clansey), not used in the fit, 9.68 -> 5.52 dB (defaults ->
  this profile).
- **Every analysed 6581 is a built-in profile** (2026-12-03, branch
  `sid-profile-import`), named "type date-code submitter" so chips are easy
  to tell apart: 6581 1283, 2383, 3284, 3384, 3484, 1185, 2185 grue,
  6581R3 4885 and 0686 grue, 6581 0586 Rixa, 6581R3 4885 Rixa (chip 21,
  Rixa's C128, added 2026-12-04: filter test 6.49 -> 1.99 dB), each fitted to the frame-exact
  filter test recorded on that chip (filter test about 4-10 -> 1.8-3.4 dB;
  for grue's chips also six tunes recorded on the chip, not used in the
  fit, about 3.7-7.0 -> 2.3-3.2 dB, defaults -> profile). "6581R4AR chip 13"
  is now "6581R4AR 3488 grue" and "6581 0784 chip 18" is "6581 0784 Trurl"
  (same values). Faulty chips (1, 7, 8), the SID replacements and the
  8580s have no profile.
- **6581R4AR 3488 grue (dead)** chip profile (2026-12-03, branch
  `residfp-dead-r4ar`): grue's own 6581R4AR, long dead. grue recorded it
  in 2008 and Antti Lankila analysed the recording into a cutoff curve
  (reSID-fp fc-curves `grue/6581r4ar.txt`); the profile is fitted to that
  curve, with VICE measured the same way (white noise through the low-pass
  and the high-pass, where the two cross). That measurement gives Antti's
  numbers on Trurl's 0784 (chip 18, recorded by Trurl), so the curve is used
  as it is.
  Only the cutoff exists, so everything else is chip 13's (a 6581R4AR of
  the same week); FilterRange 412, Vth +121 mV, DAC slope x1.825 and the
  upper curve knots are fitted. Curve 1.54 -> 0.19 octaves RMS (chip 13 ->
  this); a dark chip, ~250-300 Hz up to FC ~700, 2 kHz at FC 1280, tops out
  near 15 kHz (the chip ~19 kHz). On real R4 recordings, none used in the
  fit, it is closer than chip 13 on most (Anal'ogue, maybe this very chip,
  3.80 -> 3.14; Hard Track, Ode to C64, BMX Kidz, Gloria too).
- **Cutoff-map refits as new profiles "... map"** (2026-12-07): "6581 1283
  grue map", "6581 2185 grue map", "6581R4AR 3488 grue map" and "6581 0586
  Rixa map", listed right after the profile they come from, which stays
  unchanged. Only the cutoff map is new (snake, curve knots; filter range
  on 1283 too), refitted to warm recordings of the one-run test (v10) at
  resonance 0 (where low-pass and high-pass noise cross) and at resonance
  15 (slow saw sweeps, low-pass and band-pass), so a map fitted at
  resonance 0 alone no longer breaks the resonant low-cutoff sounds of
  tunes such as Wizball and BMX Kidz. Warm tunes recorded on the chips (17,
  Dune left out), released -> map: 2185 2.673 -> 2.512 (BMX 1.84 -> 1.75,
  Hard Track 2.93 -> 2.24), 6581R4AR 3488 2.864 -> 2.786 (Wizball, Gloria and
  Hard Track still a little better with the released profile), 1283 2.511 ->
  2.456. The 0586 map is fitted to Rixa's v10 recording (cutoff error at
  resonance 0 0.17 -> 0.05 octaves); no tunes of that chip to check it on.
- **6581R4AR 5286 Trurl** chip profile (2026-12-10): chip 24, a MOS
  6581R4AR 5286 recorded by Trurl in a PAL C128 with SID TEST V11.
  Started from "6581R4AR 3488 grue map"; the cutoff map, voice range,
  summer spread and mixer spread fitted to the recording (fit error 0.30
  -> 0.136). That fit dropped Wizball #4's lead an octave in two bursts,
  which the test never showed, so it was polished with a penalty for the
  undertone in Wizball itself, against four real chips' recordings
  (-22 -> -46 dB re the lead, real chips -40..-44; test fit 0.136 ->
  0.139). No tunes recorded on the chip.
- **6581R4AR 4486 Trurl** chip profile (2026-12-10): chip 25, a MOS
  6581R4AR 4486 recorded by Trurl in a PAL C128 with SID TEST V11.
  Started from "6581R4AR 3488 grue map"; the cutoff map, the summer spread
  and the mixer spread fitted to the recording (fit error 0.50 -> 0.26,
  where the other chips' fits reach 0.10-0.14: the drive and band-pass
  rows stay furthest off). The highest cutoff floor of the R4ARs measured,
  then a slow rise. No tunes recorded on the chip; Wizball #4 renders
  without period doubling.
- **New profile "6581R4AR 3789 Trurl"** (2026-12-11; chip 26, a CSG
  6581R4AR 3789 14 119, HONG KONG HH342116, recorded by Trurl on a C64 with
  a DualSID board, SID TEST V12). The darkest working R4AR measured. The
  first profile checked against its own chip in V12's music-like part: the
  plain fit (error 0.27 -> 0.10) dropped lead notes an octave where the
  chip does not, so it was polished against the chip's own lead notes and
  Wizball #4 (now -42 dB or lower; fit 0.12 on the test). No tunes
  recorded on the chip. 17 profiles now.
- **Profiles "6581R4AR 3488 grue" and "6581R4AR 3488 grue (dead)" refitted**
  (2026-12-10, after v3.10-gsync-22). SID TEST V12's music-like part showed
  that the real chip 13 period-doubles itself: three lead notes drop an
  octave for 0.2-0.4 s (pulse width 81 %, cutoff near FC 320-360), while
  the chip stays clean in Wizball #4. "6581R4AR 3488 grue" is refitted to
  the chip's own undertone per lead note with Wizball kept clean (lead
  notes real / before / now -13 / -44 / -28, -26 / -40 / -26, -17 / -33 /
  -16 dB; Wizball's bursts at 5 s -36/-30 -> -60/-53, real -60). "(dead)"
  no longer drops Wizball's lead an octave (-17..-25 -> -46 dB or lower);
  its cutoff floor is higher for it (about 365 Hz at FC 0-512, the chip
  measured 215-270 Hz). Both approved by ear.
- **Filter windows: an "Experimental" section** (2026-12-10). The reSIDfp
  settings that no chip profile uses are in a closed "Experimental (no chip
  profile uses these)" section at the bottom of the filter windows (VSID,
  Settings > Audio > SID > Filter settings..., and the extra SIDs' editor):
  6581 filter curve (the curve knots replaced it), resonance strength,
  filter capacitors C1/C2 with their presets, and the old 2200 pF
  capacitors. The settings work as before. Also fixed: the VSID filter
  window had room for 12 sliders but 13 since "Mixer spread", so the C2
  slider was missing there.
- **Profile list cut from 29 to 16: one profile per measured chip**
  (2026-12-10, after v3.10-gsync-21). Retired: the eight profiles fitted
  to music alone before the test program existed (6581R3, 6581R3
  Spijkerhoek, 6581R3 (5 tunes), 6581R3 Wizball, 6581R4, 6581R4 Barbarian,
  6581R4 Hard Track, 6581R4 Distorted; "6581R4" also dropped Wizball #4's
  lead an octave), and the first fits of the five chips that have a later
  refit. Those refits lose the " map" suffix: "6581 1283 grue", "6581 1185
  grue", "6581 2185 grue", "6581 0586 Rixa" and "6581R4AR 3488 grue" are
  now what "... map" was in gsync-18..21. A saved profile name that is
  gone only clears the name shown; the filter settings themselves are
  saved separately and stay (so after an update, pick the
  profile again to get the refit). Every retired profile is still an XML file
  to import (sidtest page).
- **Fix: the 8580 filter curve setting (SidResid8580FilterCurve) did
  nothing** on a plain 8580 (2026-12-03): upstream's `residfp_init()` passed
  it to the 6581 filter for model 1, so only "8580 + digi boost" used it.
  The default (500 = the library's 0.5) sounds the same as before.
- **Import SID chip profiles** from files (2026-12-03, branch
  `sid-profile-import`), so a new profile can be published without a new
  release: an "Import..." button beside the 6581 profile list, on Settings >
  Audio > SID and on the VSID SID panel. A profile file is XML
  (`<vice-sid-profile level="1" release="...">` with `<name>`, optional
  `<chip>` and `<description>`, and one `<setting resource="..."
  value="..."/>` per value; settings it doesn't name go to their defaults,
  as with the built-in profiles). Imported files are kept in the user
  configuration folder, `sidprofiles/`, and listed after the built-in
  profiles as "(imported)"; delete the file to remove it. When the name is
  already in the list (an earlier import or a built-in profile), VICE asks:
  replace that profile (an imported one replaces a built-in one in its
  place until its file is deleted) or import it under another name (a free
  one is proposed).
  An **"Export..."** button saves the current 6581 filter settings as such a
  file (name, chip markings and description asked first; every profile
  setting is written, defaults too), so custom profiles can be shared; the
  file is read back with the same checks before it is written.
  **Compatibility:** each build has a profile level (`SID_PROFILE_LEVEL` in
  `sidprofilefile.h`; 1 = 3.10-gsync-16, 2 = 3.10-gsync-20, which added the
  mixer spread); a file that needs a higher level is
  refused with the release it needs, so an older VICE never plays a newer
  profile with a different sound. The level goes up whenever a profile
  setting is added or a setting's range, scale or sound changes. A file is
  also refused, as a whole and with nothing changed, if it names a setting
  that is not a profile setting or that this build lacks, has a value that
  is not a whole number, names a setting twice, or has a value the setting
  doesn't accept (the old values are put back). Files in the folder are
  checked the same way every time the list is built.
- New resource **SidResid6581DacSaturation** (`-resid6581dacsaturation
  0|1`, default 1 = reSIDfp): the 6581 waveform DAC's saturation cubic,
  which adds a second harmonic of about -28 dB to every waveform at every
  level. The real 6581R4AR has none; off sounds right by ear and scores the
  same or better. Live. (The fit tools' `RESIDFP_EXP_NOSAT=1` still forces
  it off.)
- VSID: the SID panel scrolls, and the window is made lower and moved up when
  it opens taller than the screen's work area (it didn't fit on a laptop).
- VSID: the player column (tune info, controls, SID panel) and the STIL /
  playlist side are split by a divider that can be dragged, so the sliders
  and the curve graph can be made wider. The width is kept in the new
  resource `VSIDPlayerWidth` (pixels, 0 = natural width; saved with the
  other settings); without a saved width the column opens 100 px wider than
  its natural width, and the window grows by the same amount.

**Measured** (voice 3 white noise through the lowpass at resonance 15,
recorded to wav, 2-pole fit of the spectrum; repeat runs agree within 0.2 %):

| Setting                | 8580 f0 | 8580 Q | 6581 f0 loud | 6581 Q loud | 6581 f0 quiet | 6581 Q quiet |
|------------------------|---------|--------|--------------|-------------|---------------|--------------|
| matched (nominal)      | 3817 Hz | 2.36   | 2026 Hz      | 1.99        | 1268 Hz       | 2.17         |
| both +10 %             | x0.905  | x1.02  | x0.924       | x1.05       | x0.919        | x1.09        |
| C1 -10 %, C2 +10 %     | x1.012  | x1.11  | x0.984       | x1.05       | x1.008        | x1.02        |
| C1 +10 %, C2 -10 %     | x0.997  | x0.90  | x1.025       | x0.98       | x1.004        | x0.96        |

(6581: FC 450; "loud" is sustain 15, "quiet" sustain 3.)

The 8580 follows the linear model (cutoff x0.909, Q x1.105 / x0.905). On the
6581 the cutoff follows C1*C2 too, but the resonance doesn't separate cleanly:
the 6581's response shape depends on the cutoff frequency and the signal level
(the 2-pole fit is only an approximation for it), so even matched caps change
the fitted Q, and the mismatch's own effect on Q is smaller, about ±2-4 %
instead of ±10 %. A change while playing gave the same result as a fresh start,
with no gap or click in the output.

The settings apply to every reSIDfp chip (multi-SID setups share them); reSID
is unchanged.

---

## 7. VSID: export tunes to MP3, FLAC, Ogg Vorbis or WAV

Files: `src/arch/gtk3/vsidexport.c/.h` (new), `src/arch/gtk3/Makefile.am`,
`src/arch/gtk3/widgets/vsidmixerwidget.c/.h`,
`src/arch/gtk3/widgets/vsidmainwidget.c`, `src/sound.c/.h`

**Why:** to save tunes as audio files from VSID, with the fork's SID and
filter settings. VSID's sound recording menu entries were disabled
(`#if 0` in `uivsidmenu.c`), and the build had no MP3 encoder.

**What:**

- "Export tune..." button on the VSID SID panel opens a dialog: file name
  (the format follows the extension), format (MP3 128 kbit/s, FLAC, Ogg
  Vorbis, WAV), current subtune or all of them (`name-01.mp3`, ...), length
  from the HVSC song length database or a fixed time, fade-out, and fast
  export (warp: silent, much faster than real time). A progress bar and a
  Cancel button; closing the dialog lets the export finish.
- `sound.c`: a recording limit, `sound_record_limit(seconds, fade)`: the
  recording stops after exactly that many samples, and the last part is
  faded out (on a copy, so only the file fades). The export restarts each
  subtune, records it through the normal recording device
  (`SoundRecordDeviceName/Arg`), and moves on when the limit is reached.
- The panel gets the export function through
  `vsid_mixer_widget_set_export_handler()`, set by `vsidmainwidget.c`,
  because the panel's code is also linked into the other emulators, which
  have no PSID player.
- **Build:** MP3 needs LAME. On MSYS2: `pacman -S mingw-w64-x86_64-lame`,
  then configure with `--with-lame --with-static-lame --with-flac
  --with-vorbis` (`--with-static-lame` links LAME at build time instead of
  loading it at run time; `libmp3lame-0.dll` is copied into the release).
- **Release build** (Windows, from v3.10-gsync-7): MSYS2 packages as in
  upstream's GitHub workflow (`curl`, `giflib`, `mpg123`, `libpcap`, `lame`,
  `flac`, `libvorbis`, `glew`, `gtk3`, ...), then
  `configure --enable-gtk3ui --enable-x64 --disable-html-docs --disable-arch
  --with-lame --with-static-lame --with-flac --with-vorbis --with-libcurl
  --enable-midi --enable-ethernet --with-gif --with-mpg123 --with-fastsid`.
  MIDI, ethernet (TFE/RR-Net), web links (libcurl), GIF screenshots, MP3
  decoding and FastSID were missing up to v3.10-gsync-6. Ethernet loads
  `wpcap.dll` only when used, so VICE starts without Npcap. Still left out:
  PortAudio sound input, Catweasel, ParSID, libieee1284, HTML docs.

---

## 8. GTK3: larger settings dialog with scrolling pages

File: `src/arch/gtk3/uisettings.c`

**Why:** the SID settings pages (filter tunables, curve graph) did not fit in
the fixed ~920x560 settings dialog.

**What:** the dialog opens at up to 1280x960, limited to the screen's work
area; each page is in a scrolled window, so a page taller than the dialog
scrolls instead of pushing the dialog off the screen. A resized dialog
reopens at that size until VICE exits. The old size is the minimum (smaller
on small screens).

---

## 9. Windows: WASAPI sound driver

Files: `src/arch/shared/sounddrv/soundwasapi.c` (new),
`src/arch/shared/sounddrv/Makefile.am`, `src/sound.c`, `src/sound.h`,
`configure.ac`, `CMakeLists.txt`

**Why:** with sound on, the emulator is paced by the sound driver, so frames
reach the screen exactly as evenly as the driver reports free buffer space.
DirectSound (`dx`) reports it in ~10 ms steps, and the video frame pacing then
has to hold more latency to smooth that out.

**What:** a `wasapi` playback driver (shared mode, VICE's own rate and 16-bit
samples through Windows' automatic conversion, 200 ms endpoint buffer). Free
space comes from the audio clock's play position, extrapolated to "now" with
the performance counter, so it grows sample by sample; WASAPI's own buffer
fill (which moves in 10 ms engine periods) is only a sanity window. Listed
after `wmm`, not the default. With `-verbose` the log reports on exit how
often the play position had to be corrected (underruns).

**Measured** (x64sc, 48 kHz, frame arrival times recorded, then replayed
through the DirectX pacing logic for a 240 Hz display):

| Driver, settings                          | Arrival spread | Pacing latency (median / max) |
|-------------------------------------------|----------------|-------------------------------|
| `dx`, defaults                            | 22-25 ms       | 7.4 / 15.7 ms                 |
| `wmm`, defaults                           | 6-8 ms         | 4.5 / 9.2 ms                  |
| `wasapi`, very small fragments, 30 ms     | 6-8 ms         | 4.9 / 8.9 ms                  |

So `wasapi` and `wmm` are about equal; both are much better than `dx`.
`wasapi` also works with the smallest fragment size (0.67 ms), where `wmm`
fails to open. The remaining jitter comes from the sound core (whole
fragments, ~1 ms polling), not from the driver.

**Settings:** fragment size "Very small", buffer 30 ms (20 ms broke up on the
test machine; WASAPI's engine period is 10 ms), sample rate the same as the
Windows device format (usually 48000 Hz).

**SDL sound with the GTK3 UI:** when VICE is built with `--with-sdlsound`,
the SDL driver now uses small callbacks with SDL2 (twice the fragment size),
as the SDL UI already did. Before, GTK3 builds asked SDL for at least 1024
samples per callback (over 20 ms at 48 kHz), which made frame delivery
bursty. (The release build doesn't include SDL sound; measured with it, SDL
was between `dx` and `wmm`.)

---

## 10. GTK3: refresh rate with two decimals

File: `src/arch/gtk3/widgets/statusbarspeedwidget.c`

The measured frame rate in the status bar is shown with two decimals instead
of one (PAL: 50.12 fps instead of 50.1), to see small speed differences. The
value is averaged over 250 frames and smoothed, so the second decimal is
steady.

---

## 11. MIDI: send bytes at the real wire speed

File: `src/midi.c`

**Why:** MIDI runs at 31250 baud with one start bit, eight data bits and one
stop bit, so a byte takes 10 bit times on the wire. VICE's MIDI cartridges
sent a byte every 9 bit times (upstream comment: to avoid buffer overflows
with external devices whose clock is a bit off). That made the emulated
interface about 11 % faster than any real one, so programs timed against the
wire (a sequencer's clock, note bursts) measured better in VICE than they run
on hardware. A real MC68B50 (Kerberos cartridge) was measured sending a byte
every 315 PAL cycles, which is 10 bit times.

**What:** `get_midi_ticks()` uses 10 bit times per byte
(`MIDI_BITS_PER_BYTE`). Very large, fast SysEx transfers from a device with a
fast clock could now overflow the receive buffer, as they would on real
hardware.

---

## 12. Remote monitor: works with telnet clients (PuTTY)

Files: `src/monitor/monitor_network.c`, `src/monitor/monitor_network.h`,
`src/monitor/mon_util.c`

**Why:** the text remote monitor (`-remotemonitor`, port 6510) only worked with
raw clients such as netcat. A telnet client like PuTTY sends option
negotiation (IAC sequences, some with zero bytes) as soon as it connects, sends
Enter as CR LF or CR NUL and expects CR LF line ends back. VICE took the
negotiation for typed text, so the first command was garbled and the zero bytes
cut the line buffer short; output came out as a staircase. Two older bugs hit
any client: a line that arrived in pieces (one key at a time) was thrown away,
and of several lines sent at once (a paste) only the first ran until more input
came.

**What:**
- A connection that sends an IAC byte is treated as telnet. Its telnet commands
  are filtered out and answered. Output to it gets CR LF line ends and a 0xff
  byte is sent twice. Since section 18, VICE offers character mode and runs a
  screen editor for the client; a client that refuses keeps its default mode
  (local echo and line editing, whole lines sent), which was the only mode
  before.
- Plain clients never send IAC, so their output is unchanged.
- NUL bytes are dropped, and CR LF / CR NUL is one line end even when split
  across two packets.
- Received text is kept until a full line has arrived; buffered lines run
  without waiting for more network data.
- Telnet negotiation alone no longer stops the machine: the monitor opens on the
  first real input, as with other clients.

In PuTTY, use connection type **Telnet** (SSH hangs: PuTTY waits for an SSH
greeting), port 6510. PuTTY's "Telnet negotiation mode" must be Active (the
default); in Passive mode it sends no IAC and output is LF only.

## 13. GTK3: GPU CRT shader render filter

Files: `src/arch/gtk3/directx_renderer_impl.cc`, `src/arch/gtk3/opengl_renderer.c`,
`src/arch/gtk3/crt_shader_params.h`, `src/video/video-resources.c`,
`src/video/video-cmdline-options.c`, `src/video.h`,
`src/arch/gtk3/widgets/crtshaderwindow.c`, `src/arch/gtk3/widgets/settings_crtshader.c`,
`src/arch/gtk3/widgets/videorenderfilterwidget.c`, `src/arch/gtk3/actions-settings.c`,
`src/arch/shared/uiactions.c`

**Why:** VICE's own CRT emulation does the PAL/NTSC colour well, but it works
on the CPU at 1x or 2x size: no screen curvature, no phosphor mask, no glow,
and its scanlines are drawn in emulated pixels, so they look flat on a large
or high-resolution screen. A GPU shader can draw these at the window's own
resolution, which matters on a 4K screen.

**What:** a fourth render filter, **GPU CRT shader** (`<CHIP>Filter=3`), for
Metal (macOS), DirectX (Windows) and OpenGL 3.2+ renderers. VICE still
makes the PAL/NTSC colour on the CPU, at 1x size; the GPU then draws:

- **Screen shape:** barrel curvature (can be turned off), rounded corners.
- **Scanlines** as light beams in linear light: a Gaussian line profile whose
  height grows with brightness, so dark lines are thin and bright areas close
  the gaps. Line thickness and the widening are adjustable. A bright thin line
  widens instead of clipping at white.
- **Phosphor mask** in screen pixels: aperture grille, slot mask (stripes with
  staggered breaks) or dot mask, 2, 3, 4 or 6 pixels per triad (Auto = from
  the picture height, 4 on a 4K screen). The masked picture keeps its average
  brightness; **Bloom** spreads the light a masked pixel can't show over the
  gaps, so highlights stay bright and the mask fades in them.
- **Halation:** a wide glow around bright areas (light scattered in the tube
  glass), two blur passes at the emulated frame size, mixed in over the mask.
- **Vignette** (darker edges), **convergence error** (red and blue beams
  beside the green one, more towards the edges).
- **Phosphor afterglow** in milliseconds, worked out per emulated frame so it
  doesn't depend on the display refresh rate; **afterglow colour** makes blue
  fade first and red last, like P22 phosphors.
- **Monitor type:** colour, or a monochrome monitor, **black & white** (P4
  phosphor, slightly bluish white), **green** (P1) or **amber** (P3). A
  monochrome monitor shows only the luma: the shader takes it back out of
  VICE's PAL/NTSC colour with the same weights it was made with
  (0.299/0.587/0.114), so the VIC-II's luma levels come back and the CPU
  chroma blur goes away; colours of the same luma become the same shade, as
  on the real monitor. It is drawn in the phosphor's colour. A monochrome tube
  has no phosphor mask, one beam and one phosphor, so the mask,
  misconvergence and afterglow colour are off (and greyed in the GUI);
  scanlines, curvature, halation (the green/amber glow), vignette and
  afterglow stay. Choosing a type in the GUI also sets the afterglow typical
  of its phosphor (white 15 ms, green 40 ms, amber 60 ms), which can still be
  changed.

[`vice/data/Metal/crt.hlsl`](vice/data/Metal/crt.hlsl) is the common source.
[`tools/build-crt-shaders.ts`](tools/build-crt-shaders.ts) uses glslang 16.7.0
and SPIRV-Cross 1.4.363.0 to generate MSL, GLSL 150 and GLSL ES 300; Windows
compiles that same HLSL. The renderers share `crt_shader_constants_t` in
`vice/src/arch/gtk3/crt_shader_constants.h`. macOS `make bindist` uses `xcrun metal`
and `metallib` to compile the nearest and CRT functions into `Metal/vice.metallib`;
ordinary builds and `make install` need no Metal compiler.
[`.github/workflows/crt-shaders.yml`](.github/workflows/crt-shaders.yml) builds the
pinned source compilers on hosted runners, regenerates and byte-compares the
output and builds macOS GTK3 and headless with only the Command Line Tools.
The macOS package job tests the prebuilt library on a physical GPU and includes
it in the package; hosted macOS runners' virtual GPU does not match OpenGL. Source/hash mismatches
and missing generated files fail the build.

The opt-in [WebAssembly build](wasm/README.md) consumes those generated GLSL ES
300 passes directly, including both glow directions, with WebGL2 uniform-block
reflection. Its build checks the same source/output hashes. Headless Playwright
compares fixed frames against the pre-switch WASM renderer, checked in as
`wasm/tests/fixtures/crt-renderer-730c15bf.js`, fed the original GLSL of
upstream revision `10b1630ff727`, with maximum RGB byte error 3/255 and mean 0.25/255.

`make -C vice/src/arch/gtk3/tests OUT="$(tmx artifact path evidence crt-test)" crt`
compares deterministic frames through native offscreen Metal and OpenGL,
including afterglow, halation, masks, flips, monochrome and interlacing.
The per-channel tolerance is 3/255 maximum and 0.25/255 mean; repeats must
be unchanged, consecutive frames must differ, output must not be mostly
black and shader-on must differ from shader-off. The target runs with the
shader sources, with `vice.metallib` built into `OUT`, and with
`VICE_CRT_FIXTURE=c64-frame.png`, which replaces the synthetic pattern with
a 64x48 crop of a real x64sc frame (border, background and characters in all
colours from `-exitscreenshot` after the monitor filled screen and colour RAM),
scrolled two pixels per frame. The macOS package job runs the
`crt-reference` target against the original GLSL extracted from immutable
revision `10b1630ff727` by `tools/check-crt-reference.ts`. Package smoke loads
the library copied out of the DMG and creates its nearest and CRT pipelines.

All new effects are off by default, except curvature, corners, scanlines and a
15 ms afterglow. The shader runs with the CRT beam simulation (section 1) and
with interlaced modes. Rotation isn't supported (VICE falls back to the
normal picture).

Settings: the **GPU CRT shader** page in the settings dialog (after CRT), and
**Settings → GPU CRT shader controls...** (action `settings-crt-shader`,
hotkey `<Command><Shift>g` on macOS and `<Alt><Shift>g` elsewhere in
`hotkeys-settings.vhk`), a
small window that stays open beside the emulator for tuning while it runs.
Both have "GPU CRT shader on" and "Reset to defaults". Resources, all with
the chip prefix (`VICII`, `VDC`, `VIC`, `TED`, `Crtc`) and command line options
of the same name in lower case (`-VICIIcrtshaderscanlines 60`):

| Resource                   | Range        | Default | Meaning                                  |
|----------------------------|--------------|---------|------------------------------------------|
| `CRTShaderCurved`          | 0/1          | 1       | curved screen (`+...curved` = flat)      |
| `CRTShaderCurvature`       | 0-100 %      | 30      | curvature strength                       |
| `CRTShaderCorner`          | 0-100 %      | 30      | rounded corner size                      |
| `CRTShaderScanlines`       | 0-100 %      | 60      | scanline strength                        |
| `CRTShaderBeamWidth`       | 0-100 %      | 40      | line thickness                           |
| `CRTShaderBeamGrow`        | 0-100 %      | 80      | how much bright lines widen              |
| `CRTShaderMaskType`        | 0-3          | 0       | off / aperture grille / slot / dot       |
| `CRTShaderMask`            | 0-100 %      | 50      | mask strength                            |
| `CRTShaderMaskSize`        | 0,2,3,4,6    | 0       | pixels per triad, 0 = auto               |
| `CRTShaderBloom`           | 0-100 %      | 70      | clipped light spread over the gaps       |
| `CRTShaderHalation`        | 0-100 %      | 0       | glow around bright areas                 |
| `CRTShaderVignette`        | 0-100 %      | 0       | darker edges and corners                 |
| `CRTShaderConvergence`     | 0-100 %      | 0       | red/blue beam offset                     |
| `CRTShaderAfterglow`       | 0-100 ms     | 15      | phosphor fade time                       |
| `CRTShaderAfterglowColour` | 0-100 %      | 0       | blue fades first, red last               |
| `CRTShaderMonitor`         | 0-3          | 0       | colour / black & white / green / amber   |

The shaders are original code, embedded in the renderers (the technique is
the usual one of crt-geom and MAME's HLSL shaders; no code was copied). The
DirectX shaders are compiled at run time with `d3dcompiler_47.dll` (part of
Windows 10 and later); if that fails, VICE shows the normal picture.

Also merged with this: `autogen.sh` passes `ACLOCAL_AMFLAGS` (`-Im4`) to
aclocal, so the bundled macros win over older copies from `autoconf-archive`
(needed to build on Ubuntu 24.04 with it installed), and stops when a
subdirectory fails.

VICE's own CRT emulation under the shader (2026-11-30): the GPU filter has
always rendered with VICE's PAL/NTSC renderer (at 1x1): PAL colour blending
(delay line), odd line phase/offset, blur and the colour settings of the CRT
page apply, the shader works on that picture. Left out by design: VICE's
scanline shade (the shader draws the scanlines; doubled they would darken
twice) and the 2x size (the shader needs one row per raster line). New: "VICE's
CRT emulation underneath" in the shader panel, resource
`<CHIP>CRTShaderPALEmulation` (`-/+<chip>crtshaderpalemulation`), default on
(as before); off gives the plain palette colours, sharper, without the colour
blending. Tested in WSL (shader screenshots of colour bars: off changes 71644
pixels, back on gives the same picture again;
`vice/out/fitwork/montest/palemutest.py`).

Two gaps closed the same day:
- The 1084 style "U only" delay line (`PALDelaylineType` 1) only existed in
  VICE's 2x PAL renderer (`render2x2palu.c`), so under the shader it did
  nothing. The 1x1 PAL renderer now does the same (V not mixed with the
  previous line).
- VDC (C128 80 columns) and CRTC (PET, CBM-II) got no CRT processing at all
  under the shader; their RGBI / mono renderers now use VICE's CRT emulation
  there too (blur, colour settings), under the same switch, which is shown for
  every chip now.
Tested in WSL (`vice/out/fitwork/montest/crtgapstest.py`): "U only" changes
the picture only at the edges of horizontal colour bands (217 of 1080 rows),
"normal" again gives the same picture; xpet: the switch off changes the
picture (10051 pixels with blur 500), on again the same.

Kept on purpose: VICE's own "CRT emulation" filter (1). Its PAL/NTSC code is
what runs under the shader, the SDL builds use its 2x renderers, and it is
the fallback without Direct3D 11 / OpenGL 3.2; removing it would also make
every upstream merge conflict.

**One shader source for every renderer (PR #2 by Roope Kangas / muhmi,
merged 2026-12-06):** the CRT shader is written once, in
`vice/data/Metal/crt.hlsl`; the GLSL, GLSL ES and Metal versions in
`vice/data/Metal/generated/` (and `crt_sources.h`) are generated from it with
pinned compilers (`tools/build-crt-shaders.ts`, `vice/build/shader-tools.py`;
CI checks that they are up to date). DirectX uses the HLSL itself, OpenGL the
generated GLSL. **macOS** gets the GPU CRT on the native Metal renderer
(`metal_renderer_macos.m`, prebuilt or compiled at run time), with frame tests
against the OpenGL output (`make crt-reference`, `tests/metal_crt.m`).
Optional **WebAssembly** builds (`wasm/`) use the GLSL ES shaders. Checked on
Windows by the user before the merge (build gsync37-pr2): the DirectX CRT looks
the same as before.

**Defaults (2026-12-11):** the VIC-II (x64sc, x64, x128's VIC-II window,
xscpu64) starts with the GPU CRT shader in the GTK3 UI, with the user's tuned
CRT values: scan line shade 819 (upstream 750), blur 0 (500), odd line offset
932 (750); beam simulation persistence and decay 100 (50, 25; used only with
the beam simulation on). Other chips, the SDL UI and the headless build keep
upstream's defaults. Values saved in vice.ini still win.

## 14. GTK3 on Windows: keep the GUI fonts cached

File: `src/arch/gtk3/ui.c`

**Why:** on Windows the settings dialog was slow (3.9 s to show the SID page,
about 21 s to visit all 60 pages once; 0.09 s and 1.8 s on Linux), menus felt
sluggish, and the GUI thread was busy even when nothing happened. Sampling the
GUI thread with gdb showed it waiting in `CreateFileW` nearly all the time:
Pango kept opening Windows font files (`YUGOTHM.TTC`, `MSGOTHIC.TTC`,
`SIMSUN.TTC`, `COUR.TTF`, ...), about 20 times a second during normal
emulation.

The cause is in Pango's Windows backend (1.56): a font set holds the font and
its fallback fonts from the registry's FontLink/SystemLink list (Segoe UI and
Courier New, which `monospace` becomes, link to a dozen large CJK fonts).
Fonts that nothing refers to are dropped from the cache, and making a font
again opens its file through DirectWrite. So every label text change (the
status bar's speed display) and every settings page reopened those files.

**What:** once the first emulator window exists, VICE loads the font sets of
the GUI through that window's own Pango context (same resolution and font
options as the widgets) and keeps them until it exits: the GTK theme font and
`monospace`, normal and bold, at 100, 90 and 80 % and the `<small>`/`<big>`
sizes. Pango then finds those fonts in its cache. Windows only; takes about
15 ms at start.

Measured on Windows (all 60 settings pages of x64sc visited once, plus the
open file count during 15 s of emulation):

| | before | after |
|---|---|---|
| all settings pages | 20.9 s | 1.9 s |
| SID page | 3.9 s | 0.14 s |
| Hotkeys page | 1.7 s | 0.08 s |
| opening the dialog | 0.22 s | 0.12 s |
| font files opened while emulating | ~22/s | 0 |

## 15. Video recording: audio and video stay in sync, ffmpeg works on Windows

Files: `src/lib/libresidfp/src/resample/{Resampler.h,SincResampler.*,ZeroOrderResampler.h}`,
`src/gfxoutputdrv/ffmpegexedrv.c`, `src/gfxoutputdrv/zmbvdrv.c`,
`src/lib/libzmbv/zmbv_avi.{c,h}`, `src/arch/shared/sounddrv/soundmovie.c`,
`src/arch/shared/coproc.{c,h}`, `src/sound.{c,h}`

**Why:** in long recordings the sound slowly ran behind the picture, and the
ffmpeg recording did not work on Windows at all. Measured with a test program
that flashes the screen white and starts a beep in the same frame, once a
second, comparing the flash and the beep in the recorded file:

| Recording (x64sc)                          | before                 | after              |
|--------------------------------------------|------------------------|--------------------|
| ZMBV AVI, PAL, 48 kHz, 3 min               | +13 ms per minute      | 0.00 ms per minute |
| ZMBV AVI, NTSC, 44.1 kHz                   | audio 8.8 % too fast   | -0.08 ms per minute |
| ffmpeg mp4, PAL, 48 kHz, 3 min (Windows)   | hangs, no file         | +0.01 ms per minute |
| ffmpeg mp4, NTSC, 44.1 kHz                 | -                      | -0.14 ms per minute |
| ffmpeg mp4 with 20 s of warp in the middle | -                      | in sync (offset stays 2-4 ms) |
| ffmpeg mp4, Linux                          | -                      | +0.09 ms per minute |
| ZMBV AVI, speed "50 fps" (99.75 %)         | +149 ms per minute     | -0.01 ms per minute |
| ffmpeg mp4, speed "50 fps"                 | -                      | +0.07 ms per minute |

(The remaining constant 2-3 ms is the beep's own attack.)

Causes and fixes:

1. **reSIDfp's resampler made slightly too many samples.** It steps through
   the SID clock in 1/1024 cycle units, and the step (clock / sample rate)
   was truncated to a whole number of those. The two-pass sinc resampler
   truncates twice: PAL at 48 kHz gave 48010.45 samples per emulated second
   (+0.022 %), NTSC at 44.1 kHz +0.040 %, PAL at 96 kHz +0.048 %. In normal
   playback that is invisible (VICE paces itself to the sound card, so the
   emulation ran 0.02 % slow), but a recording says 48000 Hz and holds 48010
   samples a second: 0.8 to 1.7 s of drift per hour. Now the part of the step
   that the integer drops is carried in a 32-bit fraction, so the average step
   is exact. The FIR phase and the snapshot format are unchanged (a restored
   snapshot starts the fraction at 0). Emulation with sound now runs at
   exactly 100 %.
2. **ZMBV wrote the wrong sample rate.** The AVI is opened before the sound
   device reports its rate, so the header got the default 48000 Hz (or the
   previous recording's rate): with 44.1 kHz sound the audio played 8.8 % too
   fast. `zmbv_avi_set_audiorate()` sets the real rate before the header is
   written at stop.
3. **Warp.** Video recording skips the frames while warp is on
   (`screenshot.c`), but since the netsid and VSID export work the recording
   device also got the sound in warp: every warp (autostart, fast loading)
   moved the audio ahead for the rest of the recording. The video recording
   device (`soundmovie`) now drops the sound in warp too. VSID's file export
   uses its own devices and still gets it.
4. **Speed other than 100 %.** `sid_init()` makes `rate × 100 / speed`
   samples per emulated second, but the recording declared the sound card's
   rate: at a "50 fps" target (99.75 % on PAL) the sound fell 149 ms a minute
   behind, at 200 % it played twice as fast. The recording now gets the
   engine's rate (`sound_get_emulated_sample_rate()`, e.g. 48119 Hz), and
   ffmpeg resamples it to the usual rate (`-ar`). The rate can not change in
   the middle of a file, so a speed change during a recording stops it with a
   message. (Below 50 % speed VICE mutes the sound, so such a recording has
   no sound.)
5. **ffmpeg on Windows deadlocked.** The driver sent video and audio to ffmpeg
   through two TCP sockets, written one after the other by the emulation
   thread. ffmpeg opens its inputs one by one, reads ~5 s of each to probe it,
   and pauses an input that runs ahead of the other. The 4 s of silence VICE
   primed the audio with were not enough, so ffmpeg waited for audio while
   VICE was blocked writing video. On Linux the large socket buffers usually
   hid it; on Windows it hung at the first frame. It also kept the streams in
   step by dropping or doubling video frames.
   Now VICE writes **one live Matroska stream to ffmpeg's stdin**: a raw RGB24
   video track and a 16-bit PCM track, each block with its exact time stamp
   (video frame n at n × cycles per frame / cycles per second, audio sample n
   at n / rate, 10 µs units). ffmpeg reads only that pipe, so nothing can
   deadlock, no frames are dropped or doubled, and the output frame rate is
   the exact fraction (`-r 985248/19656` for PAL).
   Also fixed:
   - `fork_coproc()` on Windows: the child really inherits the pipe handles
     now (only those, via a handle list). Before, it got none, so nothing
     written to the pipe arrived. The printer and RS232 "|command" outputs
     use the same function, so they should work on Windows now too (not
     tested).
   - The command runs as `cmd.exe /S /C "..."`, so quoted paths work. The
     output file name is quoted, so names with spaces work.
   - `ffmpeg.exe` next to the VICE program is used first, then the one in
     the `PATH`.
   - The check that ffmpeg exists works on Windows (it always passed
     before). A missing ffmpeg gives one clear error message instead of a
     hang.
   - ffmpeg's error messages go to the VICE log, and the first one is shown
     when ffmpeg stops the recording (for example, a codec the container
     does not support).
   - VICE waits for ffmpeg to finish the file (when the recording stops,
     before the next one, at exit) instead of killing it, which left an
     unplayable file.
   - Codec names: `pcm_s16le` (was the format name `s16le`) and `hevc` (was
     `h265`, which ffmpeg does not know).
6. **Stopping from the menu could race the sound thread.** `sound_flush()`
   wrote the recording device while the emulation thread had yielded the
   main lock, so a stop from the UI thread could free the recording's
   buffers in the middle of a write. The recording device is now written
   with the lock held. Tested: five recordings in a row, each stopped
   through the UI action.

7. **Files that every player plays.** From RGB input ffmpeg's H.264 encoder
   picked 4:4:4 (High 4:4:4 profile), which Windows' own player and browsers
   can not play. All codecs except the lossless FFV1 now get standard 4:2:0
   (`-pix_fmt yuv420p`). 4:2:0 halves the colour resolution, so the picture
   is first doubled with sharp pixels (`scale=iw*2:ih*2:flags=neighbor`,
   e.g. 768x544): the colour keeps the full C64 resolution.

Not tested: the half frame rate option, the audio-only formats (wav, mp3,
mp2), and macOS.

## 16. Kernal traps work again; T64 files load, open and autostart

Files: `src/traps.{c,h}`, `src/6510core.c`, `src/6510dtvcore.c`,
`src/drive/drivecpu.c`, `src/drive/drivecpu65c02.c`, `src/tape/tape.c`,
`src/autostart.c`

**2026-12-07, upstream's own fix (127676a1c5, svn r46515):** opcode fetches
now read a separate memory table that has the trap ROM. That covers x64,
x64sc, x128, xvic and xplus4, but not xpet (upstream: "prepared"): without
the fork's hook, T64 autostart and LOAD from a T64 hang on xpet. The hook
(part 1) stays. Where upstream's table already gives the trap opcode, the
fetched bytes are not the bytes the trap replaces, so the hook does nothing
there and a trap never fires twice. Checked headless after the merge
(x64sc, x64, x128 in C64 and C128 mode, xvic, xplus4, xpet): T64 autostart,
T64 attach + LOAD"NAME", disk LOAD with true drive emulation off. Two old
failures are the same before and after: xvic LOAD"SECOND" from a 2-file T64,
xpet disk trap LOAD.

Upstream's fix also left entry `[0x100]` of x64sc's new opcode table
(`c64memsc.c`) empty; x64's `c64mem.c` copies page 0 there like the other
tables. x64sc crashed (access violation) in Lorenz trap16 and trap17. The
fork sets it as x64 does; the CPU testbench is back at 413 ok + 16 expected
timeouts.

**Why:** T64 tape images no longer loaded at all: autostart hung on a blank
screen, and LOAD searched the "tape" forever. T64 has no real tape emulation;
VICE answers the kernal's tape routines through kernal traps. Traps are
written into a separate copy of the ROM, and the old "MMU translate" code
fetched opcodes from that copy. Upstream switched that code off on
2026-11-21 (`USE_MMU_TRANSLATE 0` in `vice.h`, commit a100be3d48, for the
watchpoint fix of bug #2221); since then the CPU reads the clean ROM and
never sees a trap. The same broke the disk traps: with true drive emulation
off, LOAD"PROG",8 gave ?DEVICE NOT PRESENT. Upstream `main` had no fix as of
2026-11-29.

**What:**

1. **Traps at opcode fetch.** `traps.c` keeps a 64 KB map of the addresses
   where a trap is installed. After each opcode fetch the main CPU cores
   (6510core: x64, x128, xpet, xplus4, xcbm2; 6510dtvcore: x64sc, xvic,
   x64dtv) look the address up. When a trap is there, ROM is banked in
   (`ROM_TRAP_ALLOWED`), the trap ROM holds the trap opcode, and the two
   bytes the CPU fetched are the ones the trap replaces, the CPU gets the
   trap opcode. That last test keeps x128's C128 kernal traps from firing in
   the C64 kernal at the same address. Data reads still see the clean ROM,
   as before, so a program copying the kernal gets no trap bytes. Drive CPUs
   are not changed (`traps.h` is included at file scope in the drive CPU
   files, because their CPU core is included inside a function). With
   `USE_MMU_TRANSLATE 1` the old path is used as before. Not done for
   xscpu64 (65816 core): its traps stay broken.
2. **Attaching a T64 makes it usable.** T64 only loads through the tape
   traps, so attaching one (File → Attach tape, the smart attach dialog's
   Open button, `-1`) turns the kernal traps for that tape unit on and
   presses PLAY, and a plain LOAD or LOAD"NAME" works at once. Detaching
   releases PLAY and turns the traps off again if the attach turned them on.
3. **Opening or dropping a T64:** one file is autostarted as before. With
   more than one file the image is only attached, and the C64 stays at
   READY for LOAD"NAME" (or LOAD for the first file). Choosing a file (the
   smart attach dialog's file list, `image.t64:name` on the command line)
   still autostarts that file. Files are counted from the T64's directory
   ("normal" records), not from the header, which is often wrong.

Tested (x64sc and x64 with a 1-file and a 2-file T64): autostart of the
1-file T64, the 2-file T64 mounted at READY, LOAD (first file), LOAD"SECOND",
`multi.t64:second`, attach only plus LOAD. x128 in C64 and C128 mode
autostarts a T64. Disk traps: LOAD"PROG",8 from a D64 with true drive
emulation off works again in x64sc (the release before this fix gave ?DEVICE
NOT PRESENT). T64 LOAD also with the CPU turbo on (x64sc, x64). xvic, xpet,
xplus4, xcbm2 and x64dtv start to READY with traps on. Disk autostart of a
PRG (true drive emulation) unchanged.

---

## 17. HardSID USB: HardSID 4U, UPlay and Uno driven directly over USB

Files: `src/lib/libhardsidusb/` (new), `src/sid/hardsidusb.c`,
`src/hardsidusb.h`, `src/sid/sid.c/.h`, `src/sid/sid-resources.c`,
`src/sid/sid-cmdline-options.c`, `src/sid/sid-snapshot.c/.h`, `src/sound.c`,
`src/arch/gtk3/widgets/settings_hardsidusb.c/.h`,
`src/arch/gtk3/uisettings.c`, `src/arch/sdl/menu_sid.c`, `configure.ac`,
`doc/vice.texi`

**Why:** VICE's HardSID support goes through the vendor's `hardsid.dll`, which
works only on Windows with the vendor driver. This engine talks to the unit's
USB protocol itself, on Windows, Linux and macOS.

**What:** merged from Max Vilkki's branch
([gitlab.com/dahliazone/c64/vice-hardsid-usb](https://gitlab.com/dahliazone/c64/vice-hardsid-usb),
`hardsid-usb` at 8e6dde6240, 2026-11-24; library and driver changes up to
73ae91c81c, 2026-12-07, taken on 2026-12-07: the scheduler trim rides out a
host that stalls for a few ms and catches up (Windows, SDL2), the library's
Windows test suite, `copy_text()` without `strncpy`, a log line when a
socket warning no longer applies; his socket "no chip" fix was already in
our address mapping and his SDL menu labels are for menu items we
replaced), without its development notes, upstream patch write-ups and
build scripts:

- **SID engine 9, "HardSID USB"** (`-sidenginemodel 2304` for a 6581, `2305`
  for an 8580). Up to four SIDs on the unit's sockets. Which chip sits in
  which socket (`-hsusbchip1` ... `-hsusbchip4`), favourite sockets per model
  (`-hsusbprefer6581`, `-hsusbprefer8580`), cycle exact or low latency
  timing, latency 10-200 ms, pitch corrected to the emulated machine's clock
  or raw, and the unit's clock error in ppm.
- The unit is silenced on pause, in menus, the monitor and warp, and the
  status bar says when it can't be played. Snapshots keep the SID registers.
- **GTK3:** a HardSID USB settings page of its own (in the audio settings, next to SID; the clock correction in ppm added by this fork) with the
  unit's status. **SDL:** the same settings in the SID menu.
- Its own library, `libhardsidusb`: libusb on Windows and Linux (on Windows
  with the WinUSB driver, bound once with [Zadig](https://zadig.akeo.ie)),
  IOKit on macOS. Unit tests and the `hsusb-probe` tool are in its `tests/`
  and `tools/`.
- **Fork fix:** `SetProcessInformation` is looked up at run time. MinGW
  declares it only for Windows 8 and later, so the Windows build failed, and
  Windows 7 doesn't have it.

**Build:** on by default when libusb-1.0 (or IOKit) is found;
`--enable-hardsidusb` makes configure stop if it isn't, `--disable-hardsidusb`
leaves it out. MSYS2: `pacman -S mingw-w64-x86_64-libusb`. From
v3.10-gsync-9 the Windows release has it, and with libusb it also has
USBSID-Pico support; `libusb-1.0.dll` is in the zip.

**Using a unit on Windows:** uninstall the vendor driver in Device Manager,
bind **WinUSB** to "HardSID 4U" (USB ID 6581:8580) with Zadig, replug, then
choose the "HardSID USB" engine. Programs that use `hardsid.dll` won't see
the unit after that (Zadig can put the vendor driver back).

**Reads of OSC3 / ENV3 (2026-11-30):** the unit can't be read back in time
over USB (VICE sends the writes ahead, the unit plays them a latency later), so
`$D41B` / `$D41C` used to give VICE's fallback, the CPU clock counter: random
numbers from voice 3 noise came out as a counting sequence and ENV3 was
nonsense. Now a silent FastSID runs next to the unit (`src/sid/sid.c`): it gets
the same register writes, its samples are computed in step with the sound
system and thrown away, and reads of `$1B` / `$1C` come from it. The unit still
makes all of the sound. Tested without a unit (the engine reads the same way):
a noise voice on voice 3 sampled by a C64 loop gives ENV3 at its sustain level
and noise-like OSC3 (98 different values, no counting pattern), like reSIDfp;
`vice/out/fitwork/montest/hsusbreadtest.py`.

**Old hardsid.dll driver removed (Windows, 2026-11-30):** VICE's old
"HardSID" engine on Windows only loaded the vendor's `hardsid.dll`; with WinUSB
bound for "HardSID USB" that DLL can't reach the unit. The older HardSID
cards it was made for are ISA and PCI cards, and PCs have not had ISA or PCI
slots for years; their driver didn't work on 64-bit Windows anyway. So the
driver (`hardsid-win32-drv.c`, `hs-win32-dll.c`, `hs-win32.h`) is gone and configure
no longer defines `HAVE_HARDSID` on Windows. The "HardSID" engine is no longer
listed there; a saved `SidEngine` of it falls back to the default engine. The
Linux "HardSID" engine (old ISA/PCI cards through the kernel driver) stays.

Tested: the merged tree builds (MinGW64, the release options), x64sc lists the
engine and its options, and the CPU/Lorenz tests give the same results as
before the merge. Tested on real hardware on Windows by a user (reported
2026-11-30): HardSID USB works.

**Sockets by address (2026-12-06):** each socket now plays the SID at the
address chosen for it, and the engine is listed once; see section 24.

## 18. Monitor: screen editor, C64 font, PETSCII or screen code text

Files: `src/monitor/mon_memory.c`, `src/monitor/mon_memory.h`,
`src/monitor/monitor_network.c`, `src/monitor/monitor_network.h`, `src/monitor/mon_util.c`,
`src/monitor/mon_file.c`, `src/monitor/mon_memmap.c`, `src/monitor/montypes.h`,
`src/monitor/monitor.c`, `src/monitor/mon_lex.l`, `src/monitor/mon_parse.y`,
`src/monitor/mon_command.c`, `src/monitor/mon_disassemble.c`,
`src/monitor/mon_disassemble.h`, `src/arch/gtk3/uimon.c`,
`src/arch/gtk3/widgets/settings_monitor.c`,
`src/arch/gtk3/widgets/base/unicodehelpers.c`

**Why:** to edit memory on screen like on a real C64: list it with `m`, move
the cursor up to a line, type over the bytes and press Return; the same for
code listed with `d`.

**What:**
- `m` lines can be sent back as input. They already start with `>` (enter
  data), but the text column after the bytes was parsed too. A hex dump line
  (`>C:0400  20 20 ...   text`) is now cut at the first run of three or more
  spaces after its bytes. Only lines of exactly that form are changed, so
  strings, decimal bytes and normal `>` lines are not; a hand-typed `>` line
  with a three-space gap loses what follows the gap. This also makes copying
  and pasting `m` lines work over telnet.
- `d` lines can be sent back too (`mon_disassemble_edited_line()`), as
  machine code monitors on the C64 do it. A line of the form `d` prints
  (`.C:c000  A9 00       LDA #$00`; memory space optional, a register dump
  after ` - ` ignored) is compared with what `d` shows at that address now:
  if the instruction was changed, it is assembled there (`a C:c000 LDA
  #$05`), and VICE then waits for the next instruction as after any `a`
  (Return on its own ends that); otherwise the bytes of the line are
  written (`>C:c000 a9 05`), so editing only the bytes works too and an
  unchanged line changes nothing. A `d` line sent while `a` is waiting is a
  line of its own (assembling there ends first). Label lines and anything
  else are left alone.
- Screen editor in the GTK3 monitor window, C64 style: Up leaves the prompt and
  the arrow keys move the cursor over the visible screen; typing overwrites,
  Backspace rubs out, Delete moves the rest of the row left; Return sends the
  line under the cursor (a monitor prompt at its start is dropped) and the
  cursor goes back to the prompt; Down onto the prompt row returns to it.
  Command history is on Page Up / Page Down (and Ctrl+P / Ctrl+N), since the
  arrow keys move the cursor now. The cursor position linenoise expects is kept
  with the terminal's saved cursor and restored before any monitor output.
- The same screen editor over telnet (PuTTY), in `monitor_network.c`. On the
  client's first telnet command VICE offers WILL ECHO and WILL/DO SGA and asks
  DO NAWS (window size). Once the client agrees to both and sends its size, it
  is in character mode: VICE clears its screen, echoes and edits itself, and
  keeps a copy of the client's screen. Every byte sent goes through that copy,
  the cursor is placed with absolute moves, and wrapping follows xterm/PuTTY (a
  character in the last column wraps only when the next one comes). At the
  prompt the keys edit the command line (Left/Right, Home/End, Backspace,
  Delete, Ctrl+A/E/K/U/L, history on Page Up/Down and Ctrl+P/N). Up leaves the
  prompt and works as in the window; Insert also moves the rest of the row
  right. A window resize redraws the screen from the copy, and so does Ctrl+L.
  Keys typed ahead (a paste) run line by line, each after its own prompt. In
  character mode any key stops a running machine (before, the first line did).
  Anything but printable ASCII is sent as `.`, so every cell is one column on a
  UTF-8 terminal. A client that refuses ECHO or SGA, or sends no window size,
  stays in line mode as before; plain clients (no IAC) are not affected.
- Setting "Editing" on Settings > Monitor: screen editor (default) or line
  editing as in upstream VICE (Up/Down = command history in the window, PuTTY
  edits lines itself), resource `MonitorScreenEditor`
  (`-monscreeneditor` / `+monscreeneditor`). Changing it switches a connected
  telnet client right away (WONT ECHO / WILL ECHO).
- Setting "Files on device 0" on Settings > Monitor: folder for monitor files
  on device 0 (`s`, `l`, `bs`, `bl`, `v` with device 0), screenshots
  (`scrsh`) and `memmapsave` (shared helper `mon_file_path()`), resource
  `MonitorFilePath` (`-monfilepath <path>`). Empty (default) = VICE's current
  directory as before (monitor command `cd`); full paths are used as given.
- Text column of memory dumps: PETSCII (as before) or screen codes, resource
  `MonitorTextColumn` (`-montextcolumn 0|1`), monitor command
  `textmode [petscii|screen]`, and "Memory dump text" on Settings > Monitor.
- "C64 font" button on Settings > Monitor: sets the monitor font to Pet Me 64
  (comes with VICE), which shows the real C64 characters, graphics and reversed
  ones included.
- Fix: the Pet Me (PET font) upper case screen code output used the Pet Me 64
  code points.

Tested: the `>` cut and `textmode` through the remote monitor of a headless
x64sc (`vice/out/fitwork/montest/montest.py`, 14 checks); the bundled Pet Me
64 has a glyph for every code point the monitor uses. The screen editor in the
window: tested on Linux (WSL build on a private Xvfb, keys typed with xdotool,
`vice/out/fitwork/montest/monwin_test.sh`): an `m` line and a `d` line
(instruction, then only the bytes) edited with Up/Home/Right and sent with
Return, checked by saving the memory and with screenshots. The telnet screen editor: 40 checks with a client
that negotiates byte for byte like PuTTY (captured from plink) and shows the
output in the pyte terminal emulator; Ctrl+L redraws from VICE's copy, which
must give the same screen (`vice/out/fitwork/montest/telnettest.py`), covering
line and screen editing, 80-column and wrapped lines, scrolling, a split
escape sequence, a paste, resizes, and a client that refuses character mode.
Also checked there: switching the Editing setting off and on while
connected, and save/load on device 0 and a screenshot into MonitorFilePath (45 checks),
and `d` lines edited on the screen: the instruction, then only the bytes (55
checks). `d` lines through the remote monitor: `vice/out/fitwork/montest/
disedittest.py` (20 checks: instruction and bytes edits, unchanged line,
shorter instruction, a line while `a` waits, register dump, label line, no
memory space / lower case, drive memory `8:`).
Not yet tried in PuTTY itself.

## 19. Screenshots and video: CSDb screenshot, GPU CRT shader screenshot and video

Files: `src/screenshot.c`, `src/screenshot.h`, `src/raster/raster.c`,
`src/vicii/vicii.c`, `src/viciisc/vicii.c`, `src/monitor/monitor.c`,
`src/monitor/mon_command.c`, `src/arch/shared/uiactions.c`,
`src/arch/shared/uiactions.h`, `src/arch/gtk3/actions-media.c`,
`src/arch/gtk3/uimachinemenu.c`

**Why:** CSDb asks for screenshots "pixel exact without filters (in Vice use
the built in ALT+C command)". VICE's own screenshot is already unfiltered (the
palette picture before any rendering, 1:1 pixels), but its size follows the
border mode, so with Full or Debug borders it is not the usual 384x272.

**What:**
- "Save CSDb screenshot (unfiltered PNG)" in the Snapshot menu of the VIC-II
  machines (x64sc, x64, x128, xscpu64, x64dtv), action `screenshot-csdb` (a
  hotkey can be set for it). Saves `vice-csdb-<date>.png` in the current
  directory, like the quicksave screenshot.
- The picture is always the one with VICE's normal borders: 384x272 on PAL,
  384x247 on NTSC. With Full or Debug borders it is cut out of the larger
  frame; with no borders it can't be made and VICE says so.
- The VIC-II code tells where that picture is (new `normal_*` fields of
  `screenshot_t`; other chips give the whole screen).
- Monitor: `scrsh "file" 5` saves a CSDb screenshot (into the monitor file
  folder of section 18 if one is set).

GPU CRT shader screenshot (DirectX on Windows, OpenGL on Linux/macOS):
- "Save GPU CRT shader screenshot (1440x1080)" in the Snapshot menu, action
  `screenshot-shader`, monitor `scrsh "file" 6`. Saves `vice-crt-<date>.png`:
  the picture as the GPU CRT shader draws it (scanlines, mask, curvature,
  afterglow, halation), 1440x1080, the picture centred with the window's
  aspect ratio, black around the tube.
- The render thread draws the shader's screen pass once more into its own
  1440x1080 texture (DirectX) or framebuffer (OpenGL, glReadPixels) and reads
  it back; the window, G-Sync pacing and the beam
  simulation don't change it. While paused or in the monitor it is drawn from
  the current afterglow picture. The requester waits up to 2 seconds.
- "Auto" mask size gives a 3 pixel R/G/B triad in the capture (auto would
  pick the 2 pixel magenta/green mask at 1080 lines); a set size is kept.
- Needs render filter "GPU CRT shader"; else VICE says so.

GPU CRT shader video (ffmpeg driver):
- "Record the GPU CRT shader picture (1440x1080)" on the video page of the
  recording dialog, resource `RecordShaderVideo` (`-recordshadervideo`).
  With render filter "GPU CRT shader" the video shows the shader picture.
- While recording, the render thread draws every new emulated frame once more
  at 1440x1080 into a ring of 8 buffers, tagged with its emulated frame number
  (`screenshot_frame_counter()`, set on the frame when the emulator hands it
  to the renderer). `screenshot_record()` gives the finished frames to the
  driver in order. The emulator never waits for the GPU.
- The driver times a shader frame from its frame number, counted from the
  frame where ffmpeg started (with the sound), not from when it arrived; so
  frames that come a frame or two late keep their place next to the sound. A
  frame the renderer didn't capture (no free buffer) leaves a gap, counted in
  the log.
- H.264 keeps the 2x pixel doubling (2880x2160): measured, a 3 pixel RGB mask
  keeps only 25 % of its colour in plain 4:2:0 at 1440x1080, 99 % doubled.
  The bit rate is at least 30 Mbit/s for shader videos (the default 800 kbit/s
  is for the plain picture).

Tested: headless x64sc (PAL and NTSC) and x64: the CSDb screenshot is the
same picture as a normal screenshot with normal borders, also with Full and
Debug borders; with no borders it is refused
(`vice/out/fitwork/montest/csdbtest.py`).
Shader screenshot: tested with the OpenGL renderer (Linux build in WSLg,
`vice/out/fitwork/montest/crtshottest.py wsl:<x64sc>`): 1440x1080, black
around the tube, picture centred, R/G/B mask stripes 1 pixel each, no stripes
with the mask off, refused without the shader. The DirectX path builds but is
not tried on screen yet (the Windows session was locked:
`crtshottest.py <GUI x64sc.exe>` checks it).

Shader video: tested with the OpenGL renderer in WSLg and a flash + beep
program (`vice/out/fitwork/avsync/flashbeep.asm`, `analyze.py`): 2000 frames
(40 s), none missing, 2880x2160 at 50.125 fps; sound 1.7 ms before the
picture, drift 0.3 ms/min. A plain recording gives the same (-1.7 ms), so
the old path is unchanged. DirectX builds, not seen yet.

## 19b. Sound: silent at once on exit

Files: `src/sound.c`, `src/sound.h`, `src/arch/gtk3/gtk3main.c`

**Why:** closing VICE or VSID left the sound device repeating its last
buffer (a stutter loop) for as long as the shutdown took: the device is only
closed at the end of `machine_shutdown()`, after the windows are torn down
and the settings are saved, and a looping device (DirectSound) keeps playing
its buffer until then.

**What:** `main_exit()` first holds the emulation at a safe point (mainlock)
and calls `sound_exit_silence()`: the device is suspended (silence written
and stopped, as for pause), and from then on `sound_flush()` writes nothing
and `sound_resume()` does nothing, so the emulation can't start it again
before `sound_close()`. The host clock paces the emulation meanwhile.

## 20. Sound: FastSID in warp mode (opt-in, warp about 50-75 % faster)

Files: `src/sound.c`, `src/sound.h`, `src/sid/sid.c`,
`src/arch/gtk3/widgets/settings_sound.c`

**Why:** with reSIDfp the SID emulation is the slowest part of warp. VICE's
"sound emulation in warp" off makes warp fast, but then the SID isn't run at
all, so programs that read it (voice 3 oscillator `$D41B` as random numbers,
envelope `$D41C`) get frozen values.

**What:** new setting "Use the fast FastSID engine in warp mode" on Settings >
Audio > Sound, resource `SoundWarpFastSID` (`-soundwarpfastsid` /
`+soundwarpfastsid`), off by default. While warp runs, reSID / reSIDfp are
replaced by FastSID; when warp ends the chosen engine comes back. The SID
chips are closed and opened again with the other engine from the registers
VICE keeps (the same as changing the SidEngine setting does), but the sound
device stays open. FastSID and hardware engines are not replaced.

**Off by default** because FastSID answers SID reads differently: the voice 3
oscillator `$D41B`, the envelope `$D41C` and the open bus value come from
FastSID during warp, not from the chosen engine. The VICE testbench runs every
test with `-warp`, so with the setting on its SID suite gave 133 error / 3 ok
against upstream r45942's 22 / 147; `SID/busvalue`, `SID/osc3-wave0`,
`SID/env_test` and `SID/envelope` (14 tests) all fail with it on and pass with
it off. Cost of the default (headless x64sc on an Apple Silicon laptop, idle
BASIC, 100 M cycles = 101.5 s PAL, median of 3): reSIDfp in warp 13.97 s (7.3x
real time), FastSID in warp 9.50 s (10.7x). Keeping reSIDfp's reads while
FastSID makes the sound would still need reSIDfp clocked every cycle, which is
the cost FastSID saves, so the setting stays an opt-in for warp speed when the
program doesn't depend on exact SID reads. The Linux package smoke
(`vice/build/github-actions/smoke-package.py`) runs `busvalue.prg` and
`osc3-wave0.prg` with `-warp` at the default settings.

At warp end, notes that are still held start their envelope again (no engine
can take over another's internal state: reSIDfp's state transfer is disabled
upstream and FastSID's is empty); the sound jumps there anyway.

Tested (headless x64sc, `vice/out/fitwork/warpbench2.py`, 100 M cycles, median
of 3): reSIDfp in warp 11.1x real time before, 19.6x with FastSID in warp (=
FastSID chosen, 20.0x); reSID 20.1x. x64: about 22x before, 61.3x now. What
limits warp after this (`vice/out/fitwork/warpbench3.py`): in x64sc its
cycle exact chip emulation itself (24.8x with no drive and sound off; the
1541 costs about 17 %, the SID now about 2 %); x64 reaches 107x without drive
and sound. With a noise voice on voice 3 read by a
C64 loop, `$D41B` keeps changing and `$D41C` stays at sustain before, during
and after warp; the log shows one switch each way and none with the option off
(`vice/out/fitwork/montest/warpsidtest.py`).

Not while recording: as long as a sound recording device is open (VSID
WAV / MP3 export in "Fast (warp)" mode, `-warp` with `-soundrecdev`, a
recording started from the menu), warp keeps the chosen engine, so the file
has the chosen engine and its filter settings. `sound_open` checks this
again after it has opened the recording device, so the order (warp first or
recording first) doesn't matter. Found when every reSIDfp filter setting gave
the same headless warp render; plain warp still runs FastSID (3.2 s against
5.0 s for the same run).

## 21. Linux: one-command build script

Files: `vice/build/linux/build.sh`, `vice/build/Makefile.am`, `README.md`

**Why:** the repository has no `configure` (it is generated by `autogen.sh`),
so `./configure && make` after cloning fails, and a user asked why autogen
isn't run automatically. Git can't run anything on clone or pull.

**What:** `vice/build/linux/build.sh`, run after cloning and after every
`git pull`: `--deps` installs the Debian/Ubuntu build packages (other
distributions get the list), it checks the tools, runs `autogen.sh` when
`configure` is missing or older than `configure.ac`, `autogen.sh` or a
`Makefile.am`, configures in `vice/out/linux` (with `--enable-gtk3ui
--with-fastsid --enable-midi`; extra options after `--`, a change of options
configures again), builds and installs into `~/.local` (`--prefix`,
`--no-install`, `--clean`, `--jobs`). README: "Build on Linux"; the macOS
instructions get `--with-fastsid` (FastSID in warp, HardSID USB reads).

Tested in WSL (Ubuntu 24.04) from a fresh clone: first run 1 min 45 s
(autogen, configure, build, install), second run 5 s (nothing to regenerate);
the installed x64sc runs with the GPU shader and FastSID in warp.

## 22. Sound: retry a failing sound device instead of switching sound off

Files: `src/sound.c`

**Why:** a Linux user had no sound after a fresh start until they went to the
sound settings: "Enable sound emulation" was unticked. VICE switches sound off
for good (and unticks it) on any sound device error; at startup PulseAudio /
PipeWire may not take the stream yet, so one early failure was enough.

**What:** errors of the playback device (opening, writing, flushing) close it
and VICE tries again 1, 2, 3, 4 and 5 s later, with sound left on; the log
says so ("Trying again in 2 s (2 of 5)", then "The sound device works
again"). Only after 5 failed retries does it give up as before (dialog, sound
off). After 10 s of working sound, or when the user switches sound on, the
count starts over. A device that doesn't exist, SID engine errors and the
recording device are handled as before.

Tested (headless x64sc, the WAV file device pointed into a folder that doesn't
exist yet, `vice/out/fitwork/montest/soundretrytest.py`): the folder appearing
after 3 s gives two retries, then the device opens and sound stays on; a
folder that never appears gives five retries 1..5 s apart and then the old
"giving up". Builds on Linux (WSL).

**Windows too (2026-11-30):** `vice\build\windows\build.cmd` finds MSYS2
(`C:\msys64` or `MSYS2_ROOT`) and runs `vice/build/windows/build.sh` in its
MINGW64 shell: `--deps` installs the MSYS2 packages (pacman), then the same
autogen / configure (the release options) / build steps in `vice\out\windows`,
and `make bindist` to a ready-to-run folder `GTK3VICE-3.10-local-win64`
(`--name`, `--no-dist`, `--clean`). README: "Build on Windows".
A committed `.gitattributes` now keeps every clone LF, whatever
`core.autocrlf` says: Git for Windows checks out CRLF by default, and VICE's
build then fails ("generated infocontrib.h contains content that is not valid
iso-8859-x"); `*.cmd`/`*.bat` get CRLF; the 69 files upstream keeps as CRLF
are left alone. Tested from a fresh clone with Git for Windows' defaults:
first run 8.5 min, second run 18 s, the folder has the same 1226 files as the
release zip and x64sc starts.


## 23. reSIDfp-grue: the fork's reSIDfp under its own name; VSID-only player

Files: `src/sid/sid-resources.c`, `src/arch/gtk3/widgets/sidsoundwidget.c`,
`src/arch/gtk3/widgets/mixerwidget.c`

**Why:** the fork's reSIDfp has a different 6581 filter model, settings and
chip profiles from upstream's reSIDfp (sections 6 and on). A listener comparing
the two needs to see which one plays.

**What:** the engine is shown as "reSIDfp-grue" in the SID model list
("6581 (reSIDfp-grue)", also when it is the only engine), the SID settings
headings and the mixer sliders. Resource and command-line names are unchanged
(`SidEngine` 2 = reSIDfp), so settings files and scripts still work; texts such
as "the reSIDfp default" still mean upstream's values.
Since section 24 the engine list shows engines only ("reSIDfp-grue"); SID #1's
model is chosen in the SID table.


## 24. Multi-SID: $D400 sharing, stereo panning, per-SID chip profiles; clearer SID settings

Files: `src/sid/sid.c/.h`, `src/sid/sid-resources.c/.h`,
`src/sid/sid-cmdline-options.c`, `src/sid/residfp.cc`,
`src/lib/libresidfp/src/` (Filter6581, FilterModelConfig6581, SID),
`src/c64/psid.c`, `src/sid/hardsidusb.c`, `src/hardsidusb.h`,
`src/arch/gtk3/widgets/` (sidsoundwidget, sidenginemodelwidget,
sidfilterpresets, vsidmixerwidget, settings_hardsidusb, settings_usbsid
(new)), `src/arch/gtk3/uisettings.c`, `src/arch/gtk3/uivsidwindow.c`,
`src/arch/sdl/menu_sid.c`, `doc/vice.texi`

**Why:** extra SIDs could only sit at addresses of their own, always played
hard left/right, and all used SID #1's filter settings, so two different 6581s
(or a 6581 and its fitted profile next to another chip) couldn't be heard
together. VSID ignored a tune's own SID setup. And the SID settings had grown
into one long page: three engine entries per engine, profile import/export
buttons squeezed next to one list, the USBSID-Pico options at the bottom of
the SID page, and SID #1's model only "above" in the engine list.

**What, sound:**

- **Several SIDs at $D400:** an extra SID can share an address with SID #1 or
  another SID; all of them get the writes (e.g. two chips playing the same
  tune, one per side).
- **Stereo panning:** `SidPanning` on: each SID at its own pan, `SidPan`,
  `Sid2Pan` ... `Sid10Pan` (-100 left .. 100 right, e.g. -30/+30). Off: the
  classic layout, SID #1 left, SID #2 right, ...
- **VSID takes the SID setup from the tune header** (2SID/3SID: the extra
  SIDs' count, addresses and models) and puts the user's own extra SIDs back
  for the next single-SID tune.
- **Per-SID reSIDfp 6581 chip profiles:** `Sid2Profile`/`Sid2ProfileData` ...
  `Sid10Profile`/`Sid10ProfileData` (`-sid2profile`, `-sid2profiledata` ...).
  An extra SID is "Same as SID #1" or has a profile of its own. Changes to a
  SID's own values apply while it plays (no chip restart: sample-identical to
  starting with the new values, tested headless); values out of range are
  clamped to the sliders' limits.
- `SidProfile`: the name of SID #1's last chosen profile, so the settings show
  it again after a restart (it doesn't change the sound).

**What, settings (GTK3), less cluttered and clearer:**

- **One entry per engine** (Fast SID, ReSID, reSIDfp-grue, HardSID USB,
  USBSID-Pico ...) instead of "6581 (reSIDfp-grue)", "8580 (reSIDfp-grue)",
  "8580 + digi boost (reSIDfp-grue)" and so on. **SID #1's model** is chosen
  in its own row of the SID table: 6581 or 8580 with a **Digi boost** tick box
  (8580 only); switching engine keeps the model if the engine has it. Pages
  without the SID table (VIC-20, Plus/4, PET, CBM-II, DTV) get a "SID model"
  row. `SidEngine`/`SidModel` and `-sidenginemodel` are unchanged.
- **One SID table** (Settings > Audio > SID and the VSID main window): for
  each SID its address, model, 6581 profile and pan, and an **Edit...** button
  per SID: SID #1's opens its filter window (all sliders, capacitors, curve,
  saved settings), an extra SID's opens sliders of its own that change only
  that SID, live, with "Copy SID #1's settings" and "Save as profile...".
- **Import profile... / Export profile...** in one row under the table;
  Export asks which SID's settings go into the file (SID #1 or an extra 6581
  with settings of its own).
- **HardSID USB page:** each socket has its chip and the **address** it plays
  (the SID at that address); "Plays" shows the SID or why a socket is silent.
  One "HardSID USB" engine entry (the model doesn't matter for it). The old
  "which socket each SID plays on" and "auto: a 6581 tries ..." settings are
  gone (`SidHardSIDUSBSocket<n>`, `SidHardSIDUSBPrefer6581/8580`,
  `-hsusbsidN`, `-hsusbprefer*`); new: `SidHardSIDUSBSocketAddress1-4`,
  `-hsusbaddress1-4` (socket 1 plays $D400 by default).
- **USBSID-Pico page:** its read mode, stereo mode, buffer diff and buffer
  size moved off the SID page to a page of their own, next to HardSID USB.
  Upstream's multiboard board order list (d2f1413b61, `SidUSBSIDBoards`,
  shown with more than one board) is on this page too, not on the SID page
  (merge 2026-12-07).

Tested headless: classic two-SID output bit-identical to before, the profile
checks, live profile changes, the HardSID USB socket mapping (log of every
case, a SID added while running; `vice/out/multisid/hsusb/hsusb_test.py`), and
`SidProfile` load/save. The new GTK windows and the HardSID USB mapping on a
real unit are not tested yet.

## 25. Releases: macOS and Linux packages built by GitHub

Files: `.github/workflows/release-packages.yml`, `.github/workflows/crt-shaders.yml`

**Why:** the Windows zip is built by hand; Mac and Linux users had to build
from source. The macOS source-build checks ran on every push and failed
whenever GitHub had no macOS runner free (a failure mail with nothing
compiled).

**What:** when a release is published, GitHub builds a macOS arm64 `.dmg`
and a Linux amd64 `.tar.gz` (Ubuntu 24.04) from the release tag with
muhmi's `vice/build/github-actions/package-gtk3.py` and attaches them to the
same release, next to the Windows zip. The `.dmg` is ad-hoc signed, not
notarised: macOS asks for permission on the first start. It can be run by
hand for an existing tag (Actions, "Release packages"). The CRT shader and
macOS source-build checks now run only on published releases or by hand.


## 26. reSIDfp-grue: faster 6581 filter with fitted profiles (same output)

Files: `src/lib/libresidfp/src/` (Filter.h, Integrator6581.h/.cpp)

**Why:** the fitted chip profiles switch on the fork's extra 6581 model
features (mixer/summer spread, Vth offset ...), which made reSIDfp about 2.5x
slower than with upstream's defaults; that costs CPU when the profiles play and
slows the profile fits.

**What:** each voice's mixer level is computed once per cycle (the mixer spread
needed it twice), and the Vth-offset integrator keeps its VCR gate voltage in a
small memo table (it depends on one value that stays in a narrow range while a
sound plays; cleared when the cutoff changes). The arithmetic is unchanged:
output is bit-identical to before (checked on the four fit test programs with
seven profiles and the defaults), about 14 % faster with a profile.
