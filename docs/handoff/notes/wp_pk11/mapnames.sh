cd ~/mi-pk11/OSRS-Content/osrs-content/maps
for d in */; do n=$(grep -lE '^[0-9]+ [0-9]+ [0-9]+: [a-z_]' $d*.jl2 2>/dev/null | wc -l); echo "$d $n"; done
