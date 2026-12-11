#!/usr/bin/env python3
"""tools/pack_pure_split.py's text logic on small blocks. Hermetic.

    python3 tools/test_pack_pure_split.py

What the merge does with the lines it writes is checked against the real
packer by the tool itself (--apply packs the server half before and after);
this holds the line arithmetic.
"""

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pack_pure_split as split  # noqa: E402

PURE = """// Unpacked by cachepack from a npc cache.

[hans]
name=Hans
desc=default
op1=Talk-to
op2=default
condop=default
category=default
param=param_5,3
param=param_6,4

[man]
name=Man
desc=default
op1=default
op2=Attack
condop=1,2,3
condop=4,5,6
category=7
param=default
"""


def blocks(text):
    return split.parse_blocks(text)[1]


class Split(unittest.TestCase):
    def test_pure_tree_moves_nothing(self):
        new_all, edits, stats = split.split_type(PURE, PURE)
        self.assertEqual(new_all, PURE)
        self.assertEqual(edits, [])
        self.assertEqual(stats["changed"] + stats["tree_only"], 0)

    def test_scalar_and_param(self):
        tree = (PURE.replace("desc=default\nop1=Talk-to", "desc=A man.\nop1=Talk-to")
                .replace("param=param_6,4", "param=param_6,9\nparam=param_3000,0"))
        _, edits, stats = split.split_type(tree, PURE)
        self.assertEqual(edits, [("hans", [("param", "param_6,9"), ("param", "param_3000,0"),
                                           ("desc", "A man.")])])
        self.assertEqual(stats["changed"], 1)

    def test_dropped_param_clears_the_map(self):
        tree = PURE.replace("param=param_5,3\n", "")
        _, edits, _ = split.split_type(tree, PURE)
        self.assertEqual(edits, [("hans", [("param", "default"), ("param", "param_6,4")])])

    def test_list_is_restated_after_its_marker(self):
        tree = PURE.replace("condop=4,5,6\n", "")
        _, edits, _ = split.split_type(tree, PURE)
        self.assertEqual(edits, [("man", [("condop", "default"), ("condop", "1,2,3")])])
        tree = PURE.replace("condop=1,2,3\ncondop=4,5,6", "condop=default")
        _, edits, _ = split.split_type(tree, PURE)
        self.assertEqual(edits, [("man", [("condop", "default")])])
        tree = PURE.replace("condop=default\ncategory=default",
                            "condop=9,9,9\ncategory=default")
        _, edits, _ = split.split_type(tree, PURE)
        self.assertEqual(edits, [("hans", [("condop", "9,9,9")])])

    def test_tree_only_record_moves_whole(self):
        tree = PURE + "\n[ours]\nname=Ours\nop1=default\n"
        new_all, edits, stats = split.split_type(tree, PURE)
        self.assertEqual(new_all, PURE)
        self.assertEqual(edits, [("ours", [("name", "Ours"), ("op1", "default")])])
        self.assertEqual(stats["tree_only"], 1)

    def test_a_key_the_tree_lost_is_refused(self):
        tree = PURE.replace("op2=Attack\n", "")
        _, _, stats = split.split_type(tree, PURE)
        self.assertEqual(len(stats["unexpressible"]), 1)

    def test_fold_keeps_the_edits_file_on_top(self):
        old = [("hans", [("desc", "Old."), ("param", "param_6,9")])]
        new = [("hans", [("desc", "Newer."), ("op2", "Poke"), ("param", "param_5,1")]),
               ("man", [("name", "Bob")])]
        out, shadowed = split.fold_edits(old, new)
        self.assertEqual(out, [("hans", [("op2", "Poke"), ("param", "param_5,1"),
                                         ("desc", "Old."), ("param", "param_6,9")]),
                               ("man", [("name", "Bob")])])
        self.assertEqual(shadowed, 1)
        out, _ = split.fold_edits([("hans", [("param", "default")])],
                                  [("hans", [("param", "param_5,1")])])
        self.assertEqual(out, [("hans", [("param", "default")])])

    def test_component_respelling(self):
        import tempfile, shutil
        root = tempfile.mkdtemp(prefix="pure_split_test.")
        try:
            for side, text in (("unpack", "0=universe\n6=0\n7=0_back\n"),
                               ("tree", "0=universe\n6=style_slot_0\n7=0_back\n")):
                os.makedirs(os.path.join(root, side, "interfaces"))
                with open(os.path.join(root, side, "interfaces", "combat.compack"), "w") as f:
                    f.write(text)
            respell = split.component_respeller(os.path.join(root, "tree"),
                                                os.path.join(root, "unpack"))
            self.assertEqual(respell.count, 1)  # `0` reads as child 0 in the tree
            text, n = split.respell_text(
                "[e]\nval=0,combat:0\nval=1,combat:0_back\nval=2,combat:universe\n", respell)
            self.assertEqual(n, 1)
            self.assertIn("val=0,combat:style_slot_0", text)
            self.assertIn("val=1,combat:0_back", text)
        finally:
            shutil.rmtree(root)

    def test_write_parses_back(self):
        b = blocks(PURE)
        self.assertEqual(blocks(split.write_blocks(b)), b)


if __name__ == "__main__":
    unittest.main()
