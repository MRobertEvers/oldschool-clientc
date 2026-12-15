import os, re, sys
sys.path.insert(0, os.path.dirname(__file__))
F = sys.argv[1]; content = sys.argv[2]
cur = None; items = []
for line in open(F):
    if line.startswith("== "): cur = line.split()[1]
    m = re.search(r"no record: (\S+) \((\S+?):\d+, id (\S+)\)", line)
    if m and cur == "osrs243": items.append((m.group(2).split("/")[-1].split(".")[0], m.group(1), m.group(3)))
print(len(items), "osrs243 names without record (shown, max 40/type)")
