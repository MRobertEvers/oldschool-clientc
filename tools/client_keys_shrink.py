#!/usr/bin/env python3
"""Rewrite pack/osrs243/server_client_keys.txt from what the tree states
today, and only ever SHORTER (docs/PACK_REVCONFIG.md, "The server agrees with
the cache").

Run through `make -C src client-keys-shrink TORIRSSERVER_CONTENT_DIR=<tree>`,
which builds the pure osrs243 pair with CACHEPACK_CLIENT_KEYS_WRITE and hands
this script what the build found:

  --found  the (type, key, record) entries the tree's server sections still
           state for a key the client reads, one per line, sorted;
  --equal  the lines that only restate the cache's value (entry TAB file).

It refuses, writing nothing, when:
  - the tree states an entry the list does not have (an addition: the list
    never grows; fix the content instead);
  - any line only restates the cache's value (delete those lines first; they
    are printed with their files).
Otherwise it writes the list's header followed by the found entries, and says
how many entries left.
"""
import argparse
import sys


def entries(path):
    with open(path, encoding="utf-8") as f:
        return [ln.rstrip("\n") for ln in f if ln.strip() and not ln.startswith("//")]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--list", required=True, help="pack/osrs243/server_client_keys.txt")
    ap.add_argument("--found", required=True)
    ap.add_argument("--equal", required=True)
    args = ap.parse_args(argv)

    with open(args.list, encoding="utf-8") as f:
        lines = f.readlines()
    header = [ln for ln in lines if ln.startswith("//")]
    old = set(entries(args.list))
    found = entries(args.found)
    equal = entries(args.equal)

    added = sorted(set(found) - old)
    if added:
        print(f"client-keys-shrink: the tree states {len(added)} client key(s) the list does "
              "not have; the list only shrinks, so fix the content (the server agrees with "
              "the cache):", file=sys.stderr)
        for e in added[:50]:
            print(f"  {e}", file=sys.stderr)
        if len(added) > 50:
            print(f"  ... and {len(added) - 50} more", file=sys.stderr)
        return 1
    if equal:
        print(f"client-keys-shrink: {len(equal)} line(s) only restate the cache's value; "
              "delete them first:", file=sys.stderr)
        for e in equal[:50]:
            print(f"  {e}", file=sys.stderr)
        if len(equal) > 50:
            print(f"  ... and {len(equal) - 50} more", file=sys.stderr)
        return 1
    removed = len(old) - len(found)
    with open(args.list, "w", encoding="utf-8") as f:
        f.writelines(header)
        for e in sorted(found):
            f.write(e + "\n")
    print(f"client-keys-shrink: {len(found)} entr{'y' if len(found) == 1 else 'ies'} left, "
          f"{removed} removed ({args.list})")
    if not found:
        print("client-keys-shrink: the list is empty: delete the file and the "
              "`client_keys` line of pack/osrs243 and pack/torirs (the refusal is then "
              "absolute)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
