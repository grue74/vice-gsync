# vice-gsync: a personal fork of VICE

## About this fork (vice-gsync)

This fork is upstream VICE with three kinds of changes:

- **Video stability:** smooth, evenly paced output, especially on VRR
  (G-Sync / FreeSync) displays.
- **Audio tweaks:** a more tunable reSIDfp SID filter, closer to real chips
  and boards.
- **Missing features:** things real hardware or other tools have and VICE
  lacked.

Details, reasons and settings for each change are in
[FORK-CHANGES.md](FORK-CHANGES.md). Windows builds are on the
[releases page](https://github.com/grue74/vice-gsync/releases).

### Build on macOS (GTK3)

Install the Xcode command line tools (`xcode-select --install`) and
[Homebrew](https://brew.sh/), then run from the clone's root:

```sh
sh vice/build/macOS/install-deps.sh
export PATH="$(brew --prefix)/bin:$PATH"
cd vice
./autogen.sh
./configure --enable-gtk3ui
make -j "$(sysctl -n hw.ncpu)"
```

The emulators are in `vice/src/` (`x64sc`, `x128`, `vsid`, etc.).
`vice/src/x64sc --console --version` prints the version without initializing GTK.
Add `--enable-x64` to configure to build the older `x64` emulator too.
See [macOS build notes](vice/doc/building/macOS-Howto.txt) for installation,
SDL2 and optional dependencies.

### Work so far

Video:
- Frame pacing: frames shown on a steady clock, not in audio-driven bursts.
- Each frame shown twice on fast displays, so VRR stays away from its minimum refresh rate.
- DirectX flip model swap chain, VRR in a window and in borderless fullscreen.
- CRT beam simulation (rolling scan), with persistence and phosphor afterglow (Windows).
- Swap chain retry instead of rebuilding the device every frame.
- Same pacing in the Linux/X11 OpenGL renderer (new, so far tested only under WSL).
- GPU CRT shader render filter: curvature, scanline beams, phosphor mask, glow, afterglow (see below).
- Monochrome monitors in the GPU CRT shader: black & white, green or amber phosphor (`-VICIIcrtshadermonitor 1|2|3`).

Audio (reSIDfp):
- Separate filter capacitors C1/C2, like a real board with 10 % parts; presets.
- 6581 DAC kink (2R/R ratio) for the cutoff steps at bit carries.
- 6581 snake resistor, resonance strength, op-amp gain, resonance Q.
- 6581 waveform DAC zero level (wave offset).
- 6581 cutoff curve shape with nine knots and a live curve graph.
- Every filter setting can be changed live while a tune plays.
- Named filter settings: save every filter value under a name, load it later.
- 6581 chip profiles: got rid of the cluttered list of 58 artist-name profiles (each only set the filter range) and replaced it with a few full profiles, fitted to real chip recordings and tuned by ear (6581R3, 6581R4, 6581R4 Hard Track).
- VSID window fits laptop screens (the SID panel scrolls).
- Slider guide: [reSIDfp-6581-filter-guide.html](reSIDfp-6581-filter-guide.html).
- Fix: no `std::call_once`, which crashed MinGW PGO builds.

Features:
- HardSID USB: HardSID 4U / UPlay / Uno played directly over USB, no vendor driver (by Max Vilkki).
- Ultimate 64 style CPU turbo, 1-48 MHz, in x64sc and x64 (U64 registers); tick box and light on the status bar.
- Ultimate Command Interface (UCI) emulation: DOS, TCP/UDP network, control targets (netsid runs); its own settings page.
- Sound is kept in warp mode when recording, so netsid captures are complete.
- VSID: a full SID panel with every filter slider.
- VSID: export tunes to MP3, FLAC, Ogg Vorbis or WAV, with song lengths and fade-out.
- Video recording: audio and video stay in sync; ffmpeg recording works on Windows.
- WASAPI sound driver on Windows.
- Status bar mixer: C1/C2 and the other filter sliders.
- Larger settings dialog; pages that don't fit scroll.
- Refresh rate shown with two decimals.
- CMake / Visual Studio (MSVC + vcpkg) build.
- Remote monitor works with telnet clients such as PuTTY.
- Monitor screen editor, in the monitor window and over telnet (PuTTY): move the cursor up to an `m` line, type over the bytes, press Return; C64 font and PETSCII or screen code text. Settings > Monitor: screen editor or line editing, folder for device 0 files.
- CSDb screenshot: unfiltered PNG with the normal borders (384x272 on PAL), whatever the border mode (Snapshot menu).
- GPU CRT shader screenshots and videos: the shader picture (scanlines, mask, curvature, afterglow) at 1440x1080, sound in sync.
- Warp about 75 % faster with reSIDfp: FastSID runs the SID while warp is on (the SID still answers reads); the chosen engine comes back after.
- Windows release with MIDI, ethernet, FastSID, GIF screenshots, MP3 decoding, web links, HardSID USB and USBSID-Pico built in.

Fixes:
- Kernal traps work again: T64 files load and autostart, LOAD from disk with true drive emulation off works (broken upstream since 2026-11-21).
- T64 with several files is attached, not autostarted; LOAD works at once.
- Much faster GUI on Windows: the GUI fonts stay cached.
- MIDI bytes sent at the real wire speed.

### GPU CRT shader

Render filter **GPU CRT shader** draws a CRT look on the GPU at the screen's
own resolution, over VICE's own PAL/NTSC colour: curvature, scanline beams,
phosphor mask, glow and afterglow. DirectX on Windows, OpenGL 3.2+ on Linux.
Turn it on and tune it on the **GPU CRT shader** settings page, or in
**Settings → GPU CRT shader controls...**, a small window that stays open
beside the emulator so every change shows while it runs. Each setting is also a
command line option (below for the C64; other machines use their chip name
instead of `VICII`). All settings: [FORK-CHANGES.md](FORK-CHANGES.md), section 13.

![GPU CRT shader controls window](doc/gpu-crt-shader/controls-window.png)

The pictures below are computed with a CPU copy of the shader (the same
formulas) from a real VICE frame at 3840×2160, not screen captures. The
whole-screen pictures are scaled down; the crops are 1:1 and the zooms show each
screen pixel as a block. A phosphor mask only looks right unscaled, so look at
the zooms on a scaled (HiDPI) display.

**Default:** curved screen, rounded corners, scanlines 60.
`-VICIIfilter 3`

![Default settings](doc/gpu-crt-shader/01-default.jpg)
![Default settings, 1:1 crop](doc/gpu-crt-shader/01-default-crop.png)

**Flat screen, sharp monitor lines:** curved screen off, corners 10, scanlines
100, line thickness 0, bright line widening 100.
`-VICIIfilter 3 +VICIIcrtshadercurved -VICIIcrtshadercorner 10 -VICIIcrtshaderscanlines 100 -VICIIcrtshaderbeamwidth 0 -VICIIcrtshaderbeamgrow 100`

![Flat screen, sharp scanlines](doc/gpu-crt-shader/02-flat-sharp.jpg)
![Flat screen, sharp scanlines, 1:1 crop](doc/gpu-crt-shader/02-flat-sharp-crop.png)

**TV look:** slot mask 60, halation 25, vignette 30, scanlines 70, thickness 50.
`-VICIIfilter 3 -VICIIcrtshadermasktype 2 -VICIIcrtshadermask 60 -VICIIcrtshaderhalation 25 -VICIIcrtshadervignette 30 -VICIIcrtshaderscanlines 70 -VICIIcrtshaderbeamwidth 50`

![TV look with slot mask](doc/gpu-crt-shader/03-tv-slot.jpg)
![TV look, 1:1 crop](doc/gpu-crt-shader/03-tv-slot-crop.png)
![TV look, 4x zoom](doc/gpu-crt-shader/03-tv-slot-zoom4x.png)

**Aperture grille** (Trinitron stripes), mask 60, halation 15, curvature and
corners 20:
`-VICIIfilter 3 -VICIIcrtshadermasktype 1 -VICIIcrtshadermask 60 -VICIIcrtshaderhalation 15 -VICIIcrtshadercurvature 20 -VICIIcrtshadercorner 20`

![Aperture grille, 1:1 crop](doc/gpu-crt-shader/04-grille-crop.png)
![Aperture grille, 4x zoom](doc/gpu-crt-shader/04-grille-zoom4x.png)

**Dot mask** with convergence error 30, vignette 20:
`-VICIIfilter 3 -VICIIcrtshadermasktype 3 -VICIIcrtshadermask 60 -VICIIcrtshaderhalation 15 -VICIIcrtshadervignette 20 -VICIIcrtshaderconvergence 30`

![Dot mask, 1:1 crop](doc/gpu-crt-shader/05-dot-crop.png)
![Dot mask, 4x zoom](doc/gpu-crt-shader/05-dot-zoom4x.png)

**Convergence error 100:** red and blue beams beside the green one, near the
picture's left edge (3× zoom).
`-VICIIcrtshaderconvergence 100`

![Convergence error, 3x zoom](doc/gpu-crt-shader/06-convergence-zoom3x.png)

The mask size is picked from the picture height (4 pixels per triad on a 4K
screen); set it with `-VICIIcrtshadermasksize 2|3|4|6`. Phosphor afterglow
(`-VICIIcrtshaderafterglow`, ms) and its colour (`-VICIIcrtshaderafterglowcolour`)
show only in motion.

---

This is **not** the official VICE repository. It is a personal fork of the
official git mirror, [VICE-Team/svn-mirror](https://github.com/VICE-Team/svn-mirror),
which mirrors the [VICE subversion repo](https://sourceforge.net/p/vice-emu/code/HEAD/tree/).
Please don't report problems with this fork's changes to the VICE team.

For news, documentation, developer information, [visit the VICE website](https://vice-emu.sourceforge.io/).

## Download official VICE
* [Official Releases](https://vice-emu.sourceforge.io/#download)
* [Snapshot builds of the latest code](https://github.com/VICE-Team/svn-mirror/releases)
