cd ~/mi-pk12/OSRS-Content/osrs-content
for f in $(git ls-files configs/torirs configs/torirs_extras | grep -vE "names$|\.pack$|cohort|\.revision|\.md$|\.tsv$"); do echo "$f $(grep -c '^\[' $f) $(grep '^\[' $f | head -12 | tr '\n' ' ')"; done
git ls-files configs/torirs_extras | grep cohort | sed -E 's/.*cohort_(.*)\..*/\1/' | sort -u | wc -l
git ls-files configs/torirs_extras | grep -v cohort | tail -22
head -12 configs/torirs_extras/rs2012.npc configs/torirs_extras/rs2012.loc configs/torirs_extras/rs2012.obj configs/torirs_extras/rs2012.inv
grep -h '^\[' configs/torirs_extras/rs2012.npc | head -80 | tr '\n' ' '; grep -h '^\[' configs/torirs_extras/rs2012.obj | tr '\n' ' ' | head -c 1500
cat server/scripts/torirs/areas/edited/configs/m73_56.spawn server/scripts/torirs/thistle/thistle.spawn server/scripts/torirs/halloween2026/halloween2026.spawn | head -50
head -12 server/scripts/torirs/thistle/thistle_den/scripts/thistle_den.rs2 server/scripts/torirs/thistle/quest_thistlewick/scripts/quest_thistlewick.rs2
cat server/scripts/osrs243/seasonal/README.md; git ls-files server/scripts/osrs243/seasonal server/scripts/osrs243/holidayevents | head -60; git ls-files server/scripts/osrs243/bosses | cut -d/ -f5 | sort | uniq -c; git ls-files | grep -i tormented | head; git ls-files server/scripts/osrs243/skill_prayer
grep -l "hw26" -r server/scripts/osrs243 --include=*.* | head
