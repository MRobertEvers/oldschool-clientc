# one.sh TARGET [timeout]: one test target through check-maped on the organized content; result to /tmp/pk8_one_TARGET.log
set -u
cd ~/mi-pk
t=$1; to=${2:-2700}
df -h / | tail -1
s=$(date +%s)
make -C src PLATFORM_OBJ_BASE=build_mipk5 check-maped CHECK_MAPED_ARGS="--port-base 50700 --only $t --timeout $to" > /tmp/pk8_one_$t.log 2>&1
echo "$t rc=$? in $(( $(date +%s)-s )) s"
grep "check-maped: 1 targets\|UNEXPECTED  " /tmp/pk8_one_$t.log | tail -3
grep "^$t " /tmp/pk8_one_$t.log | tail -1
