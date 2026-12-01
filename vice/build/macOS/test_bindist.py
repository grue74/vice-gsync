import os
import subprocess
import tempfile
import unittest
from pathlib import Path


class BindistTests(unittest.TestCase):
    def test_git_ref_suffix_is_a_single_directory_component(self):
        script = Path(__file__).resolve().parents[2] / "src/arch/shared/make-bindist_osx.sh"
        prefix = script.read_text().split("# define emulators and command line tools")[0]
        for ref, suffix in (
            ("main", "main"),
            ("feature/topic", "feature-topic"),
            ("release/v3.10/test", "release-v3.10-test"),
        ):
            with self.subTest(ref=ref), tempfile.TemporaryDirectory() as temporary:
                result = subprocess.run(
                    ["bash", "-c", prefix], cwd=temporary, text=True, capture_output=True,
                    env={**os.environ, "DEPS_PREFIX": "/unused", "CODE_SIGN_ID": "-",
                         "UI_TYPE": "HEADLESS", "VICE_VERSION": "3.10", "GITHUB_REF_NAME": ref},
                )
                self.assertEqual(result.returncode, 0, result.stderr)
                arch = os.uname().machine.replace("_", "-")
                self.assertEqual([path.name for path in Path(temporary).iterdir()],
                                 [f"vice-{arch}-headless-3.10-{suffix}"])


if __name__ == "__main__":
    unittest.main()
