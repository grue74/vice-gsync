# HardSID USB for VICE — progress

The plan is in [`HARDSID-USB-PLAN.md`](HARDSID-USB-PLAN.md). Newest entries last.

This work is being done with Claude Code, using the Claude Opus 5.5 model, under the
direction of and with testing by the repository owner.

## Status

| Phase | State |
|---|---|
| 1. Repository | `main` mirrored from VICE-Team/svn-mirror (trunk at `83095dcbf3`, 2026-11-15); branch `hardsid-usb` created |
| 2. Understand | In progress |
| 3. Design | — |
| 4. Library | — |
| 5. Engine | — |
| 6. Build | — |
| 7. UI and docs | — |
| 8. Hardware tests | — |
| 9. Review | — |
| 10. Technical document | — |

## Log

### 2026-11-18

- Interviewed the owner; the decisions are in the plan.
- Findings before the design:
  - VICE's legacy HardSID engine uses `hardsid.dll` on Windows (`hs-win32-dll.c`) and
    `/dev/sid` on Linux (`hs-unix-linux.c`, for the old PCI/ISA cards), and has nothing
    for macOS.
  - The legacy USB path sends each write with its cycle delta, but a gap over 1,000 cycles
    becomes 0 and flushes. Timing is therefore exact only inside bursts; frame-to-frame
    timing follows VICE's host-paced emulation slices. There is no pitch correction.
  - On pause the legacy engine is not told anything, so a held note keeps sounding. In
    warp the writes stream through unthrottled.
  - USBSID-Pico (commit `de510b20c7`) is the template for a libusb-based engine:
    `--with-libusb`, `src/lib/libusbsiddrv`.
- Cloned the mirror, set the remotes (`upstream` = GitHub mirror, `origin` = GitLab) and
  created `hardsid-usb`.

## Open questions

- None yet.
