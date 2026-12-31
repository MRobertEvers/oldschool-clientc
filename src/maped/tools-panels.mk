# Phase 3, owner `tools-panels` (docs/archive/2026-10/MAPED_IMPLEMENTATION.md section 1).
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS, OBJS and the content paths are defined: rule lines here name
# no such variable (it would expand empty), recipes use them freely.

# The panel registry and its modules link into every client build (src/makefile
# appends MAPED_CLIENT_SRCS to SRCS). Object names are basenames, so every
# module is edpanel_<name>.c.
TOOLS_PANELS_SRCS = editor/editor_ui.c editor/editor_path.c editor/editor_region.c \
	editor/panels/edpanel_common.c editor/panels/edpanel_actions.c \
	editor/panels/edpanel_ops.c editor/panels/edpanel_picker.c \
	editor/panels/edpanel_newform.c editor/panels/edpanel_shapes.c \
	editor/panels/edpanel_console.c editor/panels/edpanel_saveguard.c editor/panels/edpanel_revconfig.c \
	editor/panels/edpanel_menubar.c editor/panels/edpanel_toolrail.c \
	editor/panels/edpanel_terrain.c editor/panels/edpanel_palette.c \
	editor/panels/edpanel_rect.c editor/panels/edpanel_squares.c \
	editor/panels/edpanel_newsquare.c editor/panels/edpanel_locs.c \
	editor/panels/edpanel_spawns.c editor/panels/edpanel_catalog.c \
	editor/panels/edpanel_catalog_model.c editor/panels/edpanel_preview.c editor/panels/edpanel_gallery.c \
	editor/panels/edpanel_inspector.c editor/panels/edpanel_record.c
# The History panel (editing feedback): the undo groups, click to jump.
TOOLS_PANELS_SRCS += editor/panels/edpanel_history.c
# The status bar along the foot (design #workbench): the hint strip, the
# hover readout, the status sentence.
TOOLS_PANELS_SRCS += editor/panels/edpanel_statusbar.c
# The floor colours as the client blends and draws them (the Palette's
# picker, blend strip and swatch readouts), headless.
TOOLS_PANELS_SRCS += editor/editor_floorcolor.c
# What a mapper calls a floor record (the Palette's swatch names, its Find
# box and the path painter's default overlays), headless.
TOOLS_PANELS_SRCS += editor/editor_floornames.c
MAPED_CLIENT_SRCS += $(TOOLS_PANELS_SRCS)

# The panels, headless, against the real chrome model and an embedded
# ToriRSMapEd over a small content tree copied under $(OBJ_DIR)/tmp/editor_panels
# (two maps/ squares and their neighbours, a dungeon square, an instance one, a session holding one of them, an empty
# session, the world-map areas, the floor configs, one generated spawn file):
#
#   ops        brushes (raise/lower/flatten/smooth/paint, falloff, the seam),
#              the rectangle (copy/paste/fill/clear), loc multi-select ops
#              (nudge across a square border, rotate, reshape, duplicate,
#              delete) and spawn place/delete/suppress/restore, each with undo
#   picker     the atlas cut into area tabs, search (m50_50 / 50 50 / tile /
#              area), the cell grid's hit test, zoom about the pointer, pan,
#              the GRAPH picture and its keys
#   New        form checks: taken in that storage (owner named), sessions, new
#              session names, the copy modes, the flat fill
#   chrome     the registered modules driven by GRAPH events and activations:
#              click opens, shift-click adds, right-click menu, Copy to, the
#              New modal's DOC_CREATE into a session, the refusal, the save guard,
#              the tool rail, the console
#   shapes     the overlay thumbnails sampled from world_decode_tile
#
# Links the client's objects minus main.o, as test-edit-world does. The content
# tree and the cache are READ ONLY; everything written lands in the tmp copy.
.PHONY: test-editor-panels
test-editor-panels:
	mkdir -p $(OBJ_DIR)
	$(MAKE) $(MAPED_TEST_CLIENT)
	$(CC) $(CFLAGS) $(MAPED_TEST_REV_CFLAGS) -o $(OBJ_DIR)/editor_panels_test editor/test/editor_panels_test.c \
		$(MAPED_TEST_CLIENT_LINK) $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/editor_panels
	mkdir -p $(OBJ_DIR)/tmp/editor_panels/maps $(OBJ_DIR)/tmp/editor_panels/configs/t \
		$(OBJ_DIR)/tmp/editor_panels/worldmap \
		$(OBJ_DIR)/tmp/editor_panels/maps/testworld \
		$(OBJ_DIR)/tmp/editor_panels/maps/emptyworld \
		$(OBJ_DIR)/tmp/editor_panels/scripts/areas/world/t \
		$(OBJ_DIR)/tmp/editor_panels/scripts/areas/edited/t
	for sq in m50_50 m50_51 m51_50 m27_83 m51_196; do \
		cp $(EDITOR_TREE_MAPS)/$$sq.jm2 $(EDITOR_TREE_MAPS)/$$sq.jl2 \
			$(OBJ_DIR)/tmp/editor_panels/maps/ ; done
	cp $(EDITOR_TREE_MAPS)/m50_50.jm2 $(EDITOR_TREE_MAPS)/m50_50.jl2 \
		$(OBJ_DIR)/tmp/editor_panels/maps/testworld/
	# The floors: every file the revision's lists name, under the fixture's
	# own revision t (the test names them in its lists, editor_test_lists.h).
	for type in underlay overlay; do \
		for f in $$(sed -e 's#//.*##' $(EDITOR_CONTENT_DIR)/pack/$(OSRS_REV)/$$type.packsources); do \
			to=$$(echo $$f | sed -e 's#/$(OSRS_REV)/#/t/#'); \
			mkdir -p $(OBJ_DIR)/tmp/editor_panels/$$(dirname $$to); \
			cp $(EDITOR_CONTENT_DIR)/$$f $(OBJ_DIR)/tmp/editor_panels/$$to; \
		done; \
	done
	mkdir -p $(OBJ_DIR)/tmp/editor_panels/pack/t
	cp $(EDITOR_CONTENT_DIR)/pack/$(OSRS_REV)/underlay.pack \
		$(EDITOR_CONTENT_DIR)/pack/$(OSRS_REV)/overlay.pack $(OBJ_DIR)/tmp/editor_panels/pack/t/
	cp -R $(EDITOR_CONTENT_DIR)/worldmap/areas $(OBJ_DIR)/tmp/editor_panels/worldmap/
	# The fixture's revision is t (meta.ini): its generated spawns are t's,
	# in the generated spawns' folder of t (scripts/areas/world/t/). The
	# revision's m50_50.spawn is the one its spawn.packsources names.
	cp $(EDITOR_CONTENT_DIR)/$$(grep -m1 '/m50_50\.spawn$$' $(EDITOR_CONTENT_DIR)/pack/$(OSRS_REV)/spawn.packsources) \
		$(OBJ_DIR)/tmp/editor_panels/scripts/areas/world/t/
	./$(OBJ_DIR)/editor_panels_test $(OBJ_DIR)/tmp/editor_panels

EDITOR_TREE_TESTS += test-editor-panels

# The floor names on their own: the common set's shape, a colour's words, the
# names' order of preference, the search -- and the set against the content
# tree's own underlay and overlay records, the files its lists name (READ
# ONLY): every common floor's record is there and is the colour or texture its
# name says.
.PHONY: test-editor-floornames
test-editor-floornames:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/editor_floornames_test editor/editor_floornames.c 		editor/test/editor_floornames_test.c $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/editor_floornames_test $(EDITOR_CONTENT_DIR) $(OSRS_REV)

# Reads the content tree's configs: in a checkout without it the aggregate
# names it skipped; `make test-editor-floornames` there still fails, saying
# the tree is missing.
EDITOR_TREE_TESTS += test-editor-floornames
