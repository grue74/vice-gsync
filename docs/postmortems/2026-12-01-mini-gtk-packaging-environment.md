# Mini GTK3 packaging exposed host-environment assumptions

The first Linux build needed the `file` utility for contributor-header generation.
Installing it let the native arm64 build complete, after which the version smoke
aborted because GTK required a display even for `--version` on that platform.
`smoke-package.py::smoke` now runs Linux version checks through `xvfb-run -a`;
`package-gtk3.py::LINUX_DEPS` includes xvfb and xauth for fresh amd64 containers.

The macOS build selected `/usr/bin/bison`, an Xcode stub on the Mini's
CommandLineTools-only installation, despite Homebrew bison already being installed.
The Homebrew binary returned version 3.8.2; system flex returned 2.6.4 and worked,
and byacc was absent. Only the keg-only bison directory needed precedence on the
build PATH. `package-gtk3.py::macos` applies it to configure and make.

The original Laptop package succeeded with full Xcode, so it did not disprove
either Mini-specific assumption. `test_packaging.py` verifies Linux-only display
wrapping, declared display dependencies, and Homebrew bison precedence. These
unit checks establish command construction, not a successful live runner build.
