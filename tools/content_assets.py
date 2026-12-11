#!/usr/bin/env python3
"""Write a content tree's `assets/<rev>/`: the pure unpack of a revision's cache.

    python3 tools/content_assets.py --rev osrs1 --cache cache.osrs1 \\
        --content <tree> [--cachepack <binary>] [--force] [--check]

`<tree>/assets/<rev>/` is what `cachepack unpack --rev <rev> --assets` writes
from the cache, plus the cache's map key file (`xteas.json`, a byte copy) when
it has one. It is never edited by hand: a pack revconfig for that revision
(docs/PACK_REVCONFIG.md "A second revision: OS1") reads its files, and
a client cache packed from it must be that revision's cache.

Beside the files the command writes `assets.manifest`: one line per file,
`<sha256>  <path>`, sorted, under a header naming the revision and the cache's
`main_file_cache.dat2` size. That is how it knows its own output:

  - A second run on the same cache changes nothing. The unpack goes to a
    scratch directory beside the target; when its manifest equals the one on
    disk the scratch is deleted and the target is not touched (mtimes too).
  - A target whose files no longer match its manifest (edited, added,
    removed) is refused, with the first paths that differ, unless `--force`.
    So is a target with no manifest (not this command's output).
  - Otherwise the new tree replaces the old one by rename.

`--check` only verifies the target against its manifest (exit 1 if it does not
match) and writes nothing.
"""

import argparse
import hashlib
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DEFAULT_CACHEPACK = os.path.join(ROOT, "3rd", "rscache", "tools", "cachepack", "cachepack")
MANIFEST = "assets.manifest"
KEYS = "xteas.json"


def die(message):
    sys.exit("content_assets: " + message)


def file_hash(path):
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def walk(root):
    """Every file under `root` but the manifest, as sorted '/'-joined paths."""
    out = []
    for parent, dirs, files in os.walk(root):
        dirs.sort()
        for name in files:
            rel = os.path.relpath(os.path.join(parent, name), root).replace(os.sep, "/")
            if rel != MANIFEST:
                out.append(rel)
    out.sort()
    return out


def manifest_text(root, header):
    lines = [header]
    for rel in walk(root):
        lines.append("%s  %s" % (file_hash(os.path.join(root, rel)), rel))
    return "\n".join(lines) + "\n"


def read_manifest(root):
    path = os.path.join(root, MANIFEST)
    if not os.path.isfile(path):
        return None
    with open(path, "r", encoding="utf-8") as f:
        return f.read()


def differences(root, text):
    """Paths of `root` that do not match manifest `text`, first few."""
    want = {}
    for line in text.splitlines()[1:]:
        digest, _, rel = line.partition("  ")
        want[rel] = digest
    have = walk(root)
    out = []
    for rel in have:
        if rel not in want:
            out.append("added    " + rel)
        elif file_hash(os.path.join(root, rel)) != want[rel]:
            out.append("edited   " + rel)
    for rel in sorted(set(want) - set(have)):
        out.append("removed  " + rel)
    return out


def header_for(rev, cache):
    dat2 = os.path.join(cache, "main_file_cache.dat2")
    if not os.path.isfile(dat2):
        die("%s has no main_file_cache.dat2" % cache)
    return "# assets.manifest rev=%s dat2_size=%d" % (rev, os.path.getsize(dat2))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--rev", required=True, help="the cachepack profile (osrs1)")
    ap.add_argument("--cache", required=True, help="the cache directory")
    ap.add_argument("--content", required=True, help="the content tree")
    ap.add_argument("--cachepack", default=DEFAULT_CACHEPACK)
    ap.add_argument("--force", action="store_true",
                    help="replace a target whose files do not match its manifest")
    ap.add_argument("--check", action="store_true",
                    help="verify the target against its manifest; write nothing")
    args = ap.parse_args()

    if not os.path.isdir(args.content):
        die("%s is not a directory" % args.content)
    target = os.path.join(os.path.abspath(args.content), "assets", args.rev)
    old = read_manifest(target) if os.path.isdir(target) else None

    if args.check:
        if old is None:
            die("%s has no %s" % (target, MANIFEST))
        bad = differences(target, old)
        for line in bad[:20]:
            print(line)
        if bad:
            die("%s: %d file(s) do not match its manifest" % (target, len(bad)))
        print("content_assets: %s matches its manifest" % target)
        return

    if os.path.isdir(target) and not args.force:
        if old is None:
            die("%s exists and has no %s: it was not written by this command. "
                "Move it away, or pass --force to replace it" % (target, MANIFEST))
        bad = differences(target, old)
        if bad:
            for line in bad[:20]:
                print(line)
            die("%s: %d file(s) were changed since it was written; this directory "
                "is the cache's unpack and is not edited by hand. Pass --force to "
                "replace it" % (target, len(bad)))

    if not os.access(args.cachepack, os.X_OK):
        die("no cachepack at %s (make -C 3rd/rscache/tools)" % args.cachepack)
    header = header_for(args.rev, args.cache)
    os.makedirs(os.path.dirname(target), exist_ok=True)
    scratch = os.path.join(os.path.dirname(target), ".%s.tmp.%d" % (args.rev, os.getpid()))
    shutil.rmtree(scratch, ignore_errors=True)
    os.makedirs(scratch)
    try:
        # From the cache's parent, by its base name: meta.ini records the
        # `--cache` argument as `[source] dir`, so the unpack is the same
        # bytes whichever directory and spelling the command is run with.
        cache = os.path.abspath(args.cache)
        run = subprocess.run(
            [os.path.abspath(args.cachepack), "unpack", "--cache", os.path.basename(cache),
             "--rev", args.rev, "--src", os.path.abspath(scratch), "--assets"],
            cwd=os.path.dirname(cache),
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if run.returncode != 0:
            sys.stdout.write(run.stdout[-4000:])
            die("cachepack unpack failed (exit %d)" % run.returncode)
        keys = os.path.join(args.cache, KEYS)
        if os.path.isfile(keys):
            shutil.copyfile(keys, os.path.join(scratch, KEYS))
        text = manifest_text(scratch, header)
        with open(os.path.join(scratch, MANIFEST), "w", encoding="utf-8") as f:
            f.write(text)
        count = len(text.splitlines()) - 1
        if old == text and not differences(target, old):
            print("content_assets: %s unchanged (%d files)" % (target, count))
            return
        retired = None
        if os.path.isdir(target):
            retired = target + ".old.%d" % os.getpid()
            os.rename(target, retired)
        os.rename(scratch, target)
        if retired:
            shutil.rmtree(retired)
        print("content_assets: wrote %s (%d files)" % (target, count))
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


if __name__ == "__main__":
    main()
