#!/usr/bin/env python3
"""tools/worldmap_regen.py on a small tree it writes: a world paints a floor and
places a map icon in one square; only that square's geography is written, only
the edited tiles change, and a run with state, a run without and `--all` give
the same bytes. The world's line in pack/<world>/18_worldmapgeography.pack
names the world's file while it is there and the revision's again when it
goes, every other byte of the pack file kept; a square's files are the ones
the pack lines name, wherever they are.

    python3 tools/test_worldmap_regen.py
"""
import os
import shutil
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402
import worldmap_regen  # noqa: E402

REV = "osrs243"
WORLD = "w"

HEAD = "==== GEOGRAPHY ====\n// fixture\n\ntiles=4096\n"
GEO_PACK = ("; The w world's own pack file.\n\n"
            '12850 = worldmapgeo_12850 hashcode(7) file("osrs243/worldmapgeo_12850")  // a note\n'
            '12851 = worldmapgeo_12851 file("osrs243/worldmapgeo_12851")\n')


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)


def read(path):
    with open(path, encoding="utf-8", newline="") as f:
        return f.read()


def square(underlay, extra=""):
    lines = ["==== MAP ====", "trailing=00"]
    for x in range(64):
        for y in range(64):
            lines.append("0 %d %d: h30 u%d" % (x, y, underlay))
    return "\n".join(lines) + "\n" + extra


def geography(underlay):
    return HEAD + "".join("%d: s u%d\n" % (i, underlay) for i in range(4096))


class WorldMapRegen(unittest.TestCase):
    def setUp(self):
        self.tree = tempfile.mkdtemp(prefix="wmregen_")
        t = self.tree
        write(os.path.join(t, "meta.ini"), "[meta]\nrev_name = %s\n" % REV)
        write(os.path.join(t, "worldmap", "areas", REV, "compositemap.wmc"),
              "[main]\nregion1=0,0,4,50,50,0,0,50,50,0,0,-1,-1\nregion2=0,0,4,50,51,0,0,50,51,0,0,-1,-1\n")
        # Loc 100 is a map icon (mapfunction), loc 101 a plain ground decoration.
        # The world's loc ids (its table restates the revision's).
        write(os.path.join(t, "pack", REV, "loc.pack"), "100=bank_icon\n101=flowers\n102=fence\n")
        write(os.path.join(t, "pack", WORLD, "loc.pack"), "100=bank_icon\n101=flowers\n102=fence\n")
        locs = content_layout.home("areas/area_fixture", REV, "fixture.loc")
        write(os.path.join(t, locs),
              "[bank_icon]\nmapfunction=33\nmapscene=default\n\n[flowers]\nmapfunction=default\n\n[fence]\n")
        # The loc lists: the records each builds from (worldmap_regen reads no
        # other); the world's names the revision's file, so it has none of its own.
        write(os.path.join(t, "pack", REV, "loc.packsources"), locs + "\n")
        write(os.path.join(t, "pack", WORLD, "loc.packsources"), locs + "\n")
        for sq, u in (("50_50", 48), ("50_51", 50)):
            write(os.path.join(t, "maps", REV, "m%s.jm2" % sq), square(u))
            write(os.path.join(t, "maps", REV, "m%s.jl2" % sq), "==== LOC ====\n0 5 5: 102 0 1\n")
            x, z = (int(v) for v in sq.split("_"))
            g = geography(u).replace("%d: s u%d\n" % ((5 << 6) | 5, u),
                                     "%d: u%d lv1 L0:102;0;1\n" % ((5 << 6) | 5, u))
            write(os.path.join(t, "worldmap", "geography", REV, "worldmapgeo_%d.wmg" % ((x << 8) | z)), g)
        # The world's copies: m50_50 with a floor painted on two tiles and a
        # bank icon and flowers placed; m50_51 copied and not edited.
        jm2 = read(os.path.join(t, "maps", REV, "m50_50.jm2"))
        jm2 = jm2.replace("0 10 10: h30 u48", "0 10 10: h30 o7;0;0 u48").replace("0 10 11: h30 u48", "0 10 11: h30 u61")
        write(os.path.join(t, "maps", WORLD, "m50_50.jm2"), jm2)
        write(os.path.join(t, "maps", WORLD, "m50_50.jl2"),
              "==== LOC ====\n0 5 5: 102 0 1\n0 20 30: 100 22 0\n0 21 30: 101 22 0\n")
        shutil.copy(os.path.join(t, "maps", REV, "m50_51.jm2"), os.path.join(t, "maps", WORLD, "m50_51.jm2"))
        shutil.copy(os.path.join(t, "maps", REV, "m50_51.jl2"), os.path.join(t, "maps", WORLD, "m50_51.jl2"))
        # The pack lines: each square's file, the world's geography lines.
        write(os.path.join(t, "pack", REV, "5_maps.pack"),
              '12850 = m50_50 file("%s/m50_50")\n12851 = m50_51 file("%s/m50_51")\n' % (REV, REV))
        write(os.path.join(t, "pack", WORLD, "5_maps.pack"),
              '12850 = m50_50 file("%s/m50_50")\n12851 = m50_51 file("%s/m50_51")\n' % (WORLD, WORLD))
        write(os.path.join(t, "pack", WORLD, "pack_revconfig_%s.ini" % WORLD), "[sources]\nrev = %s\n" % REV)
        self.geo_pack = os.path.join(t, "pack", WORLD, "18_worldmapgeography.pack")
        write(self.geo_pack, GEO_PACK)
        self.out = os.path.join(t, "worldmap", "geography", WORLD)
        self.state = os.path.join(t, "state", "worldmap_regen.state")

    def tearDown(self):
        shutil.rmtree(self.tree, ignore_errors=True)

    def regen(self, **kw):
        return worldmap_regen.regenerate(self.tree, WORLD, quiet=True, **kw)

    def test_only_the_edited_square_and_tiles_change(self):
        self.regen()
        self.assertEqual(sorted(os.listdir(self.out)), ["worldmapgeo_12850.wmg"],
                         "only the edited square gets a world copy (m50_51 is the revision's)")
        _, rev = worldmap_regen.read_geography(
            os.path.join(self.tree, "worldmap", "geography", REV, "worldmapgeo_12850.wmg"))
        _, new = worldmap_regen.read_geography(os.path.join(self.out, "worldmapgeo_12850.wmg"))
        changed = sorted(i for i in set(rev) | set(new) if rev.get(i) != new.get(i))
        self.assertEqual(changed, [(10 << 6) | 10, (10 << 6) | 11, (20 << 6) | 30])
        self.assertEqual(new[(10 << 6) | 10], "s u48 o7", "the painted overlay")
        self.assertEqual(new[(10 << 6) | 11], "s u61", "the painted underlay")
        self.assertEqual(new[(20 << 6) | 30], "u48 lv1 L0:100;22;0", "the icon; the flowers are not drawn")
        self.assertEqual(new[(5 << 6) | 5], "u48 lv1 L0:102;0;1", "an untouched tile keeps the revision's text")

    def test_state_no_state_and_all_give_the_same_bytes(self):
        self.regen(state_path=self.state)
        first = read(os.path.join(self.out, "worldmapgeo_12850.wmg"))
        report = self.regen(state_path=self.state)
        self.assertEqual(report["unchanged"], 2, "a second run with state reads nothing again")
        self.assertEqual(report["written"], 0)
        os.remove(os.path.join(self.out, "worldmapgeo_12850.wmg"))
        report = self.regen(state_path=self.state)
        self.assertEqual(report["written"], 1, "a deleted output is written again, state or not")
        self.assertEqual(read(os.path.join(self.out, "worldmapgeo_12850.wmg")), first)
        self.regen(state_path=self.state, everything=True)
        self.assertEqual(read(os.path.join(self.out, "worldmapgeo_12850.wmg")), first, "--all: the same bytes")
        shutil.rmtree(self.out)
        self.regen()
        self.assertEqual(read(os.path.join(self.out, "worldmapgeo_12850.wmg")), first, "from nothing: the same bytes")

    def test_an_edit_after_a_run_is_seen_and_an_undo_removes_the_copy(self):
        self.regen(state_path=self.state)
        jl2 = os.path.join(self.tree, "maps", WORLD, "m50_51.jl2")
        with open(jl2, "a", encoding="utf-8") as f:
            f.write("0 40 40: 100 22 0\n")   # the same size class, within the racy window
        report = self.regen(state_path=self.state)
        self.assertEqual(report["written"], 1, "the edited m50_51 is regenerated")
        self.assertIn("worldmapgeo_12851.wmg", os.listdir(self.out))
        shutil.copy(os.path.join(self.tree, "maps", REV, "m50_51.jl2"), jl2)
        report = self.regen(state_path=self.state)
        self.assertEqual(report["removed"], 1, "undone: the world copy goes")
        self.assertNotIn("worldmapgeo_12851.wmg", os.listdir(self.out))

    def test_the_worlds_line_names_its_file_and_the_revisions_again(self):
        self.regen()
        self.assertEqual(read(self.geo_pack), GEO_PACK.replace('file("osrs243/worldmapgeo_12850")',
                                                               'file("w/worldmapgeo_12850")'),
                         "only the written group's file() changes; its hash and comment stay")
        jl2 = os.path.join(self.tree, "maps", WORLD, "m50_50.jl2")
        shutil.copy(os.path.join(self.tree, "maps", REV, "m50_50.jl2"), jl2)
        shutil.copy(os.path.join(self.tree, "maps", REV, "m50_50.jm2"), jl2[:-4] + ".jm2")
        report = self.regen()
        self.assertEqual(report["removed"], 1)
        self.assertEqual(read(self.geo_pack), GEO_PACK, "undone: the line names the revision's file again")
        mtime = os.stat(self.geo_pack).st_mtime_ns
        self.regen()
        self.assertEqual(os.stat(self.geo_pack).st_mtime_ns, mtime, "nothing to change: the pack file not written")

    def test_a_square_is_the_file_its_line_names(self):
        """The folder means nothing: the world's line naming a file anywhere
        is the world's square; naming the revision's file, it is the
        revision's."""
        t = self.tree
        os.makedirs(os.path.join(t, "maps", "elsewhere"))
        for ext in ("jm2", "jl2"):
            shutil.move(os.path.join(t, "maps", WORLD, "m50_50.%s" % ext),
                        os.path.join(t, "maps", "elsewhere", "edit_a.%s" % ext))
        write(os.path.join(t, "pack", WORLD, "5_maps.pack"),
              '12850 = m50_50 file("elsewhere/edit_a")\n12851 = m50_51 file("%s/m50_51")\n' % REV)
        self.regen()
        self.assertEqual(sorted(os.listdir(self.out)), ["worldmapgeo_12850.wmg"])
        write(os.path.join(t, "pack", WORLD, "5_maps.pack"),
              '12850 = m50_50 file("%s/m50_50")\n12851 = m50_51 file("%s/m50_51")\n' % (REV, REV))
        self.regen()
        self.assertFalse(os.path.isdir(self.out), "both lines the revision's: no world geography")
        self.assertEqual(read(self.geo_pack), GEO_PACK)

    def test_a_group_with_no_line_fails(self):
        write(self.geo_pack, GEO_PACK.replace('12850 = worldmapgeo_12850 hashcode(7) file("osrs243/worldmapgeo_12850")'
                                              '  // a note\n', ""))
        with self.assertRaises(worldmap_regen.Gap):
            self.regen()

    def test_records_read_back_as_written(self):
        for text in ("s u48", "s u0 o454", "u59 lv2", "u59 lv2 ov:0", "u63 lv1 ov:14;5;1",
                     "u50 lv2 ov:10;0;0,10;0;0 L0: L1:2768;22;0", "u65 lv2 ov:0,42;0;0 L0: L1:799;22;3,814;0;3"):
            self.assertEqual(worldmap_regen.format_record(worldmap_regen.parse_record(text)), text)


if __name__ == "__main__":
    unittest.main()
