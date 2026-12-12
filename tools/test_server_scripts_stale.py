#!/usr/bin/env python3
"""tools/server_scripts_stale.py on a small tree it writes.

    python3 tools/test_server_scripts_stale.py

The tree's own tables are its revision's folder, pack/<rev>/ (meta.ini
`rev_name`). Its `.names`/`.pack`/`.compack` files are inputs of the script
pack; the pack revconfig tools/pack_revconfig_init.py writes beside them, its
subfolders (`tables/`) and another world's folder are not -- sscompile does
not read them -- so a revconfig generated after a compile leaves the pack
current.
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
        put(self.tree, "meta.ini", "[cache]\nrev_name = osrs243\n", 1000)
        put(self.tree, "server/scripts/a.rs2", "[proc,a]\n", 1000)
        put(self.tree, "pack/osrs243/obj.names", "60000=x\n", 1000)
        put(self.tree, "configs/osrs243/all.obj.compack", "0=y\n", 1000)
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
        put(self.tree, "pack/osrs243/tables/obj.client.names", "60000=x\n", 3000)
        put(self.tree, "pack/osrs243/2_configs.server.pack", "9=npc\n", 3000)
        put(self.tree, "pack/osrs243/24_gamevals.pack", "0=x\n", 3000)
        self.assertEqual(self.run_tool(), FRESH)

    def test_other_world_is_not_an_input(self):
        put(self.tree, "pack/osrs1/npc.names", "z\n", 3000)
        self.assertEqual(self.run_tool(), FRESH)

    def test_other_table_still_is(self):
        put(self.tree, "pack/osrs243/npc.names", "z\n", 3000)
        self.assertEqual(self.run_tool(), STALE)

    def test_pack_file_still_is(self):
        put(self.tree, "pack/osrs243/obj.names", "60000=x\nw\n", 3000)
        self.assertEqual(self.run_tool(), STALE)

    def test_no_revision_is_an_error(self):
        os.remove(os.path.join(self.tree, "meta.ini"))
        self.assertEqual(self.run_tool(), 2)


if __name__ == "__main__":
    unittest.main()
