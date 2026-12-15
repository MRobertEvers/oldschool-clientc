d=$HOME/mi-pk11/src/build_mipk11_opt/check_maped_failures
ls -t $d | head -3
last=$d/$(ls -t $d | head -1)
ls $last
for f in $last/*; do echo "== $f"; grep -n -i "fail\|error\|refus\|cachepack:\|differ" $f | head -20; tail -12 $f; done
