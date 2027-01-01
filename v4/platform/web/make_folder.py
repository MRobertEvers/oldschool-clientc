#!/usr/bin/env python3
"""Makes of v4's page a folder that any web server can give out, under any address, beside another client's page.

  make -C v4/platform/web -j3 page
  python3 v4/platform/web/make_folder.py FOLDER [--manifest manifests/manifest_osrs243.ini]
  python3 make_folder.py PACKAGE/build-web/v4 --package PACKAGE --page PAGE --manifest manifests/manifest_latest.ini

FOLDER/index.html     goes on to the game: the same host's /ws is the world, and the browser keeps this client's files
                      in a database of its own (torirs-v4), so that it and the other page never read each other's
FOLDER/game/          the page, with what serve.py would answer as files: boot, files/manifests, files/revconfig,
                      files/script (without the tests)
With --package, the folder of a whole world (tools/deploy/build_package.py), the last three are links into that
package: the page goes by its manifest and its revconfig, also after the next deploy.
It writes a new folder, or one that it made before.
"""
import argparse, json, os, shutil, sys

import serve

START = """<!DOCTYPE html>
<meta charset="utf-8">
<title>ToriRS v4</title>
<script>
  const world = location.origin.replace(/^http/, 'ws') + '/ws';
  location.replace('game/index.html?manifest=%s&idb=torirs-v4&ws=' + encodeURIComponent(world) + location.search.replace(/^[?]/, '&'));
</script>
"""
LEFT_OUT = ("tests", "quest_driver", "__pycache__")


def main():
    ask = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ask.add_argument("folder")
    ask.add_argument("--manifest", default="manifests/manifest_osrs243.ini")
    ask.add_argument("--package")
    ask.add_argument("--page", default=os.path.join(serve.ROOT, "v4", "build", "web", "page"))
    said = ask.parse_args()
    page = os.path.abspath(said.page)
    if said.package:
        serve.ROOT = os.path.abspath(said.package)
    folder, mark = os.path.abspath(said.folder), os.path.join(os.path.abspath(said.folder), "game", "boot")
    if not os.path.isfile(os.path.join(page, "torirs4.js")):
        sys.exit("make_folder: there is no page yet: make -C v4/platform/web -j3 page")
    if os.path.exists(folder):
        if os.listdir(folder) and not os.path.isfile(mark):
            sys.exit("make_folder: %s holds something that this script did not make" % folder)
        shutil.rmtree(folder)
    shutil.copytree(page, os.path.join(folder, "game"))
    named = serve.boot_files(said.manifest)
    if not named:
        sys.exit("make_folder: no manifest " + said.manifest)
    files = os.path.join(folder, "game", "files")
    os.makedirs(files)
    if said.package:
        for name in ("manifests", "revconfig", "script"):
            os.symlink(os.path.relpath(os.path.join(serve.ROOT, name), os.path.realpath(files)), os.path.join(files, name))
    else:
        for path in named:
            to = os.path.join(files, path)
            os.makedirs(os.path.dirname(to), exist_ok=True)
            shutil.copyfile(os.path.join(serve.ROOT, path), to)
        shutil.copytree(os.path.join(serve.ROOT, "script"), os.path.join(files, "script"),
                        ignore=shutil.ignore_patterns(*LEFT_OUT))
    with open(mark, "w", encoding="utf-8") as f:
        json.dump(named, f)
    with open(os.path.join(folder, "index.html"), "w", encoding="utf-8") as f:
        f.write(START % said.manifest)
    print("%s: the page, and %d files that %s names" % (folder, len(named), said.manifest))


main()
