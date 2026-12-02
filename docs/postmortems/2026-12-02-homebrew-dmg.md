# Homebrew formula DMG extraction

The first formula install reached `hdiutil attach` and failed with "Device not
configured" in Homebrew's extraction context. The same cached DMG mounted with
the same read-only flags outside Homebrew. A broken or corrupt image was
therefore disproved; sandbox device access remained the suspected cause, without
a collected sandbox denial trace.

`vice/build/github-actions/package-gtk3.py::macos_archive` packages the intact
signed app from the DMG into a tarball. The formula can extract that archive
without mounting a disk image. The packaging test
`PackagingTests.test_macos_tarball_preserves_bundle_bytes_modes_and_symlinks`
checks that this preserves file bytes, executable modes and symlinks.

The rc2 DMG app and extracted tarball app had identical content-tree SHA-256
`8b1c53517d882771a81b2e09905a04cefb701d44a3f424a3c036b8d0e2077064` and identical
ad-hoc CDHash `ca98929a08e8feb8a90f19b860fc245afb26bb62`. Deep strict signature
verification passed after extraction. The tree digest includes sorted relative
paths, permission modes, symlink targets and file-content SHA-256 values.

Reference: [Homebrew formula staging](https://github.com/Homebrew/brew/blob/HEAD/Library/Homebrew/download_strategy/abstract_download_strategy.rb).

The initial tarball install also exposed Homebrew's dynamic-linkage fixup:
bundled dylibs changed, invalidating the app's resource seal. The formula's
`post_install_steps` ad-hoc signs the installed app after that fixup. Its `brew test`
checks the resulting deep strict signature. Archive identity is a transport
property; the installed signature is regenerated locally.

Reference: [Homebrew linkage fixup](https://github.com/Homebrew/brew/blob/HEAD/Library/Homebrew/formula_installer.rb).
