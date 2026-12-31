#!/usr/bin/env python3
"""Rename rsbuffer's byte readers/writers to names that say the bytes.

The rscache buffer API (3rd/rscache/src/rsbuffer.h) used the deob client's
names: `g2`, `g1b`, `gusmart`, `gshortsmart`, `gcstring`, `RSCache_BufferReadUsmart`
... none of which says what is on the wire. 3rd/rsprot/src/rsprot_buf.h names
the same encodings by their bytes ("The names say the bytes"): `g2_12` is
big-endian, `g1s` signed, `gsmart1or2s` the signed 1-or-2-byte smart. This
script moves rscache onto rsprot's names.

It is a SCRIPT rather than a one-off edit because other branches keep writing
rscache code with the old names. Run it again on any merged tree:

    python3 3rd/rscache/tools/rename_buffer_names.py           # rewrite
    python3 3rd/rscache/tools/rename_buffer_names.py --check   # exit 1 if anything is left
    python3 3rd/rscache/tools/rename_buffer_names.py --root DIR

It is idempotent (a second run changes nothing) and deterministic (files are
visited in sorted order, every rule is a pure function of the text).

What it rewrites, and where
---------------------------
* The long names (`RSCache_BufferReadUsmart` ...) are unique to rscache, so they
  are renamed everywhere in scope: code, comments, strings (log messages name
  the function), markdown, Python.
* The short macros (`g2`, `p4`, `pf` ...) are also ordinary identifiers and
  OTHER libraries' functions (src/game/rs_clan.c has its own static `g1`..`g8`,
  src/net/rev/test/midi_packet_test.c its own `p1`/`p2`). So a short name is
  renamed only in a file that actually SEES rsbuffer.h, worked out from the
  include graph (unity files that #include .c files included): from the line at
  which rsbuffer.h becomes visible in some translation unit, in call position
  (`name(` at an identifier boundary, whitespace allowed before the paren, not
  after `.` or `->`). In a file that sees the macro, every such token IS a macro
  invocation -- the C preprocessor gives no other reading -- so this is exact,
  not a guess. In comments of those files, a short name is renamed in call
  position or when it is the whole of a `backtick span`; the distinctive ones
  (`gusmart`, `g1b`, `p2_le` ...) also as a bare word. The reference client's
  Packet has methods called g1b/g2/p4 too, so those shared names stay in a
  comment that quotes the reference (Client-TS, client.java, RSProt, AltN) and
  in every comment outside 3rd/rscache (see comment_keeps). Strings keep short
  names, except the test labels listed in EXCEPTIONS.
* EXCEPTIONS (below) are exact-text edits for the cases no rule covers: the
  pjstr split in rsbuffer.h/.c, the one non-constant pjstr terminator
  (dat2_config_loc.c), and pkt_player_appearance.c's own `g1s` macro, which
  would collide with rsbuffer's new one.
* Markdown under 3rd/rscache: a `backtick span` that consists only of old short
  names is rewritten; a span that quotes code (`ambient = g1b()`, the reference
  client) is left alone.
* Under 3rd/rscache/src/forms, the row macros take a reader/writer as a BARE
  argument (`LOC_SCALAR_PART(LOC_X, x, g2, p2, ...)` expands to `g2(buf)`), so
  there the old short name is not in call position. FORM_MACRO_ARGS lists, per
  macro, the argument positions that name a reader or writer; an argument at
  one of those positions that is exactly an old short name is renamed (in code,
  not in a `#define` line).
* `pjstr(buf, s, TERMINATOR)` is split by its constant terminator into
  `pjstr(buf, s)` (NUL) and `pstrnl(buf, s)` (newline). A call whose terminator
  is not one of the constants is reported and left; --check fails on it.

Never touched: 3rd/rsprot (has its own g2_12 family), top-level docs/ (audits
and profiles that record the names as they were, and quote the reference
client's g1/g2), anything git-ignored (build dirs), this script, and the region
of rsbuffer.h between the OLD-NAME TABLE markers (the porting table).
"""

import argparse
import bisect
import os
import re
import subprocess
import sys

# --------------------------------------------------------------------------
# The mapping. One row per old macro:
#   (old macro, new macro, old function, bytes on the wire)
# The new function is always "RSCache_Buffer" + new macro with its first letter
# upper-cased (g2_12 -> RSCache_BufferG2_12, gsmart1or2s_at ->
# RSCache_BufferGsmart1or2s_at), so reader/writer pairs read as pairs and the
# function says the same bytes as the macro. Rows whose old function is None
# had no function of their own (an alias of another row's function).
# --------------------------------------------------------------------------
TABLE = [
    # width 1
    ("g1", "g1", "RSCache_BufferG1", "[v] unsigned"),
    ("p1", "p1", "RSCache_BufferP1", "[v]"),
    ("g1b", "g1s", "RSCache_BufferG1b", "[v] signed (int8_t)"),
    ("p1b", "p1s", "RSCache_BufferP1b", "[v] asserts -128..127"),
    ("p1_add128", "p1_add128", "RSCache_BufferP1_add128", "[v + 128]"),
    ("p1_neg", "p1_neg", "RSCache_BufferP1_neg", "[-v]"),
    ("p1_sub128", "p1_sub128", "RSCache_BufferP1_sub128", "[128 - v]"),
    # width 2
    ("g2", "g2_12", "RSCache_BufferG2", "[v>>8, v] unsigned"),
    ("p2", "p2_12", "RSCache_BufferP2", "[v>>8, v]"),
    ("p2_be", "p2_12", None, "[v>>8, v] (was an alias of p2)"),
    ("g2b", "g2s_12", "RSCache_BufferG2b", "[v>>8, v] signed"),
    ("p2b", "p2s_12", "RSCache_BufferP2b", "[v>>8, v] asserts -32768..32767"),
    ("p2_le", "p2_21", "RSCache_BufferP2Le", "[v, v>>8]"),
    ("p2_be_add128", "p2_12_add128", "RSCache_BufferP2Be_add128", "[v>>8, v+128]"),
    ("p2_le_add128", "p2_21_add128", "RSCache_BufferP2Le_add128", "[v+128, v>>8]"),
    # width 3
    ("g3", "g3_123", "RSCache_BufferG3", "[v>>16, v>>8, v]"),
    ("p3", "p3_123", "RSCache_BufferP3", "[v>>16, v>>8, v]"),
    # width 4
    ("g4", "g4_1234", "RSCache_BufferG4", "[v>>24, v>>16, v>>8, v]"),
    ("p4", "p4_1234", "RSCache_BufferP4", "[v>>24, v>>16, v>>8, v]"),
    ("p4_be", "p4_1234", None, "[v>>24, v>>16, v>>8, v] (was an alias of p4)"),
    ("p4_le", "p4_4321", "RSCache_BufferP4Le", "[v, v>>8, v>>16, v>>24]"),
    ("p4_3412", "p4_3412", "RSCache_BufferP4_3412", "[v>>8, v, v>>24, v>>16]"),
    ("p4_2143", "p4_2143", "RSCache_BufferP4_2143", "[v>>16, v>>24, v, v>>8]"),
    # width 8 and IEEE
    ("g8", "g8_12345678", "RSCache_BufferG8", "8 bytes big-endian"),
    ("p8", "p8_12345678", "RSCache_BufferP8", "8 bytes big-endian"),
    ("gf", "g4f_1234", "RSCache_BufferReadFloat", "IEEE-754 single, big-endian"),
    ("pf", "p4f_1234", "RSCache_BufferWriteFloat", "IEEE-754 single, big-endian"),
    # smarts
    ("gushortsmart", "gsmart1or2", "RSCache_BufferReadUnsignedShortSmart",
     "[v] if v < 128 else [v>>8 | 0x80, v], 0..32767"),
    ("pushortsmart", "psmart1or2", "RSCache_BufferWriteUnsignedShortSmart",
     "[v] if v < 128 else [v>>8 | 0x80, v], 0..32767"),
    ("gshortsmart", "gsmart1or2s", "RSCache_BufferReadShortSmart",
     "[v+64] if -64..63 else (v+0xC000) as 2 bytes, -16384..16383"),
    ("pshortsmart", "psmart1or2s", "RSCache_BufferWriteShortSmart",
     "[v+64] if -64..63 else (v+0xC000) as 2 bytes, -16384..16383"),
    ("guintsmartshortcompat", "gsmart1or2extended",
     "RSCache_BufferReadUnsignedIntSmartShortCompat",
     "smart1or2 32767 escapes summed, then the remainder"),
    ("puintsmartshortcompat", "psmart1or2extended",
     "RSCache_BufferWriteUnsignedIntSmartShortCompat",
     "smart1or2 32767 escapes summed, then the remainder"),
    ("gvaruint", "gsmart2or4", "RSCache_BufferReadVarUInt",
     "2 bytes if the top bit is clear, else 4 with it masked; latches"),
    ("gusmart", "gsmart2or4_assert", "RSCache_BufferReadUsmart",
     "same bytes as gsmart2or4; asserts (no latch) when no byte is left"),
    ("pusmart", "psmart2or4", "RSCache_BufferWriteUsmart",
     "2 bytes when v < 0x8000, else 4 with the top bit set"),
    ("gbigsmart", "gsmart2or4null", "RSCache_BufferReadBigSmart",
     "smart2or4, 2-byte 32767 means -1"),
    ("pbigsmart", "psmart2or4null", "RSCache_BufferWriteBigSmart",
     "smart2or4, -1 written as 2-byte 32767"),
    ("gvarint2", "gvarint2", "RSCache_BufferReadVarInt2",
     "LEB128: 7 bits per byte, low group first, 0x80 = more"),
    ("pvarint2", "pvarint2", "RSCache_BufferWriteVarInt2",
     "LEB128: 7 bits per byte, low group first, 0x80 = more"),
    # strings
    ("gcstring", "gjstr", "RSCache_BufferReadStringNullTerminated",
     "bytes up to 0x00 (consumed), returned malloc'd"),
    ("gstringnewline", "gstrnl", "RSCache_BufferReadStringNewlineTerminated",
     "bytes up to 0x0A (consumed), returned malloc'd"),
    # pjstr is split by its terminator argument: see PJSTR_* below.
    ("pjstr", "pjstr", "RSCache_BufferPjstr", "bytes then 0x00"),
    # params and blobs
    ("gparams", "gparams", "RSCache_BufferReadParams", "count, then kind, g3 key, value"),
    ("pparams", "pparams", "RSCache_BufferWriteParams", "count, then kind, p3 key, value"),
    ("greadto", "gdata", "RSCache_BufferReadto", "len raw bytes, forward"),
    ("pbuf", "pdata", "RSCache_BufferPwrite", "len raw bytes, forward"),
    # raw-pointer + offset
    ("g1at", "g1_at", "RSCache_BufferG1At", "[v] at data[*offset]"),
    ("g2at", "g2_12_at", "RSCache_BufferG2At", "[v>>8, v] at data[*offset]"),
    ("g4at", "g4_1234_at", "RSCache_BufferG4At", "[v>>24 .. v] at data[*offset]"),
    ("gshortsmartat", "gsmart1or2s_at", "RSCache_BufferReadShortSmartAt",
     "smart1or2s at data[*offset]"),
    ("p1at", "p1_at", "RSCache_BufferP1At", "[v] at data[*offset]"),
    ("p2at", "p2_12_at", "RSCache_BufferP2At", "[v>>8, v] at data[*offset]"),
    ("p4at", "p4_1234_at", "RSCache_BufferP4At", "[v>>24 .. v] at data[*offset]"),
    ("pshortsmartat", "psmart1or2s_at", "RSCache_BufferWriteShortSmartAt",
     "smart1or2s at data[*offset]"),
]

# pjstr(buffer, str, terminator) -> pjstr(buffer, str) / pstrnl(buffer, str).
# Every call site passes one of these constants; any other third argument is
# reported, left as it is, and fails --check.
PJSTR_NUL = {"RSCACHE_JSTR_TERMINATOR_NULL", "0", "0x00", "0x0", "'\\0'"}
PJSTR_NL = {"RSCACHE_JSTR_TERMINATOR_NEWLINE", "'\\n'", "0x0A", "0x0a", "10"}
PSTRNL_MACRO = "pstrnl"
PSTRNL_FUNC = "RSCache_BufferPstrnl"


def new_func_of(new_macro):
    return "RSCache_Buffer" + new_macro[0].upper() + new_macro[1:]


MACRO_MAP = {}
FUNC_MAP = {}
for _old, _new, _func, _bytes in TABLE:
    MACRO_MAP[_old] = _new
    if _func is not None and _func != new_func_of(_new):
        FUNC_MAP[_func] = new_func_of(_new)
# Unchanged names are not renames.
MACRO_MAP = {k: v for k, v in MACRO_MAP.items() if k != v}

# Short names that can only mean the rscache reader even as a bare word in a
# comment. The rest (g2, p4, gf, pbuf ...) are renamed in comments only in call
# position or as a whole backtick span.
DISTINCTIVE = {
    k for k in MACRO_MAP
    if not re.fullmatch(r"[gp][0-9]|g[f]|p[f]|pbuf", k)
}

# The reference client's Packet has methods by these names too (g1b, g2, p4 ...).
JAVA_SHARED = {"g1b", "p1b", "g2", "g2b", "p2", "p2b", "g3", "p3", "g4", "p4",
               "g8", "p8", "gf", "pf"}
REFERENCE_RE = re.compile(r"client-ts|reference|client\.java|kotlin|rsprot|runelite|\balt[0-9]",
                          re.I)

# --------------------------------------------------------------------------
# Hand-encoded exceptions: exact text, applied before the generic rules. Each
# is idempotent because its replacement no longer contains its pattern.
# --------------------------------------------------------------------------
EXCEPTIONS = [
    # test_rsbuffer.c names its groups and cases in strings, which the generic
    # rules leave alone; these are labels for the readers, so they follow.
    ("3rd/rscache/test/test_rsbuffer.c", '"usmart (u16 / u31)"', '"smart2or4 (u16 / u31)"'),
    ("3rd/rscache/test/test_rsbuffer.c", '"bigsmart (u16 with -1 escape / u31)"',
     '"smart2or4null (u16 with -1 escape / u31)"'),
    ("3rd/rscache/test/test_rsbuffer.c", '"shortsmart (signed) / ushortsmart"',
     '"smart1or2s / smart1or2"'),
    ("3rd/rscache/test/test_rsbuffer.c", '"uintsmartshortcompat (32767-escape runs)"',
     '"smart1or2extended (32767-escape runs)"'),
    ("3rd/rscache/test/test_rsbuffer.c", '"pjstr / gcstring / gstringnewline"',
     '"pjstr / pstrnl / gjstr / gstrnl"'),
    (
        "3rd/rscache/test/test_rsbuffer.c",
        """            { "g1", 0, 1 }, { "g1b", 0, 2 }, { "g2", 1, 3 }, { "g2b", 1, 4 },
            { "g3", 2, 5 }, { "g4", 3, 6 },  { "g8", 3, 7 }, { "gf", 3, 8 },
""",
        """            { "g1", 0, 1 },      { "g1s", 0, 2 },         { "g2_12", 1, 3 },
            { "g2s_12", 1, 4 },  { "g3_123", 2, 5 },      { "g4_1234", 3, 6 },
            { "g8_12345678", 3, 7 }, { "g4f_1234", 3, 8 },
""",
    ),
    # Prose that lists the readers/writers and so gains the new ones.
    (
        "3rd/rscache/README.md",
        "pvarint2 pparams pjstr pbuf`",
        "pvarint2 pparams pjstr pstrnl pbuf`",
    ),
    (
        "3rd/rscache/src/forms/README.md",
        "`gparams` and the `*at`\n  readers do NOT.",
        "`gparams` and the `*_at`\n  readers do NOT.",
    ),
    # The one macro that needed a line continuation fits on one line under its
    # new name.
    (
        "3rd/rscache/src/rsbuffer.h",
        "#define puintsmartshortcompat(buffer, value)" + " " * 55 + "\\\n"
        "    RSCache_BufferWriteUnsignedIntSmartShortCompat(buffer, value)\n",
        "#define puintsmartshortcompat(buffer, value) "
        "RSCache_BufferWriteUnsignedIntSmartShortCompat(buffer, value)\n",
    ),
    # pkt_player_appearance.c both includes rsbuffer.h and defined its own
    # `g1s` over `g1b`. rsbuffer.h now provides g1s itself; a second definition
    # would be a macro redefinition, so the local one goes.
    (
        "src/net/rev/packets/pkt_player_appearance.c",
        """ * A signed byte field: 255 means -1 (no icon / no pronoun).
 *
 * That is `g1b` — rsbuffer.h's own shorthand for RSCache_BufferG1b, which
 * returns int8_t. This file used to sign-extend g1() by hand, which is the
 * same bytes and a second place for it to be written.
 */
#define g1s(rsbuf) ((int)g1b(rsbuf))
""",
        """ * A signed byte field: 255 means -1 (no icon / no pronoun).
 *
 * Read with rsbuffer.h's own `g1s` (RSCache_BufferG1s, int8_t). This file used
 * to sign-extend g1() by hand, then carried a local `g1s` over rsbuffer's
 * signed-byte reader under its old name; both were the same bytes and a second
 * place for them to be written.
 */
""",
    ),
    # The one pjstr whose terminator is not a constant: the loc string writer
    # picks newline (dat1) or NUL (dat2) from the decode flags.
    (
        "3rd/rscache/src/datatypes/dat2_config_loc.c",
        """    pjstr(
        buffer,
        value,
        (flags & RSCACHE_CONFIG_LOC_DECODE_DAT) ? RSCACHE_JSTR_TERMINATOR_NEWLINE
                                                : RSCACHE_JSTR_TERMINATOR_NULL);
""",
        """    if( flags & RSCACHE_CONFIG_LOC_DECODE_DAT )
        pstrnl(buffer, value);
    else
        pjstr(buffer, value);
""",
    ),
    # rsbuffer.c: the terminator parameter becomes two functions over one
    # static writer.
    (
        "3rd/rscache/src/rsbuffer.c",
        """void
RSCache_BufferPjstr(
    struct RSCache_Buffer* buffer,
    const char* str,
    int terminator)
{
""",
        """static void
buffer_pstring(
    struct RSCache_Buffer* buffer,
    const char* str,
    int terminator)
{
""",
    ),
    (
        "3rd/rscache/src/rsbuffer.c",
        """    RSCache_BufferP1(buffer, terminator);
}
""",
        """    RSCache_BufferP1(buffer, terminator);
}

void
RSCache_BufferPjstr(
    struct RSCache_Buffer* buffer,
    const char* str)
{
    buffer_pstring(buffer, str, 0x00);
}

void
RSCache_BufferPstrnl(
    struct RSCache_Buffer* buffer,
    const char* str)
{
    buffer_pstring(buffer, str, 0x0a);
}
""",
    ),
    # rsbuffer.h: the declaration and the macro.
    (
        "3rd/rscache/src/rsbuffer.h",
        """/**
 * Older revs use newline terminated strings. Newer revs use null terminated strings.
 */
#define RSCACHE_JSTR_TERMINATOR_NEWLINE 0x0A
#define RSCACHE_JSTR_TERMINATOR_NULL 0x00
/**
 * Write `str` followed by `terminator`.
 *
""",
        """/**
 * pjstr writes `str` then 0x00 (dat2 and later); pstrnl writes `str` then 0x0A
 * (the older revs' newline-terminated string). A NULL `str` writes only the
 * terminator.
 *
""",
    ),
    (
        "3rd/rscache/src/rsbuffer.h",
        """void
RSCache_BufferPjstr(
    struct RSCache_Buffer* buffer,
    const char* str,
    int terminator);
""",
        """void
RSCache_BufferPjstr(
    struct RSCache_Buffer* buffer,
    const char* str);
void
RSCache_BufferPstrnl(
    struct RSCache_Buffer* buffer,
    const char* str);
""",
    ),
    (
        "3rd/rscache/src/rsbuffer.h",
        "#define pjstr(buffer, str, terminator) RSCache_BufferPjstr(buffer, str, terminator)\n",
        "#define pjstr(buffer, str) RSCache_BufferPjstr(buffer, str)\n"
        "#define pstrnl(buffer, str) RSCache_BufferPstrnl(buffer, str)\n",
    ),
]

# --------------------------------------------------------------------------
# Scope
# --------------------------------------------------------------------------
SCOPE_PREFIXES = ("3rd/rscache/", "3rd/toridraw_rscache/", "src/", "tools/")
EXCLUDE_PREFIXES = ("3rd/rsprot/", "docs/")
SELF = "3rd/rscache/tools/rename_buffer_names.py"
RSBUFFER_H = "3rd/rscache/src/rsbuffer.h"
C_EXTS = (".c", ".h", ".inc", ".cc", ".cpp", ".m", ".mm", ".hpp")
TEXT_EXTS = C_EXTS + (".md", ".py", ".txt")
# Markdown where short names in a bare backtick span are rscache's own.
MD_SHORT_PREFIXES = ("3rd/rscache/",)
# Row macros under src/forms whose arguments name a buffer reader/writer:
# macro -> 0-based argument positions (see the docstring).
FORMS_PREFIX = "3rd/rscache/src/forms/"
FORM_MACRO_ARGS = {
    "HITSPLAT_SCALAR_GET": (2,),
    "LOC_SCALAR_PART": (2, 3),
    "NPCF_SCALAR": (3, 4),
    "NPC_JAG_SCALAR": (2, 3),
    "OBJ_JAG_SCALAR": (2,),
    "OBJ_SCALAR": (2, 3),
    "SEQ_JAG_SCALAR": (2, 3),
    "SPOTANIM_SCALAR_GET": (2,),
    "SPOTANIM_SCALAR_PUT": (2,),
}
TABLE_BEGIN = "BEGIN OLD-NAME TABLE"
TABLE_END = "END OLD-NAME TABLE"

# Include directories, mirroring src/makefile and 3rd/rscache/makefile. An
# include that none of these resolves falls back to a unique path-suffix match.
INCLUDE_DIRS = [
    "src", "src/net", "src/cs2vm2", "src/serverscript", "", "3rd",
    "3rd/rscache/include", "3rd/rscache/src", "3rd/rscache",
    "3rd/rscache/tools/common", "3rd/rscache/test",
    "3rd/toridraw", "3rd/toridraw_rscache", "3rd/toridraw_rscache/include",
    "3rd/toridraw_rscache/src", "3rd/miniz", "3rd/xteas", "3rd/bzip", "3rd/ini",
    "3rd/sqlite", "3rd/rsprot/src", "3rd/rsprot/include", "3rd/rsprot",
]


def list_files(root):
    out = subprocess.run(
        ["git", "-C", root, "ls-files", "--cached", "--others", "--exclude-standard", "-z"],
        check=True, stdout=subprocess.PIPE).stdout.decode("utf-8", "replace")
    files = sorted({f for f in out.split("\0") if f and os.path.isfile(os.path.join(root, f))})
    return files


# --------------------------------------------------------------------------
# Include graph: which lines of which files see rsbuffer.h's macros
# --------------------------------------------------------------------------
INCLUDE_RE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"]+)[>"]', re.M)


class Graph:
    def __init__(self, root, files):
        self.root = root
        self.cfiles = [f for f in files if f.endswith(C_EXTS)]
        self.cset = set(self.cfiles)
        self.by_suffix = {}
        for f in self.cfiles:
            parts = f.split("/")
            for i in range(len(parts)):
                self.by_suffix.setdefault("/".join(parts[i:]), []).append(f)
        self.includes = {}
        self.texts = {}
        self.resolve_cache = {}

    def text(self, f):
        if f not in self.texts:
            with open(os.path.join(self.root, f), "rb") as fh:
                self.texts[f] = fh.read().decode("utf-8", "surrogateescape")
        return self.texts[f]

    def resolve(self, frm, name):
        key = (os.path.dirname(frm), name)
        if key in self.resolve_cache:
            return self.resolve_cache[key]
        hit = None
        cand = os.path.normpath(os.path.join(os.path.dirname(frm), name))
        if cand in self.cset:
            hit = cand
        if hit is None:
            for d in INCLUDE_DIRS:
                cand = os.path.normpath(os.path.join(d, name)) if d else os.path.normpath(name)
                if cand in self.cset:
                    hit = cand
                    break
        if hit is None:
            cands = self.by_suffix.get(os.path.normpath(name), [])
            if len(cands) == 1:
                hit = cands[0]
        self.resolve_cache[key] = hit
        return hit

    def incs(self, f):
        if f not in self.includes:
            t = self.text(f)
            lst = []
            for m in INCLUDE_RE.finditer(t):
                r = self.resolve(f, m.group(1))
                if r is not None:
                    lst.append((t.count("\n", 0, m.start()) + 1, r))
            self.includes[f] = lst
        return self.includes[f]

    def visibility(self):
        """{file: first line (1-based) from which rsbuffer.h's macros are live}."""
        vis = {}
        for root in self.cfiles:
            seen = set()
            state = {"on": False}

            def walk(f):
                seen.add(f)
                if f == RSBUFFER_H:
                    state["on"] = True
                    vis[f] = 1
                    return
                if state["on"]:
                    vis[f] = min(vis.get(f, 1 << 30), 1)
                for line, inc in self.incs(f):
                    if inc in seen:
                        continue
                    was = state["on"]
                    walk(inc)
                    if state["on"] and not was:
                        vis[f] = min(vis.get(f, 1 << 30), line)

            sys.setrecursionlimit(10000)
            walk(root)
        return vis


# --------------------------------------------------------------------------
# C lexing: split into code / comment / string segments
# --------------------------------------------------------------------------
def segments(text):
    """Yield (kind, start, end), kind in code|comment|string."""
    i = 0
    n = len(text)
    start = 0
    out = []
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] in "/*":
            if start < i:
                out.append(("code", start, i))
            if text[i + 1] == "/":
                j = text.find("\n", i)
                j = n if j < 0 else j
            else:
                j = text.find("*/", i + 2)
                j = n if j < 0 else j + 2
            out.append(("comment", i, j))
            i = start = j
            continue
        if c in "\"'":
            # Skip the #include <...> / "..." target as code, harmless either way.
            if start < i:
                out.append(("code", start, i))
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
            out.append(("string", i, j))
            i = start = j
            continue
        i += 1
    if start < n:
        out.append(("code", start, n))
    return out


def kind_at(segs, pos):
    lo, hi = 0, len(segs) - 1
    while lo <= hi:
        mid = (lo + hi) // 2
        k, s, e = segs[mid]
        if pos < s:
            hi = mid - 1
        elif pos >= e:
            lo = mid + 1
        else:
            return k
    return "code"


def parse_args(text, open_paren, segs):
    """Top-level argument spans of the call whose '(' is at open_paren.
    Returns (list of (start, end), close_paren) or None."""
    depth = 0
    args = []
    arg_start = open_paren + 1
    i = open_paren
    n = len(text)
    while i < n:
        if kind_at(segs, i) != "code":
            i += 1
            continue
        c = text[i]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                args.append((arg_start, i))
                return args, i
        elif c == "," and depth == 1:
            args.append((arg_start, i))
            arg_start = i + 1
        i += 1
    return None


# --------------------------------------------------------------------------
# Rewriting
# --------------------------------------------------------------------------
LONG_RE = re.compile(r"\b(" + "|".join(sorted(FUNC_MAP, key=len, reverse=True)) + r")\b")
SHORT_ALT = "|".join(sorted(MACRO_MAP, key=len, reverse=True))
SHORT_CALL_RE = re.compile(r"(?<![A-Za-z0-9_])(" + SHORT_ALT + r")(?=\s*\()")
SHORT_TICK_RE = re.compile(r"`(" + SHORT_ALT + r")(\(\))?`")
DIST_ALT = "|".join(sorted(DISTINCTIVE, key=len, reverse=True))
DIST_WORD_RE = re.compile(r"(?<![A-Za-z0-9_])(" + DIST_ALT + r")(?![A-Za-z0-9_])")
PJSTR_RE = re.compile(r"(?<![A-Za-z0-9_.>])(pjstr|RSCache_BufferPjstr)(\s*)\(")
ANY_OLD_RE = re.compile(
    r"(?<![A-Za-z0-9_])(" + "|".join(sorted(list(FUNC_MAP) + list(MACRO_MAP) + ["pjstr", "RSCache_BufferPjstr"],
                                           key=len, reverse=True)) + r")(?![A-Za-z0-9_])")
MD_SPAN_RE = re.compile(r"`([^`\n]+)`")


class Report:
    def __init__(self):
        self.counts = {}
        self.problems = []
        self.member_calls = []

    def add(self, f, n=1):
        if n:
            self.counts[f] = self.counts.get(f, 0) + n


def protected_ranges(path, text):
    """Ranges no rule may touch: the porting table in rsbuffer.h."""
    if path != RSBUFFER_H:
        return []
    out = []
    b = text.find(TABLE_BEGIN)
    while b >= 0:
        e = text.find(TABLE_END, b)
        if e < 0:
            e = len(text)
        out.append((b, e))
        b = text.find(TABLE_BEGIN, e)
    return out


def in_ranges(ranges, pos):
    return any(s <= pos < e for s, e in ranges)


def split_pjstr(path, text, visible_from, report):
    """pjstr / RSCache_BufferPjstr with 3 arguments -> 2-argument pjstr/pstrnl."""
    segs = segments(text)
    prot = protected_ranges(path, text)
    edits = []
    for m in PJSTR_RE.finditer(text):
        if kind_at(segs, m.start()) != "code" or in_ranges(prot, m.start()):
            continue
        is_macro = m.group(1) == "pjstr"
        line = text.count("\n", 0, m.start()) + 1
        if is_macro and (visible_from is None or line < visible_from):
            continue
        # Skip the definition line of the macro itself and the declaration of
        # the function (the parameter list is not a call).
        line_start = text.rfind("\n", 0, m.start()) + 1
        if re.match(r"\s*#\s*define", text[line_start:m.start()]):
            continue
        if not is_macro:
            prev = text[:m.start()].rstrip()
            if prev.endswith("void") or prev.endswith("void\n"):
                continue
        open_paren = m.end() - 1
        parsed = parse_args(text, open_paren, segs)
        if parsed is None:
            continue
        args, close = parsed
        if len(args) != 3:
            continue
        third = text[args[2][0]:args[2][1]].strip()
        if third in PJSTR_NUL:
            name = m.group(1)
        elif third in PJSTR_NL:
            name = PSTRNL_MACRO if is_macro else PSTRNL_FUNC
        else:
            report.problems.append(
                "%s:%d: %s(...) with terminator `%s` is not a constant; split it by hand"
                % (path, line, m.group(1), third))
            continue
        # Drop ", third" -- from the second top-level comma to the end of the
        # third argument, keeping whatever whitespace preceded the ')'.
        third_end = args[2][0] + len(text[args[2][0]:args[2][1]].rstrip())
        edits.append((args[1][1], third_end, ""))
        edits.append((m.start(), m.start() + len(m.group(1)), name))
    if not edits:
        return text, 0
    edits.sort(key=lambda e: e[0], reverse=True)
    for s, e, r in edits:
        text = text[:s] + r + text[e:]
    return text, len(edits) // 2


FORM_MACRO_RE = re.compile(
    r"(?<![A-Za-z0-9_])(" + "|".join(sorted(FORM_MACRO_ARGS, key=len, reverse=True)) + r")\s*\(")


def rename_form_macro_args(path, text):
    """Old short names passed bare to a row macro under src/forms."""
    if not path.startswith(FORMS_PREFIX):
        return text, 0
    segs = segments(text)
    edits = []
    for m in FORM_MACRO_RE.finditer(text):
        if kind_at(segs, m.start()) != "code":
            continue
        line_start = text.rfind("\n", 0, m.start()) + 1
        if re.match(r"\s*#\s*define", text[line_start:m.start()]):
            continue
        parsed = parse_args(text, m.end() - 1, segs)
        if parsed is None:
            continue
        args, _ = parsed
        for pos in FORM_MACRO_ARGS[m.group(1)]:
            if pos >= len(args):
                continue
            a, b = args[pos]
            raw = text[a:b]
            word = raw.strip()
            if word in MACRO_MAP:
                lead = len(raw) - len(raw.lstrip())
                edits.append((a + lead, a + lead + len(word), MACRO_MAP[word]))
    for s, e, r in sorted(edits, reverse=True):
        text = text[:s] + r + text[e:]
    return text, len(edits)


def rewrite_c(path, text, visible_from, report):
    if not ANY_OLD_RE.search(text):
        return text, 0
    n = 0
    text, k = split_pjstr(path, text, visible_from, report)
    n += k
    text, k = rename_form_macro_args(path, text)
    n += k
    segs = segments(text)
    prot = protected_ranges(path, text)
    # Line starts, for the visibility cut-off.
    starts = [0] + [m.end() for m in re.finditer("\n", text)]
    out = []
    for kind, s, e in segs:
        chunk = text[s:e]
        if in_ranges(prot, s) or any(ps < e and s < pe for ps, pe in prot):
            # Rewrite only the parts outside the protected range.
            pieces = []
            cur = s
            for ps, pe in prot:
                if pe <= s or ps >= e:
                    continue
                if cur < max(ps, s):
                    pieces.append((False, cur, max(ps, s)))
                pieces.append((True, max(ps, s), min(pe, e)))
                cur = min(pe, e)
            if cur < e:
                pieces.append((False, cur, e))
        else:
            pieces = [(False, s, e)]
        for protected, ps, pe in pieces:
            piece = text[ps:pe]
            if protected:
                out.append(piece)
                continue
            first_line = bisect.bisect_right(starts, ps)
            piece, k = LONG_RE.subn(lambda m: FUNC_MAP[m.group(1)], piece)
            n += k
            vis = visible_from is not None
            if vis and kind == "code":
                piece, k = sub_visible(piece, first_line, visible_from, SHORT_CALL_RE,
                                       lambda m: MACRO_MAP[m.group(1)], path, report)
                n += k
            elif vis and kind == "comment":
                keep = comment_keeps(path)
                piece, k = sub_visible(piece, first_line, visible_from, SHORT_CALL_RE,
                                       lambda m: MACRO_MAP[m.group(1)], path, None, keep)
                n += k
                piece, k = sub_visible(piece, first_line, visible_from, SHORT_TICK_RE,
                                       lambda m: "`" + MACRO_MAP[m.group(1)] + (m.group(2) or "") + "`",
                                       path, None, keep)
                n += k
                piece, k = sub_visible(piece, first_line, visible_from, DIST_WORD_RE,
                                       lambda m: MACRO_MAP[m.group(1)], path, None, keep)
                n += k
            out.append(piece)
    text = "".join(out)
    if path == RSBUFFER_H:
        text = dedupe_defines(text)
    return text, n


def comment_keeps(path):
    """Predicate (name, comment line) -> True when a comment's short name is not
    rsbuffer's and stays. The Jagex client's own Packet methods are also called
    g1b/g2/p4...: a comment quoting the reference client (`ambient = g1b()`,
    Client-TS, client.java, RSProt's Kotlin) keeps its quote. Outside
    3rd/rscache those shared names are left in comments altogether -- there they
    mostly describe the protocol in the reference's words -- and only the names
    no one but rsbuffer ever had (`gstringnewline`, `gusmart`, ...) move."""
    inside = path.startswith("3rd/rscache/")

    def keep(name, line):
        if name not in JAVA_SHARED:
            return False
        if not inside:
            return True
        return bool(REFERENCE_RE.search(line))

    return keep


def sub_visible(piece, first_line, visible_from, regex, repl, path, report, keep=None):
    count = [0]

    def f(m):
        line = first_line + piece.count("\n", 0, m.start())
        if line < visible_from:
            return m.group(0)
        if keep is not None:
            ls = piece.rfind("\n", 0, m.start()) + 1
            le = piece.find("\n", m.end())
            if keep(m.group(1), piece[ls:le if le >= 0 else len(piece)]):
                return m.group(0)
        if report is not None:
            before = piece[:m.start()].rstrip()
            if before.endswith(".") or before.endswith("->"):
                report.member_calls.append("%s:%d: %s" % (path, line, m.group(1)))
                return m.group(0)
        count[0] += 1
        return repl(m)

    return regex.sub(f, piece), count[0]


def dedupe_defines(text):
    """Two old aliases (p2/p2_be, p4/p4_be) become one name. Keep the LAST
    definition: the main macro block follows the alternate-orders block."""
    lines = text.split("\n")
    last = {}
    for i, ln in enumerate(lines):
        if re.match(r"\s*#\s*define\s", ln):
            last[ln] = i
    keep = [ln for i, ln in enumerate(lines)
            if not re.match(r"\s*#\s*define\s", ln) or last[ln] == i]
    return "\n".join(keep)


def rewrite_md(path, text, report):
    n = 0
    text, k = LONG_RE.subn(lambda m: FUNC_MAP[m.group(1)], text)
    n += k
    if path.startswith(MD_SHORT_PREFIXES):
        def span(m):
            body = m.group(1)
            words = body.split()
            if words and all(w in MACRO_MAP or re.fullmatch(r"[gp][A-Za-z0-9_]+", w) for w in words) \
                    and any(w in MACRO_MAP for w in words):
                cnt[0] += sum(1 for w in words if w in MACRO_MAP)
                return "`" + re.sub(r"\S+", lambda w: MACRO_MAP.get(w.group(0), w.group(0)), body) + "`"
            return m.group(0)
        cnt = [0]
        text = MD_SPAN_RE.sub(span, text)
        n += cnt[0]
    return text, n


def apply_exceptions(path, text):
    n = 0
    for p, old, new in EXCEPTIONS:
        # `new not in text`: one exception's replacement keeps its pattern
        # (it appends after it), so "already applied" is judged by the result.
        if p == path and old in text and new not in text:
            text = text.replace(old, new)
            n += 1
    return text, n


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--root", default=None, help="tree to rewrite (default: this repo)")
    ap.add_argument("--check", action="store_true",
                    help="change nothing; exit 1 if any old name would be rewritten")
    ap.add_argument("--verbose", action="store_true", help="also list visible files")
    args = ap.parse_args()

    root = args.root
    if root is None:
        here = os.path.dirname(os.path.abspath(__file__))
        root = subprocess.run(["git", "-C", here, "rev-parse", "--show-toplevel"],
                              check=True, stdout=subprocess.PIPE).stdout.decode().strip()
    root = os.path.abspath(root)

    files = list_files(root)
    graph = Graph(root, files)
    vis = graph.visibility()
    if args.verbose:
        for f in sorted(vis):
            print("visible: %s (from line %d)" % (f, vis[f]))

    report = Report()
    for f in files:
        if not f.endswith(TEXT_EXTS):
            continue
        if f == SELF or f.startswith(EXCLUDE_PREFIXES) or not f.startswith(SCOPE_PREFIXES):
            continue
        full = os.path.join(root, f)
        with open(full, "rb") as fh:
            raw = fh.read()
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError:
            text = raw.decode("utf-8", "surrogateescape")
        new, n = apply_exceptions(f, text)
        if f.endswith(C_EXTS):
            new, k = rewrite_c(f, new, vis.get(f), report)
        elif f.endswith(".md"):
            new, k = rewrite_md(f, new, report)
        else:
            new, k = LONG_RE.subn(lambda m: FUNC_MAP[m.group(1)], new)
        n += k
        if new != text:
            report.add(f, max(n, 1))
            if not args.check:
                with open(full, "wb") as fh:
                    fh.write(new.encode("utf-8", "surrogateescape"))

    total = 0
    for f in sorted(report.counts):
        print("%6d  %s" % (report.counts[f], f))
        total += report.counts[f]
    print("total %d%s" % (total, " (would rewrite)" if args.check else ""))
    for p in report.problems:
        print("PROBLEM: " + p)
    for p in report.member_calls:
        print("left (member call, not rsbuffer's): " + p)
    if args.check and (total or report.problems):
        return 1
    return 1 if report.problems else 0


if __name__ == "__main__":
    sys.exit(main())
