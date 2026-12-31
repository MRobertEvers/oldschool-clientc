# The v4 client. It links v3's leaf modules unchanged (v3_lib.mk) and replaces src/app and src/main.
#
#   make -C v4 -j8                    the client:   v4/build/$(B)/torirs4
#   make -C v4 -j8 B=mine             the same, in your own object directory
#   make -C v4 -j8 B=mine test        every v4 unit test
#   make -C v4 -j8 B=mine test-world  one (v4/test/world_test.c)
#   make -C v4 -j8 B=mine MODS="timing" test-frame_tier    only those directories
#   make -C v4 check                  memory, telemetry and layering rules
#   make -C v4 B=mine uncalled        what v3's app called and nobody does now, that is not in tools/uncalled.txt
#   make -C v4 commands               compile_commands.json, for the editor's "go to definition"
#   make -C v4 B=mine clean
#
# Asserts are on. RELEASE=1 turns them off. TELEMETRY=0 compiles telemetry out, v3's and v4's, and with
# it all that only measures (docs/TELEMETRY.md): give it a B of its own.
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
B ?= dev
OBJ := $(ROOT)/v4/build/$(B)
CC := cc
TELEMETRY ?= 1
OPT := $(if $(RELEASE),-O3 -DNDEBUG,-O2 -g)$(if $(filter 0,$(TELEMETRY)), -DTORIRS_TELEMETRY=0)
V3_CC := $(CC)
V3_OPT := $(OPT) -MMD -MP -w
V3_OBJS :=

.DEFAULT_GOAL := all
include $(ROOT)/v4/v3_lib.mk

INC := -I$(ROOT)/v4 -I$(ROOT)/src -I$(ROOT)/src/cs2vm2 -I$(ROOT) \
  -I$(ROOT)/3rd/rscache/include -I$(ROOT)/3rd/rscache/src -I$(ROOT)/3rd/toridraw -I$(ROOT)/3rd/trspk \
  -I$(ROOT)/3rd/bmp -I$(ROOT)/3rd/hmap -I$(ROOT)/3rd/miniz -I$(ROOT)/3rd/xteas -I$(ROOT)/3rd/sqlite -I$(ROOT)/3rd/stb \
  -I$(ROOT)/3rd/rsprot/src -I$(ROOT)/3rd/rsprot/include -I$(ROOT)/3rd/rsprot \
  -I/opt/homebrew/include -I/opt/homebrew/include/SDL2
CFLAGS := -std=c11 $(OPT) -Wall -Wextra -Wno-unused-parameter -Werror=incompatible-pointer-types \
  -Werror=implicit-function-declaration -MMD -MP -DTORIRS_HAVE_GL3=1 -DTORIRS_CHROME_NATIVE_AVAILABLE=1 -DTORIRS_LOC_PROVENANCE=0 -D_THREAD_SAFE $(INC)
LIBS := -L/opt/homebrew/lib -lSDL2 -framework OpenGL -framework Cocoa -framework WebKit \
  -framework UniformTypeIdentifiers -framework Carbon -lpthread -lm -lz

# MODS="scheduler" compiles only those directories: another's half-written file is not yours to wait for.
MODS ?= $(filter-out test build tools,$(patsubst $(ROOT)/v4/%/,%,$(wildcard $(ROOT)/v4/*/)))
GAME_SRCS := $(foreach d,$(filter-out platform,$(MODS)),$(wildcard $(ROOT)/v4/$(d)/*.c))
# Without the sound of a phone and of a browser: SDL has another here.
PLATFORM_SRCS := $(if $(filter platform,$(MODS)),$(filter-out %/sound_v3_device.c,$(wildcard $(ROOT)/v4/platform/*.c)))
MAIN_SRC := $(ROOT)/v4/platform/main.c
o = $(patsubst $(ROOT)/v4/%.c,$(OBJ)/v4/%.o,$(1))

LIBV3 := $(OBJ)/libv3.a
LIBGAME := $(OBJ)/libgame4.a
# For tests: the platform without its main(), as an archive, so that a test may have one of its files itself.
# None with MODS that leave out the platform.
LIBPLATFORM := $(if $(PLATFORM_SRCS),$(OBJ)/libplatform4.a)
TESTS := $(patsubst $(ROOT)/v4/test/%_test.c,test-%,$(wildcard $(ROOT)/v4/test/*_test.c))

.PHONY: FORCE all check commands dependencies uncalled test clean v3 $(TESTS)
all: $(OBJ)/torirs4
v3: $(LIBV3)

$(V3_OBJS): | $(OBJ)/v3
$(OBJ)/v3:
	@mkdir -p $@
$(LIBV3): $(V3_OBJS)
	@rm -f $@ && ar rcs $@ $^ 2>/dev/null
$(OBJ)/v4/%.o: $(ROOT)/v4/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
$(LIBGAME): $(call o,$(GAME_SRCS)) $(OBJ)/.mods
	@rm -f $@ && ar rcs $@ $(filter %.o,$^)
$(OBJ)/libplatform4.a: $(filter-out $(call o,$(MAIN_SRC)),$(call o,$(PLATFORM_SRCS))) $(OBJ)/.mods
	@rm -f $@ && ar rcs $@ $(filter %.o,$^)
# Relinked when MODS changes.
$(OBJ)/.mods: FORCE
	@mkdir -p $(OBJ); echo '$(MODS)' | cmp -s - $@ || echo '$(MODS)' > $@
FORCE:
$(OBJ)/torirs4: $(call o,$(PLATFORM_SRCS)) $(LIBGAME) $(LIBV3)
	$(CC) $(OPT) -o $@ $^ $(LIBS)
# x_alone_test.c links the module x and what of v3 it needs, and nothing else; but for the files in WITH_x.
WITH_duelisteners := interface/*.c
WITH_plugins := plugindrawing/drawing.c
WITH_pluginsnapshots := interface/*.c world/*.c
WITH_recipes := modelbuilder/model_build.c
WITH_sailing := world/*.c
WITH_scene := worker/vertex_maker.c
WITH_scheduler := timing/*.c
# The test compares it with v3's own, which stands in the file of all scripts' operations.
WITH_settings := game/v3_trace.c
WITH_worldbuilder := mapmaking/zone_models.c
.SECONDEXPANSION:
$(OBJ)/test/%_alone: $(OBJ)/v4/test/%_alone_test.o $$(call o,$$(wildcard $$(addprefix $$(ROOT)/v4/,$$*/*.c $$(WITH_$$*)))) $(LIBV3)
	@mkdir -p $(dir $@)
	$(CC) $(OPT) -o $@ $^ $(ALONE_LIBS) -lm
# What is under it this one asks the interface, the painter, the world and the assets, and with them comes all.
$(OBJ)/test/pointer_alone: $(LIBGAME)
$(OBJ)/test/pointer_alone: ALONE_LIBS := $(LIBV3) $(LIBS)
# A test links the game and v3, and the platform without its main().
$(OBJ)/test/%: $(OBJ)/v4/test/%_test.o $(LIBPLATFORM) $(LIBGAME) $(LIBV3)
	@mkdir -p $(dir $@)
	$(CC) $(OPT) -o $@ $^ $(LIBS)
$(TESTS): test-%: $(OBJ)/test/%
	cd $(ROOT) && $<
test: check dependencies uncalled $(TESTS)
# What each module needs to be linked by itself.
dependencies: $(OBJ)/torirs4
	@python3 $(ROOT)/v4/tools/dependencies.py $(OBJ)
# What v3's app called of the files that are linked here, and nobody calls any more.
uncalled: $(OBJ)/torirs4
	@python3 $(ROOT)/v4/tools/uncalled.py $(OBJ)
check:
	@python3 $(ROOT)/v4/tools/check_v4.py
commands:
	@python3 $(ROOT)/v4/tools/compile_commands.py
clean:
	rm -rf $(OBJ)

-include $(wildcard $(OBJ)/v3/*.d $(OBJ)/v4/*/*.d $(OBJ)/v4/*/*/*.d)
