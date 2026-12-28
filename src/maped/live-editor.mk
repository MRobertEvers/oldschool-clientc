# Phase 4, owner `live-editor` (docs/archive/2026-10/MAPED_IMPLEMENTATION.md section 1).
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS, OBJS and the content paths are defined: rule lines here name
# no such variable (it would expand empty), recipes use them freely.
#
# No source hook for the server half: torirsmaped/torirs_maped_build.c and
# torirs_maped_live.c are compiled INTO torirsmaped/torirs_maped.c (#includes
# at its end, like the catalog and the views), so every link line that names
# torirs_maped.c carries BUILD, RUN and the live link. Never add them to a link.

# The Live panel's model and its chrome panel, in the client.
LIVE_PANEL_SRCS = editor/live/live_client.c editor/live/live_panel.c
MAPED_CLIENT_SRCS += $(LIVE_PANEL_SRCS)
# The panel over the editor host (Editor_Live_Register), through
# Editor_HostMapEdLiveSend / Editor_HostMapEdLiveTake (editor_host_remote.c).
LIVE_HOST_SRCS = editor/live/live_host.c
MAPED_CLIENT_SRCS += $(LIVE_HOST_SRCS)

# ---------------------------------------------------------------------------
# A session's build: its revconfig's world, whatever it serves (the owner's
# rulings of 2026-12-12 and 2026-12-15): a world's (torirs), a labelled
# revision's (osrs243, osrs1: the pure client, Jagex's cache byte for byte,
# held to pack/<rev>/client.crcs, and a client-visible edit refused naming
# its group), and for a session that named no pack revconfig the tree's own
# revision's (the editor names it). Every build is a request to the session's
# build service, `torirspack serve` (src/devstore/devstore.h), which the
# editor server starts and keeps: it publishes the world's next generation
# into the session's development store, <live>/devstore/gen/<n>/, and the
# RUN server boots or reloads that generation (torirs_maped_live.c). There is
# no other way a session's client or server is built. Only the session's
# tools are made here (maped-world-tools, below), when the service finds them
# missing or stale.
#
# A labelled revision is a name tools/pack_revconfig_init.py's is_labelled
# matches, ^osrs[0-9]+$ (editor_alloc.h Editor_AllocIsLabelledRevision):
# non-empty when $1 is one.
maped_no_digits = $(subst 0,,$(subst 1,,$(subst 2,,$(subst 3,,$(subst 4,,$(subst 5,,$(subst 6,,$(subst 7,,$(subst 8,,$(subst 9,,$1))))))))))
maped_labelled = $(if $(filter osrs%,$1),$(if $(patsubst osrs%,%,$1),$(if $(call maped_no_digits,$(patsubst osrs%,%,$1)),,yes),),)
# The tree's worlds: meta.ini's [worlds] list (no folder or marker file says
# which names are worlds).
MAPED_TREE_WORLDS := $(if $(MAPED_PACK_REVCONFIG),$(shell awk '/^\[/{s=($$0=="[worlds]")} s&&/^list[ \t]*=/{sub(/^list[ \t]*=[ \t]*/,"");print}' $(TORIRSSERVER_CONTENT_DIR)/meta.ini 2>/dev/null),)
# MAPED_WORLD is MAPED_PACK_REVCONFIG when it names a world the tree can
# build: a world (meta.ini's [worlds] list names it) or a labelled revision
# with a pack revconfig (pack/<name>/pack_revconfig_<name>.ini); else empty.
# Check (records.mk) compiles that world's scripts.
MAPED_WORLD := $(if $(MAPED_PACK_REVCONFIG),$(if $(filter $(MAPED_PACK_REVCONFIG),$(MAPED_TREE_WORLDS)),$(MAPED_PACK_REVCONFIG),$(if $(call maped_labelled,$(MAPED_PACK_REVCONFIG)),$(if $(wildcard $(TORIRSSERVER_CONTENT_DIR)/pack/$(MAPED_PACK_REVCONFIG)/pack_revconfig_$(MAPED_PACK_REVCONFIG).ini),$(MAPED_PACK_REVCONFIG),),)),)
# A name the tree builds no world of: a world not made yet (meta.ini's
# [worlds] list does not name it), or a labelled revision with no pack
# revconfig. The editor refuses to serve the first (Editor_AllocWorld
# EDITOR_ALLOC_WORLD_UNMADE).
MAPED_PACK_UNMADE := $(if $(MAPED_PACK_REVCONFIG),$(if $(MAPED_WORLD),,$(MAPED_PACK_REVCONFIG)),)

# The tools every session's build runs (sscompile, torirspack) are the
# repository's, shared by every editor session at once: two builds that relink
# one while the other runs it fail "Text file busy" (2026-12-13, two sessions'
# first builds). So the tool step runs alone, under a lock directory (mkdir is
# atomic on every platform the editor runs on), and the sessions' build
# services after it run side by side. A lock older than ten minutes was left
# by a build that died.
MAPED_TOOLS_LOCK = $(REPO_ROOT)/build/tools.lock
.PHONY: maped-world-tools
maped-world-tools:
	@mkdir -p $(REPO_ROOT)/build; \
	n=0; until mkdir "$(MAPED_TOOLS_LOCK)" 2>/dev/null; do \
		if [ -n "$$(find "$(MAPED_TOOLS_LOCK)" -maxdepth 0 -mmin +10 2>/dev/null)" ]; then rmdir "$(MAPED_TOOLS_LOCK)"; continue; fi; \
		[ $$n = 0 ] && echo "maped-world-tools: another session is building the tools; waiting"; \
		n=$$((n + 1)); sleep 1; \
	done; \
	$(MAKE) --no-print-directory sscompile torirspack && $(MAKE) --no-print-directory maped-world-tools-stamp; \
	rc=$$?; rmdir "$(MAPED_TOOLS_LOCK)"; exit $$rc

# The tools' stamp (torirspack tools-check, src/torirspack/torirspack_devstore.c):
# every source the session's tools are built from, so an open asks the stamp
# (milliseconds) instead of this make (0.85 s Linux, 7.5-10 s Windows no-op).
MAPED_TOOLS_SOURCES = $(sort $(TORIRSPACK_SRCS) $(TORIRSPACK_HDRS) $(SSC_SRCS) $(SSC_MAIN_SRCS) $(SSC_SERVICE_SRCS) \
	$(wildcard serverscript/*.h content/*.h devstore/*.[ch] \
	$(RSCACHE_DIR)/rscache_unity.c $(RSCACHE_DIR)/src/*.[ch] $(RSCACHE_DIR)/src/*/*.[ch] \
	$(RSCACHE_DIR)/src/*/*/*.[ch] $(RSCACHE_DIR)/src/*/*.inc $(RSCACHE_DIR)/src/*/*/*.inc \
	$(RSCACHE_DIR)/tools/cachepack/*.[ch] $(RSCACHE_DIR)/tools/common/*.[ch] \
	$(RSCACHE_DIR)/tools/port_lostcity/*.[ch] $(RSCACHE_DIR)/tools/makefile makefile maped/*.mk))
.PHONY: maped-world-tools-stamp
maped-world-tools-stamp:
	$(call write_list,$(OBJ_DIR)/torirspack.tools.list,$(abspath $(MAPED_TOOLS_SOURCES)))
	$(abspath $(TORIRSPACK_BIN)) tools-stamp $(OBJ_DIR)/torirspack.tools.stamp $(OBJ_DIR)/torirspack.tools.list

# Check's world name against the editor's (editor_alloc.h Editor_AllocWorld,
# whose own cases are in test-editor-alloc), on a fixture tree: the pack
# revconfig's own name, not the first world its [sources] lists
# (torirs_extras); a labelled revision with a pack revconfig (osrs243, osrs1)
# is its own world, one without (osrs7) none; a world not made is none.
.PHONY: test-maped-world print-maped-world
print-maped-world:
	@echo "world=$(MAPED_WORLD) unmade=$(MAPED_PACK_UNMADE)"
test-maped-world:
	@d="$(abspath $(OBJ_DIR))/tmp/maped_world"; rm -rf "$$d"; \
	mkdir -p "$$d" && printf '[cache]\nrev_name = osrs243\n\n[worlds]\nlist = osrs243 torirs torirs_extras osrs1\n' > "$$d/meta.ini"; \
	for w in osrs1 osrs243; do mkdir -p "$$d/pack/$$w" && : > "$$d/pack/$$w/pack_revconfig_$$w.ini"; done; \
	fail=0; \
	expect() { got=$$($(MAKE) -s --no-print-directory print-maped-world TORIRSSERVER_CONTENT_DIR="$$d" MAPED_PACK_REVCONFIG="$$1"); \
		if [ "$$got" = "$$2" ]; then echo "ok: $$1 -> $$got"; else echo "FAIL: $$1 -> '$$got', expected '$$2'"; fail=1; fi; }; \
	expect torirs "world=torirs unmade="; \
	expect torirs_extras "world=torirs_extras unmade="; \
	expect osrs1 "world=osrs1 unmade="; \
	expect osrs243 "world=osrs243 unmade="; \
	expect osrs7 "world= unmade=osrs7"; \
	expect half "world= unmade=half"; \
	expect osrs "world= unmade=osrs"; \
	expect osrs24x "world= unmade=osrs24x"; \
	expect "" "world= unmade="; \
	exit $$fail
test-editor: test-maped-world

# The Submit driver's two checks against their python twins
# (tools/test_unchanged_stamp.py): the generator's stamp (held and not held
# alike, the racy rule) and each world's scripts arguments
# (tools/revconfig_new.py make-args).
.PHONY: test-torirspack-submit
test-torirspack-submit: torirspack
	cd $(REPO_ROOT) && $(if $(filter Windows_NT,$(OS)),python,python3) tools/test_unchanged_stamp.py \
		$(abspath $(TORIRSPACK_BIN)) $(TORIRSSERVER_CONTENT_DIR)
test-editor: test-torirspack-submit

# ---------------------------------------------------------------------------
# BUILD, RUN and the live link against a real ToriRSMapEd (no chrome): the
# test BuildRunner records the build service's requests (and Check's make
# line) and answers from a script, publishing into the live dir's store as
# the service does; a python
# MOCK CONTROL-LINK PEER (editor/live/test/mock_control_peer.py, brief section
# 4 over real TCP) stands in for the game server, attached by address and then
# LAUNCHED as the session's torirsserver beside a fake js5_server. Covers RUN's
# sequencing (save -> packs -> client cache -> reload -> RUN_DONE ->
# LIVE_STATUS) and its stop at the first failure, cheat, subscribe, the gate
# ticket, detach and the launched processes' lifetime, plus the client model,
# and the play client: the native launcher on a fake client binary
# (editor/live/test/fake_play.sh) and RUN's play step against the peer's
# player list (start, reloaded-in-place, logged out, died, Play/Stop, browser).
# One square copied under $(OBJ_DIR)/tmp/live_editor; the tree is read only.
.PHONY: test-live-editor
ifeq ($(OS),Windows_NT)
test-live-editor:
	@echo "test-live-editor: SKIPPED on Windows: a POSIX test harness (fork, BSD sockets, /bin/sh fakes for the client and the game server): run it on Linux or macOS; on Windows the paths it covers were run by hand (docs/MAPED_STATUS.md, Windows run)"
else
test-live-editor:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) $(MAPED_TEST_REV_CFLAGS) -o $(OBJ_DIR)/live_editor_test $(TORIMEM_SRCS) \
		$(filter-out torirsmaped/torirs_maped_main.c,$(TORIRSMAPED_SRCS)) \
		editor/live/live_client.c editor/live/test/live_editor_test.c -lm $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/live_editor
	mkdir -p $(OBJ_DIR)/tmp/live_editor/content/maps \
		$(OBJ_DIR)/tmp/live_editor/content/scripts/areas/edited/osrs243
	# The tree names its revision and its worlds: the edited spawns go in the
	# revision's folder of the edited spawns (scripts/areas/edited/osrs243/).
	printf '[cache]\nrev_name = osrs243\n\n[worlds]\nlist = osrs243\n' > $(OBJ_DIR)/tmp/live_editor/content/meta.ini
	cp $(EDITOR_TREE_MAPS)/m50_50.jm2 $(EDITOR_TREE_MAPS)/m50_50.jl2 \
		$(OBJ_DIR)/tmp/live_editor/content/maps/
	cp editor/live/test/mock_control_peer.py editor/live/test/fake_server.sh editor/live/test/fake_play.sh \
		$(OBJ_DIR)/tmp/live_editor/
	chmod +x $(OBJ_DIR)/tmp/live_editor/mock_control_peer.py $(OBJ_DIR)/tmp/live_editor/fake_server.sh \
		$(OBJ_DIR)/tmp/live_editor/fake_play.sh
	./$(OBJ_DIR)/live_editor_test $(abspath $(OBJ_DIR)/tmp/live_editor) \
		$(abspath $(OBJ_DIR)/tmp/live_editor/mock_control_peer.py) \
		$(abspath $(OBJ_DIR)/tmp/live_editor/fake_server.sh) $(REPO_ROOT) \
		$(abspath $(OBJ_DIR)/tmp/live_editor/fake_play.sh)
endif

EDITOR_TREE_TESTS += test-live-editor

# ---------------------------------------------------------------------------
# The Live panel on the real chrome model over a raw connection to a real
# ToriRSMapEd (test runner, native link) and the mock control-link peer:
# hidden at registration, Attach, Follow (subscribe + STATE_LIVE_FOCUS),
# teleport to the selection, the cheat line, RUN, Build packs, a focus from
# another window, Detach. Links the client's objects minus main.o, as
# test-editor-panels does (the prelinked MAPED_TEST_CLIENT). Writes only under
# $(OBJ_DIR)/tmp/live_panel. Runs on Windows too (platform/test/test_posix.h):
# TORIRSMAPED_LIVE_DIR is set empty here, which Windows' C runtime cannot do
# from inside the program.
.PHONY: test-live-panel
test-live-panel:
	mkdir -p $(OBJ_DIR)
	$(MAKE) $(MAPED_TEST_CLIENT)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/live_panel_test editor/live/test/live_panel_test.c \
		$(MAPED_TEST_CLIENT_LINK) $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/live_panel
	mkdir -p $(OBJ_DIR)/tmp/live_panel/content/maps
	cp $(EDITOR_TREE_MAPS)/m50_50.jm2 $(EDITOR_TREE_MAPS)/m50_50.jl2 \
		$(OBJ_DIR)/tmp/live_panel/content/maps/
	cp editor/live/test/mock_control_peer.py $(OBJ_DIR)/tmp/live_panel/
	TORIRSMAPED_LIVE_DIR= ./$(OBJ_DIR)/live_panel_test $(abspath $(OBJ_DIR)/tmp/live_panel) \
		$(abspath $(OBJ_DIR)/tmp/live_panel/mock_control_peer.py) $(REPO_ROOT)

EDITOR_TREE_TESTS += test-live-panel
