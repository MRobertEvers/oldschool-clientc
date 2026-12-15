# Workbench 6.6, part 1 (docs/MAPED_STATUS.md "Workbench step 6.6, part 1"):
# the Record panel's typed rows, tabs, search and Where used
# (editor/panels/edpanel_record.c over editor/editor_cfg.c's register types),
# the Problems panel (editor/panels/edpanel_problems.c), and Check as the
# editor server's BUILD job (torirsmaped/torirs_maped_build.h
# TORIRSMAPED_BUILD_CHECK). The CS2 compile job that sat beside it, its make
# target and its names tool went with the interface editor on 2026-11-09.
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS, OBJS and the content paths are defined: rule lines here name
# no such variable (it would expand empty), recipes use them freely.

MAPED_CLIENT_SRCS += editor/panels/edpanel_problems.c

# ---------------------------------------------------------------------------
# The BUILD job. The editor server's BuildRunner runs it (never an editor's
# UI thread); every line it prints streams as FACT_BUILD_LINE to every
# window's Live panel and Problems panel.
#
#   make -C src maped-script-check TORIRSSERVER_CONTENT_DIR=<tree> MAPED_CHECK_DIR=<live>/check
#       maped_script_check (editor/builder/builder_ssc_main.c): the builders'
#       stage of server/scripts under MAPED_CHECK_DIR/scripts, the server's
#       unsaved script documents (MAPED_CHECK_DIR/puts) over it, sscompile,
#       one `<file>:<line>: [warning: ]<message>` line per diagnostic and a
#       `check: ...` summary. Nothing is written in the content tree (the
#       tool refuses a MAPED_CHECK_DIR inside it).
#
#   [MAPED_PACK_REVCONFIG=<world>]: on a pair a session builds (MAPED_WORLD,
#       live-editor.mk: a world, or a labelled revision with a pack revconfig)
#       Check compiles what the pair compiles -- pack/<world>/script.packsources
#       against the name tables torirsserver-scripts-<world> uses -- not the
#       tree's walk of server/scripts, which never enters a `.revision` folder
#       and so checked none of the world's own or editor-made scripts.
# The lists check (editor/editor_host_local.c, Editor_HostListsCheck) and what
# that file needs, linked into the tool as test-editor-lists links them.
MAPED_CHECK_LINK_SRCS = editor/editor_jm2.c editor/editor_doc.c editor/editor_cmd.c editor/editor_spawn.c \
	editor/editor_cfg.c editor/editor_if.c editor/editor_host_local.c editor/editor_records.c editor/editor_alloc.c \
	$(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_packsources.c
MAPED_CHECK_DIR ?=
MAPED_CHECK_WORLD_ARGS = $(if $(MAPED_WORLD),--world $(MAPED_WORLD) \
	--pack $(abspath $(TORIRSSERVER_CONTENT_DIR))/pack/$(OSRS_REV) \
	--pack $(abspath $(TORIRSSERVER_CONTENT_DIR))/configs/$(OSRS_REV) \
	--pack $(abspath $(TORIRSSERVER_CONTENT_DIR))/configs/$(MAPED_WORLD),)
.PHONY: maped-script-check
maped-script-check: sscompile
	@[ -n "$(MAPED_CHECK_DIR)" ] || { echo "maped-script-check: MAPED_CHECK_DIR=<dir> is required" >&2; exit 2; }
	@mkdir -p $(OBJ_DIR) $(MAPED_CHECK_DIR)
	@[ $(OBJ_DIR)/maped_script_check -nt editor/builder/builder_ssc.c ] \
		&& [ $(OBJ_DIR)/maped_script_check -nt editor/builder/builder_ssc_main.c ] \
		&& [ $(OBJ_DIR)/maped_script_check -nt editor/builder/builder_ssc.h ] \
		&& [ $(OBJ_DIR)/maped_script_check -nt editor/editor_host_local.c editor/editor_records.c ] \
		&& [ $(OBJ_DIR)/maped_script_check -nt editor/editor_host.h ] \
		|| $(CC) $(CFLAGS) -o $(OBJ_DIR)/maped_script_check $(TORIMEM_SRCS) editor/builder/builder_ssc.c $(MAPED_CHECK_LINK_SRCS) \
			editor/builder/builder_ssc_main.c platform/launch_sessions.c $(MAPED_TEST_LDFLAGS)
	@$(abspath $(OBJ_DIR))/maped_script_check $(abspath $(SSC_BIN)) $(TORIRSSERVER_CONTENT_DIR) \
		$(abspath $(MAPED_CHECK_DIR)) $(MAPED_CHECK_WORLD_ARGS)

# ---------------------------------------------------------------------------
# The models, content-free (editor/test/editor_records_test.c): the field
# register's types over a SYNTHETIC fields/npc.ini (number with its range,
# bool, name with its kind, param, enum with its words, text; the typed
# guesses for keys the register lacks), a synthetic record over a cache block
# and two overlays (the client-side flag, unknown key, unknown param, a value
# out of range, a word not in its list, known params), the search inside a
# record, "changed only" against a base, Check's job lines formatted and read
# back (Builder_SscFormatDiag / _FormatSummary / _TakeLine).
.PHONY: test-editor-records
test-editor-records:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/editor_records_test $(TORIMEM_SRCS) editor/editor_cfg.c \
		editor/builder/builder_ssc.c $(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_packsources.c editor/test/editor_records_test.c $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/editor_records_test

test-editor: test-editor-records

# The Check job's tool end to end (editor/test/maped_script_check_test.sh): a
# synthetic tree and a stand-in sscompile; an unsaved put staged and its error
# a job line, the put gone, a clean rerun, a work dir in the tree refused.
# The stand-in is a #!/bin/sh script; on Windows, which cannot start a script
# as a program, the tool is handed platform/test/sh_script_exe.c's program
# copied beside it as fake_sscompile.exe (it runs `sh fake_sscompile ...`).
.PHONY: test-maped-script-check
test-maped-script-check:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/maped_script_check $(TORIMEM_SRCS) editor/builder/builder_ssc.c $(MAPED_CHECK_LINK_SRCS) \
		editor/builder/builder_ssc_main.c platform/launch_sessions.c $(MAPED_TEST_LDFLAGS)
ifeq ($(OS),Windows_NT)
	$(CC) -O2 -o $(OBJ_DIR)/sh_script_exe.exe platform/test/sh_script_exe.c
endif
	sh editor/test/maped_script_check_test.sh $(abspath $(OBJ_DIR))/maped_script_check \
		$(abspath $(OBJ_DIR))/tmp/maped_script_check $(if $(filter Windows_NT,$(OS)),$(abspath $(OBJ_DIR))/sh_script_exe.exe)

test-editor: test-maped-script-check

# The panels and the job, headless, against the real chrome model and an
# embedded ToriRSMapEd whose catalog indexes a SYNTHETIC content tree and
# whose BUILD runner is the test runner (no make, no sscompile, no
# OSRS-Content; editor/test/editor_records_panels_test.c): the Record panel's
# typed rows and editors, its tabs (one per overlay), the search and
# "changed only", the client-pack chip, an unknown key in Problems and its
# click back to the field; the Problems panel from a synthetic BUILD line
# stream (check lines, a new build clearing its kind, a silent failure) and
# from the push API, Find and "errors only"; the BUILD check job through the
# embedded server (its make line, the unsaved documents the server writes for
# it, the Triggers panel's Check never waiting, the refusals, the retired
# kind 4 answered and not run); CATALOG_USES over the tree (spawns,
# placements, triggers, scripts, an overlay, a palette, a stamp) in slices;
# the View action. Links the client's objects minus main.o, as
# test-editor-shop-quest-panels does.
.PHONY: test-editor-records-panels
test-editor-records-panels:
	mkdir -p $(OBJ_DIR)
	$(MAKE) $(MAPED_TEST_CLIENT)
	$(CC) $(CFLAGS) $(MAPED_TEST_REV_CFLAGS) -o $(OBJ_DIR)/editor_records_panels_test editor/test/editor_records_panels_test.c \
		$(MAPED_TEST_CLIENT_LINK) $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/editor_records
	mkdir -p $(OBJ_DIR)/tmp/editor_records
	./$(OBJ_DIR)/editor_records_panels_test $(abspath $(OBJ_DIR)/tmp/editor_records)

test-editor: test-editor-records-panels

.PHONY: test-editor-records-all
test-editor-records-all: test-editor-records test-editor-records-panels
