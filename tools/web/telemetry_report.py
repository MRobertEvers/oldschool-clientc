#!/usr/bin/env python3
"""Read the web client's black-box reports (io_server POST /telemetry).

io_server appends each report the page posts to <telemetry-dir>/<UTC date>.jsonl
(default logs/telemetry/ under the server's working directory; on the NUC
~/torirs/live/logs/telemetry/). src/web/torirs_telemetry.js says what a report
holds and when one is sent.

    tools/web/telemetry_report.py                     # every session, one line each
    tools/web/telemetry_report.py --incidents         # + a timeline before each incident
    tools/web/telemetry_report.py --sid 3f9a...       # one session's whole timeline
    tools/web/telemetry_report.py --ua iPad DIR_OR_FILES...
    tools/web/telemetry_report.py --ua iPad --touch   # one line per finger, lost taps marked
    tools/web/telemetry_report.py --ua Kindle --reftables  # where "Checking for updates" went
    tools/web/telemetry_report.py --long-frames       # every long frame, and what caused them

--reftables prints, per reference table the boot opened, the three timed steps:
    read    ref_table_read (torirs_hostio.js): from the database or the wire,
            the database read, the network wait, the database write
    decode  ref_table_decode (platform_web_api.c): compression, sizes, groups,
            decompress and parse time; one row per decode, `n` counts them
and, on their own line, the tables the bar waited for (ref_table_open,
task_dat2_preload.c: queued to usable, the read, the decode and any wait behind
other tables' work) and preload_indices, the whole span the bar showed. Those
are keyed by the client's table ROLE, which past 15 is not the disk number the
read and decode rows carry, so they are listed by name, not joined.

--touch reads the input breadcrumbs a touch device sends (touch_js, touch,
ui_click, menu_use; torirs_telemetry.js) as one row per finger: what the
browser delivered, what the client's touch policy took it for, where the click
landed in the UI tree and which menu row ran. A row is marked when the finger
did nothing a tap should have done:
    NO-CLIENT   the browser saw it, the client's touch layer never did
    DRAG        a quick (<=150 ms), short finger the policy took for a drag
                (travel vs the slop it was held to: 32 on the world, 12 off it)
    HOLD/MULTI  taken for a long press / part of a two-finger gesture
    NOTHING     a tap whose click hit no component and ran no menu row
    NO-PICK     a world tap whose pick held nothing: "Walk here" to nowhere,
                no packet sent (gpu_world_swap .. gpu_world_baked is the
                window the relogin losses fell in)

--growth prints, per session, every event that says where memory grew: ToriMem
big blocks (`big_block`, `churn` marks a site's second), a renderer buffer's
CPU pages passing another 16 (`cpu_storage`, by label), and a GL buffer that
raised the context's total to a new high by 16 MB or grew 32 MB at once
(`gl_buffer_grow`) -- each with the wasm stack of the call that did it. A release module has no names, so a frame reads `#1234`;
--symbols <torirs.js.symbols> names them. The map is written by the link
(`--emit-symbol-map`, into the build's object directory) and belongs to that
one build: the session's `module` event gives the wasm size to match it by.

    tools/web/telemetry_report.py --ua iPhone --growth --symbols src/build_web_opt/torirs.js.symbols DIR

--long-frames prints a session's `long_frame` events (main/main_long_frame.c,
torirs_telemetry.js) as a timeline -- the time, the frame's interval, the
client's own work and what the page did after it (`out`), the two longest
phases and the two weightiest things the frame did -- and then a summary of
which CAUSE accounts for how many of them and how much time over the
threshold. A frame's cause is read from its event (long_frame_cause): the
longest task step when it is most of the frame, a decode, a store write, a GPU
upload, the render, the browser's own work, ... -- see that function for the
order the evidence is weighed in.

An INCIDENT is one of: the WebGL context lost, the main thread blocked (the
watchdog's report), a tab that ended without a pagehide while visible (the
next load's `previous_unclean`), a stall of 2 s or more, a wasm abort, a GL
error, a world buffer that could not be allocated.
"""

import argparse
import json
import os
import sys
from collections import defaultdict

INCIDENT_KINDS = {
    'gl_context_lost', 'gl_context_failed', 'gl_context_creation_error', 'wasm_abort',
    'gl_error', 'js_error', 'promise_rejection',
}


def mb(n):
    if not isinstance(n, (int, float)):
        return '?'
    return f'{n / 1048576:.0f}MB'


def load(paths):
    files = []
    for p in paths:
        if os.path.isdir(p):
            files += sorted(os.path.join(p, f) for f in os.listdir(p) if f.endswith('.jsonl'))
        else:
            files.append(p)
    reports = []
    for f in files:
        with open(f, encoding='utf-8', errors='replace') as fh:
            for line in fh:
                line = line.strip()
                if not line:
                    continue
                try:
                    reports.append(json.loads(line))
                except json.JSONDecodeError:
                    print(f'{f}: unreadable line skipped', file=sys.stderr)
    return reports


class Session:
    def __init__(self, sid):
        self.sid = sid
        self.device = None
        self.args = None
        self.boot_wall = None
        self.events = {}           # n -> event
        self.blocked = []          # watchdog reports
        self.unclean = None        # filled from the NEXT session's previous_unclean
        self.last_snapshot = None
        self.last_wall = 0
        self.gl_peak = 0
        self.heap_peak = 0

    def note_snapshot(self, snap):
        if not isinstance(snap, dict):
            return
        self.last_snapshot = snap
        self.heap_peak = max(self.heap_peak, snap.get('heap_peak') or snap.get('heap') or 0)
        self.gl_peak = max(self.gl_peak, (snap.get('gl') or {}).get('peak') or 0)

    def add_events(self, events):
        for ev in events or []:
            if isinstance(ev, dict) and 'n' in ev:
                self.events[ev['n']] = ev

    def timeline(self):
        return [self.events[n] for n in sorted(self.events)]


def build(reports):
    sessions = {}

    def get(sid):
        if sid not in sessions:
            sessions[sid] = Session(sid)
        return sessions[sid]

    for wrapped in reports:
        r = wrapped.get('report') if isinstance(wrapped, dict) else None
        if not isinstance(r, dict) or 'sid' not in r:
            continue
        s = get(r['sid'])
        if r.get('device'):
            s.device = r['device']
        if r.get('args'):
            s.args = r['args']
        if r.get('boot_wall'):
            s.boot_wall = r['boot_wall']
        s.last_wall = max(s.last_wall, r.get('wall') or 0)
        if r.get('reason') == 'main_thread_blocked':
            s.blocked.append(r)
            state = r.get('state') or {}
            s.add_events(state.get('tail'))
            continue
        s.add_events(r.get('events'))
        if r.get('snapshot'):
            s.note_snapshot(r['snapshot'])
        prev = r.get('previous')
        if r.get('reason') == 'previous_unclean' and isinstance(prev, dict) and prev.get('sid'):
            p = get(prev['sid'])
            p.unclean = prev
            p.add_events(prev.get('events'))
            if prev.get('snapshot'):
                p.note_snapshot(prev['snapshot'])
            if prev.get('boot_wall'):
                p.boot_wall = p.boot_wall or prev['boot_wall']
            if not p.device and r.get('device'):
                p.device = r['device']  # same browser, the next load
    return sessions


def gpu_name(s):
    for ev in s.timeline():
        if ev.get('k') == 'gl_context' and isinstance(ev.get('d'), dict):
            d = ev['d']
            return f"{d.get('type')} {d.get('gpu') or d.get('renderer') or ''}".strip()
    return '-'


def is_incident(ev):
    k = ev.get('k')
    d = ev.get('d')
    if k in INCIDENT_KINDS:
        return True
    if k == 'stall' and isinstance(d, dict) and (d.get('ms') or 0) >= 2000:
        return True
    if k == 'gpu_world_alloc' and isinstance(d, dict) and d.get('ok') == 0:
        return True
    if k == 'stderr' and isinstance(d, str) and any(
            w in d.lower() for w in ('abort', 'cannot enlarge', 'out of memory', 'glgeterror')):
        return True
    return False


def short_ua(device):
    if not device:
        return '?'
    ua = device.get('ua') or ''
    # iPadOS Safari asks for the desktop site: a "Macintosh" with a touch screen.
    if 'Macintosh' in ua and (device.get('touch') or 0) > 1:
        ua = ua.replace('Macintosh', 'iPad')
    for tag in ('iPad', 'iPhone', 'Android', 'Macintosh', 'Windows', 'Linux'):
        if tag in ua:
            ver = ''
            if 'Version/' in ua:
                ver = ' Safari ' + ua.split('Version/')[1].split(' ')[0]
            elif 'CriOS/' in ua:
                ver = ' Chrome ' + ua.split('CriOS/')[1].split(' ')[0]
            return tag + ver
    return ua[:40]


def fmt_mem_tree(d):
    tree = d.get('tree') or {}
    top = sorted(((k, v) for k, v in tree.items() if '/' not in k), key=lambda kv: -kv[1][0])
    parts = []
    for k, v in top[:8]:
        kids = sorted(((c[len(k) + 1:], cv) for c, cv in tree.items()
                       if c.startswith(k + '/') and '/' not in c[len(k) + 1:]), key=lambda kv: -kv[1][0])
        inner = ', '.join(f'{c} {mb(cv[0])}' for c, cv in kids[:4])
        parts.append(f"{k} {mb(v[0])}" + (f" ({inner})" if inner else ''))
    used = f" used {mb(d.get('used'))}" if d.get('used') else ''
    return f"[{d.get('why')}] heap {mb(d.get('heap'))}{used}: " + '; '.join(parts)


SYMBOLS = {}


def load_symbols(path):
    """function index -> name, from emcc's --emit-symbol-map (`1234:name`)."""
    names = {}
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            idx, _, name = line.rstrip('\n').partition(':')
            if idx.isdigit() and name:
                names[int(idx)] = name
    return names


def frame_name(frame):
    if isinstance(frame, str) and frame.startswith('#') and frame[1:].isdigit():
        return SYMBOLS.get(int(frame[1:]), frame)
    return frame


# The frames a recorded event's own plumbing adds on top of every stack: the
# telemetry call and the hooks that make it. Dropped from the front.
PLUMBING = {'ToriPlatformWeb_Telemetry', 'web_telemetry_event', 'main_big_block_seen',
            'main_storage_grew', 'big_block_note'}


def fmt_stack(stack, limit=10):
    if not isinstance(stack, list) or not stack:
        return ''
    names = [frame_name(f) for f in stack]
    while names and names[0] in PLUMBING:
        names.pop(0)
    return ' < '.join(names[:limit])


GROWTH_KINDS = ('big_block', 'cpu_storage', 'gl_buffer_grow', 'module', 'heap_grow')


def print_growth(s):
    for ev in s.timeline():
        k = ev.get('k')
        if k not in GROWTH_KINDS:
            continue
        d = ev.get('d') if isinstance(ev.get('d'), dict) else {}
        t = f"{ev.get('t', 0) / 1000:9.1f}s"
        if k == 'module':
            print(f"    {t}  module     wasm {d.get('wasm_bytes')} bytes ({d.get('url')})")
        elif k == 'heap_grow':
            print(f"    {t}  heap       {mb(d.get('from'))} -> {mb(d.get('to'))}")
        elif k == 'big_block':
            print(f"    {t}  big block  {mb(d.get('bytes'))} in {d.get('group')} at {d.get('site')}"
                  f"{'  CHURN' if d.get('churn') else ''}")
        elif k == 'cpu_storage':
            print(f"    {t}  cpu pages  {d.get('label')}: {d.get('pages')} pages, {mb(d.get('bytes'))}")
        else:
            print(f"    {t}  gl buffer  {mb(d.get('prev'))} -> {mb(d.get('bytes'))} "
                  f"(context total {mb(d.get('total'))})")
        stack = fmt_stack(d.get('stack'))
        if stack:
            print(f"                 {stack}")


def fmt_event(ev):
    d = ev.get('d')
    if isinstance(d, dict) and isinstance(d.get('stack'), list):
        d = dict(d)
        d['stack'] = fmt_stack(d['stack'], 6)
    if ev.get('k') == 'mem_tree' and isinstance(d, dict):
        return f"{ev.get('t', 0) / 1000:9.1f}s  mem_tree  {fmt_mem_tree(d)}"
    if isinstance(d, (dict, list)):
        d = json.dumps(d, separators=(',', ':'))
    text = f"{ev.get('t', 0) / 1000:9.1f}s  {ev.get('k')}"
    if d is not None:
        text += '  ' + str(d)[:300]
    return text


def summary_line(s):
    tl = s.timeline()
    kinds = defaultdict(int)
    for ev in tl:
        kinds[ev.get('k')] += 1
    flags = []
    if kinds.get('gl_context_lost'):
        flags.append(f"LOST x{kinds['gl_context_lost']}")
    if s.blocked:
        flags.append(f"BLOCKED {max(b.get('blocked_ms', 0) for b in s.blocked) / 1000:.0f}s")
    if s.unclean:
        flags.append('KILLED(visible)' if s.unclean.get('ended_visible') else 'ended(hidden)')
    if kinds.get('wasm_abort'):
        flags.append('ABORT')
    big = [ev for ev in tl if ev.get('k') == 'stall' and isinstance(ev.get('d'), dict)
           and (ev['d'].get('ms') or 0) >= 2000]
    if big:
        flags.append(f'stalls>=2s x{len(big)}')
    rebuilds = kinds.get('world_rebuild_begin', 0)
    return (f"{s.sid}  {short_ua(s.device):22s} {gpu_name(s)[:34]:34s} "
            f"rebuilds={rebuilds:<3d} heap={mb(s.heap_peak)} "
            f"gl_peak={mb(s.gl_peak)}  {' '.join(flags)}")


def print_timeline(s, around=None, before=12):
    tl = s.timeline()
    if around is None:
        for ev in tl:
            print('   ', fmt_event(ev))
        return
    idx = [i for i, ev in enumerate(tl) if is_incident(ev)]
    shown = set()
    for i in idx:
        lo = max(0, i - before)
        if lo > 0 and (lo - 1) not in shown:
            print('    ...')
        for j in range(lo, i + 1):
            if j not in shown:
                mark = '>>' if j == i else '  '
                print(f'  {mark}', fmt_event(tl[j]))
                shown.add(j)
    if s.blocked:
        for b in s.blocked:
            snap = (b.get('state') or {}).get('snapshot') or {}
            print(f"  >> watchdog: main thread blocked {b.get('blocked_ms', 0) / 1000:.1f}s; "
                  f"last world event {json.dumps(snap.get('world'))}, heap {mb(snap.get('heap'))}, "
                  f"gl {json.dumps(snap.get('gl'), separators=(',', ':'))}")
    if s.unclean:
        u = s.unclean
        snap = u.get('snapshot') or {}
        gap = (u.get('alive_wall') or 0) - (u.get('boot_wall') or 0)
        print(f"  >> session ended without pagehide ({'VISIBLE' if u.get('ended_visible') else 'hidden'}) "
              f"{gap / 1000:.0f}s after boot; last world event {json.dumps(snap.get('world'))}, "
              f"heap {mb(snap.get('heap'))}, gl {json.dumps(snap.get('gl'), separators=(',', ':'))}")


INPUT_KINDS = ('touch_js', 'touch', 'ui_click', 'world_click', 'menu_use')


def touch_rows(s):
    """One dict per finger the browser lifted, with the client's events after it."""
    rows = []
    cur = None
    stalls = []
    for ev in s.timeline():
        k = ev.get('k')
        if k == 'stall' and isinstance(ev.get('d'), dict):
            stalls.append(ev)
            if cur is not None and cur['touch'] is None:
                cur['stall'] = max(cur['stall'], ev['d'].get('ms') or 0)
            continue
        if k in ('gpu_world_swap', 'gpu_world_baked', 'gpu_world_end'):
            rows.append({'marker': k, 't': ev.get('t', 0), 'd': ev.get('d')})
            continue
        if k not in INPUT_KINDS:
            continue
        d = ev.get('d') if isinstance(ev.get('d'), dict) else {}
        if k == 'touch_js':
            cur = {'t': ev.get('t', 0), 'js': d, 'touch': None, 'clicks': [], 'menus': [], 'stall': 0,
                   'world': None}
            rows.append(cur)
            continue
        if cur is None:
            continue
        if k == 'touch':
            if cur['touch'] is None:
                cur['touch'] = d
            else:  # a second native lift for one browser lift: its own row
                cur = {'t': ev.get('t', 0), 'js': {}, 'touch': d, 'clicks': [], 'menus': [], 'stall': 0,
                       'world': None}
                rows.append(cur)
        elif k == 'ui_click':
            cur['clicks'].append(d)
        elif k == 'world_click':
            cur['world'] = d
        elif k == 'menu_use':
            cur['menus'].append(d)
    return rows


def touch_verdict(row):
    js = row['js']
    t = row['touch']
    if js.get('target') not in (None, 'canvas'):
        return ''  # a page button, not the game
    if t is None:
        return 'NO-CLIENT'
    out = t.get('out')
    if out == 'drag':
        # quick and short: a tap that slid, not a camera turn or a widget drag
        short = (t.get('travel') or 0) <= 3 * (t.get('slop') or 12)
        return 'DRAG' if short and (t.get('ms') or 0) <= 150 else ''
    if out == 'hold':
        return 'HOLD' if not row['menus'] else ''
    if out == 'multi':
        return 'MULTI' if (js.get('fingers') or 0) == 0 else ''
    w = row.get('world')
    if w and not w.get('picks') and not w.get('fallback'):
        return 'NO-PICK'  # Walk here with nowhere to walk: nothing is sent
    hit = any(c.get('clicked', -1) >= 0 for c in row['clicks'])
    return '' if (row['menus'] or hit) else 'NOTHING'


def print_touch(s):
    rows = touch_rows(s)
    if not rows:
        print('    (no touch breadcrumbs: page or client older than the touch telemetry)')
        return
    counts = defaultdict(int)
    for row in rows:
        if 'marker' in row:
            d = row['d'] if isinstance(row['d'], dict) else {}
            print(f"    {row['t'] / 1000:9.1f}s  -- {row['marker']} records={d.get('records')}"
                  f" unbaked={d.get('unbaked', '-')}")
            continue
        v = touch_verdict(row)
        t = row['touch'] or {}
        js = row['js']
        counts[t.get('out', 'none')] += 1
        if v:
            counts['flag:' + v] += 1
        click = row['clicks'][-1] if row['clicks'] else None
        menu = row['menus'][-1] if row['menus'] else None
        parts = [f"{row['t'] / 1000:9.1f}s",
                 f"{v or 'ok':9s}",
                 f"js {js.get('ms', '?')}ms {js.get('travel', '?')}pt"
                 f"{' CANCEL' if js.get('cancel') else ''} x{js.get('scale')}",
                 (f"-> {t.get('out')}/{t.get('btn')} {t.get('ms')}ms travel {t.get('travel')}px"
                  f"/slop {t.get('slop')} cross {t.get('cross_ms')}ms at {t.get('x')},{t.get('y')}")
                 if t else '-> (client saw nothing)']
        if click:
            parts.append(f"click com=0x{(click.get('com') or 0) & 0xffffffff:08x} hit={click.get('clicked')}")
        if menu:
            parts.append(f"menu '{menu.get('text')}' a={menu.get('action')} r={menu.get('result')}")
        w = row.get('world')
        if w:
            same = w.get('stamp') and (w.get('sx'), w.get('sy')) == (w.get('x'), w.get('y'))
            parts.append(f"pick n={w.get('picks')} terrain={w.get('terrain')} scenery={w.get('scenery')} "
                         f"stamp={'here' if same else ('%s,%s' % (w.get('sx'), w.get('sy')) if w.get('stamp') else 'none')}"
                         f" in_view={w.get('in_view')} absent={w.get('absent')}")
        if row['stall']:
            parts.append(f"STALL {row['stall']}ms")
        print('   ', '  '.join(parts))
    print('    totals', ' '.join(f'{k}={v}' for k, v in sorted(counts.items())))


COMPRESSION = {0: 'none', 1: 'bzip2', 2: 'gzip', 3: 'lzma'}


def print_reftables(s):
    reads, decodes, opens, span = {}, defaultdict(list), {}, None
    for ev in s.timeline():
        d = ev.get('d')
        if not isinstance(d, dict):
            continue
        k = ev.get('k')
        if k == 'ref_table_read':
            reads[d.get('table')] = d
        elif k == 'ref_table_decode':
            decodes[d.get('table')].append(d)
        elif k == 'ref_table_open':
            opens[d.get('table')] = d
        elif k == 'preload_indices':
            span = d
    tables = sorted(set(reads) | set(decodes), key=lambda t: (t is None, t))
    if not tables:
        print('    (no reference table events: a page from before 2026-11-23)')
        return
    print(f"    {'table':>5} {'from':4} {'KB':>7} {'idb ms':>7} {'net ms':>7} {'put ms':>7}"
          f" | {'comp':5} {'raw KB':>7} {'groups':>6} {'decodes':>7} {'unpack ms':>9} {'parse ms':>9}"
          )
    tot = defaultdict(float)
    for t in tables:
        r = reads.get(t) or {}
        ds = decodes.get(t) or []
        first = ds[0] if ds else {}
        unpack = sum(x.get('decompress_ms') or 0 for x in ds)
        parse = sum(x.get('parse_ms') or 0 for x in ds)
        tot['read'] += r.get('ms') or 0
        tot['unpack'] += unpack
        tot['parse'] += parse
        print(f"    {t:>5} {str(r.get('from') or '-'):4}"
              f" {(r.get('bytes') or first.get('packed') or 0) / 1024:7.1f}"
              f" {r.get('idb_get_ms', '-'):>7} {r.get('net_ms', '-'):>7} {r.get('idb_put_ms', '-'):>7}"
              f" | {COMPRESSION.get(first.get('comp'), str(first.get('comp', '-'))):5}"
              f" {(first.get('raw') or 0) / 1024:7.1f} {first.get('groups', '-'):>6} {len(ds):>7}"
              f" {unpack:9.0f} {parse:9.0f}")
    if opens:
        print('    opened (ms from asked to usable): ' + ', '.join(
            f"{o.get('name')} {o.get('ms')}" for o in sorted(opens.values(), key=lambda o: -(o.get('ms') or 0))))
    print(f"    sum: read {tot['read']:.0f} ms (overlapping), decompress {tot['unpack']:.0f} ms,"
          f" parse {tot['parse']:.0f} ms (both on the main thread, back to back)"
          + (f"; whole index phase {span.get('ms')} ms" if span else ''))


def _num(d, key):
    v = d.get(key)
    return v if isinstance(v, (int, float)) else 0


def _sub(d, key):
    v = d.get(key)
    return v if isinstance(v, dict) else {}


def long_frame_what(d):
    """What a long frame did, weightiest first, as short strings. Weights are
    milliseconds where the event times the work (decodes, client scripts,
    task steps, the store's puts, the browser's own), a guess from the count
    otherwise."""
    items = []
    gl, idb, loaf, ld = _sub(d, 'gl'), _sub(d, 'idb'), _sub(d, 'loaf'), _sub(d, 'ld')
    if _num(d, 'task_ms') >= 1:
        items.append((_num(d, 'task_ms'), f"task {d.get('task')} {_num(d, 'task_ms'):.0f}ms"))
    if _num(d, 'steps_ms') >= 2 and _num(d, 'steps') >= 20:
        items.append((_num(d, 'steps_ms') * 0.6, f"{_num(d, 'steps')} task steps {_num(d, 'steps_ms'):.0f}ms"))
    if _num(d, 'ref'):
        items.append((_num(d, 'ref_ms'), f"{d['ref']} ref table{'s' if d['ref'] > 1 else ''} {_num(d, 'ref_ms'):.0f}ms"))
    if _num(d, 'arc'):
        items.append((_num(d, 'arc_ms'), f"{d['arc']} archives {_num(d, 'arc_kb') / 1024:.1f} MB {_num(d, 'arc_ms'):.0f}ms"))
    if _num(d, 'io'):
        items.append((_num(d, 'io_ms'), f"IO executor {d['io']} reads {_num(d, 'io_ms'):.0f}ms"
                      f" (longest call {_num(d, 'io_call_ms'):.0f}ms, {_num(d, 'io_held')} held)"))
    if _num(d, 'cs2_ms') >= 1:
        items.append((_num(d, 'cs2_ms'), f"cs2 {_num(d, 'cs2')} runs {_num(d, 'cs2_ops') // 1000}k ops {_num(d, 'cs2_ms'):.0f}ms"))
    if _num(idb, 'put_ms') >= 0.5:
        items.append((_num(idb, 'put_ms'), f"IDB put {_num(idb, 'put_ms'):.0f}ms ({_num(idb, 'w')} written)"))
    if _num(gl, 'up_kb') >= 8192 or _num(gl, 'buf') or _num(gl, 'tex'):
        items.append((_num(gl, 'up_kb') / 1024.0,
                      f"GL {_num(gl, 'up_kb') / 1024:.1f} MB up, {_num(gl, 'buf')} buf {_num(gl, 'tex')} tex new"))
    if _num(d, 'pk') >= 20:
        items.append((_num(d, 'pk') / 50.0, f"{d['pk']} packets"))
    if ld:
        n = sum(v for v in ld.values() if isinstance(v, (int, float)))
        top = sorted(ld.items(), key=lambda kv: -(kv[1] or 0))[:2]
        items.append((n / 100.0, f"{n} loads (" + ' '.join(f'{k} {v}' for k, v in top) + ')'))
    if _num(loaf, 'other') >= 5:
        items.append((_num(loaf, 'other'), f"browser other {_num(loaf, 'other')}ms"))
    if _num(loaf, 'layout') >= 5:
        items.append((_num(loaf, 'layout'), f"browser render {_num(loaf, 'layout')}ms"))
    if d.get('rb'):
        items.append((0.5, f"rebuild {d['rb']}"))
    if d.get('vis_ms') is not None:
        items.append((0.4, f"tab shown {d['vis_ms']}ms ago"))
    items.sort(key=lambda x: -x[0])
    return [t for _, t in items]


def long_frame_cause(d):
    """One cause per long frame, from the evidence its event carries.

    First where the time was: the client's own work (`app`) or after it
    (`out`: the browser's present and render, a collection, a promise that
    called into the module between frames -- whose decodes and puts are
    charged to this frame). Then the longest TIMED work that is at least 30%
    of that side wins: one task step (named by its task), a reference table
    decode, archive decompression, client scripts, the store's puts. Failing
    that, on the client's side: one task step that is half the work names its
    task; many
    task steps that are half of it name the kind of load most of them
    landed; a GPU upload of 8 MB or more; the render; the longest phase. On
    the page's side: the browser's render, or its other work (GC)."""
    app, out = _num(d, 'app'), _num(d, 'out')
    gl, idb, loaf, ph, ld = _sub(d, 'gl'), _sub(d, 'idb'), _sub(d, 'loaf'), _sub(d, 'ph'), _sub(d, 'ld')
    top = max(ph.items(), key=lambda kv: kv[1])[0] if ph else None
    if d.get('hidden'):
        return 'tab hidden'
    if d.get('vis_ms') is not None and out > app:
        return 'tab just shown'
    side = max(app, out)
    timed = [
        (_num(d, 'ref_ms'), 'ref table decode'),
        (_num(d, 'arc_ms'), 'archive decompress'),
        (_num(d, 'cs2_ms'), 'client scripts'),
        (_num(idb, 'put_ms'), 'IndexedDB writes'),
    ]
    ms, what = max(timed)
    where = '' if app >= out else ' (between frames)'
    # A single task step longer than all of them names its task: it may hold
    # some of them, and its name says more.
    # A step can run between frames too: the page's landed hook steps the
    # packet queue when a read lands (App_PumpAsync's pump passes).
    if _num(d, 'task_ms') > ms and _num(d, 'task_ms') >= 0.3 * side:
        return f"task {d.get('task')}" + where
    if ms >= 0.3 * side:
        return what + where
    if out > app:
        if _num(loaf, 'other') >= 0.3 * out:
            return 'browser: GC/other'
        if _num(loaf, 'layout') >= 0.3 * out:
            return 'browser: render'
        return 'outside the client (browser)'
    if _num(d, 'task_ms') >= 0.5 * app:
        return f"task {d.get('task')}"
    if _num(d, 'steps_ms') >= 0.5 * app:
        kind = max(ld.items(), key=lambda kv: kv[1])[0] if ld else 'mixed'
        return f'many task steps ({kind} loads)'
    if _num(gl, 'up_kb') >= 8192:
        return 'GPU upload'
    if top == 'draw':
        return 'render'
    if d.get('rb'):
        return f"world rebuild ({d['rb']})"
    return f'phase {top}' if top else 'unattributed'


def long_frames(s):
    return [ev for ev in s.timeline() if ev.get('k') == 'long_frame' and isinstance(ev.get('d'), dict)]


def print_long_frames(s):
    rows = long_frames(s)
    dropped = 0
    for ev in s.timeline():
        d = ev.get('d') if isinstance(ev.get('d'), dict) else {}
        if ev.get('k') in ('long_frame', 'long_frame_dropped'):
            dropped = max(dropped, _num(d, 'dropped'))
    if not rows:
        print('    (no long_frame events)')
        return
    print(f"    {'time':>7} {'iv':>6} {'app':>6} {'out':>6}  {'phases (top 2)':34} what (top 2)")
    causes = defaultdict(lambda: [0, 0.0])
    for ev in rows:
        d = ev['d']
        ph = d.get('ph') if isinstance(d.get('ph'), dict) else {}
        top = sorted(ph.items(), key=lambda kv: -kv[1])[:2]
        phases = ', '.join(f'{k} {v:.0f}' for k, v in top)
        what = '; '.join(long_frame_what(d)[:2])
        cause = long_frame_cause(d)
        causes[cause][0] += 1
        causes[cause][1] += max(0.0, _num(d, 'iv') - _num(d, 'thr'))
        print(f"    {ev.get('t', 0) / 1000:6.1f}s {_num(d, 'iv'):6.0f} {_num(d, 'app'):6.0f} {_num(d, 'out'):6.0f}"
              f"  {phases[:34]:34} {what}  [{cause}]")
    total = len(rows)
    print(f"    {total} long frames" + (f", {dropped} more not sent (rate/cap)" if dropped else '') + '; by cause:')
    for cause, (n, over) in sorted(causes.items(), key=lambda kv: -kv[1][0]):
        print(f"      {n:4d} {100.0 * n / total:5.1f}%  {over:7.0f} ms over  {cause}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('paths', nargs='*', default=['logs/telemetry'])
    ap.add_argument('--sid', help='print this session (a prefix will do) in full')
    ap.add_argument('--ua', help='only sessions whose user agent contains this')
    ap.add_argument('--incidents', action='store_true', help='timeline before each incident')
    ap.add_argument('--touch', action='store_true', help='one row per finger; lost taps marked')
    ap.add_argument('--reftables', action='store_true',
                    help='per reference table: read, decompress, parse and open times')
    ap.add_argument('--growth', action='store_true',
                    help='where memory grew: big blocks, renderer CPU pages, GL buffers, with stacks')
    ap.add_argument('--long-frames', action='store_true',
                    help='every long frame: interval, work, top phases, what it did; causes summed')
    ap.add_argument('--symbols', help="the build's torirs.js.symbols, to name a stack's #N frames")
    a = ap.parse_args()
    if a.symbols:
        SYMBOLS.update(load_symbols(a.symbols))

    sessions = build(load(a.paths))
    rows = sorted(sessions.values(), key=lambda s: s.boot_wall or s.last_wall or 0)
    if a.ua:
        rows = [s for s in rows if s.device and a.ua.lower() in short_ua(s.device).lower()]
    if a.sid:
        rows = [s for s in rows if s.sid.startswith(a.sid)]
        for s in rows:
            print(summary_line(s))
            print('    device', json.dumps(s.device))
            print('    args  ', json.dumps(s.args))
            print_timeline(s)
            if s.blocked or s.unclean:
                print_timeline(s, around=True, before=0)
        return
    for s in rows:
        print(summary_line(s))
        if a.touch:
            print_touch(s)
        if a.reftables:
            print_reftables(s)
        if a.growth:
            print_growth(s)
        if a.long_frames:
            print_long_frames(s)
        if a.incidents and (s.blocked or s.unclean or any(is_incident(ev) for ev in s.timeline())):
            print_timeline(s, around=True)


if __name__ == '__main__':
    main()
