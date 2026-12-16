# agent_start8.sh LABEL: an agent-driven editor on the osrs243 manifest (a labelled revision session) on the
# private tree ~/mi-pk/build/pk8agent/content (WSL, offscreen)
L=$1
SC=$HOME/mi-pk/build/pk8agent/agent_$L
mkdir -p $SC
cd $HOME/mi-pk
export TORIRS_EDITOR_LAYOUT=$SC/editor_layout.ini TORIRS_EDITOR_HOTKEYS=$SC/editor_hotkeys.ini \
  TORIRS_EDITOR_PREFS=$SC/editor_prefs.ini TORIRS_EDITOR_RECENT=$SC/editor_recent.ini TORIRS_PREFS=$SC/preferences.ini
export SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-offscreen}
python3 tools/agent/torirs_agent.py start manifests/manifest_osrs243_mapeditor.ini --content $HOME/mi-pk/build/pk8agent/content/repo/osrs-content \
  --exe src/torirs_mipk5 --window 1600x900 --port-file $SC/agent.port --wait 600
