# WASM pacing and audio output boundaries

The live repeat check assumed spare display callbacks. A trace with a correct
mean content cadence had one new frame per callback and no capacity for repeats.
Controlled callback budgets separated that case from a broken doubling path.
They also exposed repeats timed from a late actual present instead of its
planned deadline, missing repeat slots even at 120/144 Hz.

The SC confirming pass exceeded its p95 interval bound while the renderer ran
both blur passes with halation disabled. After removing that unused work, a
confirming pass met the unchanged bound. A halation pixel comparison retained
coverage of the enabled path; arbitrary host-load tolerance remained unproven.

Audio energy was counted before constructing the scheduled buffer. Replacing
that buffer with silence passed the original assertions. Observing samples at
AudioBufferSourceNode.start() and destination connections caught the mutation.
That still missed a source connected and immediately disconnected before
playback. Sampling an analyser between the source graph and destination caught
both silence and disconnection on the live path.
The analyser still returned energy with its destination edge removed. Tracking
successful connect/disconnect calls and checking that edge when reading samples
rejected an isolated analyser whose input remained active.

A changed halation picture did not prove the blur ran: mixing with an empty
glow texture also changed the picture by darkening it. Checking preserved
brightness in a uniform region rejected the skipped-blur mutation.
The regressions are in [pacing.mjs](../../wasm/tests/pacing.mjs) and
[emulator.spec.js](../../wasm/tests/emulator.spec.js). Browser callbacks and
scheduled buffers did not prove physical scanout or speaker output.
