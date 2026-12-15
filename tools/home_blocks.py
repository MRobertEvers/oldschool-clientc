"""A revision's records where its lists say they live: read, and updated in place.

Every pack names its sources (`pack/<world>/<type>.packsources`), and after
`cachepack organize` a record is authored WHOLE in one home file
(docs/ORGANIZE.md): there is no export (`configs/<rev>/all.<type>`) and no
generated layer (`*.generated.<type>`) to read or to write any more. The tools
that read those, or wrote a whole generated file, use this instead:

    revision_text(content, world, type) -> str
        the listed files' text one after another (`server_param=` read as
        `param=`): for a reader that parsed the old `all.<type>` export itself.

    records(content, world, type)   -> {name: [(key, value), ...]}
        every record the world's list names, its lines merged in list order
        (a later file's statement of a key replaces an earlier one's, as the
        packer's merge does: a `param=<name>,...` line is that param's, a
        `val=<key>,...` line that key's; `key=default` markers are dropped as
        absent).
        Before organize the list names the export and the layers, after it
        the homes and the dump: the same records either way.

    sync(content, world, type, text, check, who)
        the data-driven generators' one write path (the owner's Q4: a
        generator becomes an in-place updater of a DECLARED KEY LIST). `text`
        is what the generator renders, `[name]` blocks of `key=value` lines;
        the keys a rendered block states are the keys it owns. Each record is
        found in the one listed file that holds it, and only the lines of
        those keys are compared (values as the packer reads them: a trailing
        `//` comment cut, blanks trimmed) and, unless `check`, replaced where
        the first of them stood. Every other line of the home block (its
        comments, the `key=default` lines organize states, keys the generator
        does not own) and every other record of the file stay as they are.
        Returns the number of problems (a stale record under --check, a
        record no listed file holds, or one two files hold).
"""

import io
import os
import re

KEY_LINE = re.compile(r"^([A-Za-z_][\w:]*)=(.*)$")
COMMENT = ("//", ";", "#")


def listed(content, world, kind):
    """The files pack/<world>/<kind>.packsources names (paths from the content root)."""
    path = os.path.join(content, "pack", world, kind + ".packsources")
    out = []
    with io.open(path, encoding="utf-8") as f:
        for line in f:
            s = line.strip()
            if s and not s.startswith(COMMENT):
                out.append(s)
    return out


_SERVER_PARAM = re.compile(r"^server_param=", re.M)


def revision_text(content, world, kind):
    """The text of every record file pack/<world>/<kind>.packsources names, one
    file after another in list order: what the gone `configs/<rev>/all.<kind>`
    export (plus the generated layers over it) held, read from the homes. For a
    revision (`osrs243`, `osrs1`) every record is in it once, whole. A
    `server_param=` line reads as `param=` (the record's param, whichever layer
    states it). No list, or a listed file missing, stops the caller: a reader
    of nothing must not report success."""
    parts = []
    for rel in listed(content, world, kind):
        with io.open(os.path.join(content, rel), encoding="utf-8", errors="replace") as f:
            text = f.read()
        parts.append(text if text.endswith("\n") or not text else text + "\n")
    if not parts:
        raise SystemExit("home_blocks: pack/%s/%s.packsources names no file" % (world, kind))
    return _SERVER_PARAM.sub("param=", "".join(parts))


def revision_stream(content, world, kind):
    """revision_text() as a file object: for a reader that iterated the old
    export's open file (`with open(.../all.<kind>) as f: for line in f`)."""
    return io.StringIO(revision_text(content, world, kind))


def packer_value(raw):
    """A value as the packer reads it (cp_value.c value_clean_plain): cut at `//`, trimmed."""
    return raw.split("//", 1)[0].strip()


def _is_marker(raw):
    return packer_value(raw) == "default"


def blocks(text):
    """[(name, [(key, raw value)])] of the `[name]` blocks of a record file's text."""
    out = []
    for line in text.splitlines():
        s = line.rstrip()
        if s.startswith("[") and s.endswith("]"):
            out.append((s[1:-1], []))
            continue
        m = KEY_LINE.match(s)
        if m and out:
            out[-1][1].append((m.group(1), m.group(2)))
    return out


def _line_id(key, value):
    """What a line states: its key, or for a param / an enum row the key and its name.
    `server_param=<name>,...` is the same param as `param=<name>,...` for the server
    (docs/ORGANIZE.md, "The server's own params"): one identity, so a record's
    params read alike whichever way they are stated."""
    if key in ("param", "server_param", "val") and "," in value:
        return ("param" if key == "server_param" else key, value.split(",", 1)[0])
    return (key,)


def records(content, world, kind):
    """{name: [(key, value)]}: every record the world's list names, merged in list order."""
    merged = {}
    for rel in listed(content, world, kind):
        with io.open(os.path.join(content, rel), encoding="utf-8", errors="replace") as f:
            for name, lines in blocks(f.read()):
                have = merged.setdefault(name, [])
                # The server's record: a `server_param` line is a param like any other.
                lines = [("param" if k == "server_param" else k, packer_value(v)) for k, v in lines
                         if not _is_marker(v)]
                stated = {_line_id(k, v) for k, v in lines}
                if stated:
                    have[:] = [(k, v) for k, v in have if _line_id(k, v) not in stated]
                have.extend(lines)
    return merged


def _homes(content, world, kind):
    """{record name: [files of the list that hold its block]}."""
    out = {}
    for rel in listed(content, world, kind):
        with io.open(os.path.join(content, rel), encoding="utf-8", errors="replace") as f:
            for line in f:
                s = line.rstrip()
                if s.startswith("[") and s.endswith("]"):
                    out.setdefault(s[1:-1], []).append(rel)
    return out


def sync(content, world, kind, text, check, who):
    """Compare (check) or update in place the rendered blocks' keys in their homes."""
    homes = _homes(content, world, kind)
    problems = 0
    changed = set()
    for name, want in blocks(text):
        where = homes.get(name, [])
        if len(where) != 1:
            print("%s: [%s] is in %d file(s) pack/%s/%s.packsources names%s" % (
                who, name, len(where), world, kind,
                "" if where else ": author the record in its home first"))
            problems += 1
            continue
        path = os.path.join(content, where[0])
        with io.open(path, encoding="utf-8", newline="") as f:
            raw = f.read()
        eol = "\r\n" if "\r\n" in raw else "\n"
        lines = raw.split(eol)
        start = next(i for i, l in enumerate(lines) if l.rstrip() == "[%s]" % name)
        end = next((i for i in range(start + 1, len(lines))
                    if lines[i].startswith("[") and lines[i].rstrip().endswith("]")), len(lines))
        keys = {k for k, _ in want}
        at = [i for i in range(start + 1, end)
              if KEY_LINE.match(lines[i].rstrip()) and KEY_LINE.match(lines[i].rstrip()).group(1) in keys]
        have = [(KEY_LINE.match(lines[i].rstrip()).group(1), packer_value(KEY_LINE.match(lines[i].rstrip()).group(2)))
                for i in at]
        if have == [(k, packer_value(v)) for k, v in want]:
            continue
        if check:
            print("%s: [%s] in %s is stale (its %s lines)" % (who, name, where[0], ", ".join(sorted(keys))))
            problems += 1
            continue
        first = at[0] if at else end
        while not at and first > start + 1 and not lines[first - 1].strip():
            first -= 1
        new = ["%s=%s" % (k, v) for k, v in want]
        kept = [l for i, l in enumerate(lines) if i not in set(at)]
        insert = first - sum(1 for i in at if i < first)
        kept[insert:insert] = new
        with io.open(path, "w", encoding="utf-8", newline="") as f:
            f.write(eol.join(kept))
        changed.add(where[0])
    for rel in sorted(changed):
        print("%s: updated %s" % (who, rel))
    return problems


def layer_writable(content, world, kind, path, who):
    """A one-shot generator's write of its `.generated.` layer: allowed while the
    world's list still names the layer (before `cachepack organize`); after it the
    layer's records are folded into their homes and the layer is gone, so the
    generator is retired as a writer (its reading code may still serve others):
    it stops here, saying so, instead of writing a file no list names."""
    rel = os.path.relpath(os.path.abspath(path), os.path.abspath(content)).replace(os.sep, "/")
    if rel in listed(content, world, kind):
        return
    raise SystemExit("%s: retired: %s is not in pack/%s/%s.packsources -- its records are authored whole in "
                     "their homes since `cachepack organize` (docs/ORGANIZE.md); edit the home blocks"
                     % (who, rel, world, kind))
