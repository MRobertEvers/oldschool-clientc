# agent_start.sh LABEL: an agent-driven torirs editor on a copy of the content clone (WSL, offscreen)
L=$1
SC=$HOME/mi-pk/build/pk5agent/agent_$L
mkdir -p $SC
cd $HOME/mi-pk
export TORIRS_EDITOR_LAYOUT=$SC/editor_layout.ini TORIRS_EDITOR_HOTKEYS=$SC/editor_hotkeys.ini \
  TORIRS_EDITOR_PREFS=$SC/editor_prefs.ini TORIRS_EDITOR_RECENT=$SC/editor_recent.ini TORIRS_PREFS=$SC/preferences.ini
export SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-offscreen}
python3 tools/agent/torirs_agent.py start manifests/manifest_torirs_mapeditor.ini --content $HOME/mi-pk/build/pk5agent/content/repo/osrs-content \
  --exe src/torirs_mipk5 --window 1600x900 --port-file $SC/agent.port --wait 300
