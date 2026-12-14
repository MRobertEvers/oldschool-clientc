"""The Submit driver's two checks held to their python twins.

    python3 tools/test_unchanged_stamp.py <torirspack> <content tree>

1. `torirspack stamp-unchanged` (C, torirspack_submit.c) and
   tools/unchanged_stamp.py agree on a stamp: held when nothing moved, not
   held when a file's bytes, size or mtime moved, a folder's names moved, a
   path asked about appeared, the arguments differ, or an input is racy.
2. `torirspack world-args <tree> <world> pack|scripts` prints what
   `tools/revconfig_new.py make-args` prints, for every world of the tree.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS)
import revconfig_new  # noqa: E402
import unchanged_stamp  # noqa: E402

FAILED = []


def check(ok, what):
    print("%s: %s" % ("ok" if ok else "FAIL", what))
    if not ok:
        FAILED.append(what)


def c_holds(exe, stamp, argv):
    return subprocess.run([exe, "stamp-unchanged", stamp] + argv).returncode == 0


def main(argv):
    exe, content = os.path.abspath(argv[0]), argv[1]
    scratch = tempfile.mkdtemp(prefix="unchanged_stamp_")
    try:
        tree = os.path.join(scratch, "tree")
        os.makedirs(os.path.join(tree, "sub"))
        files = [os.path.join(tree, "a.txt"), os.path.join(tree, "sub", "b.txt"),
                 os.path.join(tree, "only_stated.txt")]
        for i, path in enumerate(files):
            with open(path, "w") as f:
                f.write("x" * (10 + i))
        old = time.time() - 60
        for path in files:
            os.utime(path, (old, old))
        stamp = os.path.join(scratch, "gen.stamp")
        args = ["--tree", tree, "--x"]

        def generate(rest):
            with open(files[0]) as f:
                f.read()
            os.stat(files[2])
            os.listdir(os.path.join(tree, "sub"))
            os.path.isfile(os.path.join(tree, "made_later.txt"))
            return 0

        def run():
            # A fresh wrapper per run, as each generator is a fresh process.
            import builtins
            saved = (builtins.open, os.listdir, os.scandir, os.stat, os.path.isfile, os.path.isdir,
                     os.path.exists)
            try:
                return unchanged_stamp.run(args + ["--unchanged-stamp", stamp], generate, "test")
            finally:
                (builtins.open, os.listdir, os.scandir, os.stat, os.path.isfile, os.path.isdir,
                 os.path.exists) = saved

        check(run() == 0, "the generator ran and wrote its stamp")
        py = unchanged_stamp.unchanged(stamp, args)
        check(py, "python: the stamp holds when nothing moved")
        check(c_holds(exe, stamp, args) == py, "C agrees: holds")
        check(not c_holds(exe, stamp, args + ["--y"]), "C: other arguments do not hold")

        def moved(what, change, undo):
            change()
            py = unchanged_stamp.unchanged(stamp, args)
            c = c_holds(exe, stamp, args)
            check(not py and not c, "%s: neither holds (python %s, C %s)" % (what, py, c))
            undo()
            check(unchanged_stamp.unchanged(stamp, args) and c_holds(exe, stamp, args),
                  "%s put back: both hold again" % what)

        def write(path, text, when):
            with open(path, "w") as f:
                f.write(text)
            os.utime(path, (when, when))

        moved("a read file's size", lambda: write(files[0], "y" * 11, old), lambda: write(files[0], "x" * 10, old))
        moved("a read file's mtime", lambda: os.utime(files[0], (old + 1, old + 1)),
              lambda: os.utime(files[0], (old, old)))
        moved("a stat'ed file's size", lambda: write(files[2], "z", old), lambda: write(files[2], "x" * 12, old))
        made = os.path.join(tree, "sub", "c.txt")
        moved("a listed folder's names", lambda: write(made, "c", old), lambda: os.remove(made))
        later = os.path.join(tree, "made_later.txt")
        moved("a path asked about", lambda: write(later, "l", old), lambda: os.remove(later))
        # Racy: an input saved within 2 s of the run is never trusted by stat.
        now = time.time()
        os.utime(files[0], (now, now))
        check(run() == 0, "a run over a racy input")
        check(not unchanged_stamp.unchanged(stamp, args) and not c_holds(exe, stamp, args),
              "a racy input: neither holds")
        os.utime(files[0], (old, old))
        check(run() == 0 and unchanged_stamp.unchanged(stamp, args) and c_holds(exe, stamp, args),
              "rerun with the input settled: both hold")

        for world in revconfig_new.worlds(content):
            if revconfig_new.is_labelled(world):
                continue
            for what in ("pack", "scripts"):
                want = " ".join(revconfig_new.make_args(os.path.abspath(content), world, what))
                got = subprocess.run([exe, "world-args", os.path.abspath(content), world, what],
                                     capture_output=True, text=True)
                same = got.returncode == 0 and got.stdout.strip() == want.strip()
                check(same, "world-args %s %s is make-args'" % (world, what))
                if not same:
                    print("  python: %s\n  C:      %s %s" % (want, got.stdout.strip(), got.stderr.strip()))
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    print("%d check(s) failed" % len(FAILED) if FAILED else "every check passed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
