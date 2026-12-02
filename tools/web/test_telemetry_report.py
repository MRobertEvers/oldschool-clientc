#!/usr/bin/env python3
"""telemetry_report.py --long-frames: the cause each long_frame is given, and
the timeline and summary printed for a recorded session.

testdata/long_frames.jsonl is a real session's stream (headless Chrome, the
local OSRS 243 stack, a cold profile, WebGL2 Post-TFA after the launch's
software frames, 2026-12-02), kept to its long_frame and drv_mark events.

    python3 -m unittest tools/web/test_telemetry_report.py
"""
import contextlib
import io
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import telemetry_report as tr  # noqa: E402

RECORDED = os.path.join(HERE, 'testdata', 'long_frames.jsonl')


def frame(**kw):
    d = {'iv': 60.0, 'app': 50.0, 'out': 10.0, 'thr': 25.0, 'ph': {'tick_pump': 40.0, 'draw': 5.0}}
    d.update(kw)
    return d


class Cause(unittest.TestCase):
    def test_one_long_task_step_names_its_task(self):
        self.assertEqual(tr.long_frame_cause(frame(task='GameProtoExec', task_ms=39.0, arc_ms=20.0)),
                         'task GameProtoExec')

    def test_timed_work_outranks_a_short_task(self):
        self.assertEqual(tr.long_frame_cause(frame(task='X', task_ms=8.0, arc=200, arc_ms=40.0)),
                         'archive decompress')
        self.assertEqual(tr.long_frame_cause(frame(ref=1, ref_ms=30.0)), 'ref table decode')
        self.assertEqual(tr.long_frame_cause(frame(cs2=500, cs2_ms=30.0)), 'client scripts')

    def test_work_between_frames_is_said_to_be(self):
        d = frame(app=2.0, out=50.0, iv=52.0, ref=2, ref_ms=30.0)
        self.assertEqual(tr.long_frame_cause(d), 'ref table decode (between frames)')
        d = frame(app=2.0, out=50.0, iv=52.0, idb={'put_ms': 20.0, 'w': 1024})
        self.assertEqual(tr.long_frame_cause(d), 'IndexedDB writes (between frames)')
        # The landed hook stepped the packet queue between two frames.
        d = frame(app=1.0, out=49.0, iv=50.0, task='GameProtoExec', task_ms=38.0)
        self.assertEqual(tr.long_frame_cause(d), 'task GameProtoExec (between frames)')

    def test_the_browsers_own_time(self):
        d = frame(app=2.0, out=50.0, loaf={'kind': 'loaf', 'ms': 60, 'scr': 5, 'layout': 3, 'other': 40})
        self.assertEqual(tr.long_frame_cause(d), 'browser: GC/other')
        self.assertEqual(tr.long_frame_cause(frame(app=2.0, out=50.0)), 'outside the client (browser)')

    def test_many_small_steps_name_the_load_kind(self):
        d = frame(steps=2700, steps_ms=40.0, task='AssetLoad:config', task_ms=1.0, ld={'config': 1175, 'texture': 3})
        self.assertEqual(tr.long_frame_cause(d), 'many task steps (config loads)')

    def test_upload_render_and_phase(self):
        self.assertEqual(tr.long_frame_cause(frame(gl={'up_kb': 65536, 'buf': 1})), 'GPU upload')
        self.assertEqual(tr.long_frame_cause(frame(ph={'draw': 40.0})), 'render')
        self.assertEqual(tr.long_frame_cause(frame()), 'phase tick_pump')

    def test_a_hidden_tab_and_a_tab_just_shown(self):
        self.assertEqual(tr.long_frame_cause(frame(hidden=1)), 'tab hidden')
        self.assertEqual(tr.long_frame_cause(frame(app=1.0, out=200.0, vis_ms=12)), 'tab just shown')


class Recorded(unittest.TestCase):
    def setUp(self):
        sessions = tr.build(tr.load([RECORDED]))
        self.assertEqual(len(sessions), 1)
        self.session = next(iter(sessions.values()))

    def test_every_long_frame_is_read(self):
        rows = tr.long_frames(self.session)
        self.assertEqual(len(rows), 6)
        self.assertEqual([round(r['d']['iv']) for r in rows], [35, 38, 55, 101, 101, 33])

    def test_the_timeline_and_the_summary(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            tr.print_long_frames(self.session)
        text = out.getvalue()
        # The login world build: the blocking build's task step, and the frame
        # after it, where the post-login loads decompress 261 archives.
        self.assertIn('task GameProtoExec 39ms', text)
        self.assertIn('261 archives 4.5 MB 65ms', text)
        self.assertIn('6 long frames; by cause:', text)
        summary = text.split('by cause:')[1]
        self.assertIn('3  50.0%', summary)
        self.assertIn('outside the client (browser)', summary)
        self.assertIn('archive decompress', summary)
        self.assertIn('task GameProtoExec', summary)


if __name__ == '__main__':
    unittest.main()
