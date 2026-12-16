# decode.sh CACHE OUT: cachepack unpack of loc,npc,obj into OUT (an empty scratch tree)
R=$HOME/mi-pk; rm -rf $2; mkdir -p $2
$R/3rd/rscache/tools/cachepack/cachepack unpack --cache $1 --rev osrs243 --src $2 --types loc,npc,obj > $2.log 2>&1; echo "decode $1 rc=$?"
