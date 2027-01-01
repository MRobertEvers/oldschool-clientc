# v4 for Android: libtorirs4.so, and the app around it (com.torirs.v4: beside v3's apps, never in their place).
#
#   make -C v4/platform/android -j8                        both ABIs and v4/build/android/ToriRS-v4.apk
#   make -C v4/platform/android -j8 ABIS=armeabi-v7a       a Moto X alone
#
# v3's sources and flags for the ABI are read from v3's own Makefile (v4/tools/gen_v3_lib.py). It writes
# nothing outside v4/build. phone.sh puts what is to be played on the phone.
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../../..)
HERE := $(ROOT)/v4/platform/android
OUT := $(ROOT)/v4/build/android
ABIS ?= armeabi-v7a arm64-v8a

ifndef ABI
.PHONY: all apk clean
all: apk
apk:
	@for abi in $(ABIS); do $(MAKE) --no-print-directory -f $(HERE)/Makefile ABI=$$abi lib || exit 1; done
	for abi in $(ABIS); do mkdir -p $(OUT)/jniLibs/$$abi && cp $(OUT)/$$abi/lib/libtorirs4.so $(OUT)/jniLibs/$$abi/; done
	ANDROID_HOME=$(HOME)/Library/Android/sdk $(ROOT)/android/gradlew -p $(HERE)/app \
	  --project-cache-dir $(OUT)/gradle_cache --console=plain -q -Pabis="$(ABIS)" -Pout=$(OUT) assembleDebug
	cp $(OUT)/gradle/outputs/apk/debug/*.apk $(OUT)/ToriRS-v4.apk
	@ls -l $(OUT)/ToriRS-v4.apk
clean:
	rm -rf $(OUT)
else
OBJ := $(OUT)/$(ABI)
NDK ?= $(HOME)/Library/Android/sdk/ndk/27.0.12077973/toolchains/llvm/prebuilt/darwin-x86_64/bin
V3_CC := $(NDK)/$(if $(filter armeabi-v7a,$(ABI)),armv7a-linux-androideabi21,aarch64-linux-android21)-clang
TELEMETRY ?= 1
# Hidden symbols: or each call of an exported function goes through the linker's table, and none is
# built in where it is called.
OPT := -O3 -gline-tables-only -DNDEBUG -flto=thin -fvisibility=hidden$(if $(filter 0,$(TELEMETRY)), -DTORIRS_TELEMETRY=0)
V3_OPT := $(OPT) -MMD -MP -w
V3_OBJS :=
ifneq ($(MAKECMDGOALS),$(OBJ)/v3_lib.mk)
-include $(OBJ)/v3_lib.mk
endif
$(OBJ)/v3_lib.mk: $(ROOT)/src/makefile $(ROOT)/v4/tools/gen_v3_lib.py
	@mkdir -p $(OBJ)/v3
	cd $(ROOT) && python3 v4/tools/gen_v3_lib.py $(ABI) $@

INC := -I$(ROOT)/v4 -I$(ROOT)/src -I$(ROOT)/src/cs2vm2 -I$(ROOT) \
  -I$(ROOT)/3rd/rscache/include -I$(ROOT)/3rd/rscache/src -I$(ROOT)/3rd/toridraw -I$(ROOT)/3rd/trspk \
  -I$(ROOT)/3rd/bmp -I$(ROOT)/3rd/hmap -I$(ROOT)/3rd/miniz -I$(ROOT)/3rd/xteas -I$(ROOT)/3rd/sqlite -I$(ROOT)/3rd/stb \
  -I$(ROOT)/3rd/rsprot/src -I$(ROOT)/3rd/rsprot/include -I$(ROOT)/3rd/rsprot
CPU := $(if $(filter armeabi-v7a,$(ABI)),-march=armv7-a -mfpu=neon -mfloat-abi=softfp)
CFLAGS := -std=c11 $(OPT) $(CPU) -fPIC -w -MMD -MP -DTORIRS_PLATFORM_ANDROID=1 -D_GNU_SOURCE -DTORIRS_HAVE_GLES3=1 -DTORIRS_CHROME_NATIVE_AVAILABLE=1 \
  -DTORIRS_LOC_PROVENANCE=0 $(INC)
# The platform's own: SDL's sound and OpenGL 3 have others here.
PLATFORM_SRCS := $(filter-out %/sound_sdl.c %/renderer_gl3.c %/agent_port.c %/agent_port_game.c %/agent_port_plugins.c,$(wildcard $(ROOT)/v4/platform/*.c)) $(wildcard $(ROOT)/v4/platform/es3/*.c) $(wildcard $(HERE)/*.c)
GAME_SRCS := $(filter-out $(ROOT)/v4/platform/% $(ROOT)/v4/test/% $(ROOT)/v4/tools/%,$(wildcard $(ROOT)/v4/*/*.c))
OBJS := $(patsubst $(ROOT)/v4/%.c,$(OBJ)/v4/%.o,$(PLATFORM_SRCS) $(GAME_SRCS))

.PHONY: lib
lib: $(OBJ)/lib/libtorirs4.so
$(OBJ)/v4/%.o: $(ROOT)/v4/%.c
	@mkdir -p $(dir $@)
	$(V3_CC) $(CFLAGS) -c $< -o $@
# v3's as an archive: what v4 has in its place is left out.
$(OBJ)/libv3.a: $(V3_OBJS)
	@rm -f $@ && $(NDK)/llvm-ar rcs $@ $^
$(OBJ)/lib/libtorirs4.so: $(OBJS) $(OBJ)/libv3.a
	@mkdir -p $(dir $@)
	$(V3_CC) $(OPT) $(CPU) -shared -Wl,--no-undefined -Wl,-z,max-page-size=16384 -o $@ $^ \
	  -lm -llog -landroid -lGLESv3 -lGLESv2 -lEGL -lOpenSLES -lz
-include $(OBJS:.o=.d) $(V3_OBJS:.o=.d)
endif
