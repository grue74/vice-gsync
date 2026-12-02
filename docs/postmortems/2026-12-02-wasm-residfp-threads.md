# WASM reSIDfp startup abort

The first WebAssembly ROM boot aborted in `FilterModelConfig6581` during
`std::thread` construction. The single-threaded Emscripten build could not start
the native table-generation workers. The ROMs had already loaded; correcting
the ROM search root alone did not remove this abort.

The isolated WASM source adaptation invokes the same table-generation jobs
sequentially, including the 8580 constructor and 6581 op-amp recalculation.
Both emulators then reached READY and produced SID PCM in the
[`WASM acceptance test`](../../wasm/tests/emulator.spec.js).
Native worker scheduling was unchanged. These checks do not establish
sample-for-sample audio equivalence with a native build.
