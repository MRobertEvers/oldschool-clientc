# v4 for Windows, made on a Mac or on Linux with MinGW (macOS: brew install mingw-w64):
#
#   make -C v4/platform/win32 -j3                    32-bit, Windows XP and later: v4/build/win32/torirs4.exe
#   make -C v4/platform/win32 -j3 LANE=win64         64-bit, Windows 10 and later: v4/build/win64/torirs4.exe
#   make -C v4/platform/win32 -j3 DEBUG=1            with asserts, in v4/build/win32_debug
#   make -C v4/platform/win32 -j3 MEMPROF=1          at its end it lists who holds memory, in v4/build/win32_memprof:
#                                                    v3's src/platform/torirs_memprof_win32.c (TORIRS_MEMPROF_OUT)
#   make -C v4/platform/win32 check-image            what Windows XP would refuse to start (after a build)
#
# v3's sources and flags for the lane are read from v3's own Makefile (v4/tools/gen_v3_lib.py). It writes
# nothing outside v4/build. What each flag is for: src/platform/platform.mk, win32 and win64, and
# docs/platform_quirks.md, WINXP-ABI-001 and WIN64-ABI-001.
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../../..)
HERE := $(ROOT)/v4/platform/win32
LANE ?= win32
OBJ := $(ROOT)/v4/build/$(LANE)$(if $(DEBUG),_debug)$(if $(MEMPROF),_memprof)$(if $(filter 0,$(TELEMETRY)),_notelemetry)
EXE := $(OBJ)/torirs4.exe
TELEMETRY ?= 1

ifeq ($(LANE),win32)
TRIPLE := i686-w64-mingw32
# As v3's: XP's calls and no later ones, XP's msvcrt.dll and not the C library of Windows 10, SSE2.
ABI := -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 -march=pentium4 -mtune=generic -mfpmath=sse -mcrtdll=msvcrt-os
# MinGW's threads ask for snprintf when libmingwex, which has what it calls, has been searched for the last
# time: so it is asked for before.
ABI_LINK := -mcrtdll=msvcrt-os -Wl,--subsystem,console:5.01
LIBC := -Wl,-u,_snprintf -Wl,--start-group -lmingwex -lmsvcrt-os -Wl,--end-group
else ifeq ($(LANE),win64)
TRIPLE := x86_64-w64-mingw32
ABI := -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -march=x86-64 -mtune=generic
ABI_LINK := -Wl,--subsystem,console:6.0
else
$(error LANE=$(LANE): win32 or win64)
endif

V3_CC := $(TRIPLE)-gcc
# The names of the source files are in the program (ToriMem, assert), and it is copied to other machines: without
# where they lie on this one, which has its owner's name in it.
OPT := -ffile-prefix-map=$(ROOT)/= $(if $(DEBUG),-O2 -g -fno-omit-frame-pointer,-O3 -g1 -fomit-frame-pointer -DNDEBUG)$(if $(filter 0,$(TELEMETRY)), -DTORIRS_TELEMETRY=0)
ifdef MEMPROF
# As in v3's Makefile: each block has its place in the source, so ToriMem hands out blocks and no pages.
OPT += -DTORIRS_MEMPROF=1 -DTORIMEM_ARENAS=0 -fno-builtin-malloc -fno-builtin-calloc -fno-builtin-realloc -fno-builtin-free
WRAPPED := $(foreach name,malloc calloc realloc free strdup,-Wl,--wrap=$(name))
endif
V3_OPT := $(OPT) -MMD -MP -w
V3_OBJS :=

.DEFAULT_GOAL := all
-include $(OBJ)/v3_lib.mk
$(OBJ)/v3_lib.mk: $(ROOT)/src/makefile $(ROOT)/src/platform/platform.mk $(ROOT)/v4/tools/gen_v3_lib.py
	@mkdir -p $(OBJ)/v3
	cd $(ROOT) && python3 v4/tools/gen_v3_lib.py $(LANE) $@

INC := -I$(ROOT)/v4 -I$(ROOT)/src -I$(ROOT)/src/cs2vm2 -I$(ROOT) \
  -I$(ROOT)/3rd/rscache/include -I$(ROOT)/3rd/rscache/src -I$(ROOT)/3rd/toridraw -I$(ROOT)/3rd/trspk \
  -I$(ROOT)/3rd/bmp -I$(ROOT)/3rd/hmap -I$(ROOT)/3rd/miniz -I$(ROOT)/3rd/xteas -I$(ROOT)/3rd/sqlite -I$(ROOT)/3rd/stb \
  -I$(ROOT)/3rd/rsprot/src -I$(ROOT)/3rd/rsprot/include -I$(ROOT)/3rd/rsprot
CFLAGS := -std=c11 $(OPT) $(ABI) -Wall -Wextra -Wno-unused-parameter -Werror=incompatible-pointer-types \
  -Werror=implicit-function-declaration -MMD -MP -DTORIRS_HAVE_D3D9=1 -DD3D_DISABLE_9EX=1 \
  -DTORIRS_CHROME_NATIVE_AVAILABLE=1 -DTORIRS_LOC_PROVENANCE=0 \
  -include $(ROOT)/src/platform/win32_compat.h $(INC)
# One file that needs no other: neither MinGW's libraries nor its threads'.
LINK := $(OPT) $(WRAPPED) -static -static-libgcc $(ABI_LINK) -lm -ld3d9 -lgdi32 -luser32 -lole32 -loleaut32 -luuid \
  -lws2_32 -lwinmm -lpsapi -lkernel32 $(LIBC)

# What Windows has in another way (here), or not at all.
NOT_HERE := features page_cache crash_signals run_file mouse_scale socket_start host_address memory_report plugin_surfaces \
  sound_sdl sound_v3_device renderer_gl3
# A name in it that no file has any more would let that file in again.
$(foreach name,$(NOT_HERE),$(if $(wildcard $(ROOT)/v4/platform/$(name).c),,$(error NOT_HERE names v4/platform/$(name).c, which is not there)))
PLATFORM_SRCS := $(filter-out $(NOT_HERE:%=$(ROOT)/v4/platform/%.c),$(wildcard $(ROOT)/v4/platform/*.c)) $(wildcard $(HERE)/*.c)
GAME_SRCS := $(filter-out $(ROOT)/v4/platform/% $(ROOT)/v4/test/% $(ROOT)/v4/tools/%,$(wildcard $(ROOT)/v4/*/*.c))
MEMPROF_OBJ := $(if $(MEMPROF),$(OBJ)/v3_torirs_memprof_win32.o)
OBJS := $(patsubst $(ROOT)/v4/%.c,$(OBJ)/v4/%.o,$(PLATFORM_SRCS) $(GAME_SRCS)) $(MEMPROF_OBJ)

.PHONY: all check-image clean
all: $(EXE) $(OBJ)/machine_test.exe
$(OBJ)/v4/%.o: $(ROOT)/v4/%.c
	@mkdir -p $(dir $@)
	$(V3_CC) $(CFLAGS) -c $< -o $@
$(V3_OBJS): | $(OBJ)/v3
$(OBJ)/v3:
	@mkdir -p $@
$(OBJ)/v3_torirs_memprof_win32.o: $(ROOT)/src/platform/torirs_memprof_win32.c
	$(V3_CC) $(CFLAGS) -w -c $< -o $@
# v3's as an archive: what v4 has in its place is left out.
$(OBJ)/libv3.a: $(V3_OBJS)
	@rm -f $@ && $(TRIPLE)-ar rcs $@ $^
$(EXE): $(OBJS) $(OBJ)/libv3.a
	$(V3_CC) -o $@ $^ $(LINK)
check-image: $(EXE) $(OBJ)/machine_test.exe
	@python3 $(HERE)/check_image.py $(LANE) $(TRIPLE)- $(EXE)
	@python3 $(HERE)/check_image.py $(LANE) $(TRIPLE)- $(OBJ)/machine_test.exe
# What can only be found out on Windows itself (v4/test/win32/machine_test.c).
$(OBJ)/machine_test.exe: $(OBJ)/v4/test/win32/machine_test.o $(filter-out %/platform/main.o,$(OBJS)) $(OBJ)/libv3.a
	$(V3_CC) -o $@ $^ $(LINK)
clean:
	rm -rf $(OBJ)
-include $(OBJS:.o=.d) $(OBJ)/v4/test/win32/machine_test.d $(V3_OBJS:.o=.d)
