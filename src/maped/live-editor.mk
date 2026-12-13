# Phase 4, owner `live-editor` (docs/MAPED_IMPLEMENTATION.md section 1).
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
# The client cache half of a live build: what the native BuildRunner runs for
# BUILD client cache (torirsmaped/torirs_maped_build.h). The incremental config
# pack writes IN PLACE into MAPED_LIVE_CACHE (copied from the base the first
# time; cp_incremental.h), then the squares the editor saved go in by archive
# (MAPED_MAP_ARCHIVES: `maps=<(x << 8) | z>` rows, written by the runner), in
# the same cachepack run: a second one loaded the names and opened the cache
# again for one archive.
#
#   make -C src maped-client-cache MAPED_LIVE_CACHE=<lane live dir>/cache \
#       [TORIRSSERVER_CONTENT_DIR=<tree>] [MAPED_MAP_ARCHIVES=<list>]
#
# Refuses a live cache inside the content tree: the tree is a build's input.
MAPED_LIVE_CACHE ?=
MAPED_MAP_ARCHIVES ?=
MAPED_CACHE_REV ?= $(OSRS_REV)
.PHONY: maped-client-cache
# MAPED_WORLD: see maped-world-pair below.
MAPED_WORLD := $(if $(MAPED_PACK_REVCONFIG),$(if $(wildcard $(TORIRSSERVER_CONTENT_DIR)/configs/$(MAPED_PACK_REVCONFIG)/.revision),$(MAPED_PACK_REVCONFIG),),)
# A labelled revision is a name tools/pack_revconfig_init.py's is_labelled
# matches, ^osrs[0-9]+$ (editor_alloc.h Editor_AllocIsLabelledRevision):
# non-empty when $1 is one.
maped_no_digits = $(subst 0,,$(subst 1,,$(subst 2,,$(subst 3,,$(subst 4,,$(subst 5,,$(subst 6,,$(subst 7,,$(subst 8,,$(subst 9,,$1))))))))))
maped_labelled = $(if $(filter osrs%,$1),$(if $(patsubst osrs%,%,$1),$(if $(call maped_no_digits,$(patsubst osrs%,%,$1)),,yes),),)
# A name that is neither a world (MAPED_WORLD) nor a labelled revision: a
# world not made yet (no configs/<name>/.revision). The editor refuses to
# serve it (Editor_AllocWorld EDITOR_ALLOC_WORLD_UNMADE); the build refuses
# it too, rather than building the tree's layout under its name.
MAPED_PACK_UNMADE := $(if $(MAPED_PACK_REVCONFIG),$(if $(MAPED_WORLD),,$(if $(call maped_labelled,$(MAPED_PACK_REVCONFIG)),,$(MAPED_PACK_REVCONFIG))),)

ifneq ($(MAPED_WORLD),)
# A world: the pair (maped-world-pair, below).
maped-client-cache: maped-world-pair
else
maped-client-cache:
	@test -n "$(MAPED_LIVE_CACHE)" || { echo "maped-client-cache: MAPED_LIVE_CACHE is required" >&2; exit 2; }
	@case "$(abspath $(MAPED_LIVE_CACHE))/" in "$(abspath $(TORIRSSERVER_CONTENT_DIR))"/*) \
		echo "maped-client-cache: $(MAPED_LIVE_CACHE) is inside the content tree $(TORIRSSERVER_CONTENT_DIR)" >&2; \
		exit 2;; esac
	$(if $(MAPED_RUN_TOOLS_BUILT),,@$(SUBMAKE) --no-print-directory -C $(RSCACHE_DIR)/tools cachepack > /dev/null)
	cd $(REPO_ROOT) && $(CACHEPACK_BIN) pack --incremental --src $(TORIRSSERVER_CONTENT_DIR) \
		$(if $(wildcard $(TORIRSSERVER_CACHE_BASE)/main_file_cache.dat2),--base $(TORIRSSERVER_CACHE_BASE),) \
		--out $(abspath $(MAPED_LIVE_CACHE)) --rev $(MAPED_CACHE_REV) --defaults=$(CACHEPACK_DEFAULTS) \
		$(if $(MAPED_MAP_ARCHIVES),--assets=maps --archive-list $(abspath $(MAPED_MAP_ARCHIVES)),)
endif

# ---------------------------------------------------------------------------
# RUN's build (torirsmaped/torirs_maped_build.h TORIRSMAPED_BUILD_RUN): the
# packs and the client cache at once. They share no output and no input they
# write, and on a fresh lane each is a full repack of about 20 s, one after the
# other -- RUN's "extremely long time before the client opens" (owner,
# 2026-11-02): the first RUN of the day into build/live/default took 17:52 ->
# 17:53:43 on this Mac. The cachepack tool is built once, serially, before the
# two targets run (both would otherwise rebuild it at the same moment);
# sscompile is torirsserver-packs' own prerequisite.
#
# ONE make: the editor runs `make -j2 maped-run-build`, and the two halves are
# this make's own targets, ordered after maped-run-tools. It was a second
# `$(MAKE) -j2` under this one, and parsing this makefile again was 0.45 s of a
# warm RUN's 2.8 s (2026-11-07). make's error lines still name the half that
# failed ("[torirsserver-packs]", "[maped-client-cache]"): the RUN message
# reads them (torirs_maped_build.c).
#
# A BRAND-NEW lane (no pack.manifest in SERVPACK_OUT / TORIRSSERVER_SCRIPT_OUT)
# is seeded from the tree's own pack outputs,
# incremental state included, and the build then brings it up to date -- a copy
# of a few hundred MB instead of a 20 s repack of the server pack and a 3 s
# compile of the script pack. Skipped while the tree's pack is mid-write
# (.pack.lock) and when the tree has none. Nothing is written under the tree.
#
#   make -C src -j2 maped-run-build TORIRSSERVER_CONTENT_DIR=<tree> \
#       TORIRSSERVER_SCRIPT_OUT=<live>/scripts \
#       SERVPACK_OUT=<live>/servpack MAPED_LIVE_CACHE=<live>/cache [MAPED_MAP_ARCHIVES=<list>] \
#       TORIRSSERVER_CACHE_BASE=<base cache> MAPED_CACHE_REV=<rev, e.g. osrs243> OBJVERIFY_SKIP=1
.PHONY: maped-lane-seed
maped-lane-seed:
	@seed() { \
		dst="$$1"; src="$$2"; what="$$3"; \
		[ -n "$$dst" ] || return 0; \
		[ ! -e "$$dst/pack.manifest" ] || return 0; \
		[ -e "$$src/pack.manifest" ] || return 0; \
		[ ! -e "$$src/.pack.lock" ] || { echo "maped-lane-seed: $$what: the tree's is being written ($$src/.pack.lock); building it instead"; return 0; }; \
		rm -rf "$$dst"; mkdir -p "$$(dirname "$$dst")"; cp -R "$$src" "$$dst" && rm -f "$$dst/.pack.lock"; \
		echo "maped-lane-seed: $$what seeded from $$src"; \
	}; \
	seed "$(SERVPACK_OUT)" "$(TORIRSSERVER_CONTENT_DIR)/server/pack" "server pack"; \
	seed "$(TORIRSSERVER_SCRIPT_OUT)" "$(TORIRSSERVER_CONTENT_DIR)/server/scripts/build" "script pack"

# The manifest's pack revconfig, regenerated from the lane's tree before
# anything packs (the owner's ruling of 2026-12-11): a Save that adds a name
# (New quest) or a world's own record or square leaves pack/<name>/'s
# generated files stale, and check-pack-revconfigs stays strict. The same
# generator `make pack-revconfig-<name>` runs; MAPED_PACK_REVCONFIG is the
# name (torirs, osrs243), empty for a session that named none.
.PHONY: maped-pack-revconfig
maped-pack-revconfig:
	@test -z "$(MAPED_PACK_UNMADE)" || { echo "maped-pack-revconfig: $(MAPED_PACK_UNMADE) is not a world yet: no $(TORIRSSERVER_CONTENT_DIR)/configs/$(MAPED_PACK_UNMADE)/.revision (refused, not built as the tree's layout)" >&2; exit 2; }
	@if [ -n "$(MAPED_PACK_REVCONFIG)" ]; then \
		$(MAKE) --no-print-directory pack-revconfig-$(MAPED_PACK_REVCONFIG) > /dev/null && \
		echo "maped-pack-revconfig: pack/$(MAPED_PACK_REVCONFIG) regenerated"; \
	fi

# On a WORLD (the owner's ruling of 2026-12-12) RUN builds the world's own
# pair, as torirsserver-servcache-<world> does: `torirspack build
# pack/<world>/pack_revconfig_<world>.ini --exact`, its client and server
# caches into a new folder (MAPED_PAIR_OUT, below), and the RUN server boots
# or reloads that pair (torirs_maped_live.c). The tree's `cachepack pack
# --src` and the server pack stay for a manifest with no world: they build the
# tree's layout, which holds none of a world's records or squares.
# MAPED_WORLD is MAPED_PACK_REVCONFIG when the lane's tree gives it a folder
# of its own (configs/<world>/.revision), else empty.
#
# Every build writes a NEW folder, MAPED_PAIR_OUT (the editor gives
# <live>/pair/<generation>): client/, server/ and its build state pack.state
# inside it, nothing outside it but the world's scripts (MAPED_WORLD_SCRIPTS,
# the session's scripts/) and pack/<world>/'s regenerated files. A cache cannot be
# replaced under a running server on Windows; the editor switches the server
# to the new folder and deletes the old (torirs_maped_live.h). A failed build
# removes its folder. The folder must not hold a cache yet.
# MAPED_PAIR_PREVIOUS (the editor gives the last good generation's folder):
# the build follows it (torirspack build --previous-*, docs/PACK_REVCONFIG.md
# "A build that follows another"), reading it and never changing it; the new
# pair is the same bytes a build from nothing writes. Without one (or when it
# holds no complete pair) it is that build from nothing.
MAPED_PAIR_OUT ?=
MAPED_PAIR_PREVIOUS ?=
# The world's compiled scripts and sscompile's state: the session folder's
# scripts/ (MAPED_PAIR_OUT is <session>/pair/<generation>), kept across
# generations so script ids stay stable, never in the content tree. torirspack
# and the game server read them there (--scripts-dir, TORIRSSERVER_SCRIPTS_DIR).
MAPED_WORLD_SCRIPTS ?= $(if $(MAPED_PAIR_OUT),$(abspath $(MAPED_PAIR_OUT)/../..)/scripts,)
# The session folder (MAPED_PAIR_OUT is <session>/pair/<generation>): where
# the pack folder's regeneration keeps what it read (pack_revconfig_init.py
# --unchanged-stamp: a Submit that moved none of it skips the regeneration).
MAPED_SESSION_DIR ?= $(if $(MAPED_PAIR_OUT),$(abspath $(MAPED_PAIR_OUT)/../..),$(abspath $(OBJ_DIR))/tmp)
#
# One make: the scripts' compile, the pack folder's regeneration and the pair
# build are this recipe's own lines, not sub-makes (each sub-make read the
# whole makefile again, ~1.2 s on Linux); only the tools step
# (maped-world-tools) is one, for its lock.
maped_pair_previous = $(if $(MAPED_PAIR_PREVIOUS),$(if $(and $(wildcard $(MAPED_PAIR_PREVIOUS)/client/pack.stamp),$(wildcard $(MAPED_PAIR_PREVIOUS)/server),$(wildcard $(MAPED_PAIR_PREVIOUS)/pack.state)),--previous-client $(abspath $(MAPED_PAIR_PREVIOUS))/client --previous-server $(abspath $(MAPED_PAIR_PREVIOUS))/server --previous-state $(abspath $(MAPED_PAIR_PREVIOUS))/pack.state,),)

# The tools every session's build runs (sscompile, torirspack) are the
# repository's, shared by every editor session at once: two builds that relink
# one while the other runs it fail "Text file busy" (2026-12-13, two sessions'
# first builds). So the tool step runs alone, under a lock directory (mkdir is
# atomic on every platform the editor runs on), and the pair builds after it
# run side by side: their sub-makes find the tools up to date and relink
# nothing. A lock older than ten minutes was left by a build that died.
MAPED_TOOLS_LOCK = $(REPO_ROOT)/build/tools.lock
.PHONY: maped-world-tools
maped-world-tools:
	@mkdir -p $(REPO_ROOT)/build; \
	n=0; until mkdir "$(MAPED_TOOLS_LOCK)" 2>/dev/null; do \
		if [ -n "$$(find "$(MAPED_TOOLS_LOCK)" -maxdepth 0 -mmin +10 2>/dev/null)" ]; then rmdir "$(MAPED_TOOLS_LOCK)"; continue; fi; \
		[ $$n = 0 ] && echo "maped-world-tools: another session is building the tools; waiting"; \
		n=$$((n + 1)); sleep 1; \
	done; \
	$(MAKE) --no-print-directory sscompile torirspack; rc=$$?; rmdir "$(MAPED_TOOLS_LOCK)"; exit $$rc

.PHONY: maped-world-pair
maped-world-pair: maped-world-tools
	@test -n "$(MAPED_WORLD)" || { echo "maped-world-pair: $(MAPED_PACK_REVCONFIG) is not a world (no configs/$(MAPED_PACK_REVCONFIG)/.revision)" >&2; exit 2; }
	@test -n "$(MAPED_PAIR_OUT)" || { echo "maped-world-pair: MAPED_PAIR_OUT (the new pair's folder) is required" >&2; exit 2; }
	@test ! -e "$(MAPED_PAIR_OUT)/server" -a ! -e "$(MAPED_PAIR_OUT)/client" || { echo "maped-world-pair: $(MAPED_PAIR_OUT) already holds a pair: every build writes a new folder" >&2; exit 2; }
	@packs="$$($(WORLD_ARGS) $(MAPED_WORLD) scripts)" || exit 1; \
	mkdir -p $(MAPED_WORLD_SCRIPTS) && \
	$(abspath $(SSC_BIN)) --sources $(abspath $(TORIRSSERVER_CONTENT_DIR))/pack/$(MAPED_WORLD)/scripts.sources \
		--out $(MAPED_WORLD_SCRIPTS) $$packs --content-root $(abspath $(TORIRSSERVER_CONTENT_DIR))
	@cd $(REPO_ROOT) && python3 tools/worldmap_regen.py --content $(abspath $(TORIRSSERVER_CONTENT_DIR)) \
		--world $(MAPED_WORLD) --state $(MAPED_SESSION_DIR)/worldmap_regen.state --quiet
	@args="$$($(WORLD_ARGS) $(MAPED_WORLD) pack)" || exit 1; mkdir -p $(MAPED_SESSION_DIR); \
	log=$(MAPED_SESSION_DIR)/pack-revconfig.log; \
	$(PACK_REVCONFIG_INIT) $(call PACK_REVCONFIG_WORLD_ARGS,$(MAPED_WORLD)) $$args --force \
		--unchanged-stamp $(MAPED_SESSION_DIR)/pack-revconfig.stamp > $$log 2>&1 \
		|| { cat $$log; exit 1; }; \
	echo "maped-world-pair: pack/$(MAPED_WORLD) regenerated: $$(head -1 $$log)"
	@mkdir -p $(MAPED_PAIR_OUT)
	./$(OBJ_DIR)/torirspack$(PLATFORM_EXE_SUFFIX) build \
		$(TORIRSSERVER_CONTENT_DIR)/pack/$(MAPED_WORLD)/pack_revconfig_$(MAPED_WORLD).ini --exact \
		--client-out $(abspath $(MAPED_PAIR_OUT))/client --server-out $(abspath $(MAPED_PAIR_OUT))/server \
		--state $(abspath $(MAPED_PAIR_OUT))/pack.state $(maped_pair_previous) \
		--scripts-dir $(MAPED_WORLD_SCRIPTS) || { rm -rf "$(MAPED_PAIR_OUT)"; exit 1; }
	./$(OBJ_DIR)/torirspack$(PLATFORM_EXE_SUFFIX) stamp-check $(abspath $(MAPED_PAIR_OUT))/client \
		$(abspath $(MAPED_PAIR_OUT))/server || { rm -rf "$(MAPED_PAIR_OUT)"; exit 1; }

# The build's world against the editor's (editor_alloc.h Editor_AllocWorld,
# whose own cases are in test-editor-alloc), on a fixture tree: the pack
# revconfig's own name, not the first world its [sources] lists
# (torirs_extras), a frozen revision with a folder still its own pair (osrs1),
# osrs243 the tree's layout, and a world not made refused.
.PHONY: test-maped-world print-maped-world
print-maped-world:
	@echo "world=$(MAPED_WORLD) unmade=$(MAPED_PACK_UNMADE)"
test-maped-world:
	@d="$(abspath $(OBJ_DIR))/tmp/maped_world"; rm -rf "$$d"; \
	for w in torirs torirs_extras osrs1; do mkdir -p "$$d/configs/$$w" && echo "$$w" > "$$d/configs/$$w/.revision"; done; \
	mkdir -p "$$d/configs/osrs243" "$$d/configs/half"; fail=0; \
	expect() { got=$$($(MAKE) -s --no-print-directory print-maped-world TORIRSSERVER_CONTENT_DIR="$$d" MAPED_PACK_REVCONFIG="$$1"); \
		if [ "$$got" = "$$2" ]; then echo "ok: $$1 -> $$got"; else echo "FAIL: $$1 -> '$$got', expected '$$2'"; fail=1; fi; }; \
	expect torirs "world=torirs unmade="; \
	expect torirs_extras "world=torirs_extras unmade="; \
	expect osrs1 "world=osrs1 unmade="; \
	expect osrs243 "world= unmade="; \
	expect half "world= unmade=half"; \
	expect osrs "world= unmade=osrs"; \
	expect osrs24x "world= unmade=osrs24x"; \
	expect "" "world= unmade="; \
	if $(MAKE) -s --no-print-directory maped-pack-revconfig TORIRSSERVER_CONTENT_DIR="$$d" MAPED_PACK_REVCONFIG=half \
		> "$$d/half.log" 2>&1; then echo "FAIL: maped-pack-revconfig built the unmade world half"; fail=1; \
	elif grep -q "configs/half/.revision" "$$d/half.log"; then echo "ok: an unmade world is refused, naming its marker"; \
	else echo "FAIL: the refusal does not name configs/half/.revision: $$(cat "$$d/half.log")"; fail=1; fi; \
	exit $$fail
test-editor: test-maped-world

ifneq ($(MAPED_WORLD),)
# A world: BUILD packs, the client cache and RUN all build the one pair.
.PHONY: maped-lane-packs
maped-lane-packs: maped-world-pair
else
# BUILD packs on a lane: the seed, then the tree's own packs target.
.PHONY: maped-lane-packs
maped-lane-packs: maped-lane-seed | maped-pack-revconfig
	@$(MAKE) --no-print-directory torirsserver-packs
endif

.PHONY: maped-run-build maped-run-tools
maped-run-tools: maped-lane-seed
	@$(SUBMAKE) --no-print-directory -C $(RSCACHE_DIR)/tools cachepack > /dev/null

# No id step: a var or record of ours is a bare line of pack/<rev>/<ns>.names and
# both halves number the tree's tables themselves, by the one rule
# (3rd/rscache/src/rscache_nameids.h), so they agree without a write between
# them (until the name tables, tools/ss_allocate.py ran here first and wrote
# ids into the tree the client half was reading).

# Non-empty under `make maped-run-build`: maped-run-tools built cachepack, so
# neither half (maped-client-cache, torirsserver-packs in src/makefile) asks
# its makefile again: 0.12 s on each half of every RUN.
MAPED_RUN_TOOLS_BUILT := $(filter maped-run-build,$(MAKECMDGOALS))
ifneq ($(MAPED_RUN_TOOLS_BUILT),)
torirsserver-packs maped-client-cache: | maped-run-tools
endif

ifneq ($(MAPED_WORLD),)
maped-run-build: maped-world-pair
else
maped-run-build: torirsserver-packs maped-client-cache
ifneq ($(filter maped-run-build maped-client-cache,$(MAKECMDGOALS)),)
torirsserver-packs maped-client-cache: | maped-pack-revconfig
endif
endif

# ---------------------------------------------------------------------------
# BUILD, RUN and the live link against a real ToriRSMapEd (no chrome): the
# test BuildRunner records the make lines and answers from a script; a python
# MOCK CONTROL-LINK PEER (editor/live/test/mock_control_peer.py, brief section
# 4 over real TCP) stands in for the game server, attached by address and then
# LAUNCHED as the lane's torirsserver beside a fake js5_server. Covers RUN's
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
		$(OBJ_DIR)/tmp/live_editor/content/server/scripts/osrs243/areas/edited/configs
	# The tree names its revision: the edited spawns go in its folder.
	printf '[cache]\nrev_name = osrs243\n' > $(OBJ_DIR)/tmp/live_editor/content/meta.ini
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
# The incremental client pack (cp_incremental.h) on a miniature tree copied
# under $(OBJ_DIR)/tmp/cp_incremental: meta.ini, content.ini, fields/, pack/,
# configs/osrs243/all.{underlay,overlay,varp} and the raw config groups. Only the
# changed type repacks, only its archive is written, the reference table is
# bumped, the result equals a full pack's, a comment edit writes nothing, and
# maped-client-cache drives it (and refuses a cache inside the tree).
CP_INCREMENTAL_TEST_OBJS = rscache_unity.o bzip.o bzip_encode.o miniz.o xteas.o
.PHONY: test-cp-incremental
test-cp-incremental:
	mkdir -p $(OBJ_DIR)
	$(SUBMAKE) --no-print-directory -C $(RSCACHE_DIR)/tools cachepack > /dev/null
	$(MAKE) $(addprefix $(OBJ_DIR)/,$(CP_INCREMENTAL_TEST_OBJS))
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cp_incremental_test $(TORIMEM_SRCS) \
		editor/live/test/cp_incremental_test.c \
		$(addprefix $(OBJ_DIR)/,$(CP_INCREMENTAL_TEST_OBJS)) -lm $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/cp_incremental
	mkdir -p $(OBJ_DIR)/tmp/cp_incremental/src/configs/osrs243
	cp $(EDITOR_CONTENT_DIR)/meta.ini $(EDITOR_CONTENT_DIR)/content.ini $(OBJ_DIR)/tmp/cp_incremental/src/
	cp -R $(EDITOR_CONTENT_DIR)/fields $(EDITOR_CONTENT_DIR)/pack $(OBJ_DIR)/tmp/cp_incremental/src/
	cp $(EDITOR_CONTENT_DIR)/configs/osrs243/all.underlay $(EDITOR_CONTENT_DIR)/configs/osrs243/all.underlay.compack \
		$(EDITOR_CONTENT_DIR)/configs/osrs243/all.overlay $(EDITOR_CONTENT_DIR)/configs/osrs243/all.overlay.compack \
		$(EDITOR_CONTENT_DIR)/configs/osrs243/all.varp $(EDITOR_CONTENT_DIR)/configs/osrs243/all.varp.compack \
		$(EDITOR_CONTENT_DIR)/configs/osrs243/config_* $(OBJ_DIR)/tmp/cp_incremental/src/configs/osrs243/
	./$(OBJ_DIR)/cp_incremental_test $(abspath $(OBJ_DIR)/tmp/cp_incremental) $(CACHEPACK_BIN) \
		$(MAKE) $(SRC_DIR)

EDITOR_TREE_TESTS += test-cp-incremental

# ---------------------------------------------------------------------------
# The Live panel on the real chrome model over a raw connection to a real
# ToriRSMapEd (test runner, native link) and the mock control-link peer:
# hidden at registration, Attach, Follow (subscribe + STATE_LIVE_FOCUS),
# teleport to the selection, the cheat line, RUN, Build packs, a focus from
# another window, Detach. Links the client's objects minus main.o, as
# test-editor-panels does. Writes only under $(OBJ_DIR)/tmp/live_panel.
.PHONY: test-live-panel
ifeq ($(OS),Windows_NT)
test-live-panel:
	@echo "test-live-panel: SKIPPED on Windows: a POSIX test harness (fork, BSD sockets, /bin/sh fakes for the client and the game server): run it on Linux or macOS; on Windows the paths it covers were run by hand (docs/MAPED_STATUS.md, Windows run)"
else
test-live-panel:
	mkdir -p $(OBJ_DIR)
	$(MAKE) $(filter-out $(OBJ_DIR)/main.o,$(OBJS))
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/live_panel_test editor/live/test/live_panel_test.c \
		$(filter-out $(OBJ_DIR)/main.o,$(OBJS)) $(LDFLAGS) $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/live_panel
	mkdir -p $(OBJ_DIR)/tmp/live_panel/content/maps
	cp $(EDITOR_TREE_MAPS)/m50_50.jm2 $(EDITOR_TREE_MAPS)/m50_50.jl2 \
		$(OBJ_DIR)/tmp/live_panel/content/maps/
	cp editor/live/test/mock_control_peer.py $(OBJ_DIR)/tmp/live_panel/
	./$(OBJ_DIR)/live_panel_test $(abspath $(OBJ_DIR)/tmp/live_panel) \
		$(abspath $(OBJ_DIR)/tmp/live_panel/mock_control_peer.py) $(REPO_ROOT)
endif

EDITOR_TREE_TESTS += test-live-panel
