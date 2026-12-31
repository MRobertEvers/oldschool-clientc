# globalraster: the frame kernels against each other.
#
#   make            build            make run      time them
#   make check      pixels: every frame kernel against the C painter
#
# Uses toribench's scenes, world painter and lanes, compiled into this
# directory's own build/.

HERE := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
TB := $(abspath $(HERE)/../toribench)
LIB := $(abspath $(HERE)/../..)
OUT ?= $(HERE)build
CC ?= cc
ARCH ?= $(shell uname -m)
SYSTEM := $(shell uname -s)
OPT := -O3 -fomit-frame-pointer
COMMON := -std=gnu11 $(OPT) $(ARCH_FLAGS) -I$(HERE) -I$(TB) -I$(LIB) -I$(LIB)/../bmp -MMD -MP
# No fused multiply-add in scene code: it rounds once where x86-64 rounds twice,
# and a scene must be the same everywhere.
HOST_FLAGS := $(COMMON) -ffp-contract=off -Wall -Wextra -DTB_NO_SDL=1 -I$(TB)/painter -I$(TB)/painter/shim
LANE_FLAGS := $(filter-out -MMD -MP,$(COMMON)) -DNDEBUG -w -fvisibility=hidden $(EXTRA)
PAINTER_FLAGS := $(COMMON) -DNDEBUG -w -I$(TB)/painter -I$(TB)/painter/shim
ASM := $(LIB)/impl/raster/asm
LDLIBS := -lm -lpthread

ifeq ($(SYSTEM),Darwin)
SUFFIX := .dylib
SHARED := -dynamiclib
else
SUFFIX := .so
SHARED := -shared -fPIC -Wl,-Bsymbolic
LDLIBS += -ldl
endif

# None of the library's vector kernels; the compiler may still find its own.
NO_SIMD := -DNEON_DISABLED=1 -DSSE_DISABLED=1 -DSSE2_DISABLED=1 -DSSE41_DISABLED=1 -DAVX2_DISABLED=1

ifneq ($(filter arm64 aarch64,$(ARCH)),)
LANES := neon neon-asm scalar
LANE_scalar := $(NO_SIMD)
LANE_neon-asm := -DTORIDRAW_FLAT_TRI_NEON_ASM=1 -DTORIDRAW_GOURAUD_TRI_NEON_ASM=1 \
	-DTORIDRAW_TEXTRI_NEON_ASM=1
ASM_neon-asm := $(ASM)/tri.flat.presorted.aarch64.S $(ASM)/tri.gouraudhsllightness.presorted.aarch64.S \
	$(ASM)/tri.tex.presorted.aarch64.S
ifeq ($(SYSTEM),Darwin)
LANE_neon-asm += -DTORIDRAW_APPLE_NEON_PROJECTION_ASM=1
ASM_neon-asm += $(LIB)/impl/projection/projection.perspective.prepared.aarch64.S
endif
else
LANES := avx2 sse2 scalar
LANE_avx2 := -mavx2 -mbmi -mbmi2
LANE_sse2 := -mno-sse3 -mno-ssse3 -mno-sse4.1
LANE_scalar := $(NO_SIMD)
endif

HOST_OBJECTS := $(OUT)/gr_main.o $(OUT)/gr_pool.o $(patsubst %,$(OUT)/%.o,tb_timer tb_draw tb_world \
	tb_scene tb_mesh tb_models_people tb_models_nature tb_models_built tb_models_places tb_textures)
PAINTER_OBJECTS := $(OUT)/painters.o $(OUT)/painters_cull_project.o $(OUT)/scene_occluders.o \
	$(OUT)/shared_tables.o
# Listed, not discovered: one command compiles several files, and each would
# overwrite the others' dependency file.
LANE_SOURCES := $(wildcard $(TB)/tb_lane.* $(TB)/tb_leaves*) \
	$(shell find $(LIB) -path $(LIB)/bench -prune -o \( -name '*.[ch]' -o -name '*.inc' \) -print)
SCENES := village forest vista hall marsh crowd lair falls fortis fortis2 ardougne elven \
	courtyard swamp
LANE_FILES := $(LANES:%=$(OUT)/gr-%$(SUFFIX))

.PHONY: all run check clean
all: $(OUT)/globalraster $(LANE_FILES)
run: all
	$(OUT)/globalraster
check: all
	@fail=0; for s in $(SCENES); do \
		$(OUT)/globalraster --check --scene $$s > $(OUT)/check-$$s.txt 2>&1 & done; wait; \
	for s in $(SCENES); do \
		printf '%-8s ' $$s; tail -1 $(OUT)/check-$$s.txt; \
		grep -q '^all agree' $(OUT)/check-$$s.txt || fail=1; done; exit $$fail

$(OUT):
	mkdir -p $@
$(filter-out %/shared_tables.o,$(PAINTER_OBJECTS)): $(OUT)/%.o: $(TB)/painter/%.c | $(OUT)
	$(CC) $(PAINTER_FLAGS) -c $< -o $@
$(OUT)/shared_tables.o: $(LIB)/graphics/shared_tables.c | $(OUT)
	$(CC) $(PAINTER_FLAGS) -c $< -o $@
$(OUT)/gr_%.o: $(HERE)gr_%.c | $(OUT)
	$(CC) $(HOST_FLAGS) -c $< -o $@
$(filter $(OUT)/tb_%.o,$(HOST_OBJECTS)): $(OUT)/%.o: $(TB)/%.c | $(OUT)
	$(CC) $(HOST_FLAGS) -c $< -o $@
$(OUT)/globalraster: $(HOST_OBJECTS) $(PAINTER_OBJECTS)
	$(CC) $(ARCH_FLAGS) -o $@ $^ $(LDLIBS)

define LANE_RULE
$(OUT)/gr-$(1)$(SUFFIX): $(LANE_SOURCES) $(ASM_$(1)) $(HERE)Makefile | $(OUT)
	$(CC) $(LANE_FLAGS) $(LANE_$(1)) -DTB_LANE_NAME='"$(1)"' $(SHARED) \
		-o $$@ $(TB)/tb_lane.c $(LIB)/toridraw_frame_ab.c $(ASM_$(1)) $(LDLIBS)
endef
$(foreach lane,$(LANES),$(eval $(call LANE_RULE,$(lane))))

# The web client's two builds: with WebAssembly SIMD, and without. One thread each.
#
#   make wasm
#   ../toribench/web/tb_web_run.py --site build/web-simd --processes 3 --out DIR -- --cores 0
EMCC ?= emcc
WEB_LANE_simd := -msimd128 -msse4.1
WEB_LANE_scalar := $(NO_SIMD)
WEB_HOST := $(HERE)gr_main.c $(HERE)gr_pool.c $(patsubst %,$(TB)/%.c,tb_timer tb_draw tb_world tb_scene \
	tb_mesh tb_models_people tb_models_nature tb_models_built tb_models_places tb_textures)
WEB_PAINTER := $(TB)/painter/painters.c $(TB)/painter/painters_cull_project.c $(TB)/painter/scene_occluders.c
WEB_FLAGS := -std=gnu11 -O3 -D_GNU_SOURCE -I$(HERE) -I$(TB) -I$(LIB) -I$(LIB)/../bmp -I$(TB)/painter -I$(TB)/painter/shim
.PHONY: wasm
wasm: $(OUT)/web-simd/toribench.js $(OUT)/web-scalar/toribench.js
# Named as the runner's page expects.
$(OUT)/web-%/toribench.js: $(LANE_SOURCES) $(WEB_HOST) $(HERE)Makefile
	mkdir -p $(dir $@)
	$(EMCC) $(WEB_FLAGS) $(WEB_LANE_$*) -DNDEBUG -w -DTB_LANE_NAME='"wasm-$*"' -c $(TB)/tb_lane.c -o $(dir $@)lane.o
	$(EMCC) $(WEB_FLAGS) -w -DGR_STATIC_LANE=1 -DTB_NO_SDL=1 -o $@ $(WEB_HOST) $(WEB_PAINTER) $(dir $@)lane.o \
		-sINITIAL_MEMORY=1073741824 -sSTACK_SIZE=8388608 -sEXIT_RUNTIME=1 -sENVIRONMENT=web -sABORTING_MALLOC=1
	cp $(TB)/web/tb_web.html $(dir $@)

clean:
	rm -rf $(OUT)
-include $(wildcard $(OUT)/*.d)
