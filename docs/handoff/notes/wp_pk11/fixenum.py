import sys, re
content = sys.argv[1]
stat = {}
for l in open(content + "/pack/osrs1/stat.pack", encoding="utf-8"):
    m = re.match(r"^(\d+)=(\S+)", l.strip())
    if m: stat[int(m.group(1))] = m.group(2)
p = content + "/server/scripts/osrs1/general/configs/unused.enum"
s = open(p, encoding="utf-8", newline="").read()
a = s.index("[enum_680]\n"); b = s.find("\n[", a + 1); b = len(s) if b < 0 else b
blk = s[a:b]
new = re.sub(r"(?m)^val=(\d+),", lambda m: "val=%s," % stat[int(m.group(1))], blk)
print(sum(1 for _ in re.finditer(r"(?m)^val=\d+,", blk)), "values re-spelled")
open(p, "w", encoding="utf-8", newline="").write(s[:a] + new + s[b:])
