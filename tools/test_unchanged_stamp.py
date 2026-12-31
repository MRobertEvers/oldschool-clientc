"""The Submit driver's two checks held to their python twins.

    python3 tools/test_unchanged_stamp.py <torirspack> <content tree>

1. `torirspack stamp-unchanged` (C, torirspack_submit.c) and
   tools/unchanged_stamp.py agree on a stamp: held when nothing moved, not
   held when a file's bytes, size or mtime moved, a folder's names moved, a
   path asked about appeared, the arguments differ, or an input is racy.
2. `torirspack world-args <tree> <world> scripts` prints what
   `tools/revconfig_new.py make-args <world> scripts` prints, for every world
   of the tree (nothing regenerates a world's pack folder, so there is no
   `pack` half).
3. `torirspack reads-unchanged` (a Submit's "no change" over a pair build's
   `<state>.reads`): the same when nothing moved; moved when a read file's
   size or mtime moved, a file it found absent appears, or a racy read's
   bytes moved under the same size and mtime. Units files of version 3 and 2
   are both read, and `torirspack dump-reads` prints them.
4. `torirspack compiler-reads <path>`: a world's id table
   (pack/<world>/<type>.pack) and the script inputs are read by sscompile, so
   a trusted Submit listing one compiles again; an index layout is not.
"""
import struct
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


def fnv64(data):
    h = 1469598103934665603
    for b in data:
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def file_stamp(path):
    """What cp_prevbuild notes as a file's mtime: FILETIME ticks on Windows,
    ns since the epoch elsewhere."""
    ns = os.stat(path).st_mtime_ns
    return ns // 100 + 116444736000000000 if os.name == "nt" else ns


def units_file(path, reads, version=3):
    """A units file of one session unit holding `reads`: (kind, found, size,
    stamp, racy, content, path) each."""
    body = b""
    last = b""
    total = 0
    for kind, found, size, stamp, racy, content, name in reads:
        name = name.replace("\\", "/").encode()
        total += len(name) + 1
        if version == 3:
            shared = 0
            while shared < min(len(name), len(last)) and name[shared] == last[shared]:
                shared += 1
            body += struct.pack("<BBBBHH", kind, found, racy, 0, shared, len(name) - shared)
            body += struct.pack("<qQ", size, stamp)
            if racy:
                body += struct.pack("<Q", content)
            body += name[shared:]
        else:
            body += struct.pack("<iiii", kind, found, len(name), racy)
            body += struct.pack("<qQQ", size, stamp, content) + name
        last = name
    head = struct.pack("<5i", 0, 0, 0, -1, len(reads))
    with open(path, "wb") as f:
        if version == 3:
            f.write(b"TRPUNIT3" + struct.pack("<IQ", 1, total) + head + body)
        else:
            f.write(b"TRPUNIT2" + struct.pack("<I", 1) + head + body)


def reads_unchanged(exe, scratch):
    folder = os.path.join(scratch, "reads")
    os.makedirs(folder)
    settled = os.path.join(folder, "settled.txt")
    racy = os.path.join(folder, "racy.txt")
    absent = os.path.join(folder, "absent.txt")
    with open(settled, "wb") as f:
        f.write(b"settled bytes")
    old = time.time() - 60
    os.utime(settled, (old, old))
    with open(racy, "wb") as f:
        f.write(b"racy bytes")

    def note(path, is_racy):
        with open(path, "rb") as f:
            data = f.read()
        return (0, 1, len(data), file_stamp(path), 1 if is_racy else 0, fnv64(data) if is_racy else 0, path)

    units = os.path.join(scratch, "pack.state.reads")

    def same():
        got = subprocess.run([exe, "reads-unchanged", units], capture_output=True, text=True)
        return got.returncode == 0, got.stdout.strip()

    for version in (3, 2):
        reads = [note(settled, False), note(racy, True), (0, 0, 0, 0, 0, 0, absent)]
        units_file(units, reads, version)
        ok, said = same()
        check(ok, "reads v%d: the same when nothing moved (%s)" % (version, said))
        dump = subprocess.run([exe, "dump-reads", units], capture_output=True, text=True)
        check(dump.returncode == 0 and dump.stdout.count(" found ") == 2 and "absent" in dump.stdout
              and settled.replace("\\", "/") in dump.stdout, "dump-reads prints a v%d file" % version)
    # a settled file's mtime, then its size
    os.utime(settled, (old + 1, old + 1))
    ok, said = same()
    check(not ok and "settled.txt" in said, "reads: a file's mtime moved (%s)" % said)
    os.utime(settled, (old, old))
    with open(settled, "wb") as f:
        f.write(b"settled bytes, longer")
    os.utime(settled, (old, old))
    ok, said = same()
    check(not ok and "settled.txt" in said, "reads: a file's size moved (%s)" % said)
    with open(settled, "wb") as f:
        f.write(b"settled bytes")
    os.utime(settled, (old, old))
    check(same()[0], "reads: put back, the same again")
    # a file it found absent appears
    with open(absent, "wb") as f:
        f.write(b"new")
    ok, said = same()
    check(not ok and "absent.txt" in said, "reads: a file read as absent appeared (%s)" % said)
    os.remove(absent)
    # racy: other bytes of the same size under the same mtime
    st = os.stat(racy)
    with open(racy, "wb") as f:
        f.write(b"RACY BYTES")
    os.utime(racy, ns=(st.st_atime_ns, st.st_mtime_ns))
    ok, said = same()
    check(not ok and "racy.txt" in said, "reads: a racy read's bytes moved under its size and mtime (%s)" % said)


def compiler_reads(exe):
    """4. `torirspack compiler-reads`: what a trusted Submit compiles the
    scripts again for. A world's id table numbers every symbol (deleting a
    name moves each server-only id after it); its index layouts do not."""
    def reads(path):
        return subprocess.run([exe, "compiler-reads", path], capture_output=True).returncode == 0
    for path in ("osrs-content/pack/torirs/varp.pack", "osrs-content/pack/osrs243/dbrow.pack",
                 "pack/torirs_extras/enum.pack", "scripts/x/torirs/y.rs2", "pack/torirs/varp.packsources"):
        check(reads(path), "compiler-reads: %s" % path)
    for path in ("osrs-content/pack/torirs/2_configs.server.pack", "pack/torirs/5_maps.pack",
                 "gamevals/osrs243/gamevals.filepack", "models/osrs243/x.ob2", "pack/torirs/obj.packsources"):
        check(not reads(path), "compiler-reads: not %s" % path)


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

        reads_unchanged(exe, scratch)
        compiler_reads(exe)

        for world in revconfig_new.worlds(content):
            if revconfig_new.is_labelled(world):
                continue
            for what in ("scripts",):
                want = " ".join(revconfig_new.make_args(os.path.abspath(content), world, what))
                got = subprocess.run([exe, "world-args", os.path.abspath(content), world, what],
                                     capture_output=True, text=True)
                same = got.returncode == 0 and got.stdout.strip() == want.strip()
                check(same, "world-args %s %s is make-args'" % (world, what))
                if not same:
                    print("  python: %s\n  C:      %s %s" % (want, got.stdout.strip(), got.stderr.strip()))
            got = subprocess.run([exe, "world-args", os.path.abspath(content), world, "pack"],
                                 capture_output=True, text=True)
            check(got.returncode != 0, "world-args %s pack is refused (no generator's arguments)" % world)
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    print("%d check(s) failed" % len(FAILED) if FAILED else "every check passed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
