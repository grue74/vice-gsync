import importlib.util
from pathlib import Path
import unittest
from unittest.mock import patch

SPEC = importlib.util.spec_from_file_location("check_tap", Path(__file__).with_name("check-tap.py"))
check_tap = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(check_tap)


class CheckTapTests(unittest.TestCase):
    def test_requires_matching_version_url_and_digest(self):
        url = "https://github.com/muhmi/vice-gsync/releases/download/v3.10-rc5/vice-gsync-3.10-macos-arm64-abcdef.tar.gz"
        asset = {"name": "vice-gsync-3.10-macos-arm64-abcdef.tar.gz",
                 "browser_download_url": url, "digest": "sha256:" + "a" * 64}
        release = {"tag_name": "v3.10-rc5", "assets": [asset], "draft": False}
        formula = f'  url "{url}"\n  version "3.10-rc5"\n  sha256 "{"a" * 64}"\n'
        self.assertTrue(check_tap.matches(formula, release))
        for old, new in (('version "3.10-rc5"', 'version "3.10-rc4"'),
                         ("abcdef", "123456"), ("a" * 64, "b" * 64)):
            with self.subTest(field=old):
                self.assertFalse(check_tap.matches(formula.replace(old, new), release))
        self.assertFalse(check_tap.matches(formula, {**release, "draft": True}))

    def test_stale_tap_fails_at_deadline(self):
        with patch.object(check_tap.sys, "argv", ["check-tap.py", "v3.10-rc5"]), \
                patch.object(check_tap, "api", return_value={}), \
                patch.object(check_tap, "tap_formula", return_value="stale"), \
                patch.object(check_tap, "matches", return_value=False), \
                patch.object(check_tap.time, "monotonic", side_effect=[0, 0, 1200]), \
                patch.object(check_tap.time, "sleep") as sleep:
            with self.assertRaisesRegex(SystemExit, "stale.*20 minutes"):
                check_tap.main()
        sleep.assert_called_once_with(30)


if __name__ == "__main__":
    unittest.main()
