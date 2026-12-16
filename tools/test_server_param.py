#!/usr/bin/env python3
"""`server_param=<name>,<value>` (docs/ORGANIZE.md, "The server's own params")
on test_organize's small world: the client pack never carries it (the client
groups are the same bytes with and without the line); a server-only param
stated `param` is refused at its file:line ("is server only: write
server_param"); a name stated as both `param` and `server_param` is refused,
naming the record. No content tree, no Jagex cache. (That the server holds a
server_param as a param is shown on the real worlds: the behaviour checker
compares their params, docs/ORGANIZE.md; the labelled revision's row check,
"Jagex's cache does not state it on this record", is shown there too.)"""

import argparse
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import test_organize as t  # noqa: E402  the fixture world and its helpers


def set_line(root, rel, after, line):
    path = os.path.join(root, rel)
    text = t.read(path)
    assert after in text, (rel, after)
    t.write(path, text.replace(after, after + line + "\n", 1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cachepack", required=True)
    args = ap.parse_args()
    cp = os.path.abspath(args.cachepack)
    work = tempfile.mkdtemp(prefix="server_param_")
    try:
        root = os.path.join(work, "content")
        t.tree(root)
        # A param of ours the server holds (each world's pack/<world>/param.pack:
        # a bare line is server-only) and its record, named by the param list.
        for world in (t.REV, "fxw"):
            t.write(os.path.join(root, "pack", world, "param.pack"), "// ours\nfx_price\n")
        t.write(os.path.join(root, "server/scripts", t.REV, "shop/configs/fx.param"),
                "[fx_price]\ntype=int\ndefault=0\nautodisable=yes\n")
        for world in (t.REV, "fxw"):
            t.write(os.path.join(root, "pack", world, "param.packsources"),
                    "server/scripts/%s/shop/configs/fx.param\n" % t.REV)
        src = os.path.join(work, "src")
        t.write(os.path.join(src, "meta.ini"), t.read(os.path.join(root, "meta.ini")))
        t.write(os.path.join(src, "configs", t.REV, "all.inv"), t.read(os.path.join(root, "configs", t.REV, "all.inv")))
        t.write(os.path.join(src, "pack", t.REV, "inv.pack"), t.read(os.path.join(root, "pack", t.REV, "inv.pack")))
        t.write_lists(src, t.REV, ("inv",))
        src_revconfig = os.path.join(src, "pack", t.REV, "pack_revconfig_%s.ini" % t.REV)
        t.write(src_revconfig, "[sources]\ncontent = ../..\nrev = %s\n\n[statements]\n" % t.REV)
        cache = os.path.join(work, "cache")
        t.run([cp, "pack", "--revconfig", src_revconfig, "--out", cache, "--types", "inv"],
              "pack the base cache")
        old = os.path.join(work, "old_export")
        t.run([cp, "unpack", "--cache", cache, "--rev", t.REV, "--src", old, "--types", "inv"],
              "state the base cache's groups")
        t.write(os.path.join(root, "pack", t.REV, "2_configs.groups"),
                t.read(os.path.join(old, "pack", t.REV, "2_configs.groups")))
        town = "configs/%s/all.inv" % t.REV
        before = t.pack(cp, root, "fxw", cache, os.path.join(work, "before"))

        set_line(root, town, "stock1=fx_bread,5,100\n", "server_param=fx_price,7")
        sp = t.pack(cp, root, "fxw", cache, os.path.join(work, "server_param"))
        t.check(sp["client"] == before["client"], "server_param: the client pack is the same bytes without it")

        # A server-only param (a bare name of param.pack) stated `param`:
        # refused, naming the record and its file:line.
        # (A record's `param=default` says it has no param: a real `param`
        # line takes its place, in the one block that states the record.)
        text = t.read(os.path.join(root, town)).replace("server_param=fx_price,7", "param=fx_price,7")
        text = text.replace("[fx_shop]\nsize=10\nparam=default\n", "[fx_shop]\nsize=10\n")
        t.write(os.path.join(root, town), text)
        out = t.pack(cp, root, "fxw", cache, os.path.join(work, "param"), want_rc=1,
                     what="a server-only param stated as param")
        t.check("[fx_shop]: " in out and "all.inv:" in out
                and "param `fx_price` is server only: write server_param" in out,
                "a server-only param stated `param`: refused at its file:line")

        text = t.read(os.path.join(root, town)).replace("param=fx_price,7", "server_param=fx_price,7")
        t.write(os.path.join(root, town), text)
        set_line(root, town, "server_param=fx_price,7\n", "param=fx_price,8")
        out = t.pack(cp, root, "fxw", cache, os.path.join(work, "both"), want_rc=1,
                     what="a name stated as param and as server_param")
        t.check("[fx_shop]: param `fx_price` is stated as `param` and as `server_param`" in out,
                "both kinds of one name: refused, naming the record")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("server_param tests: %s" % ("all checks passed" if not t.FAILS else "%d failed" % len(t.FAILS)))
    return 1 if t.FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
