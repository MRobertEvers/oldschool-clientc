# start.sh LABEL MANIFEST: an agent-driven editor on a copy of the content (WSL, offscreen)
L=$1; M=$2
SC=$HOME/mi-pk10/build/pk10agent/agent_$L
mkdir -p $SC
cd $HOME/mi-pk10
export TORIRS_EDITOR_LAYOUT=$SC/editor_layout.ini TORIRS_EDITOR_HOTKEYS=$SC/editor_hotkeys.ini \
  TORIRS_EDITOR_PREFS=$SC/editor_prefs.ini TORIRS_EDITOR_RECENT=$SC/editor_recent.ini TORIRS_PREFS=$SC/preferences.ini
export SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-offscreen}
python3 tools/agent/torirs_agent.py start $M --content $HOME/mi-pk10/build/pk10agent/content/repo/osrs-content \
  --exe src/torirs_mipk10 --window 1600x900 --port-file $SC/agent.port --wait 300
