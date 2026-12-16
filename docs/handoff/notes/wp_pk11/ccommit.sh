set -e
cd ~/mi-pk11/OSRS-Content; export GIT_AUTHOR_NAME='Matt Evers' GIT_AUTHOR_EMAIL='mrobertevers@gmail.com' GIT_COMMITTER_NAME='Matt Evers' GIT_COMMITTER_EMAIL='mrobertevers@gmail.com'
git status --porcelain | grep -v '^??' | grep -v '^ D' 
E=osrs-content/server/scripts/osrs1/general/configs/unused.enum
git add -u -- . ":!$E"
git ls-files --others --exclude-standard -z | xargs -0 git add --
git commit -q -F - <<'MSG'
One id table per world and type: pack/<world>/<type>.pack

Every world (osrs243, torirs, torirs_extras, osrs1) has one id table per
type in its own pack folder, the LostCity pack/<type>.pack way, and each
restates every name the world packs: the revision's pins (formerly
configs/<rev>/all.<type>.compack), the revision's server-only names
(formerly pack/osrs243/<type>.names) and the world's own (formerly
configs/<world>/<type>.names), in that order, so every id is the one the
old layered tables gave it (tools/world_tables.py checks old against new:
0 differences). The stat and category tables are restated per world;
osrs1's world.ini [names] now names pack/osrs1/<ns>.pack.

Gone: configs/<rev>/all.<type>.compack, pack/*/<type>.names,
configs/<world>/<type>.names, the generated pack/<world>/tables/ and
server/scripts/osrs1/_tables/. meta.ini lists the worlds ([worlds] list),
which the editor's allocator and check_world_files read. Layouts
regenerated: both cache lines name the one table (9 = npc @ npc.pack).

Made by tools/world_tables.py apply --step tables.

Co-Authored-By: Claude <noreply@anthropic.com>
MSG
git add -- $E
git commit -q -F - <<'MSG'
osrs1 enum_680 states its stats by name

osrs1's stat table is now in its own pack folder (pack/osrs1/stat.pack),
where cachepack reads it, so the organized unpack spells a stat by name:
enum_680's 23 keys say attack ... hunter, not 0 ... 22. The packed bytes
are the same.

Co-Authored-By: Claude <noreply@anthropic.com>
MSG
git log --oneline -3
git status --porcelain | head
