# waitlog.sh LABEL PATTERN: poll the editor's log until a line matches (15 min max)
for i in $(seq 1 60); do
  out=$(timeout 120 python3 /mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk10/editor/drive.py $1 raw log '{}' 2>/dev/null)
  if echo "$out" | grep -qiE "$2"; then echo "$out" | grep -iE "submit|stated twice|fail|live|built|generation|apply" | tail -12; exit 0; fi
  sleep 15
done
echo TIMEOUT; echo "$out" | tail -8
