#!/usr/bin/env python3
"""tools/revconfig_new.py on a small content tree and repository it writes.
Hermetic, a few seconds, no symlinks (runs on Windows too).

    python3 tools/test_revconfig_new.py
"""

import io
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pack_revconfig_init as init  # noqa: E402
import revconfig_new as rn  # noqa: E402

# The base cache's inventory the generator holds a pure layout to (the
# generator's own tests stand it in the same way).
INVENTORY = {2: {9: {0, 1}, 16: {0}}, 7: {0: {0}, 1: {0}}, 24: {}}


def put(root, rel, text):
    path = os.path.join(root, *rel.split("/"))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(text.encode() if isinstance(text, str) else text)


def read(root, rel):
    with open(os.path.join(root, *rel.split("/")), "rb") as f:
        return f.read().decode()


def tree_files(top):
    out = {}
    for dirpath, _, names in os.walk(top):
        for f in names:
            p = os.path.join(dirpath, f)
            with open(p, "rb") as fh:
                out[os.path.relpath(p, top).replace(os.sep, "/")] = fh.read()
    return out


CLIENT = ("; Client revconfig of osrs243\n;\n[client]\nrevision = 243\n\n"
          "[pack]\nrevconfig = pack_revconfig_osrs243.ini\n\n[logout]\nno_connection_ticks = 500\n")


class Fixture(unittest.TestCase):
    def setUp(self):
        self.top = tempfile.mkdtemp(prefix="revconfig_new.")
        self.repo = os.path.join(self.top, "repo")
        self.c = os.path.join(self.repo, "OSRS-Content", "osrs-content")
        c = self.c
        put(c, "meta.ini", "[cache]\nepoch = 2\nrevision = 243\nrev_name = osrs243\n"
                           "[source]\ndir = /caches/cache.osrs243\n")
        put(c, "pack/osrs243/2_configs.pack", "9=npc\n16=varp\n")
        put(c, "pack/osrs243/7_models.pack", "0=npc/goblin\n1=npc/hans\n")
        put(c, "pack/osrs243/scripts.sources", "server/scripts/osrs243/\n")
        put(c, "configs/osrs243/all.npc.compack", "0=hans\n1=man\n")
        put(c, "configs/osrs243/all.varp.compack", "0=mcannon\n")
        put(c, "pack/osrs243/stat.pack", "0=attack\n")
        put(c, "server/scripts/osrs243/areas/a.rs2", "[proc,a]\n")
        put(c, "models/osrs243/npc/goblin.ob2", "x")
        # The torirs world, made as the tree has it: its own records and
        # tables, its server folder and its scripts list, then generated.
        put(c, "configs/torirs/.revision", "torirs\n")
        put(c, "configs/torirs/npc.names", "5=ours\n")
        put(c, "configs/torirs/varp.names", "varp_torirs_quest\n")
        put(c, "configs/torirs/ours.npc", "[ours]\nname=O\n")
        put(c, "server/scripts/torirs/.revision", "torirs\n")
        put(c, "server/scripts/torirs/thistle/scripts/t.rs2", "[proc,t]\n")
        put(c, "pack/torirs/scripts.sources",
            "// torirs\nserver/scripts/osrs243/\nserver/scripts/torirs/\n"
            "server/scripts/osrs243/areas/a.rs2 -> server/scripts/torirs/replaces/areas/a.rs2\n")
        put(c, "pack/torirs/PROVENANCE.md", "notes\n")
        put(self.repo, "revconfig/osrs243/client_revconfig_osrs243.ini", CLIENT)
        put(self.repo, "revconfig/osrs243/client_revconfig_osrs243_ui.ini", "[ui]\na = 1\n")
        put(self.repo, "revconfig/torirs/client_revconfig_torirs.ini",
            "; torirs\n" + CLIENT.replace("pack_revconfig_osrs243", "pack_revconfig_torirs"))
        put(self.repo, "revconfig/torirs/client_revconfig_torirs_ui.ini", "[ui]\na = 1\n")
        self.gen("torirs", ["configs/torirs"])

    def tearDown(self):
        shutil.rmtree(self.top)

    def gen(self, name, roots, check=False):
        return init.generate(self.c, name, None, force=True, pure=True, inventory=INVENTORY,
                             wire="osrs243", world_roots=roots, check=check,
                             scripts=os.path.join(self.c, "server/scripts/build_%s" % name),
                             client_revconfig=os.path.join(self.repo, "revconfig", name,
                                                           "client_revconfig_%s.ini" % name))

    def run_plan(self, plan):
        rn.carry_out(plan, inventory=INVENTORY, out=io.StringIO())


class NameRule(Fixture):
    def test_table(self):
        """Every refusal says why; a free name is accepted."""
        put(self.c, "sprites/MyArt/x.png", "x")
        table = [
            ("scratch_a", None),
            ("ab", None),
            ("a" * 40, None),
            ("", "a name is needed"),
            ("a", "1 characters"),
            ("a" * 41, "41 characters"),
            ("1world", "starts with '1'"),
            ("_world", "starts with '_'"),
            ("World", "starts with 'W'"),
            ("wor-ld", "holds '-'"),
            ("worlD", "holds 'D'"),
            ("osrs243", "labelled revision"),
            ("osrs1", "labelled revision"),
            ("osrs", None),
            ("osrs_x", None),
            ("con", "Windows device"),
            ("nul", "Windows device"),
            ("com1", "Windows device"),
            ("lpt9", "Windows device"),
            ("com10", None),
            ("build", "already means"),
            ("tables", "already means"),
            ("replaces", "already means"),
            ("edited", "already means"),
            ("torirs", "configs/torirs/"),
            ("myart", "sprites/MyArt/"),
            ("thistle", None),     # a feature folder inside a world is no world's name
        ]
        for name, want in table:
            got = rn.check_name(name, self.c, self.repo)
            if want is None:
                self.assertIsNone(got, name)
            else:
                self.assertIsNotNone(got, name)
                self.assertIn(want, got, name)
        # Every place a world's folders sit, compared without case.
        put(self.repo, "revconfig/Elsewhere/x.ini", "x")
        self.assertIn("revconfig/Elsewhere/", rn.check_name("elsewhere", self.c, self.repo))
        put(self.c, "worldmap/areas/zone_x/a.txt", "x")
        self.assertIn("worldmap/areas/zone_x/", rn.check_name("zone_x", self.c, self.repo))
        put(self.c, "server/scripts/qq/.revision", "")
        self.assertIn("server/scripts/qq/", rn.check_name("qq", self.c, self.repo))


class New(Fixture):
    def test_new(self):
        before = tree_files(self.top)
        self.run_plan(rn.plan_new(self.c, self.repo, "scratch_a", "osrs243"))
        made = sorted(set(tree_files(self.top)) - set(before))
        self.assertEqual(sorted(set(before) - set(tree_files(self.top))), [])
        own = [p for p in made if not p.startswith("repo/OSRS-Content/osrs-content/pack/")]
        self.assertEqual(own, [
            "repo/OSRS-Content/osrs-content/configs/scratch_a/.revision",
            "repo/OSRS-Content/osrs-content/configs/scratch_a/enum.names",
            "repo/OSRS-Content/osrs-content/configs/scratch_a/loc.names",
            "repo/OSRS-Content/osrs-content/configs/scratch_a/npc.names",
            "repo/OSRS-Content/osrs-content/configs/scratch_a/obj.names",
            "repo/OSRS-Content/osrs-content/configs/scratch_a/varp.names",
            "repo/OSRS-Content/osrs-content/server/scripts/scratch_a/.revision",
            "repo/revconfig/scratch_a/client_revconfig_scratch_a.ini",
            "repo/revconfig/scratch_a/client_revconfig_scratch_a_ui.ini"])
        self.assertIn("repo/OSRS-Content/osrs-content/pack/scratch_a/scripts.sources", made)
        self.assertIn("repo/OSRS-Content/osrs-content/pack/scratch_a/pack_revconfig_scratch_a.ini",
                      made)
        rc = read(self.c, "pack/scratch_a/pack_revconfig_scratch_a.ini")
        self.assertIn("configs = configs/osrs243 configs/scratch_a server/scripts/osrs243 "
                      "server/scripts/scratch_a", rc)
        self.assertIn("wide = none", rc)
        sources = read(self.c, "pack/scratch_a/scripts.sources")
        self.assertTrue(sources.endswith("server/scripts/osrs243/\nserver/scripts/scratch_a/\n"))
        cr = read(self.repo, "revconfig/scratch_a/client_revconfig_scratch_a.ini")
        self.assertIn("revconfig = pack_revconfig_scratch_a.ini", cr)
        self.assertTrue(cr.endswith(CLIENT[CLIENT.index("[client]"):]
                                    .replace("osrs243.ini", "scratch_a.ini")))
        # What check-pack-revconfigs runs, and the make targets' derivation.
        self.assertEqual(self.gen("scratch_a", ["configs/scratch_a"], check=True)[1]["differ"], [])
        self.assertEqual(rn.make_args(self.c, "scratch_a", "pack"),
                         ["--wire", "osrs243", "--world-client", "configs/scratch_a"])
        self.assertEqual(rn.worlds(self.c), ["osrs243", "scratch_a", "torirs"])
        # New from a labelled revision is New on it.
        plan = rn.plan_new_from(self.c, self.repo, "scratch_z", "osrs243")
        self.assertIsNone(plan.copy_of)
        self.assertEqual(plan.generate["world_roots"], ["configs/scratch_z"])

    def test_wide(self):
        plan = rn.plan_new(self.c, self.repo, "wide_w", "osrs243", wide="npc,loc")
        self.run_plan(plan)
        self.assertIn("wide = loc npc", read(self.c, "pack/wide_w/pack_revconfig_wide_w.ini"))
        self.assertEqual(rn.make_args(self.c, "wide_w", "pack")[-2:], ["--wide", "loc npc"])
        with self.assertRaises(rn.Refused):
            rn.plan_new(self.c, self.repo, "wide_x", "osrs243", wide="model")
        with self.assertRaises(rn.Refused):
            rn.plan_new(self.c, self.repo, "wide_x", "osrs1")

    def test_dry_run_writes_nothing(self):
        before = tree_files(self.top)
        out = io.StringIO()
        plan = rn.plan_new_from(self.c, self.repo, "scratch_b", "torirs")
        rn.print_plan(plan, out)
        self.assertEqual(tree_files(self.top), before)
        text = out.getvalue()
        for path, _, _ in plan.files:
            self.assertIn(path, text)
        self.assertIn("pack_revconfig_init.py", text)
        self.assertIn("--world-client configs/torirs --world-client configs/scratch_b", text)
        self.assertIn("as pack/torirs/ today", text)


class NewFrom(Fixture):
    def test_copy(self):
        before = tree_files(self.top)
        self.run_plan(rn.plan_new_from(self.c, self.repo, "scratch_b", "torirs"))
        made = sorted(set(tree_files(self.top)) - set(before))
        self.assertEqual(sorted(set(before) - set(tree_files(self.top))), [])
        a = tree_files(os.path.join(self.c, "pack/torirs"))
        b = tree_files(os.path.join(self.c, "pack/scratch_b"))
        # The same files under the new name: tables/<world>.* follows the name.
        self.assertEqual(sorted(k.replace("torirs", "scratch_b") for k in a), sorted(b))
        self.assertIn("repo/OSRS-Content/osrs-content/configs/scratch_b/npc.names", made)
        self.assertIn("repo/OSRS-Content/osrs-content/configs/scratch_b/varp.names", made)
        self.assertEqual(read(self.c, "configs/scratch_b/npc.names"),
                         read(self.c, "configs/torirs/npc.names"))
        # No content file is copied: the record stays torirs's, named by both.
        self.assertFalse(os.path.exists(os.path.join(self.c, "configs/scratch_b/ours.npc")))
        rc = read(self.c, "pack/scratch_b/pack_revconfig_scratch_b.ini")
        self.assertIn("configs = configs/osrs243 configs/torirs configs/scratch_b "
                      "server/scripts/osrs243 server/scripts/torirs server/scripts/scratch_b", rc)
        self.assertIn("../../configs/scratch_b/npc.names",
                      read(self.c, "pack/scratch_b/2_configs.client.pack"))
        sources = read(self.c, "pack/scratch_b/scripts.sources").split("\n")
        i = sources.index("server/scripts/torirs/")
        self.assertEqual(sources[i + 1], "server/scripts/scratch_b/")
        self.assertIn("server/scripts/osrs243/areas/a.rs2 -> server/scripts/torirs/replaces/areas/a.rs2",
                      sources)
        self.assertIn("revconfig = pack_revconfig_scratch_b.ini",
                      read(self.repo, "revconfig/scratch_b/client_revconfig_scratch_b.ini"))
        self.assertEqual(rn.make_args(self.c, "scratch_b", "pack"),
                         ["--wire", "osrs243", "--world-client", "configs/torirs",
                          "--world-client", "configs/scratch_b"])
        # A copy of a copy: three roots, the last's tables restating all.
        self.run_plan(rn.plan_new_from(self.c, self.repo, "scratch_c", "scratch_b"))
        self.assertEqual(rn.make_args(self.c, "scratch_c", "pack")[3::2],
                         ["configs/torirs", "configs/scratch_b", "configs/scratch_c"])
        self.assertEqual(self.gen("scratch_c", ["configs/torirs", "configs/scratch_b",
                                                "configs/scratch_c"], check=True)[1]["differ"], [])

    def test_before_first_generation(self):
        """A world with only its scripts.sources is read from its directory
        lines (what the make targets do before pack/<name>/ is generated)."""
        put(self.c, "pack/later/scripts.sources",
            "server/scripts/osrs243/\nserver/scripts/torirs/\nserver/scripts/later/\n")
        put(self.c, "configs/later/.revision", "later\n")
        self.assertEqual(rn.world_layout(self.c, "later"),
                         ("osrs243", ["configs/torirs", "configs/later"], "none"))
        scripts = rn.make_args(self.c, "later", "scripts")
        self.assertEqual([s.rsplit("/", 2)[-2] + "/" + s.rsplit("/", 1)[-1] for s in scripts[1::2]],
                         ["pack/osrs243", "configs/osrs243", "configs/torirs", "configs/later"])

    def test_rollback(self):
        """A copy that cannot be made leaves nothing: the source's pack holds a
        file the generator does not write, so the new pack cannot name exactly
        what the source names."""
        put(self.c, "pack/torirs/99_stale.pack", "0 = x\n")
        before = tree_files(self.top)
        with self.assertRaises(rn.Refused) as e:
            self.run_plan(rn.plan_new_from(self.c, self.repo, "scratch_b", "torirs"))
        self.assertIn("99_stale.pack", str(e.exception))
        self.assertEqual(tree_files(self.top), before)
        for d in ("pack/scratch_b", "configs/scratch_b", "server/scripts/scratch_b"):
            self.assertFalse(os.path.exists(os.path.join(self.c, d)), d)
        self.assertFalse(os.path.exists(os.path.join(self.repo, "revconfig/scratch_b")))
        # A name already taken is refused before anything is made.
        with self.assertRaises(rn.Refused):
            rn.plan_new_from(self.c, self.repo, "torirs", "torirs")


class List(Fixture):
    def test_list(self):
        out = io.StringIO()
        rn.print_list(self.c, self.repo, out)
        text = out.getvalue()
        self.assertIn("torirs  revision osrs243\n", text)
        self.assertIn("osrs243  revision osrs243  (labelled revision)", text)
        self.assertIn("own folders: configs/torirs/ server/scripts/torirs/", text)
        self.assertIn("client revconfig: yes; [ids] wide = none", text)
        # npc: the cache's 0-1 and the world's pin 5.
        self.assertIn("npc  highest id      5 of 65536:  65530 free", text)


if __name__ == "__main__":
    unittest.main(verbosity=1)
