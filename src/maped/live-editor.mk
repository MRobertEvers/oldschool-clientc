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
#   make -C src maped-client-cache MAPED_LIVE_CACHE=<session live dir>/cache \
#       [TORIRSSERVER_CONTENT_DIR=<tree>] [MAPED_MAP_ARCHIVES=<list>]
#
# Refuses a live cache inside the content tree: the tree is a build's input.
MAPED_LIVE_CACHE ?=
MAPED_MAP_ARCHIVES ?=
MAPED_CACHE_REV ?= $(OSRS_REV)
.PHONY: maped-client-cache
# MAPED_WORLD: see maped-world-pair below.
MAPED_WORLD := $(if $(MAPED_PACK_REVCONFIG),$(if $(filter-out $(OSRS_REV),$(MAPED_PACK_REVCONFIG)),$(if $(wildcard $(TORIRSSERVER_CONTENT_DIR)/pack/$(MAPED_PACK_REVCONFIG)/pack_revconfig_$(MAPED_PACK_REVCONFIG).ini),$(MAPED_PACK_REVCONFIG),),),)
# A labelled revision is a name tools/pack_revconfig_init.py's is_labelled
# matches, ^osrs[0-9]+$ (editor_alloc.h Editor_AllocIsLabelledRevision):
# non-empty when $1 is one.
maped_no_digits = $(subst 0,,$(subst 1,,$(subst 2,,$(subst 3,,$(subst 4,,$(subst 5,,$(subst 6,,$(subst 7,,$(subst 8,,$(subst 9,,$1))))))))))
maped_labelled = $(if $(filter osrs%,$1),$(if $(patsubst osrs%,%,$1),$(if $(call maped_no_digits,$(patsubst osrs%,%,$1)),,yes),),)
# A name that is neither a world (MAPED_WORLD) nor a labelled revision: a
# world not made yet (no pack/<name>/pack_revconfig_<name>.ini). The editor refuses to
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
# write, and on a fresh session each is a full repack of about 20 s, one after the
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
# A BRAND-NEW session (no pack.manifest in SERVPACK_OUT / TORIRSSERVER_SCRIPT_OUT)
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
.PHONY: maped-live-seed
maped-live-seed:
	@seed() { \
		dst="$$1"; src="$$2"; what="$$3"; \
		[ -n "$$dst" ] || return 0; \
		[ ! -e "$$dst/pack.manifest" ] || return 0; \
		[ -e "$$src/pack.manifest" ] || return 0; \
		[ ! -e "$$src/.pack.lock" ] || { echo "maped-live-seed: $$what: the tree's is being written ($$src/.pack.lock); building it instead"; return 0; }; \
		rm -rf "$$dst"; mkdir -p "$$(dirname "$$dst")"; cp -R "$$src" "$$dst" && rm -f "$$dst/.pack.lock"; \
		echo "maped-live-seed: $$what seeded from $$src"; \
	}; \
	seed "$(SERVPACK_OUT)" "$(TORIRSSERVER_CONTENT_DIR)/server/pack" "server pack"; \
	seed "$(TORIRSSERVER_SCRIPT_OUT)" "$(abspath $(TORIRSSERVER_CONTENT_DIR))/$(call WORLD_SCRIPTS_DIR,$(OSRS_REV))" "script pack"

# The manifest's pack revconfig, regenerated from the session's tree before
# anything packs (the owner's ruling of 2026-12-11): a Save that adds a name
# (New quest) or a world's own record or square leaves pack/<name>/'s
# generated files stale, and check-pack-revconfigs stays strict. The same
# generator `make pack-revconfig-<name>` runs; MAPED_PACK_REVCONFIG is the
# name (torirs, osrs243), empty for a session that named none.
.PHONY: maped-pack-revconfig
maped-pack-revconfig:
	@test -z "$(MAPED_PACK_UNMADE)" || { echo "maped-pack-revconfig: $(MAPED_PACK_UNMADE) is not a world yet: no $(TORIRSSERVER_CONTENT_DIR)/pack/$(MAPED_PACK_UNMADE)/pack_revconfig_$(MAPED_PACK_UNMADE).ini (refused, not built as the tree's layout)" >&2; exit 2; }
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
# MAPED_WORLD is MAPED_PACK_REVCONFIG when the session's tree has its pack
# revconfig (pack/<world>/pack_revconfig_<world>.ini) and it is not the tree's
# own revision (OSRS_REV, whose layout is the tree's), else empty: a world is
# what its inis say, never a marker file.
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
# The steps (the scripts' compile, the world map's and the pack folder's
# regeneration, the pair build and its stamp check) are ONE program,
# `torirspack submit` (src/torirspack/torirspack_submit.h), which the editor
# server runs itself for every Submit after the session's first: on Windows
# this make's parse, its tools' sub-make and its shell lines were ~7 s of a
# Submit that changed one script (2026-12-13). This target is that program
# after the tools step (a hand build, and a session's first build).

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
	$(file >$(OBJ_DIR)/torirspack.tools.list,$(abspath $(MAPED_TOOLS_SOURCES)))
	$(abspath $(TORIRSPACK_BIN)) tools-stamp $(OBJ_DIR)/torirspack.tools.stamp $(OBJ_DIR)/torirspack.tools.list

.PHONY: maped-world-pair
maped-world-pair: maped-world-tools
	@test -n "$(MAPED_WORLD)" || { echo "maped-world-pair: $(MAPED_PACK_REVCONFIG) is not a world (no pack/$(MAPED_PACK_REVCONFIG)/pack_revconfig_$(MAPED_PACK_REVCONFIG).ini, or the tree's own revision $(OSRS_REV))" >&2; exit 2; }
	@test -n "$(MAPED_PAIR_OUT)" || { echo "maped-world-pair: MAPED_PAIR_OUT (the new pair's folder) is required" >&2; exit 2; }
	$(abspath $(TORIRSPACK_BIN)) submit --content $(abspath $(TORIRSSERVER_CONTENT_DIR)) \
		--world $(MAPED_WORLD) --pair-out $(abspath $(MAPED_PAIR_OUT)) \
		$(if $(MAPED_PAIR_PREVIOUS),--pair-previous $(abspath $(MAPED_PAIR_PREVIOUS))) \
		--session $(MAPED_SESSION_DIR) --scripts $(MAPED_WORLD_SCRIPTS) --repo $(REPO_ROOT) \
		--cache-base $(abspath $(TORIRSSERVER_CACHE_BASE)) --sscompile $(abspath $(SSC_BIN))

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
	for w in torirs torirs_extras osrs1 osrs243; do mkdir -p "$$d/pack/$$w" && printf '[pack]\n' > "$$d/pack/$$w/pack_revconfig_$$w.ini"; done; \
	mkdir -p "$$d/pack/half"; fail=0; \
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
	elif grep -q "pack/half/pack_revconfig_half.ini" "$$d/half.log"; then echo "ok: an unmade world is refused, naming its revconfig"; \
	else echo "FAIL: the refusal does not name pack/half/pack_revconfig_half.ini: $$(cat "$$d/half.log")"; fail=1; fi; \
	exit $$fail
test-editor: test-maped-world

# The Submit driver's two checks against their python twins
# (tools/test_unchanged_stamp.py): the generators' stamp (held and not held
# alike, the racy rule) and each world's arguments (tools/revconfig_new.py
# make-args).
.PHONY: test-torirspack-submit
test-torirspack-submit: torirspack
	cd $(REPO_ROOT) && $(if $(filter Windows_NT,$(OS)),python,python3) tools/test_unchanged_stamp.py \
		$(abspath $(TORIRSPACK_BIN)) $(TORIRSSERVER_CONTENT_DIR)
test-editor: test-torirspack-submit

ifneq ($(MAPED_WORLD),)
# A world: BUILD packs, the client cache and RUN all build the one pair.
.PHONY: maped-live-packs
maped-live-packs: maped-world-pair
else
# BUILD packs on a session: the seed, then the tree's own packs target.
.PHONY: maped-live-packs
maped-live-packs: maped-live-seed | maped-pack-revconfig
	@$(MAKE) --no-print-directory torirsserver-packs
endif

.PHONY: maped-run-build maped-run-tools
maped-run-tools: maped-live-seed
	@$(SUBMAKE) --no-print-directory -C $(RSCACHE_DIR)/tools cachepack > /dev/null

# No id step: a var or record of ours is a bare line of pack/<world>/<ns>.pack and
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
# the files the revision's underlay, overlay and varp lists name and the raw
# config groups (the revision's config_<n> tables). Only the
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
	# The three types' records: the files the revision's lists name, where
	# they are (the export today; the homes and the dump once organized).
	for type in underlay overlay varp; do \
		for f in $$(sed -e 's#//.*##' $(EDITOR_CONTENT_DIR)/pack/osrs243/$$type.packsources); do \
			mkdir -p $(OBJ_DIR)/tmp/cp_incremental/src/$$(dirname $$f); \
			cp $(EDITOR_CONTENT_DIR)/$$f $(OBJ_DIR)/tmp/cp_incremental/src/$$f; \
		done; \
	done
	# The tree is packed from its lists alone (cachepack cp_walk_content), so
	# every other list of the miniature names nothing.
	for l in $(OBJ_DIR)/tmp/cp_incremental/src/pack/osrs243/*.packsources; do \
		case $$l in */underlay.packsources|*/overlay.packsources|*/varp.packsources) ;; \
		*) printf '// nothing: the miniature packs three types\n' > $$l;; esac; \
	done
	cp $(EDITOR_CONTENT_DIR)/configs/osrs243/config_* $(OBJ_DIR)/tmp/cp_incremental/src/configs/osrs243/
	./$(OBJ_DIR)/cp_incremental_test $(abspath $(OBJ_DIR)/tmp/cp_incremental) $(CACHEPACK_BIN) \
		$(MAKE) $(SRC_DIR)

EDITOR_TREE_TESTS += test-cp-incremental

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
