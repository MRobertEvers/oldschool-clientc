# lg.sh <target> [grep]: show a check-maped test log
f=~/mi-pk11/src/build_mipk11_opt/check_maped/t_$1.log
if [ -n "$2" ]; then grep -n -E "$2" $f | head -60; else tail -60 $f; fi
