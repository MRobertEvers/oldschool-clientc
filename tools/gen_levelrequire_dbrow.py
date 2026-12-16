#!/usr/bin/env python3
"""Turn `levelrequire<N>=<stat>,<level>` into a script-readable dbtable.

The equipment level requirement is data — 857 objs, 1,254 (stat, level) pairs —
and it has been data since the Kronos import (docs/LOSTCITY_PORT_TRIAGE.md
§10.1). What it was *not* was readable from a script: `oc_param` maps one id to
one scalar and this is a repeating pair, `fields/obj.ini`'s `[obj.levelrequire]`
says so in the file, and there is no `oc_levelrequire` in the reference's
`engine.rs2` to invent. So the gate stayed in C
(`ToriRSServer_EquipmentMayWear`) and `[opheld2,_]` could not be bound without
silently dropping it.

A dbtable is the third option that comment does not consider, and it is the
reference's own mechanism for repeating tabular content data
(`combat.dbtable`'s `column=damagestyle,int,LIST`).

------------------------------------------------------------------
The shape, and why it is keyed by the requirement and not by the obj
------------------------------------------------------------------

The obvious table is one row per obj with a LIST of (stat, level) tuples: 857
rows, 857 names in `pack/osrs243/dbrow.pack`. The one this emits is the
transpose — one row per **distinct (stat, level) pair**, holding the LIST of
objs that require it:

    [levelrequire_attack_60]
    table=levelrequire_table
    data=stat,attack
    data=level,60
    data=obj,3a_axe
    ...

That is **125 rows** rather than 857, because the requirements repeat hard: 111
objs want Defence 40 and 67 want Defence 70. And the read is one `db_find` with
no arithmetic, because `db_find` on a LIST column means *contains*
(`torirs_server_ops_db.c`, `SS_OP_DB_FIND`) — so "which requirements does this obj
have" is literally "which rows contain it", and `db_findnext` walks them:

    db_find(levelrequire_table:obj, $obj);
    def_dbrow $row = db_findnext;
    while ($row ! null) { ... $row = db_findnext; }

The obj-keyed shape would need the script to walk a tuple list and index two
parallel columns by hand. This one needs neither.

------------------------------------------------------------------
Row order is load-bearing, and it is (stat id, level)
------------------------------------------------------------------

`db_find` returns matches in **load order**, and a player short in two skills is
told about exactly one of them — the first. The C this replaces named the first
requirement in the `.obj` file's own line order. Rows are therefore emitted
sorted by (stat id, level), which reproduces that order for 855 of the 857 objs,
because the `.obj` files list their requirements in stat-id order.

The two that differ are `toxic_tots_charged` and `toxic_tots_uncharged` in
`equipment_disputed.obj`, which say magic-then-attack at the same level 75; a
player short in both is now told about Attack rather than Magic. Both are noted
in that file as unreachable in this world. Stated here rather than fixed by
carrying a per-obj order, which the transpose cannot hold.

------------------------------------------------------------------
Two files hold this now, and the cross-check is not in this tool
------------------------------------------------------------------

The `.obj` params stay the authored home: `equipment.obj` is written by
`tools/kronos_item_import.py` and a human edits `equipment_disputed.obj` and
`equipment_lostcity.obj` by hand, one line per fact, next to the item. This file
is the generated *index* of them, the way `pack/osrs243/obj.pack` is a
generated index, and it says so in its own header.

`--check` exits non-zero when the emitted text would differ, for a build gate.
But the check that matters is not textual: `ToriRSServer --selftest` walks every
`ToriRSServerObjRequire` the `.obj` loader built and asserts the dbtable agrees, pair
for pair, in both directions — because that is the one place both forms are
loaded at once, and a drift that a regeneration would fix silently is exactly
what a diff of generated output cannot catch.

    tools/gen_levelrequire_dbrow.py --tree OSRS-Content/osrs-content [--check]

A new row's name is appended to `pack/<rev>/dbrow.pack` as a bare (server-only)
line, so the build gives it an id (tools/name_ids.py); `--check` also fails
when a row is not listed there.
"""

import argparse
import os
import re
import sys

import config_text
import name_ids
import world_lists

# Every file below is found by its world's lists (tools/world_lists.py), by a
# spec: the file name after any of its folders.
WORLD = 'osrs243'
SOURCES = ('skill_combat/equipment.obj', 'skill_combat/equipment_disputed.obj',
           'skill_combat/equipment_lostcity.obj')
OUT = 'skill_combat/levelrequire.dbrow'
TABLE_NAME = 'levelrequire_table'

# Another world's equipment cannot be authored in the three files above,
# because osrs243 has no symbol for the objs they would name. Each entry below
# is its own render: that world's `.obj` in, a `.dbrow` of that world out, and
# a row-name prefix so the two never collide. Same table either way --
# `db_find(levelrequire_table:obj, $obj)` walks rows, so the gate does not care
# which file a row arrived in, and the world's rows are simply absent from a
# build without that world.
WORLD_OUTPUTS = (
    {
        'world': 'torirs_extras',
        'sources': ('rs2012.obj',),
        'out': 'rs2012_levelrequire.dbrow',
        'prefix': 'levelrequire_rs2012',
    },
)

def generated_header(sources):
    return (
        '// GENERATED by tools/gen_levelrequire_dbrow.py — do not hand-edit.\n'
        '//\n'
        '// The authored home of these facts is `levelrequire<N>=<stat>,<level>`\n'
        '// in %s. Edit\n'
        '// those and regenerate; a hand edit here is lost on the next run and the\n'
        '// selftest ("the level requirement gate is content\'s") turns red because\n'
        '// the two forms stop agreeing.\n'
        '//\n' % ' / '.join(os.path.basename(s) for s in sources))


def stat_ids(tree):
    ids = {}
    with open(os.path.join(name_ids.tree_pack(tree), 'stat.pack'), encoding='utf-8') as handle:
        for line in handle:
            line = re.sub(r'//.*$', '', line).strip()
            if '=' in line:
                number, name = line.split('=', 1)
                ids[name.strip()] = int(number)
    return ids


def read_requirements(tree, world=WORLD, sources=SOURCES):
    """{obj name: [(stat, level), ...]} in file order."""
    out = {}
    for source in sources:
        path = world_lists.path(tree, world, source)
        current = None
        with open(path, encoding='utf-8') as handle:
            for line in config_text.filter_lines(handle):
                line = re.sub(r'//.*$', '', line).strip()
                if line.startswith('[') and line.endswith(']'):
                    current = line[1:-1]
                elif re.match(r'levelrequire[0-9]+=', line):
                    stat, level = line.split('=', 1)[1].split(',')
                    out.setdefault(current, []).append((stat, int(level)))
    return out


def render(tree, world=WORLD, sources=SOURCES, prefix='levelrequire'):
    ids = stat_ids(tree)
    requirements = read_requirements(tree, world, sources)

    rows = {}
    for obj, pairs in requirements.items():
        for pair in pairs:
            rows.setdefault(pair, []).append(obj)

    lines = [generated_header(sources)]
    lines.append('// %d objs, %d (stat, level) pairs, %d distinct requirements.\n\n'
                 % (len(requirements), sum(len(v) for v in requirements.values()), len(rows)))
    for (stat, level) in sorted(rows, key=lambda p: (ids[p[0]], p[1])):
        lines.append('[%s_%s_%d]\n' % (prefix, stat, level))
        lines.append('table=%s\n' % TABLE_NAME)
        lines.append('data=stat,%s\n' % stat)
        lines.append('data=level,%d\n' % level)
        for obj in sorted(rows[(stat, level)]):
            lines.append('data=obj,%s\n' % obj)
        lines.append('\n')
    return ''.join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--tree', required=True)
    ap.add_argument('--check', action='store_true',
                    help='exit non-zero if the file is not what would be written')
    args = ap.parse_args()

    outputs = [(world_lists.path(args.tree, WORLD, OUT), render(args.tree))]
    for other in WORLD_OUTPUTS:
        outputs.append((world_lists.path(args.tree, other['world'], other['out']),
                        render(args.tree, other['world'], other['sources'],
                               other['prefix'])))

    stale = 0
    outputs = [(path, config_text.completed(path, text, args.tree)) for path, text in outputs]
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import name_ids  # noqa: E402
    rows = [m.group(1) for _path, text in outputs
            for m in re.finditer(r'^\[([^\]]+)\]', text, re.M)]
    known = name_ids.cache_names(args.tree, 'dbrow') | set(name_ids.id_map(args.tree, 'dbrow'))
    unnamed = [r for r in rows if r not in known]
    if args.check and unnamed:
        sys.stderr.write('pack/<rev>/dbrow.pack lacks %d row(s); re-run without --check\n' % len(unnamed))
        stale = 1
    for path, text in outputs:
        if args.check:
            have = open(path, encoding='utf-8').read() if os.path.exists(path) else None
            if have != text:
                sys.stderr.write('%s is stale; re-run without --check\n' % path)
                stale = 1
            continue
        with open(path, 'w', encoding='utf-8') as handle:
            handle.write(text)
        sys.stderr.write('%s: %d rows\n' % (path, text.count('\ntable=')))
    if args.check:
        return stale
    added = name_ids.ensure_named(args.tree, 'dbrow', rows)
    if added:
        sys.stderr.write('pack/<rev>/dbrow.pack: %d name(s) added\n' % len(added))
    return 0


if __name__ == '__main__':
    sys.exit(main())
