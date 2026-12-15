# all_tests.sh: tests.sh, the traced serve test, then the slow tier one target at a time.
S=$(dirname "$0")
bash $S/tests.sh
bash $S/serve.sh nserve_final
bash $S/slow.sh maped-live-e2e maped-live-e2e-extras maped-live-e2e-revision maped-live-e2e-play maped-live-e2e-accounts maped-session-play
echo ALLDONE
