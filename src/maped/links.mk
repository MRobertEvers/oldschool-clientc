# Editor links and jump to definition (design "Editor links and jump to
# definition"): torirsmaped/torirs_maped_links.c is what a world compiles
# (ToriRSMapEd_CompileSetLoad: the one function the "packs list every file"
# change rewrites) and the lookups over it -- triggers ranked as the engine
# resolves them, config entries, spawn rows, what is at a tile, where Add
# trigger writes, and Make this world's copy. Pure: it reads the tree and
# writes nothing. The client asks the editor server for it (the Triggers panel's Links,
# the link hotkeys, the agent API's links verbs in agent/agent_verbs_links.c).
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR and CFLAGS exist: rule lines here name no such variable, recipes
# use them freely.
# The lookups are compiled INTO torirsmaped/torirs_maped.c with their wire half
# (torirs_maped_links_wire.c: REQ_LINKS), so they run in the editor server and
# every link line that names torirs_maped.c carries them; the client asks.
MAPED_CLIENT_SRCS += agent/agent_verbs_links.c torirsmaped/torirs_maped_links_codec.c

# The links over the real content tree, READ ONLY (worlds osrs243, torirs and
# torirs_extras): each world's compile set, the trigger ranking (tanner, a
# closed door, thistle_elder), the record files outside configs/ folders
# (halloween2026_cast.npc), every Add trigger rule with a real entity; then a
# synthetic tree written under $(OBJ_DIR)/tmp/editor_links for the tiers and
# the shadowing, and a scratch copy of part of the tree there for Make this
# world's copy; and the external editor's command line (editor_open_cmd.h:
# presets, {col}, quoting, the WSL decision).
.PHONY: test-editor-links
test-editor-links:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/editor_links_test torirsmaped/torirs_maped_links.c \
		$(TORIMEM_SRCS) editor/editor_records.c editor/editor_alloc.c $(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c $(INI_SRC) \
		torirsmaped/test/links_test.c $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/editor_links
	mkdir -p $(OBJ_DIR)/tmp/editor_links
	./$(OBJ_DIR)/editor_links_test $(EDITOR_CONTENT_DIR) $(abspath $(OBJ_DIR)/tmp/editor_links)

EDITOR_TREE_TESTS += test-editor-links

# An agent session starts no program on the desktop by accident
# (editor_host.h, Editor_HostLocalHoldLaunches): a fake `code` on PATH shows
# that a person's session starts VS Code, that TORIRS_MAPED_NO_EXTERNAL_EDITOR=1
# and a client started for the agent API start nothing (a saved preference
# included) and hand the command back, and that only the external_editor
# verb's arm starts Open in editor again. Needs no tree.
.PHONY: test-editor-launch-hold
test-editor-launch-hold:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/editor_launch_hold_test $(TORIMEM_SRCS) \
		editor/editor_jm2.c editor/editor_doc.c editor/editor_cmd.c editor/editor_spawn.c \
		editor/editor_host_local.c editor/editor_records.c editor/editor_alloc.c editor/test/editor_launch_hold_test.c $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/editor_launch_hold
	mkdir -p $(OBJ_DIR)/tmp
	./$(OBJ_DIR)/editor_launch_hold_test $(abspath $(OBJ_DIR)/tmp/editor_launch_hold)
