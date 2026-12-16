#!/usr/bin/env python3
"""tools/server_scripts_stale.py on a small tree it writes.

    python3 tools/test_server_scripts_stale.py

The inputs of a world's script pack are what its lists name
(pack/<world>/script.packsources and the dbtable, varp and varbit lists beside
it), the lists themselves and the world folder's own `.pack` tables. The pack
revconfig tools/pack_revconfig_init.py writes beside them, its subfolders,
another world's folder and a file no list names are not -- sscompile does not
read them -- so a revconfig generated after a compile leaves the pack current.
The pack's place is the world's pack revconfig `[sources] scripts`.
"""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "server_scripts_stale.py")
FRESH, STALE, ERROR = 1, 0, 2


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
        self.out = os.path.join(self.tree, "build/scripts/osrs243")
        put(self.tree, "meta.ini", "[cache]\nrev_name = osrs243\n", 1000)
        put(self.tree, "pack/osrs243/pack_revconfig_osrs243.ini",
            "[sources]\ncontent = ../..\nrev = osrs243\nscripts = ../../build/scripts/osrs243\n", 1000)
        put(self.tree, "pack/osrs243/script.packsources",
            "// the scripts\nscripts/feature/osrs243/a.rs2\nscripts/feature/osrs243/a.constant\n", 1000)
        put(self.tree, "pack/osrs243/varp.packsources", "scripts/feature/osrs243/a.varp\n", 1000)
        put(self.tree, "scripts/feature/osrs243/a.rs2", "[proc,a]\n", 1000)
        put(self.tree, "scripts/feature/osrs243/a.constant", "^a = 1\n", 1000)
        put(self.tree, "scripts/feature/osrs243/a.varp", "[a]\n", 1000)
        put(self.tree, "pack/osrs243/obj.pack", "0=y\n60000=x\n", 1000)
        put(self.out, "script.dat", "", 2000)
        put(self.out, "script.idx", "", 2000)

    def tearDown(self):
        shutil.rmtree(self.root)

    def run_tool(self, *extra, out=True):
        argv = [sys.executable, TOOL, "--tree", self.tree] + (["--out", self.out] if out else []) + list(extra)
        return subprocess.run(argv, capture_output=True, text=True)

    def code(self, *extra, out=True):
        return self.run_tool(*extra, out=out).returncode

    def test_current(self):
        self.assertEqual(self.code(), FRESH)

    def test_out_from_the_pack_revconfig(self):
        self.assertEqual(self.code(out=False), FRESH)
        put(self.tree, "scripts/feature/osrs243/a.rs2", "[proc,a]\n;\n", 3000)
        self.assertEqual(self.code(out=False), STALE)

    def test_print_out(self):
        result = self.run_tool("--print-out", out=False)
        self.assertEqual(result.returncode, 0)
        self.assertEqual(os.path.normpath(result.stdout.strip()), os.path.normpath(self.out))

    def test_print_out_other_world(self):
        put(self.tree, "pack/torirs/pack_revconfig_torirs.ini",
            "[sources]\nscripts = ../../build/scripts/torirs\n", 1000)
        result = self.run_tool("--world", "torirs", "--print-out", out=False)
        self.assertEqual(result.returncode, 0)
        self.assertEqual(os.path.normpath(result.stdout.strip()),
                         os.path.normpath(os.path.join(self.tree, "build/scripts/torirs")))

    def test_listed_script_is(self):
        put(self.tree, "scripts/feature/osrs243/a.rs2", "[proc,a]\n;\n", 3000)
        self.assertEqual(self.code(), STALE)

    def test_listed_constant_is(self):
        put(self.tree, "scripts/feature/osrs243/a.constant", "^a = 2\n", 3000)
        self.assertEqual(self.code(), STALE)

    def test_record_list_file_is(self):
        put(self.tree, "scripts/feature/osrs243/a.varp", "[a]\nwholewrite=yes\n", 3000)
        self.assertEqual(self.code(), STALE)

    def test_list_is(self):
        put(self.tree, "pack/osrs243/script.packsources", "scripts/feature/osrs243/a.rs2\n", 3000)
        self.assertEqual(self.code(), STALE)

    def test_unlisted_file_is_not(self):
        put(self.tree, "scripts/feature/osrs243/b.rs2", "[proc,b]\n", 3000)
        put(self.tree, "scripts/other/torirs/c.rs2", "[proc,c]\n", 3000)
        self.assertEqual(self.code(), FRESH)

    def test_listed_file_missing_is(self):
        os.remove(os.path.join(self.tree, "scripts/feature/osrs243/a.constant"))
        self.assertEqual(self.code(), STALE)

    def test_revconfig_dir_is_not_an_input(self):
        put(self.tree, "pack/osrs243/pack_revconfig_osrs243.ini",
            "[sources]\nscripts = ../../build/scripts/osrs243\n", 3000)
        put(self.tree, "pack/osrs243/sub/obj.pack", "60000=x\n", 3000)
        put(self.tree, "pack/osrs243/2_configs.server.pack", "9=npc\n", 3000)
        put(self.tree, "pack/osrs243/24_gamevals.pack", "0=x\n", 3000)
        self.assertEqual(self.code(), FRESH)

    def test_other_world_is_not_an_input(self):
        put(self.tree, "pack/osrs1/npc.pack", "z\n", 3000)
        put(self.tree, "pack/osrs1/script.packsources", "scripts/feature/osrs1/z.rs2\n", 3000)
        self.assertEqual(self.code(), FRESH)

    def test_other_table_still_is(self):
        put(self.tree, "pack/osrs243/npc.pack", "z\n", 3000)
        self.assertEqual(self.code(), STALE)

    def test_pack_file_still_is(self):
        put(self.tree, "pack/osrs243/obj.pack", "0=y\n60000=x\nw\n", 3000)
        self.assertEqual(self.code(), STALE)

    def test_no_output_is_stale(self):
        os.remove(os.path.join(self.out, "script.idx"))
        self.assertEqual(self.code(), STALE)

    def test_no_revision_is_an_error(self):
        os.remove(os.path.join(self.tree, "meta.ini"))
        self.assertEqual(self.code(), ERROR)
        self.assertEqual(self.code(out=False), ERROR)

    def test_no_pack_revconfig_is_an_error(self):
        os.remove(os.path.join(self.tree, "pack/osrs243/pack_revconfig_osrs243.ini"))
        self.assertEqual(self.code(out=False), ERROR)
        self.assertEqual(self.code("--print-out", out=False), ERROR)

    def test_no_script_list_is_an_error(self):
        os.remove(os.path.join(self.tree, "pack/osrs243/script.packsources"))
        self.assertEqual(self.code(), ERROR)


if __name__ == "__main__":
    unittest.main()
