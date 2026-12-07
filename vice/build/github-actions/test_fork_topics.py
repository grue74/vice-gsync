import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


CHECKER = Path(__file__).resolve().parents[3] / "tools/check-fork-topics.py"
TOPIC_REF = "refs/remotes/origin/upstream/example"


class ForkTopicsTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.env = {**os.environ, "GIT_CONFIG_GLOBAL": os.devnull, "GIT_CONFIG_NOSYSTEM": "1"}
        self.git("init", "-q", "-b", "fixture")
        (self.root / "source.txt").write_text("topic implementation\n")
        self.git("add", "source.txt")
        self.git("commit", "-qm", "Add topic implementation")
        self.topic = self.git("rev-parse", "HEAD").stdout.strip()
        self.record(self.topic)

    def git(self, *args):
        return subprocess.run(
            ["git", "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", *args],
            cwd=self.root, env=self.env, text=True, capture_output=True, check=True,
        )

    def record(self, *commits):
        text = "# Recorded topics\n" + "".join(
            f"| `upstream/example` | `{commit}` | example |\n" for commit in commits
        )
        (self.root / "FORK-CHANGES.md").write_text(text)
        self.git("add", "FORK-CHANGES.md")
        self.git("commit", "-qm", "Record topic ancestry")

    def check(self):
        return subprocess.run([sys.executable, str(CHECKER)], cwd=self.root, env=self.env,
                              text=True, capture_output=True)

    def test_recorded_topics_survive_remote_ref_pruning(self):
        self.git("update-ref", TOPIC_REF, self.topic)
        self.assertEqual(self.check().returncode, 0)
        self.git("update-ref", "-d", TOPIC_REF)
        result = self.check()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.record()
        result = self.check()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no recorded topic commits", result.stderr)

    def test_unmerged_recorded_commit_fails_without_remote_refs(self):
        self.git("checkout", "-q", "--orphan", "unmerged")
        (self.root / "source.txt").write_text("unmerged implementation\n")
        self.git("add", "source.txt")
        self.git("commit", "-qm", "Add unrelated implementation")
        unmerged = self.git("rev-parse", "HEAD").stdout.strip()
        self.git("checkout", "-q", "fixture")
        self.record(unmerged)
        result = self.check()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(f"recorded commit {unmerged} is not merged", result.stderr)

    def test_live_ref_advances_and_duplicate_records_are_rejected(self):
        (self.root / "source.txt").write_text("advanced implementation\n")
        self.git("add", "source.txt")
        self.git("commit", "-qm", "Advance topic implementation")
        advanced = self.git("rev-parse", "HEAD").stdout.strip()
        self.git("update-ref", TOPIC_REF, advanced)
        result = self.check()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("branch tip is", result.stderr)
        self.record(advanced)
        self.assertEqual(self.check().returncode, 0)
        self.record(advanced, advanced)
        result = self.check()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("has 2 rows", result.stderr)


if __name__ == "__main__":
    unittest.main()
