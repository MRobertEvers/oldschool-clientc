# Phase 3, owner `views` (docs/archive/2026-10/MAPED_IMPLEMENTATION.md section 1).
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS and the content paths are defined: rule lines here name no
# such variable (it would expand empty), recipes use them freely.
#
# No source hook for the server half: torirsmaped/torirs_maped_view.c is
# compiled INTO torirsmaped/torirs_maped.c (an #include at its end, like the
# catalog), so every link line that names torirs_maped.c carries SPAWN_VIEW,
# the camera keys and STATE_VIEW_SELF. Never add it to a link line.

# The viewer window's toolbar, per-view state and camera publish/follow, in
# the client.
MAPED_CLIENT_SRCS += editor/editor_view.c
# The shared view state (one key, one writer path; editor.c's sessions each
# hold a link) and the collision layers' rasters and tile inspector, both
# App-free so test-editor-view-state drives them alone.
MAPED_CLIENT_SRCS += editor/editor_view_state.c editor/editor_collision_view.c
# What the World view draws of the collision layers (fills, edges, dots in
# tile-corner coordinates), App-free for the same reason.
MAPED_CLIENT_SRCS += editor/editor_collision_draw.c
# Its App glue (EditorView_App*): a unit of the App layer, so the core above
# names no App (tools/appc_map.py check).
MAPED_CLIENT_SRCS += app/app_editor_view.c
# The Tile panel: the collision inspector as a dockable panel, over the
# App's inspector (editor_ui.h tile_inspect / tile_action).
MAPED_CLIENT_SRCS += editor/panels/edpanel_tile.c
# The daemon binds SPAWN_VIEW to the launch service's `view` verb. The client
# already links launch_sessions.c (src/makefile SRCS).
MAPED_SERVER_SRCS += platform/launch_sessions.c
# The loopback front door (listening socket + per-connection transport): the
# daemon's reactor, and the embedded server's on-demand socket that a
# popped-out panel window dials (torirs_maped_net.h).
MAPED_SERVER_SRCS += torirsmaped/torirs_maped_net.c
MAPED_CLIENT_SRCS += torirsmaped/torirs_maped_net.c

# Three connections on one embedded ToriRSMapEd, each a real client session
# (struct Editor) with its own EditorView: one stroke, three byte-identical
# mirrors equal to the authority, one undo for the whole stroke; three
# different cameras published under each connection's key, follow, the
# throttle, key ownership, follow selection, a departing connection taking its
# camera with it; the thin toolbar on the real chrome model; SPAWN_VIEW frame
# by frame; the camera text; the launch service's `view` verb under a fake
# spawner; then the DAEMON's SPAWN_VIEW end to end, a script standing in for
# the client. m50_50 is copied under $(OBJ_DIR)/tmp/views; the content tree is
# read only. Links the client's objects minus main.o, as test-edit-world does.
# The daemon binds port 0 and says its port in a --port-file (no fixed port).
# On Windows the daemon is started without fork and the stand-in client is
# platform/test/sh_script_exe.c's program beside the script (test_posix.h).
.PHONY: test-editor-views
test-editor-views: $(if $(CHECK_MAPED_PREBUILT),,torirsmaped)
	mkdir -p $(OBJ_DIR)
	$(MAKE) $(MAPED_TEST_CLIENT)
	$(CC) $(CFLAGS) $(MAPED_TEST_REV_CFLAGS) -o $(OBJ_DIR)/views_embed_test \
		torirsmaped/test/views_embed_test.c \
		$(MAPED_TEST_CLIENT_LINK) $(MAPED_TEST_LDFLAGS)
	$(if $(filter Windows_NT,$(OS)),$(CC) -O2 -o $(OBJ_DIR)/sh_script_exe.exe platform/test/sh_script_exe.c)
	rm -rf $(OBJ_DIR)/tmp/views
	mkdir -p $(OBJ_DIR)/tmp/views
	./$(OBJ_DIR)/views_embed_test $(EDITOR_CONTENT_DIR) $(abspath $(OBJ_DIR)/tmp/views) \
		$(abspath $(OBJ_DIR)/torirsmaped$(PLATFORM_EXE_SUFFIX)) $(abspath ../manifests/manifest_$(OSRS_REV)_mapeditor.ini) \
		$(if $(filter Windows_NT,$(OS)),$(abspath $(OBJ_DIR))/sh_script_exe.exe)

EDITOR_TREE_TESTS += test-editor-views

# The web half: what ?editor_view=1&maped=...&group=N boots as (the same
# command line the launch service starts natively) and the URL "spawn view"
# opens, lifted out of the shipped torirs_host.js. Node only.
.PHONY: test-editor-views-web
test-editor-views-web:
	node web/test/editor_view_test.js

test-editor: test-editor-views-web

# The shared view state and the collision layers, headless: the view-state
# field, the level and roof masks, the link's one writer and its throttle
# (a stub relay), a raster against direct collision_map queries over walls,
# locs, floor and projectile blockers stamped with collision_map.c, and the
# tile inspector on a wall, a tree and a bridge column; then the drawing
# geometry (one line per edge, runs meet only at corners, one fill per
# tile, fills and runs only on one plane). No content, no
# cache: runs on Windows. Asserts on whatever OPT says.
.PHONY: test-editor-view-state
test-editor-view-state:
	mkdir -p $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/editor_view_state_test $(TORIMEM_SRCS) \
		editor/test/editor_view_state_test.c editor/editor_view_state.c editor/editor_collision_view.c \
		world/map/collision_map.c features/features.c -lm
	./$(OBJ_DIR)/editor_view_state_test
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/editor_collision_draw_test \
		editor/test/editor_collision_draw_test.c editor/editor_collision_draw.c -lm
	./$(OBJ_DIR)/editor_collision_draw_test

EDITOR_TREE_TESTS += test-editor-view-state
