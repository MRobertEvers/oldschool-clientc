"""A var's id from its name, through the tree's tables.

A var's name carries no id (docs/PACK_REVCONFIG.md, "Names, not ids, on
disk"): `varp_<name>`, `varbit_<name>`, ours `varp_torirs_<name>`. A tool that
needs the number reads it here, from the tables the server reads:
`configs/all.<kind>.compack`, `pack/<kind>.alloc`, and each lane's own.

    from var_ids import var_ids
    ids = var_ids(content)          # {("varp", "varp_qp"): 101, ...}
    names = {v: k[1] for k, v in ids.items() if k[0] == "varbit"}
"""
import os
import re

_LINE = re.compile(r"^(\d+)=(\S+)")


def _read(path, kind, out):
    if not os.path.exists(path):
        return
    for line in open(path, encoding="utf-8", errors="replace"):
        m = _LINE.match(line)
        if m:
            out.setdefault((kind, m.group(2)), int(m.group(1)))


def var_ids(content, lanes=True):
    """(kind, full name) -> id, kind "varp", "varbit" or "varc"."""
    out = {}
    roots = [content]
    ported = os.path.join(content, "ported")
    if lanes and os.path.isdir(ported):
        roots += [os.path.join(ported, d) for d in sorted(os.listdir(ported))]
    for root in roots:
        for kind in ("varp", "varbit", "varc"):
            _read(os.path.join(root, "configs", "all.%s.compack" % kind), kind, out)
            _read(os.path.join(root, "pack", "%s.alloc" % kind), kind, out)
    return out
