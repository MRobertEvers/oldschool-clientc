#!/usr/bin/env python3
"""Tests for tools/ss_allocate.py on an editor lane: a var declared with no id.

    python3 tools/test_ss_allocate_lane.py

A var's name is its kind and its name, with no id (docs/PACK_REVCONFIG.md,
"Names, not ids, on disk"): a block of ours is spelled `[varp_torirs_<name>]`
and the allocator takes it as written, so nothing in the sources is respelled
and nothing is ever written through a lane's link into its base. A block in
any other spelling (bare, or with the id the old spelling carried) is refused
with the spelling to use.

Everything is built under a temporary directory.
"""
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, HERE)

import ss_allocate  # noqa: E402

VARP = (
    '// The quest\'s progress.\n'
    '[varp_torirs_thistle_quest]\n'
    'scope=perm\n'
)
SCRIPT = (
    '[debugproc,thistle]\r\n'
    '%varp_torirs_thistle_quest = ^thistle_not_started;\r\n'
)
BASE_SCRIPT = '[debugproc,other]\n%varp_torirs_thistle_quest = 0;\n'


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as handle:
        handle.write(text.encode('utf-8'))


def read(path):
    with open(path, 'rb') as handle:
        return handle.read().decode('utf-8')


class LaneAllocate(unittest.TestCase):
    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory()
        root = self.scratch.name
        self.base = os.path.join(root, 'base', 'osrs-content')
        self.lane = os.path.join(root, 'lanes', 'q', 'content')
        self.base_script = os.path.join(self.base, 'server', 'scripts', 'areas', 'other.rs2')
        write(self.base_script, BASE_SCRIPT)
        os.makedirs(os.path.join(self.lane, 'ported'))
        os.makedirs(os.path.join(self.lane, 'configs'))
        quest = os.path.join(self.lane, 'server', 'scripts', 'quests', 'quest_thistle')
        self.varp = os.path.join(quest, 'configs', 'quest_thistle.varp')
        self.script = os.path.join(quest, 'scripts', 'quest_thistle.rs2')
        write(self.varp, VARP)
        write(self.script, SCRIPT)
        # A file of the lane that is still the base's: a second hard link.
        self.linked = os.path.join(self.lane, 'server', 'scripts', 'areas', 'other.rs2')
        os.makedirs(os.path.dirname(self.linked))
        os.link(self.base_script, self.linked)

    def tearDown(self):
        self.scratch.cleanup()

    def run_tool(self):
        return subprocess.run([sys.executable, os.path.join(HERE, 'ss_allocate.py'), '--tree', self.lane],
                              capture_output=True, text=True)

    def test_own_files_leave_links_out(self):
        own = ss_allocate.own_text_files(self.lane)
        self.assertIn('server/scripts/quests/quest_thistle/configs/quest_thistle.varp', own)
        self.assertIn('server/scripts/quests/quest_thistle/scripts/quest_thistle.rs2', own)
        self.assertNotIn('server/scripts/areas/other.rs2', own, 'a hard link to the base is not the lane\'s file')

    def test_a_full_name_is_allocated_as_written(self):
        result = self.run_tool()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        ledger = read(os.path.join(self.lane, 'pack', 'varp.alloc'))
        self.assertRegex(ledger, r'\n\d+=varp_torirs_thistle_quest\n')
        self.assertEqual(read(self.varp), VARP, 'the block is not respelled')
        self.assertEqual(read(self.script), SCRIPT, 'nor is the script')
        self.assertEqual(read(self.base_script), BASE_SCRIPT, 'the base tree is not written')
        self.assertEqual(os.stat(self.linked).st_nlink, 2, 'the link is still a link')
        # Idempotent.
        self.assertEqual(self.run_tool().returncode, 0)
        self.assertEqual(ledger, read(os.path.join(self.lane, 'pack', 'varp.alloc')))

    def test_a_bare_or_numbered_block_is_refused(self):
        for block in ('[thistle_two]', '[varp9517_thistle_two]'):
            write(self.varp, VARP + '\n' + block + '\nscope=perm\n')
            result = self.run_tool()
            self.assertNotEqual(result.returncode, 0, block)
            self.assertIn('[varp_torirs_thistle_two]', result.stdout, 'the error names the spelling to use')
            self.assertNotIn('thistle_two', read(os.path.join(self.lane, 'pack', 'varp.alloc'))
                             if os.path.exists(os.path.join(self.lane, 'pack', 'varp.alloc')) else '')


if __name__ == '__main__':
    unittest.main()
