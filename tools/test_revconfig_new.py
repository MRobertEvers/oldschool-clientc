#!/usr/bin/env python3
"""tools/revconfig_new.py on a small content tree and repository it writes.
Hermetic, a few seconds, no symlinks (runs on Windows too).

    python3 tools/test_revconfig_new.py
"""

import contextlib
import io
import os
import re
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402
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
                           "[source]\ndir = /caches/cache.osrs243\n"
                           "[worlds]\nlist = osrs243 torirs\n")
        put(c, "pack/osrs243/2_configs.pack", "9=npc\n16=varp\n")
        put(c, "pack/osrs243/7_models.pack", "0=npc/goblin\n1=npc/hans\n")
        put(c, "pack/osrs243/script.packsources", "// osrs243\nscripts/areas/osrs243/a.rs2\n")
        put(c, "pack/osrs243/spawn.packsources", "// osrs243\nscripts/areas/osrs243/m50_50.spawn\n")
        for t in rn.RECORD_TYPES:
            put(c, "pack/osrs243/%s.packsources" % t, "// osrs243\n")
        put(c, "pack/osrs243/npc.pack", "0=hans\n1=man\n")
        put(c, "pack/osrs243/varp.pack", "0=mcannon\n")
        put(c, "pack/osrs243/stat.pack", "0=attack\n")
        put(c, "pack/osrs243/7_models.groups", "x\n")
        put(c, "scripts/areas/osrs243/a.rs2", "[proc,a]\n")
        put(c, "models/osrs243/npc/goblin.ob2", "x")
        # The torirs world, made as the tree has it: its own records, scripts
        # and client script in its feature folders, its tables and its lists,
        # then written once. Its tables restate every name it packs
        # (pack/<world>/<type>.pack).
        put(c, "pack/torirs/npc.pack", "0=hans\n1=man\n5=ours\n")
        put(c, "pack/torirs/varp.pack", "0=mcannon\nvarp_torirs_quest\n")
        put(c, "pack/torirs/stat.pack", "0=attack\n")
        put(c, "scripts/quests/garden/torirs/ours.npc", "[ours]\nname=O\n")
        put(c, "scripts/quests/garden/torirs/t.rs2", "[proc,t]\n")
        put(c, "clientscripts/torirs/garden_hud.cs2", "[clientscript,garden_hud]\n")
        put(c, "pack/torirs/script.packsources",
            "// torirs\n// version of scripts/areas/osrs243/a.rs2\nscripts/areas/torirs/a.rs2\n"
            "scripts/quests/garden/torirs/t.rs2\n")
        put(c, "pack/torirs/spawn.packsources", "// torirs\nscripts/areas/osrs243/m50_50.spawn\n")
        for t in rn.RECORD_TYPES:
            put(c, "pack/torirs/%s.packsources" % t, "// torirs\n")
        put(c, "pack/torirs/npc.packsources", "// torirs\nscripts/quests/garden/torirs/ours.npc\n")
        put(c, "pack/torirs/PROVENANCE.md", "notes\n")
        put(self.repo, "revconfig/osrs243/client_revconfig_osrs243.ini", CLIENT)
        put(self.repo, "revconfig/osrs243/client_revconfig_osrs243_ui.ini", "[ui]\na = 1\n")
        put(self.repo, "revconfig/torirs/client_revconfig_torirs.ini",
            "; torirs\n" + CLIENT.replace("pack_revconfig_osrs243", "pack_revconfig_torirs"))
        put(self.repo, "revconfig/torirs/client_revconfig_torirs_ui.ini", "[ui]\na = 1\n")
        init.generate(self.c, "torirs", None, pure=True, inventory=INVENTORY, wire="osrs243",
                      scripts=os.path.join(self.c, *content_layout.build_scripts("torirs").split("/")),
                      client_revconfig=os.path.join(self.repo, "revconfig/torirs/client_revconfig_torirs.ini"))
        # A line of the world's own, by hand (its pack files are hand-kept).
        with open(os.path.join(self.c, "pack/torirs/7_models.pack"), "a") as f:
            f.write('2 = ours file("torirs/ours")\n')

    def tearDown(self):
        shutil.rmtree(self.top)

    def run_plan(self, plan):
        rn.carry_out(plan, inventory=INVENTORY, out=io.StringIO())


def name_cases():
    """tools/revconfig_name_cases.txt: (name, want or None, folder or None),
    the one table the editor server's rule is held to as well."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "revconfig_name_cases.txt")
    out = []
    with open(path, encoding="utf-8") as f:
        for raw in f:
            line = raw.rstrip("\r\n")
            if not line or line.startswith("#"):
                continue
            fields = line.split("\t")
            name = fields[0]
            if "*" in name:
                stem, count = name.split("*")
                name = stem * int(count)
            want = None if fields[1] == "-" else fields[1]
            out.append((name, want, fields[2] if len(fields) > 2 else None))
    return out


class NameRule(Fixture):
    def test_table(self):
        """Every refusal says why; a free name is accepted (the shared table)."""
        cases = name_cases()
        self.assertGreater(len(cases), 25)
        for name, want, folder in cases:
            if folder:
                if folder.startswith("repo:"):
                    put(self.repo, folder[5:] + "/x.ini", "x")
                else:
                    put(self.c, folder + "/x.txt", "x")
            got = rn.check_name(name, self.c, self.repo)
            if want is None:
                self.assertIsNone(got, name)
            else:
                self.assertIsNotNone(got, name)
                self.assertIn(want, got, name)


class New(Fixture):
    def test_new(self):
        before = tree_files(self.top)
        self.run_plan(rn.plan_new(self.c, self.repo, "scratch_a", "osrs243"))
        made = sorted(set(tree_files(self.top)) - set(before))
        self.assertEqual(sorted(set(before) - set(tree_files(self.top))), [])
        own = [p for p in made if not p.startswith("repo/OSRS-Content/osrs-content/pack/")]
        # No empty record, scripts or build folder: the world's revision is
        # its pack revconfig's [sources] rev, its files what its lists name.
        self.assertEqual(own, [
            "repo/revconfig/scratch_a/client_revconfig_scratch_a.ini",
            "repo/revconfig/scratch_a/client_revconfig_scratch_a_ui.ini"])
        for d in ("configs/scratch_a", "clientscripts/scratch_a", "selftest/scratch_a",
                  content_layout.build_scripts("scratch_a")):
            self.assertFalse(os.path.exists(os.path.join(self.c, d)), d)
        self.assertIn("repo/OSRS-Content/osrs-content/pack/scratch_a/script.packsources", made)
        # Its tables: the revision's, restated (each world states every name it packs).
        for t in ("npc", "varp", "stat"):
            self.assertEqual(read(self.c, "pack/scratch_a/%s.pack" % t), read(self.c, "pack/osrs243/%s.pack" % t))
        rc = read(self.c, "pack/scratch_a/pack_revconfig_scratch_a.ini")
        self.assertTrue(rc.startswith("; The scratch_a pack revconfig: what each cache this world "
                                      "builds contains,\n; index by index (docs/PACK_REVCONFIG.md). "
                                      "Hand-kept: written once by\n"))
        for gone in ("[world]", "assets =", "statements =", "configs ="):
            self.assertNotIn(gone, rc)
        self.assertIn("\n[statements]\n", rc)
        self.assertIn("wide = none", rc)
        self.assertIn("\nscripts = ../../build/scripts/scratch_a\n", rc)
        self.assertTrue(read(self.c, "pack/scratch_a/7_models.pack").startswith(
            init.pack_header("scratch_a")))
        # The lists: every file of the revision's, named.
        sources = read(self.c, "pack/scratch_a/script.packsources")
        self.assertTrue(sources.startswith("// "))
        self.assertTrue(sources.endswith("\nscripts/areas/osrs243/a.rs2\n"))
        self.assertTrue(read(self.c, "pack/scratch_a/spawn.packsources")
                        .endswith("\nscripts/areas/osrs243/m50_50.spawn\n"))
        cr = read(self.repo, "revconfig/scratch_a/client_revconfig_scratch_a.ini")
        self.assertIn("revconfig = pack_revconfig_scratch_a.ini", cr)
        self.assertTrue(cr.endswith(CLIENT[CLIENT.index("[client]"):]
                                    .replace("osrs243.ini", "scratch_a.ini")))
        # Made once: the generator refuses the folder from now on, and nothing
        # derives its arguments.
        with self.assertRaises(SystemExit):
            init.generate(self.c, "scratch_a", None, pure=True, inventory=INVENTORY)
        with self.assertRaises(rn.Refused):
            rn.make_args(self.c, "scratch_a", "pack")
        self.assertEqual(rn.make_args(self.c, "scratch_a", "scripts"),
                         ["--pack", self.c.replace(os.sep, "/") + "/pack/scratch_a"])
        self.assertEqual(rn.worlds(self.c), ["osrs243", "scratch_a", "torirs"])
        # New from a labelled revision is New on it.
        plan = rn.plan_new_from(self.c, self.repo, "scratch_z", "osrs243")
        self.assertIsNone(plan.copy_of)
        self.assertNotIn("worlds", plan.generate)
        self.assertNotIn("force", plan.generate)
        self.assertEqual(plan.generate["scripts"],
                         os.path.join(self.c, "build", "scripts", "scratch_z"))

    def test_make_args_cli(self):
        err = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(rn.main(["--content", self.c, "--repo", self.repo,
                                      "make-args", "torirs", "pack"]), 1)
            self.assertEqual(rn.main(["--content", self.c, "--repo", self.repo,
                                      "make-args", "torirs", "scripts"]), 0)
        self.assertIn("hand-kept", err.getvalue())

    def test_wide(self):
        plan = rn.plan_new(self.c, self.repo, "wide_w", "osrs243", wide="npc,loc")
        self.run_plan(plan)
        self.assertIn("wide = loc npc", read(self.c, "pack/wide_w/pack_revconfig_wide_w.ini"))
        self.assertEqual(rn.world_layout(self.c, "wide_w"), ("osrs243", "loc npc"))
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
        # new-from runs no generator.
        self.assertNotIn("pack_revconfig_init.py", text)
        self.assertIn("against pack/torirs/ renamed, byte for byte", text)
        self.assertIn("as pack/torirs/ today", text)
        out = io.StringIO()
        rn.print_plan(rn.plan_new(self.c, self.repo, "scratch_d", "osrs243"), out)
        text = out.getvalue()
        self.assertIn("pack_revconfig_init.py", text)
        self.assertIn("(once)", text)
        for gone in ("--world", "--force", "--check"):
            self.assertNotIn(gone, text)
        self.assertEqual(tree_files(self.top), before)


class NewFrom(Fixture):
    def test_copy(self):
        before = tree_files(self.top)
        self.run_plan(rn.plan_new_from(self.c, self.repo, "scratch_b", "torirs"))
        made = sorted(set(tree_files(self.top)) - set(before))
        self.assertEqual(sorted(set(before) - set(tree_files(self.top))), [])
        a = tree_files(os.path.join(self.c, "pack/torirs"))
        b = tree_files(os.path.join(self.c, "pack/scratch_b"))
        # Every file of the source under the new name.
        self.assertEqual(sorted(k.replace("torirs", "scratch_b") for k in a), sorted(b))
        self.assertEqual(sorted(p for p in made if "/pack/" not in p), [
            "repo/revconfig/scratch_b/client_revconfig_scratch_b.ini",
            "repo/revconfig/scratch_b/client_revconfig_scratch_b_ui.ini"])
        # Byte for byte where nothing names the world: tables, lists, notes,
        # and the content lines (the hand-kept line included: no generator ran).
        for f in ["npc.pack", "varp.pack", "stat.pack", "PROVENANCE.md"] + list(rn.LISTS):
            self.assertEqual(b[f], a[f], f)
        self.assertEqual(b["7_models.pack"],
                         a["7_models.pack"].replace(b"; The torirs world", b"; The scratch_b world"))
        self.assertIn(b'2 = ours file("torirs/ours")', b["7_models.pack"])
        self.assertTrue(b["2_configs.client.pack"].startswith(init.pack_header("scratch_b").encode()))
        # The world's own name where the files name it.
        rc = b["pack_revconfig_scratch_b.ini"].decode()
        self.assertTrue(rc.startswith("; The scratch_b pack revconfig"))
        self.assertIn("\nscripts = ../../build/scripts/scratch_b\n", rc)
        self.assertIn("33 = ../../build/scripts/scratch_b/scripts.pack\n", rc)
        self.assertNotIn("[world]", rc)
        self.assertIn("\n7_models.groups = ../osrs243/7_models.groups\n", rc)
        # The world's name, and nothing else, differs (torirspack is the packer).
        self.assertEqual(rc, re.sub("torirs(?!pack)", "scratch_b",
                                    a["pack_revconfig_torirs.ini"].decode()))
        srv = b["server_revconfig_scratch_b.ini"].decode()
        self.assertTrue(srv.startswith("; The scratch_b server revconfig"))
        self.assertIn("pack_revconfig = pack_revconfig_scratch_b.ini", srv)
        self.assertIn("revconfig/scratch_b/client_revconfig_scratch_b.ini", srv)
        self.assertIn("scratch_b", rn.worlds(self.c))
        # No content file is made: the record stays torirs's, named by both.
        for d in ("configs/scratch_b", "clientscripts/scratch_b", "scripts/quests/garden/scratch_b"):
            self.assertFalse(os.path.exists(os.path.join(self.c, d)), d)
        # The lists: torirs's, every line (its own a.rs2 included).
        for lst in rn.LISTS:
            self.assertEqual([l for l in read(self.c, "pack/scratch_b/" + lst).split("\n")
                              if l and not l.startswith("//")],
                             [l for l in read(self.c, "pack/torirs/" + lst).split("\n")
                              if l and not l.startswith("//")])
        self.assertIn("revconfig = pack_revconfig_scratch_b.ini",
                      read(self.repo, "revconfig/scratch_b/client_revconfig_scratch_b.ini"))
        self.assertEqual(rn.world_layout(self.c, "scratch_b"), ("osrs243", "none"))
        # A copy of a copy.
        self.run_plan(rn.plan_new_from(self.c, self.repo, "scratch_c", "scratch_b"))
        self.assertEqual(rn.verify_copy(self.c, "scratch_c", "torirs", rn._renamer(self.c, "torirs", "scratch_c")), [])

    def test_no_pack_revconfig(self):
        """A world is made with its pack revconfig: a folder with only lists
        is refused, not guessed from its lines."""
        put(self.c, "pack/later/script.packsources", "scripts/areas/osrs243/a.rs2\n")
        with self.assertRaises(rn.Refused) as e:
            rn.world_layout(self.c, "later")
        self.assertIn("pack/later/pack_revconfig_later.ini: missing", str(e.exception))

    def test_old_form_list_is_refused(self):
        put(self.c, "pack/torirs/script.packsources", "// torirs\nscripts/areas/osrs243/\n")
        with self.assertRaises(rn.Refused) as e:
            rn.plan_new_from(self.c, self.repo, "scratch_b", "torirs")
        self.assertIn("pack/torirs/script.packsources:2: \"scripts/areas/osrs243/\" is the old form", str(e.exception))
        self.assertIn("write one list line per file", str(e.exception))

    def test_rollback(self):
        """A world that cannot be made leaves nothing: a copy that is not the
        source renamed, or a new world the generator refuses."""
        plan = rn.plan_new_from(self.c, self.repo, "scratch_b", "torirs")
        plan.renamer = lambda data: data   # the check's renamer is not the plan's
        before = tree_files(self.top)
        with self.assertRaises(rn.Refused) as e:
            self.run_plan(plan)
        self.assertIn("pack_revconfig_scratch_b.ini", str(e.exception))
        self.assertEqual(tree_files(self.top), before)
        plan = rn.plan_new(self.c, self.repo, "scratch_b", "osrs243")
        os.remove(os.path.join(self.c, "pack/osrs243/2_configs.pack"))
        before = tree_files(self.top)
        with self.assertRaises(rn.Refused) as e:
            self.run_plan(plan)
        self.assertIn("design gap", str(e.exception))
        self.assertEqual(tree_files(self.top), before)
        self.assertFalse(os.path.exists(os.path.join(self.c, "pack/scratch_b")))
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
        # Its folders named for it, and the feature folders its lists name a
        # file in (scripts/areas/torirs/ and scripts/quests/garden/torirs/).
        self.assertIn("own folders: clientscripts/torirs/ scripts/<feature>/torirs/ (2 features)\n", text)
        self.assertIn("client revconfig: yes; [ids] wide = none", text)
        # npc: the cache's 0-1 and the world's pin 5.
        self.assertIn("npc  highest id      5 of 65536:  65530 free", text)


if __name__ == "__main__":
    unittest.main(verbosity=1)
