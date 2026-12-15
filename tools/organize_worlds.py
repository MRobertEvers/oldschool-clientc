#!/usr/bin/env python3
"""A world's own records made WHOLE: one block per record, in its world file.

    python3 tools/organize_worlds.py --content <tree> --world <world> [--check]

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

The client packs what the client block stated and nothing more ("The client
and server should never disagree. The server may have additional fields."): a
param only a server or generated layer stated is written `server_param=<name>,
<value>`, which the packer gives the server's record exactly as a `param` line
and never the client (docs/ORGANIZE.md, "The server's own params"); a param both
stated with the same value stays `param`. Where they disagree today (a param
with another value, a client field a server layer states otherwise, a record in
two client files or none) nothing is written: every disagreement is listed and
the tool exits 1, to be settled by hand (it does not pick).

Comments go with the record: the comment lines directly above a moved block
(its lead) and those inside it are written before the lines that layer adds.
Nothing is dropped silently: a deleted file's own header comment is printed.

`--check` writes nothing and exits 1 when a record is still split.
"""

import argparse
import configparser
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
    if key in ("param", "server_param", "val") and "," in value:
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


def server_params(content, world):
    """Our server-only params: the bare lines of the world's id table,
    pack/<world>/param.pack (an `id=name` line is pinned: a client cache holds
    it)."""
    out = set()
    with io.open(os.path.join(content, "pack", world, "param.pack"), encoding="utf-8") as f:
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


def param_name(line):
    """The param a real `param=<name>,<value>` line states, else None."""
    i = line_id(line)
    if i and i[0] == "param" and len(i) == 2 and not is_marker(line):
        return i[1]
    return None


def value_of(line):
    """A line's value as the packer reads it: cut at `//`, trimmed."""
    return KEY_LINE.match(line.rstrip()).group(2).split("//", 1)[0].strip()


def server_side(line, client_params):
    """A server layer's line as the whole block states it: a param the client
    block does not state is the server's own, `server_param` (docs/ORGANIZE.md,
    "The server's own params"); every other line as it is."""
    name = param_name(line)
    if name is None or name in client_params:
        return line
    return "server_param=" + line.split("=", 1)[1]


def listed_worlds(content):
    """meta.ini's `[worlds] list`: every world of the tree (nothing walks pack/)."""
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False)
    ini.read(os.path.join(content, "meta.ini"))
    return sorted(ini.get("worlds", "list", fallback="").split())


def organize_world(content, world, check):
    params = server_params(content, world)
    lists = {}
    for d in listed_worlds(content):
        for t in TYPES:
            p = os.path.join(content, "pack", d, "%s.packsources" % t)
            if os.path.isfile(p):
                lists[(d, t)] = read_list(p)
    own = ("configs/%s/" % world, "server/scripts/%s/" % world)
    keys_of = {t: server_keys(content, t) for t in TYPES}
    # Pass 1: what the client and the server state differently today. A whole
    # block cannot say both, and the tool does not pick: it stops, listing them.
    disagree = []
    plan = {}
    for t in TYPES:
        if (world, t) not in lists:
            continue
        rels = sorted((r for r in listed(lists[(world, t)]) if r.startswith(own)), key=lambda r: (rank(world, r), r))
        files = {r: RecordFile(content, r) for r in rels}
        where = {}
        for r in rels:
            for name in files[r].blocks():
                where.setdefault(name, []).append(r)
        todo = []
        for name, rs in sorted(where.items()):
            clients = [r for r in rs if rank(world, r) == 1]
            others = [r for r in rs if rank(world, r) != 1]
            if not others or (not clients and len(others) == 1):
                continue
            if len(clients) != 1:
                disagree.append("%s [%s]: %s -- %s" % (
                    t, name, ", ".join(rs), "no client block in configs/%s/" % world if not clients
                    else "in %d files of configs/%s/" % (len(clients), world)))
                continue
            c = files[clients[0]]
            _lead, h, end = c.blocks()[name]
            client_body = c.lines[h + 1:end]
            client_lines = {l.rstrip() for l in client_body}
            client_params = {param_name(l): value_of(l) for l in client_body if param_name(l)}
            for r in others:
                f = files[r]
                _l, fh, fend = f.blocks()[name]
                for l in f.lines[fh + 1:fend]:
                    pname = param_name(l)
                    if pname is not None:
                        if pname in client_params and client_params[pname] != value_of(l):
                            disagree.append("%s [%s]: param %s: the client states %s, %s states %s" % (
                                t, name, pname, client_params[pname].split(",", 1)[-1], r,
                                value_of(l).split(",", 1)[-1]))
                    elif reaches_client(l, keys_of[t], params) and l.rstrip() not in client_lines:
                        disagree.append("%s [%s]: %s states `%s`, a client field the client block does not "
                                        "state so" % (t, name, r, l.strip()))
            todo.append((name, clients[0], others, client_params))
        plan[t] = (rels, files, todo)
    if disagree:
        for d in disagree:
            print("organize_worlds: the client and the server disagree: %s" % d)
        print("organize_worlds: %s: %d disagreement(s): nothing written (state each once, then run again)"
              % (world, len(disagree)))
        return 1
    split = sum(len(todo) for _rels, _files, todo in plan.values())
    if check:
        for t, (_rels, _files, todo) in plan.items():
            for name, client, others, _cp in todo:
                print("organize_worlds: %s [%s] is split: %s" % (t, name, ", ".join([client] + others)))
        print("organize_worlds: %s: %d record(s) split" % (world, split))
        return 1 if split else 0
    # Pass 2: each record one block in its configs/<world>/ file.
    merged_count = 0
    deleted = []
    for t, (rels, files, todo) in plan.items():
        first_target = {}
        for name, client, others, client_params in todo:
            c = files[client]
            layers = []
            for r in others:
                f = files[r]
                first_target.setdefault(r, (c, name))
                lead, h, end = f.blocks()[name]
                layers.append([server_side(l, client_params) for l in f.lines[lead:h] + f.lines[h + 1:end]])
                del f.lines[lead:end]
                # No run of blank lines left where the block was.
                while lead < len(f.lines) and lead > 0 and not f.lines[lead].strip() and not f.lines[lead - 1].strip():
                    del f.lines[lead]
                f.dirty = True
            _lead, h, end = c.blocks()[name]
            body = merge(c.lines[h + 1:end], layers)
            # Every key stated: a client block with no param line had none
            # (the packer read it `param=default`); its params from the
            # server layers are server_param now, so the block says so.
            if any(line_id(l) and line_id(l)[0] == "server_param" for l in body) and \
                    not any(line_id(l) and line_id(l)[0] == "param" for l in body):
                at = next((i for i, l in enumerate(body) if line_id(l) and line_id(l)[0] == "server_param"))
                body[at:at] = ["param=default"]
            c.lines[h + 1:end] = body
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
    print("organize_worlds: %s: %d record(s) made whole, %d file(s) deleted" % (world, merged_count, len(deleted)))
    return 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--content", required=True)
    ap.add_argument("--world", required=True)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)
    return organize_world(args.content, args.world, args.check)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
