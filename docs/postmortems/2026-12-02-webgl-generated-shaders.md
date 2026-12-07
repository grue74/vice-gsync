# Generated CRT shaders in WebGL2

The WASM build failed after the native shared-shader switch because
`wasm/shaders.mjs` still extracted embedded GLSL symbols removed from
`opengl_renderer.c`. Loading the generated ES shaders then failed in headless
Chromium: its compiler required `#version` on the first line, ahead of the
licence notice. The ES emitter now retains that notice after the directive.

`wasm/tests/crt-reference.spec.js` compared four deterministic frames through
the generated passes and the pre-switch WASM renderer (`730c15bfd1f7`) with
original native GLSL (`190f09653b07`). Maximum and mean RGB byte differences
were zero, including glow, history, masks and monochrome. The existing browser
acceptance and controlled callback tests passed. These checks did not establish
physical display scanout timing or equivalence on other browser/GPU drivers.
