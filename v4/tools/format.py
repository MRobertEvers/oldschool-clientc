#!/usr/bin/env python3
"""The repository's .clang-format, for v4:   v4/tools/format.py [files]      writes; no files: all of v4
                                             v4/tools/format.py --check [files]    only says which differ

A comment line over 100 columns is wrapped here first, with the indent that it has: clang-format would run
the lines of a list together. The code itself must come out the same, token by token, or the file is left.
"""
import os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

V4 = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
WIDE = 100
FORMAT = "/opt/homebrew/bin/clang-format" if os.path.exists("/opt/homebrew/bin/clang-format") else "clang-format"
TOKEN = re.compile(r'/\*.*?\*/|//(?:\\\n|[^\n])*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|[A-Za-z_]\w*|\.?\d[\w.]*|\\\n|\S', re.S)


def tokens(text):
    includes = sorted(re.findall(r'^\s*#\s*include\s+(\S+)', text, re.M))
    text = re.sub(r'^\s*#\s*include\s+\S+', "", text, flags=re.M)
    code = [t for t in TOKEN.findall(text) if not t.startswith(("/*", "//")) and t != "\\\n"]
    joined = []
    for t in code:  # a long string may be cut in two
        if t[0] == '"' and joined and joined[-1][0] == '"':
            joined[-1] = joined[-1][:-1] + t[1:]
        else:
            joined.append(t)
    return includes, joined


def wrap(comment):
    lines = comment.split("\n")
    i = 0
    while i < len(lines):
        m = re.match(r"^(\s*(?:/\*+|\*)?)(\s*)(.*)$", lines[i])
        star, space, text = m.groups()
        if len(lines[i]) <= WIDE or " " not in text:
            i += 1
            continue
        first = star.lstrip().startswith("/*")
        next_star = (star[: len(star) - len(star.lstrip())] + (" *" if first or "*" in star else "")) if first else star
        # Where its text goes on: a list's second column, or as the next line has it.
        column = re.match(r"(\S+(?: \S+)*\s{2,})\S", text)
        hang = space + " " * (len(column.group(1)) if column else 0)
        cut = lines[i].rfind(" ", len(star) + len(space) + (len(column.group(1)) if column else 1), WIDE + 1)
        if cut < 0:
            i += 1
            continue
        if lines[i][cut + 1 :] == "*/":  # not alone on a line
            cut = lines[i].rfind(" ", 0, cut)
        rest = lines[i][cut + 1 :]
        lines[i] = lines[i][:cut].rstrip()
        after = re.match(r"^(\s*\*)(\s+)(\S.*)$", lines[i + 1]) if i + 1 < len(lines) else None
        if first and "*" not in next_star:
            next_star += " *"
        if after and after.group(3) != "/" and not rest.endswith("*/") and (
                len(after.group(2)) == len(hang) or (not column and len(after.group(2)) == len(space))) \
                and not re.match(r"\S+(?: \S+)*\s{2,}\S", after.group(3)):
            lines[i + 1] = after.group(1) + after.group(2) + rest + " " + after.group(3)
        else:
            lines.insert(i + 1, next_star + (hang or " ") + rest)
        i += 1
    return "\n".join(lines)


def formatted(path, text):
    out, at = [], 0
    for m in TOKEN.finditer(text):
        if m.group().startswith("/*"):
            start = text.rfind("\n", 0, m.start()) + 1
            if text[start : m.start()].strip():  # behind code: clang-format's own
                continue
            out.append(text[at:start])
            out.append(wrap(text[start : m.end()]))
            at = m.end()
    wrapped = "".join(out) + text[at:]
    return subprocess.run([FORMAT, "--style=file", "--assume-filename=" + path], input=wrapped, capture_output=True,
                          text=True, check=True).stdout


def one(path, check):
    text = open(path, encoding="utf-8").read()
    new = formatted(path, text)
    for _ in range(3):  # what it breaks can be broken again
        again = formatted(path, new)
        if again == new:
            break
        new = again
    if new == text:
        return None
    if tokens(new) != tokens(text):
        return "%s: LEFT AS IT IS, the code would change" % path
    if check:
        return path
    if open(path, encoding="utf-8").read() != text:
        return "%s: LEFT AS IT IS, somebody just wrote it" % path
    with open(path + ".formatted", "w", encoding="utf-8") as f:
        f.write(new)
    os.replace(path + ".formatted", path)
    return path


def main():
    args = sys.argv[1:]
    check = "--check" in args
    files = [os.path.abspath(a) for a in args if a != "--check"] or [
        os.path.join(d, f) for d, _, fs in os.walk(V4) if "/build" not in d[len(V4):] for f in fs if f.endswith((".c", ".h"))]
    with ThreadPoolExecutor(6) as pool:
        said = [r for r in pool.map(lambda p: one(p, check), sorted(files)) if r]
    left = [r for r in said if "LEFT" in r]
    for r in (said if check else left)[:20]:
        print("format: " + os.path.relpath(r, os.path.dirname(V4)) if ":" not in r else "format: " + r)
    print("format: %d of %d files %s" % (len(said) - (0 if check else len(left)), len(files), "are not formatted" if check else "formatted"))
    return 1 if (said if check else left) else 0


if __name__ == "__main__":
    sys.exit(main())
