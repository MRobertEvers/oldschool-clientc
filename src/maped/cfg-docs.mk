# Phase 2, owner `cfg-docs` (docs/archive/2026-10/MAPED_IMPLEMENTATION.md section 1).
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS, INI_SRC and the content paths are defined: rule lines here
# name no such variable (it would expand empty), recipes use them freely.

# editor_doc.c's Editor_CfgApply is the config codec now, so every binary that
# links editor_doc.c links editor_cfg.c. The client and torirsmaped take it
# through the hooks phase 1 left for fragments.
MAPED_CLIENT_SRCS += editor/editor_cfg.c
MAPED_SERVER_SRCS += editor/editor_cfg.c

# SAVE_AS (a config record copied to a new name, torirs_maped.c
# handle_save_as), New quest and the catalog number names with editor_alloc.c
# and the tree's one id rule, 3rd/rscache/src/rscache_nameids.c (the loader
# every reader of pack/<rev>/<ns>.pack uses). Every binary that links torirs_maped.c
# links them: torirsmaped and the tests through MAPED_SERVER_SRCS, the client
# through MAPED_CLIENT_SRCS -- which takes editor_alloc.c only: the client
# links rscache_unity.o, which already carries rscache_nameids.c.
MAPED_SERVER_SRCS += editor/editor_alloc.c $(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c $(INI_SRC)
MAPED_CLIENT_SRCS += editor/editor_alloc.c
test-torirsmaped-embed: TORIMEM_SRCS += editor/editor_alloc.c $(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c $(INI_SRC)

# The editor tests in src/makefile list their sources by hand, and that file is
# closed to this owner. A target-specific append puts the codec on exactly
# those link lines (each recipe names $(TORIMEM_SRCS)). If the integrator adds
# editor/editor_cfg.c to these recipes in src/makefile instead, delete this
# line, or the codec links twice.
test-editor-cmd test-editor-jm2 test-editor-derive test-editor-save test-torirsmaped-embed: \
	TORIMEM_SRCS += editor/editor_cfg.c

# editor_host_local.c names a .jl2's locs through the loc name tables
# (RSCache_NameIdsLoad); the save test links it by hand in src/makefile.
test-editor-save: TORIMEM_SRCS += $(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c

# editor_doc.c finds the tree's own asset folders (maps/<rev>/, the first-seen
# layout) through meta.ini's revision (RSCache_TreeRev): every test that links
# editor_doc.c by hand links the loader too.
test-editor-cmd test-editor-jm2 test-editor-region-ops test-editor-npc test-editor-cfg: \
	TORIMEM_SRCS += $(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c

# The codec: the byte-exact round trip over every record file of the tree
# (*.{loc,npc,obj,varp,varbit,enum,struct,param,inv}; editor/test/editor_cfg_test.c
# says where it reads them), the typed files elsewhere and the sessions' configs
# counted apart, an
# edit-and-undo probe on real records, the edit operations, and CFG_FIELD /
# CFG_BLOCK through Editor_CmdApply and the undo stack. Read-only.
.PHONY: test-editor-cfg
test-editor-cfg:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/editor_cfg_test $(TORIMEM_SRCS) \
		editor/editor_cfg.c editor/editor_doc.c editor/editor_cmd.c editor/editor_jm2.c \
		editor/editor_spawn.c editor/test/editor_cfg_test.c $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/editor_cfg_test $(EDITOR_CONTENT_DIR)

EDITOR_TREE_TESTS += test-editor-cfg

# New names against the tree's one id rule: every name of every table (and,
# after each coin, of the table with the new line in it, written under
# $(OBJ_DIR)/tmp/editor_alloc beside a link to the tree's configs/)
# must have the id RSCache_NameIdsLoad gives it; then the rules on fixture
# trees, the plan and its undo, and copies of real records. The tree is only
# read.
EDITOR_ALLOC_TEST_NAMESPACES = enum struct dbtable dbrow param inv varn varp vars \
	npc obj loc seq spotanim varbit varc underlay overlay
.PHONY: test-editor-alloc
test-editor-alloc:
	rm -rf $(OBJ_DIR)/tmp/editor_alloc
	mkdir -p $(OBJ_DIR)/tmp/editor_alloc
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/editor_alloc_test $(TORIMEM_SRCS) \
		editor/editor_alloc.c editor/editor_cfg.c editor/editor_doc.c editor/editor_cmd.c \
		editor/editor_jm2.c editor/editor_spawn.c $(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c \
		editor/test/editor_alloc_test.c $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/editor_alloc_test $(EDITOR_CONTENT_DIR) $(abspath $(OBJ_DIR)/tmp/editor_alloc) \
		$(EDITOR_ALLOC_TEST_NAMESPACES)

EDITOR_TREE_TESTS += test-editor-alloc

# Varps and varbits: names, the bit map, the overlap check, the new-varbit
# commands, and the real tree's varbits (overlaps the cache really has are
# listed, not failed). Read-only.
.PHONY: test-editor-vars
test-editor-vars:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/editor_vars_test $(TORIMEM_SRCS) \
		editor/editor_vars.c editor/editor_cfg.c editor/editor_doc.c editor/editor_cmd.c \
		editor/editor_jm2.c editor/editor_spawn.c $(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c \
		editor/editor_records.c editor/editor_alloc.c $(INI_SRC) \
		editor/test/editor_vars_test.c $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/editor_vars_test $(EDITOR_CONTENT_DIR)

EDITOR_TREE_TESTS += test-editor-vars
