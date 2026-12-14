"""--unchanged-stamp FILE: skip a generator run whose inputs did not move.

The editor's Submit build runs two python generators before it packs
(tools/pack_revconfig_init.py, the pack folder; tools/worldmap_regen.py, the
world map), and most Submits (a script body, a spawn row) change nothing either
reads: a second of python each on Windows for nothing. With --unchanged-stamp
the run records every file it opened or stat'ed, every folder it listed and
every path it asked about, as the tree stood when it began; the next run with
the same arguments is skipped when each is as recorded. The racy rule
(docs/PACK_REVCONFIG.md): sizes and full-resolution mtimes compared for
inequality, and a file whose mtime is not 2 s older than the recording is never
trusted by them: the run happens.

The check is made twice, alike: here, and in C by the Submit driver
(src/torirspack/torirspack_submit.c, `torirspack submit`), which skips starting
python at all when the stamp holds. A change to the format changes both.

    F <size> <mtime ns> <path>      a regular file opened or stat'ed (-1 -1: absent)
    D <fnv64 of the sorted names joined by NUL, or -> <path>   a folder listed
    E <0 absent | 1 file | 2 folder> <path>                    a path asked about
"""
import os

STAMP_HEADER = "pack-revconfig-stamp 1"
RACY_NS = 2000000000


class Reads:
    def __init__(self):
        self.files = set()
        self.dirs = set()
        self.asked = set()


def dir_names(path):
    try:
        return "\0".join(sorted(os.listdir(path)))
    except OSError:
        return None


def hash_text(text):
    h = 1469598103934665603
    for b in text.encode("utf-8", "surrogateescape"):
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def track_reads(reads):
    """Wrap open, os.stat, os.listdir, os.scandir and os.path.isfile/isdir/exists.
    A stat of a regular file is a read of it: worldmap_regen.py takes a square
    whose inputs kept their size and mtime as unchanged without opening them,
    and the next run must see them move."""
    import builtins
    import stat as stat_
    real_open, real_listdir, real_scandir, real_stat = builtins.open, os.listdir, os.scandir, os.stat
    real_isfile, real_isdir, real_exists = os.path.isfile, os.path.isdir, os.path.exists

    def open_(file, mode="r", *a, **k):
        if isinstance(file, (str, bytes, os.PathLike)) and not any(c in mode for c in "wax+"):
            reads.files.add(os.path.abspath(os.fsdecode(file)))
        return real_open(file, mode, *a, **k)

    def stat_f(path, *a, **k):
        st = real_stat(path, *a, **k)
        if isinstance(path, (str, bytes, os.PathLike)) and stat_.S_ISREG(st.st_mode):
            reads.files.add(os.path.abspath(os.fsdecode(path)))
        return st

    def listdir_(path="."):
        reads.dirs.add(os.path.abspath(os.fsdecode(path)))
        return real_listdir(path)

    def scandir_(path="."):
        reads.dirs.add(os.path.abspath(os.fsdecode(path)))
        return real_scandir(path)

    def asked(real):
        def f(path):
            if isinstance(path, (str, bytes, os.PathLike)):
                reads.asked.add(os.path.abspath(os.fsdecode(path)))
            return real(path)
        return f

    builtins.open, os.listdir, os.scandir, os.stat = open_, listdir_, scandir_, stat_f
    os.path.isfile, os.path.isdir, os.path.exists = (asked(real_isfile), asked(real_isdir),
                                                      asked(real_exists))


def _kind(path):
    return 2 if os.path.isdir(path) else 1 if os.path.isfile(path) else 0


def stamp_text(argv, reads, began, leave_out=()):
    """The stamp of a run that read `reads`; `leave_out`: paths that are the
    run's own memo, not its inputs (worldmap_regen.py's --state)."""
    skip = set(os.path.abspath(p) for p in leave_out)
    lines = ["%s %d %s" % (STAMP_HEADER, began, "\x1f".join(argv))]
    for path in sorted(reads.files - skip):
        try:
            st = os.stat(path)
            lines.append("F %d %d %s" % (st.st_size, st.st_mtime_ns, path))
        except OSError:
            lines.append("F -1 -1 %s" % path)
    for path in sorted(reads.dirs - skip):
        names = dir_names(path)
        lines.append("D %s %s" % ("-" if names is None else "%016x" % (hash_text(names)), path))
    for path in sorted(reads.asked - skip):
        lines.append("E %d %s" % (_kind(path), path))
    return "\n".join(lines) + "\n"


def unchanged(path, argv):
    """True when every input the stamp at `path` recorded is as it was, and
    none was racy."""
    try:
        with open(path, encoding="utf-8", errors="surrogateescape") as fh:
            lines = fh.read().split("\n")
    except OSError:
        return False
    head = lines[0].split(" ", 3) if lines else []
    if len(head) < 4 or " ".join(head[:2]) != STAMP_HEADER or head[3] != "\x1f".join(argv):
        return False
    began = int(head[2])
    for line in lines[1:]:
        if not line:
            continue
        kind, rest = line[0], line[2:]
        if kind == "F":
            size, mtime, p = rest.split(" ", 2)
            try:
                st = os.stat(p)
            except OSError:
                if size != "-1":
                    return False
                continue
            if (str(st.st_size) != size or str(st.st_mtime_ns) != mtime
                    or int(mtime) + RACY_NS >= began):
                return False
        elif kind == "D":
            h, p = rest.split(" ", 1)
            names = dir_names(p)
            if ("-" if names is None else "%016x" % hash_text(names)) != h:
                return False
        elif kind == "E":
            k, p = rest.split(" ", 1)
            if str(_kind(p)) != k:
                return False
        else:
            return False
    return True


def run(argv, generate, tool, leave_out=()):
    """`generate(rest)` under --unchanged-stamp FILE when argv holds one (the
    stamp's own two words are not part of the arguments it records); plain
    `generate(argv)` when it does not."""
    import sys
    import time
    if "--unchanged-stamp" not in argv:
        return generate(argv)
    at = argv.index("--unchanged-stamp")
    if at + 1 >= len(argv):
        print("%s: --unchanged-stamp needs a file" % tool, file=sys.stderr)
        return 2
    stamp = argv[at + 1]
    rest = argv[:at] + argv[at + 2:]
    if unchanged(stamp, rest):
        print("%s: nothing it reads moved since %s: left as it is" % (tool, stamp))
        return 0
    began = time.time_ns()
    reads = Reads()
    track_reads(reads)
    rc = generate(rest)
    if rc == 0:
        text = stamp_text(rest, reads, began, tuple(leave_out) + (stamp,))
        os.makedirs(os.path.dirname(os.path.abspath(stamp)), exist_ok=True)
        with open(stamp + ".tmp", "w", encoding="utf-8", errors="surrogateescape") as fh:
            fh.write(text)
        os.replace(stamp + ".tmp", stamp)
    else:
        try:
            os.remove(stamp)
        except OSError:
            pass
    return rc
