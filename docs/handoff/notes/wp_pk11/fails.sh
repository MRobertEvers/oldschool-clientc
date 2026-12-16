# fails.sh [targets]: first failure lines of each failing check-maped log
D=~/mi-pk11/src/build_mipk11_opt/check_maped
for t in ${*:-$(awk '$2=="UNEXPECTED"{print $1}' $D/results.tsv 2>/dev/null)}; do
  echo "=== $t"; grep -m6 -E "FAIL|rror|Assert|ssert|refus|does not load|No such|Traceback" $D/t_$t.log | cut -c1-260
done
