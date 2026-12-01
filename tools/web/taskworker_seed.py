#!/usr/bin/env python3
"""Copy stored containers out of a dat2 cache, as the browser's database
holds them (torirs_idb.js "groups": the raw idx-record bytes), for the worker
contract's browser test (web/test/taskworker_browser.html).

  taskworker_seed.py <cache dir> <out dir> --table 4 --ids 2500,2727 --missing 2501

Writes <out>/<table>_<archive>.bin for each id and for the table's reference
table (255, table), and <out>/manifest.json naming them, the effects and the
id left out on purpose (stored nowhere: the worker must say so).
"""
import argparse
import json
import os
import struct

SECTOR = 520


def read_container(cache, table, archive):
    with open(os.path.join(cache, 'main_file_cache.idx%d' % table), 'rb') as f:
        f.seek(archive * 6)
        entry = f.read(6)
    if len(entry) < 6:
        return None
    length = (entry[0] << 16) | (entry[1] << 8) | entry[2]
    sector = (entry[3] << 16) | (entry[4] << 8) | entry[5]
    if length <= 0 or sector <= 0:
        return None
    big = archive > 0xFFFF
    head = 10 if big else 8
    out = bytearray()
    part = 0
    with open(os.path.join(cache, 'main_file_cache.dat2'), 'rb') as f:
        while len(out) < length:
            f.seek(sector * SECTOR)
            block = f.read(SECTOR)
            if big:
                aid, prt, nxt, tbl = struct.unpack('>IH', block[:6]) + (int.from_bytes(block[6:9], 'big'), block[9])
            else:
                aid, prt = struct.unpack('>HH', block[:4])
                nxt = int.from_bytes(block[4:7], 'big')
                tbl = block[7]
            if aid != archive or prt != part or tbl != table:
                raise SystemExit('sector chain mismatch at %d/%d part %d' % (table, archive, part))
            take = min(SECTOR - head, length - len(out))
            out += block[head:head + take]
            sector = nxt
            part += 1
    return bytes(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('cache')
    ap.add_argument('out')
    ap.add_argument('--table', type=int, default=4)
    ap.add_argument('--ids', required=True)
    ap.add_argument('--missing', type=int, required=True)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    ids = [int(x) for x in a.ids.split(',')]
    groups = []
    for table, archive in [(255, a.table)] + [(a.table, i) for i in ids]:
        data = read_container(a.cache, table, archive)
        if data is None:
            raise SystemExit('%d/%d is not in %s' % (table, archive, a.cache))
        name = '%d_%d.bin' % (table, archive)
        with open(os.path.join(a.out, name), 'wb') as f:
            f.write(data)
        groups.append({'table': table, 'archive': archive, 'file': name, 'bytes': len(data)})
    if read_container(a.cache, a.table, a.missing) is None:
        raise SystemExit('the missing id %d must be one the cache holds' % a.missing)
    with open(os.path.join(a.out, 'manifest.json'), 'w') as f:
        json.dump({'groups': groups, 'effects': ids, 'missing': a.missing}, f, indent=1)
    print('seeded %d group(s) into %s' % (len(groups), a.out))


if __name__ == '__main__':
    main()
