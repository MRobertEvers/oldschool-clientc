#!/usr/bin/env python3
"""tools/check_client_ids.py: a server-only id in a client cache fails."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_client_ids as c  # noqa: E402


def put(root, rel, text):
    p = root / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(text)


class Test(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.tree = Path(self.dir.name)
        put(self.tree, "configs/all.npc.compack", "0=hans\n1=man\n")
        # 40 pinned (a client holds it); ghost and wisp are server-only: 41, 42.
        put(self.tree, "pack/npc.names", "40=client_npc\nghost\nwisp\n")
        put(self.tree, "ported/lane/pack/npc.names", "39=lane_npc\n")

    def tearDown(self):
        self.dir.cleanup()

    def test_clean(self):
        self.assertEqual(c.leaks(str(self.tree), {9: [0, 1, 39, 40]}), [])

    def test_server_only_record_in_client_cache(self):
        self.assertEqual(c.leaks(str(self.tree), {9: [0, 1, 40, 42]}), [("npc", 42, "wisp")])

    def test_other_groups_are_their_own_namespaces(self):
        # obj has no tables and no member index: nothing to say about it.
        self.assertEqual(c.leaks(str(self.tree), {10: [41, 42]}), [])
        put(self.tree, "configs/all.obj.compack", "50=coins\n")
        put(self.tree, "pack/obj.names", "pouch\n")
        self.assertEqual(c.leaks(str(self.tree), {10: [42, 50]}), [])
        self.assertEqual(c.leaks(str(self.tree), {10: [50, 51]}), [("obj", 51, "pouch")])

if __name__ == "__main__":
    unittest.main()
