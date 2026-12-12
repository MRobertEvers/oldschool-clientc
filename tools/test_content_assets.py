#!/usr/bin/env python3
"""tools/content_assets.py against a stand-in cachepack. Hermetic.

    python3 tools/test_content_assets.py
"""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "content_assets.py")

# Writes what `cachepack unpack --assets` would, the same bytes every run.
FAKE_CACHEPACK = """#!/bin/sh
while [ $# -gt 0 ]; do
  case "$1" in --src) shift; SRC="$1";; esac
  shift
done
mkdir -p "$SRC/configs/osrs1" "$SRC/pack/osrs1" "$SRC/maps" "$SRC/sprites/sprite_0" "$SRC/sprites/sprite_1"
printf '[cache]\\nrevision = 1\\n' > "$SRC/meta.ini"
printf '0=npc_0\\n' > "$SRC/configs/osrs1/all.npc.compack"
printf '9=npc\\n' > "$SRC/pack/osrs1/2_configs.pack"
printf 'm' > "$SRC/maps/m50_50.map"
printf 'old' > "$SRC/sprites/sprite_0/0.bmp"
printf 'new' > "$SRC/sprites/sprite_1/0.bmp"
printf '0=m50_50\\n' > "$SRC/pack/osrs1/5_maps.pack"
printf '[]\\n' > "$SRC/pack/osrs1/5_maps.xteas.json"
printf 'protocol=6\\n' > "$SRC/pack/osrs1/8_sprites.groups"
printf '0=1 2\\n' > "$SRC/configs/osrs1/all.npc.order"
printf '0=sprite_0\\n1=sprite_1\\n' > "$SRC/pack/osrs1/8_sprites.pack"
"""


class ContentAssets(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="content_assets.")
        self.cache = os.path.join(self.root, "cache.osrs1")
        os.makedirs(self.cache)
        with open(os.path.join(self.cache, "main_file_cache.dat2"), "wb") as f:
            f.write(b"\0" * 520)
        # No reference tables: no index is named.
        open(os.path.join(self.cache, "main_file_cache.idx255"), "wb").close()
        self.content = os.path.join(self.root, "content")
        os.makedirs(self.content)
        # The tree's own revision (pack/osrs243/, tools/name_ids.py tree_pack).
        with open(os.path.join(self.content, "meta.ini"), "w") as f:
            f.write("[cache]\nrev_name = osrs243\n")
        # The pool: osrs1 is the first revision, so only sprites/osrs1/ holds
        # groups its packs may name (docs/PACK_REVCONFIG.md, "First seen"). One
        # there with the same bytes as sprite_0, under the tree's name for it;
        # a top-level copy is not the pool and is never named.
        for where in (("osrs1", "side_icon"), ("side_icon",)):
            os.makedirs(os.path.join(self.content, "sprites", *where))
            with open(os.path.join(self.content, "sprites", *where, "0.bmp"), "w") as f:
                f.write("old")
        self.cachepack = os.path.join(self.root, "cachepack")
        with open(self.cachepack, "w") as f:
            f.write(FAKE_CACHEPACK)
        os.chmod(self.cachepack, 0o755)

    def tearDown(self):
        shutil.rmtree(self.root)

    def run_tool(self, *extra):
        return subprocess.run(
            [sys.executable, TOOL, "--rev", "osrs1", "--cache", self.cache, "--content",
             self.content, "--cachepack", self.cachepack] + list(extra),
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    def read(self, rel):
        with open(os.path.join(self.content, rel)) as f:
            return f.read()

    def test_files_into_the_pool(self):
        first = self.run_tool()
        self.assertEqual(first.returncode, 0, first.stdout)
        # Same bytes as a pool group: named, not written.
        self.assertFalse(os.path.exists(os.path.join(self.content, "sprites/osrs1/sprite_0")))
        self.assertEqual(self.read("pack/osrs1/8_sprites.pack"),
                         '// files: sprites/\n0=sprite_0 file("osrs1/side_icon")\n'
                         '1=sprite_1 file("osrs1/sprite_1")\n')
        self.assertEqual(self.read("sprites/osrs1/sprite_1/0.bmp"), "new")
        self.assertEqual(self.read("sprites/osrs1/side_icon/0.bmp"), "old")
        self.assertEqual(self.read("sprites/side_icon/0.bmp"), "old")
        self.assertEqual(self.read("pack/osrs1/5_maps.pack"),
                         '// files: maps/\n0=m50_50 file("osrs1/m50_50")\n')
        for rel in ("configs/osrs1/all.npc.compack", "configs/osrs1/groups.pack",
                    "maps/osrs1/m50_50.map", "pack/osrs1/5_maps.xteas.json", "pack/osrs1/meta.ini",
                    "pack/osrs1/8_sprites.groups", "configs/osrs1/all.npc.order",
                    "pack/osrs1/assets.manifest"):
            self.assertTrue(os.path.isfile(os.path.join(self.content, rel)), rel)
        self.assertFalse(os.path.exists(os.path.join(self.content, "pack/osrs1/2_configs.pack")))

    def test_second_run_changes_nothing(self):
        self.assertEqual(self.run_tool().returncode, 0)
        old = 1_000_000_000
        for d, _, files in os.walk(self.content):
            for name in files:
                os.utime(os.path.join(d, name), (old, old))
        again = self.run_tool()
        self.assertEqual(again.returncode, 0, again.stdout)
        self.assertIn("unchanged", again.stdout)
        for d, _, files in os.walk(self.content):
            for name in files:
                self.assertEqual(os.stat(os.path.join(d, name)).st_mtime, old, name)
        self.assertEqual(self.run_tool("--check").returncode, 0)

    def test_refuses_edited(self):
        self.assertEqual(self.run_tool().returncode, 0)
        with open(os.path.join(self.content, "configs/osrs1/all.npc.compack"), "a") as f:
            f.write("1=edited\n")
        refused = self.run_tool()
        self.assertNotEqual(refused.returncode, 0)
        self.assertIn("edited   configs/osrs1/all.npc.compack", refused.stdout)
        self.assertNotEqual(self.run_tool("--check").returncode, 0)
        forced = self.run_tool("--force")
        self.assertEqual(forced.returncode, 0, forced.stdout)
        self.assertEqual(self.read("configs/osrs1/all.npc.compack"), "0=npc_0\n")


class HashField(unittest.TestCase):
    def test_hash_field(self):
        sys.path.insert(0, os.path.dirname(TOOL))
        import content_assets as ca
        self.assertEqual(ca.hash_field("m50_50", "osrs1/m50_50", ca.djb2("m50_50")), ("", None))
        self.assertEqual(ca.hash_field("song_0", "scape_main", ca.djb2("scape main")),
                         (' hashname("scape main")', None))
        self.assertEqual(ca.hash_field("sprite_7", "osrs1/sprite_7", 12345),
                         (" hashcode(12345)", None))
        # The tree's name for the same id gives the group its own name back.
        self.assertEqual(ca.hash_field("font_495", "osrs1/font_495", ca.djb2("p12_full"),
                                       ["p12_full"]), ("", "p12_full"))
        self.assertEqual(ca.djb2("a"), 97)
        self.assertEqual(ca.djb2("scape main"), (lambda h: h - (1 << 32) if h >= 1 << 31 else h)(
            sum(ord(c) * 31 ** i for i, c in enumerate(reversed("scape main"))) & 0xFFFFFFFF))


if __name__ == "__main__":
    unittest.main()
