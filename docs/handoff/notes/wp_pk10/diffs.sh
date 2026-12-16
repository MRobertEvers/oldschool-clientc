cd ~/mi-pk10/OSRS-Content/osrs-content
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk10
SHOW=50 python3 $S/measure.py . torirs torirs_extras | grep -E "^        " | while read n a b; do
  a=${a%:*}; b=${b%:*}
  echo "=== $n   $a  vs  $b"
  diff <(N=200 python3 $S/blocks.py . <(echo "$n $b") | tail -n +2 | grep -v '^    $') <(N=200 python3 $S/blocks.py . <(echo "$n $a") | tail -n +2 | grep -v '^    $') | head -12
done
grep -c . configs/torirs/enum.names configs/torirs_extras/enum.names; grep -c "^\[" configs/torirs/torirslive.enum configs/torirs_extras/summoning.enum scripts/seasonal/halloween2026/torirs/halloween2026.varp
grep -n "generated" pack/torirs/dbrow.packsources | head -3
