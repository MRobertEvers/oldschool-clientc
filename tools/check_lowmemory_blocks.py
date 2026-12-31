#!/usr/bin/env python3
"""Every [section@lowmemory] is there and has the last word (revconfig/README.md, "Low memory mode").

A world's settings come from its ui revconfig, its client revconfig and its manifest, and the later one wins per
key. So a plain key of a later file beats the same key of an earlier file's `@lowmemory` section, and a part of
low memory mode would be off in that world without a word. Such a file states the key in an `@lowmemory` section of
its own as well: then both values are meant. Also: every client revconfig has [memory@lowmemory] and
[detail@lowmemory]. Exits 1 naming each fault.

  check_lowmemory_blocks.py [MANIFEST ...]     default: all of manifests/ of this tree
"""
import glob
import os
import re
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TAG = "@lowmemory"


def sections(path, prefix=""):
    """{section with its tag: {key: line}}, of the sections that begin with prefix, which is cut off."""
    out, keys = {}, {}
    with open(path, encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            line = line.strip()
            if line.startswith("["):
                name = line[1:line.find("]")]
                keys = out.setdefault(name[len(prefix):], {}) if name.startswith(prefix) else {}
            elif "=" in line and line[0] not in ";#":
                keys[line.split("=", 1)[0].strip()] = number
    return out


def named(manifest, key):
    """The file that the manifest's [ui:boot] names by this key, or None."""
    with open(manifest, encoding="utf-8") as f:
        found = re.findall(r"^%s\s*=\s*([^;#\n]+)" % key, f.read(), re.M)
    return os.path.normpath(os.path.join(os.path.dirname(manifest), found[-1].strip())) if found else None


def faults_of(manifest):
    earlier = {}  # (section, key) -> the file whose @lowmemory section states it
    for path, prefix in ((named(manifest, "client_revconfig_ui"), ""), (named(manifest, "client_revconfig"), ""),
                         (manifest, "revconfig:")):
        if not path:
            continue
        said = sections(path, prefix)
        for name, keys in said.items():
            base = name.split("@")[0]
            own = said.get(base + TAG, {})
            for key, line in keys.items():
                if not name.endswith(TAG) and key not in own and (base, key) in earlier:
                    yield "%s:%d: %s= beats [%s%s] of %s: state it in [%s%s%s] here too" % (
                        path, line, key, base, TAG, earlier[base, key], prefix, base, TAG)
        for name, keys in said.items():
            if name.endswith(TAG):
                earlier.update(((name[:-len(TAG)], key), path) for key in keys)


def main():
    given = [os.path.abspath(path) for path in sys.argv[1:]]
    manifests = given or sorted(glob.glob(os.path.join(REPO, "manifests", "*.ini")))
    faults = [fault for manifest in manifests for fault in faults_of(manifest)]
    revconfigs = [p for p in sorted(glob.glob(os.path.join(REPO, "revconfig", "*", "client_revconfig_*.ini")))
                  if not p.endswith(("_ui.ini", ".gen.ini"))]
    for path in revconfigs:
        said = sections(path)
        faults += ["%s: no [%s%s]" % (path, name, TAG) for name in ("memory", "detail") if name + TAG not in said]
    for fault in faults:
        print("lowmemory blocks: " + fault.replace(REPO + "/", ""), file=sys.stderr)
    if not faults:
        print("lowmemory blocks: %d revconfigs, %d manifests" % (len(revconfigs), len(manifests)))
    return 1 if faults else 0


if __name__ == "__main__":
    sys.exit(main())
