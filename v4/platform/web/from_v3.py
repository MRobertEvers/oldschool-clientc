#!/usr/bin/env python3
"""Takes functions and constants out of v3's page, unchanged, so that a rule is written down once.

  from_v3.py FILE.js:NAME ... > rules.js

v3's page is one large script that nobody can load for a part of it. What is taken here is pure: it asks nothing of its
page. One that is not there any more, or twice, ends the build.
"""
import os, re, sys


def take(path, name):
    with open(path, encoding="utf-8") as f:
        text = f.read()
    # A function ends at the first brace that stands as far in as it began; so does a list; a constant with its line.
    found = re.findall(r"^( *)(function %s\(.*?\n\1\}|const %s = (?:[^\n]*;|\[\n.*?\n\1\];))$" % (name, name), text, re.M | re.S)
    if len(found) != 1:
        sys.exit("from_v3.py: %d of %s in %s" % (len(found), name, path))
    indent, body = found[0]
    return "/* %s */\n%s" % (os.path.basename(path), body.replace("\n" + indent, "\n"))


print("/* Taken out of v3's page by from_v3.py: do not edit. */\n'use strict';\n")
print("\n\n".join(take(*one.rsplit(":", 1)) for one in sys.argv[1:]))
