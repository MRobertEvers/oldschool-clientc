#!/usr/bin/env python3
"""Tests for tools/pack_names_migrate.py on a small synthetic content tree.

    python3 tools/test_pack_names_migrate.py

What the migration must do, each on a tree built under a temporary directory:
Jagex's var names lose their id, ours gain `torirs`, an unnamed var's name is
its id, a stale gameval line keeps Jagex's shape, a lane's own var is ours;
every spelling in configs, scripts and clientscripts follows; one rename line
per var lands in port/renames.compack; a .jl2 names the tree's own locs; the
cache upgrade's bare names get their kind; and every step run twice changes
nothing the second time. The cache is faked (cache_file_ids).
"""
import os
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import pack_names_migrate as m  # noqa: E402

# The fake cache: varps 0..2, varbits 0..1 and varc 0 exist.
CACHE = {14: [0, 1], 16: [0, 1, 2], 19: [0]}

FILES = {
    "configs/all.varp.compack": "// varps\n0=varp0_cookquest\n1=varp1_varp_1\n2=varp2_qp\n",
    "configs/all.varbit.compack": "0=varb0_golem\n1=varb1_varbit_1\n5=varb5_gone\n7=varb7_menagerie\n",
    "configs/all.varc.compack": "0=varc0_meslayermode\n",
    "configs/all.varbit": "[varb0_golem]\nbasevar=varp0_cookquest\n\n[varb7_menagerie]\nbasevar=varp6400_bankpin\n",
    # The tree's own pack folder is its revision's, pack/<rev>/ (meta.ini).
    "meta.ini": "[cache]\nrev_name = osrs243\n",
    "pack/osrs243/varp.alloc": "// ours\n6400=varp6400_bankpin\n6401=varp6401_ge_offer\n",
    "pack/osrs243/loc.alloc": "65000=thistle_door\n",
    "ported/lane1/configs/all.varbit.compack": "0=varb0_golem\n9=varb9_lane_thing\n",
    "ported/lane1/configs/lane.varbit": "[varb9_lane_thing]\nbasevar=varp2_qp\n",
    "ported/lane1/pack/loc.alloc": "64400=lane_wall\n",
    "ported/lane1/maps/m40_90.jl2": "// lane\n==== LOC ====\n0 2 12: 64400 4 3\n0 3 3: 1234 10\n",
    "maps/m1_1.jl2": "==== LOC ====\n0 1 1: 65000 10 2\n0 2 2: 64400 10\n",
    "server/scripts/q/q.rs2": "[proc,q]\n%varp0_cookquest = 1;\nmes(\"%varp6400_bankpin set\");\n"
                              "%varbit_golem_x = 1;\n%varb1_varbit_1 = %varp2_qp;\n",
    "scripts/s.cs2": "[clientscript,s]\nif (%varc0_meslayermode = 1) {}\n",
    # A revision's own folders (`.revision`): another cache's names, never
    # read or rewritten as the tree's.
    "configs/osrs1/.revision": "osrs1\n",
    "configs/osrs1/all.varbit": "[varb5_gone]\nbasevar=varp0_cookquest\n",
    "server/scripts/osrs1/.revision": "osrs1\n",
    "server/scripts/osrs1/o.rs2": "[proc,o]\n%varp0_cookquest = 1;\n%newquest = 1;\n",
    "server/scripts/osrs1/o.varp": "[varp6400_bankpin]\ntransmit=yes\n",
}

REVISION_DIRS = ("configs/osrs1", "server/scripts/osrs1")


def build(root: Path) -> Path:
    tree = root / "content" / "osrs-content"
    for rel, text in FILES.items():
        path = tree / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    return tree


def read(tree: Path, rel: str) -> str:
    return (tree / rel).read_text()


class Migrate(unittest.TestCase):
    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory()
        self.tree = build(Path(self.scratch.name))
        self._ids = m.cache_file_ids
        m.cache_file_ids = lambda cache, index: CACHE
        os.system(f"git -C {self.tree.parent} init -q && git -C {self.tree.parent} add -A")

    def tearDown(self):
        m.cache_file_ids = self._ids
        self.scratch.cleanup()

    def args(self, write=True):
        return SimpleNamespace(content=self.tree, cache=Path("/nonexistent"), code=None, write=write,
                               report_vars=None, report_ids=None)

    def snapshot(self):
        return {p.relative_to(self.tree).as_posix(): p.read_bytes()
                for p in self.tree.rglob("*") if p.is_file()}

    def test_var_names(self):
        vm = m.VarMap(self.tree, Path("/nonexistent"))
        self.assertEqual(vm.map["varp0_cookquest"], "varp_cookquest", "Jagex's lose the id")
        self.assertEqual(vm.map["varp1_varp_1"], "varp_1", "an unnamed var's name is its id")
        self.assertEqual(vm.map["varb1_varbit_1"], "varbit_1")
        self.assertEqual(vm.map["varp6400_bankpin"], "varp_torirs_bankpin", "ours carry torirs")
        self.assertEqual(vm.map["varb7_menagerie"], "varbit_torirs_menagerie",
                         "a block at an id the cache lacks is ours")
        self.assertEqual(vm.map["varb5_gone"], "varbit_gone", "a stale gameval line with no block is Jagex's")
        self.assertEqual(vm.map["varb9_lane_thing"], "varbit_torirs_lane_thing", "a lane's own var is ours")
        self.assertEqual(vm.map["varc0_meslayermode"], "varc_meslayermode")

    def test_vars_step_and_idempotence(self):
        report = []
        m.step_vars(self.args(), report)
        script = read(self.tree, "server/scripts/q/q.rs2")
        self.assertIn("%varp_cookquest = 1;", script)
        self.assertIn('mes("%varp_torirs_bankpin set");', script, "a string spelling one follows")
        self.assertIn("%varbit_golem_x = 1;", script, "a longer word is not a var")
        self.assertIn("%varbit_1 = %varp_qp;", script)
        self.assertIn("basevar=varp_torirs_bankpin", read(self.tree, "configs/all.varbit"))
        self.assertIn("6400=varp_torirs_bankpin", read(self.tree, "pack/osrs243/varp.alloc"))
        self.assertIn("%varc_meslayermode", read(self.tree, "scripts/s.cs2"))
        renames = read(self.tree, "port/renames.compack")
        self.assertIn("varp varp6400_bankpin=varp_torirs_bankpin\n", renames)
        self.assertIn("varbit varb0_golem=varbit_golem\n", renames)
        self.assertEqual(sum(1 for l in renames.splitlines() if l and not l.startswith("//")), 10,
                         "one line per varp and varbit (a varc is never saved)")
        before = self.snapshot()
        m.step_vars(self.args(), [])
        self.assertEqual(before, self.snapshot(), "a second run changes nothing")
        # An old spelling committed after the first run is still rewritten.
        (self.tree / "server/scripts/q/late.rs2").write_text("%varp6401_ge_offer = 2;\n")
        m.step_vars(self.args(), [])
        self.assertEqual(read(self.tree, "server/scripts/q/late.rs2"), "%varp_torirs_ge_offer = 2;\n")
        self.assertNotIn("varc ", renames, "the server's rename table takes no varc")
        # A varc has no rename line; its old spelling is found by its id.
        (self.tree / "scripts/late.cs2").write_text("%varc0_meslayermode\n")
        m.step_vars(self.args(), [])
        self.assertEqual(read(self.tree, "scripts/late.cs2"), "%varc_meslayermode\n")

    def test_maps_step_and_idempotence(self):
        m.step_maps(self.args(), [])
        self.assertEqual(read(self.tree, "ported/lane1/maps/m40_90.jl2"),
                         "// lane\n==== LOC ====\n0 2 12: lane_wall 4 3\n0 3 3: 1234 10\n")
        self.assertEqual(read(self.tree, "maps/m1_1.jl2"), "==== LOC ====\n0 1 1: thistle_door 10 2\n0 2 2: 64400 10\n",
                         "a main square reads the main ledger only")
        before = self.snapshot()
        m.step_maps(self.args(), [])
        self.assertEqual(before, self.snapshot())

    def test_gameval_name_wins(self):
        """A Jagex id whose gameval gives a name must carry it: an error with
        both spellings, and nothing written; the cache's own name passes."""
        saved = m.cache_group_files
        gameval = {4: {0: b"golem\0", 1: b"settings_toggle\0"}}  # varbit gameval group
        m.cache_group_files = lambda cache, index, group: gameval.get(group, {}) \
            if index == m.GAMEVAL_INDEX else saved(cache, index, group)
        try:
            before = self.snapshot()
            report = []
            args = self.args()
            m.step_vars(args, report)
            self.assertEqual(args.errors, 1, report)
            self.assertTrue(any("varbit 1: the tree spells `varb1_varbit_1`, gameval says "
                                "`varbit_settings_toggle`" in line for line in report), report)
            self.assertEqual(before, self.snapshot(), "an error writes nothing")
            (self.tree / "configs/all.varbit.compack").write_text(
                "0=varb0_golem\n1=varb1_settings_toggle\n5=varb5_gone\n7=varb7_menagerie\n")
            args = self.args()
            m.step_vars(args, [])
            self.assertFalse(getattr(args, "errors", 0), "the cache's name passes")
        finally:
            m.cache_group_files = saved

    def test_tables_step(self):
        (self.tree / "pack/osrs243/loc.client").write_text("// ours a client sees\nthistle_door\n")
        (self.tree / "pack/osrs243/loc.server").write_text("some_jagex_loc\n")
        (self.tree / "ported/lane1/pack/loc.client").write_text("lane_wall\n")
        (self.tree / "content.ini").write_text(
            "[pack]\nbase = kept\n\n[namespace:varp]\nids  = server\nbase = 6400\n\n"
            "[namespace:loc]\nbase=64000\nnames = cache\n")
        (self.tree / "server/scripts/q/q.varp").write_text(
            "[varp6400_bankpin]\nscope=perm\ntransmit=yes // a client never got it\n\n"
            "[varp0_cookquest]\ntransmit=yes\n")
        os.system(f"git -C {self.tree.parent} add -A")
        report = []
        m.step_tables(self.args(), report)
        self.assertEqual(read(self.tree, "server/scripts/q/q.varp"),
                         "[varp6400_bankpin]\nscope=perm\ntransmit=no // a client never got it\n\n"
                         "[varp0_cookquest]\ntransmit=yes\n",
                         "a server-only varp loses transmit=yes; a Jagex varp keeps it")
        self.assertTrue(any("1 server-only varp(s) go from transmit=yes to transmit=no: varp6400_bankpin" in line
                            for line in report), report)
        self.assertEqual(read(self.tree, "content.ini"),
                         "[pack]\nbase = kept\n\n[namespace:varp]\nids  = server\n\n"
                         "[namespace:loc]\nnames = cache\n",
                         "the namespace floors go, nothing else does")
        self.assertTrue(any("is a bijection" in line for line in report), report)
        self.assertTrue(any("pinned ids moved: 0" in line for line in report), report)
        names = read(self.tree, "pack/osrs243/varp.names")
        self.assertIn("\nvarp6400_bankpin\n", names, "a server-only name loses its id")
        self.assertNotIn("6400=", names)
        self.assertIn("65000=thistle_door\n", read(self.tree, "pack/osrs243/loc.names"),
                      "a name a client cache holds keeps its id")
        self.assertIn("64400=lane_wall\n", read(self.tree, "ported/lane1/pack/loc.names"),
                      "a lane's too")
        for gone in ("pack/osrs243/varp.alloc", "pack/osrs243/loc.alloc", "pack/osrs243/loc.client",
                     "pack/osrs243/loc.server",
                     "ported/lane1/pack/loc.alloc"):
            self.assertFalse((self.tree / gone).exists(), gone)
        import name_ids
        ids = {n: i for n, i, _p, _l in name_ids.name_ids(str(self.tree), "varp")}
        # Server-only names take the band, in table then line order.
        self.assertEqual((ids["varp6400_bankpin"], ids["varp6401_ge_offer"]), (0x01000000, 0x01000001),
                         "server-only names take the band")
        before = self.snapshot()
        m.step_tables(self.args(), [])
        self.assertEqual(before, self.snapshot(), "a second run changes nothing")

    def test_bare_names(self):
        m.step_vars(self.args(), [])
        # What `cachepack unpack` writes for vars a new cache adds.
        with open(self.tree / "configs/all.varp.compack", "a") as f:
            f.write("3=newquest\n4=varp_4\n")
        (self.tree / "server/scripts/q/new.rs2").write_text("%newquest = 1;\n")
        (self.tree / "server/scripts/q/new.varbit").write_text("[x]\nbasevar=newquest\n")
        refs, _files = m.name_bare_vars(self.tree, True)
        self.assertIn("3=varp_newquest\n4=varp_4\n", read(self.tree, "configs/all.varp.compack"),
                      "a new var gets its kind; a filler already has it")
        self.assertEqual(read(self.tree, "server/scripts/q/new.rs2"), "%varp_newquest = 1;\n")
        self.assertIn("basevar=varp_newquest", read(self.tree, "server/scripts/q/new.varbit"))
        before = self.snapshot()
        self.assertEqual(m.name_bare_vars(self.tree, True), (0, 0))
        self.assertEqual(before, self.snapshot())

    def revision_files(self):
        return {k: v for k, v in self.snapshot().items() if k.startswith(REVISION_DIRS)}

    def test_revision_folders_untouched(self):
        before = self.revision_files()
        vm = m.VarMap(self.tree, Path("/nonexistent"))
        self.assertEqual(vm.map["varb5_gone"], "varbit_gone",
                         "a block in a revision's folder does not make a var ours")
        m.step_vars(self.args(), [])
        m.step_maps(self.args(), [])
        m.step_tables(self.args(), [])
        m.name_bare_vars(self.tree, True)
        self.assertEqual(before, self.revision_files(), "nothing under a .revision folder is rewritten")


if __name__ == "__main__":
    unittest.main()
