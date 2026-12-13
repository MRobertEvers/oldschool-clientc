#!/usr/bin/env python3
"""tools/cache_upgrade.py's steps after a first-seen unpack (step 5), on small
trees this test writes. Hermetic.

    python3 tools/test_cache_upgrade_first_seen.py
"""

import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cache_upgrade as cu  # noqa: E402


def put(root, rel, text):
    p = Path(root) / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(text, encoding="utf-8")


class Steps(unittest.TestCase):
    """osrs243 -> osrs244. Script 1 is unchanged and names nothing the merge
    renamed; script 2 is unchanged but calls a proc the merge renamed; script 3
    changed; script 4 was deleted by 244."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="cache_upgrade."))
        self.old, self.x = self.root / "old", self.root / "work"
        self.raw_old, self.raw_new = self.root / "raw_osrs243", self.root / "raw_osrs244"
        put(self.old, "meta.ini", "[cache]\nrev_name = osrs243\n")
        put(self.x, "meta.ini", "[cache]\nrev_name = osrs244\n")
        put(self.raw_old, "meta.ini", "[cache]\nrev_name = osrs243\n")
        put(self.raw_new, "meta.ini", "[cache]\nrev_name = osrs244\n")
        put(self.old, "pack/osrs243/12_clientscripts.pack",
            '1=quiet file("osrs243/quiet")\n2=caller file("osrs243/caller")\n'
            '3=busy file("osrs243/busy")\n4=gone file("osrs243/gone")\n')
        for name, body in (("quiet", "$count"), ("caller", "~old_proc($slot)"),
                           ("busy", "$width = 1;"), ("gone", "")):
            put(self.old, "scripts/osrs243/%s.cs2" % name, "[proc,%s]\n%s\n" % (name, body))
        # The raw decompiles: 1 and 2 unpack to the same value (the same raw
        # decompile) in both caches, 3 not; first seen (step 5) keyed them so.
        put(self.raw_old, "pack/osrs243/12_clientscripts.pack", "1=quiet\n2=caller\n3=busy\n4=gone\n")
        put(self.raw_new, "pack/osrs244/12_clientscripts.pack", "1=quiet\n2=caller\n3=busy\n")
        for raw, busy in ((self.raw_old, "$int0 = 1;"), (self.raw_new, "$int0 = 2;")):
            put(raw, "scripts/quiet.cs2", "[proc,script1]\n$int0\n")
            put(raw, "scripts/caller.cs2", "[proc,script2]\n~script9($int0)\n")
            put(raw, "scripts/busy.cs2", "[proc,script3]\n%s\n" % busy)
        # The work copy after step 5: 1 and 2 named in place, 3 a fresh
        # decompile in the new revision's folder, 4 not in the new pack.
        shutil.copytree(self.old / "scripts", self.x / "scripts")
        put(self.x, "pack/osrs244/12_clientscripts.pack",
            '1=quiet file("osrs243/quiet")\n2=caller file("osrs243/caller")  // calls a proc\n'
            '3=busy file("osrs244/busy")\n')
        put(self.x, "scripts/osrs244/busy.cs2", "[proc,busy]\n$int0 = 2;\n")
        # The name merge renamed proc old_proc.
        put(self.x, "port/cache_upgrade_names_244.tsv",
            "header\nheader\nscripts/osrs243/old_proc.cs2\t9\told_proc\tnew_proc\tx\n")

    def tearDown(self):
        shutil.rmtree(self.root)

    def test_cs2(self):
        cu.step_cs2(self.old, self.raw_old, self.raw_new, self.x, "244", lambda m: None)
        pack = (self.x / "pack/osrs244/12_clientscripts.pack").read_text()
        # Unchanged and untouched by the merge: still the old revision's file.
        self.assertIn('1=quiet file("osrs243/quiet")\n', pack)
        # Unchanged, but a name in it changed: the new revision's own copy.
        self.assertIn('2=caller file("osrs244/caller")  // calls a proc\n', pack)
        self.assertEqual((self.x / "scripts/osrs244/caller.cs2").read_text(),
                         "[proc,caller]\n~new_proc($slot)\n")
        self.assertEqual((self.x / "scripts/osrs243/caller.cs2").read_text(),
                         "[proc,caller]\n~old_proc($slot)\n")
        # Changed: the fresh decompile, with the curated local names carried.
        self.assertEqual((self.x / "scripts/osrs244/busy.cs2").read_text(), "[proc,busy]\n$width = 2;\n")

    def test_removed_scripts(self):
        cu.step_removed_scripts(self.x, self.raw_old, self.raw_new, "244", lambda m: None)
        self.assertEqual((self.x / "port/removed_cs2_244.pack").read_text().splitlines()[1:], ["4=gone"])
        self.assertTrue((self.x / "scripts/osrs243/gone.cs2").exists())

    def test_repoint(self):
        p = self.x / "pack/osrs244/12_clientscripts.pack"
        cu.repoint(p, {1: "osrs244/quiet"})
        self.assertTrue(p.read_text().startswith('1=quiet file("osrs244/quiet")\n2=caller'))


if __name__ == "__main__":
    unittest.main()
