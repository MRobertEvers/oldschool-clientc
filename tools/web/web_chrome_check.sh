#!/bin/sh
# web_chrome_check.sh <repo> <web dir> <js5_server> <io_server> <out dir> <port>
#
# Serve a built web directory and run web_chrome_check.mjs against it
# (make -C src test-web-chrome). The servers run in <out dir>/run, whose
# manifest reads the pristine cache.osrs243. Ports: <port> and the next.
set -e
repo=$1
web=$2
js5_server=$3
io_server=$4
out=$5
port=$6
js5=$((port + 1))
manifest=manifests/manifest_osrs243.ini

mkdir -p "$out/run/manifests"
for d in revconfig script plugin_assets res cache.osrs243; do
    ln -sfn "$repo/$d" "$out/run/$d"
done
sed 's#^dir=.*#dir=../cache.osrs243#' "$repo/$manifest" > "$out/run/$manifest"
cd "$out/run"
"$js5_server" --cache cache.osrs243 --port $js5 --revision 243 > "$out/js5.log" 2>&1 &
js5_pid=$!
"$io_server" --manifest $manifest --root "$web" --port "$port" > "$out/io.log" 2>&1 &
io_pid=$!
trap 'kill $js5_pid $io_pid 2>/dev/null' EXIT
sleep 3
WEB_CHROME_URL=http://localhost:$port/ WEB_CHROME_JS5=ws://localhost:$js5/ WEB_CHROME_MANIFEST=$manifest \
    node "$repo/tools/web/web_chrome_check.mjs" "$out"
