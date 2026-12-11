#!/usr/bin/env python3
"""A small test server for Old School's launch build (revision 1, Feb 2013).

    tools/os1_dummy_server/os1_dummy_server.py [--port N] [--cache DIR]
        [--script login|all] [--ticks N] [--log FILE] [--ready-file FILE]

Python 3, stdlib only. Its behavioural model is LostCity's Engine2007
(src/network/os1): it serves JS5 from cache.osrs1 (the 255/255 master index
included), takes the login block (RSA with the throwaway key below, then the
XTEA body), keys ISAAC from the client's seed, and brings one player in at
Lumbridge with Engine2007's burst -- REBUILD_NORMAL with the map keys, the
top-level interface and its subs, stats, run energy and weight, a game
message -- then a PLAYER_INFO and an NPC_INFO every 600 ms: the local player,
one other player standing beside it, and one npc walking back and forth.
Every client packet is logged by name (the opcode table is
3rd/rsprot/spec/tables/osrs1.ini's [client] section).

Every server packet here is encoded by hand from the rev-1 client's reader
(LostCity's refactor, jagex3/client/Client.java) and, where Engine2007 has an
encoder, its encoder -- not from 3rd/rsprot, so what it writes is an
independent statement of the layouts the client's codecs read. `--script all`
emits each packet it implements once, after the burst (EMIT_ALL below), so a
test can see every one framed and decoded.

The RSA key is a throwaway generated for this tool; its public half is what
manifests/manifest_osrs1.ini and the e2e test give the client.
"""

import argparse
import bz2
import json
import os
import socket
import struct
import sys
import threading
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import js5_cache_verify  # noqa: E402  (dat2 sector walk + container length)

# The throwaway login key (1024-bit, e = 65537).
RSA_MOD = int(
    "9c9504b9378b918e8dba9a3cf1fe6efe983d6c42524c50f21ae00e26a25539521f89cc97"
    "5689c3dee408cc640da0c187f13afa1d87181a1e50d93ab4f74205d650840a2a60e3d429"
    "f54ace13ec25ea57bcfb9ac4c08a123f6550e7b1512ba7094b6b73d76de469c2ed2a6c31"
    "7e068b0d134aaa015b46bfad2e45be52a5b6fc53", 16)
RSA_EXP = 0x10001
RSA_PRIV = int(
    "54f5e6a2392959c967cda073013b752e5f9cb469280e90bd4d27d585d0ff3d22fa49e2e1"
    "1aeb9584136752bfd7452abd807ee7c7adcdbe1e44f01992a7b70342f28bf196d0d1d4cc"
    "991052f52baaf9763fbce6485982304fd1de9ee512ad1f74e670e4b80e054be6c90abcd9"
    "674d3c7d806c46a2d317993d64f2a68b1cdf1941", 16)

# Lumbridge, level 0.
SPAWN_X, SPAWN_Z, SPAWN_LEVEL = 3222, 3218, 0
LOCAL_PID = 1
OTHER_PID = 2
NPC_SLOT = 5
NPC_TYPE = 1  # "Man"

LOG = sys.stdout


def log(msg):
    LOG.write(msg + "\n")
    LOG.flush()


# --- ISAAC (the client's, net/isaac.c; Java's) -------------------------------

M32 = 0xFFFFFFFF


class Isaac:
    def __init__(self, seed):
        self.rsl = [0] * 256
        self.mem = [0] * 256
        self.a = self.b = self.c = 0
        for i, s in enumerate(seed):
            self.rsl[i] = s & M32
        self._init()

    @staticmethod
    def _mix(v):
        a, b, c, d, e, f, g, h = v
        a ^= (b << 11) & M32; d = (d + a) & M32; b = (b + c) & M32
        b ^= c >> 2; e = (e + b) & M32; c = (c + d) & M32
        c ^= (d << 8) & M32; f = (f + c) & M32; d = (d + e) & M32
        d ^= e >> 16; g = (g + d) & M32; e = (e + f) & M32
        e ^= (f << 10) & M32; h = (h + e) & M32; f = (f + g) & M32
        f ^= g >> 4; a = (a + f) & M32; g = (g + h) & M32
        g ^= (h << 8) & M32; b = (b + g) & M32; h = (h + a) & M32
        h ^= a >> 9; c = (c + h) & M32; a = (a + b) & M32
        return [a, b, c, d, e, f, g, h]

    def _init(self):
        v = [0x9E3779B9] * 8
        for _ in range(4):
            v = self._mix(v)
        for src in (self.rsl, None):
            arr = src if src is not None else self.mem
            for i in range(0, 256, 8):
                v = [(v[j] + arr[i + j]) & M32 for j in range(8)]
                v = self._mix(v)
                for j in range(8):
                    self.mem[i + j] = v[j]
        self._scramble()
        self.count = 256

    def _scramble(self):
        self.c = (self.c + 1) & M32
        self.b = (self.b + self.c) & M32
        for i in range(256):
            x = self.mem[i]
            k = i & 3
            if k == 0:
                self.a ^= (self.a << 13) & M32
            elif k == 1:
                self.a ^= self.a >> 6
            elif k == 2:
                self.a ^= (self.a << 2) & M32
            else:
                self.a ^= self.a >> 16
            self.a = (self.a + self.mem[(i + 128) & 0xFF]) & M32
            y = (self.mem[(x >> 2) & 0xFF] + self.a + self.b) & M32
            self.mem[i] = y
            self.b = (self.mem[(y >> 10) & 0xFF] + x) & M32
            self.rsl[i] = self.b

    def next(self):
        if self.count == 0:
            self._scramble()
            self.count = 256
        self.count -= 1
        return self.rsl[self.count]


# --- XTEA (Packet.tinyenc / tinydec) ----------------------------------------

def xtea_decrypt(data, key):
    out = bytearray(data)
    for blk in range(len(out) // 8):
        o = blk * 8
        v0, v1 = struct.unpack_from(">II", out, o)
        delta = 0x9E3779B9
        s = (delta * 32) & M32
        for _ in range(32):
            t = ((((v0 << 4) & M32) ^ (v0 >> 5)) + v0) & M32
            v1 = (v1 - (t ^ ((s + (key[(s >> 11) & 3] & M32)) & M32))) & M32
            s = (s - delta) & M32
            t = ((((v1 << 4) & M32) ^ (v1 >> 5)) + v1) & M32
            v0 = (v0 - (t ^ ((s + (key[s & 3] & M32)) & M32))) & M32
        struct.pack_into(">II", out, o, v0, v1)
    return bytes(out)


# --- buffers ----------------------------------------------------------------

class Out:
    """Server-side writer; method names are the Java client's READERS, so each
    encoder reads as the mirror of the handler it feeds."""

    def __init__(self):
        self.b = bytearray()

    def p1(self, v): self.b.append(v & 0xFF)
    def p1_add(self, v): self.b.append((v + 128) & 0xFF)      # g1_alt1
    def p1_neg(self, v): self.b.append((-v) & 0xFF)           # g1_alt2
    def p1_sub(self, v): self.b.append((128 - v) & 0xFF)      # g1_alt3
    def p2(self, v): self.b += bytes([(v >> 8) & 0xFF, v & 0xFF])
    def p2_le(self, v): self.b += bytes([v & 0xFF, (v >> 8) & 0xFF])                 # g2_alt1
    def p2_add(self, v): self.b += bytes([(v >> 8) & 0xFF, (v + 128) & 0xFF])        # g2_alt2
    def p2_le_add(self, v): self.b += bytes([(v + 128) & 0xFF, (v >> 8) & 0xFF])     # g2_alt3
    def p3(self, v): self.b += bytes([(v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF])
    def p4(self, v): self.b += struct.pack(">I", v & M32)
    def p4_le(self, v): self.b += struct.pack("<I", v & M32)                         # g4_alt1
    def p4_me(self, v): self.b += bytes([(v >> 8) & 0xFF, v & 0xFF, (v >> 24) & 0xFF, (v >> 16) & 0xFF])  # g4_alt2
    def p4_ime(self, v): self.b += bytes([(v >> 16) & 0xFF, (v >> 24) & 0xFF, v & 0xFF, (v >> 8) & 0xFF])  # g4_alt3
    def pjstr(self, s): self.b += s.encode("cp1252") + b"\x00"
    def pdata(self, d): self.b += d


class Bits:
    def __init__(self):
        self.b = bytearray()
        self.pos = 0

    def put(self, n, v):
        for i in range(n - 1, -1, -1):
            byte = self.pos >> 3
            if byte >= len(self.b):
                self.b.append(0)
            if (v >> i) & 1:
                self.b[byte] |= 0x80 >> (self.pos & 7)
            self.pos += 1

    def bytes(self):
        return bytes(self.b)


# --- the cache --------------------------------------------------------------

class Cache:
    def __init__(self, path):
        self.path = path
        self.dat2 = open(os.path.join(path, "main_file_cache.dat2"), "rb")
        self.index = {}
        for name in os.listdir(path):
            if name.startswith("main_file_cache.idx"):
                arch = int(name[len("main_file_cache.idx"):])
                self.index[arch] = {g: (s, sec) for g, s, sec in
                                    js5_cache_verify.read_index(os.path.join(path, name))}
        self.lock = threading.Lock()
        self.master = self._master()

    def container(self, archive, group):
        ent = self.index.get(archive, {}).get(group)
        if ent is None:
            return None
        with self.lock:
            blob = js5_cache_verify.read_group(self.dat2, archive, group, ent[0], ent[1])
        if blob is None:
            return None
        n = js5_cache_verify.container_length(blob)
        return blob[:n] if n else None

    @staticmethod
    def unpack(c):
        kind = c[0]
        clen = struct.unpack_from(">I", c, 1)[0]
        if kind == 0:
            return c[5:5 + clen]
        if kind == 1:
            return bz2.decompress(b"BZh1" + c[9:9 + clen])
        return zlib.decompress(c[9:9 + clen], 31)

    def _master(self):
        """255/255: per archive, the index container's CRC and its version
        (Js5Net: crc at j*8+5, version at j*8+9 of the response)."""
        body = Out()
        for arch in range(max(a for a in self.index if a != 255) + 1):
            c = self.container(255, arch)
            if c is None:
                body.p4(0)
                body.p4(0)
                continue
            data = self.unpack(c)
            version = struct.unpack_from(">I", data, 1)[0] if data[0] >= 6 else 0
            body.p4(zlib.crc32(c))
            body.p4(version)
        out = Out()
        out.p1(0)
        out.p4(len(body.b))
        out.pdata(body.b)
        return bytes(out.b)


# --- JS5 --------------------------------------------------------------------

def js5_response(archive, group, container, prefetch):
    """Js5GroupResponseEncoder: archive, group, the container's header, then
    its body, with a 0xFF opening every 512-byte block after the first."""
    out = bytearray([archive & 0xFF, (group >> 8) & 0xFF, group & 0xFF])
    # Engine2007 leaves the compression byte as stored for both priorities.
    del prefetch
    out.append(container[0])
    out += container[1:]
    framed = bytearray()
    for byte in out:
        # By position in the framed stream, the markers counted: 512 bytes,
        # then a 0xFF and 511 more, and so on (Js5GroupResponseEncoder).
        if framed and len(framed) % 512 == 0:
            framed.append(0xFF)
        framed.append(byte)
    return bytes(framed)


def serve_js5(conn, cache, first):
    conn.sendall(b"\x00")
    buf = bytearray(first)
    served = 0
    xor = 0
    while True:
        while len(buf) >= 4:
            op = buf[0]
            if ARGS.verbose:
                log("js5: request %s" % bytes(buf[:4]).hex())
            if op in (0, 1):
                archive = buf[1]
                group = (buf[2] << 8) | buf[3]
                if archive == 255 and group == 255:
                    data = js5_response(255, 255, cache.master, op == 0)
                else:
                    c = cache.container(archive, group)
                    if c is None:
                        log("js5: missing %d/%d" % (archive, group))
                        del buf[:4]
                        continue
                    data = js5_response(archive, group, c, op == 0)
                if xor:
                    data = bytes(b ^ xor for b in data)
                conn.sendall(data)
                served += 1
            elif op == 4:
                xor = buf[1]
            del buf[:4]
        chunk = conn.recv(65536)
        if not chunk:
            log("js5: closed after %d groups" % served)
            return
        buf += chunk


# --- the game ---------------------------------------------------------------

def load_table(path):
    server, client = {}, {}
    section = None
    for line in open(path):
        line = line.split(";")[0].strip()
        if not line:
            continue
        if line.startswith("["):
            section = line.strip("[]")
            continue
        if section not in ("server", "client") or "=" not in line:
            continue
        name, rest = [x.strip() for x in line.split("=", 1)]
        parts = rest.split()
        op = int(parts[0])
        size = {"VARU8": -1, "VARU16": -2}.get(parts[1], None)
        size = int(parts[1]) if size is None else size
        (server if section == "server" else client)[name] = (op, size)
    return server, client


def map_keys(zone_x, zone_z):
    keys = {}
    for e in json.load(open(os.path.join(ARGS.cache, "xteas.json"))):
        keys[e["mapsquare"]] = e["key"]
    out = []
    # rebuildPacket: x-major over the squares the 13-zone window touches.
    for mx in range((zone_x - 6) // 8, (zone_x + 6) // 8 + 1):
        for mz in range((zone_z - 6) // 8, (zone_z + 6) // 8 + 1):
            out.append(keys.get((mx << 8) | mz, [0, 0, 0, 0]))
    return out


def enc_rebuild_normal(x, z, level):
    """REBUILD_NORMAL: g2 local z, g2_alt1 local x, the keys (4 x g4_alt2
    each), g1_alt2 level, g2 zone x, g2_alt3 zone z (RebuildNormalEncoder)."""
    zx, zz = x >> 3, z >> 3
    o = Out()
    o.p2(z - ((zz - 6) << 3))
    o.p2_le(x - ((zx - 6) << 3))
    for key in map_keys(zx, zz):
        for k in key:
            o.p4_me(k)
    o.p1_neg(level)
    o.p2(zx)
    o.p2_le_add(zz)
    return o.b


def appearance(name, combat):
    """ClientPlayer.setAppearance, natural order."""
    a = Out()
    a.p1(0)      # gender
    a.p1(0xFF)   # skull: -1
    a.p1(0xFF)   # prayer: -1
    # Engine2007's body: head/cape/neck/weapon empty, then kits 0x100+.
    for w in (0, 0, 0, 0, 0x100 + 18, 0, 0x100 + 26, 0x100 + 36, 0x100 + 0, 0x100 + 33, 0x100 + 42, 0x100 + 10):
        if w == 0:
            a.p1(0)
        else:
            a.p2(w)
    for _ in range(5):
        a.p1(0)
    for anim in (808, 823, 819, 820, 821, 822, 824):
        a.p2(anim)
    a.pjstr(name)
    a.p1(combat)
    a.p2(33)
    return bytes(a.b)


def player_ext_appearance(o, name, combat):
    blob = appearance(name, combat)
    o.p1(0x2)                       # mask: appearance
    o.p1_sub(len(blob))             # g1_alt3
    o.pdata(blob[::-1])             # gdata_alt1: last byte first


def enc_player_info(tick):
    """getPlayerPosLocal / OldVis / NewVis, then the extended blocks."""
    bits = Bits()
    ext = Out()
    if tick == 0:
        bits.put(1, 1)
        bits.put(2, 0)              # extended only: the local appearance
        bits.put(8, 0)              # nobody tracked yet
        bits.put(11, OTHER_PID)     # a newcomer, two tiles east
        bits.put(5, 0)              # dz
        bits.put(3, 6)              # facing
        bits.put(5, 2)              # dx
        bits.put(1, 1)              # jump
        bits.put(1, 1)              # extended
        bits.put(11, 2047)          # the extended blocks follow
        player_ext_appearance(ext, "os1test", 3)
        player_ext_appearance(ext, "other", 12)
    else:
        bits.put(1, 0)              # local: no change
        bits.put(8, 1)              # one tracked
        if tick % 5 == 0:
            bits.put(1, 1)
            bits.put(2, 0)          # extended only: a say
            bits.put(11, 2047)
            ext.p1(0x1)
            ext.pjstr("tick %d" % tick)
        else:
            bits.put(1, 0)
    return bits.bytes() + bytes(ext.b)


def enc_npc_info(tick):
    """getNpcPosOldVis / NewVis (slot 15, facing 3, dz 5, ext 1, jump 1,
    type 14, dx 5)."""
    bits = Bits()
    if tick == 0:
        bits.put(8, 0)
        bits.put(15, NPC_SLOT)
        bits.put(3, 0)
        bits.put(5, (-3) & 31)      # three tiles south
        bits.put(1, 0)
        bits.put(1, 1)
        bits.put(14, NPC_TYPE)
        bits.put(5, (-2) & 31)      # two tiles west
    else:
        bits.put(8, 1)
        bits.put(1, 1)
        bits.put(2, 1)              # walk
        step = (tick - 1) % 8
        bits.put(3, 4 if step < 4 else 3)
        bits.put(1, 0)
    return bits.bytes()


def enc_if_opensub(parent, child, sub, kind):
    """IF_OPENSUB: g1_alt2 type, g2_alt2 sub, g4_alt1 parent<<16|child."""
    o = Out()
    o.p1_neg(kind)
    o.p2_add(sub)
    o.p4_le((parent << 16) | child)
    return o.b


def enc_update_stat(stat, level, xp):
    o = Out()
    o.p1_add(level)
    o.p1_add(stat)
    o.p4(xp)
    return o.b


def burst():
    """What Engine2007 sends to bring the player in (World.addPlayer)."""
    out = []
    out.append(("REBUILD_NORMAL", enc_rebuild_normal(SPAWN_X, SPAWN_Z, SPAWN_LEVEL)))
    o = Out(); o.p2_le(548); out.append(("IF_OPENTOP", o.b))
    for child, sub in ((65, 137), (67, 320), (68, 274), (69, 149), (70, 387),
                       (71, 271), (72, 192), (73, 589), (74, 550), (75, 551),
                       (76, 182), (77, 261), (78, 464), (79, 239)):
        out.append(("IF_OPENSUB", enc_if_opensub(548, child, sub, 1)))
    for stat in range(21):
        out.append(("UPDATE_STAT", enc_update_stat(stat, 10 if stat == 3 else 1, 1154 if stat == 3 else 0)))
    o = Out(); o.p1(100); out.append(("UPDATE_RUNENERGY", o.b))
    o = Out(); o.p2(0); out.append(("UPDATE_RUNWEIGHT", o.b))
    o = Out(); o.p1(0); o.p1(0); out.append(("CHAT_FILTER_SETTINGS", o.b))
    o = Out(); o.pjstr("Welcome to RuneScape."); out.append(("MESSAGE_GAME", o.b))
    return out


def emit_all():
    """Every other packet this server encodes, once (the client's readers)."""
    out = []
    def pkt(name, fn):
        o = Out(); fn(o); out.append((name, o.b))
    pkt("VARP_SMALL", lambda o: (o.p2_le(173), o.p1_sub(1)))                 # g2_alt1, g1b_alt3
    pkt("VARP_LARGE", lambda o: (o.p2_le_add(281), o.p4(1000)))              # g2_alt3, g4
    pkt("IF_SETTEXT", lambda o: (o.pjstr("osrs1"), o.p4_ime((548 << 16) | 1)))  # gjstr, g4_alt3
    pkt("IF_SETHIDE", lambda o: (o.p4_le((548 << 16) | 2), o.p1_sub(1)))     # g4_alt1, g1_alt3
    pkt("IF_CLOSESUB", lambda o: o.p4((548 << 16) | 79))                     # g4
    pkt("UPDATE_REBOOT_TIMER", lambda o: o.p2_add(0))                        # g2_alt2
    pkt("MINIMAP_TOGGLE", lambda o: o.p1(0))
    pkt("CAM_SHAKE", lambda o: (o.p1(0), o.p1(0), o.p1(0), o.p1(0)))
    pkt("CAM_RESET", lambda o: None)
    pkt("RESET_ANIMS", lambda o: None)
    pkt("TRIGGER_ONDIALOGABORT", lambda o: None)
    pkt("VARP_SYNC", lambda o: None)
    pkt("UNSET_MAP_FLAG", lambda o: None)
    pkt("FRIENDLIST_LOADED", lambda o: None)
    pkt("SYNTH_SOUND", lambda o: (o.p2(2266), o.p1(1), o.p2(0)))             # g2, g1, g2
    pkt("MIDI_SONG", lambda o: o.p2_le(76))                                  # g2_alt1
    pkt("MIDI_JINGLE", lambda o: (o.p2_add(10), o.p1(0), o.p1(0), o.p1(0)))  # g2_alt2, g3_alt2
    pkt("LAST_LOGIN_INFO", lambda o: o.p4_le(0x7F000001))                    # g4_alt1
    # Type 1 (an npc) reads g2 and leaves the rest of the six bytes unread.
    pkt("HINT_ARROW", lambda o: (o.p1(1), o.p2(NPC_SLOT), o.pdata(bytes(3))))
    pkt("UPDATE_ZONE_PARTIAL_FOLLOWS", lambda o: (o.p1(56), o.p1_sub(48)))   # x g1, z g1_alt3
    pkt("OBJ_ADD", lambda o: (o.p1_add(0x00), o.p2_add(1), o.p2_le_add(995)))  # pos g1_alt1, count g2_alt2, id g2_alt3
    pkt("UNKNOWN_141", lambda o: o.pdata(bytes(6)))
    pkt("UPDATE_UID192", lambda o: o.pdata(bytes(28)))
    pkt("TELEPORT", lambda o: (o.p1_neg(50), o.p1_add(54), o.p1_sub(0)))     # z g1_alt2, x g1_alt1, level<<1|jump g1_alt3
    return out


class Session:
    def __init__(self, conn, server_table, client_table):
        self.conn = conn
        self.server = server_table
        self.client = {op: (name, size) for name, (op, size) in client_table.items()}
        self.lock = threading.Lock()
        self.alive = True
        self.sent = {}

    def send(self, name, body):
        op, size = self.server[name]
        frame = bytearray([(op + self.isaac_out.next()) & 0xFF])
        if size == -1:
            frame.append(len(body))
        elif size == -2:
            frame += struct.pack(">H", len(body))
        else:
            assert len(body) == size, "%s: %d bytes for a %d-byte prot" % (name, len(body), size)
        frame += body
        with self.lock:
            self.conn.sendall(bytes(frame))
        self.sent[name] = self.sent.get(name, 0) + 1
        log("server -> %s (%d) %d bytes" % (name, op, len(body)))

    def login(self, first):
        """Client.loginPoll from the server's side."""
        self.conn.sendall(b"\x00")
        buf = bytearray(first)

        def need(n):
            while len(buf) < n:
                chunk = self.conn.recv(65536)
                if not chunk:
                    raise EOFError("closed during login")
                buf.extend(chunk)

        need(3)
        opcode = buf[0]
        length = (buf[1] << 8) | buf[2]
        need(3 + length)
        block = bytes(buf[3:3 + length])
        rest = bytes(buf[3 + length:])
        revision = struct.unpack_from(">I", block, 0)[0]
        rsalen = struct.unpack_from(">H", block, 4)[0]
        cipher = int.from_bytes(block[6:6 + rsalen], "big", signed=True)
        plain = pow(cipher, RSA_PRIV, RSA_MOD)
        rsa = plain.to_bytes((plain.bit_length() + 7) // 8, "big")
        if not rsa or rsa[0] != 10:
            log("login: bad RSA block (magic %r)" % (rsa[:1],))
            self.conn.sendall(b"\x0a")
            return False
        seed = list(struct.unpack_from(">4i", rsa, 1))
        password = rsa[1 + 16 + 8:].split(b"\x00")[0].decode("cp1252")
        body = xtea_decrypt(block[6 + rsalen:], [s & M32 for s in seed])
        username = body.split(b"\x00")[0].decode("cp1252")
        p = len(username) + 1
        lowmem = body[p]
        crcs = struct.unpack_from(">16I", body, p + 1 + 24)
        log("login: op=%d revision=%d user=%r pass=%d chars lowmem=%d seed=%s crcs=%s"
            % (opcode, revision, username, len(password), lowmem, seed, list(crcs)))
        self.isaac_in = Isaac(seed)
        self.isaac_out = Isaac([(s + 50) & M32 for s in seed])
        if revision != 1:
            self.conn.sendall(b"\x06")
            return False
        # 2, staffmodlevel, playermod, the slot, members.
        self.conn.sendall(bytes([2, 0, 0, LOCAL_PID >> 8, LOCAL_PID & 0xFF, 1]))
        self.inbuf = bytearray(rest)
        return True

    def reader(self):
        buf = self.inbuf
        while self.alive:
            while buf:
                # The cipher steps once per opcode, however many reads the
                # packet behind it takes to arrive.
                op = (buf[0] - self.isaac_in_next_cached()) & 0xFF
                name, size = self.client.get(op, ("UNKNOWN_%d" % op, None))
                head = 1
                if size is None:
                    log("client -> unknown opcode %d: stream lost" % op)
                    self.alive = False
                    return
                if size == -1:
                    if len(buf) < 2:
                        break
                    size = buf[1]
                    head = 2
                elif size == -2:
                    if len(buf) < 3:
                        break
                    size = (buf[1] << 8) | buf[2]
                    head = 3
                if len(buf) < head + size:
                    break
                payload = bytes(buf[head:head + size])
                del buf[:head + size]
                self.cached = None
                log("client -> %s (%d) %s" % (name, op, decode_client(name, payload)))
            chunk = b""
            try:
                chunk = self.conn.recv(65536)
            except OSError:
                pass
            if not chunk:
                self.alive = False
                log("client: closed")
                return
            buf += chunk

    cached = None

    def isaac_in_next_cached(self):
        if self.cached is None:
            self.cached = self.isaac_in.next()
        return self.cached


def decode_client(name, p):
    if name in ("MOVE_GAMECLICK", "MOVE_OPCLICK", "MOVE_MINIMAPCLICK"):
        n = (len(p) - (14 if name == "MOVE_MINIMAPCLICK" else 0) - 5) // 2
        o = 2 * n
        z = (p[o + 1] << 8) | ((p[o] - 128) & 0xFF)   # g2_alt3
        run = p[o + 2]
        x = (p[o + 3] << 8) | p[o + 4]
        return "start=(%d,%d) waypoints=%d run=%d" % (x, z, n, run)
    if name in ("CLIENT_CHEAT", "RESUME_P_STRINGDIALOG", "RESUME_P_NAMEDIALOG"):
        return repr(p.split(b"\x00")[0].decode("cp1252", "replace"))
    return p.hex()


def serve_game(conn, first, server_table, client_table):
    s = Session(conn, server_table, client_table)
    if not s.login(first):
        return
    t = threading.Thread(target=s.reader, daemon=True)
    t.start()
    for name, body in burst():
        s.send(name, body)
    tick = 0
    while s.alive and (ARGS.ticks <= 0 or tick < ARGS.ticks):
        s.send("PLAYER_INFO", enc_player_info(tick))
        s.send("NPC_INFO", enc_npc_info(tick))
        if tick == 2 and ARGS.script == "all":
            for name, body in emit_all():
                s.send(name, body)
        tick += 1
        time.sleep(0.6)
    if s.alive and ARGS.ticks > 0:
        s.send("LOGOUT", b"")
        time.sleep(0.5)
    log("game: %d ticks; sent %s" % (tick, json.dumps(s.sent, sort_keys=True)))
    s.alive = False


def handle(conn, cache, server_table, client_table):
    try:
        first = conn.recv(65536)
        if not first:
            return
        if first[0] == 15:
            while len(first) < 5:
                first += conn.recv(65536)
            revision = struct.unpack_from(">I", first, 1)[0]
            log("js5: handshake revision %d (%d bytes)" % (revision, len(first)))
            if revision != 1:
                conn.sendall(b"\x06")
                return
            serve_js5(conn, cache, first[5:])
        elif first[0] == 14:
            serve_game(conn, first[1:], server_table, client_table)
        else:
            log("connection: unknown first byte %d" % first[0])
    except (EOFError, ConnectionError, OSError) as e:
        log("connection: %s" % e)
    finally:
        conn.close()


def main():
    global ARGS, LOG
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=43594, help="0 picks a free port")
    ap.add_argument("--cache", default=os.path.join(ROOT, "cache.osrs1"))
    ap.add_argument("--table", default=os.path.join(ROOT, "3rd/rsprot/spec/tables/osrs1.ini"))
    ap.add_argument("--script", choices=("login", "all"), default="login")
    ap.add_argument("--ticks", type=int, default=0, help="0 = run until the client leaves")
    ap.add_argument("--log", default=None)
    ap.add_argument("--verbose", action="store_true", help="log every JS5 request")
    ap.add_argument("--ready-file", default=None, help="write the bound port here once listening")
    ARGS = ap.parse_args()
    if ARGS.log:
        LOG = open(ARGS.log, "w")
    server_table, client_table = load_table(ARGS.table)
    cache = Cache(ARGS.cache)
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("127.0.0.1", ARGS.port))
    sock.listen(8)
    port = sock.getsockname()[1]
    log("os1 dummy server on 127.0.0.1:%d (cache %s, script %s)" % (port, ARGS.cache, ARGS.script))
    if ARGS.ready_file:
        with open(ARGS.ready_file + ".tmp", "w") as f:
            f.write(str(port))
        os.replace(ARGS.ready_file + ".tmp", ARGS.ready_file)
    while True:
        conn, _ = sock.accept()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        threading.Thread(target=handle, args=(conn, cache, server_table, client_table), daemon=True).start()


if __name__ == "__main__":
    main()
