# oldport.sh: the test-port findings tools as they were (code 2aca7022cb) on the content before organize (60953c828f).
cd $HOME/pk9old; T=$HOME/pk9old/OSRS-Content/osrs-content; L=$HOME/mi-pk9/build/oldport; mkdir -p $L
run() { n=$1; shift; timeout 900 "$@" > $L/$n.log 2>&1; echo "$n rc=$? | $(grep -v '^\s*$' $L/$n.log | tail -2 | tr '\n' ' ' | cut -c1-250)"; }
run ss_unresolved python3 tools/ss_unresolved.py --src $T/server/scripts/osrs243 --pack $T/pack/osrs243 --pack $T/configs/osrs243 --check
run port_constant_diff python3 tools/port_constant_diff.py --tree $T --check
run port_category_crawl python3 tools/port_category_crawl.py --tree $T --check -v
run port_config_diff python3 tools/port_config_diff.py --tree $T --check -v
run check_summoning_isolation python3 tools/check_summoning_isolation.py --tree $T --check
