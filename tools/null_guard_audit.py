#!/usr/bin/env python3
"""
Find functions that RETURN EARLY because a pointer parameter is NULL.

CLAUDE.md, "Never return early because an input parameter is wrong --
assert": a function handed a NULL it cannot accept must abort, not hand the
caller a neutral value. This finds the shape

    if( !param ) return ...;
    if( !param || ... ) return ...;
    if( param == NULL ) { ...; return ...; }

for every pointer parameter `param` not reassigned before the test, in every
function except the deallocators CLAUDE.md exempts (*Free, *Cleanup,
*Destroy, *Release, and their lowercase spellings).

A deliberate sentinel (`dat2_id_wanted(NULL)` = want every id) is marked on
the guard line or the line above it:

    /* null-sentinel: <what NULL means> */

Usage:
    tools/null_guard_audit.py [--list] [paths...]
Prints `total N`; exits 1 when N > 0.
"""

import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Vendored code keeps its upstream's conventions.
VENDORED = (
    "3rd/lua/",
    "3rd/miniz/",
    "3rd/sqlite/",
    "3rd/stb/",
    "3rd/tommath/",
    "3rd/tree-sitter/",
    "3rd/bzip/bzip.c",
)

# CLAUDE.md's deallocator exemption: *Free, *Cleanup, *Destroy, *Release --
# with the qualified spellings (FreeInplace, FreeBuffers, free_tree) too.
DEALLOC = re.compile(r"(?i)(free(?!ze)|cleanup|destroy|release)")
KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "do", "else"}
IDENT = re.compile(r"[A-Za-z_][A-Za-z_0-9]*")


def strip(src):
    """Blank comments, string and char literals and preprocessor lines,
    keeping every offset and newline."""
    out = list(src)
    i, n = 0, len(src)
    line_start = True
    while i < n:
        c = src[i]
        if line_start and c in " \t":
            i += 1
            continue
        if line_start and c == "#":
            # Preprocessor line (with continuations): blank it.
            j = i
            while j < n:
                if src[j] == "\n" and src[j - 1] != "\\":
                    break
                j += 1
            for k in range(i, j):
                if out[k] != "\n":
                    out[k] = " "
            i = j
            continue
        line_start = c == "\n"
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            j = src.find("\n", i)
            j = n if j < 0 else j
            for k in range(i, j):
                out[k] = " "
            i = j
            continue
        if c == "/" and i + 1 < n and src[i + 1] == "*":
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            for k in range(i, j):
                if out[k] != "\n":
                    out[k] = " "
            i = j
            continue
        if c in "\"'":
            j = i + 1
            while j < n and src[j] != c:
                if src[j] == "\\":
                    j += 1
                if j < n and src[j] == "\n":
                    break
                j += 1
            for k in range(i + 1, min(j, n)):
                if out[k] != "\n":
                    out[k] = " "
            i = j + 1
            continue
        i += 1
    return "".join(out)


def match_close(s, i, open_c, close_c):
    depth = 0
    n = len(s)
    while i < n:
        if s[i] == open_c:
            depth += 1
        elif s[i] == close_c:
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def match_open_back(s, i, open_c, close_c):
    depth = 0
    while i >= 0:
        if s[i] == close_c:
            depth += 1
        elif s[i] == open_c:
            depth -= 1
            if depth == 0:
                return i
        i -= 1
    return -1


def split_top(s, sep):
    parts, depth, cur = [], 0, []
    for c in s:
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        if c == sep and depth == 0:
            parts.append("".join(cur))
            cur = []
        else:
            cur.append(c)
    parts.append("".join(cur))
    return parts


def pointer_params(params):
    names = []
    for p in split_top(params, ","):
        p = p.strip()
        if not p or p == "void" or p == "...":
            continue
        fp = re.search(r"\(\s*\*\s*([A-Za-z_]\w*)\s*\)", p)
        if fp:
            names.append(fp.group(1))
            continue
        if "*" not in p and "[" not in p:
            continue
        base = p.split("[", 1)[0]
        ids = IDENT.findall(base)
        if ids:
            names.append(ids[-1])
    return names


def functions(s):
    """Yield (name, params, body_start, body_end) for each definition."""
    i, n, depth = 0, len(s), 0
    while i < n:
        c = s[i]
        if c == "{":
            if depth == 0:
                j = i - 1
                while j >= 0 and s[j] in " \t\r\n":
                    j -= 1
                end = match_close(s, i, "{", "}")
                if end < 0:
                    return
                if j >= 0 and s[j] == ")":
                    po = match_open_back(s, j, "(", ")")
                    k = po - 1
                    while k >= 0 and s[k] in " \t\r\n":
                        k -= 1
                    m = re.search(r"([A-Za-z_]\w*)$", s[max(0, k - 200):k + 1])
                    if m and m.group(1) not in KEYWORDS:
                        name = m.group(1)
                        params = s[po + 1:j]
                        # PT_THREAD(name(struct pt* pt)) style wrappers.
                        inner = re.match(r"\s*([A-Za-z_]\w*)\s*\((.*)\)\s*$", params, re.S)
                        if inner and name.isupper():
                            name, params = inner.group(1), inner.group(2)
                        yield name, params, i, end
                i = end + 1
                continue
            depth += 1
        elif c == "}":
            depth -= 1
        i += 1


def disjuncts(cond):
    """Top-level `||` operands of cond (a lone `|` is not a split)."""
    parts, depth, cur, i = [], 0, [], 0
    while i < len(cond):
        c = cond[i]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        if depth == 0 and cond.startswith("||", i):
            parts.append("".join(cur))
            cur = []
            i += 2
            continue
        cur.append(c)
        i += 1
    parts.append("".join(cur))
    return parts


def unparen(d):
    d = d.strip()
    while d.startswith("(") and match_close(d, 0, "(", ")") == len(d) - 1:
        d = d[1:-1].strip()
    return d


def is_null_test(d, p):
    pe = re.escape(p)
    d = unparen(d)
    return bool(
        re.fullmatch(r"!\s*\(?\s*" + pe + r"\s*\)?", d)
        or re.fullmatch(pe + r"\s*==\s*(NULL|0|nullptr)", d)
        or re.fullmatch(r"(NULL|0)\s*==\s*" + pe, d)
    )


def null_test(cond, p):
    """True when a top-level `||` disjunct of cond tests p itself for NULL."""
    return any(is_null_test(d, p) for d in disjuncts(cond))


def controlled(s, i):
    """The statement an `if (...)` ending at i controls: (text, end)."""
    j = i + 1
    while j < len(s) and s[j] in " \t\r\n":
        j += 1
    if j < len(s) and s[j] == "{":
        e = match_close(s, j, "{", "}")
        return s[j + 1:e], e
    e = s.find(";", j)
    return s[j:e + 1], e


def exits(stmt):
    """The controlled statement leaves the function (return/goto at its end)."""
    t = stmt.strip()
    parts = [x.strip() for x in split_top(t, ";") if x.strip()]
    if not parts:
        return False
    last = parts[-1]
    return bool(re.match(r"(return\b|goto\b)", last))


def audit_file(path, rel):
    try:
        raw = open(path, encoding="utf-8", errors="replace").read()
    except OSError:
        return []
    if "if" not in raw:
        return []
    s = strip(raw)
    line_of = lambda off: raw.count("\n", 0, off) + 1
    raw_lines = raw.split("\n")
    hits = []
    for name, params, b0, b1 in functions(s):
        if DEALLOC.search(name):
            continue
        ptrs = pointer_params(params)
        if not ptrs:
            continue
        body = s[b0:b1]
        for m in re.finditer(r"\bif\s*\(", body):
            po = b0 + m.end() - 1
            pc = match_close(s, po, "(", ")")
            if pc < 0:
                continue
            cond = s[po + 1:pc]
            for p in ptrs:
                if p not in cond or not null_test(cond, p):
                    continue
                # Reassigned before the test: no longer the caller's value.
                before = s[b0:b0 + m.start()]
                if re.search(r"(?<![=!<>&|*/+-])\b" + re.escape(p) + r"\s*=(?!=)", before):
                    continue
                if re.search(r"&\s*" + re.escape(p) + r"\b", before):
                    continue
                stmt, _ = controlled(s, pc)
                if not exits(stmt):
                    continue
                # A COM method's NULL out-pointer answer is the interface's
                # contract with its (Windows) caller, not ours.
                if re.search(r"return\s+E_(POINTER|INVALIDARG)\b", stmt):
                    continue
                ln = line_of(b0 + m.start())
                mark = "\n".join(raw_lines[max(0, ln - 3):ln])
                if "null-sentinel:" in mark:
                    continue
                hits.append((rel, ln, name, p, raw_lines[ln - 1].strip()))
    return hits


def tracked(paths):
    args = ["git", "-C", ROOT, "ls-files", "--"] + (paths or ["src", "3rd"])
    out = subprocess.run(args, capture_output=True, text=True, check=True).stdout
    for rel in out.split("\n"):
        if not rel.endswith((".c", ".h")):
            continue
        if any(rel.startswith(v) for v in VENDORED):
            continue
        yield rel


def main(argv):
    listing = "--list" in argv
    paths = [a for a in argv if not a.startswith("--")]
    hits = []
    for rel in tracked(paths):
        hits.extend(audit_file(os.path.join(ROOT, rel), rel))
    if listing:
        for rel, ln, fn, p, text in hits:
            print(f"{rel}:{ln}: {fn}({p}): {text}")
    print(f"total {len(hits)}")
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
