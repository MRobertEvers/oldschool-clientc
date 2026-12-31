#!/usr/bin/env python3
"""tools/check_old_paths.py on a small git repository written here: a line
naming the old server folder or server pack folder (spelled out, or as two
path parts), a record under configs/<world>/, an id ledger file, the lanes'
folder, a membership file, a lane-shaped pack/ or configs/ folder,
configs/<rev> found by its name or an npc ledger folder fails; a table under configs/<world>/, the new layout's
paths and a placeholder world pass; an ALLOW file and a PENDING file do not
fail the run; an ALLOW entry that matches no file does.

    python3 tools/test_check_old_paths.py
"""

import contextlib
import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_old_paths as cop  # noqa: E402

OLD = cop.OLD_SERVER    # never spelled in this file: the check reads it too
OLD_PACK = cop.OLD_SERVER_PACK
LEDGER = cop.OLD_LEDGER
LANES = cop.OLD_LANES
STATS, COMBAT, MOVE = cop.OLD_NPC_LEDGERS


def put(root, rel, text):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


class OldPaths(unittest.TestCase):
    def setUp(self):
        self.repo = tempfile.mkdtemp(prefix="check_old_paths_")
        self.content = os.path.join(self.repo, "content")
        for w in ("osrs243", "torirs", "torirs_extras"):
            os.makedirs(os.path.join(self.content, "pack", w))
        subprocess.run(["git", "init", "-q", self.repo], check=True)
        # The real ALLOW and PENDING name this repository's files (PENDING is
        # empty once the move is applied); these name the test's.
        self.allow = cop.ALLOW
        self.pending = cop.PENDING
        cop.ALLOW = {"tools/organize_data/**": "a test entry"}
        cop.PENDING = ("src/editor/*",)

    def tearDown(self):
        cop.ALLOW = self.allow
        cop.PENDING = self.pending
        shutil.rmtree(self.repo)

    def run_check(self, *extra):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = cop.main(["--repo", self.repo, "--content", self.content] + list(extra))
        return code, out.getvalue()

    def hits(self, text):
        put(self.repo, "tools/t.py", text)
        return cop.scan(self.repo, ["tools/t.py"], cop.worlds(self.content)).get("tools/t.py", [])

    def test_old_places_fail(self):
        for line in ('ROOT = "%s/osrs243"\n' % OLD,
                     'x = CONTENT / "server" / "scripts" / "osrs243"\n',
                     "roots = ['server', 'scripts']\n",
                     "# see %s\n" % OLD,
                     'p = "configs/torirs_extras/curses/curses.obj"\n',
                     'p = "configs/torirs/halloween2026.npc"\n',
                     'p = "configs/osrs239/all.npc"\n',
                     'p = "configs/torirs_extras/summoning/"\n',
                     'p = "content/%s"\n' % OLD_PACK,
                     "parts = ('server', 'pack')\n",
                     'snprintf(path, n, "%%s/%%s%s", dir, kind);\n' % LEDGER,
                     '/* varp%s: 2730=x */\n' % LEDGER,
                     'p = "pack/npc%s"\n' % LEDGER,
                     '"%s",\n' % LEDGER,
                     'snprintf(p, n, "%%s/%s", content);\n' % LANES,
                     "DIRTY=$(git status -- 'pack/$(OSRS_REV)/*.client')\n",
                     'p = "tree/pack/osrs243/npc.server"\n',
                     'snprintf(p, n, "%s/%s/pack/%s.pack", tree, dest, kind);\n',
                     'snprintf(p, n, "%s/%s/configs", tree, dest);\n',
                     "p = f'{tree}/{lane}/pack'\n",
                     "const pack = lane + '/pack/7_models.pack';\n",
                     'return content / "configs" / name_ids.tree_rev(str(content))\n',
                     'p = "%s/g/goblin.stats"\n' % STATS,
                     "glob.glob(os.path.join(CONTENT, '%s', '*', '*.combat'))\n" % COMBAT,
                     '#define DIR "%s"\n' % MOVE):
            self.assertEqual(len(self.hits(line)), 1, line)

    def test_new_places_and_tables_pass(self):
        for line in ('p = "scripts/quests/quest_demon/osrs243/delrith.rs2"\n',
                     'p = "clientscripts/osrs243/x.cs2"\n',
                     'p = "configs/osrs243/config_2.bin"\n',
                     'p = "configs/osrs243/all.npc.order"\n',
                     'p = "configs/torirs_extras/12_clientscripts.pack"\n',
                     'p = "configs/torirs/.revision"\n',
                     'cp configs/osrs243/config_* x\n',
                     'p = "configs/%s/all.npc" % world\n',
                     'p = "configs/<world>/x.npc"\n',
                     'p = "myconfigs/torirs/x.npc"\n',
                     'p = "build/serverpack"\n',
                     'snprintf(p, n, "%s/gen/2/server/pack.stamp", dir);\n',
                     'this.buffer = Buffer.alloc(0);\n',
                     'lc_pack_save(&ctx->names.alloc[type], path);\n',
                     'p = "pack/osrs243/2_configs.client.pack"\n',
                     '* `pack/<rev>/<ns>.client` and `pack/<rev>/<ns>.server` say\n',
                     'snprintf(p, n, "%s/pack/%s/%s.pack", tree, world, kind);\n',
                     'p = "imported/x"\n',
                     'npc_combat_stat(npc_stat(magic), npc_param(magicattack))\n',
                     '-- skill_combat/%s.rs2:67\n' % COMBAT,
                     'int %s;\n' % COMBAT,
                     '"%s_melee"\n' % COMBAT):
            self.assertEqual(self.hits(line), [], line)

    def test_allow_and_pending_do_not_fail(self):
        put(self.repo, "tools/ok.py", "x = 1\n")
        put(self.repo, "tools/organize_data/answers/0001.tsv", "\n")
        self.assertEqual(self.run_check()[0], 0)
        put(self.repo, "tools/bad.py", 'ROOT = "%s"\n' % OLD)
        code, out = self.run_check()
        self.assertEqual(code, 1)
        self.assertIn("tools/bad.py:1:", out)
        os.remove(os.path.join(self.repo, "tools/bad.py"))
        put(self.repo, "tools/organize_data/answers/0001.tsv", "%s/osrs243/a.rs2\n" % OLD)   # ALLOW
        put(self.repo, "src/editor/editor_x.c", '"%s"\n' % OLD)                             # PENDING
        code, out = self.run_check()
        self.assertEqual(code, 0, out)
        self.assertIn("1 pending in 1 file(s)", out)
        self.assertNotIn("editor_x.c", out)
        code, out = self.run_check("--pending")
        self.assertIn("src/editor/editor_x.c:1: (pending)", out)

    def test_a_file_outside_the_roots_is_not_read(self):
        put(self.repo, "docs/history.txt", "%s/osrs243\n" % OLD)
        put(self.repo, "tools/organize_data/a.tsv", "\n")
        self.assertEqual(self.run_check()[0], 0)

    def test_stale_allow_entry_fails(self):
        put(self.repo, "tools/organize_data/a.tsv", "\n")
        cop.ALLOW["tools/never_there.py"] = "a test entry"
        code, out = self.run_check()
        self.assertEqual(code, 1)
        self.assertIn("ALLOW tools/never_there.py matches no file", out)

    def test_glob(self):
        self.assertTrue(cop.glob_match("tools/a/b/c.md", "**/*.md"))
        self.assertTrue(cop.glob_match("c.md", "**/*.md"))
        self.assertTrue(cop.glob_match("src/agent_x.c", "src/agent*"))
        self.assertFalse(cop.glob_match("tools/agent/x/y.py", "tools/agent/*"))
        self.assertTrue(cop.glob_match("tools/agent/y.py", "tools/agent/*"))


if __name__ == "__main__":
    unittest.main()
