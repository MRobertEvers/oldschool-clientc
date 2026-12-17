#!/usr/bin/env python3
"""The organize tools' evidence on a small tree written here: a record's
`server_param=` line (a param only the server states) is read as its param,
exactly like `param=`: tools/organize_records.py parse_blocks keys it under
`param`, and tools/organize_unpack.py's graph gets the same edges (the record
uses the param, and the record its value names by the param's type).

    python3 tools/test_organize_evidence.py
"""

import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import organize_records as orec  # noqa: E402
import organize_unpack as ounp  # noqa: E402

FAILS = []


def check(cond, what):
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        FAILS.append(what)


def write(root, rel, text):
    p = os.path.join(root, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def main():
    work = tempfile.mkdtemp(prefix="organize_evidence_")
    try:
        obj, param = "scripts/town/rv/town.obj", "scripts/town/rv/town.param"
        write(work, obj,
              "[a_obj]\nname=A\nparam=next_obj,b_obj\n\n"
              "[c_obj]\nname=C\nserver_param=next_obj,d_obj\nserver_param=weight_kg,7\n\n"
              "[e_obj]\nname=E\nserver_param=weight_kg,0\n\n[b_obj]\nname=B\n\n[d_obj]\nname=D\n\n")
        write(work, param, "[next_obj]\ntype=obj\n\n[weight_kg]\ntype=int\ndefault=0\n\n")
        write(work, "pack/rv/obj.packsources", "// objs\n%s\n" % obj)
        write(work, "pack/rv/param.packsources", "// params\n%s\n" % param)
        write(work, "pack/rv/script.packsources", "// scripts\n")
        write(work, "pack/rv/spawn.packsources", "// spawns, in load order\n")

        blocks = {n: k for n, k, _ in orec.parse_blocks(os.path.join(work, obj))}
        check(blocks["a_obj"]["param"] == ["next_obj,b_obj"], "parse_blocks: a param= line is a param")
        check(blocks["c_obj"]["param"] == ["next_obj,d_obj", "weight_kg,7"],
              "parse_blocks: server_param= lines are params too, in order")
        check("server_param" not in blocks["c_obj"], "parse_blocks: no separate server_param key")

        tree = ounp.Tree(work, "rv")
        check(tree.home_folder("obj", "a_obj") == "town", "the tree: a record's home folder is its file's feature")
        g = ounp.Graph(tree)
        g.load_types()
        g.load_records()
        for user, used in (("a_obj", "b_obj"), ("c_obj", "d_obj")):
            check(("rec", "obj", user) in g.users.get(("rec", "obj", used), {}),
                  "graph: %s's param names %s (an obj by the param's type)" % (user, used))
            check(("rec", "obj", user) in g.users.get(("rec", "param", "next_obj"), {}),
                  "graph: %s uses the param next_obj" % user)
        check(("rec", "obj", "c_obj") in g.users.get(("rec", "param", "weight_kg"), {}),
              "graph: a server_param at a non-default value uses its param")
        check(("rec", "obj", "e_obj") not in g.users.get(("rec", "param", "weight_kg"), {}),
              "graph: a server_param at the param's declared default is no use of it (as for param=)")
        # A script user as a batch line shows it: its feature and file.
        check(ounp.short(("rs2", "scripts/quests/quest_x/rv/x.rs2"), g) == "rs2 quests/quest_x/x.rs2",
              "short: a script of the revision is <feature>/<file>")
        check(ounp.short(("rs2", "scripts/town/other/y.rs2"), g) == "rs2 scripts/town/other/y.rs2",
              "short: a script in another world's place is its whole path")
        check(ounp.short(("rec", "obj", "a_obj"), g) == "obj a_obj@town",
              "short: a record with its home folder")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("%d check(s) failed" % len(FAILS) if FAILS else "all checks passed")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
