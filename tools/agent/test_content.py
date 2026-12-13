"""torirs_agent.py `content`: which content repository a private tree is made
from (content_git_dir). No worktree is made here.

    python tools/agent/test_content.py
"""
import os
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import torirs_agent  # noqa: E402


def git(*args, cwd=None):
    subprocess.run(["git"] + list(args), cwd=cwd, check=True, capture_output=True)


class ContentRepository(unittest.TestCase):
    def test_this_repository_resolves_to_the_content_repository(self):
        """From this worktree -- whose OSRS-Content may be an EMPTY folder, as
        in a fresh package worktree -- the content repository is found, never
        the main one (whose HEAD has no osrs-content/)."""
        git_dir, commit = torirs_agent.content_git_dir()
        probe = subprocess.run(["git", "--git-dir", git_dir, "cat-file", "-e", commit + ":osrs-content/meta.ini"])
        self.assertEqual(probe.returncode, 0, "%s at %s holds osrs-content/meta.ini" % (git_dir, commit))
        main = subprocess.run(["git", "-C", torirs_agent.REPO_ROOT, "rev-parse", "--absolute-git-dir"],
                              capture_output=True, text=True).stdout.strip()
        self.assertNotEqual(os.path.normcase(os.path.abspath(git_dir)), os.path.normcase(os.path.abspath(main)))

    def test_a_repository_with_no_content_is_refused(self):
        with tempfile.TemporaryDirectory() as root:
            git("init", "-q", cwd=root)
            os.makedirs(os.path.join(root, "OSRS-Content"))
            with open(os.path.join(root, "readme"), "w") as f:
                f.write("x\n")
            git("add", "readme", cwd=root)
            git("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "-m", "x", cwd=root)
            with self.assertRaises(RuntimeError) as refused:
                torirs_agent.content_git_dir(repo_root=root)
            self.assertIn("no content repository found", str(refused.exception))

    def test_from_a_folder_that_is_not_a_content_checkout_is_refused(self):
        with tempfile.TemporaryDirectory() as root:
            with self.assertRaises(RuntimeError) as refused:
                torirs_agent.content_git_dir(source=root)
            self.assertIn("is not a checkout of the content repository", str(refused.exception))


if __name__ == "__main__":
    unittest.main()
