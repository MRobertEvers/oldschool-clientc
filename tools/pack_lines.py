#!/usr/bin/env python3
"""A world's index pack lines, read and written in place.

Every file in pack/<world>/ is hand-kept source: nothing regenerates it. A
tool that makes a file a world packs (tools/worldmap_regen.py, a square's
world map geography; tools/gen_dbindex.py, a table's index) writes that
world's line itself, through set_file here: only the line's file("...")
field changes, every other byte of the pack file is kept as it is, and a
group with no line fails loudly (the line is the world's to write; this
never invents one).

A line is `<id> = <name> [hashcode(N) | hashname("...")] [file("<path>")]`
(rscache_packline.h), file() last; a comment follows `;` or ` //`.
"""

import os
import re

LINE = re.compile(r'^(\s*\d+\s*=\s*)([^\s=@";]+)')
FILE = re.compile(r'(\sfile\(")([^"\\]*)("\))')


def _content_end(line):
    """Where the line's content ends: before its comment and the space
    before it, and before the line ending."""
    end = len(line.rstrip("\r\n"))
    semi = line.find(";", 0, end)
    if semi >= 0:
        end = semi
    m = re.search(r"\s//", line[:end])
    if m:
        end = m.start()
    while end > 0 and line[end - 1] in " \t":
        end -= 1
    return end


def _lines(pack_path):
    with open(pack_path, encoding="utf-8", newline="") as f:
        return f.read().splitlines(True)


def read_files(pack_path):
    """{group name: (id, the file() value or None)} of an index pack."""
    out = {}
    for line in _lines(pack_path):
        m = LINE.match(line)
        if not m:
            continue
        end = _content_end(line)
        f = FILE.search(line, m.end(), end)
        out[m.group(2)] = (int(m.group(1).split("=")[0]), f.group(2) if f else None)
    return out


def set_files(pack_path, values):
    """Each group of `values` ({name: file value}) has its line's file()
    say that value. Writes the pack file only when a line changes (so an
    unchanged pack keeps its mtime); returns the names whose line changed.
    Raises KeyError naming the pack file when a group has no line."""
    lines = _lines(pack_path)
    seen = set()
    changed = []
    for i, line in enumerate(lines):
        m = LINE.match(line)
        if not m or m.group(2) not in values:
            continue
        name = m.group(2)
        value = values[name]
        if "\"" in value or "\\" in value:
            raise ValueError("file(\"%s\") for %s: a file value has no quote or backslash" % (value, name))
        seen.add(name)
        end = _content_end(line)
        f = FILE.search(line, m.end(), end)
        if f:
            if f.group(2) == value:
                continue
            line = line[:f.start(2)] + value + line[f.end(2):]
        else:
            line = line[:end] + ' file("%s")' % value + line[end:]
        lines[i] = line
        changed.append(name)
    missing = sorted(set(values) - seen)
    if missing:
        raise KeyError("%s has no line for %s: the group's line is the world's to write"
                       % (pack_path, ", ".join(missing)))
    if changed:
        tmp = pack_path + ".tmp"
        with open(tmp, "w", encoding="utf-8", newline="") as f:
            f.write("".join(lines))
        os.replace(tmp, pack_path)
    return changed


def set_file(pack_path, group_name, file_value):
    """The line of `group_name` in `pack_path` says file("<file_value>"):
    only that field changes. True when the line changed; KeyError when the
    group has no line."""
    return bool(set_files(pack_path, {group_name: file_value}))
