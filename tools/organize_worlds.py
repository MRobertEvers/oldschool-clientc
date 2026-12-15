#!/usr/bin/env python3
"""A world's own records made WHOLE: one block per record, in its world file.

    python3 tools/organize_worlds.py --content <tree> --world <world> [--same-client] [--check]

`cachepack organize` writes a revision's records whole into their homes
(docs/ORGANIZE.md) and leaves a world's own files alone. A world's record of
its own was written in up to three layers, which the packer merged by rank
(cp_merge_rank_for):

    configs/<world>/<x>.<type>                          rank 1, its client keys
    server/scripts/<world>/.../server_fields.generated.<type>  rank 2
    server/scripts/<world>/.../<x>.<type>               rank 3, its server fields

This writes each such record ONE block, in its `configs/<world>/` file (the
folder of the world's client tables: the pure client takes a world's records
from there, cp_pack.c), holding exactly what the packer merged from those
layers: the client block's lines in their order, each later layer's statement
of a line put in the place of the one it replaces (a `param=<name>,...` line is
that param's, a `val=<key>,...` line that key's) or added after, a later
`key=default` (absent) never replacing a value. The server and generated
layers lose the record; a file left with no record is deleted and its line
taken out of every list that names it (`pack/*/<type>.packsources`). The
packer projects a world's whole block to its client keys for the client cache
(the register's server fields and the server-only params are left out).

A server layer may state more of what a client can hold than the client block
does (an npc's cache bonuses, `attackrate`). The client and server never
disagree (the owner's rule), so a world's OWN record is made whole and its
client gains those lines (each is printed); a world's copy of a revision
record (the revision's id table, configs/<rev>/all.<type>.compack, names it)
stays split: its client is Jagex's. `--same-client` leaves every such record
split (the apply's proof, docs/ORGANIZE.md step 5b: clients byte-identical),
with its generated layer folded under its authored server block so that no
generated file is left.

Comments go with the record: the comment lines directly above a moved block
(its lead) and those inside it are written before the lines that layer adds.
Nothing is dropped silently: a deleted file's own header comment is printed.

A record of the world's own that is in two `configs/<world>/` files, or in a
server layer with no client block, is reported and left as it is. `--check`
writes nothing and exits 1 when a record is still split.
"""

import argparse
import io
import os
import re
import sys

HEADER = re.compile(r"^\[([^\]]+)\]\s*$")
KEY_LINE = re.compile(r"^([A-Za-z_][\w:]*)=(.*)$")
COMMENT = ("//", ";", "#")
TYPES = ("underlay", "overlay", "idk", "inv", "loc", "enum", "npc", "obj", "param", "seq", "spotanim", "varbit",
         "varp", "varc", "hitsplat", "healthbar", "struct", "mapelement", "dbrow", "dbtable")


def read_list(path):
    with io.open(path, encoding="utf-8", newline="") as f:
        return f.read()


def listed(text):
    return [s.strip() for s in text.splitlines() if s.strip() and not s.strip().startswith(COMMENT)]


def is_comment(line):
    return line.strip().startswith(COMMENT)


def line_id(line):
    m = KEY_LINE.match(line.rstrip())
    if not m:
        return None
    key, value = m.group(1), m.group(2)
    if key in ("param", "val") and "," in value:
        return (key, value.split(",", 1)[0].strip())
    return (key,)


def is_marker(line):
    m = KEY_LINE.match(line.rstrip())
    return bool(m) and m.group(2).split("//", 1)[0].strip() == "default"


class RecordFile:
    """A record file's lines and where each block is: [header, end) with its
    lead (the comment lines directly above the header)."""

    def __init__(self, content, rel):
        self.rel = rel
        self.path = os.path.join(content, rel)
        with io.open(self.path, encoding="utf-8", newline="") as f:
            raw = f.read()
        self.eol = "\r\n" if "\r\n" in raw else "\n"
        self.lines = raw.split(self.eol)
        self.trailing_eol = raw.endswith(self.eol)
        if self.trailing_eol:
            self.lines.pop()
        self.dirty = False

    def blocks(self):
        """{name: (lead start, header, end)}; end excludes the next block's lead and blanks."""
        heads = [i for i, l in enumerate(self.lines) if HEADER.match(l)]
        out = {}
        for n, h in enumerate(heads):
            lead = h
            while lead > 0 and is_comment(self.lines[lead - 1]):
                lead -= 1
            nxt = heads[n + 1] if n + 1 < len(heads) else len(self.lines)
            end = nxt
            # The next block's lead (the comments directly above its header)
            # and the blank lines before it are not this block's.
            if nxt < len(self.lines):
                while end > h + 1 and is_comment(self.lines[end - 1]):
                    end -= 1
            while end > h + 1 and not self.lines[end - 1].strip():
                end -= 1
            name = HEADER.match(self.lines[h]).group(1)
            out.setdefault(name, (lead, h, end))
        return out

    def write(self):
        text = self.eol.join(self.lines) + (self.eol if self.trailing_eol else "")
        with io.open(self.path, "w", encoding="utf-8", newline="") as f:
            f.write(text)


def server_keys(content, kind):
    """The register's fields that do not reach the client as themselves
    (fields/<type>.ini: `client` other than `native`; the default is `drop`)."""
    path = os.path.join(content, "fields", "%s.ini" % kind)
    out = set()
    if not os.path.isfile(path):
        return out
    field = None
    client = "drop"
    with io.open(path, encoding="utf-8") as f:
        for line in list(f) + ["[end]"]:
            s = line.split(";", 1)[0].strip()
            m = re.match(r"^\[%s\.([\w]+)\]$" % kind, s)
            if s.startswith("["):
                if field and client != "native":
                    out.add(field)
                field, client = (m.group(1), "drop") if m else (None, "drop")
                continue
            m = re.match(r"^client\s*=\s*(\S+)", s)
            if m and field:
                client = m.group(1)
    return out


def server_params(content, rev):
    """Our server-only params: the bare lines of pack/<rev>/param.names (an
    `id=name` line is pinned: a client cache holds it)."""
    out = set()
    with io.open(os.path.join(content, "pack", rev, "param.names"), encoding="utf-8") as f:
        for line in f:
            s = line.split("//", 1)[0].strip()
            if s and "=" not in s:
                out.add(s)
    return out


def reaches_client(line, kind_server_keys, params):
    """Whether a world record's line reaches its pure client as written
    (cp_pack.c client_view_build, CP_VIEW_AS_WRITTEN): a param a client can
    hold, or a key the register does not route to the server."""
    m = KEY_LINE.match(line.rstrip())
    if not m or is_marker(line):
        return False
    key, value = m.group(1), m.group(2)
    if key == "param":
        return value.split(",", 1)[0].strip() not in params
    return key not in kind_server_keys and key.rstrip("0123456789") not in kind_server_keys


def rank(world, rel):
    if rel.startswith("configs/%s/" % world):
        return 1
    return 2 if ".generated." in os.path.basename(rel) else 3


def merge(client_body, layers):
    """The client block's body with each layer's lines merged over it, in order."""
    merged = list(client_body)
    while merged and not merged[-1].strip():
        merged.pop()
    for lines in layers:
        pending = []
        for line in lines:
            ident = line_id(line)
            if ident is None:
                if line.strip():
                    pending.append(line)
                continue
            at = next((i for i, l in enumerate(merged) if line_id(l) == ident), None)
            if is_marker(line) and at is not None:
                continue
            if at is not None and not is_marker(merged[at]) and line.rstrip() == merged[at].rstrip():
                merged[at:at] = pending
                pending = []
                continue
            if at is not None:
                merged[at:at + 1] = pending + [line]
            else:
                merged.extend(pending + [line])
            pending = []
        merged.extend(pending)
    # `param=default` / `val=default` say the record has none: once a layer
    # states a real `param=<name>,...` line the marker is not true any more
    # (the packer refuses a marker beside real lines of its key).
    for key in ("param", "val"):
        if any(line_id(l) and line_id(l)[0] == key and len(line_id(l)) == 2 for l in merged):
            merged = [l for l in merged if not (line_id(l) == (key,) and is_marker(l))]
    return merged


_REVISION_NAMES = {}


def revision_names(content, rev, kind):
    """The revision's cache records of `kind` (configs/<rev>/all.<kind>.compack, `id=name`)."""
    if (rev, kind) not in _REVISION_NAMES:
        names = set()
        path = os.path.join(content, "configs", rev, "all.%s.compack" % kind)
        if os.path.isfile(path):
            with io.open(path, encoding="utf-8", errors="replace") as f:
                for line in f:
                    s = line.split("//", 1)[0].strip()
                    if "=" in s:
                        names.add(s.split("=", 1)[1].strip())
        _REVISION_NAMES[(rev, kind)] = names
    return _REVISION_NAMES[(rev, kind)]


def organize_world(content, world, check, rev, same_client=False):
    params = server_params(content, rev)
    lists = {}
    for d in sorted(os.listdir(os.path.join(content, "pack"))):
        for t in TYPES:
            p = os.path.join(content, "pack", d, "%s.packsources" % t)
            if os.path.isfile(p):
                lists[(d, t)] = read_list(p)
    own = ("configs/%s/" % world, "server/scripts/%s/" % world)
    keys_of = {t: server_keys(content, t) for t in TYPES}
    kept_split = []
    client_gains = []
    folded = 0
    split = merged_count = 0
    deleted = []
    for t in TYPES:
        if (world, t) not in lists:
            continue
        rels = sorted((r for r in listed(lists[(world, t)]) if r.startswith(own)), key=lambda r: (rank(world, r), r))
        files = {r: RecordFile(content, r) for r in rels}
        first_target = {}
        where = {}
        for r in rels:
            for name in files[r].blocks():
                where.setdefault(name, []).append(r)
        for name, rs in sorted(where.items()):
            clients = [r for r in rs if rank(world, r) == 1]
            others = [r for r in rs if rank(world, r) != 1]
            if not others or (not clients and len(others) == 1):
                continue
            if len(clients) != 1:
                print("organize_worlds: %s [%s]: %s -- %s; left as it is" % (
                    t, name, ", ".join(rs), "no client block in configs/%s/" % world if not clients
                    else "in %d files of configs/%s/" % (len(clients), world)))
                split += 1
                continue
            # What reaches the client whole that the client block does not
            # state, as it states it: a server layer stating more of what a
            # client can hold (an npc's cache bonuses, `attackrate`). The
            # client and server never disagree (the owner's rule), so a world's
            # OWN record is made whole and its client gains them; a world's
            # copy of a revision record stays split (its client is Jagex's:
            # whole would contradict the cache), and so does every such record
            # under --same-client (the apply's proof: clients byte-identical).
            c = files[clients[0]]
            lead, h, end = c.blocks()[name]
            client_lines = {l.rstrip() for l in c.lines[h + 1:end]}
            leaks = []
            for r in others:
                f = files[r]
                _lead, fh, fend = f.blocks()[name]
                for l in f.lines[fh + 1:fend]:
                    if reaches_client(l, keys_of[t], params) and l.rstrip() not in client_lines:
                        leaks.append(l.strip())
            if leaks and not same_client and name not in revision_names(content, rev, t):
                client_gains.append((t, name, leaks))
                leaks = []
            if leaks:
                kept_split.append((t, name, leaks))
                # Its generated layer (rank 2) is folded into its authored
                # server block (rank 3), which the packer merged over it: the
                # same server record, and no generated file is left to read.
                gens = [r for r in others if rank(world, r) == 2]
                authored = [r for r in others if rank(world, r) == 3]
                if gens and not authored and not check:
                    # No authored server block: the generated one moves into
                    # the first authored file beside it, as it is.
                    folder = os.path.dirname(gens[0]) + "/"
                    beside = [r for r in rels if rank(world, r) == 3 and r.startswith(folder)
                              and "/" not in r[len(folder):]]
                    if len(gens) != 1 or not beside:
                        print("organize_worlds: %s [%s]: a generated layer and no authored server file beside it; "
                              "left as it is" % (t, name))
                        continue
                    g = files[gens[0]]
                    a = files[beside[0]]
                    glead, gh, gend = g.blocks()[name]
                    moved = g.lines[glead:gend]
                    del g.lines[glead:gend]
                    g.dirty = True
                    first_target.setdefault(gens[0], (a, name))
                    while a.lines and not a.lines[-1].strip():
                        a.lines.pop()
                    a.lines.extend([""] + moved)
                    a.dirty = True
                    folded += 1
                elif gens and not check:
                    a = files[authored[0]]
                    _alead, ah, aend = a.blocks()[name]
                    layers = []
                    for r in gens:
                        g = files[r]
                        first_target.setdefault(r, (a, name))
                        glead, gh, gend = g.blocks()[name]
                        layers.append(g.lines[glead:gh] + g.lines[gh + 1:gend])
                        del g.lines[glead:gend]
                        g.dirty = True
                    # Rank 3 over rank 2: the generated lines first, the
                    # authored block's over them.
                    body = merge([], layers)
                    body = merge(body, [a.lines[ah + 1:aend]])
                    a.lines[ah + 1:aend] = body
                    a.dirty = True
                    folded += 1
                continue
            split += 1
            if check:
                print("organize_worlds: %s [%s] is split: %s" % (t, name, ", ".join(rs)))
                continue
            layers = []
            for r in others:
                f = files[r]
                first_target.setdefault(r, (c, name))
                lead, h, end = f.blocks()[name]
                layers.append(f.lines[lead:h] + f.lines[h + 1:end])
                del f.lines[lead:end]
                # No run of blank lines left where the block was.
                while lead < len(f.lines) and lead > 0 and not f.lines[lead].strip() and not f.lines[lead - 1].strip():
                    del f.lines[lead]
                f.dirty = True
            c = files[clients[0]]
            lead, h, end = c.blocks()[name]
            c.lines[h + 1:end] = merge(c.lines[h + 1:end], layers)
            c.dirty = True
            merged_count += 1
        # A file left with no record goes; what else it held (its header
        # comment) is kept above the first record that left it.
        for r, f in files.items():
            if not f.dirty or any(HEADER.match(l) for l in f.lines):
                continue
            kept = [l for l in f.lines if l.strip()]
            if kept and r in first_target:
                target, name = first_target[r]
                lead, _h, _e = target.blocks()[name]
                target.lines[lead:lead] = ["// From %s (deleted: its records are whole here):" % r] + kept
                target.dirty = True
            elif kept:
                for l in kept:
                    print("organize_worlds: %s: deleted with its file: %s" % (r, l))
            f.lines = []
        for r, f in files.items():
            if not f.dirty:
                continue
            if f.lines:
                f.write()
                continue
            os.remove(f.path)
            deleted.append((t, r))
    for t, r in deleted:
        for (d, lt), text in lists.items():
            if lt != t or r not in listed(text):
                continue
            eol = "\r\n" if "\r\n" in text else "\n"
            lines = [l for l in text.split(eol) if l.strip() != r]
            text = eol.join(lines)
            lists[(d, lt)] = text
            with io.open(os.path.join(content, "pack", d, "%s.packsources" % lt), "w", encoding="utf-8",
                         newline="") as f:
                f.write(text)
            print("organize_worlds: pack/%s/%s.packsources: %s taken out (deleted)" % (d, lt, r))
    for t, name, leaks in kept_split:
        print("organize_worlds: %s [%s] stays split: its server layers state what a client can hold and its "
              "client body does not%s: %s" % (t, name, "" if same_client else
                                               " (a world's copy of a revision record: its client is Jagex's)",
                                               "; ".join(leaks)))
    for t, name, gains in client_gains:
        print("organize_worlds: %s [%s] whole: its client gains %s" % (t, name, "; ".join(gains)))
    print("organize_worlds: %s: %d record(s) %s, %d file(s) deleted, %d left split (above), %d generated "
          "layer(s) folded into their server block" % (
        world, merged_count if not check else split, "made whole" if not check else "split", len(deleted),
        len(kept_split), folded))
    return 1 if check and split else 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--content", required=True)
    ap.add_argument("--world", required=True)
    ap.add_argument("--rev", default="osrs243", help="the world's revision (its param.names)")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--same-client", action="store_true",
                    help="leave split every record whose client would change (the apply's proof)")
    args = ap.parse_args(argv)
    return organize_world(args.content, args.world, args.check, args.rev, args.same_client)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
