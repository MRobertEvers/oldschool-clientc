# porttools.sh: each command of test-port on ~/mi-pk9, alone; rc and tail.
cd $HOME/mi-pk9; T=$HOME/mi-pk9/OSRS-Content/osrs-content; L=$HOME/mi-pk9/build/port; mkdir -p $L
run() { n=$1; shift; timeout 900 "$@" > $L/$n.log 2>&1; echo "$n rc=$? | $(grep -v '^\s*$' $L/$n.log | tail -2 | tr '\n' ' ' | cut -c1-300)"; }
for t in test-summoning-phase5b test-summoning-phase6 test-summoning-scroll-assets test-summoning-pet-guide-assets; do run $t make -C src PLATFORM_OBJ_BASE=build_mipk9 OBJVERIFY_SKIP=1 TORIRSSERVER_CONTENT_DIR=$T $t; done
run ss_unresolved python3 tools/ss_unresolved.py --src $T/server/scripts/osrs243 --pack $T/pack/osrs243 --pack $T/configs/osrs243 --check
run port_name_diff python3 tools/port_name_diff.py --tree $T --check
run port_constant_diff python3 tools/port_constant_diff.py --tree $T --check
run port_category_crawl python3 tools/port_category_crawl.py --tree $T --check -v
run port_config_diff python3 tools/port_config_diff.py --tree $T --check -v
run port_vars_diff python3 tools/port_vars_diff.py --check
run cs2_varp_audit python3 tools/cs2_varp_audit.py --check
run port_names_diff python3 tools/port_names_diff.py --tree $T --check
run port_droptables_check python3 tools/port_droptables_check.py --tree $T --check -v
run port_summoning_ids python3 tools/port_summoning_ids.py --tree $T --check
run gen_dbindex python3 tools/gen_dbindex.py --content $T --check
run check_summoning_isolation python3 tools/check_summoning_isolation.py --tree $T --check
run ladder_import python3 tools/ladder_import.py --content $T --check
run bank_import python3 tools/bank_import.py --content $T --check
echo PORTDONE
