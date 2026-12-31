#!/usr/bin/env python3
"""clang-format, with every wrapped parameter list on its own lines:   tools/clang_format.py [-i] [files]

clang-format does not break behind a "(" when that saves no columns, and no setting of .clang-format changes
it (looked for up to version 23). So a function whose name has three letters or fewer comes out as

    run(struct Config const* config,                  run(
        struct Core* core)               and not          struct Config const* config,
                                                          struct Core* core)

This runs clang-format and then breaks those. It takes what the editor's extension passes (stdin, -style,
-assume-filename, -offset, -length, -output-replacements-xml): .vscode/settings.json names it as the
executable. v4/tools/format.py uses formatted().
"""
import difflib, os, re, subprocess, sys

FORMAT = "/opt/homebrew/bin/clang-format" if os.path.exists("/opt/homebrew/bin/clang-format") else "clang-format"
INDENT = 4  # .clang-format's ContinuationIndentWidth
SHORT = re.compile(rb"^(?!(?:if|for|do)\()[A-Za-z_]\w{0,%d}\(" % (INDENT - 2), re.M)
TOKEN = re.compile(rb'/\*.*?\*/|//(?:\\\n|[^\n])*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|\w+|\S', re.S)


def broken(text, start=0, end=None):
    """`text` as clang-format wrote it, with the lists that begin within start..end broken behind the "("."""
    end = len(text) if end is None else end
    if not SHORT.search(text):
        return text
    out, at, opened, depth = [], 0, None, 0
    for m in TOKEN.finditer(text):
        token = m.group()
        if opened is None:
            name = SHORT.match(text, m.start())
            if name:
                opened, depth = name.end(), 0
            continue
        depth += (token == b"(") - (token == b")")
        if depth:
            continue
        params = text[opened : m.start()]
        if b"\n" in params and params[:1] != b"\n" and b"\\\n" not in params and opened >= start and m.start() <= end:
            more = b" " * (INDENT - (opened - text.rfind(b"\n", 0, opened) - 1))
            out += [text[at:opened], b"\n" + b" " * INDENT, re.sub(rb"\n(?=[^\n])", b"\n" + more, params)]
            at = m.start()
        opened = None
    return b"".join(out) + text[at:]


def clang_format(args, text):
    ran = subprocess.run([FORMAT] + args, input=text, stdout=subprocess.PIPE)
    if ran.returncode:
        sys.exit(ran.returncode)
    return ran.stdout


def formatted(path, text, args=("--style=file",)):
    return broken(clang_format(list(args) + ["--assume-filename=" + path], text.encode())).decode()


def replacements(old, new):
    """The xml of -output-replacements-xml, by lines."""
    a, b = old.splitlines(True), new.splitlines(True)
    offset = [0]
    for line in a:
        offset.append(offset[-1] + len(line))
    rows = ["<?xml version='1.0'?>", "<replacements xml:space='preserve' incomplete_format='false'>"]
    for op, i, i2, j, j2 in difflib.SequenceMatcher(None, a, b).get_opcodes():
        if op == "equal":
            continue
        parts = min(max(i2 - i, 1), 1 + (j2 - j) // 200)  # the extension's parser loses a text over 64 KB
        for k in range(parts):
            i_from, i_to = (i + (i2 - i) * n // parts for n in (k, k + 1))
            j_from, j_to = (j + (j2 - j) * n // parts for n in (k, k + 1))
            put = b"".join(b[j_from:j_to]).decode()
            for char, name in (("&", "&amp;"), ("<", "&lt;"), (">", "&gt;"), ("\n", "&#10;"), ("\r", "&#13;")):
                put = put.replace(char, name)
            rows.append("<replacement offset='%d' length='%d'>%s</replacement>" % (offset[i_from], offset[i_to] - offset[i_from], put))
    return "\n".join(rows + ["</replacements>", ""]).encode()


def main():
    args, files, xml, write, start, length = [], [], False, False, 0, None
    for arg in sys.argv[1:]:
        name, _, value = arg.lstrip("-").partition("=")
        if not arg.startswith("-"):
            files.append(arg)
        elif name in ("version", "help", "dump-config"):
            os.execvp(FORMAT, [FORMAT] + sys.argv[1:])
        elif name in ("n", "dry-run", "lines", "cursor", "files") or (name in ("offset", "length", "style", "assume-filename") and not value):
            sys.exit("clang_format.py: %s is not supported" % arg)
        elif name == "output-replacements-xml":
            xml = True
        elif name == "i":
            write = True
        else:
            start = int(value) if name == "offset" else start
            length = int(value) if name == "length" else length
            args.append(arg)
    for path in files or [None]:
        if path:
            with open(path, "rb") as f:
                old = f.read()
        else:
            old = sys.stdin.buffer.read()
        its = args + (["--assume-filename=" + path] if path else [])
        plain = clang_format(its, old)
        # What is behind the range stays as it was, so its end is counted from the back.
        new = broken(plain, start, len(plain) if length is None else len(plain) - (len(old) - start - length))
        if write and path:
            if new != old:
                with open(path, "wb") as f:
                    f.write(new)
        elif xml:
            sys.stdout.buffer.write(clang_format(its + ["-output-replacements-xml"], old) if new == plain else replacements(old, new))
        else:
            sys.stdout.buffer.write(new)


if __name__ == "__main__":
    main()
