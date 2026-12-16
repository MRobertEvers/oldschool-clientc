# prep.sh: the client and editor server binaries, an extras manifest, a content copy at the pk10 content head
set -e
cd ~/mi-pk10
make -C src -j24 PLATFORM_OBJ_BASE=build_mipk10 OPT=1 PLATFORM_TARGET=torirs_mipk10 all > /tmp/pk10_client.log 2>&1 || { tail -20 /tmp/pk10_client.log; exit 1; }
make -C src -j24 PLATFORM_OBJ_BASE=build_mipk10 torirsmaped torirsserver js5-server sscompile torirspack > /tmp/pk10_maped.log 2>&1 || { tail -20 /tmp/pk10_maped.log; exit 1; }
mkdir -p build/manifests
sed 's#^client_revconfig=../revconfig/torirs/client_revconfig_torirs.ini#client_revconfig=../revconfig/torirs_extras/client_revconfig_torirs_extras.ini#' manifests/manifest_torirs_mapeditor.ini > manifests/manifest_torirs_extras_mapeditor_pk10.ini
grep -n "^client_revconfig" manifests/manifest_torirs_extras_mapeditor_pk10.ini
rm -rf build/pk10agent/content
python3 tools/agent/torirs_agent.py content build/pk10agent/content 2>&1 | tail -2
git -C build/pk10agent/content/repo log --oneline -1 2>/dev/null || ls build/pk10agent/content
