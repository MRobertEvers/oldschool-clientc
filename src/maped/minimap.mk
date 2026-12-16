# The map editor's Minimap view (design doc "The minimap view";
# src/editor/editor_minimap.h): the client's minimap of the loaded window,
# baked without a player, following the World view, with its edits.
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS and the content paths are defined: rule lines here name no
# such variable (it would expand empty), recipes use them freely.

# The model (the well's mapping, Follow, the edits' reach sentences), the
# panel, and its App glue (the bake, the block pictures, collision in the
# pixels).
MAPED_CLIENT_SRCS += editor/editor_minimap.c editor/panels/edpanel_minimap.c app/app_editor_minimap.c

# Headless, no content, no cache (runs on Windows): the well's mapping and
# its inverse, zoom about the pointer, pan, clamp, Follow keeping the
# footprint in view and leaving a view that already holds it; the reach
# sentences each edit states before it writes, inside the panel's four
# label rows; the player-less bake of a synthetic window against a second
# bake of the same map (the game's path) and a dirty-tile redraw against a
# full rebake, through the bake functions the App's bake calls. The focus a
# minimap writes crossing the relay is test-editor-view-state's
# (test_minimap_leads).
.PHONY: test-editor-minimap
test-editor-minimap:
	mkdir -p $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/editor_minimap_test $(TORIMEM_SRCS) \
		editor/test/editor_minimap_test.c editor/editor_minimap.c world/map/minimap.c render/minimap_bake.c \
		../3rd/toridraw/toridraw_alloc.c -lm
	./$(OBJ_DIR)/editor_minimap_test

EDITOR_TREE_TESTS += test-editor-minimap

# The minimap edits as the documents they change, on an embedded ToriRSMapEd
# over a scratch tree (a revision osrs243 and a world wt): Paint floor's TILE
# in the .jm2, Place icon's shape-22 LOC in the .jl2, Recolour's colour= /
# blendcolour= and Scenery symbol's mapscene= in the world's copy of the
# record (configs/wt/<name>.<type>, the revision's all.<type> untouched), New
# icon type's SAVE_AS + mapfunction=, a new mapelement refused, and SAVE_AS
# refused on a labelled revision. Links what test-torirsmaped-embed links.
.PHONY: test-minimap-edits
test-minimap-edits: TORIMEM_SRCS += editor/editor_alloc.c $(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c $(INI_SRC) \
	editor/editor_areas.c editor/editor_cfg.c editor/editor_if.c editor/editor_palette.c editor/editor_scenes.c
test-minimap-edits:
	mkdir -p $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/minimap_edits_test $(TORIMEM_SRCS) \
		torirsmaped/torirs_maped.c torirsmaped/torirs_maped_buf.c torirsmaped/torirs_maped_cmdwire.c \
		torirsmaped/torirs_maped_embed.c editor/editor_host_local.c editor/editor_records.c editor/editor_host_remote.c \
		editor/editor_doc.c editor/editor_cmd.c editor/editor_spawn.c editor/editor_jm2.c editor/panels/edpanel_ops.c \
		platform/launch_sessions.c torirsmaped/test/minimap_edits_test.c -lm $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/minimap_edits
	mkdir -p $(OBJ_DIR)/tmp/minimap_edits
	./$(OBJ_DIR)/minimap_edits_test $(OBJ_DIR)/tmp/minimap_edits \
		$(EDITOR_TREE_MAPS)/m50_50.jm2 $(EDITOR_TREE_MAPS)/m50_50.jl2

EDITOR_TREE_TESTS += test-minimap-edits
