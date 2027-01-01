# v4 in a browser: v4/build/web/page/, a folder that a web server gives out as it is.
#
#   make -C v4/platform/web -j3                 the page
#   make -C v4/platform/web -j3 PROFILE=none    without what a run counted, in v4/build/web_plain/
#   make -C v4/platform/web -j3 DEBUG=1         with asserts and names, in v4/build/web_debug/
#   python3 v4/platform/web/serve.py --help     and somebody to give it out, on 127.0.0.1 alone
#
# v3's sources and flags for a browser are read from v3's own Makefile (v4/tools/gen_v3_lib.py). It
# writes nothing outside v4/build. No ASYNCIFY and no threads: nothing in C is ever put to sleep.
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../../..)
HERE := $(ROOT)/v4/platform/web
OBJ := $(ROOT)/v4/build/$(if $(DEBUG),web_debug,$(if $(filter make,$(PROFILE)),web_counting,$(if $(filter none,$(PROFILE)),web_plain,web)))
PAGE := $(OBJ)/page
V3_CC := emcc
TELEMETRY ?= 1
# What a run counted: how often each function and branch ran, for a faster page (profile/README.md). The
# release build uses profile/web.profdata if it is there. PROFILE=none builds without it; PROFILE=make
# builds the page that counts, in v4/build/web_counting, and needs PROFILE_RUNTIME=<object>.
PROFILE ?= $(if $(DEBUG),none,use)
PROFILE_FILE ?= $(wildcard $(HERE)/profile/web.profdata)
PROFILE_NAMES := -mllvm -static-func-full-module-prefix=false
PROFILE_use := $(if $(PROFILE_FILE),-fprofile-use=$(PROFILE_FILE) $(PROFILE_NAMES) -Wno-profile-instr-out-of-date \
  -Wno-profile-instr-unprofiled -Wno-profile-instr-missing -Wno-backend-plugin)
PROFILE_make := -fprofile-generate $(PROFILE_NAMES)
RELEASE_LTO := $(if $(filter make,$(PROFILE)),,-flto)
OPT := $(if $(DEBUG),-O1 -gline-tables-only,-O3 -DNDEBUG $(RELEASE_LTO) $(PROFILE_$(PROFILE)))$(if $(filter 0,$(TELEMETRY)), -DTORIRS_TELEMETRY=0)
V3_OPT := $(OPT) -MMD -MP -w
V3_OBJS :=
comma := ,

.DEFAULT_GOAL := page
-include $(OBJ)/v3_lib.mk
$(OBJ)/v3_lib.mk: $(ROOT)/src/makefile $(ROOT)/src/platform/platform.mk $(ROOT)/v4/tools/gen_v3_lib.py
	@mkdir -p $(OBJ)/v3
	cd $(ROOT) && python3 v4/tools/gen_v3_lib.py web $@

INC := -I$(ROOT)/v4 -I$(ROOT)/src -I$(ROOT)/src/cs2vm2 -I$(ROOT) \
  -I$(ROOT)/3rd/rscache/include -I$(ROOT)/3rd/rscache/src -I$(ROOT)/3rd/toridraw -I$(ROOT)/3rd/trspk \
  -I$(ROOT)/3rd/bmp -I$(ROOT)/3rd/hmap -I$(ROOT)/3rd/miniz -I$(ROOT)/3rd/xteas -I$(ROOT)/3rd/sqlite -I$(ROOT)/3rd/stb \
  -I$(ROOT)/3rd/rsprot/src -I$(ROOT)/3rd/rsprot/include -I$(ROOT)/3rd/rsprot
CFLAGS := -std=c11 $(OPT) -Wall -Wextra -Wno-unused-parameter -Werror=incompatible-pointer-types \
  -Werror=implicit-function-declaration -MMD -MP -DTORIRS_PLATFORM_WEB=1 -D_GNU_SOURCE -DTORIRS_HAVE_WEBGL2=1 \
  -DTORIRS_LOC_PROVENANCE=0 -msimd128 -msse4.1 -sUSE_SDL=2 $(INC)

# What a desktop has and a browser has not, or has in another way (here, in web/). Whoever calls one of
# these all the same does not link.
NOT_HERE := main features io cache_download cache_download_dat1 file_store_dat1 http_get page_cache account_server http_post crash_report \
  crash_signals crash_text run_file socket_start host_address http_reply memory_report \
  sound_sdl renderer_gl3 agent_port agent_port_game agent_port_plugins plugin_surfaces screenshot_file
# A name in it that no file has any more would let that file in again.
$(foreach name,$(NOT_HERE),$(if $(wildcard $(ROOT)/v4/platform/$(name).c),,$(error NOT_HERE names v4/platform/$(name).c, which is not there)))
PLATFORM_SRCS := $(filter-out $(NOT_HERE:%=$(ROOT)/v4/platform/%.c),$(wildcard $(ROOT)/v4/platform/*.c)) $(wildcard $(HERE)/*.c) \
  $(wildcard $(ROOT)/v4/platform/es3/*.c)
GAME_SRCS := $(filter-out $(ROOT)/v4/platform/% $(ROOT)/v4/test/% $(ROOT)/v4/tools/%,$(wildcard $(ROOT)/v4/*/*.c))
# v3's page does not build this one; it reads 225's archive of models.
JAG_OBJ := $(OBJ)/v3_platform_x_io_jag.o
OBJS := $(patsubst $(ROOT)/v4/%.c,$(OBJ)/v4/%.o,$(PLATFORM_SRCS) $(GAME_SRCS)) $(JAG_OBJ)

# C calls these; their bodies are JavaScript. Of v3's: its background thread, and the plugins' window.
JS_LIBS := $(wildcard $(HERE)/lib_*.js) $(ROOT)/src/platform/platform_worker_web.js $(ROOT)/src/platform/platform_web_worker_io.js \
  $(ROOT)/src/platform/platform_web_chrome.js
# A function that is called from one place alone is folded into it, however large: a frame's whole step
# became one of 149,000 bytes, and Safari optimizes none of more than 100,000. So only up to here
# (binaryen's measure, about two bytes each).
FOLDED_MOST := 4000
PROFILE_LINK := $(if $(filter make,$(PROFILE)),$(PROFILE_RUNTIME) -Wl$(comma)--unresolved-symbols=ignore-all)
# NAMES=1 keeps the functions' names, for a sampling profiler. The code is the same.
NAMES_KEPT := $(if $(NAMES),--profiling-funcs,-g0)
LINK_OPT := $(if $(DEBUG),-O1 -gline-tables-only -sASSERTIONS=1 --profiling-funcs,-O3 $(NAMES_KEPT) $(RELEASE_LTO) $(PROFILE_$(PROFILE)) \
  -Wl$(comma)-u$(comma)ntohs -Wl$(comma)-u$(comma)htonl $(PROFILE_LINK) \
  -sBINARYEN_EXTRA_PASSES=--one-caller-inline-max-function-size=$(FOLDED_MOST))
# The heap never shrinks, and to grow it a browser may need both the old and the new one for a
# moment. The page makes it, as large as this renderer is known to need (client.js); the module says
# only the least.
LINK := -lm -sUSE_SDL=2 -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sGL_SUPPORT_AUTOMATIC_ENABLE_EXTENSIONS=0 \
  -sMALLOC=dlmalloc -sALLOW_MEMORY_GROWTH=1 -sABORTING_MALLOC=1 -sIMPORTED_MEMORY=1 -sINITIAL_MEMORY=67108864 \
  -sMAXIMUM_MEMORY=4294967296 -sSTACK_SIZE=8388608 -sFORCE_FILESYSTEM=1 -sEXIT_RUNTIME=0 -sINVOKE_RUN=0 \
  -sENVIRONMENT=web -sMODULARIZE=1 -sEXPORT_NAME=ToriRS4 \
  -sEXPORTED_RUNTIME_METHODS='["callMain","ccall","FS","ENV","HEAPU8","HEAP32","HEAP16","UTF8ToString"]' \
  -sEXPORTED_FUNCTIONS='["_main","_malloc","_free","_TaskWire_NewUninit","_TaskWire_Free"]' \
  $(JS_LIBS:%=--js-library %) $(LINK_OPT) $(if $(DEBUG),,--emit-symbol-map)

# The background thread is a module of its own (worker/worker_module.c). The two carry one stamp, made
# of both: a page never works with the other half of another build.
WORKER_OBJS := $(OBJ)/v4/platform/web/worker/worker_module.o $(OBJ)/worker_main.o $(OBJ)/worker_none.o \
  $(patsubst $(ROOT)/v4/%.c,$(OBJ)/v4/%.o,$(wildcard $(ROOT)/v4/worker/*.c $(ROOT)/v4/mapmaking/*.c)) \
  $(addprefix $(OBJ)/v4/platform/,worker_kinds.o read_kind.o vertex_makers.o)
WORKER_LINK := -lm -sMODULARIZE=1 -sEXPORT_NAME=TorirsWorkerModule -sENVIRONMENT=worker -sMALLOC=dlmalloc \
  -sINITIAL_MEMORY=8388608 -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=134217728 -sMEMORY_GROWTH_LINEAR_STEP=4194304 \
  -sSTACK_SIZE=1048576 -sEXIT_RUNTIME=0 -sFILESYSTEM=0 -sINVOKE_RUN=0 -sEXPORTED_RUNTIME_METHODS='["HEAPU8"]' \
  -sEXPORTED_FUNCTIONS='["_worker_start","_worker_message","_worker_turn","_worker_take_reply","_worker_wire_total","_worker_cap_peak","_worker_cap_live","_TaskWire_NewUninit","_TaskWire_Free","_malloc","_free"]' \
  --js-library $(ROOT)/src/platform/platform_web_worker_io.js --js-library $(HERE)/worker/lib_missing_groups.js $(LINK_OPT)
STAMP := $(OBJ)/worker_stamp.js

# v3's own JavaScript for a browser: the cache's network, the browser's store, the phone's keyboard,
# and what the background thread runs.
V3_PAGE := $(addprefix $(ROOT)/src/web/,torirs_js5.js torirs_idb.js torirs_pagecore.js torirs_worker.js \
    site.webmanifest favicon.ico icon-16.png icon-32.png icon-192.png icon-512.png icon-maskable-512.png apple-touch-icon.png)
PAGE_FILES := $(filter-out $(HERE)/lib_%,$(wildcard $(HERE)/*.js $(HERE)/*.html $(HERE)/*.css)) $(V3_PAGE)

# Rules that v3's page has already, in its own words.
RULES := $(addprefix $(ROOT)/src/web/,torirs_host.js:lowMemoryDecide torirs_devicecheck.js:lowMemoryStored \
  torirs_devicecheck.js:lowMemoryAnswer torirs_telemetry.js:OOM_WHAT)
$(PAGE)/low_memory_rules.js: $(HERE)/from_v3.py $(HERE)/Makefile $(addprefix $(ROOT)/src/web/,torirs_host.js torirs_devicecheck.js torirs_telemetry.js)
	@mkdir -p $(PAGE)
	python3 $(HERE)/from_v3.py $(RULES) > $@ || { rm -f $@; exit 1; }

$(PAGE)/screenshot_rules.js: $(HERE)/from_v3.py $(HERE)/Makefile $(ROOT)/src/web/torirs_hostio.js
	@mkdir -p $(PAGE)
	python3 $(HERE)/from_v3.py $(addprefix $(ROOT)/src/web/torirs_hostio.js:,saveDownload zipStored) > $@ || { rm -f $@; exit 1; }

CHECK_RULES := LOW_SCORE CPU_REFERENCE_UNITS_PER_MS COMPAT FRAME_RATES LOWMEM_SUGGEST_GB SOFTWARE_GL rendererByKind probeWasm glName \
  compile drawTest probeGl probeCpu lowMemorySuggestion recommendFps el panel hide showChecking showChoice
$(PAGE)/device_check_rules.js: $(HERE)/from_v3.py $(HERE)/Makefile $(ROOT)/src/web/torirs_devicecheck.js
	@mkdir -p $(PAGE)
	python3 $(HERE)/from_v3.py $(CHECK_RULES:%=$(ROOT)/src/web/torirs_devicecheck.js:%) > $@ || { rm -f $@; exit 1; }

RULE_FILES := $(PAGE)/low_memory_rules.js $(PAGE)/screenshot_rules.js $(PAGE)/device_check_rules.js
.PHONY: page test clean
test: $(RULE_FILES)
	node $(HERE)/test/low_memory_test.js $(PAGE)
	node $(HERE)/test/kept_session_test.js
	node $(HERE)/test/old_server_test.js
	node $(HERE)/test/screenshots_test.js $(PAGE)
	node $(HERE)/test/plugin_window_test.js
	node $(HERE)/test/login_fields_test.js
	node $(HERE)/test/device_check_test.js $(PAGE)
	node $(HERE)/test/reads_test.js
page: $(PAGE)/torirs4.js $(PAGE)/torirs_worker_module.js $(RULE_FILES) $(PAGE_FILES)
	@cp $(PAGE_FILES) $(PAGE)/
	@ls -l $(PAGE)/torirs4.wasm
	@echo '$(if $(DEBUG),,$(if $(filter use,$(PROFILE)),$(if $(PROFILE_FILE),with the profile $(PROFILE_FILE),without a profile: there is no $(HERE)/profile/web.profdata),profile: $(PROFILE)))'
$(OBJ)/v4/%.o: $(ROOT)/v4/%.c
	@mkdir -p $(dir $@)
	$(V3_CC) $(CFLAGS) -c $< -o $@
$(JAG_OBJ): $(ROOT)/src/platform/platform_x_io_jag.c
	$(V3_CC) $(CFLAGS) -w -c $< -o $@
$(OBJS) $(WORKER_OBJS) $(V3_OBJS): $(if $(filter use,$(PROFILE)),$(PROFILE_FILE))
$(V3_OBJS): | $(OBJ)/v3
$(OBJ)/v3:
	@mkdir -p $@
# v3's as an archive: what v4 has in its place is left out.
$(OBJ)/libv3.a: $(V3_OBJS)
	@rm -f $@ && emar rcs $@ $^
$(OBJ)/worker_%.o: $(ROOT)/src/platform/platform_web_worker_%.c
	$(V3_CC) $(CFLAGS) -w -c $< -o $@
$(OBJ)/worker_none.o: $(ROOT)/src/platform/platform_worker_none.c
	$(V3_CC) $(CFLAGS) -w -c $< -o $@
$(STAMP): $(WORKER_OBJS) $(OBJS) $(OBJ)/libv3.a
	@echo "Module['torirsWorkerStamp'] = '$$(cat $^ | cksum | cut -d' ' -f1)';" > $@
$(PAGE)/torirs_worker_module.js: $(WORKER_OBJS) $(OBJ)/libv3.a $(STAMP) $(HERE)/worker/lib_missing_groups.js $(HERE)/Makefile
	@mkdir -p $(PAGE)
	$(V3_CC) -o $@ $(filter %.o %.a,$^) $(WORKER_LINK) --pre-js $(STAMP)
$(PAGE)/torirs4.js: $(OBJS) $(OBJ)/libv3.a $(STAMP) $(JS_LIBS) $(HERE)/Makefile
	@mkdir -p $(PAGE)
	$(V3_CC) -o $@ $(filter %.o %.a,$^) $(LINK) --pre-js $(STAMP)
	$(if $(DEBUG),,@mv $@.symbols $(OBJ)/torirs4.symbols && python3 -I $(ROOT)/tools/wasm_func_size_check.py \
	  --wasm $(PAGE)/torirs4.wasm --symbols $(OBJ)/torirs4.symbols --hot $(HERE)/hot_functions.txt || { rm -f $@; exit 1; })
clean:
	rm -rf $(OBJ)
-include $(OBJS:.o=.d) $(WORKER_OBJS:.o=.d) $(V3_OBJS:.o=.d)
