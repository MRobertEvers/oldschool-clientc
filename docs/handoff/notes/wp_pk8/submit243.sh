# submit243.sh LABEL GEN [PREV]: torirspack submit --world osrs243 into ~/mi-pk/build/pk8/LABEL/pair/GEN
set -u
R=$HOME/mi-pk; T=$R/OSRS-Content/osrs-content; B=$R/src/build_mipk5_opt; D=$R/build/pk8/$1
mkdir -p $D/pair
s=$(date +%s.%N)
$B/torirspack submit --content $T --world osrs243 --pair-out $D/pair/$2 ${3:+--pair-previous $D/pair/$3} \
  --session $D --scripts $D/scripts --repo $R --seed ${SEED:-$R/build/servcache/osrs243} --cache-base $R/cache.osrs243 --sscompile $B/sscompile > $D/submit_$2.log 2>&1
echo "submit rc=$? in $(echo "$(date +%s.%N) - $s" | bc) s"; tail -5 $D/submit_$2.log
