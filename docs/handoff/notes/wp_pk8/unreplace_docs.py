import os
os.chdir(os.path.expanduser("~/mi-pk/OSRS-Content"))
def sub(p,a,b):
    s=open(p,newline='').read(); assert s.count(a)==1,(p,a,s.count(a)); open(p,'w',newline='').write(s.replace(a,b))
c='osrs-content/server/scripts/'
sub(c+'torirs/halloween2026/scripts/hw26_village.rs2',"""// The torirs world's two calls (its copy of skill_cooking/scripts/cooking.rs2,
// torirs/replaces/; the official script has neither).""","""// The torirs world's two calls (its own skill_cooking/scripts/cooking.rs2,
// which its list names; the official script has neither).""")
sub(c+'torirs_extras/rs2012_tormented_demons/scripts/rs2012_td_player_hit.rs2',"""the torirs_extras
// world's copy of it (replaces/) is the one that calls these.""","""the torirs_extras
// world's own file of it is the one that calls these.""")
sub(c+'osrs243/seasonal/README.md',"""the world keeps its own copy of the official script and
compiles it instead: a `scripts.sources` line `<official> -> <copy>`, the copy
under `server/scripts/<world>/replaces/` at the official file's path
(docs/PACK_REVCONFIG.md, "A world's copy of an official script").""","""the world keeps its own copy of the official script,
`server/scripts/<world>/<the same path>`, and its `script.packsources` names
that file and not the official one (docs/PACK_REVCONFIG.md, "A world's own
version of a script").""")
sub(c+'osrs243/seasonal/README.md',"""Take its folder out of the world's `scripts.sources` and `spawns`, and its
copies' `->` lines with it.""","""Take its files out of the world's lists (`pack/<world>/*.packsources`), and
name the official scripts again where the world's own versions called it.""")
