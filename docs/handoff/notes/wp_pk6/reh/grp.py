"""grp.py CACHE INDEX GROUP OUT: one group's decompressed bytes (dat2hash's reader)."""
import bz2, gzip, sys, zlib
sys.path.insert(0, "/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk2")
import dat2hash
cache, index, group, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
for i, g, size, data in dat2hash.groups(cache, {(index, group)}):
    kind = data[0]; n = int.from_bytes(data[1:5], "big")
    if kind == 0:
        body = data[5:5 + n]
    elif kind == 1:
        body = bz2.decompress(b"BZh1" + data[9:9 + n])
    else:
        body = gzip.decompress(data[9:9 + n])
    open(out, "wb").write(body)
    print(index, group, kind, len(body))
