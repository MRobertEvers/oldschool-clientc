# toribench: every ToriDraw kernel, on every ISA this machine can run.
#
#   make -C 3rd/toridraw/bench/toribench            build
#   make -C 3rd/toridraw/bench/toribench run        build, then the quick run
#   make -C 3rd/toridraw/bench/toribench check      pictures and coverage
#
# or, from the project's own Makefile: make -C src bench-toridraw
#
# ToriDraw picks its ISA with the preprocessor, so a LANE is the library
# compiled again. Each lane is a shared library with one exported symbol, and
# the program loads the ones this CPU can run.
#
# NO_SDL=1 leaves the viewer out, and with it the need for SDL.

HERE := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
LIB := $(abspath $(HERE)/../..)
BMP := $(abspath $(LIB)/../bmp)
OUT ?= $(HERE)build
CC ?= cc
ARCH ?= $(shell uname -m)
SYSTEM := $(shell uname -s)

# The library's own release flags (src/Makefile, OPT=1). LTO is left out: it
# would let the linker specialise a kernel for this program.
OPT := -O3 -fomit-frame-pointer
COMMON := -std=gnu11 $(OPT) $(ARCH_FLAGS) -I$(HERE) -I$(LIB) -I$(BMP)
# No fused multiply-add in scene code: it rounds once where x86-64 rounds twice,
# and a scene must be the same everywhere.
HOST_FLAGS := $(COMMON) -ffp-contract=off -Wall -Wextra -I$(HERE)painter -I$(HERE)painter/shim
LANE_FLAGS := $(COMMON) -DNDEBUG -w -fvisibility=hidden
PAINTER_FLAGS := $(COMMON) -DNDEBUG -w -I$(HERE)painter -I$(HERE)painter/shim -MMD -MP

ASM := $(LIB)/impl/raster/asm
NO_SIMD := -DNEON_DISABLED=1 -DAVX2_DISABLED=1 -DSSE41_DISABLED=1 -DSSE2_DISABLED=1 -DSSE_DISABLED=1

ifeq ($(SYSTEM),Darwin)
SUFFIX := .dylib
SHARED := -dynamiclib
else
SUFFIX := .so
SHARED := -shared -Wl,-Bsymbolic
LANE_PIC := -fPIC
LDLIBS += -ldl
endif
LDLIBS += -lm

# --- Lanes. LANE_<name> is its flags, ASM_<name> its assembly. -------------
LANE_scalar := $(NO_SIMD)

ifneq ($(filter arm64 aarch64,$(ARCH)),)
LANES := scalar neon neon-asm
LANE_neon-asm := -DTORIDRAW_FLAT_TRI_NEON_ASM=1 -DTORIDRAW_GOURAUD_TRI_NEON_ASM=1 \
	-DTORIDRAW_TEXTRI_NEON_ASM=1
ASM_neon-asm := $(ASM)/tri.flat.presorted.aarch64.S $(ASM)/tri.gouraudhsllightness.presorted.aarch64.S \
	$(ASM)/tri.tex.presorted.aarch64.S
ifeq ($(SYSTEM),Darwin)
# Mach-O only, as in src/Makefile.
LANE_neon-asm += -DTORIDRAW_APPLE_NEON_PROJECTION_ASM=1
ASM_neon-asm += $(LIB)/impl/projection/projection.perspective.prepared.aarch64.S
endif
endif

ifneq ($(filter armv7%,$(ARCH)),)
ARCH_FLAGS ?= -march=armv7-a -mfpu=neon -mfloat-abi=softfp
LANES := scalar neon neon-asm
LANE_neon-asm := -DTORIDRAW_FLAT_TRI_NEON_ASM=1 -DTORIDRAW_GOURAUD_TRI_NEON_ASM=1 \
	-DTORIDRAW_TEXTRI_NEON_ASM=1
ASM_neon-asm := $(ASM)/tri.flat.presorted.aarch32.S $(ASM)/tri.gouraudhsllightness.presorted.aarch32.S \
	$(ASM)/tri.tex.presorted.aarch32.S
endif

ifneq ($(filter x86_64 amd64,$(ARCH)),)
LANES := scalar sse-float sse2 sse41 avx2
# The compiler may use SSE2 anywhere on x86-64. This lane is about which of the
# library's kernels are chosen, not about what a Pentium III could run.
LANE_sse-float := -DSSE2_DISABLED=1 -DSSE41_DISABLED=1 -DAVX2_DISABLED=1
LANE_sse2 := -mno-sse3 -mno-ssse3 -mno-sse4.1
LANE_sse41 := -msse4.1
LANE_avx2 := -mavx2
endif

PROGRAM := $(OUT)/toribench
LANE_FILES := $(LANES:%=$(OUT)/lane-%$(SUFFIX))
HOST_SOURCES := tb_main.c tb_suite.c tb_report.c tb_contest.c tb_timer.c tb_draw.c tb_world.c \
	tb_scene.c tb_mesh.c tb_models_people.c tb_models_nature.c tb_models_built.c tb_models_places.c tb_textures.c \
	tb_window.c
HOST_OBJECTS := $(HOST_SOURCES:%.c=$(OUT)/%.o)
PAINTER_OBJECTS := $(OUT)/painter/painters.o $(OUT)/painter/painters_cull_project.o \
	$(OUT)/painter/scene_occluders.o $(OUT)/painter/shared_tables.o

ifeq ($(NO_SDL),1)
HOST_FLAGS += -DTB_NO_SDL=1
else
SDL_CFLAGS ?= $(shell sdl2-config --cflags)
SDL_LIBS ?= $(shell sdl2-config --libs)
$(OUT)/tb_window.o: HOST_FLAGS += $(SDL_CFLAGS)
endif

.PHONY: all run full window check self-test coverage clean
all: $(PROGRAM) $(LANE_FILES)

run: all
	$(PROGRAM) --quick

full: all
	$(PROGRAM) --full

window: all
	$(PROGRAM) --window

check: all coverage
	$(PROGRAM) --check

# One lane in four files, timed against itself. Everything should tie.
SELF_TEST_LANE := $(lastword $(LANES))
self-test: all
	for i in 1 2 3 4; do \
		cp $(OUT)/lane-$(SELF_TEST_LANE)$(SUFFIX) $(OUT)/lane-copy-$$i$(SUFFIX); done
	$(PROGRAM) --self-test --job opaque --scene village

coverage:
	python3 $(HERE)tb_coverage.py

$(OUT) $(OUT)/painter:
	mkdir -p $@

# Named objects, not a bare pattern: make 3.81 would take the first pattern that
# fits, and once built the painter with the host's flags, asserts and all. It is
# timed, so it is built as the client builds it.
$(filter-out %/shared_tables.o,$(PAINTER_OBJECTS)): $(OUT)/painter/%.o: $(HERE)painter/%.c | $(OUT)/painter
	$(CC) $(PAINTER_FLAGS) -c $< -o $@

# The painter's frustum test reads the library's sine tables.
$(OUT)/painter/shared_tables.o: $(LIB)/graphics/shared_tables.c | $(OUT)/painter
	$(CC) $(PAINTER_FLAGS) -c $< -o $@

$(HOST_OBJECTS): $(OUT)/%.o: $(HERE)%.c | $(OUT)
	$(CC) $(HOST_FLAGS) -MMD -MP -c $< -o $@

$(PROGRAM): $(HOST_OBJECTS) $(PAINTER_OBJECTS)
	$(CC) $(ARCH_FLAGS) -o $@ $^ $(SDL_LIBS) $(LDLIBS)

# Two steps, so that each lane has a dependency file naming every kernel in the
# library: an edited kernel must rebuild the lanes, or stale code is timed.
define LANE_RULE
$(OUT)/lane-$(1).o: $(HERE)tb_lane.c $(HERE)Makefile | $(OUT)
	$(CC) $(LANE_FLAGS) $(LANE_PIC) $(LANE_$(1)) -DTB_LANE_NAME='"$(1)"' -MMD -MP -c $$< -o $$@
$(OUT)/lane-$(1)$(SUFFIX): $(OUT)/lane-$(1).o $(ASM_$(1))
	$(CC) $(LANE_FLAGS) $(LANE_PIC) $(LANE_$(1)) $(SHARED) -o $$@ $$< \
		$(LIB)/toridraw_frame_ab.c $(ASM_$(1)) $(LDLIBS)
endef
$(foreach lane,$(LANES),$(eval $(call LANE_RULE,$(lane))))

# --- The web. ---------------------------------------------------------------
#
# WebAssembly has no dlopen worth timing, so both lanes are linked into one
# module. They define the same names, so the second lane is compiled twice: once
# to learn its global names, and again with a suffix on each of them. SSE4.1
# here is Emscripten's translation of it, and what the web client is built with.
#
#   make wasm && web/tb_web_run.py --out DIR -- --scene village
#   ./build/toribench --from DIR
WEB ?= $(OUT)/web
EMCC ?= emcc
EMNM ?= $(shell brew --prefix emscripten 2>/dev/null)/libexec/llvm/bin/llvm-nm
WEB_SIMD := -msimd128 -msse4.1
WEB_FLAGS := -std=gnu11 -O3 -D_GNU_SOURCE -I$(HERE) -I$(LIB) -I$(BMP)
WEB_LANE := $(WEB_FLAGS) -DNDEBUG -w
WEB_OBJECTS := $(filter-out $(WEB)/tb_window.o,$(HOST_SOURCES:%.c=$(WEB)/%.o))
WEB_PAINTER := $(WEB)/p_painters.o $(WEB)/p_painters_cull_project.o $(WEB)/p_scene_occluders.o

.PHONY: wasm
wasm: $(WEB)/toribench.js
	cp $(HERE)web/tb_web.html $(WEB)/

$(WEB):
	mkdir -p $@

$(WEB_OBJECTS): $(WEB)/%.o: $(HERE)%.c | $(WEB)
	$(EMCC) $(WEB_FLAGS) -DTB_STATIC_LANE=1 -DTB_STATIC_LANE_2=tb_lane_get_simd -DTB_NO_SDL=1 \
		-I$(HERE)painter -I$(HERE)painter/shim -MMD -MP -c $< -o $@
$(WEB)/tb_window.o: $(HERE)tb_window.c | $(WEB)
	$(EMCC) $(WEB_FLAGS) -DTB_STATIC_LANE=1 -DTB_NO_SDL=1 -MMD -MP -c $< -o $@
$(WEB_PAINTER): $(WEB)/p_%.o: $(HERE)painter/%.c | $(WEB)
	$(EMCC) $(WEB_LANE) -I$(HERE)painter -I$(HERE)painter/shim -MMD -MP -c $< -o $@

$(WEB)/lane-scalar.o: $(HERE)tb_lane.c | $(WEB)
	$(EMCC) $(WEB_LANE) $(NO_SIMD) -DTB_LANE_NAME='"wasm"' -MMD -MP -c $< -o $@
$(WEB)/lane-simd-names.o: $(HERE)tb_lane.c | $(WEB)
	$(EMCC) $(WEB_LANE) $(WEB_SIMD) -DTB_LANE_NAME='"wasm-simd"' -MMD -MP -c $< -o $@
$(WEB)/lane-simd-names.h: $(WEB)/lane-simd-names.o
	$(EMNM) --defined-only --extern-only --format=posix $< | \
		awk '{ print "#define " $$1 " " $$1 "_simd" }' > $@
$(WEB)/lane-simd.o: $(WEB)/lane-simd-names.h
	$(EMCC) $(WEB_LANE) $(WEB_SIMD) -DTB_LANE_NAME='"wasm-simd"' -include $< \
		-c $(HERE)tb_lane.c -o $@

$(WEB)/toribench.js: $(WEB_OBJECTS) $(WEB)/tb_window.o $(WEB_PAINTER) $(WEB)/lane-scalar.o \
		$(WEB)/lane-simd.o
	$(EMCC) -O3 -o $@ $^ -sINITIAL_MEMORY=1073741824 -sSTACK_SIZE=8388608 -sEXIT_RUNTIME=1 \
		-sENVIRONMENT=web -sABORTING_MALLOC=1

clean:
	rm -rf $(OUT)

-include $(wildcard $(OUT)/*.d $(OUT)/painter/*.d $(WEB)/*.d)
