import sys
sys.path.insert(0, sys.argv[1] + "/tools")
from pack_cache_compare import Dat2, reference_table, split
d = Dat2(sys.argv[2])
table, _ = reference_table(split(d.read(255, 2))[0])
files = table[19][1]
print("varc group 19 files:", len(files), "max", max(files), "1293 in:", 1293 in files, "1294 in:", 1294 in files)
for g, t in ((8,'enum'),(35,'mapelement'),(12,'seq'),(13,'spotanim'),(34,'struct'),(14,'varbit')):
    print(t, len(table[g][1]), max(table[g][1]))
