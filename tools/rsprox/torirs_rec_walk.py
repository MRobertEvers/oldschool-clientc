#!/usr/bin/env python3
"""Walk a ToriRSServer session recording (torirs_server_recording.c: the live
server's saves/recordings/<account>/*.bin) frame by frame on an rsprot spec
table, and print the packets asked for with their payload hex; MESSAGE_GAME is
printed as text. Each line carries seconds since login and the server tick
(SERVER_TICK_END count).

For a revision rsprox-c has no decoder for (osrs243 on 2026-12-02: "Key
RevisionKey(revision=243 ...) is missing"); relabelling the header to 242 does
not work, the 243 opcodes moved. Framing is exact when the walk ends on the
file's last byte (it prints "# end at byte N of N").

    python3 tools/rsprox/torirs_rec_walk.py 3rd/rsprot/spec/tables/osrs243.ini X.bin --only MESSAGE_GAME
    python3 tools/rsprox/torirs_rec_walk.py 3rd/rsprot/spec/tables/osrs243.ini X.bin --client   # every click too
"""
import argparse
import struct
import sys


def load_table(path):
    sections = {"server": {}, "client": {}}
    cur = None
    for line in open(path, encoding="utf-8"):
        line = line.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("["):
            cur = line[1:-1]
            continue
        if cur not in sections or "=" not in line:
            continue
        name, rest = line.split("=", 1)
        parts = rest.split()
        sections[cur][int(parts[0])] = (name.strip(), parts[1])  # a later row of an opcode wins
    return sections


def varlen(buf, pos):
    v = 0
    while True:
        b = buf[pos]
        pos += 1
        v = (v << 7) | (b & 0x7F)
        if not b & 0x80:
            return v, pos


def jstr(buf, pos):
    end = buf.index(0, pos)
    return buf[pos:end].decode("latin-1"), end + 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("table")
    ap.add_argument("rec")
    ap.add_argument("--only", default="")
    ap.add_argument("--client", action="store_true", help="print every client packet")
    a = ap.parse_args()
    only = set(x for x in a.only.split(",") if x)
    tab = load_table(a.table)
    buf = open(a.rec, "rb").read()
    pos = 0
    ver, rev, sub = struct.unpack_from(">III", buf, pos)
    pos += 12
    ctype, ptype = buf[pos], buf[pos + 1]
    pos += 2
    (ts,) = struct.unpack_from(">Q", buf, pos)
    pos += 8 + 2 + 4 + 1
    host, pos = jstr(buf, pos)
    act, pos = jstr(buf, pos)
    pos += 4
    cname, pos = jstr(buf, pos)
    pos += 4
    print("# header v%d rev %d host %s activity %s client %s ts %d" % (ver, rev, host, act, cname, ts))
    ms = 0
    tick = 0
    while pos < len(buf):
        head, pos = varlen(buf, pos)
        from_server = head & 1
        ms += head >> 1
        if from_server:
            op = buf[pos]
            pos += 1
            if op >= 0x80:
                op = ((op & 0x7F) << 8) | buf[pos]
                pos += 1
            if op == 0xFF:
                (n,) = struct.unpack_from(">H", buf, pos)
                pos += 2 + n
                print("%7.1f t%-5d S RECONNECT" % (ms / 1000, tick))
                continue
            name, size = tab["server"][op]
        else:
            op = buf[pos]
            pos += 1
            name, size = tab["client"][op]
        if size == "VARU8":
            n = buf[pos]
            pos += 1
        elif size == "VARU16":
            (n,) = struct.unpack_from(">H", buf, pos)
            pos += 2
        else:
            n = int(size)
        payload = buf[pos:pos + n]
        pos += n
        if name == "SERVER_TICK_END":
            tick += 1
            continue
        show = (name in only) or (not only and (not from_server and a.client))
        if name == "MESSAGE_GAME" and (not only or name in only):
            text = payload.decode("latin-1")
            print("%7.1f t%-5d S MESSAGE_GAME %r" % (ms / 1000, tick, text))
            continue
        if show:
            print("%7.1f t%-5d %s %s %s" % (ms / 1000, tick, "S" if from_server else "C", name, payload.hex()))
    print("# end at byte %d of %d, %d ticks" % (pos, len(buf), tick))


if __name__ == "__main__":
    main()
