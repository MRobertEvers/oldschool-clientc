#!/usr/bin/env python3
"""v4/compile_commands.json, which clangd needs to go to a definition:   make -C v4 commands

compile_flags.txt says how a file is compiled but not which files there are, so clangd looks into no .c that is
not open, and "go to definition" ends at the header. This lists every .c that v4 is made of, with its tests and
the files of v3 that it links, as `make -n` compiles them. .clangd sends v4/, src/ and 3rd/ to this one list.

Again when files have come or gone. The list has the paths of this machine and is not in git.
"""
import glob, json, os, re, shlex, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
V4 = os.path.join(ROOT, "v4")
DROP = re.compile(r"^(-MMD|-MP|-O\d|-g|-w)$")


def main():
    tests = [os.path.basename(t)[: -len("_test.c")] for t in glob.glob(V4 + "/test/*_test.c")]
    out = V4 + "/build/commands"  # a dry run: nothing is written there
    said = subprocess.run(["make", "-C", V4, "-Bn", "B=commands", out + "/torirs4"] + [out + "/test/" + t for t in tests],
                          stdout=subprocess.PIPE, universal_newlines=True)
    if said.returncode:
        sys.exit("compile_commands.py: make -n failed")
    rows = {}
    for line in said.stdout.split("\n"):
        words = [w for w in shlex.split(line) if not DROP.match(w)] if " -c " in line and " -o " in line else []
        source = words[words.index("-c") + 1] if words else ""
        if source.endswith(".c"):
            rows[source] = words[: words.index("-o")]
    own = rows[V4 + "/platform/main.c"]
    # Android's own are built by another Makefile; .clangd adds what they need.
    for f in glob.glob(V4 + "/platform/android/*.c"):
        rows[f] = own[: own.index("-c")] + ["-c", f]
    path = V4 + "/compile_commands.json"
    with open(path + ".new", "w") as f:
        json.dump([{"directory": V4, "file": x, "arguments": rows[x]} for x in sorted(rows)], f, indent=0)
    os.replace(path + ".new", path)
    print("compile_commands.json: %d files, %d of them v4's" % (len(rows), sum(x.startswith(V4 + "/") for x in rows)))


main()
