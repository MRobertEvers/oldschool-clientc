cd ~/mi-pk11/OSRS-Content/osrs-content
for w in osrs1 osrs243 torirs torirs_extras; do echo "$w: $(ls pack/$w | grep -E '^[a-z_]+\.pack$' | tr '\n' ' ')"; done
