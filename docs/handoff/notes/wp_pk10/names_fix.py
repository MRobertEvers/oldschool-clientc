import os
os.remove("configs/torirs/enum.names")
p = "configs/torirs_extras/enum.names"
t = open(p, encoding="utf-8").read()
t = t.replace("\n// torirs's names (configs/torirs/enum.names): keep in step by hand\n", "\n")
t = t.replace("\n// The cache's enums this world states again, whole, with stat 24 (Summoning)\n", "\n")
t = t.replace("// A world has one table per namespace, so torirs's names come first, copied.\n", "// A world has one table per namespace, so torirs's names come first, copied\n// (torirs states no enum of its own).\n")
while "\n\n\n" in t: t = t.replace("\n\n\n", "\n\n")
open(p, "w", encoding="utf-8", newline="\n").write(t.rstrip("\n") + "\n")
