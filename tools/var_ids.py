"""A var's id from its name, through the tree's tables.

A var's name carries no id (docs/PACK_REVCONFIG.md, "Names, not ids, on
disk"): `varp_<name>`, `varbit_<name>`, ours `varp_torirs_<name>`. A tool that
needs the number reads it here, from the tables the server reads:
`configs/osrs243/all.<kind>.compack`, and our names (the tree's
`pack/<rev>/<kind>.names`, and with `world` that world's own
`configs/<world>/<kind>.names`), whose ids are the build's (tools/name_ids.py:
a server-only var's id is computed, never stored).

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


def var_ids(content, world=None):
    """(kind, full name) -> id, kind "varp", "varbit" or "varc". `world`
    (torirs_extras, ...) adds that world's own names, numbered after the
    tree's as the world's build numbers them."""
    import sys
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import name_ids  # noqa: E402
    out = {}
    for kind in ("varp", "varbit", "varc"):
        _read(os.path.join(content, "configs", "osrs243", "all.%s.compack" % kind), kind, out)
    for kind in ("varp", "varbit", "varc"):
        table = None
        if world is not None:
            path = name_ids.world_table(content, world, kind)
            table = path if os.path.isfile(path) else None
        for name, ident, _pinned, _table in name_ids.name_ids(content, kind, world=table):
            out.setdefault((kind, name), ident)
    return out
