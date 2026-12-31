#!/usr/bin/env python3
"""check_lowmemory_blocks.py: a manifest that beats its revision's [memory@lowmemory] is refused, one that
states both is not."""
import os
import subprocess
import sys
import tempfile
import unittest

CHECK = os.path.join(os.path.dirname(os.path.abspath(__file__)), "check_lowmemory_blocks.py")


class Blocks(unittest.TestCase):
    def run_check(self, manifest):
        with tempfile.TemporaryDirectory() as root:
            with open(os.path.join(root, "client_revconfig_x.ini"), "w") as f:
                f.write("[memory]\nworld_ahead_mb=8\ncache_locs=9\n[memory@lowmemory]\nworld_ahead_mb=0\n")
            path = os.path.join(root, "manifest_x.ini")
            with open(path, "w") as f:
                f.write("[ui:boot]\nclient_revconfig=client_revconfig_x.ini\n" + manifest)
            return subprocess.run([sys.executable, CHECK, path], capture_output=True, text=True)

    def test_plain_key_that_beats_the_block(self):
        run = self.run_check("[revconfig:memory]\nworld_ahead_mb=8\n")
        self.assertEqual(run.returncode, 1)
        self.assertIn("world_ahead_mb= beats [memory@lowmemory]", run.stderr)

    def test_stated_in_both(self):
        run = self.run_check("[revconfig:memory]\nworld_ahead_mb=8\n"
                             "[revconfig:memory@lowmemory]\nworld_ahead_mb=2\n")
        self.assertEqual((run.returncode, run.stderr), (0, ""))

    def test_a_key_that_the_block_does_not_have(self):
        self.assertEqual(self.run_check("[revconfig:memory]\ncache_locs=1\n").returncode, 0)


if __name__ == "__main__":
    unittest.main()
