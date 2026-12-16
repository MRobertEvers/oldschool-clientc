cd ~/mi-pk12/OSRS-Content/osrs-content
for f in server/scripts/torirs_extras/curses/configs/curses.varp configs/torirs_extras/curses.varp server/scripts/torirs_extras/summoning/configs/summoning.varp configs/torirs_extras/summoning.varp; do echo "== $f"; grep -nE '^\[|^//' $f | head -20; done
grep -n '^\[' configs/torirs_extras/rs2012.spotanim | cut -d: -f2 | sed -E 's/[0-9]+//g' | sort | uniq -c
grep -n '^\[' configs/torirs_extras/rs2012.seq | cut -d: -f2 | sed -E 's/[0-9]+//g' | sort | uniq -c
cd /tmp/pk12plan
echo "== refs by file (top)"; cut -f1,2 refs.tsv | sort | uniq -c | sort -rn | head -40
echo "== refs outside organize_data"; grep -v 'tools/organize_data/' refs.tsv | wc -l
echo "== hand by file"; cut -f1,2 hand.tsv | sort | uniq -c | sort -rn | head -70
grep -P '^content' hand.tsv | cut -c1-220 | head -50
