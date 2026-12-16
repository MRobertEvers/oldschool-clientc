cd ~/mi-pk12/OSRS-Content/osrs-content
for f in $(git ls-files configs/torirs configs/torirs_extras | grep -vE "names$|\.pack$|cohort|\.revision|\.md$|\.tsv$"); do echo "$f $(grep -c '^\[' $f) $(grep '^\[' $f | head -12 | tr '\n' ' ')"; done
git ls-files configs/torirs_extras | grep cohort | sed -E 's/.*cohort_(.*)\..*/\1/' | sort -u | wc -l
git ls-files configs/torirs_extras | grep -v cohort | tail -22
head -12 scripts/bosses/boss_queen_black_dragon/torirs_extras/rs2012.npc scripts/bosses/boss_queen_black_dragon/torirs_extras/rs2012.loc scripts/bosses/boss_queen_black_dragon/torirs_extras/rs2012.obj scripts/bosses/boss_queen_black_dragon/torirs_extras/rs2012.inv
grep -h '^\[' scripts/bosses/boss_queen_black_dragon/torirs_extras/rs2012.npc | head -80 | tr '\n' ' '; grep -h '^\[' scripts/bosses/boss_queen_black_dragon/torirs_extras/rs2012.obj | tr '\n' ' ' | head -c 1500
cat scripts/areas/edited/torirs/m73_56.spawn scripts/areas/area_thistlewick/torirs/thistle.spawn scripts/seasonal/halloween2026/torirs/halloween2026.spawn | head -50
head -12 scripts/quests/quest_thistlewick/torirs/thistle_den.rs2 scripts/quests/quest_thistlewick/torirs/quest_thistlewick.rs2
cat scripts/seasonal/osrs243/README.md; git ls-files scripts/seasonal/osrs243 scripts/holidayevents | head -60; git ls-files scripts/bosses | cut -d/ -f5 | sort | uniq -c; git ls-files | grep -i tormented | head; git ls-files scripts/skill_prayer/osrs243
grep -l "hw26" -r server/scripts/osrs243 --include=*.* | head
