# macOS package omitted the fast C64 emulator

Enabling `--enable-x64` compiled the fast emulator, but the macOS bindist's
hard-coded `EMULATORS` list omitted it. The packaged-binary smoke check failed
with `FileNotFoundError` for `VICE.app/Contents/Resources/bin/x64`.

The native build and installed-prefix checks both ran x64 successfully, ruling
out a compiler or configure failure. The bindist now includes x64 when the
configured build produced it. `vice/build/github-actions/smoke-package.py:smoke`
checks the packaged fast and cycle-exact binaries, so a missing executable is
detected after copying the application out of its disk image.

This failure established no defect in the shader compiler or Metal library.
