cd ~/mi-pk11/OSRS-Content/osrs-content
for w in osrs243 torirs torirs_extras; do for t in npc obj loc; do
  m=$(grep -oE '^[0-9]+=' pack/$w/$t.pack | tr -d = | sort -n | tail -1)
  echo "$w $t $m"; done; done
grep -h "wide" pack/*/pack_revconfig_*.ini
