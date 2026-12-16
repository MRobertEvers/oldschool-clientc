import os
os.chdir(os.path.expanduser("~/mi-pk/OSRS-Content"))
s=open('README.md',newline='').read()
def sub(a,b):
    global s; assert s.count(a)==1,a; s=s.replace(a,b)
sub("""`server/scripts/<world>/` its own scripts. A world that changes an official
   script keeps a whole copy under `server/scripts/<world>/replaces/<the official
   path below server/scripts/<rev>/>` and its list names the copy instead of the
   official file (with an `// official-hash` note of the file it was copied from);
   the official file is never edited for one world.""","""`server/scripts/<world>/` its own scripts and records. Nothing overrides
   anything: a world's lists spell out every file it needs. A world that needs a
   changed version of an official file has its own whole file at
   `server/scripts/<world>/<the same path>`, and its list names that file and not
   the official one; the official file is never edited for one world.""")
sub("a world's own scripts and records, and its copies of official scripts under `replaces/` |","a world's own scripts and records |")
open('README.md','w',newline='').write(s)
