cd ~/mi-pk10/OSRS-Content/osrs-content
ls pack/torirs | head -80
echo ---
grep -rn "except(" pack/ | head -20
echo ---
for w in osrs1 osrs243 torirs torirs_extras; do echo "== $w"; ls pack/$w/*.packsources | wc -l; cat pack/$w/2_configs.client.pack 2>/dev/null | head -40; done
