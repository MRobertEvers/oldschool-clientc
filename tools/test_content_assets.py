#!/usr/bin/env python3
"""tools/content_assets.py against a stand-in cachepack. Hermetic.

    python3 tools/test_content_assets.py
"""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "content_assets.py")

# Writes what `cachepack unpack --assets` would, the same bytes every run.
FAKE_CACHEPACK = """#!/bin/sh
while [ $# -gt 0 ]; do
  case "$1" in --src) shift; SRC="$1";; esac
  shift
done
mkdir -p "$SRC/configs" "$SRC/maps"
printf '[cache]\\nrevision = 1\\n' > "$SRC/meta.ini"
printf '0=npc_0\\n' > "$SRC/configs/all.npc.compack"
printf 'm' > "$SRC/maps/m50_50.bin"
"""


class ContentAssets(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="content_assets.")
        self.cache = os.path.join(self.root, "cache.osrs1")
        os.makedirs(self.cache)
        with open(os.path.join(self.cache, "main_file_cache.dat2"), "wb") as f:
            f.write(b"\0" * 520)
        with open(os.path.join(self.cache, "xteas.json"), "w") as f:
            f.write("[]\n")
        self.content = os.path.join(self.root, "content")
        os.makedirs(self.content)
        self.cachepack = os.path.join(self.root, "cachepack")
        with open(self.cachepack, "w") as f:
            f.write(FAKE_CACHEPACK)
        os.chmod(self.cachepack, 0o755)
        self.target = os.path.join(self.content, "assets", "osrs1")

    def tearDown(self):
        shutil.rmtree(self.root)

    def run_tool(self, *extra):
        return subprocess.run(
            [sys.executable, TOOL, "--rev", "osrs1", "--cache", self.cache, "--content",
             self.content, "--cachepack", self.cachepack] + list(extra),
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    def test_writes_then_leaves_alone(self):
        first = self.run_tool()
        self.assertEqual(first.returncode, 0, first.stdout)
        self.assertIn("wrote", first.stdout)
        for rel in ("meta.ini", "configs/all.npc.compack", "maps/m50_50.bin", "xteas.json",
                    "assets.manifest"):
            self.assertTrue(os.path.isfile(os.path.join(self.target, rel)), rel)
        old = 1_000_000_000
        for d, _, files in os.walk(self.target):
            for name in files:
                os.utime(os.path.join(d, name), (old, old))
        again = self.run_tool()
        self.assertEqual(again.returncode, 0, again.stdout)
        self.assertIn("unchanged", again.stdout)
        for d, _, files in os.walk(self.target):
            for name in files:
                self.assertEqual(os.stat(os.path.join(d, name)).st_mtime, old, name)
        self.assertEqual(self.run_tool("--check").returncode, 0)

    def test_refuses_edited(self):
        self.assertEqual(self.run_tool().returncode, 0)
        with open(os.path.join(self.target, "configs/all.npc.compack"), "a") as f:
            f.write("1=edited\n")
        refused = self.run_tool()
        self.assertNotEqual(refused.returncode, 0)
        self.assertIn("edited   configs/all.npc.compack", refused.stdout)
        self.assertNotEqual(self.run_tool("--check").returncode, 0)
        forced = self.run_tool("--force")
        self.assertEqual(forced.returncode, 0, forced.stdout)
        with open(os.path.join(self.target, "configs/all.npc.compack")) as f:
            self.assertEqual(f.read(), "0=npc_0\n")

    def test_refuses_added_and_foreign(self):
        self.assertEqual(self.run_tool().returncode, 0)
        with open(os.path.join(self.target, "extra.txt"), "w") as f:
            f.write("x")
        refused = self.run_tool()
        self.assertNotEqual(refused.returncode, 0)
        self.assertIn("added    extra.txt", refused.stdout)
        # A directory this command did not write (no manifest).
        os.remove(os.path.join(self.target, "assets.manifest"))
        self.assertNotEqual(self.run_tool().returncode, 0)


if __name__ == "__main__":
    unittest.main()
