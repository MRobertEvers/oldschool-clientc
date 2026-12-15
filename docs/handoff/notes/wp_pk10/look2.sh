cd ~/mi-pk10/OSRS-Content/osrs-content
SHOW=20 python3 /mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk10/measure.py . torirs_extras | grep enum_68
echo; grep -n "enum_3504\|enum_108\b\|enum_680\|enum_681\|enum_255\b\|enum_1497\|enum_1505\|enum_5917\|hw26\|content_restriction_temp_1\|prayer_general2" configs/torirs/*.names configs/torirs_extras/*.names pack/torirs/tables/* pack/torirs_extras/tables/* 2>/dev/null | head -40
echo; find . -name ".revision" | head; echo; find . -name "*.parked.*" -o -name "*.generated.*" | head
echo; grep -l "generated\|parked" pack/*/*.packsources | head
echo; grep -n "names\s*=\|^\[sources\]" pack/*/pack_revconfig_*.ini pack/*/server_revconfig_*.ini | head -20
