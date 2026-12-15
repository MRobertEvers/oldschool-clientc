cd ~/mi-pk11
C=OSRS-Content/osrs-content
for d in $C/pack/*/; do echo "== $d"; find $d -type f | sed "s#$d##" | sort | awk '{printf "%s  ", $0} END{print ""}'; done
echo; ls $C/configs/torirs_extras | sed 's/.*\.//' | sort | uniq -c
find $C/configs/torirs_extras -mindepth 1 -type d
