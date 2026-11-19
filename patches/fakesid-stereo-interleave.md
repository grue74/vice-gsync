# Hardware SID engines: clicks in stereo output (`fakesid_calculate_samples`)

A bug in stock VICE, found while testing HardSID USB, with a standalone fix for
upstream: [`fakesid-stereo-interleave.patch`](fakesid-stereo-interleave.patch).

| | |
|---|---|
| File | `vice/src/sid/sid.c`, `fakesid_calculate_samples()` |
| Introduced | trunk r43617 (2023-03-29, "provide fake sid hooks so hardsid can be used when fastsid is disabled", #195) |
| Patch base | trunk r46417 (this repository's `main`) |
| Fixed in this fork | commit `2a1590f117` on `hardsid-usb` |
| Affects | every hardware SID engine: HardSID, ParSID, USBSID, Catweasel MkIII (and HardSID USB in this fork) |

## Symptom

With a hardware SID engine and a 2SID tune, a crackle is heard. It comes and goes
from one run to the next. The real chips play correctly: a recording of the unit's
own output (a HardSID 4U on a Focusrite Scarlett 8i6, inputs 3+4) was as clean as
the same tune through flipSID. The crackle comes from VICE's own sound output, which
should be silent with a hardware engine. Here it went to the same audio interface,
the Mac's default output, so the two were heard mixed together.

Measured with `-sounddev wav` (vsid, What_Is_Love_2SID.sid, 48 kHz, stereo):

| | Non-zero samples | Content |
|---|---|---|
| Before | ~500 in 4.9 s (both channels) | isolated one-sample spikes, ~46–50 a second, on 64-sample (fragment) boundaries, up to −1.2 dBFS |
| After | 0 of 675,968 | silence |

## Cause

A hardware engine doesn't produce sound in VICE: its `sid_engine_t` hooks are
`fakesid_hooks`, whose `calculate_samples` is supposed to write silence:

```c
int fakesid_calculate_samples(struct sound_s *psid, short *pbuf, int nr,
                            int interleave, CLOCK *delta_t) {
    memset(pbuf, 0, 2 * nr);   /* nr samples, contiguous */
    return nr;
}
```

`sid_sound_machine_calculate_samples()` calls an engine with `nr` frames and
an `interleave` (`SOUND_OUTPUT_MONO` = 1, `SOUND_OUTPUT_STEREO` = 2), and the
engine is to write `nr` samples at that stride. reSID does, as
`buf[s++ * interleave]`. With stereo output and two SIDs:

```c
sid_engine.calculate_samples(psid[0], pbuf,     nr, SOUND_OUTPUT_STEREO, ...);
sid_engine.calculate_samples(psid[1], pbuf + 1, nr, SOUND_OUTPUT_STEREO, ...);
```

The buffer holds `2 * nr` samples. The `memset` clears `pbuf[0 .. nr-1]` and
`pbuf[1 .. nr]`, ignoring the stride: the first half of the buffer is cleared, and
`pbuf[nr+1 .. 2*nr-1]` is never written. Whatever the sound code left in that memory
is played. That's why the clicks vary from run to run, and why in this test they
fall on fragment boundaries.

### Which configurations

Read from `sid_sound_machine_calculate_samples()`; the 2SID stereo case is the one
measured:

- **Mono output** (the usual case with one SID): not affected. The temporary
  buffers there are filled at stride 1, so `nr` contiguous samples is right.
- **Stereo output, 2 SIDs and up:** affected. SIDs 1 and 2 are always written at
  stride 2 into the output buffer, and with 4 SIDs and up, SIDs 3 and 4 also go into
  a stereo temporary buffer.
- **Stereo output, 1 SID** (`SoundOutput` forced to stereo): affected too. SID 1 is
  written at stride 2 and then copied to the right channel, so the stale samples go
  to both channels.

## Fix

Clear the `nr` samples at the given stride, and nothing else: the other channel
belongs to the other SID's call.

```c
int fakesid_calculate_samples(struct sound_s *psid, short *pbuf, int nr,
                            int interleave, CLOCK *delta_t) {
    int i;

    for (i = 0; i < nr; i++) {
        pbuf[i * interleave] = 0;
    }
    return nr;
}
```

The cost is nothing to speak of (a fragment is 64 frames here), and mono output
behaves as before (`interleave` = 1).

## Applying the patch

The patch is against trunk r46417, with paths from the trunk root
(`vice/src/sid/sid.c`):

```sh
# SVN working copy of trunk
svn patch fakesid-stereo-interleave.patch
# or
patch -p1 < fakesid-stereo-interleave.patch

# git mirror
git am fakesid-stereo-interleave.patch     # with the message
git apply fakesid-stereo-interleave.patch  # without it
```

Checked: `git apply --check` and `patch -p1 --dry-run` both succeed on this
repository's `main` (trunk r46417).

## How it was found

1. Report: What_Is_Love_2SID.sid (two 8580s, second SID at `$D420`) crackled in
   vsid with HardSID USB, but not every time.
2. The unit's own output recorded from the Scarlett (inputs 3+4), VICE against
   flipSID with the same socket placement: spectra and transient counts were
   statistically the same, and VICE reported no late writes, underruns or
   stalls. Yet the owner heard VICE crackle and flipSID play clean.
3. The difference was what the recordings didn't include: VICE's own sound
   output, which went to the same interface. Captured with
   `-sounddev wav -soundarg out.wav`, it wasn't silent: one-sample spikes about
   50 times a second.
4. `fakesid_calculate_samples()` against how `sid.c` calls it in stereo pointed to
   the bug. After the fix, the same capture is all zeros.

The investigation and the patch were done with Claude Opus 5.5 (Anthropic) in
Claude Code, together with the author.
