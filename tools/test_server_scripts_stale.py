#!/usr/bin/env python3
"""tools/server_scripts_stale.py on a small tree it writes.

    python3 tools/test_server_scripts_stale.py

A pack revconfig's directory under pack/ (tools/pack_revconfig_init.py) is not
an input of the script pack -- sscompile does not read it -- so a revconfig
generated after a compile leaves the pack current; any other file under pack/
newer than the pack still makes it stale.
"""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "server_scripts_stale.py")
FRESH, STALE = 1, 0


def put(root, rel, text, when):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as fh:
        fh.write(text)
    os.utime(path, (when, when))


class Stale(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="server_scripts_stale.")
        self.tree = os.path.join(self.root, "tree")
        self.out = os.path.join(self.tree, "server/scripts/build")
        put(self.tree, "server/scripts/a.rs2", "[proc,a]\n", 1000)
        put(self.tree, "pack/obj.alloc", "60000=x\n", 1000)
        put(self.tree, "configs/all.obj.compack", "0=y\n", 1000)
        put(self.out, "script.dat", "", 2000)
        put(self.out, "script.idx", "", 2000)

    def tearDown(self):
        shutil.rmtree(self.root)

    def run_tool(self):
        return subprocess.run([sys.executable, TOOL, "--tree", self.tree, "--out", self.out],
                              capture_output=True, text=True).returncode

    def test_current(self):
        self.assertEqual(self.run_tool(), FRESH)

    def test_revconfig_dir_is_not_an_input(self):
        put(self.tree, "pack/osrs243/pack_revconfig_osrs243.ini", "[pack]\n", 3000)
        put(self.tree, "pack/osrs243/tables/obj.client.alloc", "60000=x\n", 3000)
        self.assertEqual(self.run_tool(), FRESH)

    def test_other_pack_subdir_still_is(self):
        put(self.tree, "pack/extra/npc.alloc", "62000=z\n", 3000)
        self.assertEqual(self.run_tool(), STALE)

    def test_pack_file_still_is(self):
        put(self.tree, "pack/obj.alloc", "60000=x\n60001=w\n", 3000)
        self.assertEqual(self.run_tool(), STALE)


if __name__ == "__main__":
    unittest.main()
