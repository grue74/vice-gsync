# vice-gsync WebAssembly

Opt-in browser builds of the cycle-exact `x64sc` and fast `x64` C64 emulators.
Requires macOS or Linux (arm64/x64), Python 3.10+, Git, curl, tar, shasum, make, Autoconf,
Automake, Libtool, pkg-config, Flex and Bison. Node 26.14.0, Emscripten 7.0.1,
npm dependencies and Playwright Chromium are installed locally under this folder.

```sh
make -C wasm setup
make -C wasm build
make -C wasm test
make -C wasm mutant
make -C wasm test-sc
make -C wasm serve
```

`test` and `mutant` use fast `x64`; `test-sc` is an explicit cycle-exact
confirming pass. Boot and PRG loading use warp; cadence checks use normal speed.

Open <http://127.0.0.1:8765>. Fast `x64` is selected by default. Choose an emulator, click the canvas to type,
or load a PRG/D64. Audio starts after **Enable audio**. CRT controls cover
the native shader's parameters; WebGL2 and `EXT_color_buffer_float` are required.
The shader passes come from the GLSL ES 3.00 files in
[`Metal/generated`](../vice/data/Metal/generated), generated from the canonical
[`crt.hlsl`](../vice/data/Metal/crt.hlsl) by glslang 16.7.0 and SPIRV-Cross
1.4.363.0 through [`build-crt-shaders.ts`](../tools/build-crt-shaders.ts).
The build verifies the source/output hash manifest and rejects missing or stale
shaders. WebGL reflects the generated uniform block layout; parameter conversion
uses [`crt_shader_params.h`](../vice/src/arch/gtk3/crt_shader_params.h).

Pacing follows `requestAnimationFrame`. Automatic doubling needs a measured
display rate at least 2.2 times the emulated rate; forced doubling repeats only
as often as display callbacks permit. Browser callback timestamps measure
submission cadence, not physical scanout or VRR. The headless tests require
mean new-frame cadence within 10% of PAL and 95th-percentile interval error
below 1.5 measured display periods. Controlled callback tests cover
automatic/forced/off doubling and exhausted
display capacity. `make mutant` must kill ignored scanlines, silent buffers,
disconnected source/destination paths, skipped glow and disabled automatic doubling at their
respective assertions. Audio is sampled from an analyser in the destination path;
live connect/disconnect edges are checked at the same sample. Glow must preserve
brightness in a uniform screen region.

Test targets rebuild `dist` before Playwright runs; each browser mutant also
restages the shell and shaders. The fixed-frame pixel test compares the generated
passes against the pre-switch WASM renderer, checked in as
[`tests/fixtures/crt-renderer-730c15bf.js`](tests/fixtures/crt-renderer-730c15bf.js),
fed the native GLSL of revision `10b1630ff727179939401dff85417f1eaccc982c`
(read with `git show`, so it needs a clone with that history). Four deterministic frames cover history, glow, mask variants and mono,
with maximum RGB byte error 3/255 and mean error 0.25/255. An ignored-vignette
mutant must fail this comparison.

`build.mjs` stages tracked VICE sources in `.build`, adapts platform callbacks,
and calculates reSIDfp tables sequentially. Native source and build inputs are
untouched. `make -C wasm clean` removes `.build` and `dist`, retaining tools.
