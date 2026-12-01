# Slash-containing Git refs in macOS package directories

Appending the raw Git ref to the distribution name treated branch-name slashes
as path separators. The directory-creation prefix passed for main and failed
for slash-containing and nested refs. Flattening the slashes kept the suffix
inside one directory component. This prefix regression did not verify DMG creation.

Ref: `BindistTests.test_git_ref_suffix_is_a_single_directory_component` in
[test_bindist.py](../../vice/build/macOS/test_bindist.py).
