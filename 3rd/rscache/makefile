# rscache standalone build + test runner.
#
# The client links rscache through src/makefile, which compiles
# rscache_unity.c as a single translation unit. This makefile exists so the
# library can be built and tested on its own:
#
#   make -C 3rd/rscache            # compile the unity TU (syntax/warning gate)
#   make -C 3rd/rscache test       # unit tests
#   make -C 3rd/rscache clean
#
# Unlike src/makefile (which compiles rscache with -w), this build turns
# warnings on. Keep it that way: it is the only place rscache's own diagnostics
# are visible.

CC      ?= cc
THIRD   := ..
BUILD   := build

INCLUDES := -Iinclude -Isrc -I. -I$(THIRD)/bzip -I$(THIRD)/miniz -I$(THIRD)/xteas -I$(THIRD)/ini

# -Wno-unused-parameter: decoders take a revision they may not consult yet.
# -Wno-pointer-sign: archives are char* on disk and uint8_t* in the buffer.
WARNINGS := -Wall -Wextra -Wno-unused-parameter -Wno-pointer-sign

CFLAGS  ?= -std=c11 -g -O0 -fno-omit-frame-pointer
CFLAGS  += $(INCLUDES) $(WARNINGS) -MMD -MP

# The vendored deps are third-party sources; build them at -O3 without our
# warning set, matching how src/makefile treats them.
DEP_CFLAGS := -std=c11 -O3 -g -w $(INCLUDES)
# The library calls sinf/cosf; glibc keeps them in libm, macOS links it implicitly.
LDLIBS  ?= -lm

UNITY_OBJ := $(BUILD)/rscache_unity.o
DEP_OBJS  := $(BUILD)/bzip.o $(BUILD)/bzip_encode.o $(BUILD)/miniz.o $(BUILD)/xteas.o
LIB_OBJS  := $(UNITY_OBJ) $(DEP_OBJS)

# One binary per test source. Tests that need a cache directory on disk skip
# themselves when it is absent, so `make test` is always runnable.
TEST_SRCS := $(wildcard test/test_*.c)
TEST_BINS := $(patsubst test/%.c,$(BUILD)/%,$(TEST_SRCS))

# Where the cache corpus lives, for the round-trip suite. Override to point at a
# different set: make test CACHE_ROOT=/path/to/caches
CACHE_ROOT ?= $(THIRD)/..

.PHONY: all test clean tools check-forms test-exact
.DEFAULT_GOAL := all

all: $(UNITY_OBJ)

tools: all
	$(MAKE) -C tools

# pack(unpack(cache)) gives the cache back byte for byte: every group's stored
# container and every reference table, with no base cache (cachepack exact).
# Not part of `test`: it unpacks a whole cache. Takes ~30 s on cache.osrs1;
#   make -C 3rd/rscache test-exact EXACT_CACHE=../../cache.osrs243 EXACT_REV=osrs243
# needs ~2 GB of scratch and minutes.
EXACT_CACHE ?= $(CACHE_ROOT)/cache.osrs1
EXACT_REV   ?= osrs1
EXACT_TMP   ?= $(BUILD)/exact_$(EXACT_REV)
CACHEPACK   := tools/cachepack/cachepack
EXACT_WORLD  = $(EXACT_TMP)/tree/pack/$(EXACT_REV)

# The export is packed as its world: the pack revconfig and the lists the
# unpack writes beside it.
test-exact: tools
	rm -rf $(EXACT_TMP)
	mkdir -p $(EXACT_TMP)
	$(CACHEPACK) unpack --cache $(EXACT_CACHE) --rev $(EXACT_REV) --src $(EXACT_TMP)/tree \
		--assets > $(EXACT_TMP)/unpack.log 2>&1 || (tail -20 $(EXACT_TMP)/unpack.log; exit 1)
	$(CACHEPACK) exact --cache $(EXACT_CACHE) --revconfig $(EXACT_WORLD)/pack_revconfig_$(EXACT_REV).ini \
		--tmp $(EXACT_TMP)/gate
	rm -rf $(EXACT_TMP)

# Forms take bytes, never a profile; revision tables and slot initialisers are
# data. Must print `total 0` (src/forms/README.md).
check-forms:
	python3 tools/check_forms.py

$(BUILD):
	mkdir -p $(BUILD)

$(UNITY_OBJ): rscache_unity.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/bzip.o: $(THIRD)/bzip/bzip.c | $(BUILD)
	$(CC) $(DEP_CFLAGS) -c $< -o $@

# The encoder is ours, not vendored, so it builds with the warning set on.
$(BUILD)/bzip_encode.o: $(THIRD)/bzip/bzip_encode.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/miniz.o: $(THIRD)/miniz/miniz.c | $(BUILD)
	$(CC) $(DEP_CFLAGS) -c $< -o $@

$(BUILD)/xteas.o: $(THIRD)/xteas/xteas.c | $(BUILD)
	$(CC) $(DEP_CFLAGS) -c $< -o $@

# The exact container writer (src/container_exact.c) and the vendored zlib and
# bzip2 it compresses with. Not in the unity TU: only the tools link it.
EXACT_DEFS := -DZ_PREFIX -DBZ_NO_STDIO
ZLIB_SRCS  := adler32 crc32 deflate trees zutil
BZIP2_SRCS := blocksort bzlib compress crctable decompress huffman randtable
EXACT_OBJS := $(BUILD)/container_exact.o $(patsubst %,$(BUILD)/zlib_%.o,$(ZLIB_SRCS)) \
	$(patsubst %,$(BUILD)/bzip2_%.o,$(BZIP2_SRCS))

$(BUILD)/container_exact.o: src/container_exact.c | $(BUILD)
	$(CC) $(CFLAGS) $(EXACT_DEFS) -I$(THIRD)/zlib -I$(THIRD)/bzip2 -c $< -o $@

$(BUILD)/zlib_%.o: $(THIRD)/zlib/%.c | $(BUILD)
	$(CC) -std=gnu11 -O3 -g -w $(EXACT_DEFS) -c $< -o $@

$(BUILD)/bzip2_%.o: $(THIRD)/bzip2/%.c | $(BUILD)
	$(CC) -std=gnu11 -O3 -g -w $(EXACT_DEFS) -c $< -o $@

$(BUILD)/test_container_exact: test/test_container_exact.c $(LIB_OBJS) $(EXACT_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) -Itest -o $@ $< $(LIB_OBJS) $(EXACT_OBJS) $(LDLIBS)

$(BUILD)/%: test/%.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) -Itest -Itools/common -o $@ $< $(LIB_OBJS) $(LDLIBS)

# The pack-file suite is the exception: `pack/<rev>/<ns>.pack` is text, so it links
# tools/port_lostcity/lc_pack.c and none of the cache library. It lives here
# rather than under tools/ because the file format is the contract between the
# tools and the content tree, and a contract wants a test that runs on every
# `make test` — not only when someone remembers to build the tools.
$(BUILD)/lc_pack.o: tools/port_lostcity/lc_pack.c | $(BUILD)
	$(CC) $(CFLAGS) -Itools/common -Itools/port_lostcity -c $< -o $@

$(BUILD)/test_pack: test/test_pack.c $(BUILD)/lc_pack.o | $(BUILD)
	$(CC) $(CFLAGS) -Itest -Itools/common -Itools/port_lostcity -o $@ $< $(BUILD)/lc_pack.o

# The revconfig suite reads the same group lines with lc_pack.c's reader too:
# the fields after a name are one grammar (src/rscache_packline.h).
$(BUILD)/test_packrevconfig: test/test_packrevconfig.c $(BUILD)/lc_pack.o $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) -Itest -Itools/common -Itools/port_lostcity -o $@ $< \
		$(BUILD)/lc_pack.o $(LIB_OBJS) $(LDLIBS)

$(BUILD)/cp_pack_ident.o: tools/cachepack/cp_pack_ident.c | $(BUILD)
	$(CC) $(CFLAGS) -Itools/cachepack -Itools/port_lostcity -Itools/common -c $< -o $@

$(BUILD)/test_pack_ident: test/test_pack_ident.c $(BUILD)/lc_pack.o $(BUILD)/cp_pack_ident.o $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) -Itest -Itools/common -Itools/port_lostcity -Itools/cachepack -o $@ $< \
		$(BUILD)/lc_pack.o $(BUILD)/cp_pack_ident.o $(LIB_OBJS) $(LDLIBS)

# The contract suite tests cachepack's sprite decode (tools/cachepack/cp_sprite.c)
# beside the library's: the two must read a pack the same way, and the file is
# small enough to link without the rest of cachepack.
$(BUILD)/cp_sprite.o: tools/cachepack/cp_sprite.c | $(BUILD)
	$(CC) $(CFLAGS) -Itools/cachepack -c $< -o $@

$(BUILD)/test_contract_fixes: test/test_contract_fixes.c $(BUILD)/cp_sprite.o $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) -Itest -Itools/common -Itools/cachepack -o $@ $< $(BUILD)/cp_sprite.o $(LIB_OBJS) $(LDLIBS)

# The field-register suite, for the same reason as the pack suite above:
# `fields/<type>.ini` is the contract between the packer that writes a server band
# and `src/torirsserver/torirs_server_servercodec.c` that reads it, and the two disagreeing
# is a failure with no error attached. A contract wants a test that runs on every
# `make test`, not one that runs when someone remembers to build the tools.
# The register and the band codec are the library's (rscache_register.c,
# rscache_band.c, in LIB_OBJS); cp_fields.o is cachepack's archive framing.
$(BUILD)/cp_fields.o: tools/cachepack/cp_fields.c | $(BUILD)
	$(CC) $(CFLAGS) -Itools/cachepack -c $< -o $@

$(BUILD)/test_fields: test/test_fields.c $(BUILD)/cp_fields.o $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) -Itest -Itools/cachepack -o $@ $< $(BUILD)/cp_fields.o $(LIB_OBJS) $(LDLIBS)

# The membership suite, here for the third instance of the same reason:
# `pack/<rev>/<ns>.client` and `pack/<rev>/<ns>.server` are the on-disk statement of which
# *entities* have a half on each side, they are authored text, and the migration
# that lands them rests on two emissions of the same content being byte-identical
# (docs/PACK_ENTITY_SPLIT_PLAN.md §4). Text needs no cache, so this never skips.
$(BUILD)/cp_membership.o: tools/cachepack/cp_membership.c | $(BUILD)
	$(CC) $(CFLAGS) -Itools/cachepack -c $< -o $@

$(BUILD)/test_membership: test/test_membership.c $(BUILD)/cp_membership.o | $(BUILD)
	$(CC) $(CFLAGS) -Itest -Itools/common -Itools/cachepack -o $@ $< $(BUILD)/cp_membership.o

# The bzip2 encoder is ours, so it is also checked against the reference bzip2
# binary — our own decoder agreeing with our own encoder is not proof.
# bzip.o too: the encoder allocates through g_bzip_allocator, which bzip.c
# defines. Linking the encoder alone was undefined on GNU ld.
$(BUILD)/bzip_interop_helper: test/bzip_interop_helper.c $(BUILD)/bzip_encode.o $(BUILD)/bzip.o | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $< $(BUILD)/bzip_encode.o $(BUILD)/bzip.o

# Run every test binary; fail the target if any one of them fails, but run them
# all first so a single invocation reports every broken codec.
test: $(TEST_BINS) $(BUILD)/bzip_interop_helper
	@status=0; \
	for bin in $(TEST_BINS); do \
		echo "==> $$bin"; \
		case "$$bin" in \
		*test_roundtrip) ./$$bin "$(CACHE_ROOT)" || status=1 ;; \
		*test_cs2) ./$$bin "$(CACHE_ROOT)" || status=1 ;; \
		*test_osrs1) ./$$bin "$(CACHE_ROOT)/cache.osrs1" || status=1 ;; \
		*test_db_encode) ./$$bin "$(CACHE_ROOT)/cache.osrs239" || status=1 ;; \
		*test_opcode_codec) ./$$bin "$(CACHE_ROOT)/cache.osrs239" || status=1 ;; \
		*test_dat1_encode) ./$$bin "$(CACHE_ROOT)/cache254" || status=1 ;; \
		*test_fields) ./$$bin "$(CACHE_ROOT)/OSRS-Content/osrs-content" || status=1 ;; \
		*test_packrevconfig) ./$$bin "$(CACHE_ROOT)/cache.osrs243" || status=1 ;; \
		*) ./$$bin || status=1 ;; \
		esac; \
	done; \
	echo "==> bzip2 interop"; \
	sh test/test_bzip_interop.sh $(BUILD)/bzip_interop_helper || status=1; \
	echo "==> cachepack fidelity"; \
	sh test/test_cachepack_fidelity.sh $(CACHE_ROOT) || status=1; \
	echo "==> cachepack typed values"; \
	sh test/test_cachepack_value_text.sh $(CACHE_ROOT) || status=1; \
	echo "==> cachepack npc recolall"; \
	sh test/test_cachepack_npc_recolall.sh || status=1; \
	echo "==> cachepack file()"; \
	sh test/test_cachepack_file_field.sh $(CACHE_ROOT) || status=1; \
	echo "==> cachepack import"; \
	sh test/test_cachepack_import.sh $(CACHE_ROOT) || status=1; \
	echo "==> dump_stats"; \
	sh test/test_dump_stats.sh $(CACHE_ROOT) $(BUILD) || status=1; \
	exit $$status

clean:
	rm -rf $(BUILD)

-include $(wildcard $(BUILD)/*.d)
