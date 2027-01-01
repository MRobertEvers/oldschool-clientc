# From repo root: make -C src all
# Optimized build: make -C src release (or make -C src OPT=1 <target>).
# Objects go to build_opt/ so debug and optimized objects never mix; both
# flavors link the same ./torirs, whichever was built last.
#
# Which host to build for is one variable, PLATFORM (see platform/platform.mk):
#   make -C src all             host native debug -> src/torirs
#   make -C src release         host native opt   -> src/torirs
#   make -C src web             emscripten        -> build-web/torirs.js
#   make -C src winxp           Windows XP (i686) -> src/torirs.exe
#   make -C src win64           Windows 10+ (x64) -> src/torirs_win64.exe
#   make -C src io-server       the web build's cache backend (always native)
#   make -C src lane-check-all  assert every lane's invariants still hold
# Every (PLATFORM, OPT[, TORIDRAW_OPT, MEMTRACE, EMBED_SERVER]) tuple owns its
# own OBJ_DIR, so flavors never share .o's.
#
# TORIDRAW_OPT=1 compiles the Soft3D/ToriDraw unity at -O2 while the rest of
# the client stays at OPT's level (-O3 at OPT=1; at OPT=0 whatever the lane
# asks for in PLATFORM_DEBUG_O_LEVEL, which is -O0 everywhere but web).
# Same idea as COMPRESS_CFLAGS (always -O3) and tommath.o (always -O2): hot
# kernels get their own flag without forcing a full-client release build. The
# harness uses this so a debug client can still hit 50 fps. Needs its own
# OBJ_DIR suffix — mixing toridraw_unity.o built at one level with one
# built at another is silently wrong.

# Optimised by default. The debug flavor is a deliberate ask (OPT=0, or the
# per-lane `*-debug` targets), not the thing you get by forgetting a flag: an
# -O0 client is slow enough to change what you are looking at, and every
# iteration loop here â boot, load an arena, capture a frame â pays for it.
# The two flavors still keep separate OBJ_DIRs, so switching costs a rebuild
# rather than a silently mixed one.
OPT ?= 1
# MEMTRACE=1 links platform/torirs_memtrace.c, which interposes the C heap and
# writes every alloc/free with a call stack to memtrace.bin. It is a third build
# flavor with its own OBJ_DIR (the interpose needs -fno-builtin-* on every unit,
# so its objects must never mix with a plain build's).
#   make -C src MEMTRACE=1              native, traced   -> src/torirs
#   make -C src MEMTRACE=1 web          web, traced      -> build-web/torirs.js
# See tools/memtrace/README.md.
MEMTRACE ?= 0
# ENABLE_ASAN=1 is a distinct object/link flavor. On macOS it also selects a
# static SDL link and the dyld interpose dylib required by LLVM #182943.
ENABLE_ASAN ?= 0
# ENABLE_UBSAN=1 instruments ToriDraw only, and only for the two checks that
# matter to the rasterizer: signed overflow and out-of-range shifts. Scoped to
# ToriDraw because a whole-client -fsanitize=undefined buries the signal, and
# scoped to those two checks because they are the ones that silently produce a
# wrong pixel rather than a crash. Errors abort rather than recover, so the
# first one names its file and line.
#
# Pair it with TORIDRAW_NO_SIMD=1: UBSan does not instrument vector types or
# NEON/SSE intrinsics at all, so an overflowing lane in a *_simd.*.u.c kernel is
# invisible to it. The scalar fallback is plain C and is checked normally.
ENABLE_UBSAN ?= 0
# TORIDRAW_NO_SIMD=1 forces the portable scalar projection kernels on every
# host. A rendering difference between this and the default build localises a
# defect to the SIMD kernels.
TORIDRAW_NO_SIMD ?= 0
# TORIDRAW_OPT=1: Soft3D/ToriDraw at -O2 regardless of OPT. Default 0.
#   make -C src TORIDRAW_OPT=1 EMBED_SERVER=1 torirs
TORIDRAW_OPT ?= 0
# EMBED_SERVER=1 links the rev-230 server into the client. Its own OBJ_DIR
# suffix (_es) so switching embed â plain never reuses a net_transport_embed.o
# compiled without -DTORIRS_EMBED_SERVER=1 (that symptom is a silent stub).
EMBED_SERVER ?= 0

# platform_check.mk is included before the build rules below, so without an
# explicit default GNU make adopts that include's first target (lane-check).
# A bare `make` must build the client described at the top of this file.
.DEFAULT_GOAL := all

REPO_ROOT    := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
# Windows: ONE spelling of the drive letter, whoever started this make.
# $(abspath) keeps the case the caller's working directory was spelled with:
# `c:/Users/...` from a VSCode terminal, `C:/Users/...` from the map editor's
# RUN, from Explorer and from most scripts. Every -I and every tool path below
# is made of REPO_ROOT, so that one letter was the whole difference between
# two flag signatures -- and each time the other spelling built here,
# .effective_flags and tools/objverify.py called every object of the
# directory stale: a full rebuild of the client (three minutes), of cachepack
# and of sscompile, and then a full repack of every editor lane, because both
# pack tools fingerprint their own binary. src/build_win64_opt went through
# exactly that at 07:44 on 2026-11-10, and it is most of what "Build takes
# forever on Windows" was. Upper case is what Windows itself reports.
ifeq ($(OS),Windows_NT)
win_drive_upper = $(or $(strip $(foreach d,a/A b/B c/C d/D e/E f/F g/G h/H i/I j/J k/K l/L m/M \
	n/N o/O p/P q/Q r/R s/S t/T u/U v/V w/W x/X y/Y z/Z,$(patsubst $(firstword $(subst /, ,$d)):/%,$(lastword \
	$(subst /, ,$d)):/%,$(filter $(firstword $(subst /, ,$d)):/%,$1)))),$1)
REPO_ROOT    := $(call win_drive_upper,$(REPO_ROOT))
endif
SRC_DIR      := $(REPO_ROOT)/src

# The OSRS revision the tree runs: its cache (cache.$(OSRS_REV), and the
# derived caches the bake rules below make from it), the --rev the tools are
# given, the manifests the replay and selftest rules boot. One place to say it;
# OSRS_REV=osrs242 runs the same rules against the previous revision.
OSRS_REV ?= osrs243

# Every text file in this tree is UTF-8, and the python3 check/generate scripts
# read them with the interpreter's default encoding. On Windows that default is
# the ANSI codepage (cp1252), which dies on the first curly quote in a docs
# file. Force UTF-8 mode for every python this make spawns; on POSIX hosts the
# default is UTF-8 already and this is a no-op.
export PYTHONUTF8 := 1

# Every recipe here is POSIX sh (rm -rf, mkdir -p, cp, `for` loops). On Windows
# GNU make looks for sh.exe on PATH and falls back to cmd.exe when it cannot
# find one; SHELL is then left as the unresolved literal `sh.exe`, and the first
# recipe dies with "p was unexpected at this time" -- which says nothing about
# the actual cause. Catch it here instead. Git for Windows ships a usable sh at
# <Git>\usr\bin; the Windows PowerShell wrappers put it on PATH for you.
ifeq ($(SHELL),sh.exe)
$(error no POSIX sh on PATH â this makefile needs one (Git for Windows ships \
one at "C:\Program Files\Git\usr\bin"). Add it to PATH, or use \
build_winxp.ps1/build_windows.ps1, which do it for you)
endif

include $(SRC_DIR)/platform/platform.mk
# Lane invariant assertions (`make lane-check`). Separate from platform.mk so
# that file stays a pure set of declarations.
include $(SRC_DIR)/platform/platform_check.mk
# The editor's per-owner fragments (docs/archive/2026-10/MAPED_IMPLEMENTATION.md): each owner
# adds targets in src/maped/<owner>.mk, never here. Included this early, so a
# fragment's RULE lines must not name $(OBJ_DIR) or other variables defined
# below (they expand empty at read time); recipes may use anything. Sources a
# fragment adds to the client or to torirsmaped go in MAPED_CLIENT_SRCS /
# MAPED_SERVER_SRCS, which SRCS and TORIRSMAPED_SRCS pick up.
-include $(wildcard $(SRC_DIR)/maped/*.mk)

CC := $(PLATFORM_CC)
ifeq ($(MEMTRACE),1)
MEMTRACE_SUFFIX = _mt
else
MEMTRACE_SUFFIX =
endif
ifeq ($(MEMPROF),1)
MEMPROF_SUFFIX = _mp
else
MEMPROF_SUFFIX =
endif
ifeq ($(ENABLE_ASAN),1)
ASAN_SUFFIX = _asan
else
ASAN_SUFFIX =
endif
ifeq ($(ENABLE_UBSAN),1)
UBSAN_SUFFIX = _ubsan
else
UBSAN_SUFFIX =
endif
ifeq ($(TORIDRAW_NO_SIMD),1)
NOSIMD_SUFFIX = _nosimd
else
NOSIMD_SUFFIX =
endif
ifeq ($(TORIDRAW_OPT),1)
TORIDRAW_OPT_SUFFIX = _tdo
else
TORIDRAW_OPT_SUFFIX =
endif
ifeq ($(EMBED_SERVER),1)
EMBED_SERVER_SUFFIX = _es
else
EMBED_SERVER_SUFFIX =
# PROFILE=1 changes CFLAGS, so it must own its object directory: reusing the
# release objects would silently link a profile build with no frame pointers
# and no DWARF in anything that did not happen to be rebuilt.
PROFILE_SUFFIX =
ifeq ($(PROFILE),1)
PROFILE_SUFFIX = _prof
endif
endif
# CS2VM2_PROFILING=1 compiles in the CS2 interpreter's measurements: the
# per-request and per-instruction counters, the cs2_host_op / cs2_script
# stages and TORIRS_CS2_PROFILE (src/cs2vm2/cs2vm2_profiling.h). Off by
# default, where every one of them is an empty inline and the perf report says
# "not compiled in". It changes CFLAGS for every unit, so it owns its object
# directory suffix. docs/archive/2026-08/PERF_HARNESS.md "Build knobs".
CS2VM2_PROFILING ?= 0
CS2VM2_PROFILING_SUFFIX =
ifeq ($(CS2VM2_PROFILING),1)
CS2VM2_PROFILING_SUFFIX = _cs2prof
endif
# TASK_PROFILING=1 compiles in what the task queues measure about the tasks
# they run: TORIRS_TASK_SLOW_MS's task_slow lines, the parallel queue's compute
# check, the background queue's longest step and its unit meter
# (src/task/task_profiling.h). Off by default, where TaskRunner_Step reads no clock
# for any of them (in the browser each read is a call to performance.now()).
# The one-line default: set it to 1 here to measure every build. It changes
# CFLAGS for every unit, so it owns its object directory suffix.
# docs/archive/2026-08/PERF_HARNESS.md "Build knobs".
TASK_PROFILING ?= 0
TASK_PROFILING_SUFFIX =
ifeq ($(TASK_PROFILING),1)
TASK_PROFILING_SUFFIX = _taskprof
endif
# BAKE_PROFILING=1 compiles in the bake scheduler's per-frame account of a
# world build's bake, on every renderer that uses it: the bakes after the
# frame, the uploads into the drawn and the staged buffer, the draw, the
# poses held back, GPU lag by fence (WebGL2), the renderer string and the
# world vertex's attribute formats (3rd/trspk/core/trspk_bake_profiling.h).
# It is the telemetry source bake_profile (docs/TELEMETRY.md), on by default
# in this build: natively a `<lane>_world: bake_profile {...}` line per
# rebuild, on the web a `bake_profile` event in the black box, and the page
# reads Module._torirs_bake_profile_json(). Off by default, where every hook is
# an empty inline; it needs TELEMETRY=1. It changes CFLAGS for every unit, so
# it owns its object directory suffix.
BAKE_PROFILING ?= 0
BAKE_PROFILING_SUFFIX =
ifeq ($(BAKE_PROFILING),1)
BAKE_PROFILING_SUFFIX = _bakeprof
endif
# TORIRS_CLIENT_MONITOR=0 compiles out the Client Settings Status section's
# sample, its measuring twin and the on_panel_shown event
# (src/perf/client_monitor.h); the page then shows one row saying so. On by
# default, in every shipped lane: a closed page costs nothing either way. It
# changes CFLAGS for every unit, so it owns its object directory suffix.
TORIRS_CLIENT_MONITOR ?= 1
CLIENT_MONITOR_SUFFIX =
ifeq ($(TORIRS_CLIENT_MONITOR),0)
CLIENT_MONITOR_SUFFIX = _nomon
endif
# TELEMETRY=0 compiles out the client's telemetry module and every hook in it
# (src/telemetry/telemetry.h, docs/TELEMETRY.md): no source, no mask, no clock
# read, no line -- the client monitor with it. On by default, where the
# runtime master (TORIRS_TELEMETRY=0, the Status page's toggle, the web page's
# ?telemetry=0) turns it off without a rebuild. It changes CFLAGS for every
# unit, so it owns its object directory suffix.
TELEMETRY ?= 1
TELEMETRY_SUFFIX =
ifeq ($(TELEMETRY),0)
TELEMETRY_SUFFIX = _notelem
endif
# MEMCPY_PROFILE=1 / HELPER_PROFILE=1: who calls memcpy, and who calls the
# ARMv7 divide helpers and strcmp, by call site, printed every 600 frames
# (src/perf/memcpy_profile.h; the telemetry sources memcpy_profile and
# helper_profile, on by default in their build). Each interposes a function
# every object calls -- --wrap=memcpy, and perf/helper_profile_arm.S's stubs
# for the run-time library's helpers -- so each is a build of its own, Android
# only (HELPER_PROFILE armeabi-v7a only), with -g for addr2line, an object
# directory suffix of its own, and the telemetry module: none of it exists
# under TELEMETRY=0.
MEMCPY_PROFILE ?= 0
HELPER_PROFILE ?= 0
CALLSITE_PROFILE_SUFFIX =
ifeq ($(MEMCPY_PROFILE),1)
CALLSITE_PROFILE_SUFFIX := $(CALLSITE_PROFILE_SUFFIX)_memcpyprof
endif
ifeq ($(HELPER_PROFILE),1)
CALLSITE_PROFILE_SUFFIX := $(CALLSITE_PROFILE_SUFFIX)_helperprof
endif
ifneq ($(filter 1,$(MEMCPY_PROFILE) $(HELPER_PROFILE) $(BAKE_PROFILING)),)
ifeq ($(TELEMETRY),0)
$(error BAKE_PROFILING, MEMCPY_PROFILE and HELPER_PROFILE are telemetry sources: they need TELEMETRY=1)
endif
endif
ifneq ($(filter 1,$(MEMCPY_PROFILE) $(HELPER_PROFILE)),)
ifneq ($(PLATFORM),android)
$(error MEMCPY_PROFILE and HELPER_PROFILE are Android builds (PLATFORM=android))
endif
endif
ifeq ($(HELPER_PROFILE),1)
ifneq ($(ANDROID_ABI),armeabi-v7a)
$(error HELPER_PROFILE is the ARMv7 run-time helpers: ANDROID_ABI=armeabi-v7a)
endif
endif
# A web build never shares an object folder with a native one. The two make
# objects of the same names (rscache_unity.o, miniz.o, ...) in different
# formats, and one folder for both linked wasm objects into the native
# servers `make web` builds first, or native ones into the module (four
# packages hit it, 2026-12-13). So PLATFORM=web takes `<base>_web` whatever
# PLATFORM_OBJ_BASE says, unless the base already names the web (build_web,
# build_webjs); the stamp below refuses any other mix.
ifeq ($(PLATFORM),web)
ifeq ($(findstring web,$(PLATFORM_OBJ_BASE)),)
override PLATFORM_OBJ_BASE := $(PLATFORM_OBJ_BASE)_web
endif
endif
ifeq ($(OPT),1)
OBJ_DIR = $(PLATFORM_OBJ_BASE)_opt$(PROFILE_SUFFIX)$(MEMTRACE_SUFFIX)$(MEMPROF_SUFFIX)$(ASAN_SUFFIX)$(UBSAN_SUFFIX)$(NOSIMD_SUFFIX)$(TORIDRAW_OPT_SUFFIX)$(EMBED_SERVER_SUFFIX)$(CS2VM2_PROFILING_SUFFIX)$(TASK_PROFILING_SUFFIX)$(BAKE_PROFILING_SUFFIX)$(CALLSITE_PROFILE_SUFFIX)$(CLIENT_MONITOR_SUFFIX)$(TELEMETRY_SUFFIX)
O_LEVEL = -O3
else
OBJ_DIR = $(PLATFORM_OBJ_BASE)$(MEMTRACE_SUFFIX)$(MEMPROF_SUFFIX)$(ASAN_SUFFIX)$(UBSAN_SUFFIX)$(NOSIMD_SUFFIX)$(TORIDRAW_OPT_SUFFIX)$(EMBED_SERVER_SUFFIX)$(CS2VM2_PROFILING_SUFFIX)$(TASK_PROFILING_SUFFIX)$(BAKE_PROFILING_SUFFIX)$(CALLSITE_PROFILE_SUFFIX)$(CLIENT_MONITOR_SUFFIX)$(TELEMETRY_SUFFIX)
O_LEVEL = $(PLATFORM_DEBUG_O_LEVEL)
endif

# $(call write_list,<file>,<words>), alone on a recipe line: the words in the
# file. $(file) writes them from inside make, so a list longer than a Windows
# command line is written whole. It is GNU Make 4.0's: the Mac's 3.81 expands it
# to nothing and writes no file, and there the shell writes it (its command line
# holds a megabyte).
ifeq ($(firstword $(sort 4.0 $(MAKE_VERSION))),4.0)
write_list = $(file >$(1),$(2))
else
write_list = @printf '%s\n' '$(strip $(2))' > $(1)
endif

# Which platform an object folder's objects were built for: written when the
# folder is made (or, for a folder made before the stamp existed, by the
# first build that uses it), and a build for another platform is refused in
# one sentence instead of a linker error about a file format.
OBJ_DIR_STAMP = $(OBJ_DIR)/.built_for
ifneq ($(wildcard $(OBJ_DIR_STAMP)),)
# $(file <...) reads only on GNU Make 4.2+; the Mac's 3.81 expands it to
# nothing, and the second build in every folder was refused as "built for
# PLATFORM=" (2026-12-18). There the stamp is read through the shell.
ifeq ($(firstword $(sort 4.2 $(MAKE_VERSION))),4.2)
OBJ_DIR_BUILT_FOR := $(strip $(file <$(OBJ_DIR_STAMP)))
else
OBJ_DIR_BUILT_FOR := $(strip $(shell cat $(OBJ_DIR_STAMP)))
endif
ifneq ($(OBJ_DIR_BUILT_FOR),$(PLATFORM))
ifeq ($(filter clean%,$(MAKECMDGOALS)),)
$(error src/$(OBJ_DIR)/ holds objects built for PLATFORM=$(OBJ_DIR_BUILT_FOR) and this build is PLATFORM=$(PLATFORM): give it another PLATFORM_OBJ_BASE, or delete the folder)
endif
endif
else ifneq ($(wildcard $(OBJ_DIR)/.),)
$(shell echo $(PLATFORM) > $(OBJ_DIR_STAMP))
endif

# What OPT=1 adds beyond -O3. These were not in this makefile: the XP profiling
# build that produced docs/archive/2026-08/winxp_profiles/analysis.md carried them on the
# command line, so the numbers on record describe flags no `make OPT=1` could
# reproduce. Both belong in the release configuration itself.
#
#   -flto=auto The client is built as a handful of large unity TUs plus a few
#              hundred ordinary ones. Cross-TU inlining is exactly what the
#              unity files exist to fake, and LTO does it without the
#              #include-a-.c arrangement. Wants matching flags at link, which
#              PLATFORM_LDFLAGS already supplies for this lane (-O3 -g0).
#              `=auto` rather than bare `-flto`: with no job count lto-wrapper
#              runs all ~66 LTRANS partitions one after another and says so
#              ("using serial compilation of N LTRANS jobs"), which is both the
#              slowest way to link this and a warning in every OPT=1 build.
#
#   -DNDEBUG   Compiles out assert(). This is the shipping lane, so asserts are
#              a debug-build check and CLAUDE.md says so. It is safe in the
#              narrow mechanical sense: all 45 assert() sites in src/ and
#              3rd/toridraw that wrap a call wrap a pure predicate
#              (World_EntityPoolIsActive, td_scene_element_valid,
#              ToriDraw_SceneHasZBuffer, ...), so nothing with a side effect
#              vanishes with the macro. What it does cost is the loud abort:
#              an assert()ed malloc becomes an unchecked one. It also costs the
#              optimizer what the assert proved -- an accessor that returns NULL
#              for a bad index reads to LTO as a genuinely reachable NULL once
#              the assert ruling it out is gone, which is why the entity pool
#              and the intrusive list have asserting *At() accessors alongside
#              the NULL-returning *Get().
#
# A PROFILE (PGO), on every lane that has one. tools/pgo/$(PGO_LANE).profdata is
# what a training run counted: how often each function and branch ran, and
# where indirect calls went (tools/pgo/README.md: which lanes have one, when
# and how to make it again). An OPT=1 clang build reads it when it is there;
# PGO=0 builds without. A profile belongs to one compiler family and one
# platform, so a lane without a file is built as before. A function changed
# since then is built without its counts, never wrongly. A file's own functions
# are named by the file's base name (-static-func-full-module-prefix=false), so
# a profile matches in any checkout folder. GCC keeps its counts in another
# form (.gcda): no GCC lane reads one yet.
#
# THE WEB LANE, both together: main-thread time a frame, WebGL2 z-buffer,
# replays the profile was not trained on, camera turning, i7-1165G7, Chrome 155
# (2026-12-30): the profile alone -3.7%, LTO alone -4.7%, both -12.0%; the
# software renderer about -2% with both.
#
# WEB_LTO=0 turns the web lane's LTO off. emcc resolves --js-library
# dependencies after LTO codegen has run, and platform/platform_web_io.js needs
# ntohs and htonl: named only then, wasm-ld is handed libc's bitcode copy too
# late ("attempt to add bitcode file after LTO (ntohs)"). `-u` names both at the
# start of the link. Not with MEMTRACE=1 (--wrap of the allocator), and neither
# LTO nor a profile with WEB_JS=1 (no wasm).
ifneq ($(filter 1,$(WEB_JS) $(MEMTRACE)),)
WEB_LTO = 0
endif
ifeq ($(WEB_JS),1)
PGO = 0
endif
WEB_LTO ?= 1
PGO ?= 1
ifeq ($(WEB_LTO),1)
WEB_LTO_CFLAGS  = -flto
WEB_LTO_LDFLAGS = -flto -Wl,-u,ntohs -Wl,-u,htonl
endif
#
# THE LINK IS LTO CODEGEN, NOT THE LINKER. Measured 2026-10-19 on the
# torirs OPT=1 EMBED_SERVER=1 link: ld itself is 0.18 s on macOS (ld-prime,
# OPT=0 objects) and 0.14 s of a 13.2 s win64 link (ld.bfd --stats); the rest
# is the compiler generating code for the whole program. A faster linker
# (mold, lld) has nothing left to win, so the two knobs below go after codegen:
#
#   macOS/clang  -flto=thin. clang takes `-flto=auto` as FULL LTO, which
#                codegens the whole program on one thread: 24.9 s real, 23.5 s
#                user. ThinLTO codegens per module in parallel (4.8-7.7 s) and
#                ld64 caches each module's result in $(LTO_CACHE_DIR), so a
#                relink after a one-file edit redoes that file's module only
#                (0.37 s with nothing changed).
#   GCC >= 15    -flto-incremental. GCC's LTRANS is already parallel under
#                =auto; the incremental cache skips partitions whose input did
#                not change (13.2 s -> 3.4 s, win64, unchanged relink).
#
# LTO_CACHE_LDFLAGS goes on the $(TARGET) link only: lto-wrapper fails on a
# cache directory that does not exist, and that recipe is the one that makes
# it. Other clang lanes (android, a clang Linux) keep full LTO -- their linker
# is lld or bfd, whose ThinLTO cache flags differ, and nobody timed them.
ifeq ($(OPT),1)
ifneq ($(PLATFORM),web)
# "1 4" from clang (it defines __GNUC__ 4), "__clang__ <major>" from GCC.
LTO_CC_PROBE := $(shell echo __clang__ __GNUC__ | $(CC) -E -P -x c - 2>/dev/null)
endif
endif
LTO_CC_IS_CLANG := $(filter-out __clang__,$(firstword $(LTO_CC_PROBE)))
LTO_GCC_MAJOR   := $(if $(LTO_CC_IS_CLANG),,$(word 2,$(LTO_CC_PROBE)))
LTO_CACHE_DIR    = $(OBJ_DIR)/lto_cache
LTO_CACHE_LDFLAGS =
# Prefix for a link that carries LTO_CACHE_LDFLAGS; empty except on Windows GCC.
LTO_CACHE_LINK   =
ifeq ($(OPT),1)
ifeq ($(PLATFORM),web)
OPT_RELEASE_CFLAGS  = -DNDEBUG $(WEB_LTO_CFLAGS)
OPT_RELEASE_LDFLAGS = $(WEB_LTO_LDFLAGS)
else ifneq ($(and $(filter macos,$(PLATFORM)),$(LTO_CC_IS_CLANG)),)
OPT_RELEASE_CFLAGS  = -DNDEBUG -flto=thin
OPT_RELEASE_LDFLAGS = -flto=thin
LTO_CACHE_LDFLAGS   = -Wl,-cache_path_lto,$(LTO_CACHE_DIR)
else
OPT_RELEASE_CFLAGS  = -DNDEBUG -flto=auto
OPT_RELEASE_LDFLAGS = -flto=auto
# GCC ON WINDOWS: `=auto` IS ONE THREAD, and the link was 9 times slower for it.
#
# lto-wrapper runs its LTRANS partitions in parallel by writing a makefile and
# running `make` on it. Two things have to hold, and neither does here:
#
#   - It needs a job count. `=auto` takes make's jobserver or, failing that,
#     counts the CPUs. On Windows it finds no jobserver it can read and counts
#     no CPUs, so `=auto` is serial -- under mingw32-make -j32 and by hand
#     alike. An explicit count is taken as given.
#   - It needs a program it can run as `make`: $MAKE, else the name "make".
#     The toolchain here has only mingw32-make.exe, so with nothing exported
#     lto-wrapper's own check (make_exists) fails and it falls back to serial,
#     whatever the count.
#
# Either way it says "lto-wrapper.exe: warning: using serial compilation of N
# LTRANS jobs" and carries on -- 161 partitions one after another for the
# client. Measured 2026-11-10, win64, 32 threads, the torirs link:
#
#                               =auto     =32 and MAKE exported
#   nothing cached              160-181 s   19 s
#   one source file changed     16 s        10 s
#   nothing changed             8 s         8-9 s
#
# What is left is WPA, the whole-program pass before LTRANS: 7 s on one
# thread (3.1 s of IPA, 2.9 s writing the partitions out, 1.0 s reading the
# objects in), which no job count touches.
#
# The count is in CFLAGS as well as LDFLAGS: the servers and the tests
# compile and link in one command that only carries CFLAGS. It changes every
# object's flag signature once, so the first build after this recompiles the
# objdir.
ifeq ($(OS),Windows_NT)
ifeq ($(LTO_CC_IS_CLANG),)
LTO_JOBS ?= $(or $(NUMBER_OF_PROCESSORS),4)
OPT_RELEASE_CFLAGS  = -DNDEBUG -flto=$(LTO_JOBS)
OPT_RELEASE_LDFLAGS = -flto=$(LTO_JOBS)
export MAKE
endif
endif
ifneq ($(LTO_GCC_MAJOR),)
ifeq ($(filter 1 2 3 4 5 6 7 8 9 10 11 12 13 14,$(LTO_GCC_MAJOR)),)
LTO_CACHE_LDFLAGS   = -flto-incremental=$(LTO_CACHE_DIR)
# GCC cannot lock the cache on Windows and says so on every link ("using
# ltrans cache without file locking support"). Each link here has a cache
# directory of its own, so there is nothing to lock against; the wrapper drops
# that one line and passes the rest. See tools/lto_link_quiet.sh.
ifeq ($(OS),Windows_NT)
LTO_CACHE_LINK      = sh $(REPO_ROOT)/tools/lto_link_quiet.sh
endif
endif
endif
endif
else
OPT_RELEASE_CFLAGS  =
OPT_RELEASE_LDFLAGS =
endif

# The profile (above): web, android_<abi>, macos_<arch>, linux_<arch>.
PGO_LANE := $(PLATFORM)$(if $(filter android,$(PLATFORM)),_$(ANDROID_ABI))$(if $(filter macos linux,$(PLATFORM)),_$(shell uname -m))
PGO_PROFILE :=
ifeq ($(OPT)$(PGO),11)
ifneq ($(filter web,$(PLATFORM))$(LTO_CC_IS_CLANG),)
PGO_PROFILE := $(wildcard $(REPO_ROOT)/tools/pgo/$(PGO_LANE).profdata)
endif
endif
ifneq ($(PGO_PROFILE),)
OPT_RELEASE_CFLAGS += -fprofile-use=$(PGO_PROFILE) -mllvm -static-func-full-module-prefix=false \
	-Wno-profile-instr-out-of-date -Wno-profile-instr-unprofiled -Wno-profile-instr-missing -Wno-backend-plugin
endif

# The optimized XP deliverable is a deployment binary, not a profiling build.
# Let the i686 register allocator reclaim EBP and do not carry DWARF through
# every object. Other lanes retain their existing diagnostic-friendly flags.
#
# PROFILE=1 opts the optimized lane back into frame pointers and DWARF, for a
# sampling profile of the build that actually ships. It is deliberately a knob
# on OPT=1 rather than a reason to profile OPT=0: an -O0 profile measures code
# nobody runs, and the two disagree about which function is even hot.
#
# The cost is one register and slightly larger objects, not a different program
# -- -g changes no codegen at all. Note the hand-written asm kernels use EBP as
# a scratch register, so a frame-pointer walk terminates on entry to them: their
# samples are correct as LEAVES (the flat EIP histogram is unaffected) but carry
# no callers. The histogram is the ground truth for "where"; the stacks are the
# call tree for the C around it.
#
# Every platform, not only win32: the shipping OPT=1 build carries neither the
# frame pointer nor DWARF. A sampling profile of it wants both (simpleperf's
# fp call graphs on Android, the XP EIP profiles), and that is what PROFILE=1
# is for -- it owns its own object directory (PROFILE_SUFFIX), so the two
# flavours never share an object.
ifeq ($(OPT),1)
ifeq ($(PROFILE),1)
BUILD_DIAGNOSTIC_CFLAGS = -fno-omit-frame-pointer -g
else
BUILD_DIAGNOSTIC_CFLAGS = -fomit-frame-pointer
endif
else
BUILD_DIAGNOSTIC_CFLAGS = -fno-omit-frame-pointer -g
endif
# Debug and release deliberately share ./torirs, but a traced binary must not
# join them: MEMTRACE is a long-running capture, and `make -C src all` in
# another terminal would silently replace it mid-session â the symptom being a
# run that writes no trace at all. Which lanes can afford the rename is
# PLATFORM_TARGET_MEMTRACE_SUFFIX in platform.mk (the web target keeps its
# name, which the page's <script src> is written against).
ifeq ($(MEMTRACE),1)
TARGET = $(PLATFORM_TARGET)$(PLATFORM_TARGET_MEMTRACE_SUFFIX)
else
TARGET = $(PLATFORM_TARGET)
endif
# The compiler for tools that run on THIS machine â cachepack, the port
# helpers, anything under 3rd/*/tools. It is deliberately not $(CC).
#
# $(CC) is the *target* compiler: on the win32 lane that is the i686 XP
# toolchain, and building cachepack with it produced a 32-bit tool â which is
# the one program here that has to chew through a whole cache, and the reason a
# bake ran for tens of minutes. A host tool has no reason to be built for the
# target; XP never runs it.
#
# Preference order: the toolchain vendored at toolchains/mingw64 (see
# tools/toolchain/README.md), then a 64-bit cross-compiler on PATH, then
# whatever the lane uses â so this degrades to the old behaviour rather than
# failing on a machine with neither.
#
# Only on a Windows HOST. On macOS or Linux the mingw cross-compiler on PATH
# (Homebrew's) is a target compiler: picking it built cachepack's objects as
# Windows COFF into the shared 3rd/rscache/tools/build, and every later macOS
# link of cachepack failed with "unknown file type". A Unix host builds its
# tools with the host `cc`.
TOOLCHAIN_MINGW64_CC := $(REPO_ROOT)/toolchains/mingw64/bin/gcc.exe
ifeq ($(OS),Windows_NT)
HOST_CC ?= $(strip \
    $(if $(wildcard $(TOOLCHAIN_MINGW64_CC)),$(TOOLCHAIN_MINGW64_CC), \
    $(if $(shell command -v x86_64-w64-mingw32-gcc 2>/dev/null),x86_64-w64-mingw32-gcc, \
    $(CC))))
else
HOST_CC ?= cc
endif

# Sub-make into a vendored tool tree. Those makefiles default to `CC ?= cc`,
# which exists on macOS and Linux but not in a MinGW toolchain (gcc only), so
# `make -C src torirsserver-servpack` on Windows died in the child with a bare
# "The system cannot find the file specified". `?=` there means this wins
# without the vendored files needing to change.
SUBMAKE = $(MAKE) CC=$(HOST_CC)

# Host tools are invoked by path, so their executable suffix has to be spelled
# out -- see PLATFORM_EXE_SUFFIX in platform.mk for why the shell's .exe
# fallback is not good enough here.
CACHEPACK_BIN = $(RSCACHE_DIR)/tools/cachepack/cachepack$(PLATFORM_EXE_SUFFIX)
AUDIOPROBE_BIN = $(RSCACHE_DIR)/tools/audioprobe/audioprobe$(PLATFORM_EXE_SUFFIX)
CS2_BIN = $(RSCACHE_DIR)/tools/cs2/cs2$(PLATFORM_EXE_SUFFIX)

RSCACHE_DIR  := $(REPO_ROOT)/3rd/rscache
RSPROT_DIR   := $(REPO_ROOT)/3rd/rsprot
# The packet buffer on its own, for a standalone target that links no rsprot
# object. Anything linking $(OBJ_DIR)/rsprot_buf.o must not also compile this.
RSPROT_BUF_SRC := $(RSPROT_DIR)/src/rsprot_buf.c
TORIDRAW_DIR := $(REPO_ROOT)/3rd/toridraw
TRSPK_DIR    := $(REPO_ROOT)/3rd/trspk
BMP_DIR      := $(REPO_ROOT)/3rd/bmp
HMAP_DIR     := $(REPO_ROOT)/3rd/hmap
LUA_DIR      := $(REPO_ROOT)/3rd/lua
STB_DIR      := $(REPO_ROOT)/3rd/stb

# -Werror=incompatible-pointer-types: passing a `T**` where a `T*` is wanted is
# not a style question, it is a wrong pointer that compiles. It bit twice while
# the widget structs were being changed from inline members to lazily-allocated
# ones â every `&c->field` site silently became one type deeper. One of them,
# `menu_has_ops(&node->menu_options)`, dropped 107 components out of the UI tree
# and said nothing; it was found by diffing `torirs_stats` against the previous
# binary, which is not a thing anyone should have to do to catch a type error.
# Scoped rather than a blanket -Werror: the tree still carries unused-variable
# and sign-compare warnings that are not worth failing a build over.
CFLAGS = -std=c11 $(O_LEVEL) $(BUILD_DIAGNOSTIC_CFLAGS) -Wall -Wextra \
	-Werror=incompatible-pointer-types -MMD -MP \
	$(TORIDRAW_PROBE_CFLAGS) $(PAINTERS_PROBE_CFLAGS) \
	-I$(SRC_DIR) -I$(SRC_DIR)/cs2vm2 -I$(SRC_DIR)/serverscript \
	-I$(REPO_ROOT) -I$(RSCACHE_DIR)/include -I$(RSCACHE_DIR)/src \
	-I$(TORIDRAW_DIR) -I$(TRSPK_DIR) -I$(BMP_DIR) -I$(HMAP_DIR) \
	-I$(REPO_ROOT)/3rd/miniz \
	-I$(REPO_ROOT)/3rd/xteas \
	-I$(REPO_ROOT)/3rd/sqlite \
	-I$(STB_DIR) \
	$(RSPROT_HDR_INCLUDES)
ifeq ($(CS2VM2_PROFILING),1)
CFLAGS += -DCS2VM2_PROFILING=1
endif
ifeq ($(TASK_PROFILING),1)
CFLAGS += -DTASK_PROFILING=1
endif
ifeq ($(BAKE_PROFILING),1)
CFLAGS += -DTORIRS_BAKE_PROFILING=1
endif
ifeq ($(MEMCPY_PROFILE),1)
CFLAGS += -DTORIRS_MEMCPY_PROFILE=1 -g
endif
ifeq ($(HELPER_PROFILE),1)
CFLAGS += -DTORIRS_HELPER_PROFILE=1 -g
HELPER_PROFILE_OBJ = $(OBJ_DIR)/helper_profile_arm.o
endif
ifeq ($(TORIRS_CLIENT_MONITOR),0)
CFLAGS += -DTORIRS_CLIENT_MONITOR=0
endif
ifeq ($(TELEMETRY),0)
CFLAGS += -DTORIRS_TELEMETRY=0
endif

# Just the two directories holding rsprot's headers, for the main build.
# Deliberately NOT the full $(RSPROT_INCLUDES): that set also carries -I3rd and
# -I$(SRC_DIR)/net so the library can resolve its own vendored deps, and putting
# those on every translation unit in the project would let an unrelated header
# resolve somewhere new. The net stack needs the buffer, not the search path.
#
# Defined with `=` and used above before it is defined, which make allows for
# recursive variables â CFLAGS is expanded at use, not here.
RSPROT_HDR_INCLUDES = -I$(RSPROT_DIR)/src -I$(RSPROT_DIR)/include -I$(RSPROT_DIR)

RSCACHE_CFLAGS = -std=c11 $(O_LEVEL) $(BUILD_DIAGNOSTIC_CFLAGS) -MMD -MP \
	-I$(RSCACHE_DIR)/include \
	-I$(RSCACHE_DIR)/src \
	-I$(RSCACHE_DIR) \
	-I$(REPO_ROOT)/3rd/bzip \
	-I$(REPO_ROOT)/3rd/miniz \
	-I$(REPO_ROOT)/3rd/xteas

# rsprot (protocol codecs) is a unity TU like rscache. Its include list is the
# authoritative one from 3rd/rsprot/makefile's INCLUDES, rewritten absolute:
# its own include/src/gen/root, plus src/net for the ISAAC/RSA implementations
# it adapts rather than re-ports, 3rd for tommath/xteas, and the repo root
# because src/net/rsa.h includes tommath as "3rd/tommath/tommath.h".
# rsprot's own makefile is where its warnings are visible; here it gets -w like
# everything else under 3rd/.
#
# Two TUs, not one, and the split is load-bearing -- see the header comment in
# rsprot_packets_unity.c. rsprot_unity.o is the self-contained library;
# rsprot_packets_unity.o is the codec set, which only links where an executor
# (3rd/rsprot/src/rsprot_exec.c, built as pkt_exec.o) is also linked.
# Factored out because three rules need it: the two rsprot unity TUs (via
# RSPROT_CFLAGS) and pkt_exec.o, which builds under the main CFLAGS -- it is
# this project's source -- but has to find rsprot_exec.h and rsprot_buf.h.
RSPROT_INCLUDES = \
	-I$(RSPROT_DIR)/include \
	-I$(RSPROT_DIR)/src \
	-I$(RSPROT_DIR)/gen \
	-I$(RSPROT_DIR) \
	-I$(SRC_DIR)/net \
	-I$(REPO_ROOT)/3rd \
	-I$(REPO_ROOT) \
	-I$(REPO_ROOT)/3rd/xteas

RSPROT_CFLAGS = -std=c11 $(O_LEVEL) $(BUILD_DIAGNOSTIC_CFLAGS) -MMD -MP \
	$(RSPROT_INCLUDES)

COMPRESS_CFLAGS = -std=c11 -O3 $(BUILD_DIAGNOSTIC_CFLAGS) -MMD -MP \
	-I$(REPO_ROOT)/3rd/bzip \
	-I$(REPO_ROOT)/3rd/miniz \
	-I$(REPO_ROOT)/3rd/xteas

# Soft3D/ToriDraw: TORIDRAW_OPT=1 forces -O2 even when the rest of the client
# is -O0 (perf harness). When OPT=1 the whole tree is already -O3, so leave it.
ifeq ($(TORIDRAW_OPT),1)
TORIDRAW_O_LEVEL = -O2
else
TORIDRAW_O_LEVEL = $(O_LEVEL)
endif
# Raster probes, off unless asked for. The rasterizer's measurement gates are
# compile-time (census/span_census.h, census/raster_ablate.h)
# because a runtime branch in the innermost span loop taxes the very thing it
# is there to measure. `?=` so this can be set from the environment and reach a
# build driven by ./launch, which does not forward make arguments:
#
#   rm -f src/build_win64_opt/toridraw_unity.o     # not dep-tracked for -D
#   TORIDRAW_PROBE_CFLAGS=-DTORIDRAW_SPAN_TRACE=1 ./launch run osrs239 ...
#
# Removing the unity object by hand is not optional: the .u.c files it pulls in
# are not dependency-tracked, and an added -D forces no rebuild on its own.
TORIDRAW_PROBE_CFLAGS ?=

# The render/raster debug facility (3rd/toridraw/toridraw_debug.u.c, gated by
# 3rd/toridraw/toridraw_debug.h) is compile-time for the same reason: its sites
# are per-model and per-face on the render path. These are shorthand for adding
# the -D to the probe flags above; the env vars of the same names then select
# within the facility at run time, so an instrumented binary is still silent
# until asked.
#
#   rm -f src/build_opt/toridraw_unity.o
#   make -C src TORIDRAW_DEBUG_STATS=1 ...    counters, printers, harnesses
#   make -C src TORIDRAW_DEBUG_NDJSON=1 ...   the above plus the NDJSON log
#
# The second implies the first; toridraw_debug.h is where that is decided.
ifeq ($(TORIDRAW_DEBUG_STATS),1)
TORIDRAW_PROBE_CFLAGS += -DTORIDRAW_DEBUG_STATS=1
endif
ifeq ($(TORIDRAW_DEBUG_NDJSON),1)
TORIDRAW_PROBE_CFLAGS += -DTORIDRAW_DEBUG_NDJSON=1
endif

# The batched walk's census (3rd/toridraw/graphics/batch_stats.h): how much of a
# frame reaches a presorted kernel. Three of its four counters sit inside the
# per-face loop of the walk they measure, so it is compile-time and there is no
# env var within it -- a build that has it reports at exit.
#
#   make -C src TORIDRAW_BATCH_STATS=1 ...
ifeq ($(TORIDRAW_BATCH_STATS),1)
TORIDRAW_PROBE_CFLAGS += -DTORIDRAW_BATCH_STATS=1
endif

# The winding-handedness bisect (3rd/toridraw/graphics/winding.h): cull the
# opposite screen-space winding, for checking whether an imported model's faces
# are wound against the engine convention. Compile-time because it answers the
# same for every face in the process; see the header for why it is not an env
# var like the sort's kernel knobs.
#
#   make -C src TORIDRAW_FLIP_WINDING=1 ...
ifeq ($(TORIDRAW_FLIP_WINDING),1)
TORIDRAW_PROBE_CFLAGS += -DTORIDRAW_FLIP_WINDING=1
endif

# The painter debug facility (painters/debug/painters_debug.u.c, gated by
# painters/debug/painters_debug.h) is compile-time for the same reason: the
# wedge log alone has ~25 sites inside the bucket drain loop, and a runtime
# branch there taxes the traversal it is measuring. The env vars named in that
# header then select within the facility at run time, so an instrumented binary
# is still silent until asked.
#
#   make -C src PAINTERS_DEBUG=1 ...   wedge log, draw-order dump, world-entity
#                                      trace, and the two debugger traps
#
# Global rather than a painter-only flag: app.c hands the wedge log the eye it
# is about to paint with, so the gate has to reach that translation unit too.
PAINTERS_PROBE_CFLAGS ?=
ifeq ($(PAINTERS_DEBUG),1)
PAINTERS_PROBE_CFLAGS += -DPAINTERS_DEBUG=1
endif

TORIDRAW_CFLAGS = -std=c11 $(TORIDRAW_O_LEVEL) $(BUILD_DIAGNOSTIC_CFLAGS) -MMD -MP \
	$(TORIDRAW_PROBE_CFLAGS) \
	-I$(TORIDRAW_DIR) \
	-I$(BMP_DIR)

# The M4-tuned projection file uses Mach-O assembly and a private eight-register
# ABI, so enable it only for native Apple arm64 SIMD builds. Every other lane
# keeps the existing portable SIMD/scalar dispatch.
TORIDRAW_PROJECTION_ASM_OBJ =
ifeq ($(PLATFORM),macos)
ifeq ($(shell uname -m),arm64)
ifneq ($(TORIDRAW_NO_SIMD),1)
TORIDRAW_CFLAGS += -DTORIDRAW_APPLE_NEON_PROJECTION_ASM=1
TORIDRAW_PROJECTION_ASM_OBJ = $(OBJ_DIR)/projection16.aarch64.o
endif
endif
endif

# Toolchain, SDL and link flags come from the selected platform block. The
# base subset also reaches the vendored units: a platform whose libc hides
# strdup behind a feature macro hides it from 3rd/ too.
CFLAGS += $(PLATFORM_CFLAGS) $(PLATFORM_CHROME_EXEC_CFLAGS) $(PLATFORM_CHROME_SURFACE_CFLAGS)
RSCACHE_CFLAGS  += $(PLATFORM_BASE_CFLAGS)
RSPROT_CFLAGS   += $(PLATFORM_BASE_CFLAGS)
COMPRESS_CFLAGS += $(PLATFORM_BASE_CFLAGS)
TORIDRAW_CFLAGS += $(PLATFORM_BASE_CFLAGS)
LDFLAGS = $(PLATFORM_LDFLAGS) $(PLATFORM_STRIP_LDFLAGS)
# The long-frame telemetry (perf/long_frame.h): telemetry's long_frame source,
# compiled with the module everywhere, on at run time by default on the web
# lane only (natively TORIRS_LONG_FRAME_LOG=1 turns it on, to stderr).
# LONG_FRAME=0 compiles it out alone, for the overhead comparison.
ifneq ($(LONG_FRAME),)
CFLAGS += -DTORIRS_LONG_FRAME=$(LONG_FRAME)
endif

# The scenery record's debug fields (world/entity_scenery.h), stated for every
# object of an optimized build: a test compiled with asserts on against them
# (-UNDEBUG) would otherwise have a larger record than they have.
ifneq ($(OPT_RELEASE_CFLAGS),)
LOC_PROVENANCE  ?= 0
CFLAGS          += -DTORIRS_LOC_PROVENANCE=$(LOC_PROVENANCE)
endif

# Empty unless OPT=1; see the definition above. Every compile that feeds the
# final link gets these, because a partly-LTO link is a silently partly-
# optimized one -- GCC accepts the mixture and just leaves the plain objects
# out of the whole-program pass.
CFLAGS          += $(OPT_RELEASE_CFLAGS)
RSCACHE_CFLAGS  += $(OPT_RELEASE_CFLAGS)
RSPROT_CFLAGS   += $(OPT_RELEASE_CFLAGS)
COMPRESS_CFLAGS += $(OPT_RELEASE_CFLAGS)
TORIDRAW_CFLAGS += $(OPT_RELEASE_CFLAGS)
LDFLAGS         += $(OPT_RELEASE_LDFLAGS)
ifeq ($(MEMCPY_PROFILE),1)
LDFLAGS += -Wl,--wrap=memcpy
endif

# Neither sanitizer exists on the Windows lanes, and that is not a matter of
# picking a better toolchain: GCC's libsanitizer has no *-w64-mingw32 entry in
# its configure.tgt, so no MinGW build -- the repository's included -- ships
# libasan, libubsan, or the libsanitizer.spec the driver reads. The flags
# COMPILE there; it is the LINK that dies, after every object in the tree, with
# "cannot read spec file 'libsanitizer.spec'" -- a message naming neither the
# flag that asked for it nor the lane that cannot have it. Say it here, at
# parse time, before anything is built.
ifneq ($(filter $(PLATFORM),win32 win64),)
ifeq ($(ENABLE_ASAN),1)
$(error ENABLE_ASAN=1 is impossible on PLATFORM=$(PLATFORM): GCC has no \
sanitizer runtime for MinGW. Use MEMPROF=1 or MEMTRACE=1 for heap work on \
this lane, or run the ASan flavor on the macOS/Linux lane)
endif
ifeq ($(ENABLE_UBSAN),1)
$(error ENABLE_UBSAN=1 is impossible on PLATFORM=$(PLATFORM): GCC has no \
sanitizer runtime for MinGW, so -fsanitize=undefined has no libubsan to link. \
Run the UBSan flavor on the macOS/Linux lane)
endif
endif

ifeq ($(ENABLE_ASAN),1)
# ASan sees malloc, not a block carved from an arena chunk: every arena block
# becomes its own malloc, with the same lifetimes (src/mem/torirs_mem.h).
CFLAGS += -DTORIMEM_ARENAS=0
CFLAGS += -fsanitize=address -fno-omit-frame-pointer -DTORIRS_ENABLE_ASAN=1
RSCACHE_CFLAGS += -fsanitize=address -fno-omit-frame-pointer -DTORIRS_ENABLE_ASAN=1
RSPROT_CFLAGS += -fsanitize=address -fno-omit-frame-pointer -DTORIRS_ENABLE_ASAN=1
COMPRESS_CFLAGS += -fsanitize=address -fno-omit-frame-pointer -DTORIRS_ENABLE_ASAN=1
TORIDRAW_CFLAGS += -fsanitize=address -fno-omit-frame-pointer -DTORIRS_ENABLE_ASAN=1
LDFLAGS += -fsanitize=address
ifeq ($(PLATFORM),macos)
ASAN_DYLD_SHIM := $(OBJ_DIR)/asan_dyld_shim.dylib
ASAN_COMPAT_SRC := platform/asan_compat.c
endif
endif

ifeq ($(TORIDRAW_NO_SIMD),1)
# The selection ladder in impl/projection/projection.perspective.portable.dispatch.u.c
# picks a kernel from the host's ISA macros unless the matching *_DISABLED is
# defined. Define all of them and every host lands on the scalar file.
TORIDRAW_CFLAGS += -DNEON_DISABLED=1 -DAVX2_DISABLED=1 -DSSE41_DISABLED=1 \
	-DSSE2_DISABLED=1 -DSSE_DISABLED=1
endif

ifeq ($(ENABLE_UBSAN),1)
# `shift` too: a left shift of a negative value, or into or past the sign bit,
# is as undefined as an overflowing add, and an optimiser may assume neither
# happens. ToriDraw's fixed-point code does both on purpose (Java's int wraps);
# it says so with the wrap helpers in graphics/int_wrap.h or in unsigned, so
# a report here is a site that does not (fx-ub, fx3-toolchain L3, fx4-build
# O4/O5). UBSAN_CHECKS is overridable on the command line.
UBSAN_CHECKS ?= signed-integer-overflow,shift
TORIDRAW_CFLAGS += -fsanitize=$(UBSAN_CHECKS) -fno-sanitize-recover=$(UBSAN_CHECKS)
# Only ToriDraw is instrumented, but the runtime still has to be linked in.
LDFLAGS += -fsanitize=undefined
endif

ASAN_DYLD_SHIM ?=

# --- Heap instrumentation (MEMTRACE=1) -----------------------------------
# -fno-builtin-* has to reach every translation unit, not just the tracer: the
# compiler is otherwise free to fold a malloc/free pair away or lower calloc to
# its own inline sequence, and those allocations then never reach the hooks.
# How the hooks are reached differs per platform (dlsym interposition on macOS,
# the linker's --wrap elsewhere, a shorter wrap list on emscripten), so that is
# PLATFORM_MEMTRACE_WRAP_LDFLAGS in platform.mk rather than a test here.
# ASan hooks the same functions, so the two cannot be combined.
ifeq ($(MEMTRACE),1)
ifeq ($(ENABLE_ASAN),1)
$(error MEMTRACE=1 and ENABLE_ASAN=1 both hook malloc â pick one)
endif
MEMTRACE_CFLAGS := -DTORIRS_MEMTRACE=1 -DTORIMEM_ARENAS=0 \
	-fno-builtin-malloc -fno-builtin-calloc -fno-builtin-realloc -fno-builtin-free
CFLAGS          += $(MEMTRACE_CFLAGS)
RSCACHE_CFLAGS  += $(MEMTRACE_CFLAGS)
RSPROT_CFLAGS   += $(MEMTRACE_CFLAGS)
COMPRESS_CFLAGS += $(MEMTRACE_CFLAGS)
TORIDRAW_CFLAGS += $(MEMTRACE_CFLAGS)
LDFLAGS += $(PLATFORM_MEMTRACE_WRAP_LDFLAGS)
endif

# --- Retained-heap profiling (MEMPROF=1) ---------------------------------
# Windows-only sibling of MEMTRACE, and mutually exclusive with it: both define
# the same __wrap_ entry points. This one keeps live totals per call site rather
# than a timeline, so it answers "what is still allocated at exit, and by whom".
# Its own wrap list rather than PLATFORM_MEMTRACE_WRAP_LDFLAGS -- ld errors on
# a wrapped symbol whose __wrap_ half nobody defines, and this file defines
# five of the seven that list names.
# -g only: the profiler reads __builtin_return_address(0), not the stack, so the
# frame pointer stays omitted and the lane keeps the codegen it is measuring.
ifeq ($(MEMPROF),1)
ifeq ($(MEMTRACE),1)
$(error MEMPROF=1 and MEMTRACE=1 both define __wrap_malloc - pick one)
endif
ifeq ($(ENABLE_ASAN),1)
$(error MEMPROF=1 and ENABLE_ASAN=1 both hook malloc - pick one)
endif
MEMPROF_CFLAGS := -DTORIRS_MEMPROF=1 -DTORIMEM_ARENAS=0 -g \
	-fno-builtin-malloc -fno-builtin-calloc -fno-builtin-realloc -fno-builtin-free
CFLAGS          += $(MEMPROF_CFLAGS)
RSCACHE_CFLAGS  += $(MEMPROF_CFLAGS)
RSPROT_CFLAGS   += $(MEMPROF_CFLAGS)
COMPRESS_CFLAGS += $(MEMPROF_CFLAGS)
TORIDRAW_CFLAGS += $(MEMPROF_CFLAGS)
LDFLAGS += -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc \
	-Wl,--wrap=free -Wl,--wrap=strdup
endif

# The Porcelain layer, as one name.
#
# Adding a file to the layer has broken the build twice: once for the panel
# reconciler, once for the frame verbs. Both times the break surfaced as an
# undefined symbol while linking some unrelated plugin's test, a long way from
# the file that was added, and both times the fix was to find every rule that
# had spelled the list out and add one more path to it. Spell it once instead.
#
# It is defined HERE, above $(SRCS), and not down beside test-porcelain where
# it was born, for the reason the SS_SRCS comment further down states about
# itself: $(SRCS) names it, and the per-source compile rules are generated by
# an $(eval) that expands $(SRCS) at the point the makefile is READ. A name
# defined after that point expands to nothing there, so no rule is generated
# for any file in it -- while $(OBJS), expanded later in the link recipe, still
# lists the objects. The build then gets all the way to the link and fails with
# "no such file or directory: build_x/porcelain.o" for four files it never
# tried to compile. Only a fresh object directory sees it; a tree that already
# had the objects from before the list was factored out links happily.
# The lifetime-group allocator (src/mem/torirs_mem.h). Any rule that compiles
# or links a file allocating through ToriMem names this list too. Defined above
# $(SRCS) for the reason PORCELAIN_SRCS states just below.
# The trigger layer (task_trigger.c, what a parked task waits on) rides with
# the allocator: every binary that has a task queue links this list.
TORIMEM_SRCS = mem/torirs_mem.c task/task_trigger.c

# What runs sealed tasks (src/task; tools/task_modules.py is its map), and what the
# client and the worker add to it: the kinds of sealed task and the carrier
# over the platform's worker thread. What puts them on the task queues is the
# client's alone.
TASK_RUNTIME_SRCS = task/task_parcel.c task/task_flat.c task/task_idmap.c task/task_port.c task/task_archive.c task/task_loop.c \
	task/task_desk.c task/task_dispatch.c task/task_store.c task/task_hub.c
# The engine's own formats that a kind makes.
TASK_KINDS_ENGINE_SRCS = engine/torirs_types.c engine/torirs_component_hook.c engine/torirs_model_from_rscache.c \
	engine/texture_palette_bake.c engine/torirs_sprite_from_rscache.c engine/torirs_font_from_rscache.c engine/toridraw_animation_from_rscache.c \
	$(REPO_ROOT)/3rd/toridraw/toridraw_animation.c $(REPO_ROOT)/3rd/toridraw/toridraw_alloc.c \
	$(REPO_ROOT)/3rd/toridraw/osrs/palette.c
# The two kinds that make the world, and the records they read (src/library).
# A program with no world builder links the stand-ins.
TASK_WORLD_SRCS = task/kinds/task_world.c engine/world_builder/world_maker.c library/cache_library.c \
	library/cache_library_client.c library/cache_library_worker.c
TASK_WORLD_ABSENT_SRCS = task/kinds/task_world_absent.c library/cache_library_absent.c
TASK_SRCS = $(TASK_RUNTIME_SRCS) task/task_wire.c task/task_clock.c task/workers/task_carrier_platform.c task/kinds/task_kinds.c task/kinds/task_archive_bytes.c \
	task/kinds/task_sound_render.c task/kinds/task_sample_decode.c task/kinds/task_worldmap_decode.c \
	task/kinds/task_model_decode.c task/kinds/task_sprite_decode.c task/kinds/task_sequence_decode.c \
	task/kinds/task_skeletal_decode.c \
	task/kinds/task_archive_read.c task/kinds/task_archive_unpack.c task/kinds/task_font_decode.c task/kinds/task_texture_decode.c \
	task/kinds/task_worldmap_region.c task/kinds/task_song_unpack.c

PORCELAIN_SRCS = plugin/porcelain/porcelain.c plugin/porcelain/porcelain_helpers.c \
		plugin/porcelain/porcelain_panel.c

# platform/platform_sdl2*.c is shared (emscripten ports SDL2); the IO, audio
# and 3D-renderer backends are per-platform and come in via $(PLATFORM_SRCS).

# The client's protocol module (net/proto/proto.h): every revision's wire
# table, codecs and entity streams come from 3rd/rsprot through it. It reads
# rsprot's codec, prot-table and info-stream headers, so it has explicit rules
# below and stays out of the generic one.
# Defined ahead of SRCS: a rule's prerequisites are expanded where the rule
# is read, so $(TARGET): $(OBJS) would otherwise link them without building
# them.
PROTO_SRCS = net/proto/proto_reconnect.c net/proto/proto_out.c net/proto/proto_adapt.c
PROTO_OBJS = $(patsubst net/proto/%.c,$(OBJ_DIR)/%.o,$(PROTO_SRCS))
# One executor per supported revision (src/net/rev/revisions.ini), GENERATED by
# tools/rev_exec_gen.py: each calls its revision's own RSProt codecs.
REV_EXEC_SRCS = $(sort $(wildcard net/rev/*/*_exec.c))
REV_EXEC_OBJS = $(patsubst %.c,$(OBJ_DIR)/%.o,$(notdir $(REV_EXEC_SRCS)))
# system_random.c is the login's source of random numbers.
LOGIN_SRCS = net/login/login_lc.c net/login/login_lc_messages.c net/login/login_osrs.c \
	net/login/login_osrs_messages.c net/login/login_os1.c net/login/login_os1_messages.c \
	net/system_random.c

# The client process: main() and the main/ modules it is split into
# (main/main_internal.h). Test binaries link the client's objects WITHOUT
# these -- they bring their own main() -- so name the set once, here, and
# filter it out as $(OBJS_NO_MAIN).
MAIN_SRCS = main.c \
	main/main_args.c \
	main/main_boot_app.c \
	main/main_boot_net.c \
	main/main_boot_window.c \
	main/main_boot_worker.c \
	main/main_canvas.c \
	main/main_config.c \
	main/main_dump.c \
	main/main_editor_launch.c \
	main/main_executor_js5.c \
	main/main_exit_report.c \
	main/main_frame.c \
	main/main_launch_service.c \
	main/main_long_frame.c \
	main/main_pacing.c \
	main/main_probe_boot.c \
	main/main_renderer.c \
	main/main_renderer_check.c \
	main/main_monitor.c \
	main/main_renderer_d3d9.c \
	main/main_renderer_gl3.c \
	main/main_renderer_gles2.c \
	main/main_renderer_gles3.c \
	main/main_renderer_software.c \
	main/main_renderer_webgl1.c \
	main/main_renderer_webgl2.c \
	main/main_replay.c \
	main/main_sim.c \
	main/main_sim_boot.c \
	main/main_sim_game.c \
	main/main_sim_input.c \
	main/main_sim_window.c \
	main/main_slice.c \
	main/main_teardown.c \
	main/main_trace.c \
	main/main_web.c

# What the picture waits for and what may run later (app/work/app_work.h).
APP_WORK_SRCS = \
	app/work/app_after_picture.c \
	app/work/app_between_turns.c \
	app/work/app_frame_room.c \
	app/work/app_landing_queue.c \
	app/work/app_later_queue.c \
	app/work/app_load_queue.c \
	app/work/app_main_queue.c \
	app/work/app_priced_run.c \
	app/work/app_waited.c \
	app/work/app_work_checks.c \
	app/work/app_work_init.c \
	app/work/app_work_left.c \
	app/work/app_workers.c

SRCS = $(MAIN_SRCS) executor_config.c app.c pacer.c boot_telemetry.c \
	clock/game_clock.c \
	$(TORIMEM_SRCS) \
	cfgstore/cfgstore.c cfgstore/cfgstore_build.c cfgstore/cfgstore_disk.c \
	app/app_audio.c \
	app/app_boot.c \
	app/app_cs2_jit.c \
	app/app_editor_session.c \
	app/app_features.c \
	$(APP_WORK_SRCS) \
	app/app_device_lock.c \
	app/app_script_debug.c \
	app/app_scene_export.c \
	app/app_camera.c \
	app/app_canvas_layout.c \
	app/app_chat_focus.c \
	app/app_chrome.c \
	app/app_client_trigger.c \
	app/app_cs2_flush.c \
	app/app_cs2_outbox.c \
	app/app_cs2_scene.c \
	app/app_debug_ui.c \
	app/app_design_predict.c \
	app/app_entity_sync.c \
	app/app_frame.c \
	app/app_frame_click.c \
	app/app_frame_intents.c \
	app/app_frame_keys.c \
	app/app_turn.c \
	app/app_frame_publish.c \
	app/app_host_request.c \
	app/app_hotkeys.c \
	app/app_if_events.c \
	app/app_if_models.c \
	app/app_lookup.c \
	app/app_map_editor.c \
	app/app_mapeditor_app.c \
	app/app_mapeditor_camera.c \
	app/app_mapeditor_overlay.c \
	app/app_minimap.c \
	app/app_minimenu.c \
	app/app_net.c \
	app/app_gameproto_exec.c \
	app/app_overlay.c \
	app/app_overlay_entities.c \
	app/app_assets.c \
	app/app_continuation.c \
	app/app_tasks_ground.c \
	app/app_tasks_effects.c \
	app/app_tasks_locs.c \
	app/app_tasks_entities.c \
	app/app_tasks_if_assets.c \
	app/app_tasks_mounts.c \
	app/app_tasks_scripts.c \
	app/app_plugin_api.c \
	app/app_plugin_assets.c \
	app/app_plugin_bridge.c \
	app/app_plugin_drive_events.c \
	app/app_plugin_object.c \
	app/app_plugin_panel.c \
	app/app_render.c \
	app/app_replay_control.c \
	app/app_role_derive.c \
	app/app_session_resume.c \
	app/app_textures.c \
	app/app_tick.c \
	app/app_title.c \
	app/app_tool_damage_test.c \
	app/app_tool_frame_time.c \
	app/app_tool_free_camera.c \
	app/app_tool_hover_footprint.c \
	app/app_tool_loc_editor.c \
	app/app_tool_paint_stepper.c \
	app/app_tool_projectile.c \
	app/app_tool_spawn.c \
	app/app_tool_spotanim.c \
	app/app_tool_world_reload.c \
	app/app_tools.c \
	app/app_ui_host.c \
	app/app_varp_transforms.c \
	app/app_viewport.c \
	app/app_wev.c \
	app/app_world_apply.c \
	app/app_world_click.c \
	app/app_world_edit.c \
	app/app_world_frame.c \
	app/app_world_job.c \
	app/app_world_region.c \
	app/app_world_stream.c app/app_world_deck.c app/app_world_held.c worldstream/worldstream.c worldstream/zone_owners.c \
	app/app_rebuild_rig.c \
	app/app_scene.c \
	app/app_scene_frame.c \
	app/app_world_load.c \
	app/app_world_paint.c \
	app/app_world_project.c \
	app/app_world_query.c \
	app/app_world_rebuild.c \
	app/app_world_seq.c \
	app/app_world_spawn.c \
	app/app_world_sync.c \
	app/app_worldmap.c \
	$(PLATFORM_WINDOW_SRC) $(PLATFORM_CHROME_EXEC_SRC) $(PLATFORM_CHROME_SURFACE_SRC) \
	platform/platform_app_icon.c \
	platform/platform_memory.c \
	platform/platform_renderer_soft3d.c \
	platform/platform_renderer_soft3d_check.c \
	platform/text_input_gate.c \
	platform/device_caps.c \
	$(ASAN_COMPAT_SRC) \
	$(PLATFORM_SRCS) \
	$(PLATFORM_EXTRA_SRCS) \
	$(JS5_SRCS) \
	game/rs_ground_items_dirty.c \
	game/rs_worldmap_drag.c \
	ui/uitree_if_events.c \
	ui/uitree_if_store.c \
	ui/uitree_if_models.c \
	ui/uitree_canvas_floor.c \
	game/rs_title_session.c \
	editor/loc_editor_selection.c \
	render/overlay_stage.c \
	render/tile_mark_stage.c \
	render/panel_overlay_stage.c \
	render/cam_script.c \
	render/render_mode.c \
	render/painter_cull_bake.c \
	render/world_views.c \
	render/skybox_slot.c \
	render/render_skip.c \
	render/viewport_blank.c \
	render/renderer_launch.c \
	render/wev_flat.c \
	render/wev_flat_live.c \
	render/minimap_bake.c \
	render/wev_flat_outline.c \
	game/rs_worldmap_view.c \
	game/rs_worldmap_surface.c \
	ui/inv_drag.c \
	ui/target_select.c \
	ui/chat_line.c \
	ui/minimap_view.c \
	ui/uitree_kept_mounts.c \
	ui/canvas_scale.c \
	ui/tree_refresh.c \
	ui/chrome_compositor.c \
	ui/settings_pickers.c \
	ui/dev_overlay.c \
	ui/uitree_keyboard_owner.c \
	ui/uitree_popup_place.c \
	engine/asset_requests.c \
	engine/asset_load_task.c \
	engine/entity_spotanim.c \
	engine/toridraw_element_anim.c \
	torirs_env_values.c \
	engine/world_seq_source_toridraw.c \
	plugin/torirs_plugin_mesh.c \
	plugin/plugin_frame_binding.c \
	plugin/plugin_highlights.c \
	plugin/plugin_geometry.c \
	plugin/plugin_panel.c \
	plugin/plugin_screenshots.c \
	plugin/plugin_boot_config.c \
	features/feature_facts.c \
	render/torirs_frame.c render/torirs_pick.c render/torirs_pick_pass.c \
	render/torirs_damage_region.c \
	render/torirs_wedge_camera_path.c \
	render/torirs_viewport_projection.c \
	render/trspk_toridraw.c render/trspk_sprite.c render/trspk_pose_pool.c \
	input/torirs_input.c input/torirs_keymap.c input/torirs_input_cmd.c \
	input/torirs_touch.c input/torirs_gesture.c \
	input/torirs_input_claims.c input/torirs_world_tap.c input/torirs_frame_modifiers.c \
	$(BMP_DIR)/bmp.c \
	cs2vm2/cs2vm2.c cs2vm2/cs2vm2_script.c cs2vm2/cs2vm2_jit.c cs2vm2/cs2vm2_callee.c cs2vm2/cs2vm2_runtime.c cs2vm2/cs2vm2_profiling.c cs2vm2/cs2vm2_trigger_args.c \
	cs2vm2/cs2vm2_strpool.c \
	cs1vm/cs1vm.c cs1vm/cs1vm_script.c \
	game/rs_player_stats.c game/rs_cs1_host.c \
	game/rs_hitsplat.c engine/dat2/task_dat2_hitsplat_load.c \
	game/rs_healthbar.c engine/dat2/task_dat2_healthbar_load.c \
	game/rs_soundscape.c engine/dat2/task_dat2_soundscape_load.c \
	game/rs_ui_slots.c game/rs_social.c game/rs_loot_store.c game/rs_clientcode.c game/rs_if1_buttons.c \
	game/rs_idk_design.c game/rs_design_panel.c \
	game/rs_chat.c game/rs_chat_text.c game/rs_overhead_speech.c game/rs_gameproto_exec.c \
	game/rs_title.c game/rs_login_replies.c game/rs_preload.c \
	game/rs_game_events.c \
	game/rs_worldmap.c \
	game/rs_worldmap_render.c \
	cs2vm2/cs2_opcode_meta.c engine/cache_provider.c engine/cache_provider_audio.c engine/cache_provider_obj_index.c modelfacts/modelfacts.c zonelight/zone_lights.c zonelight/zone_light_task.c engine/proctex/proctex_generator.c engine/cs2vm2_script_from_rscache.c \
	engine/cache_mounts.c \
	engine/cs2_opcode_dialect.c engine/cs2_script_decode.c \
	engine/torirs_lru.c \
	engine/torirs_model_inst_cache.c \
	engine/torirs_types.c engine/torirs_model_from_rscache.c \
	engine/torirs_component_from_rscache.c \
	engine/torirs_objtype_from_rscache.c engine/torirs_npctype_from_rscache.c \
	engine/torirs_spotanimtype_from_rscache.c \
	engine/torirs_sound_from_rscache.c \
	$(TASK_SRCS) task/workers/task_workers.c task/workers/task_fetch.c $(PLATFORM_WORKER_SRCS) \
	platform/platform_store_writes.c \
	$(TASK_WORLD_SRCS) world/world_wire.c painters/painters_wire.c \
	engine/torirs_idk_from_rscache.c \
	engine/torirs_map_from_rscache.c engine/torirs_location_from_rscache.c \
	engine/torirs_flotype_from_rscache.c \
	engine/torirs_sprite_from_rscache.c engine/torirs_font_from_rscache.c \
	engine/torirs_enum_from_rscache.c engine/torirs_struct_from_rscache.c \
	engine/torirs_paramtype_from_rscache.c engine/torirs_db.c \
	engine/torirs_worldmap_from_rscache.c \
	engine/png_decode.c engine/jpeg_decode.c engine/title_panel.c engine/title_flames.c \
	engine/boot_bar.c \
	engine/dat2/task_dat2_title_panel_load.c \
	engine/uitree_from_component.c engine/texture_palette_bake.c \
	engine/dat1/dat1_buildcache.c ui/ifstore.c engine/task_model_load.c engine/store_read.c \
	engine/dat2/task_dat2_group_load.c \
	engine/dat1/task_dat1_jagfile_load.c \
	engine/dat1/task_dat1_component_pack_load.c engine/dat1/task_dat1_clientscript_load.c \
	engine/dat1/task_dat1_obj_load.c engine/dat1/task_dat1_npc_load.c \
	engine/dat1/task_dat1_spotanim_load.c engine/dat1/task_dat1_sound_load.c \
	engine/dat1/dat1_music.c engine/dat1/dat1_soundfont.c engine/dat1/web_file.c \
	engine/dat1/task_dat1_music_load.c game/rs_old_music.c \
	engine/dat1/task_dat1_idk_load.c \
	engine/dat1/task_dat1_component_load.c \
	engine/dat1/task_dat1_sprite_load.c engine/dat1/task_dat1_font_load.c \
	engine/dat1/task_dat1_map_load.c engine/dat1/task_dat1_loc_load.c \
	engine/dat1/task_dat1_flotype_load.c engine/dat1/task_dat1_texture_load.c \
	engine/dat1/task_dat1_sequence_load.c \
	engine/dat2/dat2_buildcache.c engine/dat2/dat2_group_cache.c \
	engine/dat2/task_dat2_component_pack_load.c engine/dat2/task_dat2_clientscript_load.c \
	engine/cs2_jit_cache.c engine/task_cs2_jit_pack.c \
	engine/dat2/task_dat2_clientscript_table_load.c \
	engine/dat2/task_dat2_obj_load.c engine/dat2/task_dat2_npc_load.c engine/dat2/task_dat2_config_warm.c \
	engine/dat2/task_dat2_spotanim_load.c engine/dat2/task_dat2_sound_load.c \
	engine/dat2/task_dat2_idk_load.c \
	engine/dat2/task_dat2_map_load.c engine/dat2/task_dat2_ref_table_load.c engine/dat2/task_dat2_loc_load.c \
	engine/dat2/task_dat2_flotype_load.c engine/dat2/task_dat2_underlay_load.c \
	engine/dat2/task_dat2_texture_load.c \
	engine/dat2/task_dat2_preload.c engine/dat2/task_dat2_group_touch.c engine/dat2/dat2_resident.c \
	engine/dat2/task_dat2_resident_load.c \
	engine/dat2/task_dat2_cfgstore_gather.c engine/dat2/task_dat2_model_facts.c \
	engine/dat1/task_dat1_preload.c \
	engine/dat2/task_dat2_sprite_load.c engine/dat2/task_dat2_font_load.c \
	engine/dat2/task_dat2_defaults_sprite_load.c \
	engine/dat2/task_dat2_enum_load.c engine/dat2/task_dat2_struct_load.c \
	engine/dat2/task_dat2_param_load.c engine/dat2/task_dat2_invtype_load.c \
	engine/dat2/task_dat2_varbit_load.c engine/dat2/task_dat2_varp_load.c \
	engine/dat1/task_dat1_varp_load.c engine/dat1/task_dat1_varbit_load.c \
	engine/dat2/task_dat2_dbrow_load.c engine/dat2/task_dat2_dbindex_load.c \
	engine/dat2/task_dat2_dbtable_load.c \
	engine/dat2/task_dat2_component_load.c \
	engine/dat2/task_dat2_worldmap_load.c \
	engine/dat2/task_dat2_mapelement_load.c \
	engine/dat2/task_dat2_worldmap_geography_load.c \
	engine/uitree_builder/uitree_builder.c \
	engine/uitree_builder/uitree_builder_manifest.c \
	engine/uitree_builder/uitree_builder_bake.c \
	engine/uitree_builder/uitree_builder_inv.c \
	engine/uitree_builder/task_uibuilder_assets_load.c \
	engine/uitree_builder/task_uitree_build.c \
	engine/uitree_builder/task_interface_open.c \
	engine/uitree_builder/task_group_mount.c \
	engine/asset_cache_loaders.c \
	engine/uitree_builder/task_slot_mount.c \
	engine/task_obj_model_load.c \
	engine/uitree_scene_bridge.c engine/obj_icon_memo.c \
	engine/static_sprites.c \
	engine/uitree_builder/task_static_sprites_load.c \
	engine/player_appearance.c \
	engine/toridraw_animation_from_rscache.c \
	engine/dat2/task_dat2_sequence_load.c \
	engine/dat2/task_dat2_skeletal_load.c \
	engine/uitree_cmd_render.c \
	engine/toridraw_sprite_from_torirs.c \
	engine/toridraw_font_from_torirs.c \
	engine/toridraw_model_from_torirs.c \
	game/rs_cs2_host.c game/cs2_text_template.c game/rs_cs2_client_ops.c game/rs_cs2_social_ops.c game/rs_cs2_market_ops.c game/rs_clan.c game/rs_group_store.c game/rs_friends_chat.c game/cs2_call.c game/cs2_records.c game/cs2_outbox.c game/cs2_transmit.c game/rs_cs2_dispatch.c game/cs2_harness.c game/content_test.c game/content_test_sailing.c game/rs_minimenu_build.c \
	game/rs_minimenu_world.c \
	game/task_gameproto_exec.c game/task_exec_entity_info.c game/task_entity_assets.c game/rs_entity_sync.c game/rs_audio.c \
	game/rs_entity_apply.c game/rs_loc_tasks.c \
	game/entity_info_scratch.c \
	game/rs_prefs.c game/task_prefs_io.c game/preview_state.c \
	game/rs_save_debounce.c \
	game/rs_accounts.c game/task_accounts_io.c \
	game/rs_title_accounts.c game/rs_title_music.c \
	audio/torirs_pcm.c audio/torirs_mixer.c audio/torirs_midi_file.c \
	audio/torirs_soundbank.c audio/torirs_midi_synth.c audio/torirs_music.c \
	audio/torirs_font_voice.c audio/torirs_sf2.c audio/torirs_midi_song.c \
	engine/dat2/task_dat2_music_load.c \
	engine/uitree_anim.c engine/entity_model_build.c engine/uitree_role_load.c \
	ui/uitree.c ui/uitree_hook.c ui/uitree_component_options.c engine/torirs_component_hook.c ui/uitree_layout.c ui/uitree_build.c ui/uitree_host.c ui/uitree_frame.c ui/uitree_role.c \
	ui/uitree_input.c ui/uitree_hover.c ui/uitree_scroll.c ui/uitree_emit.c \
	ui/uitree_inv_view.c ui/uitree_obj_cell.c ui/uitree_cross.c ui/uitree_ink.c ui/uitree_minimenu.c \
	ui/uitree_hovertext.c ui/uitree_debug_overlay.c ui/uitree_snapshot.c \
	ui/torirs_chrome_exec.c ui/torirs_chrome_exec_kind.c ui/torirs_chrome_shell.c \
	ui/torirs_chrome_panel_draw.c ui/torirs_chrome_bake.c \
	ui/torirs_chrome_rail.c ui/torirs_chrome_items.c \
	ui/torirs_chrome_inkwell.c \
	ui/torirs_chrome_mirror.c \
	engine/torirs_debug_font_baked.c engine/torirs_chrome_skin_baked.c engine/torirs_chrome_skin_tiers.c \
	engine/torirs_chrome_font_vector_baked.c \
	ui/uitree_interact.c \
	varp/varp_manager.c \
	varc/varc_manager.c \
	inv/inv_manager.c \
	cmd/cmdring.c cmd/cmdbus.c \
	net/isaac.c net/rsa.c net/ringbuf.c net/jbase37.c net/wordpack.c net/chat_huffman.c \
	$(LOGIN_SRCS) net/packetbuffer.c net/net.c net/net_out.c \
	net/net_link_watch.c \
	net/net_keepalive.c \
	net/net_once.c \
	net/session_end.c \
	game/rs_clientscript_queue.c \
	game/rs_server_tick.c \
	game/rs_event_ring.c game/rs_effect_log.c \
	game/rs_server_state.c \
	game/settle_gate.c \
	game/rs_pending.c \
	game/rs_rebuild_region.c \
	game/rs_scene_frame.c \
	game/rs_npc_update_origin.c \
	game/rs_hint_arrow.c \
	game/rs_player_ops.c \
	game/rs_interaction_mode.c \
	game/rs_session_info.c \
	game/rs_client_phase.c \
	game/rs_boot_state.c \
	game/rs_sailing_hud.c \
	game/rs_tile_highlight_watch.c \
	game/rs_mouseover_report.c \
	perf/frame_history.c \
	perf/frame_clock.c \
	perf/client_monitor.c \
	telemetry/telemetry.c \
	perf/boot_pump_stats.c \
	editor/editor_preview_camera.c \
	editor/map_editor_ghost.c \
	editor/map_editor_app.c \
	editor/hover_footprint.c \
	render/world_camera_orbit.c \
	render/world_picture_camera.c \
	net/rev/revpacket.c \
	net/rev/packets/pkt_player_appearance.c \
	net/rev/gameproto_rev_params.c \
	bootmanifest/bootmanifest.c features/features.c \
	platform/sockstream.c platform/platform_mdns.c platform/platform_socket.c \
	platform/net_transport_tcp.c platform/net_transport_ws.c \
	platform/net_transport_ws_frame.c platform/net_transport_ws_handshake.c \
	platform/net_transport_embed.c platform/launch_sessions.c \
	platform/net_transport_replay.c net/rsprox_recording.c \
	replay/replay_timeline.c replay/replay_scrub.c \
	replay/replay_ledger.c replay/replay_ledger_entity.c replay/replay_ledger_verify.c \
	replay/replay_npc_types.c \
	replay/replay_classify.c replay/replay_world.c replay/replay_world_apply.c \
	replay/replay_chase.c \
	replay/replay_digest.c \
	replay/replay_checkpoint.c replay/replay_checkpoint_check.c ui/uitree_checkpoint.c app/app_checkpoint.c \
	replay/replay_checkpoint_store.c replay/replay_checkpoint_play.c \
	net/sha256.c net/pow_sha256.c net/flat_json.c net/proto/proto_info.c \
	$(PROTO_SRCS) $(REV_EXEC_SRCS) \
	revconfig/revconfig.c revconfig/revconfig_load.c revconfig/revconfig_refs.c \
	revconfig/revconfig_profile.c \
	world/entity_pool.c world/world_entity.c world/entity_pathing.c \
	world/entity_registry.c world/world_pickset.c world/world.c world/world_cycle.c \
	world/worldview.c \
	world/wev_aboard_trace.c \
	world/proj_spawn_latch.c \
	sideapp/side_app.c \
	world/wev.c world/wev_deck.c engine/dat2/task_dat2_wevconfig_load.c engine/dat2/task_dat2_grouptype_load.c engine/dat2/task_dat2_varclantype_load.c \
	engine/world_builder/world_gather.c \
	editor/editor.c editor/editor_doc.c editor/editor_jm2.c editor/editor_spawn.c \
	editor/editor_cmd.c editor/editor_derive.c editor/editor_host_local.c editor/editor_records.c \
	editor/editor_host_remote.c editor/editor_panel.c \
	torirsmaped/torirs_maped.c torirsmaped/torirs_maped_buf.c \
	torirsmaped/torirs_maped_cmdwire.c torirsmaped/torirs_maped_embed.c \
	render/torirs_polygon.c render/torirs_arc.c \
	game/rs_highlight.c game/rs_clientop.c game/rs_entity_overlay.c \
	game/rs_marked_tiles.c game/task_marked_tiles_io.c game/rs_instance_grid.c game/rs_shown_tiles.c \
	game/rs_client_trigger.c \
	plugin/torirs_plugin_host.c \
	$(PORCELAIN_SRCS) \
	plugin/torirs_plugin_registry.c \
	plugin/torirs_plugin_lua.c plugin/task_plugin_io.c \
	plugin/torirs_plugin_drive.c plugin/torirs_plugin_drive_state.c \
	plugin/torirs_plugin_drive_chat.c plugin/torirs_plugin_drive_read.c \
	plugin/torirs_plugin_drive_pointer.c plugin/torirs_plugin_drive_ui.c \
	plugin/torirs_plugin_drive_ticklog.c plugin/torirs_plugin_drive_los.c \
	plugin/torirs_plugin_drive_record.c \
	plugin/plugins/client_settings.c \
	plugin/plugins/feature_flags.c \
	plugin/plugins/tileind.c plugin/plugins/widget_demo.c \
	plugin/plugins/item_stats.c \
	plugin/plugins/plugin_draw.c \
	plugin/plugins/xp_tracker.c \
	plugin/plugins/loot_tracker.c \
	plugin/plugins/nxt_highlight.c \
	plugin/plugins/nxt_bird_nest.c plugin/plugins/nxt_cannon_ammo.c \
	plugin/plugins/nxt_cox_helper.c plugin/plugins/nxt_cox_helper_paint.c \
	plugin/plugins/nxt_cox_layout.c \
	painters/painters.c \
	painters/painters_cull_project.c \
	painters/scene_occluders.c \
	perf/memcpy_profile.c
ifeq ($(MEMTRACE),1)
SRCS += platform/torirs_memtrace.c
endif
ifeq ($(MEMPROF),1)
SRCS += platform/torirs_memprof_win32.c
endif

# Defined up here, above both the EMBED_SERVER block and the $(TARGET) rule.
# $(TARGET): $(OBJS) expands its prerequisites when the makefile is *read*,
# while its recipe expands them when it *runs* â so a definition placed after
# that rule links objects it never listed as prerequisites, and the build fails
# with "no such file or directory: build/ssvm.o" for things it never compiled.
SS_SRCS = serverscript/ss_meta.c serverscript/ssvm_script.c \
	serverscript/ssvm_provider.c serverscript/ssvm_strpool.c serverscript/ssvm.c \
	serverscript/ssvm_debug.c $(RSPROT_BUF_SRC)

# The wire layer (torirsserver/wire/, see torirs_server_wire.h): the
# revision-independent core every OSRS revision shares, then each revision's
# adapter -- its prot map, writer set and inbound translator. Inbound packets
# are decoded with rsprot's per-revision codecs; PLAYER_INFO is written by
# rsprot's streams/player_info_write*.c, in the codec unity.
TORIRSSERVER_WIRE_SRCS = torirsserver/torirs_server_wire.c \
	torirsserver/wire/core/wire_in.c \
	torirsserver/wire/core/wire_if_inbound.c \
	torirsserver/wire/core/wire_runclientscript.c \
	torirsserver/wire/osrs230/osrs230_wire.c \
	torirsserver/wire/osrs239/osrs239_wire.c \
	torirsserver/wire/osrs239/osrs239_inbound.c \
	torirsserver/wire/osrs239/osrs239_interface_setters.c \
	torirsserver/wire/osrs239/osrs239_varp.c \
	torirsserver/wire/osrs241/osrs241_wire.c \
	torirsserver/wire/osrs242/osrs242_wire.c \
	torirsserver/wire/osrs243/osrs243_wire.c \
	torirsserver/wire/osrs243/osrs243_loc_npc_obj_seq_varp_varbit_wire.c \
	torirsserver/wire/osrs1/osrs1_wire.c

TORIRSSERVER_CORE_SRCS = torirsserver/torirs_server_world.c \
	$(TORIMEM_SRCS) \
	torirsserver/torirs_server_world_selftest.c \
	torirsserver/torirs_server_cox_sim.c \
	torirsserver/torirs_server_botrun.c \
	torirsserver/torirs_server_savemigrate.c \
	torirsserver/torirs_server_encode.c torirsserver/torirs_server_mapkeys.c js5/server/js5_server_cache.c \
	torirsserver/torirs_server_interface_state.c \
	torirsserver/torirs_server_poh.c \
	net/proto/proto_info.c \
	$(TORIRSSERVER_WIRE_SRCS) \
	torirsserver/torirs_server_objinfo.c \
	torirsserver/torirs_server_split.c \
	torirsserver/torirs_server_runenergy.c \
	torirsserver/torirs_server_healthbarinfo.c \
	torirsserver/torirs_server_npcinfo.c torirsserver/torirs_server_combat.c torirsserver/torirs_server_seqinfo.c \
	torirsserver/torirs_server_ticklog.c torirsserver/torirs_server_los_query.c \
	torirsserver/torirs_server_hpbar.c \
	torirsserver/torirs_server_helper.c \
	torirsserver/torirs_server_scripts.c torirsserver/torirs_server_ws.c torirsserver/torirs_server_content.c \
	torirsserver/torirs_spawn_text.c torirsserver/torirs_mapspawns.c \
	torirsserver/torirs_server_debug.c torirsserver/torirs_server_debug_halt.c \
	torirsserver/torirs_server_debug_json.c \
	torirsserver/torirs_server_servercodec.c torirsserver/torirs_server_servpack.c torirsserver/torirs_server_packcheck.c \
	torirsserver/torirs_pack_lock.c torirsserver/torirs_pack_inputs.c \
	torirsserver/torirs_server_servcache.c torirsserver/torirs_server_servcache_scripts.c torirsserver/torirs_server_servcache_reload.c \
	torirsserver/torirs_server_servcache_delta.c \
	$(DEVSTORE_CODEC_SRCS) devstore/devstore_read.c $(DEVSTORE_SCRIPTS_SRCS) \
	torirsserver/torirs_server_revconfig.c \
	torirspack/torirspack_format.c \
	torirsserver/torirs_server_db.c \
	torirsserver/torirs_server_paramtable.c \
	torirsserver/torirs_server_locinfo.c torirsserver/torirs_server_structinfo.c \
	torirsserver/torirs_server_dbinfo.c \
	torirsserver/torirs_server_ops_db.c \
	torirsserver/torirs_server_ops_param.c \
	torirsserver/torirs_server_ops_loc.c \
	torirsserver/torirs_server_ops_npc.c \
	torirsserver/torirs_server_ops_obj.c \
	torirsserver/torirs_server_ops_inv.c \
	torirsserver/torirs_server_ops_player.c \
	torirsserver/torirs_server_ops_poh.c \
	torirsserver/torirs_server_bank.c torirsserver/torirs_server_bank_tables.c torirsserver/torirs_server_container.c torirsserver/torirs_server_equipment.c \
	torirsserver/torirs_server_shop.c \
	torirsserver/torirs_server_friends.c torirsserver/torirs_server_friendchat.c \
	torirsserver/torirs_server_ge.c \
	torirsserver/torirs_server_ids.c \
	torirsserver/torirs_server_boot.c torirsserver/torirs_server_save.c torirsserver/torirs_server_savefile.c torirsserver/torirs_server_hiscoreslog.c torirsserver/torirs_server_recording.c torirsserver/torirs_server_report.c torirsserver/torirs_server_reportfile.c torirsserver/torirs_server_transport.c torirsserver/torirs_server_session.c \
	torirsserver/torirs_server_embed.c torirsserver/torirs_server_claim.c torirsserver/torirs_server_auth.c torirsserver/torirs_server_oauth.c net/flat_json.c content/content_register.c content/content_fields.c $(INI_SRC) \
	torirsserver/torirs_server_scene.c torirsserver/torirs_server_loc_ops.c torirsserver/torirs_server_mapinstance.c torirsserver/torirs_server_vessel.c \
	world/wev.c \
	torirsserver/torirs_server_zone.c torirsserver/torirs_server_zone_index.c torirsserver/torirs_server_worldmap.c torirsserver/torirs_server_varbit.c \
	world/map/collision_map.c world/map/action_plan.c features/features.c \
	platform/net_transport_ws_frame.c platform/net_transport_ws_handshake.c \
	$(filter-out $(RSPROT_BUF_SRC),$(SS_SRCS))

# EMBED_SERVER=1: link the rev-230 server into the client, so a manifest saying
# `[net:boot] transport=embed` runs the whole game in one process with no socket.
#
# Opt-in rather than default, and the reason is scope: it puts the server's tick,
# its script VM and its content loaders inside the *client* binary, and makes the
# client's build depend on a content tree it otherwise never reads. That is the
# wrong default for a client and the right one for anyone who wants one process.
#
# Without it, selecting the embed transport fails loudly rather than silently
# falling back to TCP â see platform/net_transport_embed.c.
ifeq ($(EMBED_SERVER),1)
CFLAGS += -DTORIRS_EMBED_SERVER=1
# These units are already in the client SRCS or have dedicated object rules
# below.  Adding them again generates duplicate recipes for the same flat
# OBJ_DIR basename (and, depending on rule order, can select the wrong recipe).
EMBED_SERVER_DUP_SRCS = features/features.c $(TORIMEM_SRCS) \
	net/proto/proto_info.c net/flat_json.c \
	world/wev.c \
	platform/net_transport_ws_frame.c \
	platform/net_transport_ws_handshake.c \
	world/map/collision_map.c \
	world/map/action_plan.c \
	$(INI_SRC)
SRCS += $(filter-out $(EMBED_SERVER_DUP_SRCS),$(TORIRSSERVER_CORE_SRCS))
endif
# Fragment client sources (src/maped/*.mk) link into every client build, not
# only the embedded-server one: editor_doc.c needs editor_cfg.c either way.
SRCS += $(MAPED_CLIENT_SRCS)
include $(SRC_DIR)/ui/chrome_link.mk
INI_SRC = $(REPO_ROOT)/3rd/ini/ini.c
RSCACHE_UNITY_SRC = $(RSCACHE_DIR)/rscache_unity.c
RSPROT_UNITY_SRC = $(RSPROT_DIR)/rsprot_unity.c
RSPROT_PACKETS_UNITY_SRC = $(RSPROT_DIR)/rsprot_packets_unity.c
TORIDRAW_UNITY_SRC = $(TORIDRAW_DIR)/toridraw_unity.c
TRSPK_UNITY_SRC = $(TRSPK_DIR)/trspk_unity.c

# --- Hand-written texture span kernel ------------------------------------
# The perspective texture span's per-block setup -- one reciprocal and two
# quotients per eight pixels -- measured LARGER than the SSE2 gather it feeds,
# and it is a serial float chain the compiler schedules in the same iteration as
# the fill. tex_span_asm.h carries the full argument; the short version is that
# the divide is software-pipelined three blocks ahead, which GCC will not do
# across a loop with four data-dependent branches in it.
#
# Only the two x86 Windows lanes have one, because those are the two whose ABI
# and ISA floor this tree pins exactly (win32 is i686/pentium4, win64 is the MS
# x64 ABI). Every other lane keeps the C, which stays the reference in all of
# them -- toridraw_texspan_asm_test.c is what says the two agree.
#
# A probe build opts out. The census and ablation counters live in the C and the
# asm does not carry them, so a measurement build that quietly ran the asm would
# report a texture span that draws no spans.
TEXSPAN_ASM_SRC :=
ifeq ($(findstring TORIDRAW_SPAN_CENSUS,$(TORIDRAW_PROBE_CFLAGS))$(findstring TORIDRAW_ABLATE,$(TORIDRAW_PROBE_CFLAGS))$(findstring TORIDRAW_SPAN_TRACE,$(TORIDRAW_PROBE_CFLAGS)),)
ifeq ($(PLATFORM),win64)
TEXSPAN_ASM_SRC := $(TORIDRAW_DIR)/impl/raster/asm/span.tex.x64.S
endif
ifeq ($(PLATFORM),win32)
TEXSPAN_ASM_SRC := $(TORIDRAW_DIR)/impl/raster/asm/span.tex.i686.S
endif
endif

ifneq ($(TEXSPAN_ASM_SRC),)
TEXSPAN_ASM_OBJ  := $(OBJ_DIR)/tex_span_asm.o
TORIDRAW_CFLAGS  += -DTORIDRAW_TEXSPAN_ASM=1
endif

# --- Hand-written gouraud triangle kernel ---------------------------------
# The WHOLE opaque gouraud triangle -- vertex sort, prologue, both trapezoid
# walks and the span fill -- not a leaf. gouraud_tri_i686.S carries the full
# argument; the short version is that i686 has four callee-saved registers and
# the row body needs more live values than that, so the C spills its
# accumulators on every row and no tuning inside a helper can undo an allocation
# decision made outside it.
#
# i686 only. There is no win64 twin: the x64 ABI has more callee-saved registers
# than the row body has live values, which is the whole reason this kernel
# exists, so it would be work with nothing to win.
#
# Opts out of a probe build for the same reason the texture span does: the
# census and ablation counters live in the C, and a measurement build quietly
# running the asm would report a gouraud triangle that draws nothing. Note the
# gate reads the SAME three probe macros; TORIDRAW_FACE_CENSUS is deliberately
# absent from both, because it counts at the dispatch site, above either kernel.
GOURAUD_TRI_ASM_SRC :=
ifeq ($(findstring TORIDRAW_SPAN_CENSUS,$(TORIDRAW_PROBE_CFLAGS))$(findstring TORIDRAW_ABLATE,$(TORIDRAW_PROBE_CFLAGS))$(findstring TORIDRAW_SPAN_TRACE,$(TORIDRAW_PROBE_CFLAGS)),)
ifeq ($(PLATFORM),win32)
GOURAUD_TRI_ASM_SRC := $(TORIDRAW_DIR)/impl/raster/asm/tri.gouraudhsllightness.i686.S
endif
endif

ifneq ($(GOURAUD_TRI_ASM_SRC),)
GOURAUD_TRI_ASM_OBJ := $(OBJ_DIR)/gouraud_tri_asm.o
TORIDRAW_CFLAGS     += -DTORIDRAW_GOURAUD_TRI_ASM=1
endif

# --- Hand-written flat triangle kernels -----------------------------------
# The whole flat triangle, opaque and alpha, batched and single. A flat face is
# a gouraud face with three equal vertex colours and the gouraud kernel draws
# it identically -- measured over 200,000 triangles and 246 million pixels --
# but it does so carrying a colour gradient that is zero, an accumulator that
# never moves, and a palette lookup every four pixels instead of one for the
# triangle. Once the colour is constant the span becomes a store loop, which is
# the one shape on this target where a wide aligned SSE2 store is the right
# answer rather than the wrong one.
#
# i686 only, and withdrawn from a probe build, for the same two reasons as the
# gouraud kernel: no win64 twin is worth writing, and the census and ablation
# counters live in the C.
FLAT_TRI_ASM_SRC :=
ifeq ($(findstring TORIDRAW_SPAN_CENSUS,$(TORIDRAW_PROBE_CFLAGS))$(findstring TORIDRAW_ABLATE,$(TORIDRAW_PROBE_CFLAGS))$(findstring TORIDRAW_SPAN_TRACE,$(TORIDRAW_PROBE_CFLAGS)),)
ifeq ($(PLATFORM),win32)
FLAT_TRI_ASM_SRC := $(TORIDRAW_DIR)/impl/raster/asm/tri.flat.i686.S
endif
endif

ifneq ($(FLAT_TRI_ASM_SRC),)
FLAT_TRI_ASM_OBJ := $(OBJ_DIR)/flat_tri_asm.o
TORIDRAW_CFLAGS  += -DTORIDRAW_FLAT_TRI_ASM=1
endif

# --- Hand-written perspective-textured triangle kernel ---------------------
# The WHOLE opaque textured triangle, in the same sense as the gouraud one
# above: sort, plane build, edge divides, both trapezoid walks, and the span
# fill expanded inline. It absorbs the standalone texture span -- which was its
# only production caller -- so the nine of fifteen span arguments that are
# triangle-invariant stop being pushed, and the twelve stride stores and the
# texture-width branch stop being redone, once per scanline. tex_tri_asm.h
# carries the census numbers that say this variant is the one worth absorbing.
#
# tex_span_i686.S stays in the link when this is on. It becomes a couple of KB
# of dead code, which is cheaper than a conditional that has to stay right.
#
# i686 only, and withdrawn from a probe build, for the same two reasons as the
# gouraud kernel: no win64 twin is worth writing, and the census and ablation
# counters live in the C.
TEXTRI_ASM_SRC :=
ifeq ($(findstring TORIDRAW_SPAN_CENSUS,$(TORIDRAW_PROBE_CFLAGS))$(findstring TORIDRAW_ABLATE,$(TORIDRAW_PROBE_CFLAGS))$(findstring TORIDRAW_SPAN_TRACE,$(TORIDRAW_PROBE_CFLAGS)),)
ifeq ($(PLATFORM),win32)
TEXTRI_ASM_SRC := $(TORIDRAW_DIR)/impl/raster/asm/tri.tex.i686.S
endif
endif

ifneq ($(TEXTRI_ASM_SRC),)
TEXTRI_ASM_OBJ := $(OBJ_DIR)/tex_tri_asm.o
TORIDRAW_CFLAGS += -DTORIDRAW_TEXTRI_ASM=1
endif

# --- NEON presorted-run kernels (Advanced SIMD) -----------------------------
# The eight standard-definition presorted-run doors -- flat opaque/alpha,
# gouraud opaque/alpha, textured opaque/trans x flat/shaded -- as NEON twins
# of the i686 SSE2 kernels above. Same shape as the i686 lanes: the C per-face
# kernels stay compiled and stay the reference (toridraw_presorted_neon_test.c
# holds the doors to them), the batched walk takes the asm. Withdrawn from a
# probe build for the same reason as the i686 kernels: the census and
# ablation counters live in the C. TORIDRAW_NO_SIMD withdraws it with the rest
# of the SIMD lanes.
#
# THESE DOORS ARE WHAT TURNS THE WHOLE-MODEL PIPELINE ON. toridraw_raster_batch.h
# defines TORIDRAW_RASTER_BATCH if and only if the flat AND gouraud presorted-run
# doors both exist, and toridraw_raster_batch_armed() then defaults to armed. So
# this block is not "an optional asm speedup": without it the renderer walks a
# model face by face through the C kernels, and with it a model's faces are depth
# sorted and handed to one call per material class. Selecting no kernel here
# silently selects the per-face pipeline.
#
# TWO ENCODINGS, ONE FAMILY, CHOSEN BY THE TARGET. A32 and A64 Advanced SIMD are
# different instruction sets rather than two spellings of one, so each door has
# two source files -- tri.*.presorted.aarch64.S and .aarch32.S -- and the lane picks by
# the architecture being BUILT FOR. The old gate asked `uname -m`, which is the
# build host: correct by accident on a native macOS arm64 build and wrong for
# every cross-compile, which is why the Android arm64 APK was shipping the
# per-face C pipeline on a part that has had these kernels all along.
NEON_TRI_ASM_OBJS :=
NEON_TRI_ASM_ISA :=
ifeq ($(findstring TORIDRAW_SPAN_CENSUS,$(TORIDRAW_PROBE_CFLAGS))$(findstring TORIDRAW_ABLATE,$(TORIDRAW_PROBE_CFLAGS))$(findstring TORIDRAW_SPAN_TRACE,$(TORIDRAW_PROBE_CFLAGS)),)
ifneq ($(TORIDRAW_NO_SIMD),1)
  ifeq ($(PLATFORM),macos)
    ifeq ($(shell uname -m),arm64)
      NEON_TRI_ASM_ISA := aarch64
    endif
  endif
  ifeq ($(PLATFORM),android)
    ifeq ($(ANDROID_ABI),arm64-v8a)
      NEON_TRI_ASM_ISA := aarch64
    endif
    ifeq ($(ANDROID_ABI),armeabi-v7a)
      NEON_TRI_ASM_ISA := aarch32
    endif
  endif
endif
endif

#
# ALL THREE, or the build stops (the check below the list). Both encodings have
# all three. While aarch32 did not, each kernel was taken only if its file
# existed; that same leniency later let a rename drop every NEON kernel without
# a word. An encoding that is ported one kernel at a time needs its own list.
ifneq ($(NEON_TRI_ASM_ISA),)
NEON_TRI_ASM_DIR := $(TORIDRAW_DIR)/impl/raster/asm
NEON_TRI_ASM_OBJS :=
NEON_TRI_ASM_CFLAGS :=
ifneq ($(wildcard $(NEON_TRI_ASM_DIR)/tri.flat.presorted.$(NEON_TRI_ASM_ISA).S),)
NEON_TRI_ASM_OBJS  += $(OBJ_DIR)/flat_tri_neon.o
NEON_TRI_ASM_CFLAGS += -DTORIDRAW_FLAT_TRI_NEON_ASM=1
endif
ifneq ($(wildcard $(NEON_TRI_ASM_DIR)/tri.gouraudhsllightness.presorted.$(NEON_TRI_ASM_ISA).S),)
NEON_TRI_ASM_OBJS  += $(OBJ_DIR)/gouraud_tri_neon.o
NEON_TRI_ASM_CFLAGS += -DTORIDRAW_GOURAUD_TRI_NEON_ASM=1
endif
ifneq ($(wildcard $(NEON_TRI_ASM_DIR)/tri.tex.presorted.$(NEON_TRI_ASM_ISA).S),)
NEON_TRI_ASM_OBJS  += $(OBJ_DIR)/tex_tri_neon.o
NEON_TRI_ASM_CFLAGS += -DTORIDRAW_TEXTRI_NEON_ASM=1
endif
# All three, or stop. A renamed file used to pass for a lane with no kernel: the
# build went on without it, and test-presorted-neon said "nothing to score".
ifneq ($(words $(NEON_TRI_ASM_OBJS)),3)
$(error $(NEON_TRI_ASM_ISA): expected tri.{flat,gouraudhsllightness,tex}.presorted.$(NEON_TRI_ASM_ISA).S in $(NEON_TRI_ASM_DIR), found $(words $(NEON_TRI_ASM_OBJS)))
endif
TORIDRAW_CFLAGS += $(NEON_TRI_ASM_CFLAGS)
endif

# The shared edge-slope ladder, one per encoding. Named here so the three rules
# below depend on the one their own ISA actually includes.
NEON_TRI_EDGE_INC := $(TORIDRAW_DIR)/graphics/raster/edge_slopes_$(NEON_TRI_ASM_ISA).inc

# The framebuffer clear. Unlike the three kernels above this one is not
# withdrawn under the probe builds -- it has no census counters to invalidate,
# and withdrawing it would make the probe build clear its screen differently
# from the build being shipped.
FB_CLEAR_ASM_SRC :=
ifeq ($(PLATFORM),win32)
FB_CLEAR_ASM_SRC := $(TORIDRAW_DIR)/graphics/fb_clear_i686.S
endif

ifneq ($(FB_CLEAR_ASM_SRC),)
FB_CLEAR_ASM_OBJ := $(OBJ_DIR)/fb_clear_asm.o
TORIDRAW_CFLAGS += -DTORIDRAW_FB_CLEAR_ASM=1
CFLAGS += -DTORIDRAW_FB_CLEAR_ASM=1
endif

# The in-frame A/B harness. Its own object, not a unity include: it needs
# windows.h for QueryPerformanceCounter.
FRAME_AB_OBJ := $(OBJ_DIR)/toridraw_frame_ab.o

# The EIP sampler. Same reasoning as the A/B object: it needs windows.h for
# SuspendThread/GetThreadContext, which does not belong in the middle of the
# unity translation unit.
EIP_SAMPLE_OBJ := $(OBJ_DIR)/toridraw_eip_sample.o

# Everything that links the toridraw unity object links its asm halves with it:
# the Apple arm64 projection kernel and the x86 Windows texture span, each empty
# on the lanes that do not have one. Naming the set once is what keeps a target
# from silently reaching the C through a unity object compiled to call the asm.
# The halves that are not the unity object: the hand-written asm doors this
# lane built, plus the two C files kept out of the unity. Named on their own so
# a target that builds its own unity object (test-toridraw-mini does, to keep
# --wrap working) links the same sidecars without repeating the list.
TORIDRAW_UNITY_SIDECAR_OBJS = $(TORIDRAW_PROJECTION_ASM_OBJ) $(TEXSPAN_ASM_OBJ) $(GOURAUD_TRI_ASM_OBJ) $(TEXTRI_ASM_OBJ) $(FLAT_TRI_ASM_OBJ) $(FB_CLEAR_ASM_OBJ) $(NEON_TRI_ASM_OBJS) $(FRAME_AB_OBJ) $(EIP_SAMPLE_OBJ)
TORIDRAW_UNITY_LINK_OBJS = $(OBJ_DIR)/toridraw_unity.o $(TORIDRAW_UNITY_SIDECAR_OBJS)
# World builder pipeline objects (compiled as standalone objects; world_builder.c is a single
# translation unit that #includes its .u.c units). Built via the `world-builder` target.
# Defined before OBJS: the $(MAPED_TEST_CLIENT) rule below expands OBJS in
# its prerequisite list when it is read, and WB_OBJS undefined there left the
# world builder's objects out, so a fresh tree's panel-test link failed.
WB_DIR = engine/world_builder
WB_OBJS = $(OBJ_DIR)/world_builder.o $(OBJ_DIR)/world_paint.o $(OBJ_DIR)/world_asset_source_provider.o \
	$(OBJ_DIR)/blendmap.o $(OBJ_DIR)/overlaymap.o $(OBJ_DIR)/lightmap.o \
	$(OBJ_DIR)/shademap.o $(OBJ_DIR)/sharelight_map.o $(OBJ_DIR)/terrain_shapemap.o \
	$(OBJ_DIR)/contour_ground.o $(OBJ_DIR)/decor_buildmap.o $(OBJ_DIR)/occluder_buildmap.o \
	$(OBJ_DIR)/world_decode_tile.o \
	$(OBJ_DIR)/heightmap.o $(OBJ_DIR)/collision_map.o $(OBJ_DIR)/action_plan.o $(OBJ_DIR)/map_minimap.o \
	$(OBJ_DIR)/world_ask.o $(OBJ_DIR)/world_patch.o $(OBJ_DIR)/rebuild_frame_stats.o \
	$(OBJ_DIR)/world_load_state.o \
	$(OBJ_DIR)/toridraw_model_from_torirs.o

# Objects derived from SRCS (one .o per source, flat in OBJ_DIR) plus the
# out-of-tree/unity extras that have their own rules below. The world_builder
# pipeline ($(WB_OBJS), incl. map_minimap.o â the Minimap world.h is written
# against) links into the app; $(sort) dedupes objects shared with WB_OBJS.
# Which GPU-binding objects to link is the platform's call, not this file's --
# platform.mk names them (PLATFORM_GPU_OBJ_NAMES) and OBJ_DIR is prefixed here
# because it does not exist yet when that file is read. The previous "native or
# else" test silently gave win32, which has no GPU path at all, the WebGL one.
GPU_OBJS = $(addprefix $(OBJ_DIR)/,$(PLATFORM_GPU_OBJ_NAMES))
OBJC_OBJS = $(addprefix $(OBJ_DIR)/,$(notdir $(PLATFORM_OBJC_SRCS:.m=.o)))
OBJS = $(sort $(addprefix $(OBJ_DIR)/,$(notdir $(SRCS:.c=.o))) $(OBJC_OBJS) \
	$(OBJ_DIR)/ini.o $(OBJ_DIR)/heightmap.o $(OBJ_DIR)/collision_map.o \
	$(OBJ_DIR)/hmap.o \
	$(OBJ_DIR)/rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) \
	$(OBJ_DIR)/rsprot_unity.o $(OBJ_DIR)/rsprot_buf.o $(OBJ_DIR)/rsprot_packets_unity.o \
	$(OBJ_DIR)/pkt_exec.o $(OBJ_DIR)/pkt_codec_storage.o \
	$(OBJ_DIR)/trspk_unity.o $(GPU_OBJS) \
	$(OBJ_DIR)/toridraw_model_sprite.o \
	$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
	$(OBJ_DIR)/tommath.o $(OBJ_DIR)/lua_unity.o \
	$(OBJ_DIR)/stb_image_impl.o $(HELPER_PROFILE_OBJ) \
	$(WB_OBJS))

# The objects main() and its modules compile to; every test link drops them.
MAIN_OBJS = $(addprefix $(OBJ_DIR)/,$(notdir $(MAIN_SRCS:.c=.o)))
OBJS_NO_MAIN = $(filter-out $(MAIN_OBJS),$(OBJS))

# The map editor's panel tests (src/maped/*.mk) link the client's objects minus
# main.o. Each used to name all ~830 of them on its own gcc line, so each link
# was a whole-program LTO of the client: ~130 CPU-seconds and 9 s of wall per
# test in WSL, for twenty tests. Instead the objects are LTO-linked ONCE into
# one relocatable object (gcc -r, nolto-rel), optimised as before, and a test
# links that with its own sources compiled without LTO (-fno-lto comes after
# LDFLAGS' -flto): 3 s. The object list goes through a response file: it is
# longer than a Windows command line with a long objdir name (Error 87).
#
# On Windows MinGW's ld cannot finish that relocatable link: objects that
# define a TORIRS_SHARED_GLOBAL (a COMDAT) fail it with "defined in discarded
# section .gnu.linkonce.t.g_tori_telem_mask ... (symbol from plugin)" -- in
# its last step, after LTRANS has compiled every partition. So there the
# partitions are kept (-save-temps) and joined by a plain `-r` link of their
# objects plus the few objects that were never LTO (the ones the plugin's
# resolution file does not name), which is what the failing step would have
# made. Before, every test link there was a whole-program LTO of the client:
# ~220 s each for twenty tests in a Windows table run (test-editor-panels
# 253 s); with this object, 16 s.
MAPED_TEST_CLIENT_OBJS = $(filter-out $(OBJ_DIR)/main.o,$(OBJS))
MAPED_TEST_CLIENT = $(OBJ_DIR)/maped_test_client.o
MAPED_TEST_CLIENT_LINK = $(MAPED_TEST_CLIENT) $(LDFLAGS) -fno-lto
$(MAPED_TEST_CLIENT): $(MAPED_TEST_CLIENT_OBJS)
	$(call maped_prelink,$(MAPED_TEST_CLIENT_OBJS),$(OBJ_DIR)/tmp/maped_test_client_lt,$@)

# $(call maped_prelink,<LTO objects>,<scratch folder>,<output .o>): the
# objects LTO-linked once into one relocatable object, as above. A canned
# recipe: the client's panel tests and the server core's tests use it. The
# scratch folder holds only what the link writes there; it is emptied after.
ifeq ($(OS),Windows_NT)
define maped_prelink
$(shell mkdir -p $(2))$(file >$(2)/objs.rsp,$(abspath $(1)))
rm -f $(2)/lt.o.*
-cd $(2) && $(CC) $(CFLAGS) -r -flinker-output=nolto-rel -save-temps -o lt.o @objs.rsp > lt.log 2>&1
cd $(2) && ls lt.o.ltrans*.ltrans.o > ltrans.rsp && test "$$(wc -l < ltrans.rsp)" -eq "$$(( $$(wc -l < lt.o.ltrans.out) / 2 ))" || { tail -n 20 lt.log; echo "$(notdir $(3)): LTRANS did not compile every partition"; exit 1; }
cd $(2) && sed -n 's/^\([^ ]*\.o\) [0-9]*$$/\1/p' lt.o.res > claimed.txt && test "$$(wc -l < claimed.txt)" -gt 0 && { tr ' ' '\n' < objs.rsp | grep . | grep -v -x -F -f claimed.txt > plain.rsp || true; }
cd $(2) && $(CC) -r -nostdlib -fno-lto -o $(abspath $(3)).tmp @ltrans.rsp @plain.rsp
mv -f $(3).tmp $(3)
cd $(2) && rm -f lt.o.* lt.log objs.rsp ltrans.rsp claimed.txt plain.rsp
endef
else ifeq ($(PLATFORM),macos)
# Apple's ld, not gcc's: `-r` over LTO objects compiles them and writes a plain
# object, with no flag to say so (clang refuses gcc's -flinker-output). And the
# objects are named on the line, which holds them here: macOS' make, 3.81, has
# no $(file) and would write no response file, without a word.
define maped_prelink
$(CC) $(CFLAGS) -r -o $(3).tmp $(1) && mv -f $(3).tmp $(3)
endef
else
define maped_prelink
$(file >$(3).rsp,$(1))
$(CC) $(CFLAGS) -r -flinker-output=nolto-rel -o $(3).tmp @$(3).rsp && mv -f $(3).tmp $(3)
endef
endif

# Make does not otherwise notice compiler/linker flag changes: an object built
# with old lane flags could be silently relinked after its ABI contract
# changed. Keep each Windows lane's effective flags in a timestamped
# prerequisite and update it only when their contents actually change.
# A stamp's recipe runs in every sub-make that asks for $(OBJS) -- several
# at once under -j (test-editor's members each run `$(MAKE) $(OBJS)`) -- so
# each writes a temp file named for its own shell and renames it in the same
# line: a shared `$@.tmp` was moved away by one while another cmp'd or mv'd it.
ifneq ($(filter $(PLATFORM),win32 win64),)
WINDOWS_FLAGS_STAMP := $(OBJ_DIR)/.effective_flags
.PHONY: FORCE_WINDOWS_FLAGS
FORCE_WINDOWS_FLAGS:

$(WINDOWS_FLAGS_STAMP): FORCE_WINDOWS_FLAGS | $(OBJ_DIR)
	@tmp='$@.tmp.'$$$$; \
	{ printf '%s\n' '$(CC)'; printf '%s\n' '$(CFLAGS)'; printf '%s\n' '$(LDFLAGS)'; } > "$$tmp" && \
	if cmp -s "$$tmp" '$@'; then rm -f "$$tmp"; else mv -f "$$tmp" '$@'; fi

$(OBJS): $(WINDOWS_FLAGS_STAMP)
endif

# The other lanes have no such stamp, so give the LTO mode one of its own: an
# objdir built under full LTO and relinked with -flto=thin links, but every
# old full-LTO module still goes through the single-threaded merge, and the
# link stays as slow as before until each object happens to be rebuilt.
ifeq ($(filter $(PLATFORM),win32 win64),)
ifeq ($(OPT),1)
LTO_MODE_STAMP := $(OBJ_DIR)/.lto_mode
.PHONY: FORCE_LTO_MODE
FORCE_LTO_MODE:

$(LTO_MODE_STAMP): FORCE_LTO_MODE | $(OBJ_DIR)
	@tmp='$@.tmp.'$$$$; \
	printf '%s\n' '$(OPT_RELEASE_CFLAGS)' > "$$tmp" && \
	if cmp -s "$$tmp" '$@'; then rm -f "$$tmp"; else mv -f "$$tmp" '$@'; fi

$(OBJS): $(LTO_MODE_STAMP)
endif
endif

.PHONY: test-toridraw-mini test-toridraw-mini-16bpp test-toridraw-rscache test-toridraw-small toridraw-tables-gen test-toridraw-tables-precomputed toridraw-model-to-ppm
.PHONY: test-hmap test-projection-kernel test-projected-bound test-font-markup test-seal-rig torirsserver-cache-check torirsserver-bank test-torirsserver-bank torirsserver-alt test-torirsserver-alt torirsserver-dev test-torirsserver-dev test-cache-trim all release web web-debug winxp winxp-debug win64 win64-debug clean-lane io-server servers test-io-wire test-ondemand-wire test-js5 test-js5-server js5-server mock-js5 clean run ToriRSServer test-sound test-ToriRSServer test-torirsserver-poh test-poh-servants check-crystal-set-contract check-godwars-contract check-quest-combat-contract check-quest-contract-sweeps check-npc-script-player-suspend check-chatnpc-without-npc check-quest-journal-banner check-charter-contract check-selftest-registration check-tob-pillar-contract test-construction-catalog bench-uitree test-blit-scaled test-blit-opaque test-varp test-npctype-multi test-varc test-loot-store test-inv test-world test-uitree test-uitree-builder test-uitree-builder-dat1 test-revconfig test-bootmanifest test-light-model test-animation-object-step test-scene-profiles test-mdns test-ws-frame test-world-builder test-cs1vm test-cs1 test-cmdbus test-net-login test-net-loopback test-net-exec test-ui-slots test-drive-event-ring test-walkmerge test-entity-decode check-no-drain check-pt-switch check-rscache-isolation check-revconfig-roles test-quests test-quest-conformance check-quest-verbs test-task-order test-task-join test-task-spawn test-task-deferred test-task-budget test-cs2-frame-settle test-db test-cs2-math test-cs2-long test-cs2-string test-cs2-component-param test-cs2-text-align test-cs2-triggerop test-cs2-highlight test-cs2-options test-cs2-dialect world-builder test-ss-meta test-ss-corpus test-ss-roundtrip test-ss-vm test-ss-verify test-ss-provider test-ssc sscompile torirsserver-scripts torirsserver-servpack torirsserver-cache torirsserver-pack test-social test-ground-items test-cs2-transmit-pump test-minimenu-world test-design-panel test-mouseover-entry test-logout-wait test-entity-info-shrink test-minimap-dots test-painters-occluders test-pick-level test-painters-ground-decor test-summoning-phase1 test-summoning-phase3 test-summoning-phase4 test-summoning-phase4c
.PHONY: test-server-clean test-painters-terrain-levels test-wire-if-inbound test-wire-runclientscript test-osrs239-interface-setters test-osrs239-varp test-torirsserver-interface-state rsprot test-rsprot test-pktexec test-pktpackets test-pktsweep test-net-out-resume test-midi-packets test-cs2-target-verb test-cs2-world-click-responsiveness test-summoning-phase4d test-summoning-phase4e test-summoning-phase4f test-summoning-phase5b test-summoning-scroll-assets test-summoning-pet-guide-assets test-summoning-phase5b-runtime test-summoning-phase6 test-summoning-phase6-cache test-summoning-phase7d test-summoning-phase7f summoning-texture-review test-preview-state
.PHONY: test-summoning-specials test-summoning-source-provenance test-summoning-interact test-summoning-leash test-summoning-instance
.PHONY: check-dks-contract check-boss-contract check-stronghold-contract
.PHONY: bench-trspk-bake test-trspk-color-simd test-trspk-swizzle-simd test-trspk-modelarena-index test-trspk-order-sort test-es3-index-pack
.PHONY: check-gauntlet-contract test-poh-menagerie test-poh-league-hall test-poh-house-styles
.PHONY: check-design-colours check-design-panel
.PHONY: test-wev test-wev-rebuild test-painters-world-entity test-painters-dynamic-pool

# The Windows lanes' `all` is the client alone. torirsmaped and its ctl do
# build with MinGW on both (`make -C src torirsmaped torirsmapedctl` gives
# torirsmaped.exe and torirsmapedctl.exe), and are made when asked
# for by name, as the launcher's torirsmaped service asks. Android ships the
# client alone too: its `all` is the app's libtorirs.so, and the editor
# daemon is no program a phone runs (nor does API 21 have posix_spawn). Nor
# does a browser: the web lane's `all` is the client module (and its worker,
# below); a wasm torirsmaped is never served, and on Windows its link failed
# outright (`wasm-ld: unable to find library -lws2_32`), which failed `make web`.
#
# The web lane's `all` deletes the module when anything of the build fails or
# it is interrupted: a compile that failed used to leave the last module that
# linked, and a browser check served that old client and passed while the web
# build was broken (2026-12-28). The delete is a target of its own so that
# `make -n` only prints it. (Asking `make -q` first and deleting an out-of-date
# module before the build would relink every time: the mode stamps are remade
# on every run, so the answer is always "out of date".)
.PHONY: web-module web-module-drop
ifeq ($(PLATFORM),web)
# A new profile is new code from the same sources.
$(OBJS) $(if $(filter web,$(PLATFORM)),$(WEB_WORKER_TARGET)): $(PGO_PROFILE)
all:
	@trap : INT HUP; $(MAKE) --no-print-directory web-module || { $(MAKE) --no-print-directory web-module-drop; exit 1; }
web-module: $(OBJ_DIR) $(TARGET)
web-module-drop:
	rm -f $(TARGET) $(basename $(TARGET)).wasm $(WEB_WORKER_TARGET) $(basename $(WEB_WORKER_TARGET)).wasm
else ifneq ($(filter win32 win64 android,$(PLATFORM)),)
all: $(OBJ_DIR) $(TARGET)
else
all: $(OBJ_DIR) $(TARGET) torirsmaped torirsmapedctl
endif

# The web lane's worker module (platform/platform_web_worker_main.c,
# platform_worker_web.js): what a Web Worker the page starts runs, beside the
# client's module. It links the worker's loop, the sealed tasks' kinds and what
# they read, and nothing of the App, with a heap of its own: INITIAL 8 MB, growing 4 MB at
# a time (not by a fifth: the memory size is what the worker's budget holds it
# to, and the geometric step left Civitas's 107 MB heap in 125 MB) to at most
# 128 MB (PLATFORM_WORKER_HEAP_MAX, the owner's limit: past it an allocation
# dies and the page loses the worker); Platform_Worker_Budget reports the room a device gives it (a
# quarter of navigator.deviceMemory). The page loads it through
# web/torirs_worker.js.
ifeq ($(PLATFORM),web)
# The pair of modules is versioned together: one stamp, from everything the
# worker module is made of, is compiled into both (a --pre-js setting
# Module.torirsWorkerStamp). The page asks for torirs_worker.js?v=<stamp>, the
# worker for its module with the same query, and a worker whose module says
# another stamp (a page loaded before a deploy starting a worker after it) is
# refused: no worker, everything inline (platform_worker_web.js).
WEB_WORKER_STAMP := $(shell cat $(sort $(wildcard $(SRC_DIR)/task/*.c $(SRC_DIR)/task/*.h $(SRC_DIR)/task/kinds/*.c $(SRC_DIR)/task/kinds/*.h \
	$(SRC_DIR)/task/workers/*.c $(SRC_DIR)/task/workers/*.h $(SRC_DIR)/library/*.c $(SRC_DIR)/library/*.h \
	$(SRC_DIR)/zonelight/*.c $(SRC_DIR)/zonelight/*.h $(SRC_DIR)/modelfacts/*.c $(SRC_DIR)/modelfacts/*.h \
	$(SRC_DIR)/engine/world_builder/*.c $(SRC_DIR)/engine/world_builder/*.h $(SRC_DIR)/world/*.c \
	$(SRC_DIR)/engine/*.c $(SRC_DIR)/engine/*.h $(SRC_DIR)/engine/dat2/*.c $(SRC_DIR)/engine/dat2/*.h \
	$(SRC_DIR)/world/*.h $(SRC_DIR)/world/map/*.c $(SRC_DIR)/world/map/*.h \
	$(SRC_DIR)/painters/*.c $(SRC_DIR)/painters/*.h $(REPO_ROOT)/3rd/toridraw/*.c \
	$(REPO_ROOT)/3rd/toridraw/*.h \
	$(SRC_DIR)/platform/platform_web_worker_io.* $(SRC_DIR)/platform/platform_worker_io.h \
	$(SRC_DIR)/platform/platform_worker_io_exec.c $(SRC_DIR)/platform/platform_map_keys.* \
	$(SRC_DIR)/platform/platform_worker_thread.* $(SRC_DIR)/platform/platform_worker_host.* \
	$(SRC_DIR)/platform/platform_features.* $(SRC_DIR)/platform/platform_worker_share.h \
	$(SRC_DIR)/platform/platform_worker_none.c $(SRC_DIR)/platform/platform_web_worker_main.c \
	$(SRC_DIR)/mem/torirs_mem.c $(SRC_DIR)/mem/torirs_mem.h $(SRC_DIR)/task/task_trigger.c \
	$(SRC_DIR)/engine/png_decode.c $(SRC_DIR)/engine/png_decode.h \
	$(SRC_DIR)/task/asyncio.h $(SRC_DIR)/web/torirs_worker.js $(RSCACHE_DIR)/src/*.c $(RSCACHE_DIR)/src/*.h \
	$(RSCACHE_DIR)/src/datatypes/*.c $(RSCACHE_DIR)/src/datatypes/*.h \
	$(RSCACHE_DIR)/rscache_unity.c $(RSCACHE_DIR)/include/*.h \
	$(RSCACHE_DIR)/src/forms/*/*.c $(RSCACHE_DIR)/src/forms/*/*.h $(RSCACHE_DIR)/src/forms/*/*.inc \
	$(RSCACHE_DIR)/src/porcelain/*.c $(RSCACHE_DIR)/src/porcelain/*.h \
	$(RSCACHE_DIR)/src/revisions/*.c $(RSCACHE_DIR)/src/revisions/*.h \
	$(RSCACHE_DIR)/src/revisions/tables/*.c $(RSCACHE_DIR)/src/revisions/slots/*.h)) | cksum | cut -d' ' -f1)
WEB_WORKER_STAMP_JS = $(OBJ_DIR)/worker_stamp_$(WEB_WORKER_STAMP).js
$(WEB_WORKER_STAMP_JS): | $(OBJ_DIR)
	@echo "Module['torirsWorkerStamp'] = '$(WEB_WORKER_STAMP)';" > $@
$(TARGET): $(WEB_WORKER_STAMP_JS)
LDFLAGS += --pre-js $(WEB_WORKER_STAMP_JS)
WEB_WORKER_TARGET = $(dir $(TARGET))torirs_worker_module.js
WEB_WORKER_SRCS = $(TORIMEM_SRCS) $(TASK_SRCS) engine/png_decode.c \
	$(filter-out library/cache_library_client.c,$(TASK_WORLD_SRCS)) \
	world/world_wire.c painters/painters_wire.c \
	platform/platform_web_worker_io.c platform/platform_worker_io_exec.c platform/platform_map_keys.c \
	platform/platform_worker_thread.c platform/platform_features.c platform/platform_worker_host.c \
	platform/platform_thread_stats.c platform/platform_worker_none.c platform/platform_web_worker_main.c
# platform_worker_none.c: a worker has no worker to give, and with a budget of
# 0 it could never start one.
# The world rebuild's sealed tasks build a scene: the world builder, the World,
# the painter, the scene and model code, the record decoders, as the client
# compiled them (its objects; nothing of the App or a renderer: a kind that
# named one would not link).
WEB_WORKER_WB_OBJS = world_builder.o world_paint.o blendmap.o overlaymap.o lightmap.o shademap.o sharelight_map.o \
	terrain_shapemap.o contour_ground.o decor_buildmap.o occluder_buildmap.o world_decode_tile.o heightmap.o \
	collision_map.o action_plan.o map_minimap.o rebuild_frame_stats.o world_load_state.o \
	toridraw_model_from_torirs.o world.o world_cycle.o entity_pool.o world_entity.o entity_registry.o \
	world_pickset.o entity_pathing.o proj_spawn_latch.o wev_deck.o painters.o scene_occluders.o painters_cull_project.o \
	toridraw_unity.o varp_manager.o torirs_types.o torirs_model_from_rscache.o torirs_location_from_rscache.o \
	torirs_map_from_rscache.o torirs_flotype_from_rscache.o features.o
WEB_WORKER_OBJS = $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
	$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(addprefix $(OBJ_DIR)/,$(WEB_WORKER_WB_OBJS))
# The rest of what the worker reaches -- its library (library/cache_library.h):
# the Assets table, the cache loaders, the load tasks, the dat2 provider, the
# gather -- from the page's own objects, as
# an archive: only what the module reaches is linked (none of the App, the
# network or a renderer: platform/test/worker_io_exec_test.c links the same
# closure).
WEB_WORKER_ARCHIVE = $(OBJ_DIR)/torirs_worker_objs.a
# The object list goes in a response file: on Windows emar is a .bat, and
# cmd.exe cuts a command line at 8191 characters -- mid-name ("llvm-ar:
# <obj>/net_transp: no such file", 2026-12-13) once the list outgrew it.
# $(file ...) is GNU Make 4.0+: the Mac's 3.81 expands it to nothing, writes
# no response file, and `make web` died on "@...torirs_worker_objs.a.rsp: No
# such file or directory" (2026-12-18). There the objects go on the command
# line, as LINK_OBJS_ARG does below; its ARG_MAX is a megabyte.
WEB_WORKER_ARCHIVE_OBJS = $(filter-out $(addprefix $(OBJ_DIR)/,$(notdir $(WEB_WORKER_SRCS:.c=.o))) $(WEB_WORKER_OBJS),$(OBJS_NO_MAIN))
ifeq ($(firstword $(sort 4.0 $(MAKE_VERSION))),4.0)
$(WEB_WORKER_ARCHIVE): $(OBJS_NO_MAIN)
	$(file >$@.rsp,$(WEB_WORKER_ARCHIVE_OBJS))
	rm -f $@ && emar rcs $@ @$@.rsp
else
$(WEB_WORKER_ARCHIVE): $(OBJS_NO_MAIN)
	rm -f $@ && emar rcs $@ $(WEB_WORKER_ARCHIVE_OBJS)
endif
WEB_WORKER_JS_LIBRARY = $(SRC_DIR)/platform/platform_web_worker_io.js
WEB_WORKER_LDFLAGS = -lm -sMODULARIZE=1 -sEXPORT_NAME=TorirsWorkerModule -sENVIRONMENT=worker \
	-sMALLOC=dlmalloc -sINITIAL_MEMORY=8388608 -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=134217728 \
	-sMEMORY_GROWTH_LINEAR_STEP=4194304 \
	-sSTACK_SIZE=1048576 -sEXIT_RUNTIME=0 -sFILESYSTEM=0 -sINVOKE_RUN=0 \
	-sEXPORTED_RUNTIME_METHODS='["HEAPU8"]' \
	-sEXPORTED_FUNCTIONS='["_worker_start","_worker_message","_worker_turn","_worker_take_reply","_worker_wire_total","_worker_cap_peak","_worker_cap_live","_TaskWire_NewUninit","_TaskWire_Free","_malloc","_free"]' \
	--js-library $(WEB_WORKER_JS_LIBRARY) --pre-js $(WEB_WORKER_STAMP_JS)
ifeq ($(OPT),1)
WEB_WORKER_LDFLAGS += -O3 -g0 --emit-symbol-map
else
WEB_WORKER_LDFLAGS += -Og -sASSERTIONS=1
endif
# The sealed tasks' browser test (task/test/task_web_test.c is its page's
# module; web/test/task_browser.html, tools/web/task_browser_test.mjs): the
# runtime's page end and platform_worker_web.js, beside the worker module above.
# Not part of `all`.
WEB_TASK_TEST_TARGET = $(dir $(TARGET))task_web_test.js
WEB_TASK_TEST_SRCS = $(filter-out platform/platform_web_worker_main.c platform/platform_worker_none.c,$(WEB_WORKER_SRCS)) \
	task/test/task_web_test.c task/test/task_kinds_run.c
.PHONY: web-task-test
web-task-test: $(WEB_WORKER_TARGET) $(WEB_TASK_TEST_TARGET)
	@cp $(SRC_DIR)/web/torirs_worker.js $(SRC_DIR)/web/test/task_browser.html $(dir $(TARGET))
$(WEB_TASK_TEST_TARGET): $(WEB_TASK_TEST_SRCS) $(WEB_WORKER_OBJS) $(WEB_WORKER_ARCHIVE) \
		$(SRC_DIR)/platform/platform_worker_web.js $(SRC_DIR)/platform/platform_web_worker_io.js \
		$(WEB_WORKER_STAMP_JS) | $(OBJ_DIR)
	@mkdir -p $(dir $@)
	$(CC) $(filter-out -flto -flto=thin -flto=auto -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $@ \
		$(WEB_TASK_TEST_SRCS) $(WEB_WORKER_OBJS) $(WEB_WORKER_ARCHIVE) -lm -sENVIRONMENT=web -sMALLOC=dlmalloc \
		-sALLOW_MEMORY_GROWTH=1 -sEXIT_RUNTIME=0 -sFILESYSTEM=0 -O2 \
		-sEXPORTED_RUNTIME_METHODS='["HEAPU8","UTF8ToString"]' \
		-sEXPORTED_FUNCTIONS='["_main","_cwt_load","_cwt_begin","_cwt_step","_cwt_kill","_cwt_end","_TaskWire_NewUninit","_TaskWire_Free","_malloc","_free"]' \
		--js-library $(SRC_DIR)/platform/platform_worker_web.js \
		--js-library $(SRC_DIR)/platform/platform_web_worker_io.js --pre-js $(WEB_WORKER_STAMP_JS)

web-module: $(WEB_WORKER_TARGET)
$(WEB_WORKER_TARGET): $(WEB_WORKER_SRCS) $(WEB_WORKER_OBJS) $(WEB_WORKER_ARCHIVE) $(WEB_WORKER_JS_LIBRARY) $(WEB_WORKER_STAMP_JS) | $(OBJ_DIR)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(WEB_LTO_LDFLAGS) -o $@ $(WEB_WORKER_SRCS) $(WEB_WORKER_OBJS) $(WEB_WORKER_ARCHIVE) \
		$(WEB_WORKER_LDFLAGS)
endif

release:
	$(MAKE) OPT=1 all

$(OBJ_DIR):
	mkdir -p $(OBJ_DIR)
	echo $(PLATFORM) > $(OBJ_DIR_STAMP)

# Debug and release share ./torirs; .last_flavor records which flavor linked
# it so switching flavors forces a relink even when all objects are current.
ifneq ($(shell cat .last_flavor 2>/dev/null),$(OBJ_DIR))
$(TARGET): FORCE
FORCE:
endif

$(OBJ_DIR)/asan_dyld_shim.dylib: platform/asan_dyld_shim.c | $(OBJ_DIR)
	$(CC) -dynamiclib -fblocks -DTORIRS_ENABLE_ASAN=1 \
		-install_name @loader_path/$(notdir $(OBJ_DIR))/asan_dyld_shim.dylib \
		-o $@ $<

# The web lane alone can put ~300 object paths on this line, and emcc.bat is a
# batch file -- invoking it routes through cmd.exe's own argument buffer, whose
# practical ceiling (~8191 chars) is far below CreateProcess's real 32767, so a
# link line that would run fine calling gcc.exe directly still dies here with
# the literal, unhelpful "The command line is too long." $(OBJS) is what makes
# the line big (a few hundred plain paths, ~9KB, versus ~2KB for everything
# else combined) and, unlike $(CFLAGS)/$(LDFLAGS), it is safe to move into a
# GCC/Clang/emcc response file with zero escaping: paths, no spaces, no quotes.
#
# Writing that file with a recipe-line `printf ... > file` just traded one
# oversized command line for another: mingw32-make's own recipe-to-shell
# handoff silently dropped the trailing `> file` off a line that long, so the
# object list spilled to stdout instead of landing in the response file, and
# the very next line failed with "response file not found". $(file >...) is
# GNU Make 4.0+'s own builtin for this -- it writes the file from inside make
# itself, no shell process and no command line involved, so there is nothing
# left for any OS argument-length limit to truncate.
#
# $(file ...) really is 4.0+ only, and macOS still ships GNU Make 3.81 as
# /usr/bin/make. There the call expands to nothing WITHOUT an error, so the
# response file is simply never written and the link dies on
# "no such file or directory: @build.../link_objs.rsp". Only the constrained
# lanes (cmd.exe, mingw32-make) ever needed the indirection, so on an older
# make just put the objects back on the link line -- the platforms that ship
# 3.81 have a megabyte-plus ARG_MAX and never had the problem.
# firstword(sort) is the usual "is MAKE_VERSION >= 4.0" test: sort is lexical
# and dedupes, so 4.0 stays first only when the running make is 4.0 or newer.
ifeq ($(firstword $(sort 4.0 $(MAKE_VERSION))),4.0)
LINK_OBJS_ARG = @$(OBJ_DIR)/link_objs.rsp
else
LINK_OBJS_ARG = $(OBJS)
endif
# A response file for a link that goes through the Windows wrapper. Git's sh
# opens an `@file` argument itself and puts its words on the command line: past
# 32,767 characters of objects the link died with "Argument list too long"
# (2026-12-28, 37,937). So the wrapper is told `rsp:file`, and writes the @
# only for gcc.
link_rsp = $(if $(LTO_CACHE_LINK),$(patsubst @%,rsp:%,$(1)),$(1))

# $(PLATFORM_JS_LIBRARY) is the web lane's IO executor, passed to the linker
# with --js-library: it is as much a link input as any object, and a module
# linked before an edit to it ships the old executor. Empty on every other
# lane. (2026-09-17: a deploy carried a stale platform_web_io.js because this
# rule only knew about the objects.)
#
# A WEB OPT=1 LINK CHECKS ITS OWN FUNCTION SIZES, and deletes the module it
# just made when one is too big. JavaScriptCore (Safari; every browser on an
# iPhone or iPad) never optimizes a wasm function over 100,000 bytes, and the
# CS2 VM's run loop crossed that line without anyone seeing it: binaryen -O3
# inlined the whole opcode switch into it, and Safari ran the VM at half speed
# (docs/web_wasm_function_size.md). The functions named
# in tools/wasm_hot_functions.txt must stay under 90,000 bytes; every other
# function over 100,000 is listed as a warning. The names come from the
# link's symbol map (--emit-symbol-map, platform.mk), moved into $(OBJ_DIR).
# `make PLATFORM=web OPT=1 check-wasm-func-size` reruns it on the last link.
WASM_FUNC_SIZE_MODULE  = $(basename $(TARGET)).wasm
WASM_FUNC_SIZE_SYMBOLS = $(OBJ_DIR)/$(notdir $(TARGET)).symbols
WASM_FUNC_SIZE_CHECK   = python3 -I $(REPO_ROOT)/tools/wasm_func_size_check.py \
	--wasm $(WASM_FUNC_SIZE_MODULE) --symbols $(WASM_FUNC_SIZE_SYMBOLS) \
	--hot $(REPO_ROOT)/tools/wasm_hot_functions.txt

#
# The map's move and the check are ONE command with ONE failure branch. There
# is no .DELETE_ON_ERROR here, so any step after the link that fails without
# deleting $@ leaves a complete module newer than its objects, and the next
# make ships it unchecked: a command-line LDFLAGS or PLATFORM_LDFLAGS drops
# --emit-symbol-map, emcc writes no map, the move fails, and (before
# 2026-11-22) the module stayed. The old map is removed before the link so
# check-wasm-func-size can never pair a new module with a previous link's map.
# tools/test_wasm_link_recipe.py (make test-wasm-link-recipe) runs this recipe
# with a stub compiler and proves every failure leaves no module behind.
$(TARGET): $(OBJS) $(ASAN_DYLD_SHIM) $(PLATFORM_JS_LIBRARY) $(PLATFORM_WORKER_JS_LIBRARY)
	@mkdir -p $(dir $@) $(if $(LTO_CACHE_LDFLAGS),$(LTO_CACHE_DIR))
	$(file >$(OBJ_DIR)/link_objs.rsp,$(OBJS))
# A WEB_JS=1 link (platform.mk) makes no .wasm, so it has no functions to size.
ifeq ($(PLATFORM)$(OPT)$(WEB_JS),web1)
	@rm -f $@.symbols $(WASM_FUNC_SIZE_SYMBOLS)
endif
	$(LTO_CACHE_LINK) $(CC) $(CFLAGS) -o $@ $(call link_rsp,$(LINK_OBJS_ARG)) $(LDFLAGS) $(LTO_CACHE_LDFLAGS) $(ASAN_DYLD_SHIM)
ifeq ($(PLATFORM)$(OPT)$(WEB_JS),web1)
	@{ mv -f $@.symbols $(WASM_FUNC_SIZE_SYMBOLS) && $(WASM_FUNC_SIZE_CHECK); } || { rm -f $@; exit 1; }
endif
	@echo $(OBJ_DIR) > .last_flavor

.PHONY: check-wasm-func-size
check-wasm-func-size:
ifeq ($(PLATFORM)$(OPT),web1)
	@test -f $(WASM_FUNC_SIZE_SYMBOLS) || { echo "check-wasm-func-size: no $(WASM_FUNC_SIZE_SYMBOLS): link the web lane first (make PLATFORM=web OPT=1 $(TARGET))"; exit 1; }
	@$(WASM_FUNC_SIZE_CHECK)
else
	@echo "check-wasm-func-size: reads a web OPT=1 link; run it with PLATFORM=web OPT=1"; exit 1
endif

# --- Web target ----------------------------------------------------------
# `make -C src web` builds the emscripten flavor and copies the JS host
# harness next to the module, so build-web/ is a complete servable directory.
# The IO server (below) serves it, and answers the client's cache reads.
#
# With MEMTRACE=1 the standalone trace viewer is copied in beside them, so the
# .bin the page downloads can be opened without leaving build-web/.
WEB_ASSETS = $(SRC_DIR)/web/index.html $(SRC_DIR)/web/torirs_host.js \
	$(SRC_DIR)/web/torirs_hostio.js $(SRC_DIR)/web/torirs_idb.js \
	$(SRC_DIR)/web/torirs_js5.js $(SRC_DIR)/web/torirs_ondemand.js \
	$(SRC_DIR)/web/torirs_chrome.js \
	$(SRC_DIR)/web/torirs_channel.js $(SRC_DIR)/web/panel.html \
	$(SRC_DIR)/web/torirs_credentials.js $(SRC_DIR)/web/torirs_telemetry.js \
	$(SRC_DIR)/web/torirs_devicecheck.js \
	$(SRC_DIR)/web/devicebench.html $(SRC_DIR)/web/devicebench_lumbridge.tscn.gz \
	$(SRC_DIR)/web/compat.html $(SRC_DIR)/web/torirs_pagecore.js \
	$(SRC_DIR)/web/torirs_worker.js
# The page's icons, generated from res/torirs_icon.jpg by
# tools/make_app_icons.py. index.html links the first four by name and
# site.webmanifest names the last three, so every one of them has to land
# in build-web/ or the page 404s its own favicon.
WEB_ASSETS += $(SRC_DIR)/web/favicon.ico $(SRC_DIR)/web/icon-16.png \
	$(SRC_DIR)/web/icon-32.png $(SRC_DIR)/web/apple-touch-icon.png \
	$(SRC_DIR)/web/site.webmanifest $(SRC_DIR)/web/icon-192.png \
	$(SRC_DIR)/web/icon-512.png $(SRC_DIR)/web/icon-maskable-512.png
# One app-owned iframe loads this canonical bundle. Keep its directory shape:
# modern.html resolves its own stylesheet/runtime and every theme URL below it.
WEB_PLUGIN_CHROME = $(SRC_DIR)/plugin_chrome/modern.html \
	$(SRC_DIR)/plugin_chrome/modern.css \
	$(SRC_DIR)/plugin_chrome/codec-es3.js \
	$(SRC_DIR)/plugin_chrome/runtime.js
WEB_PLUGIN_CHROME_SKIN = $(wildcard $(REPO_ROOT)/res/plugin_chrome/skin/*.png)
# The 2x and 3x tiers (tools/chrome_skin_tiers.py), staged beside skin/ for a
# theme that says skinTiers 3. The web host's says 1 for now
# (web/torirs_chrome.js: the derived GLYPH tiers flatten the marks), so the
# page draws skin/ alone; staging both keeps that a one-line switch.
WEB_PLUGIN_CHROME_SKIN2X = $(wildcard $(REPO_ROOT)/res/plugin_chrome/skin@2x/*.png)
WEB_PLUGIN_CHROME_SKIN3X = $(wildcard $(REPO_ROOT)/res/plugin_chrome/skin@3x/*.png)
WEB_PLUGIN_CHROME_FONT = $(wildcard $(REPO_ROOT)/res/plugin_chrome/font/*)
# The account site's art (website_site.c, website_gate.c's sign-in page):
# tools/site_art/build_site_art.py writes it, served as /site-art/<name>.
WEB_SITE_ART = $(wildcard $(SRC_DIR)/websiteserver/site/art/*)
# The map editor's Script panel (web/script_panel.mjs, design "Editing rs2 in
# the browser"): CodeMirror 6 and web-tree-sitter, vendored as built files
# (web/vendor/README.md), and the two grammars compiled to wasm with their
# highlight queries beside them in build-web/script/.
WEB_ASSETS += $(SRC_DIR)/web/script_panel.html $(SRC_DIR)/web/script_panel.mjs \
	$(SRC_DIR)/web/script_highlight.mjs $(SRC_DIR)/web/maped_wire.mjs
# The session service's editor page (docs/MAPED_WEB.md): its bar and the
# Script panel's language-server and debugger clients.
WEB_ASSETS += $(SRC_DIR)/web/script_debug.mjs $(SRC_DIR)/web/editor_shell.mjs $(SRC_DIR)/web/editor_shell.css
WEB_VENDOR = $(SRC_DIR)/web/vendor/codemirror.bundle.mjs $(SRC_DIR)/web/vendor/web-tree-sitter.js \
	$(SRC_DIR)/web/vendor/web-tree-sitter.wasm
SCRIPT_GRAMMARS_OUT = $(REPO_ROOT)/build/script_grammars
SCRIPT_GRAMMAR_WASM = $(SCRIPT_GRAMMARS_OUT)/tree-sitter-runescript.wasm $(SCRIPT_GRAMMARS_OUT)/tree-sitter-runeconfig.wasm
SCRIPT_GRAMMAR_SRCS = $(wildcard $(REPO_ROOT)/tools/tree-sitter-runescript/grammar.js \
	$(REPO_ROOT)/tools/tree-sitter-runescript/src/*.c $(REPO_ROOT)/tools/tree-sitter-runescript/src/*.json \
	$(REPO_ROOT)/tools/tree-sitter-runeconfig/grammar.js $(REPO_ROOT)/tools/tree-sitter-runeconfig/src/*.c \
	$(REPO_ROOT)/tools/tree-sitter-runeconfig/src/*.json)
ifeq ($(MEMTRACE),1)
WEB_ASSETS += $(REPO_ROOT)/tools/memtrace/viewer.html
endif
# --- Servers -------------------------------------------------------------
# The five servers (docs/WEB_SERVERS.md), built together because needing all
# of them and being told about one is how a deployment ends up half-runnable:
#
#   torirsserver     the game (its own target, `torirsserver`)
#   account_server   player accounts, their saves, the lock on each character
#   hiscores_server  the characters' records: hiscores, history, adventure log
#   website_server   the public front door: the sign-in gate, user accounts,
#                    OAuth, the account site; forwards the rest to the IO server
#   io_server        the client page and assets, the web client's IO, JS5
#
# Each is a handler that can also run inside another's process; between
# processes every request is signed (service/service_auth.h). js5_server is
# the JS5 half alone, which its tests drive. Always native, even from a web
# build.
# PLATFORM=native: the servers are this machine's programs even when the
# make that wants them is a web build's (`make PLATFORM=web web`).
.PHONY: servers
servers:
	$(MAKE) PLATFORM=native io-server
	$(MAKE) PLATFORM=native website-server
	$(MAKE) PLATFORM=native js5-server
	$(MAKE) PLATFORM=native account-server
	$(MAKE) PLATFORM=native hiscores-server
	$(MAKE) PLATFORM=native torirsd
	@echo "servers: src/build/io_server, src/build/website_server, src/$(OBJ_DIR)/js5_server, src/$(OBJ_DIR)/account_server, src/$(OBJ_DIR)/hiscores_server and src/$(OBJ_DIR)/torirsd"

# What every server links to reach and answer the others: the HTTP server, the
# signature, the client link, the host, the form helpers -- and what those use
# (the HMAC and key files, the save directory, a blocking HTTP client, INI).
# Defined here, above every rule that lists them: a rule's prerequisites
# expand when the makefile is read, so one defined later is empty there.
SERVICE_SRCS = service/http_server.c service/service_auth.c service/service_link.c \
	service/service_host.c service/service_form.c
SERVICE_DEPS = torirsserver/torirs_server_auth.c torirsserver/torirs_server_savefile.c \
	platform/platform_x_http.c platform/sockstream.c platform/platform_mdns.c net/sha256.c \
	$(INI_SRC)
# The vendored 3rd/sqlite: the hiscores and the website's user accounts.
SERVERS_SQLITE_OBJ = $(OBJ_DIR)/sqlite3.o

# The account server (accountserver/account_server.h): the login server --
# player accounts, their saves, the lock on each character. A world that
# checks passwords hosts it unless TORIRS_ACCOUNT_SERVER names one, so the
# world's link (TORIRSSERVER_ACCOUNT_SRCS) carries the server half too.
ACCOUNT_CLIENT_SRCS = accountserver/account_client.c
ACCOUNT_SERVER_CORE_SRCS = $(ACCOUNT_CLIENT_SRCS) accountserver/account_server.c \
	accountserver/account_lease.c
ACCOUNT_SERVER_SRCS = $(TORIMEM_SRCS) accountserver/account_server_main.c \
	$(ACCOUNT_SERVER_CORE_SRCS) $(SERVICE_SRCS) $(SERVICE_DEPS)
account-server: $(OBJ_DIR)/account_server
$(OBJ_DIR)/account_server: $(ACCOUNT_SERVER_SRCS) | $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $@ $(ACCOUNT_SERVER_SRCS) -lm $(IO_SERVER_SOCKET_LIBS)
	@echo "built $@"

# torirsd (daemon/torirsd.c): every server of a deployment from one call --
# started in its file's order, each answering before the next, stopped in
# reverse, and all stopped when one exits. The deploy package runs it from
# torirsd.ini.
TORIRSD_SRCS = daemon/torirsd.c $(INI_SRC)
torirsd: $(OBJ_DIR)/torirsd
$(OBJ_DIR)/torirsd: $(TORIRSD_SRCS) | $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $@ $(TORIRSD_SRCS) $(IO_SERVER_SOCKET_LIBS)
	@echo "built $@"

# The lease table and the routes (accountserver/account_lease.h,
# account_server.h): two worlds, one character; a save handed back under the
# live lease only; a hello that frees only an earlier run's holds; a
# restart's journal; the editor's save routes, display names and the
# records' routes through the client, in process; an unsigned request
# refused.
test-account-server: $(OBJ_DIR)/AccountServerTest
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/AccountServerTest
$(OBJ_DIR)/AccountServerTest: accountserver/test/account_server_test.c \
		$(filter-out accountserver/account_server_main.c,$(ACCOUNT_SERVER_SRCS)) | $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $@ accountserver/test/account_server_test.c \
		$(filter-out accountserver/account_server_main.c,$(ACCOUNT_SERVER_SRCS)) -lm $(IO_SERVER_SOCKET_LIBS)

# The hiscores server (hiscoresserver/hiscores_server.h): the one process that
# opens <saves>/hiscores.sqlite. Worlds send it their records; the website and
# --account ask it.
HISCORES_CLIENT_SRCS = hiscoresserver/hiscores_client.c hiscoresserver/hiscores_proto.c
HISCORES_SERVER_CORE_SRCS = $(HISCORES_CLIENT_SRCS) hiscoresserver/hiscores_server.c \
	hiscoresserver/hiscores_db.c torirsserver/torirs_server_history.c
HISCORES_SERVER_SRCS = $(TORIMEM_SRCS) hiscoresserver/hiscores_server_main.c \
	$(HISCORES_SERVER_CORE_SRCS) $(SERVICE_SRCS) $(SERVICE_DEPS)
hiscores-server: $(OBJ_DIR)/hiscores_server
$(OBJ_DIR)/hiscores_server: $(HISCORES_SERVER_SRCS) $(SERVERS_SQLITE_OBJ) | $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $@ $(HISCORES_SERVER_SRCS) $(SERVERS_SQLITE_OBJ) -lm $(IO_SERVER_SOCKET_LIBS)
	@echo "built $@"

# The grammars as wasm, rebuilt when a grammar changes. With emcc on PATH (any
# web build has it) each checked-in parser.c is compiled straight to a wasm
# side module, as tree-sitter's own `build --wasm` does, with no download;
# otherwise by the recipe tools/runescript-lsp owns (grammars-wasm:
# tree-sitter-cli through npx). Neither is a failed build, not a page without
# colour.
SCRIPT_GRAMMAR_EMCC_FLAGS = -fPIC -Os -std=c11 -sWASM=1 -sSIDE_MODULE=2 -sTOTAL_MEMORY=33554432 -sNODEJS_CATCH_EXIT=0
$(SCRIPT_GRAMMAR_WASM) &: $(SCRIPT_GRAMMAR_SRCS)
	@mkdir -p $(SCRIPT_GRAMMARS_OUT)
	@if command -v emcc >/dev/null 2>&1; then \
	  for g in runescript runeconfig; do \
	    emcc -o $(SCRIPT_GRAMMARS_OUT)/tree-sitter-$$g.wasm $(SCRIPT_GRAMMAR_EMCC_FLAGS) \
	      '-sEXPORTED_FUNCTIONS=["_tree_sitter_'$$g'"]' -I$(REPO_ROOT)/tools/tree-sitter-$$g/src \
	      $(REPO_ROOT)/tools/tree-sitter-$$g/src/parser.c || exit 1; \
	  done; \
	  echo "script-grammars: built with emcc into $(SCRIPT_GRAMMARS_OUT)"; exit 0; fi; \
	command -v npx >/dev/null 2>&1 || { echo "script-grammars: neither emcc nor npx on PATH: the Script panel's highlighting needs one (emcc compiles the grammars; Node's npx runs tree-sitter-cli@0.26.12; tools/runescript-lsp grammars-wasm). Install either, or build without the web target."; exit 1; }; \
	$(MAKE) -C $(REPO_ROOT)/tools/runescript-lsp grammars-wasm WASM_OUT=$(SCRIPT_GRAMMARS_OUT) \
		|| { echo "script-grammars: the tree-sitter CLI did not build the grammars (see above): the Script panel would have no highlighting, so the web build stops here"; exit 1; }
	@test -s $(SCRIPT_GRAMMARS_OUT)/tree-sitter-runescript.wasm && test -s $(SCRIPT_GRAMMARS_OUT)/tree-sitter-runeconfig.wasm \
		|| { echo "script-grammars: the CLI ran but left no wasm in $(SCRIPT_GRAMMARS_OUT)"; exit 1; }

# The Script panel's files in build-web/: vendored runtime, grammars, queries.
.PHONY: script-grammars web-script-panel
script-grammars: $(SCRIPT_GRAMMAR_WASM)
web-script-panel: script-grammars
	@mkdir -p $(REPO_ROOT)/build-web/vendor $(REPO_ROOT)/build-web/script
	@cp $(WEB_VENDOR) $(REPO_ROOT)/build-web/vendor/
	@cp $(SCRIPT_GRAMMAR_WASM) $(REPO_ROOT)/build-web/script/
	@cp $(REPO_ROOT)/tools/tree-sitter-runescript/queries/highlights.scm $(REPO_ROOT)/build-web/script/runescript.highlights.scm
	@cp $(REPO_ROOT)/tools/tree-sitter-runeconfig/queries/highlights.scm $(REPO_ROOT)/build-web/script/runeconfig.highlights.scm

# What comes before the module: when it fails, the module of the build before goes as
# when the module's own build does (the web lane's `all`).
WEB_FIRST = @trap : INT HUP; $(MAKE) --no-print-directory web-first || { \
	$(MAKE) --no-print-directory PLATFORM=web web-module-drop; exit 1; }
.PHONY: web-first
web-first: servers web-script-panel

web:
	$(WEB_FIRST)
	$(MAKE) PLATFORM=web OPT=1 MEMTRACE=$(MEMTRACE) all
	@cp $(WEB_ASSETS) $(REPO_ROOT)/build-web/
	@mkdir -p $(REPO_ROOT)/build-web/plugin_chrome/skin
	@cp $(WEB_PLUGIN_CHROME) $(REPO_ROOT)/build-web/plugin_chrome/
	@cp $(WEB_PLUGIN_CHROME_SKIN) $(REPO_ROOT)/build-web/plugin_chrome/skin/
	@mkdir -p $(REPO_ROOT)/build-web/plugin_chrome/skin@2x $(REPO_ROOT)/build-web/plugin_chrome/skin@3x
	@cp $(WEB_PLUGIN_CHROME_SKIN2X) $(REPO_ROOT)/build-web/plugin_chrome/skin@2x/
	@cp $(WEB_PLUGIN_CHROME_SKIN3X) $(REPO_ROOT)/build-web/plugin_chrome/skin@3x/
	@$(MAKE) --no-print-directory site-art
	@if test -n "$(WEB_PLUGIN_CHROME_FONT)"; then \
		mkdir -p $(REPO_ROOT)/build-web/plugin_chrome/font; \
		cp $(WEB_PLUGIN_CHROME_FONT) $(REPO_ROOT)/build-web/plugin_chrome/font/; \
	fi
	@echo "built $(REPO_ROOT)/build-web/torirs.js â run it with:"
	@echo "  ./src/build/io_server --manifest <boot.ini> --root build-web"

web-debug:
	$(WEB_FIRST)
	$(MAKE) PLATFORM=web OPT=0 MEMTRACE=$(MEMTRACE) all
	@cp $(WEB_ASSETS) $(REPO_ROOT)/build-web/
	@mkdir -p $(REPO_ROOT)/build-web/plugin_chrome/skin
	@cp $(WEB_PLUGIN_CHROME) $(REPO_ROOT)/build-web/plugin_chrome/
	@cp $(WEB_PLUGIN_CHROME_SKIN) $(REPO_ROOT)/build-web/plugin_chrome/skin/
	@mkdir -p $(REPO_ROOT)/build-web/plugin_chrome/skin@2x $(REPO_ROOT)/build-web/plugin_chrome/skin@3x
	@cp $(WEB_PLUGIN_CHROME_SKIN2X) $(REPO_ROOT)/build-web/plugin_chrome/skin@2x/
	@cp $(WEB_PLUGIN_CHROME_SKIN3X) $(REPO_ROOT)/build-web/plugin_chrome/skin@3x/
	@$(MAKE) --no-print-directory site-art
	@if test -n "$(WEB_PLUGIN_CHROME_FONT)"; then \
		mkdir -p $(REPO_ROOT)/build-web/plugin_chrome/font; \
		cp $(WEB_PLUGIN_CHROME_FONT) $(REPO_ROOT)/build-web/plugin_chrome/font/; \
	fi

# The account site's art alone, into build-web/site-art/ (the web targets
# above do this too): enough for the website and IO servers to serve it.
.PHONY: site-art
site-art:
	@mkdir -p $(REPO_ROOT)/build-web/site-art
	@cp $(WEB_SITE_ART) $(REPO_ROOT)/build-web/site-art/

# --- deployment package --------------------------------------------------
# One zip that runs one world anywhere (the current revision, osrs243, unless
# DEPLOY_ARGS says --world): both servers (built native, so run this on the
# host OS), the web client, the cache, the content slice the server reads, and
# start scripts. tools/deploy/build_package.py owns the layout; this target is
# the spelling `make` users expect.
.PHONY: deploy
deploy:
	$(if $(filter Windows_NT,$(OS)),python,python3) $(REPO_ROOT)/tools/deploy/build_package.py $(DEPLOY_ARGS)

# --- Windows XP target ---------------------------------------------------
# `make -C src winxp` is the XP lane's entry point, shaped like `web` above so
# every platform is reached the same way. It needs an i686 MinGW toolchain on
# PATH; build_winxp.ps1 is the wrapper that puts one there and stages the
# result. lane-check runs first so a wrong-architecture toolchain fails here
# rather than as an unhelpful loader error on the XP box.
winxp:
	$(MAKE) PLATFORM=win32 lane-check
	$(MAKE) PLATFORM=win32 OPT=1 all

winxp-debug:
	$(MAKE) PLATFORM=win32 lane-check
	$(MAKE) PLATFORM=win32 OPT=0 all

# The XP lane compiled and linked whole, from any host: the flag contract and
# the toolchain, the client, the editor server and its controller. A landing
# runs it (docs/platform_quirks.md, "Verification and maintenance"): the client
# holds the editor server's sources, so one call XP's headers do not declare,
# written in either, stops the lane -- and nothing said so between 2026-12-13
# and 2026-12-27. It says nothing of a run on XP. Not here without a MinGW i686
# compiler is a failure, not a skip.
.PHONY: check-win32-build
CHECK_WIN32_CC ?= i686-w64-mingw32-gcc
CHECK_WIN32_OBJ_BASE ?= build_check_win32
check-win32-build:
	@command -v $(CHECK_WIN32_CC) > /dev/null || { echo "check-win32-build: FAIL: no $(CHECK_WIN32_CC)" \
		"(macOS: brew install mingw-w64; or CHECK_WIN32_CC=<an i686 MinGW gcc>)" >&2; exit 1; }
	$(MAKE) PLATFORM=win32 CC=$(CHECK_WIN32_CC) OS=Windows_NT PLATFORM_OBJ_BASE=$(CHECK_WIN32_OBJ_BASE) \
		PLATFORM_TARGET=$(CHECK_WIN32_OBJ_BASE)_opt/torirs.exe OPT=1 lane-check all torirsmaped torirsmapedctl
	$(REPO_ROOT)/tools/mem64/statics.sh $(CHECK_WIN32_CC:gcc=) $(CHECK_WIN32_OBJ_BASE)_opt/torirs.exe
	@echo "check-win32-build: PASS (client, torirsmaped, torirsmapedctl)"

# The 64 MB of the LostCity 289 client on 32-bit Windows, watched from here: what it takes at
# the most over a walk through eight areas (tools/mem64/walk.sh), and, with the lane above, what
# its image has of its own (tools/mem64/statics.sh). MEM64_CLIENT: a client that is built.
.PHONY: check-mem64
check-mem64:
	$(if $(MEM64_CLIENT),,$(MAKE) OPT=1 PLATFORM_OBJ_BASE=build_mem64 PLATFORM_TARGET=torirs_mem64 torirs_mem64)
	$(REPO_ROOT)/tools/mem64/walk.sh $(or $(MEM64_CLIENT),$(SRC_DIR)/torirs_mem64)

# --- Modern Windows target -----------------------------------------------
# The wrapper selects the repository's x86_64 compiler and stages the unique
# source artifact. Keeping this lane explicit also prevents a native Windows
# invocation from accidentally inheriting the XP ABI floor.
win64:
	$(MAKE) PLATFORM=win64 lane-check
	$(MAKE) PLATFORM=win64 OPT=1 all

win64-debug:
	$(MAKE) PLATFORM=win64 lane-check
	$(MAKE) PLATFORM=win64 OPT=0 all

# --- IO server -----------------------------------------------------------
# The web client has no disk: every ToriRS_IOItem it would have satisfied
# locally is answered by this process, which opens the cache and runs the
# SAME PlatformX_IO_LoadItem the native build uses. Always built native, even
# when PLATFORM=web, so `make -C src web io-server` produces both halves.
IO_SERVER_OBJ_DIR = build
# The path is fixed â `src/build/io_server` is what docs/WEB_SERVERS.md and the
# echoes above name â so the sub-make has to land in the *unsuffixed* native
# objdir, and every variable that appends a flavour suffix to OBJ_DIR is pinned
# off here. It is a sub-make of a build that may be any flavour: `make -C src
# OPT=1 web` runs `servers` first, the OPT=1 propagated through MAKEFLAGS, and
# OBJ_DIR became build_opt while this path stayed `build` â so nothing created
# `build` and nothing had a rule for `build/rscache_unity.o` either. On a tree
# that had one from an earlier debug build it linked stale objects; on a clean
# one it died with "No rule to make target `build'".
#
# OBJ_DIR=$(IO_SERVER_OBJ_DIR) below is the same fix applied to the OTHER thing
# that can move OBJ_DIR off `build`: PLATFORM_OBJ_BASE itself. PLATFORM=native
# resolves to whatever this host is, and that stem is only literally `build` on
# macOS (platform.mk) â win32 is build_win32, win64 is build_win64. Without
# this, a Windows build hit the identical symptom the OPT=1 case above already
# describes, just from PLATFORM_OBJ_BASE instead of a suffix: the rscache_unity.o
# rule lands under build_win64/ while this path still asks for build/.
IO_SERVER_FLAVOR = PLATFORM=native OPT=0 MEMTRACE=0 ENABLE_ASAN=0 ENABLE_UBSAN=0 \
	TORIDRAW_NO_SIMD=0 TORIDRAW_OPT=0 EMBED_SERVER=0 OBJ_DIR=$(IO_SERVER_OBJ_DIR)
# features/features.c: BootManifest_LoadFile resolves `[features:boot]` names
# through it, so a server that reads a manifest needs it too â without it the
# link fails on ToriRS_Features_ByName.
# ui/torirs_chrome_exec_kind.c: `[chrome] executor` is resolved by name the same
# way, and the kind table is split out of ui/torirs_chrome_exec.c precisely so
# that naming an executor does not drag the whole ui/ layer in here.
# platform_x_io_ondemand.c is here because io_server PROXIES a LostCity
# cache to the browser: a page has no socket to the game port and no
# CORS-permitted origin for the jag routes, so the dat1 source runs in this
# process. It brings in neither SDL2 nor js5 -- see the two separate NO_
# flags on the link below.
# The IO server's own work (ioserver/io_server.h) -- also linked into the
# website, which can host it (`website_server --host io`). JS5 is the
# js5_server's reactor, run on a thread of the IO server with --js5-port.
JS5_SERVER_LIB_SRCS = js5/server/js5_server.c js5/server/js5_server_conn.c \
	js5/server/js5_server_session.c js5/server/js5_server_cache.c \
	platform/net_transport_ws_frame.c platform/net_transport_ws_handshake.c
IO_SERVER_CORE_SRCS = ioserver/io_server.c \
	platform/io_wire.c platform/platform_x_io.c platform/platform_map_keys.c \
	platform/platform_x_io_ondemand.c \
	platform/platform_x_io_jag.c \
	bootmanifest/bootmanifest.c input/torirs_keymap.c features/features.c \
	ui/torirs_chrome_exec_kind.c $(JS5_SERVER_LIB_SRCS)
IO_SERVER_SRCS = $(TORIMEM_SRCS) ioserver/io_server_main.c $(IO_SERVER_CORE_SRCS) \
	$(SERVICE_SRCS) $(SERVICE_DEPS)
# The website (websiteserver/website_server_main.c): the gate, its user
# accounts and links, the site, OAuth -- with the IO server, the account
# server and the hiscores server it can host, and their clients.
WEBSITE_CORE_SRCS = websiteserver/website_gate.c websiteserver/website_links.c \
	websiteserver/website_site.c websiteserver/website_ctl.c websiteserver/website_users.c \
	websiteserver/website_users_db.c websiteserver/website_deploy.c torirsserver/torirs_server_oauth.c \
	torirsserver/torirs_server_reportfile.c \
	torirsmaped/torirs_maped_acctsave.c net/flat_json.c
WEBSITE_SERVER_SRCS = $(TORIMEM_SRCS) websiteserver/website_server_main.c \
	$(WEBSITE_CORE_SRCS) $(IO_SERVER_CORE_SRCS) $(ACCOUNT_SERVER_CORE_SRCS) \
	$(HISCORES_SERVER_CORE_SRCS) $(SERVICE_SRCS) $(SERVICE_DEPS)
IO_SERVER_SQLITE_OBJ = $(IO_SERVER_OBJ_DIR)/sqlite3.o
# http_server.c talks Winsock directly (see JS5_SOCKET_LIBS below for the same
# split on sockstream.c's side) -- closesocket/WSAStartup/select/etc live in
# ws2_32, not the CRT, so a native Windows link needs it named explicitly.
ifeq ($(OS),Windows_NT)
# ole32 too: platform_x_io.c's folder picker (SHBrowseForFolder) brackets
# itself with CoInitializeEx/CoUninitialize.
IO_SERVER_SOCKET_LIBS := -lws2_32 -lole32
else
# http_server.c runs its handlers on a worker thread (the loop owns the
# sockets); Windows uses its own threads, everything else pthreads.
IO_SERVER_SOCKET_LIBS := -lpthread
endif
io-server:
	$(MAKE) $(IO_SERVER_FLAVOR) $(IO_SERVER_OBJ_DIR)/io_server
# The objdir is order-only: it is a prerequisite so that it exists, and every
# object written into it bumps its mtime, which as a normal prerequisite relinked
# the server on every unrelated build.
$(IO_SERVER_OBJ_DIR)/io_server: $(IO_SERVER_SRCS) \
		$(IO_SERVER_OBJ_DIR)/rscache_unity.o $(IO_SERVER_OBJ_DIR)/bzip.o \
		$(IO_SERVER_OBJ_DIR)/bzip_encode.o $(IO_SERVER_OBJ_DIR)/miniz.o \
		$(IO_SERVER_OBJ_DIR)/xteas.o | $(IO_SERVER_OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/ioserver -o $@ $(IO_SERVER_SRCS) \
		-DTORIRS_PLATFORM_X_IO_NO_JS5=1 -DTORIRS_PLATFORM_X_IO_NO_LAUNCH=1 \
		$(IO_SERVER_OBJ_DIR)/rscache_unity.o $(IO_SERVER_OBJ_DIR)/bzip.o \
		$(IO_SERVER_OBJ_DIR)/bzip_encode.o $(IO_SERVER_OBJ_DIR)/miniz.o \
		$(IO_SERVER_OBJ_DIR)/xteas.o -lm $(IO_SERVER_SOCKET_LIBS)
	@echo "built $@"

# The website, built where the IO server is: it links the IO server's objects
# and flags to host it.
website-server:
	$(MAKE) $(IO_SERVER_FLAVOR) $(IO_SERVER_OBJ_DIR)/website_server
$(IO_SERVER_OBJ_DIR)/website_server: $(WEBSITE_SERVER_SRCS) websiteserver/website_site_editor.c websiteserver/website_site_tests.c \
		$(IO_SERVER_OBJ_DIR)/rscache_unity.o $(IO_SERVER_OBJ_DIR)/bzip.o \
		$(IO_SERVER_OBJ_DIR)/bzip_encode.o $(IO_SERVER_OBJ_DIR)/miniz.o \
		$(IO_SERVER_OBJ_DIR)/xteas.o $(IO_SERVER_SQLITE_OBJ) | $(IO_SERVER_OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/ioserver -o $@ $(WEBSITE_SERVER_SRCS) \
		-DTORIRS_PLATFORM_X_IO_NO_JS5=1 -DTORIRS_PLATFORM_X_IO_NO_LAUNCH=1 \
		$(IO_SERVER_OBJ_DIR)/rscache_unity.o $(IO_SERVER_OBJ_DIR)/bzip.o \
		$(IO_SERVER_OBJ_DIR)/bzip_encode.o $(IO_SERVER_OBJ_DIR)/miniz.o \
		$(IO_SERVER_OBJ_DIR)/xteas.o $(IO_SERVER_SQLITE_OBJ) -lm $(IO_SERVER_SOCKET_LIBS)
	@echo "built $@"

# The gate's device-code grant (websiteserver/website_gate.h): authorize,
# poll, the sign-in form's next, approve and deny, the issued ticket --
# through WebsiteGate_Handle.
WEBSITE_GATE_DEVICE_TEST_SRCS = $(filter-out websiteserver/website_server_main.c,$(WEBSITE_SERVER_SRCS))
test-website-gate-device:
	$(MAKE) $(IO_SERVER_FLAVOR) $(IO_SERVER_OBJ_DIR)/WebsiteGateDeviceTest
	cd $(REPO_ROOT) && ./src/$(IO_SERVER_OBJ_DIR)/WebsiteGateDeviceTest
$(IO_SERVER_OBJ_DIR)/WebsiteGateDeviceTest: websiteserver/test/website_gate_device_test.c \
		$(WEBSITE_GATE_DEVICE_TEST_SRCS) websiteserver/website_site_editor.c websiteserver/website_site_tests.c \
		$(IO_SERVER_OBJ_DIR)/rscache_unity.o $(IO_SERVER_OBJ_DIR)/bzip.o \
		$(IO_SERVER_OBJ_DIR)/bzip_encode.o $(IO_SERVER_OBJ_DIR)/miniz.o \
		$(IO_SERVER_OBJ_DIR)/xteas.o $(IO_SERVER_SQLITE_OBJ) | $(IO_SERVER_OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/ioserver -o $@ websiteserver/test/website_gate_device_test.c \
		$(WEBSITE_GATE_DEVICE_TEST_SRCS) \
		-DTORIRS_PLATFORM_X_IO_NO_JS5=1 -DTORIRS_PLATFORM_X_IO_NO_LAUNCH=1 \
		$(IO_SERVER_OBJ_DIR)/rscache_unity.o $(IO_SERVER_OBJ_DIR)/bzip.o \
		$(IO_SERVER_OBJ_DIR)/bzip_encode.o $(IO_SERVER_OBJ_DIR)/miniz.o \
		$(IO_SERVER_OBJ_DIR)/xteas.o $(IO_SERVER_SQLITE_OBJ) -lm $(IO_SERVER_SOCKET_LIBS)

# TORIRS_PLATFORM_X_IO_NO_LAUNCH (raid seam37): the standalone io_server does
# NOT host the launch service (owner, 2026-10-06: only the client's embedded
# IO server spawns members), and neither link carries launch_sessions.c; a
# platform_x_io.c built with it answers a `launch/*` item `unsupported:`.

# IO wire codec round-trip: encode a request/response pair for every item kind
# and assert the decoded item matches field for field.
test-io-wire: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -DTORIRS_PLATFORM_X_IO_NO_JS5=1 -DTORIRS_PLATFORM_X_IO_NO_ONDEMAND=1 \
		-DTORIRS_PLATFORM_X_IO_NO_LAUNCH=1 -o $(OBJ_DIR)/io_wire_test $(TORIMEM_SRCS) \
		platform/io_wire.c platform/platform_x_io.c platform/platform_map_keys.c platform/platform_x_http.c \
		platform/sockstream.c platform/platform_mdns.c platform/test/io_wire_test.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/io_wire_test $(DAT1_CACHE) "$(DAT2_CACHE)" "$(DAT2_REV)"

# The executor's frame budget (platform/platform_io_budget.h) against a real
# dat1 cache on a clock the test drives: what a window answers, what it holds,
# the order and the starvation bound, PLAIN, expedite, FLUSH, the walk charge.
.PHONY: test-platform-io-budget
test-platform-io-budget: $(OBJ_DIR) $(ASAN_DYLD_SHIM) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -DTORIRS_PLATFORM_X_IO_NO_JS5=1 \
		-DTORIRS_PLATFORM_X_IO_NO_ONDEMAND=1 -DTORIRS_PLATFORM_X_IO_NO_LAUNCH=1 \
		-o $(OBJ_DIR)/platform_x_io_budget_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		platform/platform_x_io.c platform/platform_x_http.c platform/sockstream.c platform/platform_mdns.c \
		platform/test/platform_x_io_budget_test.c platform/platform_map_keys.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/platform_x_io_budget_test$(PLATFORM_EXE_SUFFIX) $(DAT1_CACHE) "$(DAT2_CACHE)" "$(DAT2_REV)" \
		> $(OBJ_DIR)/platform_x_io_budget_test.log 2>&1 \
		|| (grep -E "FAIL|Assert|assert" $(OBJ_DIR)/platform_x_io_budget_test.log | head -40; \
			tail -3 $(OBJ_DIR)/platform_x_io_budget_test.log; exit 1)
	@tail -1 $(OBJ_DIR)/platform_x_io_budget_test.log

# Work the main queue waits on is never budgeted: the App's drain, step for
# step, over three real queues and a real PlatformX_IO -- a main task waiting
# on a held load of a deferred gather's, and one starting its own, both end in
# one drain with the window spent and nothing flushed.
.PHONY: test-io-budget-drain
test-io-budget-drain: $(OBJ_DIR) $(ASAN_DYLD_SHIM) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -DTORIRS_PLATFORM_X_IO_NO_JS5=1 \
		-DTORIRS_PLATFORM_X_IO_NO_ONDEMAND=1 -DTORIRS_PLATFORM_X_IO_NO_LAUNCH=1 \
		-o $(OBJ_DIR)/io_budget_drain_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		platform/platform_x_io.c platform/platform_map_keys.c platform/platform_x_http.c platform/sockstream.c platform/platform_mdns.c \
		platform/test/io_budget_drain_test.c engine/asset_load_task.c engine/asset_requests.c \
		game/rs_pending.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/io_budget_drain_test$(PLATFORM_EXE_SUFFIX) $(DAT1_CACHE) \
		> $(OBJ_DIR)/io_budget_drain_test.log 2>&1 \
		|| (grep -E "FAIL|Assert|assert" $(OBJ_DIR)/io_budget_drain_test.log | head -40; \
			tail -3 $(OBJ_DIR)/io_budget_drain_test.log; exit 1)
	@tail -1 $(OBJ_DIR)/io_budget_drain_test.log

# The on-demand file wire against a fake LostCity in-process: N requests go
# out before any is waited for, interleaved chunks land in the right files, an
# idle hang-up is redialled. POSIX sockets + pthreads.
test-ondemand-wire: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ondemand_wire_test $(TORIMEM_SRCS) \
		platform/platform_x_io_ondemand.c platform/platform_x_io_jag.c platform/platform_x_http.c \
		platform/sockstream.c platform/platform_mdns.c \
		platform/test/ondemand_wire_test.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm -lpthread
	./$(OBJ_DIR)/ondemand_wire_test

# Protocol + persistence integration against a caller-supplied, read-only
# canonical cache. The binary creates and owns its disposable target directory;
# only the mock response builder reads JS5_TEST_CACHE.
JS5_TEST_CACHE ?= $(REPO_ROOT)/cache.$(OSRS_REV)
ifeq ($(OS),Windows_NT)
JS5_SOCKET_LIBS := -lws2_32
JS5_EXE_SUFFIX := .exe
else
# pthreads for the torirsserver core loop's blocking-call pool
# (torirsserver/torirs_server_pool.c); Windows uses its own threads.
JS5_SOCKET_LIBS := -lpthread
JS5_EXE_SUFFIX :=
endif
JS5_TEST_PYTHON ?= python
test-js5: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/js5_test $(TORIMEM_SRCS) \
		js5/js5.c js5/js5_rscache.c platform/sockstream.c platform/platform_mdns.c \
		js5/server/js5_server_cache.c js5/test/js5_test.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(JS5_SOCKET_LIBS)
	./$(OBJ_DIR)/js5_test "$(JS5_TEST_CACHE)"

test-js5-server: js5-server $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/js5_server_test $(TORIMEM_SRCS) \
		js5/server/js5_server_session.c js5/server/js5_server_cache.c \
		js5/server/test/js5_server_test.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/js5_server_client_test $(TORIMEM_SRCS) \
		js5/js5.c js5/js5_rscache.c platform/sockstream.c platform/platform_mdns.c \
		js5/server/test/js5_server_client_test.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(JS5_SOCKET_LIBS)
	./$(OBJ_DIR)/js5_server_test "$(JS5_TEST_CACHE)"
	$(JS5_TEST_PYTHON) $(REPO_ROOT)/tools/test_js5_server.py \
		--server $(SRC_DIR)/$(OBJ_DIR)/js5_server$(JS5_EXE_SUFFIX) \
		--client $(SRC_DIR)/$(OBJ_DIR)/js5_server_client_test$(JS5_EXE_SUFFIX) \
		--cache "$(JS5_TEST_CACHE)"

define make-goal
$(OBJ_DIR)/$(notdir $(1:.c=.o)): $(1) | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(1) -o $$@
endef

define make-objc-goal
$(OBJ_DIR)/$(notdir $(1:.m=.o)): $(1) | $(OBJ_DIR)
	$(CC) $(CFLAGS) $(PLATFORM_OBJC_CFLAGS) -c $(1) -o $$@
endef


DRIVE_LUA_SRCS = plugin/torirs_plugin_drive.c plugin/torirs_plugin_drive_state.c \
	plugin/torirs_plugin_drive_chat.c plugin/torirs_plugin_drive_read.c \
	plugin/torirs_plugin_drive_pointer.c plugin/torirs_plugin_drive_ui.c \
	plugin/torirs_plugin_drive_ticklog.c plugin/torirs_plugin_drive_los.c \
	plugin/torirs_plugin_drive_record.c

$(foreach src,$(filter-out plugin/torirs_plugin_lua.c $(DRIVE_LUA_SRCS) painters/painters.c $(PROTO_SRCS) $(REV_EXEC_SRCS),$(SRCS)),$(eval $(call make-goal,$(src))))
$(foreach src,$(PLATFORM_OBJC_SRCS),$(eval $(call make-objc-goal,$(src))))

$(OBJ_DIR)/painters.o: painters/painters.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/painters -c painters/painters.c -o $@

# The revision executors read RSProt's packet headers.
define make-rev-exec-goal
$(OBJ_DIR)/$(notdir $(1:.c=.o)): $(1) | $(OBJ_DIR)
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -c $(1) -o $$@
endef
$(foreach src,$(REV_EXEC_SRCS),$(eval $(call make-rev-exec-goal,$(src))))

# tommath amalgam for RSA (login block exptmod).
# PLATFORM_BASE_CFLAGS is on this line for the reason that variable exists:
# it is the subset every TU needs, vendored units included. This rule spells its
# own flags rather than using $(CFLAGS), and so had to name it explicitly --
# without it the Android lane's -fPIC never reached the amalgam, and the whole
# shared library failed to link with "relocation R_ARM_REL32 cannot be used
# against symbol 's_mp_prime_tab'".
$(OBJ_DIR)/tommath.o: $(REPO_ROOT)/3rd/tommath/mpi.c | $(OBJ_DIR)
	$(CC) -std=c11 -O2 -w $(PLATFORM_BASE_CFLAGS) -I$(REPO_ROOT)/3rd/tommath -c $< -o $@

# --- World builder pipeline object rules ---------------------------------
$(OBJ_DIR)/world_builder.o: $(WB_DIR)/world_builder.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/world_builder.c -o $@
$(OBJ_DIR)/world_paint.o: $(WB_DIR)/world_paint.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/world_paint.c -o $@
$(OBJ_DIR)/world_asset_source_provider.o: $(WB_DIR)/world_asset_source_provider.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/world_asset_source_provider.c -o $@
$(OBJ_DIR)/blendmap.o: $(WB_DIR)/blendmap.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/blendmap.c -o $@
$(OBJ_DIR)/overlaymap.o: $(WB_DIR)/overlaymap.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/overlaymap.c -o $@
$(OBJ_DIR)/lightmap.o: $(WB_DIR)/lightmap.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/lightmap.c -o $@
$(OBJ_DIR)/shademap.o: $(WB_DIR)/shademap.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/shademap.c -o $@
$(OBJ_DIR)/sharelight_map.o: $(WB_DIR)/sharelight_map.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/sharelight_map.c -o $@
$(OBJ_DIR)/terrain_shapemap.o: $(WB_DIR)/terrain_shapemap.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/terrain_shapemap.c -o $@
$(OBJ_DIR)/contour_ground.o: $(WB_DIR)/contour_ground.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/contour_ground.c -o $@
$(OBJ_DIR)/decor_buildmap.o: $(WB_DIR)/decor_buildmap.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/decor_buildmap.c -o $@
$(OBJ_DIR)/occluder_buildmap.o: $(WB_DIR)/occluder_buildmap.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/occluder_buildmap.c -o $@
$(OBJ_DIR)/world_decode_tile.o: $(WB_DIR)/world_decode_tile.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/world_decode_tile.c -o $@
$(OBJ_DIR)/heightmap.o: world/map/heightmap.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c world/map/heightmap.c -o $@
$(OBJ_DIR)/collision_map.o: world/map/collision_map.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c world/map/collision_map.c -o $@
$(OBJ_DIR)/action_plan.o: world/map/action_plan.c world/map/action_plan.h world/map/collision_map.h | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c world/map/action_plan.c -o $@
$(OBJ_DIR)/world_load_state.o: $(WB_DIR)/world_load_state.c $(WB_DIR)/world_load_state.h | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/world_load_state.c -o $@
$(OBJ_DIR)/world_patch.o: $(WB_DIR)/world_patch.c $(WB_DIR)/world_patch.h | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/world_patch.c -o $@
$(OBJ_DIR)/world_ask.o: $(WB_DIR)/world_ask.c $(WB_DIR)/world_ask.h | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/world_ask.c -o $@
$(OBJ_DIR)/rebuild_frame_stats.o: $(WB_DIR)/rebuild_frame_stats.c $(WB_DIR)/rebuild_frame_stats.h | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(WB_DIR)/rebuild_frame_stats.c -o $@
$(OBJ_DIR)/map_minimap.o: world/map/minimap.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c world/map/minimap.c -o $@

world-builder: $(OBJ_DIR) $(WB_OBJS)

# Reuse the main link set (which now includes the world_builder pipeline) minus main().
WB_TEST_OBJS = $(OBJS_NO_MAIN)
WB_TEST_SRCS = engine/world_builder/test/world_builder_test_unit.c \
	engine/world_builder/test/world_builder_test_cache.c \
	engine/world_builder/test/world_builder_test_main.c

# The zone reuse rules' facts (engine/world_builder/world_zone_facts.u.c), from
# real builds of a synthetic map: the edge ring, two windows' overlap, a large
# loc, a model not resident, a wide contoured model, build options, instance
# templates -- judged as the scene judges a keep.
.PHONY: test-zone-facts
test-zone-facts: $(OBJ_DIR) $(WB_TEST_OBJS)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/engine/world_builder -o $(OBJ_DIR)/zone_facts_test \
		engine/world_builder/test/zone_facts_test.c $(WB_TEST_OBJS) $(LDFLAGS)
	./$(OBJ_DIR)/zone_facts_test

test-world-builder: $(OBJ_DIR) $(WB_TEST_OBJS)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/painters -I$(SRC_DIR)/engine/world_builder \
		-I$(SRC_DIR)/engine/world_builder/test -I$(SRC_DIR)/world \
		-o $(OBJ_DIR)/world_builder_test \
		$(WB_TEST_SRCS) $(WB_TEST_OBJS) $(LDFLAGS)
	mkdir -p $(OBJ_DIR)
	./$(OBJ_DIR)/world_builder_test

# The ToB v2 action planner (world/map/action_plan.c) on hand-built
# open collision maps. Asserts stay on whatever OPT says: they are half the check.
.PHONY: test-action-plan
test-action-plan: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/engine/world_builder/test \
		-o $(OBJ_DIR)/action_plan_test $(TORIMEM_SRCS) \
		engine/world_builder/test/action_plan_test.c world/map/action_plan.c \
		world/map/collision_map.c features/features.c -lm
	./$(OBJ_DIR)/action_plan_test

# Whether there is a world, has a load been tried, is one running with the
# viewport blanked, and does its finish owe the server MAP_BUILD_COMPLETE,
# through the events the load paths raise.
.PHONY: test-world-load-state
test-world-load-state: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/world_load_state_test$(PLATFORM_EXE_SUFFIX) \
		engine/world_builder/test/world_load_state_test.c engine/world_builder/world_load_state.c $(LDFLAGS)
	./$(OBJ_DIR)/world_load_state_test$(PLATFORM_EXE_SUFFIX)

# The frame times around a rebuild: the window's counts, buckets and series,
# the frame that closes it, the frames after it, the marks and the reports a
# noted frame makes due.
.PHONY: test-rebuild-frame-stats
test-rebuild-frame-stats: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rebuild_frame_stats_test$(PLATFORM_EXE_SUFFIX) \
		engine/world_builder/test/rebuild_frame_stats_test.c engine/world_builder/rebuild_frame_stats.c $(LDFLAGS)
	./$(OBJ_DIR)/rebuild_frame_stats_test$(PLATFORM_EXE_SUFFIX)

# CS2 math/bit opcode unit test (pure VM): reuse the main link set minus main().
.PHONY: test-cs2-invother
.PHONY: test-cs2-array-sequence
test-cs2-array-sequence: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_array_sequence_test \
		cs2vm2/test/array_sequence_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_array_sequence_test

test-cs2-invother: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_invother_test \
		cs2vm2/test/invother_ops_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_invother_test

test-cs2-array-find: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_array_find_test \
		cs2vm2/test/array_find_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_array_find_test

test-cs2-math: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_math_ops_test \
		cs2vm2/test/math_ops_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_math_ops_test

# The script hooks (ScriptPreFired / ScriptPostFired for watched ids).
test-cs2-script-hooks: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_script_hook_test \
		cs2vm2/test/script_hook_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_script_hook_test

test-cs2-long: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_long_ops_test \
		cs2vm2/test/long_ops_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_long_ops_test

test-cs2-string: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_string_ops_test \
		cs2vm2/test/string_ops_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_string_ops_test

test-cs2-component-param: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_component_param_ops_test \
		cs2vm2/test/component_param_ops_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_component_param_ops_test

test-cs2-text-align: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_text_align_ops_test \
		cs2vm2/test/text_align_ops_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_text_align_ops_test

test-cs2-target-verb: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_target_verb_ops_test \
		cs2vm2/test/target_verb_ops_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_target_verb_ops_test

test-cs2-options: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_client_option_ops_test \
		cs2vm2/test/client_option_ops_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_client_option_ops_test

test-cs2-highlight: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_highlight_ops_test \
		cs2vm2/test/highlight_ops_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_highlight_ops_test

test-cs2-triggerop: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_trigger_op_test \
		cs2vm2/test/trigger_op_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_trigger_op_test
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_triggeroplocal_test \
		cs2vm2/test/triggeroplocal_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_triggeroplocal_test

# The reference's text templates (game/cs2_text_template.h): <int_0=..>
# variables, their formats, str/bool/long/switch/cond and text_pronoun, as
# the text ops expand them. Own .PHONY line, as the targets below have.
.PHONY: test-cs2-text-template
test-cs2-text-template: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_text_template_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		game/cs2_text_template.c game/test/cs2_text_template_test.c $(LDFLAGS)
	./$(OBJ_DIR)/cs2_text_template_test$(PLATFORM_EXE_SUFFIX)

test-cs2-dialect: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_opcode_dialect_test \
		cs2vm2/test/opcode_dialect_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_opcode_dialect_test

# The OldSchool launch dialect (rev 1): its table, the V1 and OSRS1_
# commands through the VM and the real host, and every script of
# ../cache.osrs1 (TORIRS_OSRS1_CACHE) loaded, stack-checked and three run.
.PHONY: test-cs2-dialect-osrs1
test-cs2-dialect-osrs1: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_dialect_osrs1_test \
		cs2vm2/test/dialect_osrs1_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_dialect_osrs1_test

# RESUME_COUNTDIALOG (3104) â the opcode the bank PIN keypad answers with.
# Declared on its own line rather than appended to the shared .PHONY list, which
# several branches are editing at once.
.PHONY: test-cs2-resume-countdialog
test-cs2-resume-countdialog: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_resume_countdialog_test \
		cs2vm2/test/resume_countdialog_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_resume_countdialog_test

# POP_INT_DISCARD / POP_STRING_DISCARD (38/39) â the operand is not a count.
# Own .PHONY line for the same reason as the target above it.
.PHONY: test-cs2-discard
test-cs2-discard: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_discard_ops_test \
		cs2vm2/test/discard_ops_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_discard_ops_test

# What an instruction hands its host and what it does with the answer.
.PHONY: test-cs2-host-answer
test-cs2-host-answer: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_host_answer_test \
		cs2vm2/test/host_answer_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_host_answer_test

# Remembered gosub callees (cs2vm2/cs2vm2_callee.h): asked once per site,
# pushed without the host after that, stale once any script is freed. Own
# .PHONY line for the same reason as the targets above it.
.PHONY: test-cs2-callee
test-cs2-callee: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_callee_memory_test \
		cs2vm2/test/callee_memory_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_callee_memory_test

# A client script never waits on an asset (game/cs2_call.h): the inline group
# mount, the late sprite and font, a gosub to an absent script, the value ops.
.PHONY: test-cs2-nowait
test-cs2-nowait: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/cs2_nowait_test$(PLATFORM_EXE_SUFFIX) \
		app/test/cs2_nowait_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_nowait_test$(PLATFORM_EXE_SUFFIX)

# The provider's LRU of prepared client scripts (engine/cache_provider.h,
# clientscript_lru): decode on a miss, the bound, recency, never evicting a
# script on a live VM's call stack, and eviction freeing everything.
.PHONY: test-cs2-script-lru
test-cs2-script-lru: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_script_lru_test \
		engine/test/cs2_script_lru_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_script_lru_test

# CHILDREN_FINDNEXTID (214) - the iterator step proc 8490 loops on. Own .PHONY
# line for the same reason as the targets above it.
.PHONY: test-cs2-children-findnextid
test-cs2-children-findnextid: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_children_findnextid_test \
		cs2vm2/test/children_findnextid_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_children_findnextid_test

# The array commands that reorder, copy, insert and remove (8001..8027), with
# ARRAY_RANDOMISE checked against orders the JDK printed. Own .PHONY line for
# the same reason as the targets above it.
.PHONY: test-cs2-array-mutate
test-cs2-array-mutate: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_array_mutate_ops_test \
		cs2vm2/test/array_mutate_ops_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_array_mutate_ops_test

# Every implemented opcode's HANDLER pops what the client declares -- the tables
# can agree with each other and still not with the code. Own .PHONY line for the
# same reason as the targets above it.
.PHONY: test-cs2-arity-conformance
test-cs2-arity-conformance: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_arity_conformance_test \
		cs2vm2/test/opcode_arity_conformance_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_arity_conformance_test

.PHONY: test-cs2-opcode-groups
test-cs2-opcode-groups: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_opcode_group_test \
		cs2vm2/test/opcode_group_test.c cs2vm2/cs2_opcode_meta.c $(LDFLAGS)
	./$(OBJ_DIR)/cs2_opcode_group_test
	python3 -I $(REPO_ROOT)/tools/cs2_gen_opcodes/check_loop_arms.py

# Everything lifted out of app.c so far, plus the boundary gate.
#
# Each of these modules exists because it was a self-contained piece of app.c
# that no test could reach while it was in there. This target is the reason
# that is now false, and check-app-boundary is what stops it becoming true
# again. `make -C src appc-map` prints the size and the per-slice table.
.PHONY: test-app-extracted
test-app-extracted: check-app-boundary
	$(MAKE) test-wedge-camera-path
	$(MAKE) test-side-app
	$(MAKE) test-damage-region
	$(MAKE) test-uitree-input-signature
	$(MAKE) test-plugin-mesh
	$(MAKE) test-plugin-frame-binding
	$(MAKE) test-plugin-highlights
	$(MAKE) test-plugin-geometry
	$(MAKE) test-plugin-panel
	$(MAKE) test-plugin-screenshots
	$(MAKE) test-plugin-boot-config
	$(MAKE) test-feature-facts
	$(MAKE) test-world-seq-source
	$(MAKE) test-env-values
	$(MAKE) test-uitree-if-events
	$(MAKE) test-worldmap-drag
	$(MAKE) test-uitree-keyboard-owner
	$(MAKE) test-asset-requests
	$(MAKE) test-scene-element-serial
	$(MAKE) test-scene-zones
	$(MAKE) test-entity-spotanim
	$(MAKE) test-ground-items-dirty
	$(MAKE) test-uitree-popup-place
	$(MAKE) test-settings-pickers
	$(MAKE) test-inv-drag
	$(MAKE) test-target-select
	$(MAKE) test-if-models
	$(MAKE) test-tasks-ground
	$(MAKE) test-input-claims
	$(MAKE) test-world-tap
	$(MAKE) test-frame-modifiers
	$(MAKE) test-chat-line
	$(MAKE) test-minimap-view
	$(MAKE) test-uitree-kept-mounts
	$(MAKE) test-canvas-scale
	$(MAKE) test-tree-refresh
	$(MAKE) test-title-session
	$(MAKE) test-worldmap-view
	$(MAKE) test-worldmap-surface
	$(MAKE) test-loc-editor-selection
	$(MAKE) test-overlay-stage
	$(MAKE) test-tile-mark-stage
	$(MAKE) test-panel-overlay-stage
	$(MAKE) test-chrome-compositor
	$(MAKE) test-dev-overlay
	$(MAKE) test-map-editor-app
	$(MAKE) test-hover-footprint
	$(MAKE) test-wev-aboard-trace
	$(MAKE) test-loc-tasks
	$(MAKE) test-proj-spawn-latch
	$(MAKE) test-cam-script
	$(MAKE) test-world-picture-camera
	$(MAKE) test-entity-height
	$(MAKE) test-rs-event-ring
	$(MAKE) test-rs-server-state
	$(MAKE) test-pending
	$(MAKE) test-continuation
	$(MAKE) test-scriptrun-shadow
	$(MAKE) test-scriptrun-zone
	$(MAKE) test-scriptrun-tasks
	$(MAKE) test-render-mode
	$(MAKE) test-painter-cull-bake
	$(MAKE) test-world-views
	$(MAKE) test-redraw-request
	$(MAKE) test-skybox-slot
	$(MAKE) test-replay-chase
	$(MAKE) test-save-debounce
	$(MAKE) test-render-skip
	$(MAKE) test-viewport-blank
	$(MAKE) test-renderer-launch
	$(MAKE) test-frame-clock
	$(MAKE) test-boot-pump-stats
	$(MAKE) test-net-link-watch
	$(MAKE) test-net-keepalive
	$(MAKE) test-net-once
	$(MAKE) test-session-end
	$(MAKE) test-text-input-gate
	$(MAKE) test-device-caps
	$(MAKE) test-clientscript-queue
	$(MAKE) test-rs-server-tick
	$(MAKE) test-settle-gate
	$(MAKE) test-cs2-outbox
	$(MAKE) test-rs-rebuild-region
	$(MAKE) test-rs-scene-frame
	$(MAKE) test-rs-npc-update-origin
	$(MAKE) test-rs-sailing-hud
	$(MAKE) test-rs-tile-highlight-watch
	$(MAKE) test-rs-mouseover-report
	$(MAKE) test-world-load-state
	$(MAKE) test-rebuild-frame-stats
	$(MAKE) test-rs-hint-arrow
	$(MAKE) test-rs-interaction-mode
	$(MAKE) test-rs-player-ops
	$(MAKE) test-rs-session-info
	$(MAKE) test-rs-client-phase
	$(MAKE) test-rs-boot-state
	$(MAKE) test-rs-title-accounts
	$(MAKE) test-rs-title-music
	$(MAKE) test-cache-mounts
	$(MAKE) test-entity-info-scratch
	$(MAKE) test-editor-ghost
	$(MAKE) test-editor-pointer
	$(MAKE) test-editor
	$(MAKE) test-world-camera
	$(MAKE) test-uitree-if-store
	$(MAKE) test-minimap-mapscene
	$(MAKE) test-viewport-projection
	$(MAKE) test-inv
	$(MAKE) test-client-trigger
	$(MAKE) test-world
	# The canvas-floor measurements cannot stand alone -- they walk a real
	# component array -- so they live in the uitree suite.
	$(MAKE) test-uitree
	# Likewise the deck transform and the view-rectangle lookup: their fixtures
	# are a WevConfig and a Worldview registry, so they live in test-wev.
	$(MAKE) test-wev
	$(MAKE) test-chat-store
	$(MAKE) test-npctype-multi
	$(MAKE) test-varp

# Choosing the world camera's projection from the viewport height. The 2004
# client has no viewport-derived zoom; recomputing one for it halves the scale,
# which reads as the camera being twice as far out -- and that is exactly what
# was reported against rev 289. The order of authority is the fix.
.PHONY: test-viewport-projection
test-viewport-projection: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/viewport_projection_test$(PLATFORM_EXE_SUFFIX) \
		render/test/viewport_projection_test.c render/torirs_viewport_projection.c \
		torirs_env_values.c $(LDFLAGS)
	./$(OBJ_DIR)/viewport_projection_test$(PLATFORM_EXE_SUFFIX)

# Plotting a loc's mapscene icon into the baked minimap. Three coordinate
# conventions meet in one expression -- minimap y grows south, a loc extends
# north over its length, and a cache sprite is stored cropped -- and getting
# any of them wrong puts a bank symbol over the building next door.
.PHONY: test-minimap-mapscene
test-minimap-mapscene: $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/engine/world_builder \
		-o $(OBJ_DIR)/minimap_mapscene_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		engine/world_builder/test/minimap_mapscene_test.c world/map/minimap.c render/minimap_bake.c \
		$(LDFLAGS)
	./$(OBJ_DIR)/minimap_mapscene_test$(PLATFORM_EXE_SUFFIX)

# The persistent IF_SET* stores. Keyed, not appended: a component's value is a
# state, so appending would re-apply an old caption after a new one at the next
# generation bump -- a quest panel reverting one line on a mount, with nothing
# in between to blame.
.PHONY: test-uitree-if-store
test-uitree-if-store: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/uitree_if_store_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		ui/test/uitree_if_store_test.c ui/uitree_if_store.c $(LDFLAGS)
	./$(OBJ_DIR)/uitree_if_store_test$(PLATFORM_EXE_SUFFIX)

# UITree_String (ui/uitree_string.h): the menu option text that carries its
# length -- set, compare, truncate, never padded.
.PHONY: test-uitree-string
test-uitree-string: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/uitree_string_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/uitree_string_test.c $(LDFLAGS)
	./$(OBJ_DIR)/uitree_string_test$(PLATFORM_EXE_SUFFIX)

# The follow camera's arithmetic: the pitch band, the key velocities, the
# terrain clamp's asymmetric ease, the distance terms and the camera held
# across a world reload. Every one is a rule a still frame cannot check -- a
# camera at the wrong distance looks like a different zoom, a clamp easing the
# wrong way looks like terrain popping, and wrong velocities just feel heavy.
.PHONY: test-world-camera
test-world-camera: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/world_camera_orbit_test$(PLATFORM_EXE_SUFFIX) \
		render/test/world_camera_orbit_test.c render/world_camera_orbit.c $(LDFLAGS)
	./$(OBJ_DIR)/world_camera_orbit_test$(PLATFORM_EXE_SUFFIX)

# The map editor's hover ghost and the editor's model-view camera. The ghost is
# a REAL scene placement, so it evicts whatever held the tile -- forget the
# occupant and hovering over a door deletes it, restore it on a commit and the
# old door comes back on top of the new one. The camera shares one zoom between
# the player's orbit and the fit that frames a new model, and resetting the
# wrong one makes the well either unturnable or unframed.
# The editor's one pointer convention (editor/editor_pointer.h): a mouse
# wheel is never read as a trackpad's scroll, a model is never turned over its
# own top, and a middle press that turned the view is never half of a double
# middle-click. Pure functions and the Preview camera; no tree, no cache.
.PHONY: test-editor-pointer
test-editor-pointer: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/editor_pointer_test$(PLATFORM_EXE_SUFFIX) \
		editor/test/editor_pointer_test.c editor/editor_preview_camera.c $(LDFLAGS) $(MAPED_TEST_LDFLAGS) -lm
	./$(OBJ_DIR)/editor_pointer_test$(PLATFORM_EXE_SUFFIX)

.PHONY: test-editor-ghost
test-editor-ghost: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/editor_ghost_preview_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		editor/test/editor_ghost_preview_test.c editor/map_editor_ghost.c \
		editor/editor_preview_camera.c $(LDFLAGS) $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/editor_ghost_preview_test$(PLATFORM_EXE_SUFFIX)

# A small container App used to hold inline: the clientscript queue, whose
# flush is RE-ENTRANT -- dispatching a held payload can push another, and the
# array-and-count this replaced walked an array it was also being appended to,
# losing entries and running others twice.
.PHONY: test-clientscript-queue
test-clientscript-queue: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_clientscript_queue_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_clientscript_queue_test.c game/rs_clientscript_queue.c \
		$(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/rs_clientscript_queue_test$(PLATFORM_EXE_SUFFIX)

# The client monitor (perf/client_monitor.h): the transport's counting twin
# swapped in by the first arm and out by the last, nothing counted or sampled
# while disarmed, payload bytes counted across the ring's wrap, rates that say
# NOT_YET rather than 0, and the sample's frame and ToriMem figures.
.PHONY: test-client-monitor
test-client-monitor: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/client_monitor_test$(PLATFORM_EXE_SUFFIX) \
		perf/test/client_monitor_test.c perf/client_monitor.c perf/frame_history.c perf/frame_clock.c \
		cmd/cmdring.c platform/platform_memory.c platform/platform_thread_stats.c $(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/client_monitor_test$(PLATFORM_EXE_SUFFIX)

# The telemetry module (telemetry/telemetry.h): the master and the per-source
# bits, every alias's rule, one output path byte for byte, the self-meter's
# counts and rates and the Status page's rows -- and, built again with
# TORIRS_TELEMETRY=0, that every hook is nothing (no run, no argument
# evaluated, no clock read).
.PHONY: test-telemetry
test-telemetry: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/telemetry_test$(PLATFORM_EXE_SUFFIX) \
		telemetry/test/telemetry_test.c telemetry/telemetry.c $(LDFLAGS)
	./$(OBJ_DIR)/telemetry_test$(PLATFORM_EXE_SUFFIX)
	$(CC) $(filter-out -DNDEBUG -DTORIRS_TELEMETRY=%,$(CFLAGS)) -UNDEBUG -DTORIRS_TELEMETRY=0 \
		-o $(OBJ_DIR)/telemetry_off_test$(PLATFORM_EXE_SUFFIX) \
		telemetry/test/telemetry_test.c telemetry/telemetry.c $(LDFLAGS)
	./$(OBJ_DIR)/telemetry_off_test$(PLATFORM_EXE_SUFFIX)

# The memcpy and helper profiles as telemetry sources (perf/memcpy_profile.h):
# their lines byte for byte against the pre-port golden
# (perf/test/memcpy_profile_golden.txt), the self-meter, and nothing recorded
# or said with the sources off. Built with both profiles' defines; no --wrap
# needed, the test calls the note functions itself.
.PHONY: test-memcpy-profile
test-memcpy-profile: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG -DTORIRS_TELEMETRY=%,$(CFLAGS)) -UNDEBUG -DTORIRS_MEMCPY_PROFILE=1 -DTORIRS_HELPER_PROFILE=1 \
		-o $(OBJ_DIR)/memcpy_profile_test$(PLATFORM_EXE_SUFFIX) \
		perf/test/memcpy_profile_test.c telemetry/telemetry.c $(LDFLAGS)
	./$(OBJ_DIR)/memcpy_profile_test$(PLATFORM_EXE_SUFFIX)

# The frame history (perf/frame_history.h): the mean over the frames HELD and
# not over the ring, the newest across the wrap, the saturating store, the
# intervals, the exact p99 and the histogram the Client Settings chart draws.
.PHONY: test-frame-history
test-frame-history: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/frame_history_test$(PLATFORM_EXE_SUFFIX) \
		perf/test/frame_history_test.c perf/frame_history.c $(LDFLAGS)
	./$(OBJ_DIR)/frame_history_test$(PLATFORM_EXE_SUFFIX)

# Whether the server tick being applied is complete. A tick that never closes
# freezes the picture on the last committed frame, one that closes early
# publishes half a tick. Neither shows as an error.
.PHONY: test-rs-server-tick
test-rs-server-tick: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_server_tick_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_server_tick_test.c game/rs_server_tick.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_server_tick_test$(PLATFORM_EXE_SUFFIX)

# Whether the client is settled, and why not: when the live tree may be
# published, what the frame latch names as holding it, when the packet
# transaction is open, when the frame resumes the packet pipeline, and when the
# world is settled. A gate that says settled early publishes half a
# transaction; one that never does freezes the picture.
# What the client scripts ask of everyone outside the interface, one list in the
# order they asked (game/cs2_outbox.h).
.PHONY: test-cs2-outbox
test-cs2-outbox: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/cs2_outbox_test$(PLATFORM_EXE_SUFFIX) \
		game/test/cs2_outbox_test.c game/cs2_outbox.c game/cs2_records.c mem/torirs_mem.c $(LDFLAGS)
	./$(OBJ_DIR)/cs2_outbox_test$(PLATFORM_EXE_SUFFIX)

.PHONY: test-settle-gate
test-settle-gate: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/settle_gate_test$(PLATFORM_EXE_SUFFIX) \
		game/test/settle_gate_test.c game/settle_gate.c $(LDFLAGS)
	./$(OBJ_DIR)/settle_gate_test$(PLATFORM_EXE_SUFFIX)

# The hint arrow as every pass that draws it reads it: the wire's clear and its
# four tile-edge forms folded on the way in. A fold that goes wrong points the
# arrow at the wrong side of the tile, or leaves one that should be gone.
.PHONY: test-rs-hint-arrow
test-rs-hint-arrow: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_hint_arrow_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_hint_arrow_test.c game/rs_hint_arrow.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_hint_arrow_test$(PLATFORM_EXE_SUFFIX)

# The server's player ops and the two Attack options. A slot written to the
# wrong index changes which menu rows exist.
.PHONY: test-rs-player-ops
test-rs-player-ops: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_player_ops_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_player_ops_test.c game/rs_player_ops.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_player_ops_test$(PLATFORM_EXE_SUFFIX)

# What a click may do in each world view. A view that keeps a mode after its
# reset changes which menu rows exist.
.PHONY: test-rs-interaction-mode
test-rs-interaction-mode: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_interaction_mode_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_interaction_mode_test.c game/rs_interaction_mode.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_interaction_mode_test$(PLATFORM_EXE_SUFFIX)

# The want table (game/rs_pending.h) over bare headers: find the
# newest pending one by kind and key, a key's generation, cancel by key and
# by every scope, "an earlier task for this key is pending", order across the
# wrap, many tasks in one bucket.
.PHONY: test-pending
test-pending: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_pending_test$(PLATFORM_EXE_SUFFIX) \
		$(TORIMEM_SRCS) game/test/rs_pending_test.c game/rs_pending.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_pending_test$(PLATFORM_EXE_SUFFIX)

# The shape of a continuation (game/rs_continuation.h), worked once: one in a
# want table with a fake assets loader applies when its asset
# arrives, exits when a newer one cancelled it, when its scope was cancelled,
# when its scene moved on and when too late, applies "absent" on a failed
# load, follows a chain, and two for one key apply in order; when the rows ask
# and land, in what order, and each of the other waits.
.PHONY: test-continuation
test-continuation: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_continuation_test$(PLATFORM_EXE_SUFFIX) \
		$(TORIMEM_SRCS) game/test/rs_continuation_test.c game/rs_pending.c engine/asset_requests.c \
		$(LDFLAGS)
	./$(OBJ_DIR)/rs_continuation_test$(PLATFORM_EXE_SUFFIX)

# The last accepted REBUILD's centre zone and the shown scene's kept template
# grid: the scene base every scene-local coord is measured from, and the
# instance layout the plugins read.
.PHONY: test-rs-rebuild-region
test-rs-rebuild-region: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_rebuild_region_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_rebuild_region_test.c game/rs_rebuild_region.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_rebuild_region_test$(PLATFORM_EXE_SUFFIX)

# Where a packet's wire coordinate lands in the drawn scene: the logical and
# drawn bases, equal outside a background rebuild's window (game/rs_scene_frame.h).
.PHONY: test-rs-scene-frame
test-rs-scene-frame: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_scene_frame_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_scene_frame_test.c game/rs_scene_frame.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_scene_frame_test$(PLATFORM_EXE_SUFFIX)

# The tile SET_NPC_UPDATE_ORIGIN names, and whether one is named.
.PHONY: test-rs-npc-update-origin
test-rs-npc-update-origin: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_npc_update_origin_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_npc_update_origin_test.c game/rs_npc_update_origin.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_npc_update_origin_test$(PLATFORM_EXE_SUFFIX)

# What the server says once or rarely in a session, and the reboot countdown:
# ticks stored as client cycles, stepped down to 1 and never to 0.
.PHONY: test-rs-session-info
test-rs-session-info: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_session_info_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_session_info_test.c game/rs_session_info.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_session_info_test$(PLATFORM_EXE_SUFFIX)

# The client's lifecycle: a bake that starts or settles, the screen each event
# puts up, and the logout hold that only a running bake honours.
.PHONY: test-rs-client-phase
test-rs-client-phase: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_client_phase_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_client_phase_test.c game/rs_client_phase.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_client_phase_test$(PLATFORM_EXE_SUFFIX)

# The boot bar across loud and quiet bakes, the root a bake mounts, and the
# once-per-session preamble latch.
.PHONY: test-rs-boot-state
test-rs-boot-state: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_boot_state_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_boot_state_test.c game/rs_boot_state.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_boot_state_test$(PLATFORM_EXE_SUFFIX)

# The title's account flow: the device's file read once on an account-server
# world with somewhere to keep it, the site session asked once after it, the
# sign-in latch, and the Play Now cards (linked players first, then the
# device's own that are not among them, at most four).
.PHONY: test-rs-title-accounts
test-rs-title-accounts: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_title_accounts_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_title_accounts_test.c game/rs_title_accounts.c game/rs_accounts.c \
		net/flat_json.c $(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/rs_title_accounts_test$(PLATFORM_EXE_SUFFIX)

# The title's music: nothing before the button names a track, one play and
# one stop per change, and leaving the title forgets without a stop.
.PHONY: test-rs-title-music
test-rs-title-music: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_title_music_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_title_music_test.c game/rs_title_music.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_title_music_test$(PLATFORM_EXE_SUFFIX)

# The cache mounts, against stand-ins for rscache and the build caches: a
# failed open mounts nothing, closing frees only what was opened, and the
# on-demand checksum and prefetch answers are given once.
.PHONY: test-cache-mounts
test-cache-mounts: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/cache_mounts_test$(PLATFORM_EXE_SUFFIX) \
		engine/test/cache_mounts_test.c engine/cache_mounts.c $(LDFLAGS)
	./$(OBJ_DIR)/cache_mounts_test$(PLATFORM_EXE_SUFFIX)

# When a session is dead, when to dial again, and when to stop. None of it is
# observable after the fact -- a session that ends and comes back looks exactly
# like one that was never lost, and one that is dropped while healthy looks
# like a bad connection, which this client already shipped once when the stall
# threshold was four seconds. No socket: the policy is run against a clock.
.PHONY: test-net-link-watch
test-net-link-watch: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/net_link_watch_test$(PLATFORM_EXE_SUFFIX) \
		net/test/net_link_watch_test.c net/net_link_watch.c $(LDFLAGS)
	./$(OBJ_DIR)/net_link_watch_test$(PLATFORM_EXE_SUFFIX)

# When the client owes the server a keepalive: due once nothing has gone out
# for the idle bound, restarted by every send, and forgotten only by a reset.
# No socket and no App.
.PHONY: test-net-keepalive
test-net-keepalive: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/net_keepalive_test$(PLATFORM_EXE_SUFFIX) \
		net/test/net_keepalive_test.c net/net_keepalive.c $(LDFLAGS)
	./$(OBJ_DIR)/net_keepalive_test$(PLATFORM_EXE_SUFFIX)

# The once-per-run network events: the first packet is marked once, and the
# boot cheat fires the first time and then only on its repeat cadence. No
# socket and no App.
.PHONY: test-net-once
test-net-once: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/net_once_test$(PLATFORM_EXE_SUFFIX) \
		net/test/net_once_test.c net/net_once.c $(LDFLAGS)
	./$(OBJ_DIR)/net_once_test$(PLATFORM_EXE_SUFFIX)

# A logout asks and the server ends it: the tick that drains the request arms
# a wait that nothing counts down, a second click changes nothing, no session
# means the request is the ending, and a closed socket while a logout is
# pending is the answer rather than a lost link. And the LOGOUT_TRANSFER hop
# is taken once. No socket and no App.
.PHONY: test-session-end
test-session-end: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/session_end_test$(PLATFORM_EXE_SUFFIX) \
		net/test/session_end_test.c net/session_end.c $(LDFLAGS)
	./$(OBJ_DIR)/session_end_test$(PLATFORM_EXE_SUFFIX)

# Whether the on-screen keyboard should be up: the client's fields, the
# scripts' request or a plugin's is enough; the answer is pushed only on a
# change, except after a plugin's statement or an invalidate; and the inset
# falling to zero retracts the scripts' request. No platform and no App.
.PHONY: test-text-input-gate
test-text-input-gate: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/text_input_gate_test$(PLATFORM_EXE_SUFFIX) \
		platform/test/text_input_gate_test.c platform/text_input_gate.c $(LDFLAGS)
	./$(OBJ_DIR)/text_input_gate_test$(PLATFORM_EXE_SUFFIX)

# What the device is, stated at boot: the finger camera, the touch policy and
# the on-screen keyboard, stored apart; and the touch policy's rule -- the
# mobile identity or a finger platform turns it on, and an override read as a
# number outranks both ways. No platform and no App.
.PHONY: test-device-caps
test-device-caps: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/device_caps_test$(PLATFORM_EXE_SUFFIX) \
		platform/test/device_caps_test.c platform/device_caps.c $(LDFLAGS)
	./$(OBJ_DIR)/device_caps_test$(PLATFORM_EXE_SUFFIX)

# The two All Settings pickers the client builds itself. The cache's op script
# for a colour swatch or a number field plays a click and returns -- in the
# reference the picker is the ENGINE's -- so this IS the row's apply, and every
# rule in it is invisible when it breaks: the wrong commit encoding writes a
# colour one off the one chosen, and draining the chrome's shared activation
# latch instead of peeking eats the panel next door's click.
.PHONY: test-settings-pickers
test-settings-pickers: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/settings_pickers_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		ui/test/settings_pickers_test.c ui/settings_pickers.c \
		ui/uitree_popup_place.c ui/uitree.c ui/uitree_hook.c \
		ui/uitree_component_options.c engine/torirs_component_hook.c \
		ui/uitree_layout.c ui/uitree_debug_overlay.c ui/torirs_chrome_rail.c ui/uitree_frame.c \
		$(LDFLAGS)
	./$(OBJ_DIR)/settings_pickers_test$(PLATFORM_EXE_SUFFIX)

# Where an overlay primitive goes. Every push in the client arrives at one
# function and the open draw window decides the list, so getting it wrong
# paints a plugin's panel drawing across the game world in panel coordinates,
# or a health bar above the interfaces instead of under them. Both read as a
# rendering bug in something else.
.PHONY: test-overlay-stage
test-overlay-stage: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/overlay_stage_test$(PLATFORM_EXE_SUFFIX) \
		render/test/overlay_stage_test.c render/overlay_stage.c $(LDFLAGS)
	./$(OBJ_DIR)/overlay_stage_test$(PLATFORM_EXE_SUFFIX)

# Which painter command an in-scene tile marker is drawn after. The LAST
# terrain command of the marked tile and level, or a bridge deck paints over
# the marker; a stable sort, or a polygon's run loses its begin; and a tile the
# paint never drew sorts last and is counted. Each failure reads on screen as a
# marker that is missing or under the wrong thing.
.PHONY: test-tile-mark-stage
test-tile-mark-stage: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/tile_mark_stage_test$(PLATFORM_EXE_SUFFIX) \
		render/test/tile_mark_stage_test.c render/tile_mark_stage.c $(LDFLAGS)
	./$(OBJ_DIR)/tile_mark_stage_test$(PLATFORM_EXE_SUFFIX)

# The chrome lists a frame hands downstream: the merge is rebuilt only when a
# serial or the wells' revision moves and is cut at its bound; the surface page
# copies the window's prims at most TORIRS_CHROME_MAX_PRIMS, redraws only when a
# key or its size moves, and its picture grows to exactly width * height.
.PHONY: test-chrome-compositor
test-chrome-compositor: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/chrome_compositor_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/chrome_compositor_test.c ui/chrome_compositor.c $(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/chrome_compositor_test$(PLATFORM_EXE_SUFFIX)

# A plugin's panel wells: a push with no well open is dropped, never handed to
# a game list; past the bound it is dropped and remembered, and a well that
# overflowed or drew nothing keeps its last complete picture; retiring one
# owner leaves every other owner's run where it was.
.PHONY: test-panel-overlay-stage
test-panel-overlay-stage: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/panel_overlay_stage_test$(PLATFORM_EXE_SUFFIX) \
		render/test/panel_overlay_stage_test.c render/panel_overlay_stage.c \
		ui/torirs_chrome_panel_draw.c $(LDFLAGS)
	./$(OBJ_DIR)/panel_overlay_stage_test$(PLATFORM_EXE_SUFFIX)

# When the plugin bridge may reuse a remembered gameframe answer: the slot
# nodes, the interned role and facet ids, the tab stones and the binder's last
# pass, each against the counters it was worked out at.
.PHONY: test-plugin-frame-binding
test-plugin-frame-binding: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/plugin_frame_binding_test$(PLATFORM_EXE_SUFFIX) \
		plugin/test/plugin_frame_binding_test.c plugin/plugin_frame_binding.c $(LDFLAGS)
	./$(OBJ_DIR)/plugin_frame_binding_test$(PLATFORM_EXE_SUFFIX)

# The resolved highlight lists: their bound, and when the kept loc list must
# be rebuilt from scratch rather than kept current element by element.
.PHONY: test-plugin-highlights
test-plugin-highlights: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/plugin_highlights_test$(PLATFORM_EXE_SUFFIX) \
		plugin/test/plugin_highlights_test.c plugin/plugin_highlights.c $(LDFLAGS)
	./$(OBJ_DIR)/plugin_highlights_test$(PLATFORM_EXE_SUFFIX)

# The plugin geometry tables: which slot an object or mesh takes and what it
# starts as, a full table, a handle that names nothing, the recolour stamp,
# the revision an object stands on and the dirty flag the settle takes.
.PHONY: test-plugin-geometry
test-plugin-geometry: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/plugin_geometry_test$(PLATFORM_EXE_SUFFIX) \
		plugin/test/plugin_geometry_test.c plugin/plugin_geometry.c $(LDFLAGS)
	./$(OBJ_DIR)/plugin_geometry_test$(PLATFORM_EXE_SUFFIX)

# The plugin window's row table, choice pool and build stamps: where a row
# goes, which row a model slot or a widget maps to, the custom rows that owe a
# present, how a choice list is split and cut, and when the page is still
# built for what the host reports. Links ToriMem for Create and Free.
.PHONY: test-plugin-panel
test-plugin-panel: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/plugin_panel_test$(PLATFORM_EXE_SUFFIX) \
		plugin/test/plugin_panel_test.c plugin/plugin_panel.c \
		ui/torirs_chrome_items.c ui/torirs_chrome_rail.c ui/uitree_debug_overlay.c $(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/plugin_panel_test$(PLATFORM_EXE_SUFFIX)

# The pending frame captures: the slot a request takes, the .png a bare name
# gets, a full table, and captures handed back once each in slot order.
.PHONY: test-plugin-screenshots
test-plugin-screenshots: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/plugin_screenshots_test$(PLATFORM_EXE_SUFFIX) \
		plugin/test/plugin_screenshots_test.c plugin/plugin_screenshots.c $(LDFLAGS)
	./$(OBJ_DIR)/plugin_screenshots_test$(PLATFORM_EXE_SUFFIX)

# What the boot handed the plugin host: the user plugins switch, the settings
# path, and the feature snapshot the first capture takes and no later one moves.
.PHONY: test-plugin-boot-config
test-plugin-boot-config: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/plugin_boot_config_test$(PLATFORM_EXE_SUFFIX) \
		plugin/test/plugin_boot_config_test.c plugin/plugin_boot_config.c $(LDFLAGS)
	./$(OBJ_DIR)/plugin_boot_config_test$(PLATFORM_EXE_SUFFIX)

# Feature behaviour resolved beyond the table: the lighting regimes after the
# [render:light] overrides, and who draws the mouseover line.
.PHONY: test-feature-facts
test-feature-facts: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/feature_facts_test$(PLATFORM_EXE_SUFFIX) \
		features/test/feature_facts_test.c features/feature_facts.c features/features.c $(LDFLAGS)
	./$(OBJ_DIR)/feature_facts_test$(PLATFORM_EXE_SUFFIX)

# The developer overlay: a created overlay is zeroed with the model-view
# camera reset, and the frame-time row reads milliseconds to two decimals or
# "--".
.PHONY: test-dev-overlay
test-dev-overlay: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/dev_overlay_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/dev_overlay_test.c ui/dev_overlay.c ui/uitree_debug_overlay.c editor/editor_preview_camera.c $(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/dev_overlay_test$(PLATFORM_EXE_SUFFIX)

# The map editor's app record: a new one is zeroed with the ghost reset and
# holds what it was given; the panel-state rules and the level mask.
.PHONY: test-map-editor-app
test-map-editor-app: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/map_editor_app_test$(PLATFORM_EXE_SUFFIX) \
		editor/test/map_editor_app_test.c editor/map_editor_app.c editor/map_editor_ghost.c \
		$(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/map_editor_app_test$(PLATFORM_EXE_SUFFIX)

# The hover-footprint outline's state: the env mode's seed and the toggle.
.PHONY: test-hover-footprint
test-hover-footprint: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/hover_footprint_test$(PLATFORM_EXE_SUFFIX) \
		editor/test/hover_footprint_test.c editor/hover_footprint.c $(LDFLAGS)
	./$(OBJ_DIR)/hover_footprint_test$(PLATFORM_EXE_SUFFIX)

# The aboard-view trace latch: a zeroed latch has traced the root view, and a
# view is a change once.
.PHONY: test-wev-aboard-trace
test-wev-aboard-trace: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/wev_aboard_trace_test$(PLATFORM_EXE_SUFFIX) \
		world/test/wev_aboard_trace_test.c world/wev_aboard_trace.c $(LDFLAGS)
	./$(OBJ_DIR)/wev_aboard_trace_test$(PLATFORM_EXE_SUFFIX)

# The developer projectile hotkey: the first press marks the source, a press
# elsewhere launches from it and clears it, a press on the source clears it.
# No world and no App.
.PHONY: test-proj-spawn-latch
test-proj-spawn-latch: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/proj_spawn_latch_test$(PLATFORM_EXE_SUFFIX) \
		world/test/proj_spawn_latch_test.c world/proj_spawn_latch.c $(LDFLAGS)
	./$(OBJ_DIR)/proj_spawn_latch_test$(PLATFORM_EXE_SUFFIX)

# The side-app registry: registration order is delivery order, a binding or
# a declaration naming an action nobody registered is reported, two bindings
# to one action each fire it (once per frame when both are down), a phase
# delivers only its own actions, and the free hooks run in reverse. Fake
# tools and a fake key predicate; no App.
.PHONY: test-side-app
test-side-app: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/side_app_test$(PLATFORM_EXE_SUFFIX) \
		$(TORIMEM_SRCS) sideapp/test/side_app_test.c sideapp/side_app.c $(LDFLAGS)
	./$(OBJ_DIR)/side_app_test$(PLATFORM_EXE_SUFFIX)

# The scripted camera's state and arithmetic: what each CAM_* packet sets and
# cancels, the 28 easing curves, the rate walk and its yaw seam, the timed
# moves and turns at a given cycle, the glide home, the shake's roll and
# the event ring the quest driver reads. Each wrong answer is a cutscene that
# still plays, framed somewhere else.
.PHONY: test-cam-script
test-cam-script: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/cam_script_test$(PLATFORM_EXE_SUFFIX) \
		render/test/cam_script_test.c render/cam_script.c $(LDFLAGS)
	./$(OBJ_DIR)/cam_script_test$(PLATFORM_EXE_SUFFIX)

# The camera a picture is drawn with: the still camera moved by the shake's roll,
# and the still camera left alone. A shake that never reached the picture looked
# like no shake at all for five months.
.PHONY: test-world-picture-camera
test-world-picture-camera: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/world_picture_camera_test$(PLATFORM_EXE_SUFFIX) \
		render/test/world_picture_camera_test.c render/world_picture_camera.c render/cam_script.c \
		render/world_camera_orbit.c $(LDFLAGS)
	./$(OBJ_DIR)/world_picture_camera_test$(PLATFORM_EXE_SUFFIX)

# The one event vocabulary and ring both clients keep (game/rs_event_ring.h):
# the Lua-visible names, stamp order, a re-poll from the returned serial, the
# real client's counted drops and refused stale cursor, the headless client's
# uncounted overwrite and its by-serial reads.
.PHONY: test-rs-event-ring
test-rs-event-ring: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_event_ring_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_event_ring_test.c game/rs_event_ring.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_event_ring_test$(PLATFORM_EXE_SUFFIX)

.PHONY: test-render-mode
test-render-mode: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/render_mode_test$(PLATFORM_EXE_SUFFIX) \
		render/test/render_mode_test.c render/render_mode.c $(LDFLAGS)
	./$(OBJ_DIR)/render_mode_test$(PLATFORM_EXE_SUFFIX)

.PHONY: test-painter-cull-bake
test-painter-cull-bake: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/painter_cull_bake_test$(PLATFORM_EXE_SUFFIX) \
		render/test/painter_cull_bake_test.c render/painter_cull_bake.c $(LDFLAGS)
	./$(OBJ_DIR)/painter_cull_bake_test$(PLATFORM_EXE_SUFFIX)

.PHONY: test-world-views
test-world-views: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/world_views_test$(PLATFORM_EXE_SUFFIX) \
		render/test/world_views_test.c render/world_views.c $(LDFLAGS)
	./$(OBJ_DIR)/world_views_test$(PLATFORM_EXE_SUFFIX)

# render/redraw_request.h: header-only.
.PHONY: test-redraw-request
test-redraw-request: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/redraw_request_test$(PLATFORM_EXE_SUFFIX) \
		render/test/redraw_request_test.c $(LDFLAGS)
	./$(OBJ_DIR)/redraw_request_test$(PLATFORM_EXE_SUFFIX)

# The CAM_SKYBOX slot: the old model draws until the new one is built, and
# wanting none drops it at once. Asking for the model is the assets table's.
.PHONY: test-skybox-slot
test-skybox-slot: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/skybox_slot_test$(PLATFORM_EXE_SUFFIX) \
		render/test/skybox_slot_test.c render/skybox_slot.c $(LDFLAGS)
	./$(OBJ_DIR)/skybox_slot_test$(PLATFORM_EXE_SUFFIX)

# The attached-graphic table: free entries are -1, a recycled element id is
# not a match, a full table grows, and a merge is rebuilt only when
# its slots or a drawn slot's frame changed.
.PHONY: test-entity-spotanim
test-entity-spotanim: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/entity_spotanim_test$(PLATFORM_EXE_SUFFIX) \
		$(TORIMEM_SRCS) engine/test/entity_spotanim_test.c engine/entity_spotanim.c $(LDFLAGS)
	./$(OBJ_DIR)/entity_spotanim_test$(PLATFORM_EXE_SUFFIX)

# The sailing helm's ids and the selected heading: shown for 30 client cycles
# from the send and not on the 30th, kept across a save and restore on another
# clock, and the arrows' scene elements. RevConfigRefs_Get is stubbed. (The arrow
# models are wanted through the assets table, which dedupes their loads.)
.PHONY: test-rs-sailing-hud
test-rs-sailing-hud: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_sailing_hud_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_sailing_hud_test.c game/rs_sailing_hud.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_sailing_hud_test$(PLATFORM_EXE_SUFFIX)

# The three tile-highlight refreshers' edges: every one fires once after a
# reset, -1 included, and each value changes on its own.
.PHONY: test-rs-tile-highlight-watch
test-rs-tile-highlight-watch: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_tile_highlight_watch_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_tile_highlight_watch_test.c game/rs_tile_highlight_watch.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_tile_highlight_watch_test$(PLATFORM_EXE_SUFFIX)

# The debug mouseover report's edge: the first ask after a reset reports, -1
# included, and after that only a changed signature does.
.PHONY: test-rs-mouseover-report
test-rs-mouseover-report: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_mouseover_report_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_mouseover_report_test.c game/rs_mouseover_report.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_mouseover_report_test$(PLATFORM_EXE_SUFFIX)

# The entity-info decoders' kept op lists: one allocation reused per slot, a
# borrow while it is lent gets a list of its own freed on release, and Free
# forgets both. rsprot_info_list_init is stubbed in the test.
.PHONY: test-entity-info-scratch
test-entity-info-scratch: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/entity_info_scratch_test$(PLATFORM_EXE_SUFFIX) \
		$(TORIMEM_SRCS) game/test/entity_info_scratch_test.c game/entity_info_scratch.c $(LDFLAGS)
	./$(OBJ_DIR)/entity_info_scratch_test$(PLATFORM_EXE_SUFFIX)

# The read both clients fill an entity-info op list with
# (EntityInfoScratch_Read): a legal crowded PLAYER_INFO (the server's own
# writer, 255 players entering view with a busy tick's blocks) and a crowded
# NPC_INFO need more than a default list; the read grows it, reads the packet
# again from the stream state before it, and hands back every op.
.PHONY: test-entity-info-read
test-entity-info-read: $(OBJ_DIR) $(RSPROT_INFO_OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/entity_info_read_test$(PLATFORM_EXE_SUFFIX) \
		$(TORIMEM_SRCS) game/test/entity_info_read_test.c game/entity_info_scratch.c \
		$(RSPROT_INFO_OBJS) -lm $(LDFLAGS)
	./$(OBJ_DIR)/entity_info_read_test$(PLATFORM_EXE_SUFFIX)

# A replay seek's chase: the tile it states until the world comes back, and
# the client cycles each chase tick charges -- whole on the first tick, then
# the gap less the cycles this client ran, never below zero. A wrong charge
# leaves every clientclock a script reads after the seek off by that much.
.PHONY: test-replay-chase
test-replay-chase: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/replay_chase_test$(PLATFORM_EXE_SUFFIX) \
		replay/test/replay_chase_test.c replay/replay_chase.c $(LDFLAGS)
	./$(OBJ_DIR)/replay_chase_test$(PLATFORM_EXE_SUFFIX)

# The picture that stands in for a world that is not there: copied once a
# teleport, drawn until the new world is, gone after it.
.PHONY: test-viewport-blank
test-viewport-blank: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/viewport_blank_test$(PLATFORM_EXE_SUFFIX) \
		render/test/viewport_blank_test.c render/viewport_blank.c $(LDFLAGS)
	./$(OBJ_DIR)/viewport_blank_test$(PLATFORM_EXE_SUFFIX)

# The settings save debounce shared by prefs and plugin settings: a change is
# written once it has been quiet for the settle, a later change moves the
# wait, a mark at cycle 0 reads as clean, and the shutdown flush takes what is
# pending. Too early is a rewrite per slider tick; never is a lost setting.
.PHONY: test-save-debounce
test-save-debounce: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_save_debounce_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_save_debounce_test.c game/rs_save_debounce.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_save_debounce_test$(PLATFORM_EXE_SUFFIX)

# Which committed frames render skip draws, and whether a skipped one can
# still be drawn late: the reasons to draw, owed draws counted in frames
# drawn, the hold, and the catch-up an uncommitted frame takes away. Each
# wrong answer is a run that differs from the same run with skip off.
.PHONY: test-render-skip
test-render-skip: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/render_skip_test$(PLATFORM_EXE_SUFFIX) \
		render/test/render_skip_test.c render/render_skip.c $(LDFLAGS)
	./$(OBJ_DIR)/render_skip_test$(PLATFORM_EXE_SUFFIX)

# The launch's renderer: a flag wins, then a saved pick the first window can
# be made for, then the lane's default (Android: the GPU painter, ES3 where the
# device reports it); a failed start walks ES3 -> ES2 -> Soft3D.
.PHONY: test-renderer-launch
test-renderer-launch: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/renderer_launch_test$(PLATFORM_EXE_SUFFIX) \
		render/test/renderer_launch_test.c render/renderer_launch.c $(LDFLAGS)
	./$(OBJ_DIR)/renderer_launch_test$(PLATFORM_EXE_SUFFIX)

# The frame loop's counters: the fixed-step accumulator (carry, clamp, the
# frame-locked pay and the refund), the fps window and the idle timer. A
# wrong accumulator runs the world faster or slower than the clock and says
# nothing.
# The game clock (docs/archive/2026-12/GAME_CLOCK.md): each source, speed moving WALL only, a
# continuous switch of source or speed, the hold, k and the world's rules.
.PHONY: test-game-clock
test-game-clock: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/game_clock_test$(PLATFORM_EXE_SUFFIX) \
		clock/test/game_clock_test.c clock/game_clock.c $(LDFLAGS)
	./$(OBJ_DIR)/game_clock_test$(PLATFORM_EXE_SUFFIX)

.PHONY: test-frame-clock
test-frame-clock: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/frame_clock_test$(PLATFORM_EXE_SUFFIX) \
		perf/test/frame_clock_test.c perf/frame_clock.c perf/frame_history.c $(LDFLAGS)
	./$(OBJ_DIR)/frame_clock_test$(PLATFORM_EXE_SUFFIX)

# The task pump's boot and busy-frame counts, and the pending flag the frame
# loop skips its sleep on.
.PHONY: test-boot-pump-stats
test-boot-pump-stats: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/boot_pump_stats_test$(PLATFORM_EXE_SUFFIX) \
		perf/test/boot_pump_stats_test.c perf/boot_pump_stats.c $(LDFLAGS)
	./$(OBJ_DIR)/boot_pump_stats_test$(PLATFORM_EXE_SUFFIX)

# What the loc editor is pointed at, and what moving it means. These are
# editing rules, so a wrong one is a map saved with the wrong thing in it: a
# move recorded from the tile it landed on replays as nothing, and a Reselect
# that reads the LIVE hover targets whatever the panel is sitting on top of,
# because reaching the menu row is what moved the cursor there.
.PHONY: test-loc-editor-selection
test-loc-editor-selection: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/loc_editor_selection_test$(PLATFORM_EXE_SUFFIX) \
		editor/test/loc_editor_selection_test.c editor/loc_editor_selection.c $(LDFLAGS) $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/loc_editor_selection_test$(PLATFORM_EXE_SUFFIX)

# Which regions of the world map are on screen, and in what order. The set
# failing leaves a map that ends in a hard line one region short of its own
# frame. The order failing leaves a map that fills in from the corner while the
# place the player is looking at stays blank -- the frame's bake and load
# allowance goes to whatever is visited first, so it has to be the centre.
.PHONY: test-worldmap-view
test-worldmap-view: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_worldmap_view_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_worldmap_view_test.c game/rs_worldmap_view.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_worldmap_view_test$(PLATFORM_EXE_SUFFIX)

# The world map surface's session state: when the heat image is drawn again,
# which presses the surface box owns, and a screen point turned back into the
# map position under it. A heat image held past a pan is drawn in the wrong
# place; a box edge off by one sends a press on the map's rim to the world.
.PHONY: test-worldmap-surface
test-worldmap-surface: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_worldmap_surface_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_worldmap_surface_test.c game/rs_worldmap_surface.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_worldmap_surface_test$(PLATFORM_EXE_SUFFIX)

# Getting from the title screen to the world, once. An automatic submit that
# fires twice reads as a server that keeps dropping you; a connect in the same
# tick as its submit reads as a client that ignored the click; and a link that
# has not been dialled yet sits in exactly the state a refused one does, so
# without the pending arm the session shows a login failure on the way to a
# login that succeeds. None of the three leaves anything in a log.
.PHONY: test-title-session
test-title-session: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_title_session_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_title_session_test.c game/rs_title_session.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_title_session_test$(PLATFORM_EXE_SUFFIX)

# The minimap's geometry: where a thing in the world lands on the map, and
# where on the ground a click on the map points. They are inverses at two
# different scales and they have to agree, which nothing on screen can tell
# you: a dot placed by one convention and a click resolved by another draws a
# map that looks right and walks you somewhere else.
.PHONY: test-minimap-view
test-minimap-view: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/minimap_view_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/minimap_view_test.c ui/minimap_view.c $(LDFLAGS)
	./$(OBJ_DIR)/minimap_view_test$(PLATFORM_EXE_SUFFIX)

# The mounts kept across an IF_OPENTOP for a top that is not the live root:
# the live tree's records win and always fit, a kept one no move claims stays,
# and a full table reports what it forgot. A record lost here is a sub that
# never reopens when its top returns.
.PHONY: test-uitree-kept-mounts
test-uitree-kept-mounts: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/uitree_kept_mounts_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/uitree_kept_mounts_test.c ui/uitree_kept_mounts.c $(LDFLAGS)
	./$(OBJ_DIR)/uitree_kept_mounts_test$(PLATFORM_EXE_SUFFIX)

# What the client keeps about its canvas scaling between the shell's reports:
# the window a setting change must wait for, the density default, the fixed
# window's stated layout and its readout, and the one-time restatement of the
# lane's window mode. How the settings combine is platform/client_scale.h's.
.PHONY: test-canvas-scale
test-canvas-scale: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/canvas_scale_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/canvas_scale_test.c ui/canvas_scale.c $(LDFLAGS)
	./$(OBJ_DIR)/canvas_scale_test$(PLATFORM_EXE_SUFFIX)

# The one-shot tree refresh async work raises and the frame takes: taken
# exactly once per raise, and looking does not take it. Taken twice, the tree
# reflows on a frame nothing changed; never taken, it stays laid out for the
# state before the work landed.
.PHONY: test-tree-refresh
test-tree-refresh: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/tree_refresh_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/tree_refresh_test.c ui/tree_refresh.c $(LDFLAGS)
	./$(OBJ_DIR)/tree_refresh_test$(PLATFORM_EXE_SUFFIX)

# When a press on an inventory slot becomes a drag. Two gates -- leave a dead
# ZONE, and stay down for a dead TIME -- and dropping either one misreads whole
# classes of gesture with nothing on screen to say so: without the zone a shaky
# trackpad swaps the items of anyone trying to eat one, and without the time a
# fast flick rearranges a bank mid-withdrawal. The ghost is deliberately not the
# promotion; tying it to one is what "items don't dim when the button is down"
# was.
.PHONY: test-inv-drag
test-inv-drag: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/inv_drag_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/inv_drag_test.c ui/inv_drag.c $(LDFLAGS)
	./$(OBJ_DIR)/inv_drag_test$(PLATFORM_EXE_SUFFIX)

# The "Use <item> with" and "Cast <spell> on" selections: arming one with the
# other clear, a clear that drops only the flag, and the spell's prompt text
# for classic and IF3 target buttons, cut to fit.
.PHONY: test-target-select
test-target-select: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/target_select_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/target_select_test.c ui/target_select.c $(LDFLAGS)
	./$(OBJ_DIR)/target_select_test$(PLATFORM_EXE_SUFFIX)

# The interface-model stores: one head per component that keeps its animation
# across an update, a removal that moves the last entry into the hole,
# player-model slots that keep their scene id when freed and are reused before
# the table grows, a checkpoint restore, and the local figure's
# changed-since-built test.
.PHONY: test-if-models
test-if-models: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/uitree_if_models_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		ui/test/uitree_if_models_test.c ui/uitree_if_models.c $(LDFLAGS)
	./$(OBJ_DIR)/uitree_if_models_test$(PLATFORM_EXE_SUFFIX)

# The ground family's parallel tasks (app/app_tasks_ground.c) on a zeroed App
# with a hand-fed cache and a fake assets loader. Ground stacks: a cold add is
# a row at once and lands its element when the model arrives; a warm add whose
# model will not build still keeps its row (G3); an OBJ_COUNT whose new variant
# is not resident loads it and re-points the element (G1); an OBJ_CUSTOMISE
# whose model is not resident loads it and re-applies (G2); a row picked up or
# replaced while it loads is left alone; a rebuild in progress is waited out.
# Widget icons a clientscript asks for: one task per cell, newest wins, none
# released in the tick it was asked in, at most twelve a logic tick -- per tick
# a frame ran, so the pass after a frame of N ticks releases twelve times N,
# and idle frames bank nothing -- the rest in their places in line, and a cell
# whose parts are still missing asks again after its back-off.
.PHONY: test-tasks-ground
test-tasks-ground: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/world -I$(SRC_DIR)/world/test \
		-o $(OBJ_DIR)/app_tasks_ground_test \
		app/test/app_tasks_ground_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/app_tasks_ground_test

# The interface-assets family's parallel tasks (app/app_tasks_if_assets.c) on a
# stack App with fake loaders: IF_SETOBJECT wants its count variant's chain
# (U1), an npc head its textures and a head task applies only to its own head
# (U2), and inventory icons are wanted when a slot changes, deduped, cancelled
# when the slot empties, and asked again after the back-off; one whose parts
# are resident is baked at once with no task, and a task's load is asked for
# when the task is made. Asserts on.
.PHONY: test-if-assets-tasks
test-if-assets-tasks: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/world -o $(OBJ_DIR)/if_assets_tasks_test$(PLATFORM_EXE_SUFFIX) \
		app/test/if_assets_tasks_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/if_assets_tasks_test$(PLATFORM_EXE_SUFFIX)

# The visual waits that left the main queue (app/app_tasks_mounts.c, the
# spawns, BODYTYPE, the loose head): each a parallel task, nothing waiting on
# the packet queue while its model is out, and cancelled by the close of what
# it was for. Asserts on.
.PHONY: test-tasks-mounts
test-tasks-mounts: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/world -o $(OBJ_DIR)/app_tasks_mounts_test$(PLATFORM_EXE_SUFFIX) \
		app/test/app_tasks_mounts_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/app_tasks_mounts_test$(PLATFORM_EXE_SUFFIX)

# Work that kept a tracker of its own, on the assets table and the pending
# index now: a player's body fetch (one listed task per distinct body), the
# npc multi-resolve's config reads, a client trigger's subject carried by its
# script (app/test/app_trackers_test.c).
.PHONY: test-app-trackers
test-app-trackers: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/world -o $(OBJ_DIR)/app_trackers_test$(PLATFORM_EXE_SUFFIX) \
		app/test/app_trackers_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/app_trackers_test$(PLATFORM_EXE_SUFFIX)

# Who has taken a part of this frame's input: keys by OSRS code, the frame as
# a whole and the pointer by chrome, each dropped on its own lifetime.
.PHONY: test-input-claims
test-input-claims: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/torirs_input_claims_test$(PLATFORM_EXE_SUFFIX) \
		input/test/torirs_input_claims_test.c input/torirs_input_claims.c $(LDFLAGS)
	./$(OBJ_DIR)/torirs_input_claims_test$(PLATFORM_EXE_SUFFIX)

# A finger's world tap held until the pick reaches its pixel: a mouse click and
# an answered touch run at once, an unanswered touch waits for its pick or the
# frame limit, and a new click replaces a held one.
.PHONY: test-world-tap
test-world-tap: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/torirs_world_tap_test$(PLATFORM_EXE_SUFFIX) \
		input/test/torirs_world_tap_test.c input/torirs_world_tap.c $(LDFLAGS)
	./$(OBJ_DIR)/torirs_world_tap_test$(PLATFORM_EXE_SUFFIX)

# The modifier keys latched once a frame for the move paths that run without
# the input: nothing held after a reset, Ctrl stored as 1 or 0, the latch
# holding until the next one, and the parked input frame reading back as parked.
.PHONY: test-frame-modifiers
test-frame-modifiers: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/torirs_frame_modifiers_test$(PLATFORM_EXE_SUFFIX) \
		input/test/torirs_frame_modifiers_test.c input/torirs_frame_modifiers.c $(LDFLAGS)
	./$(OBJ_DIR)/torirs_frame_modifiers_test$(PLATFORM_EXE_SUFFIX)

# The typed chat line: focus taken and dropped, the prompt that covers a
# closed cache line written from its lead-in, and the covered text handed back
# on opening only while the prompt is still shown.
.PHONY: test-chat-line
test-chat-line: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/chat_line_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/chat_line_test.c ui/chat_line.c $(LDFLAGS)
	./$(OBJ_DIR)/chat_line_test$(PLATFORM_EXE_SUFFIX)

# Where a settings popup goes beside the row that opened it. Obviously right
# until a row is near an edge, and then the popup is half off screen or sitting
# on the swatch being edited. Both pickers did this inline, identically, with
# two different numbers -- so neither could be checked.
.PHONY: test-uitree-popup-place
test-uitree-popup-place: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/uitree_popup_place_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/uitree_popup_place_test.c ui/uitree_popup_place.c $(LDFLAGS)
	./$(OBJ_DIR)/uitree_popup_place_test$(PLATFORM_EXE_SUFFIX)

# The ground-items overlay's dirty set. Its two ways in look the same and are
# not: overflowing a per-tile mark PROMOTES to a whole-scene walk, while
# overflowing the walk's own append merely STOPS -- promoting there would
# restart the walk that is running and a busy scene would never finish one.
.PHONY: test-ground-items-dirty
test-ground-items-dirty: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/ground_items_dirty_test$(PLATFORM_EXE_SUFFIX) \
		game/test/rs_ground_items_dirty_test.c game/rs_ground_items_dirty.c $(LDFLAGS)
	./$(OBJ_DIR)/ground_items_dirty_test$(PLATFORM_EXE_SUFFIX)

# The assets table (engine/asset_requests.h), on fake loaders: one load for
# many waiters, an awaiting task and wanting entries sharing a load, and every
# policy of the one table (give up after N, back off forever, remember a
# failure; land late, land shortened, drop after a deadline; newest replaces;
# land one or all), plus the cases of the trackers it replaced.
.PHONY: test-asset-requests
test-asset-requests: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/asset_requests_test$(PLATFORM_EXE_SUFFIX) \
		$(TORIMEM_SRCS) engine/test/asset_requests_test.c engine/asset_requests.c $(LDFLAGS)
	./$(OBJ_DIR)/asset_requests_test$(PLATFORM_EXE_SUFFIX)

# Who has the keyboard. Every hotkey asks this, and the failure is always a
# text input the rule does not know about leaving the hotkeys live underneath
# it -- four times so far, each looking like a different bug. States which
# sources count, and pins the two traps: stale chat flags on a lane with no
# chat line, and the interface varc whose UNSET value is -1.
.PHONY: test-uitree-keyboard-owner
test-uitree-keyboard-owner: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/uitree_keyboard_owner_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/uitree_keyboard_owner_test.c ui/uitree_keyboard_owner.c $(LDFLAGS)
	./$(OBJ_DIR)/uitree_keyboard_owner_test$(PLATFORM_EXE_SUFFIX)

# Drag to pan the world map. The pan is anchored to where the view was at the
# grab, not accumulated -- accumulating truncates the sub-tile remainder every
# frame and the map slides out from under the pointer over a long drag. Also
# the click/drag split, and the map's own chrome keeping its clicks.
.PHONY: test-worldmap-drag
test-worldmap-drag: $(OBJ_DIR) $(OBJ_DIR)/hmap.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/worldmap_drag_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		game/test/rs_worldmap_drag_test.c game/rs_worldmap_drag.c game/rs_worldmap.c \
		engine/cache_provider.c engine/cache_provider_obj_index.c engine/torirs_lru.c engine/torirs_worldmap_from_rscache.c \
		$(OBJ_DIR)/hmap.o $(LDFLAGS)
	./$(OBJ_DIR)/worldmap_drag_test$(PLATFORM_EXE_SUFFIX)

# CACHE_INVALIDATE for the loc/npc/obj config groups: the provider drops the
# kind's records (retired, not freed), tells the IO layer's hook, and the dat2
# split-group LRU drops the group (docs/serverpack.md "The hot-reload contract").
.PHONY: test-cache-provider-invalidate
test-cache-provider-invalidate: $(OBJ_DIR) $(OBJ_DIR)/hmap.o $(OBJ_DIR)/rscache_unity.o \
		$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cache_provider_invalidate_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		engine/test/cache_provider_invalidate_test.c engine/cache_provider.c engine/cache_provider_obj_index.c engine/torirs_lru.c \
		$(CFGSTORE_SRCS) \
		engine/torirs_types.c engine/torirs_location_from_rscache.c \
		engine/torirs_npctype_from_rscache.c engine/torirs_worldmap_from_rscache.c \
		engine/dat2/dat2_group_cache.c engine/torirs_db.c engine/torirs_component_hook.c \
		cs2vm2/cs2vm2_script.c cs2vm2/cs2vm2_jit.c cs2vm2/cs2vm2_callee.c cs2vm2/cs2vm2_runtime.c cs2vm2/cs2vm2_profiling.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(OBJ_DIR)/hmap.o $(LDFLAGS)
	./$(OBJ_DIR)/cache_provider_invalidate_test$(PLATFORM_EXE_SUFFIX)

# The provider's objtype index and the per-item icon memo across every event
# that can invalidate them (engine/cache_provider_obj_index.h,
# engine/obj_icon_memo.h).
.PHONY: test-cache-provider-obj-index
test-cache-provider-obj-index: $(OBJ_DIR) $(OBJ_DIR)/hmap.o $(OBJ_DIR)/rscache_unity.o \
		$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/obj_index_memo_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		engine/test/obj_index_memo_test.c engine/cache_provider.c engine/cache_provider_obj_index.c engine/torirs_lru.c \
		$(CFGSTORE_SRCS) \
		engine/obj_icon_memo.c \
		engine/torirs_types.c engine/torirs_location_from_rscache.c \
		engine/torirs_npctype_from_rscache.c engine/torirs_worldmap_from_rscache.c \
		engine/dat2/dat2_group_cache.c engine/torirs_db.c engine/torirs_component_hook.c \
		cs2vm2/cs2vm2_script.c cs2vm2/cs2vm2_jit.c cs2vm2/cs2vm2_callee.c cs2vm2/cs2vm2_runtime.c cs2vm2/cs2vm2_profiling.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(OBJ_DIR)/hmap.o $(LDFLAGS)
	./$(OBJ_DIR)/obj_index_memo_test$(PLATFORM_EXE_SUFFIX)

# CfgStore (cfgstore/cfgstore.h): the resident config store CS2 value ops
# read. The test checks every id and field of the configured cache against the
# rscache decoders with the reference's rules on top; the benchmark prints its
# bytes, build time and per-lookup time against the provider's resident path.
#   make -C src test-cfgstore  [CFGSTORE_CACHE=<dat2 dir>]
#   make -C src bench-cfgstore [CFGSTORE_CACHE=<dat2 dir>] [CFGSTORE_TRACE=<cfgprobe trace>]
CFGSTORE_SRCS = cfgstore/cfgstore.c cfgstore/cfgstore_build.c cfgstore/cfgstore_disk.c
CFGSTORE_CACHE ?= ../cache.$(OSRS_REV)
CFGSTORE_LIBS = $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o

.PHONY: test-cfgstore
test-cfgstore: $(OBJ_DIR) $(CFGSTORE_LIBS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cfgstore_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		$(CFGSTORE_SRCS) cfgstore/test/cfgstore_test.c $(CFGSTORE_LIBS) $(LDFLAGS)
	./$(OBJ_DIR)/cfgstore_test$(PLATFORM_EXE_SUFFIX) $(CFGSTORE_CACHE)

# The stepped unpacker (rscache's unpack.h): containers made there, then every group
# of the caches named, each split over UNPACK_PARTS processes.
#   make -C src test-unpack [WRW_ROOT=<dir of the caches>] [UNPACK_CACHES="cache.osrs243"]
UNPACK_CACHES ?= cache.osrs243
UNPACK_PARTS ?= 8
.PHONY: test-unpack
test-unpack: $(OBJ_DIR) $(CFGSTORE_LIBS)
	$(CC) $(CFLAGS) -I$(RSCACHE_DIR)/test -o $(OBJ_DIR)/unpack_test$(PLATFORM_EXE_SUFFIX) \
		$(RSCACHE_DIR)/test/test_unpack.c $(CFGSTORE_LIBS) $(LDFLAGS)
	./$(OBJ_DIR)/unpack_test$(PLATFORM_EXE_SUFFIX) 2> $(OBJ_DIR)/unpack_test.err
	@for cache in $(UNPACK_CACHES); do \
		pids=""; part=0; \
		while [ $$part -lt $(UNPACK_PARTS) ]; do \
			./$(OBJ_DIR)/unpack_test$(PLATFORM_EXE_SUFFIX) $(WRW_ROOT)/$$cache $$part $(UNPACK_PARTS) \
				2>> $(OBJ_DIR)/unpack_test.err & \
			pids="$$pids $$!"; part=$$((part + 1)); \
		done; \
		for pid in $$pids; do wait $$pid || exit 1; done; \
	done

# The boot's gather of the store's containers (engine/dat2/
# task_dat2_cfgstore_gather.c): it waits for reads the producer holds back (a
# JS5 server not up yet) and then hands over the same containers; with no
# config reference table, or one without a group the store needs, it stops the
# process naming the table, in a release build too.
#   make -C src test-cfgstore-gather [OSRS_REV=osrs243]
.PHONY: test-cfgstore-gather
test-cfgstore-gather: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cfgstore_gather_test$(PLATFORM_EXE_SUFFIX) \
		engine/dat2/test/cfgstore_gather_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cfgstore_gather_test$(PLATFORM_EXE_SUFFIX) $(CFGSTORE_CACHE) $(OSRS_REV)

.PHONY: bench-cfgstore
bench-cfgstore: $(OBJ_DIR) $(CFGSTORE_LIBS) $(OBJ_DIR)/hmap.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cfgstore_bench$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		$(CFGSTORE_SRCS) cfgstore/test/cfgstore_bench.c \
		engine/cache_provider.c engine/cache_provider_obj_index.c engine/obj_icon_memo.c \
		engine/torirs_types.c engine/torirs_location_from_rscache.c engine/torirs_npctype_from_rscache.c \
		engine/torirs_worldmap_from_rscache.c engine/torirs_objtype_from_rscache.c \
		engine/torirs_enum_from_rscache.c engine/torirs_struct_from_rscache.c \
		engine/torirs_paramtype_from_rscache.c engine/dat2/dat2_group_cache.c engine/torirs_db.c \
		engine/torirs_component_hook.c cs2vm2/cs2vm2_script.c cs2vm2/cs2vm2_jit.c cs2vm2/cs2vm2_callee.c cs2vm2/cs2vm2_runtime.c \
		cs2vm2/cs2vm2_profiling.c $(CFGSTORE_LIBS) $(OBJ_DIR)/hmap.o $(LDFLAGS)
	./$(OBJ_DIR)/cfgstore_bench$(PLATFORM_EXE_SUFFIX) $(CFGSTORE_CACHE) $(CFGSTORE_TRACE)

# The store's build and lookups in WebAssembly, on the same bytes as natively.
#   make -C src cfgstore-bundle CFGSTORE_BUNDLE=<out> [CFGSTORE_CACHE=..] [CFGSTORE_TRACE=..]
#   make -C src wasm-bench-cfgstore CFGSTORE_BUNDLE=<bundle>
# then open $(OBJ_DIR)/cfgstore_wasm/cfgstore_wasm_bench.html in a browser
# (served over http); its console prints the numbers. The native run of the
# same program: ./$(OBJ_DIR)/cfgstore_wasm_bench run <bundle>.
CFGSTORE_WASM_SRCS = $(TORIMEM_SRCS) $(CFGSTORE_SRCS) cfgstore/test/cfgstore_wasm_bench.c \
		$(RSCACHE_DIR)/rscache_unity.c $(REPO_ROOT)/3rd/bzip/bzip.c $(REPO_ROOT)/3rd/bzip/bzip_encode.c \
		$(REPO_ROOT)/3rd/miniz/miniz.c $(REPO_ROOT)/3rd/xteas/xteas.c
CFGSTORE_WASM_INC = -I. -I$(REPO_ROOT) -I$(RSCACHE_DIR)/include -I$(RSCACHE_DIR)/src -I$(REPO_ROOT)/3rd \
		-I$(REPO_ROOT)/3rd/bzip -I$(REPO_ROOT)/3rd/miniz -I$(REPO_ROOT)/3rd/xteas

.PHONY: cfgstore-bundle wasm-bench-cfgstore
$(OBJ_DIR)/cfgstore_wasm_bench$(PLATFORM_EXE_SUFFIX): $(CFGSTORE_WASM_SRCS) | $(OBJ_DIR)
	cc -std=c11 -O3 -DNDEBUG -w $(CFGSTORE_WASM_INC) -o $@ $(CFGSTORE_WASM_SRCS) -lm

cfgstore-bundle: $(OBJ_DIR)/cfgstore_wasm_bench$(PLATFORM_EXE_SUFFIX)
	./$(OBJ_DIR)/cfgstore_wasm_bench$(PLATFORM_EXE_SUFFIX) write $(CFGSTORE_CACHE) $(CFGSTORE_BUNDLE) $(CFGSTORE_TRACE)

wasm-bench-cfgstore: $(OBJ_DIR)/cfgstore_wasm_bench$(PLATFORM_EXE_SUFFIX)
	mkdir -p $(OBJ_DIR)/cfgstore_wasm
	emcc -std=c11 -O3 -DNDEBUG -msimd128 -msse4.1 -w $(CFGSTORE_WASM_INC) -sALLOW_MEMORY_GROWTH=1 \
		-sINITIAL_MEMORY=268435456 --preload-file $(CFGSTORE_BUNDLE)@/cfgstore.bundle \
		-o $(OBJ_DIR)/cfgstore_wasm/cfgstore_wasm_bench.html $(CFGSTORE_WASM_SRCS)

# The server's IF_SETEVENTS store: the arming gate for every click. Its failure
# mode always looks like a different bug -- the interface renders, the
# right-click row is there (it comes from the cache), and the click does
# nothing. Covers all five overlap shapes and the dynamic-child addressing.
.PHONY: test-uitree-if-events
test-uitree-if-events: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/uitree_if_events_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		ui/test/uitree_if_events_test.c ui/uitree_if_events.c ui/uitree.c \
		$(LDFLAGS)
	./$(OBJ_DIR)/uitree_if_events_test$(PLATFORM_EXE_SUFFIX)

# The lifetime-group allocator: every kind, marks, pools, scopes, moves and the
# reset walk, plus death cases that must ABORT. Run with arenas on and off; the
# lifetimes must not change between the two. Built twice, whatever OPT says:
# the arena walk is a debug (and strict, and arenas-off) check, so the release
# build -- which must NOT walk -- is a mode of its own, and so is strict on it.
.PHONY: test-torimem
test-torimem: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -o $(OBJ_DIR)/torirs_mem_test$(PLATFORM_EXE_SUFFIX) \
		mem/test/torirs_mem_test.c $(TORIMEM_SRCS) $(LDFLAGS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -DNDEBUG -o $(OBJ_DIR)/torirs_mem_test_rel$(PLATFORM_EXE_SUFFIX) \
		mem/test/torirs_mem_test.c $(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/torirs_mem_test$(PLATFORM_EXE_SUFFIX)
	TORIRS_ARENAS=off ./$(OBJ_DIR)/torirs_mem_test$(PLATFORM_EXE_SUFFIX)
	TORIRS_MEM_SITES=1 ./$(OBJ_DIR)/torirs_mem_test$(PLATFORM_EXE_SUFFIX)
	./$(OBJ_DIR)/torirs_mem_test_rel$(PLATFORM_EXE_SUFFIX)
	TORIRS_MEM_STRICT=1 ./$(OBJ_DIR)/torirs_mem_test_rel$(PLATFORM_EXE_SUFFIX)
	TORIRS_ARENAS=off ./$(OBJ_DIR)/torirs_mem_test_rel$(PLATFORM_EXE_SUFFIX)

# The lifetime-group gates (src/mem/torirs_mem.h). Together they keep the
# migration moving one way: no new bare allocation, no unlisted group end, and
# no rule that links group code without the core.
.PHONY: check-torimem check-bare-alloc check-group-ends check-torimem-links
# 3rd/hmap's own suite. Asserts on in every flavour: the iteration checks are
# asserts, and an NDEBUG build would pass a walk that skips slot 0.
test-hmap: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -I$(REPO_ROOT)/3rd/hmap -o $(OBJ_DIR)/hmap_test \
		$(REPO_ROOT)/3rd/hmap/hmap_test.c
	./$(OBJ_DIR)/hmap_test

check-torimem: test-torimem check-bare-alloc check-group-ends check-torimem-links
check-bare-alloc:
	python3 $(REPO_ROOT)/tools/torimem/check_bare_alloc.py
check-group-ends:
	python3 $(REPO_ROOT)/tools/torimem/check_group_ends.py
check-torimem-links:
	python3 $(REPO_ROOT)/tools/torimem/check_links.py $(PLATFORM_OBJ_BASE)

# The runtime knobs that carry a value. Every way of getting one of these
# grammars wrong is silent: the wrong spawn id, half a world meshed, a mirrored
# scene. States what each accepts and, more usefully, what it must refuse.
.PHONY: test-env-values
test-env-values: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/env_values_test$(PLATFORM_EXE_SUFFIX) \
		test/env_values_test.c torirs_env_values.c $(LDFLAGS)
	./$(OBJ_DIR)/env_values_test$(PLATFORM_EXE_SUFFIX)

# World's seq table and the sync that fills it from the scene. The defaults decide
# whether a not-yet-loaded track freezes and waits or races; and the loop length
# is sum(delay) + 1, not sum(delay + 1) -- the difference is a spotanim that
# plays, freezes in its base pose, and only then disappears.
.PHONY: test-world-seq-source
test-world-seq-source: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/hmap.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/world_seq_source_test $(TORIMEM_SRCS) \
		engine/test/world_seq_source_toridraw_test.c engine/world_seq_source_toridraw.c \
		engine/cache_provider.c engine/cache_provider_obj_index.c engine/torirs_lru.c world/world.c world/entity_pathing.c world/entity_pool.c \
		world/world_entity.c world/map/collision_map.c world/map/heightmap.c world/map/minimap.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/hmap.o
	./$(OBJ_DIR)/world_seq_source_test

# A plugin-authored mesh: the two halves grow independently and keep what was
# written across every reallocation, and the model built from one is a COPY --
# re-authoring the mesh must not reach into a model already standing on it.
.PHONY: test-plugin-mesh
test-plugin-mesh: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/plugin_mesh_test $(TORIMEM_SRCS) \
		plugin/test/plugin_mesh_test.c plugin/torirs_plugin_mesh.c \
		$(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/plugin_mesh_test

# The retained tree's compare-before-bump signatures. The retain mechanism
# rests on "a value changed => the word changed", and a signature that misses a
# change leaves a stale descriptor on screen without anything looking wrong.
.PHONY: test-uitree-input-signature
test-uitree-input-signature: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/uitree_input_signature_test$(PLATFORM_EXE_SUFFIX) \
		ui/test/uitree_input_signature_test.c $(LDFLAGS)
	./$(OBJ_DIR)/uitree_input_signature_test$(PLATFORM_EXE_SUFFIX)

# What a retained frame still has to present: the box is the union and clamps
# onto the canvas, a box that IS the canvas is dropped, rects fold when they
# touch, and overflowing four poisons the list rather than truncating it.
.PHONY: test-damage-region
test-damage-region: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/damage_region_test$(PLATFORM_EXE_SUFFIX) \
		render/test/damage_region_test.c render/torirs_damage_region.c $(LDFLAGS)
	./$(OBJ_DIR)/damage_region_test$(PLATFORM_EXE_SUFFIX)

# The scripted capture camera (TORIRS_WEDGE_CAM_PATH): a route parses whole or
# not at all, the three wrap modes behave at the seam, yaw takes the short way
# round, and both angles come back inside [0,2048) even out of a spline.
.PHONY: test-wedge-camera-path
test-wedge-camera-path: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/wedge_camera_path_test$(PLATFORM_EXE_SUFFIX) \
		render/test/wedge_camera_path_test.c render/torirs_wedge_camera_path.c $(LDFLAGS)
	./$(OBJ_DIR)/wedge_camera_path_test$(PLATFORM_EXE_SUFFIX)

# Client scaling: the layout, render and output sizes every lane presents with.
.PHONY: test-client-scale
test-client-scale: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/client_scale_test$(PLATFORM_EXE_SUFFIX) \
		platform/test/client_scale_test.c $(LDFLAGS)
	./$(OBJ_DIR)/client_scale_test$(PLATFORM_EXE_SUFFIX)

# The launch service of the embedded IO server (raid seam37,
# platform/launch_sessions.h): the session table under a fake spawner and a
# fake clock (open/spawn/status, the member env, one process group, a leader
# that exits, a heartbeat that stops, a member exit, close then kill, the
# host's exit, tokens, peers), then one REAL spawn whose fake leader is
# SIGKILLed and whose member must be gone within 15 s. POSIX only.
.PHONY: test-launch-sessions
test-launch-sessions: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/launch_sessions_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		platform/launch_sessions.c platform/test/launch_sessions_test.c $(LDFLAGS)
	./$(OBJ_DIR)/launch_sessions_test$(PLATFORM_EXE_SUFFIX)

.PHONY: test-pacer
test-pacer: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/pacer_test$(PLATFORM_EXE_SUFFIX) \
		test/pacer_test.c pacer.c $(LDFLAGS)
	./$(OBJ_DIR)/pacer_test$(PLATFORM_EXE_SUFFIX)

# The shared frame loop through a fake lane (platform/test/loop_lane_test.c):
# no surface for N frames on a retained and a software lane against a real
# scene queue (platform/surface_plan.h); a Windows lane's sleeps on a fake
# clock (platform/sleep_plan.h); a lane that stops calling the loop for 2 s.
test-loop-lane: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/loop_lane_test$(PLATFORM_EXE_SUFFIX) \
		platform/test/loop_lane_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/loop_lane_test$(PLATFORM_EXE_SUFFIX)

.PHONY: test-cs2-host-request-kinds
test-cs2-host-request-kinds: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_host_request_kinds_test \
		cs2vm2/test/host_request_kinds_test.c cs2vm2/cs2_opcode_meta.c $(LDFLAGS)
	./$(OBJ_DIR)/cs2_host_request_kinds_test

.PHONY: test-cs2-host-request-producers
test-cs2-host-request-producers: $(OBJ_DIR) $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_host_request_producers_test $(TORIMEM_SRCS) \
		cs2vm2/test/host_request_producers_test.c \
		cs2vm2/cs2vm2.c cs2vm2/cs2vm2_strpool.c cs2vm2/cs2_opcode_meta.c \
		cs2vm2/cs2vm2_script.c cs2vm2/cs2vm2_jit.c cs2vm2/cs2vm2_callee.c cs2vm2/cs2vm2_runtime.c cs2vm2/cs2vm2_profiling.c $(LDFLAGS)
	$(PLUGIN_TEST_ENV) ./$(OBJ_DIR)/cs2_host_request_producers_test

.PHONY: test-cs2-array-fill
test-cs2-array-fill: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_array_fill_test $(TORIMEM_SRCS) \
		cs2vm2/test/array_fill_test.c \
		cs2vm2/cs2vm2.c cs2vm2/cs2vm2_strpool.c cs2vm2/cs2_opcode_meta.c \
		cs2vm2/cs2vm2_script.c cs2vm2/cs2vm2_jit.c cs2vm2/cs2vm2_callee.c cs2vm2/cs2vm2_runtime.c cs2vm2/cs2vm2_profiling.c $(LDFLAGS)
	./$(OBJ_DIR)/cs2_array_fill_test

.PHONY: test-cs2-worldentity-limit
test-cs2-worldentity-limit: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -o $(OBJ_DIR)/cs2_worldentity_limit_test \
		cs2vm2/test/worldentity_limit_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_worldentity_limit_test

# PngDecode in steps gives the one-call decode's pixels at any budget
# (engine/test/png_decode_steps_test.c).
.PHONY: test-png-decode-steps
test-png-decode-steps: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/png_decode_steps_test \
		engine/test/png_decode_steps_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/png_decode_steps_test

# The world map while its composite half loads: every op's answer through the
# real host, that none waits, the loading bar (game/test/rs_worldmap_loading_test.c).
.PHONY: test-worldmap-loading
test-worldmap-loading: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_worldmap_loading_test \
		game/test/rs_worldmap_loading_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/rs_worldmap_loading_test

.PHONY: test-cs2-sailing-settings
test-cs2-sailing-settings: $(OBJ_DIR) $(OBJS_NO_MAIN)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -o $(OBJ_DIR)/cs2_sailing_settings_test \
		cs2vm2/test/sailing_settings_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cs2_sailing_settings_test

.PHONY: test-cs2-array-bounds
test-cs2-array-bounds: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_array_bounds_test $(TORIMEM_SRCS) \
		cs2vm2/test/array_bounds_test.c \
		cs2vm2/cs2vm2.c cs2vm2/cs2vm2_strpool.c cs2vm2/cs2_opcode_meta.c \
		cs2vm2/cs2vm2_script.c cs2vm2/cs2vm2_jit.c cs2vm2/cs2vm2_callee.c cs2vm2/cs2vm2_runtime.c cs2vm2/cs2vm2_profiling.c $(LDFLAGS)
	./$(OBJ_DIR)/cs2_array_bounds_test

.PHONY: test-cs2-vm-pool
test-cs2-vm-pool: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_vm_pool_test $(TORIMEM_SRCS) \
		cs2vm2/test/vm_pool_test.c \
		cs2vm2/cs2vm2.c cs2vm2/cs2vm2_strpool.c cs2vm2/cs2_opcode_meta.c \
		cs2vm2/cs2vm2_script.c cs2vm2/cs2vm2_jit.c cs2vm2/cs2vm2_callee.c cs2vm2/cs2vm2_runtime.c cs2vm2/cs2vm2_profiling.c $(LDFLAGS)
	./$(OBJ_DIR)/cs2_vm_pool_test

# Two clients on two threads, each on its own runtime (cs2vm2/cs2vm2_runtime.h):
# what each answers beside the other is what it answers alone. The VM alone, no
# host; `-tsan` runs it under ThreadSanitizer.
CS2_VM_ALONE_SRCS := $(TORIMEM_SRCS) cs2vm2/cs2vm2.c cs2vm2/cs2vm2_strpool.c cs2vm2/cs2_opcode_meta.c \
	cs2vm2/cs2vm2_script.c cs2vm2/cs2vm2_jit.c cs2vm2/cs2vm2_callee.c cs2vm2/cs2vm2_runtime.c \
	cs2vm2/cs2vm2_profiling.c
.PHONY: test-cs2-two-clients
test-cs2-two-clients: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/cs2_two_clients_test \
		cs2vm2/test/two_clients_test.c $(CS2_VM_ALONE_SRCS) $(LDFLAGS) -lpthread
	./$(OBJ_DIR)/cs2_two_clients_test

# The CS2 load-time jit, VM side (docs/archive/2026-11/CS2_JIT.md section 6): the VM alone,
# as test-cs2-vm-pool links it, plus the script and jit sources. Every case
# runs a script twice, without and with an overlay, and compares all a run
# shows. test-cs2-jit runs the four; test-cs2-jit-blob is the one to run
# under ENABLE_ASAN=1 too (it fuzzes the validator).
CS2_JIT_TEST_SRCS = $(TORIMEM_SRCS) cs2vm2/cs2vm2.c cs2vm2/cs2vm2_strpool.c \
	cs2vm2/cs2_opcode_meta.c cs2vm2/cs2vm2_script.c cs2vm2/cs2vm2_jit.c cs2vm2/cs2vm2_callee.c cs2vm2/cs2vm2_runtime.c cs2vm2/cs2vm2_profiling.c
# Not $(LDFLAGS): the VM needs no SDL, and an ASan binary that loads SDL2 on
# macOS stops in SDL's library initializer behind a modal error dialog.
CS2_JIT_TEST_LDFLAGS = $(filter -fsanitize=%,$(LDFLAGS)) -lm
.PHONY: test-cs2-jit test-cs2-jit-shapes test-cs2-jit-limits test-cs2-jit-blob test-cs2-jit-strings
test-cs2-jit: test-cs2-jit-shapes test-cs2-jit-limits test-cs2-jit-blob test-cs2-jit-strings

test-cs2-jit-shapes: $(OBJ_DIR) $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_jit_shapes_test$(PLATFORM_EXE_SUFFIX) \
		cs2vm2/test/jit_shapes_test.c $(CS2_JIT_TEST_SRCS) $(CS2_JIT_TEST_LDFLAGS)
	$(PLUGIN_TEST_ENV) ./$(OBJ_DIR)/cs2_jit_shapes_test$(PLATFORM_EXE_SUFFIX) > $(OBJ_DIR)/cs2_jit_shapes_test.log 2>&1 \
		|| (grep -E "FAIL|Assert|assert" $(OBJ_DIR)/cs2_jit_shapes_test.log | head -40; tail -3 $(OBJ_DIR)/cs2_jit_shapes_test.log; exit 1)
	@tail -1 $(OBJ_DIR)/cs2_jit_shapes_test.log

test-cs2-jit-limits: $(OBJ_DIR) $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_jit_limits_test$(PLATFORM_EXE_SUFFIX) \
		cs2vm2/test/jit_limits_test.c $(CS2_JIT_TEST_SRCS) $(CS2_JIT_TEST_LDFLAGS)
	$(PLUGIN_TEST_ENV) ./$(OBJ_DIR)/cs2_jit_limits_test$(PLATFORM_EXE_SUFFIX) > $(OBJ_DIR)/cs2_jit_limits_test.log 2>&1 \
		|| (grep -E "FAIL|Assert|assert" $(OBJ_DIR)/cs2_jit_limits_test.log | head -40; tail -3 $(OBJ_DIR)/cs2_jit_limits_test.log; exit 1)
	@tail -1 $(OBJ_DIR)/cs2_jit_limits_test.log

test-cs2-jit-blob: $(OBJ_DIR) $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_jit_blob_test$(PLATFORM_EXE_SUFFIX) \
		cs2vm2/test/jit_blob_test.c $(CS2_JIT_TEST_SRCS) $(CS2_JIT_TEST_LDFLAGS)
	$(PLUGIN_TEST_ENV) ./$(OBJ_DIR)/cs2_jit_blob_test$(PLATFORM_EXE_SUFFIX) > $(OBJ_DIR)/cs2_jit_blob_test.log 2>&1 \
		|| (grep -E "FAIL|Assert|assert|ERROR" $(OBJ_DIR)/cs2_jit_blob_test.log | head -40; tail -3 $(OBJ_DIR)/cs2_jit_blob_test.log; exit 1)
	@tail -1 $(OBJ_DIR)/cs2_jit_blob_test.log

test-cs2-jit-strings: $(OBJ_DIR) $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_jit_strings_test$(PLATFORM_EXE_SUFFIX) \
		cs2vm2/test/jit_strings_test.c $(CS2_JIT_TEST_SRCS) $(CS2_JIT_TEST_LDFLAGS)
	$(PLUGIN_TEST_ENV) ./$(OBJ_DIR)/cs2_jit_strings_test$(PLATFORM_EXE_SUFFIX) > $(OBJ_DIR)/cs2_jit_strings_test.log 2>&1 \
		|| (grep -E "FAIL|Assert|assert" $(OBJ_DIR)/cs2_jit_strings_test.log | head -40; tail -3 $(OBJ_DIR)/cs2_jit_strings_test.log; exit 1)
	@tail -1 $(OBJ_DIR)/cs2_jit_strings_test.log

# The one-step client script decoder (engine/cs2_script_decode.h) against the
# cache library's, over every script of the caches on this machine, and over
# corrupted ones. Linked with what it may depend on and nothing else, so a
# reach into the engine is an unresolved symbol. Run it under ENABLE_ASAN=1 too.
.PHONY: test-cs2-script-decode
test-cs2-script-decode: $(OBJ_DIR) $(ASAN_DYLD_SHIM) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs2_script_decode_test$(PLATFORM_EXE_SUFFIX) \
		engine/test/cs2_script_decode_test.c engine/cs2_script_decode.c engine/cs2vm2_script_from_rscache.c \
		$(CS2_JIT_TEST_SRCS) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(CS2_JIT_TEST_LDFLAGS)
	$(PLUGIN_TEST_ENV) ./$(OBJ_DIR)/cs2_script_decode_test$(PLATFORM_EXE_SUFFIX) $(REPO_ROOT)

# The CS2 jit's platform cache, host and platform side (docs/archive/2026-11/CS2_JIT.md
# section 6). test-cs2-jit-cache: the pack state machine with in-memory packs,
# no IO. test-platform-derived-io: the desktop executor's derived records on
# a scratch directory under $(OBJ_DIR). test-cs2-jit-pack-tasks: both pack
# tasks on role-less runners over that executor, across several "boots" (a
# second session attaches from the pack written by the first; stale, corrupt
# and other-version packs and entries are misses that the next store
# replaces).
CS2_JIT_HOST_IO_DEFS = -DTORIRS_PLATFORM_X_IO_NO_JS5=1 -DTORIRS_PLATFORM_X_IO_NO_ONDEMAND=1 \
	-DTORIRS_PLATFORM_X_IO_NO_LAUNCH=1
CS2_JIT_HOST_IO_SRCS = platform/platform_x_io.c platform/platform_map_keys.c platform/platform_x_http.c \
	platform/sockstream.c platform/platform_mdns.c
CS2_JIT_HOST_IO_OBJS = $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
	$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
.PHONY: test-cs2-jit-host test-cs2-jit-cache test-platform-derived-io test-cs2-jit-pack-tasks
test-cs2-jit-host: test-cs2-jit-cache test-platform-derived-io test-cs2-jit-pack-tasks

test-cs2-jit-cache: $(OBJ_DIR) $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/cs2_jit_cache_test$(PLATFORM_EXE_SUFFIX) \
		engine/test/cs2_jit_cache_test.c engine/cs2_jit_cache.c $(CS2_JIT_TEST_SRCS) $(CS2_JIT_TEST_LDFLAGS)
	$(PLUGIN_TEST_ENV) ./$(OBJ_DIR)/cs2_jit_cache_test$(PLATFORM_EXE_SUFFIX) > $(OBJ_DIR)/cs2_jit_cache_test.log 2>&1 \
		|| (grep -E "FAIL|Assert|assert" $(OBJ_DIR)/cs2_jit_cache_test.log | head -40; tail -3 $(OBJ_DIR)/cs2_jit_cache_test.log; exit 1)
	@tail -1 $(OBJ_DIR)/cs2_jit_cache_test.log

test-platform-derived-io: $(OBJ_DIR) $(ASAN_DYLD_SHIM) $(CS2_JIT_HOST_IO_OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG $(CS2_JIT_HOST_IO_DEFS) \
		-o $(OBJ_DIR)/platform_x_derived_io_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		platform/test/platform_x_derived_io_test.c $(CS2_JIT_HOST_IO_SRCS) \
		$(CS2_JIT_HOST_IO_OBJS) -lm
	$(PLUGIN_TEST_ENV) ./$(OBJ_DIR)/platform_x_derived_io_test$(PLATFORM_EXE_SUFFIX) $(OBJ_DIR)/derived_io_scratch \
		> $(OBJ_DIR)/platform_x_derived_io_test.log 2>&1 \
		|| (grep -E "FAIL|Assert|assert" $(OBJ_DIR)/platform_x_derived_io_test.log | head -40; tail -3 $(OBJ_DIR)/platform_x_derived_io_test.log; exit 1)
	@tail -1 $(OBJ_DIR)/platform_x_derived_io_test.log

test-cs2-jit-pack-tasks: $(OBJ_DIR) $(ASAN_DYLD_SHIM) $(CS2_JIT_HOST_IO_OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG $(CS2_JIT_HOST_IO_DEFS) \
		-o $(OBJ_DIR)/cs2_jit_pack_task_test$(PLATFORM_EXE_SUFFIX) \
		engine/test/cs2_jit_pack_task_test.c engine/cs2_jit_cache.c engine/task_cs2_jit_pack.c \
		$(CS2_JIT_TEST_SRCS) $(CS2_JIT_HOST_IO_SRCS) $(CS2_JIT_HOST_IO_OBJS) $(CS2_JIT_TEST_LDFLAGS)
	$(PLUGIN_TEST_ENV) ./$(OBJ_DIR)/cs2_jit_pack_task_test$(PLATFORM_EXE_SUFFIX) $(OBJ_DIR)/cs2_jit_pack_scratch \
		> $(OBJ_DIR)/cs2_jit_pack_task_test.log 2>&1 \
		|| (grep -E "FAIL|Assert|assert" $(OBJ_DIR)/cs2_jit_pack_task_test.log | head -40; tail -3 $(OBJ_DIR)/cs2_jit_pack_task_test.log; exit 1)
	@tail -1 $(OBJ_DIR)/cs2_jit_pack_task_test.log


# Procedural-texture coverage report over a 643-era cache. Not a pass/fail test â it
# names the unported operation blocking the most textures, which is the number to work
# against while porting. Run from the repo root so the default cache path resolves.
test-proctex-coverage: $(OBJ_DIR) $(OBJ_DIR)/proctex_generator.o $(OBJ_DIR)/rscache_unity.o \
		$(OBJ_DIR)/bmp.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o \
		$(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/proctex_coverage $(TORIMEM_SRCS) \
		engine/proctex/test/proctex_coverage.c \
		$(OBJ_DIR)/proctex_generator.o $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bmp.o \
		$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(LDFLAGS)
	cd .. && ./src/$(OBJ_DIR)/proctex_coverage

# Reproducible, explicitly approximate RS727 procedural-material bridge used by
# the isolated QBD/TD cache overlay. The binary defaults to dry-run; --apply is
# required before it writes sprites, texture records, the ledger or remapped OB3s.
.PHONY: rs2012-qbd-kernel-survey

# Which raster kernels the RS727 QBD *source* models demand: texture render
# types, face shading, face alpha, and the per-material compositing properties.
# Reads the RS727 cache read-only and writes nothing.
rs2012-qbd-kernel-survey: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs2012_qbd_kernel_survey \
		engine/proctex/test/rs2012_qbd_kernel_survey.c \
		$(OBJ_DIR)/rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(LDFLAGS)

.PHONY: plugin-model-extract plugin-beam-assets

plugin-model-extract: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/plugin_model_extract $(TORIMEM_SRCS) \
		plugin/tools/plugin_model_extract.c \
		engine/torirs_model_from_rscache.c engine/toridraw_model_from_torirs.c \
		engine/toridraw_animation_from_rscache.c engine/torirs_types.c \
		$(OBJ_DIR)/rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(LDFLAGS)

# The loot beam's two shipped models, lifted out of OSRS 239.
#
# Committed under script/plugins/assets/, so a clone has them and no boot reads
# a model id out of whatever cache it happens to be running. Re-run this only
# to refresh them or to re-point the plugin at different geometry; the source
# cache is ~ a gigabyte and is NOT carried by a clone (.gitignore's `cache.*/`),
# so the recipe names it rather than assuming it.
PLUGIN_BEAM_SRC_CACHE ?= $(REPO_ROOT)/cache.$(OSRS_REV)
PLUGIN_BEAM_ASSETS = $(REPO_ROOT)/script/plugins/assets/loot-beam

plugin-beam-assets: plugin-model-extract
	@test -d $(PLUGIN_BEAM_SRC_CACHE) || { \
		echo "plugin-beam-assets: $(PLUGIN_BEAM_SRC_CACHE) is missing;"; \
		echo "  obtain the OSRS 239 cache or set PLUGIN_BEAM_SRC_CACHE=<dir>"; \
		exit 1; }
	./$(OBJ_DIR)/plugin_model_extract --cache $(PLUGIN_BEAM_SRC_CACHE) --rev $(OSRS_REV) \
		--model 43330 --out $(PLUGIN_BEAM_ASSETS)/beam_modern.model
	./$(OBJ_DIR)/plugin_model_extract --cache $(PLUGIN_BEAM_SRC_CACHE) --rev $(OSRS_REV) \
		--model 5809 --out $(PLUGIN_BEAM_ASSETS)/beam_light.model

rs2012-material-bake: $(OBJ_DIR) $(OBJ_DIR)/proctex_generator.o $(OBJ_DIR)/rscache_unity.o \
		$(OBJ_DIR)/bmp.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o \
		$(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs2012_material_bake $(TORIMEM_SRCS) \
		engine/proctex/test/rs2012_material_bake.c \
		$(OBJ_DIR)/proctex_generator.o $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bmp.o \
		$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(LDFLAGS)

.PHONY: rs2012-bake rs2012-bake-check

# The RS727 source cache the bake reads. It is ~461MB and matched by
# .gitignore's `cache.*/`, so it is NOT carried by a clone and every machine
# must obtain it out of band; the recipe fails with that instruction rather
# than baking something wrong. Override with RS2012_SRC_CACHE=<dir>.
RS2012_SRC_CACHE ?= $(REPO_ROOT)/cache.rs727_preeoc
# The world's QBD/TD content ships matte 60. This is the tool's `--matte` flag,
# not its default (which is 0), which is why it must live somewhere a build can
# read rather than in a branch name.
RS2012_BAKE_MATTE ?= 60

define RS2012_REQUIRE_SRC_CACHE
	@test -f "$(RS2012_SRC_CACHE)/main_file_cache.dat2" || { \
		echo "rs2012-bake: no RS727 source cache at $(RS2012_SRC_CACHE)" >&2; \
		echo "  It is ~461MB and deliberately not in the repo (.gitignore: cache.*/)." >&2; \
		echo "  Copy it there, or pass RS2012_SRC_CACHE=<dir>." >&2; exit 1; }
endef

# The bake reads and writes the torirs_extras world's files
# (docs/PACK_REVCONFIG.md, "The extras world: torirs_extras"): its records and
# index packs, its assets in models/, sprites/ and textures/torirs_extras/. The
# tool names those paths itself under --tree; the recipe checks the world is
# there (its pack folder, pack/torirs_extras/). Recursive `=` so
# TORIRSSERVER_CONTENT_DIR (defined further down, and overridable) is expanded
# when a recipe runs.
RS2012_WORLD_DIR = $(TORIRSSERVER_CONTENT_DIR)/pack/torirs_extras

# Both the source cache and the tree are usually supplied from outside, and on
# Windows the usual mistake is a backslash path, which make's shell eats
# silently -- the bake then reports a missing pack under a mangled name. Check
# the world up front and say which variable is wrong.
define RS2012_REQUIRE_WORLD
	@test -d "$(RS2012_WORLD_DIR)" || { \
		echo "rs2012-bake: no torirs_extras world at $(RS2012_WORLD_DIR)" >&2; \
		echo "  TORIRSSERVER_CONTENT_DIR=$(TORIRSSERVER_CONTENT_DIR)" >&2; \
		echo "  is not a content tree carrying the torirs_extras world (pack/torirs_extras/)." >&2; \
		case '$(TORIRSSERVER_CONTENT_DIR)' in *\\*) \
			echo "  (that path contains backslashes -- use forward slashes)" >&2;; esac; \
		exit 1; }
endef

# Re-backport the world's QBD/TD content from the RS727 cache into the content
# tree, then tell you to re-pack. Writes $(TORIRSSERVER_CONTENT_DIR) in place --
# point that at the tree you mean (see the note at TORIRSSERVER_CONTENT_DIR).
#
# This exists because the bake was previously a hand-typed command whose one
# load-bearing flag (--matte) lived only in a branch name, so no two machines
# ran it the same way. It is byte-reproducible as of the p[256] fix in
# proctex_ops.u.c; `rs2012-bake-check` is the gate that keeps it that way.
rs2012-bake: rs2012-material-bake
	$(RS2012_REQUIRE_SRC_CACHE)
	$(RS2012_REQUIRE_WORLD)
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/rs2012_material_bake \
		--cache $(RS2012_SRC_CACHE) --tree $(TORIRSSERVER_CONTENT_DIR) \
		--matte $(RS2012_BAKE_MATTE) --apply
	@echo "rs2012-bake: wrote $(TORIRSSERVER_CONTENT_DIR); now run make -C src torirsserver-servcache-torirs_extras"

# Determinism gate. Two bakes into disposable directories must be byte-identical;
# if they are not, the bake has picked up uninitialised or address-dependent
# state again and no two machines will agree on the world's models. Writes
# nothing to the content tree.
rs2012-bake-check: rs2012-material-bake
	$(RS2012_REQUIRE_SRC_CACHE)
	$(RS2012_REQUIRE_WORLD)
	@tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
		cd $(REPO_ROOT) && for run in a b; do \
			mkdir -p "$$tmp/$$run"; \
			./src/$(OBJ_DIR)/rs2012_material_bake \
				--cache $(RS2012_SRC_CACHE) --tree $(TORIRSSERVER_CONTENT_DIR) \
				--matte $(RS2012_BAKE_MATTE) --models-out "$$tmp/$$run" >/dev/null || exit 1; \
		done; \
		if diff -r "$$tmp/a" "$$tmp/b" >/dev/null; then \
			echo "rs2012-bake-check: deterministic ($$(ls "$$tmp/a" | wc -l) models identical across two runs)"; \
		else \
			echo "rs2012-bake-check: NOT deterministic -- two runs differ:" >&2; \
			diff -rq "$$tmp/a" "$$tmp/b" | head -20 >&2; exit 1; \
		fi

.PHONY: rs2012-strip-priorities

# RS2012 models were authored against a z-buffered client, so their face render
# priorities never ordered anything; honouring them overrides ToriDraw's depth
# sort. Rewrites the world's rs2012 OB3 assets (models/torirs_extras/), so re-run
# torirsserver-servcache-torirs_extras after.
rs2012-strip-priorities: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs2012_strip_priorities \
		engine/proctex/test/rs2012_strip_priorities.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(LDFLAGS)

.PHONY: rs2012-model-nudge

# Applies bounded per-vertex-group geometry moves (inflate/translate) to an
# OB3 and re-encodes it. The APPLY half of the audit driver's z-fighting
# repair: tools/rs2012_backport_audit proposes moves off measured tie pixels
# and judges them through the real renderer; this only executes them.
rs2012-model-nudge: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs2012_model_nudge \
		engine/proctex/test/rs2012_model_nudge.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(LDFLAGS)

.PHONY: rs2012-model-decimate

# Rig-preserving vertex decimation for imported OB3s: half-edge collapses
# restricted to same-bone-label pairs (so sequences still drive the result),
# QEM + label-centroid-drift cost, seeded jitter for outer searches, and a
# JSON old->new vertex/face mapping that ports per-vertex data onto the
# reduced model. The REDUCE half of the osrsify pipeline
# (tools/osrs_stylizer); rs2012-model-nudge is the SCULPT half.
rs2012-model-decimate: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs2012_model_decimate \
		engine/proctex/test/rs2012_model_decimate.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(LDFLAGS)

.PHONY: rs2012-model-defight

# Multi-view z-fighting repair for OB3 part sets: renders a yaw x pitch view
# grid with a top-two depth raster, finds coplanar face pairs that tie in the
# z-buffer (the priority layering the painter's path honors is dropped under
# TORIDRAW_MODEL_FLAG_ZBUFFER), and pushes the authored-on-top layer outward
# along its normal, duplicating shared vertices so rigging and animations are
# untouched. The pre-DECIMATION pass of the osrsify pipeline.
rs2012-model-defight: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs2012_model_defight \
		engine/proctex/test/rs2012_model_defight.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(LDFLAGS)

.PHONY: rs2012-model-faces

# Per-face attribute dump (JSON lines): geometry, color, priority, alpha,
# texture ids. The inspection end of the defight/priority tooling.
rs2012-model-faces: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs2012_model_faces \
		engine/proctex/test/rs2012_model_faces.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(LDFLAGS)

.PHONY: rs2012-model-view rs2012-face-priorities test-skeletal-alpha test-skeletal-walkmerge test-skeletal-dense

# Animaya transparency end to end on real data (Akkha's vanish, seq 9784):
# rscache's decode, the engine bake and toridraw's pose. Reads the content
# tree's dumped animaya/framemap files, so it needs no cache.
test-skeletal-alpha: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/toridraw_skeletal_alpha_test $(TORIMEM_SRCS) \
		engine/test/toridraw_skeletal_alpha_test.c engine/toridraw_animation_from_rscache.c \
		$(OBJ_DIR)/rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/toridraw_skeletal_alpha_test $(REPO_ROOT)/OSRS-Content/osrs-content

# The skeletal walkmerge on real data (Ocellus's masked volley over his walk):
# the bake's locals and toridraw's merged pose against each animation's own.
test-skeletal-walkmerge: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/toridraw_skeletal_walkmerge_test $(TORIMEM_SRCS) \
		engine/test/toridraw_skeletal_walkmerge_test.c engine/toridraw_animation_from_rscache.c \
		$(OBJ_DIR)/rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/toridraw_skeletal_walkmerge_test $(REPO_ROOT)/OSRS-Content/osrs-content

# The dense skeletal tracks (each bone's distinct matrices + a u16 run index)
# against the whole-array bake, byte for byte, on every dumped animaya.
test-skeletal-dense: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/toridraw_skeletal_dense_test $(TORIMEM_SRCS) \
		engine/test/toridraw_skeletal_dense_test.c engine/toridraw_animation_from_rscache.c \
		$(OBJ_DIR)/rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/toridraw_skeletal_dense_test $(REPO_ROOT)/OSRS-Content/osrs-content

# OB3 viewer: renders a model through the real project/sort/raster path and
# writes a multi-angle contact sheet. The iteration loop for face-priority
# authoring -- no cache, no window, no game.
RS2012_MODEL_TOOL_DEPS = $(OBJ_DIR)/rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) \
	$(OBJ_DIR)/toridraw_model_sprite.o \
	$(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
	$(OBJ_DIR)/bmp.o
rs2012-model-view: $(OBJ_DIR) $(RS2012_MODEL_TOOL_DEPS)
	$(CC) $(CFLAGS) -I../tools/entity_viewer -o $(OBJ_DIR)/rs2012_model_view $(TORIMEM_SRCS) \
		engine/proctex/test/rs2012_model_view.c \
		engine/torirs_model_from_rscache.c engine/toridraw_model_from_torirs.c \
		engine/toridraw_animation_from_rscache.c engine/torirs_types.c \
		../tools/entity_viewer/ev_wire.c \
		$(RS2012_MODEL_TOOL_DEPS) $(LDFLAGS)

.PHONY: rs2012-wake-dump

# Prints decoded per-bone transform values for every frame of a QBD sequence,
# straight out of the shipped cache â no rendering. For finding which specific
# keyframes of a sequence decode to garbage (see docs/archive/2026-08/rs2012_qbd_wakeup).
rs2012-wake-dump: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs2012_wake_dump \
		engine/proctex/test/rs2012_wake_dump.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(LDFLAGS)

# Face-priority authoring for the imported lane: splits a model into connected
# features, reports them, and writes a priority band per feature.
# Links the model and animation adaptors: sampling a sequence's frames means
# driving the same ToriDraw_ModelAnimateFrame the client drives, not a second
# implementation of the rig that could disagree with it.
# -fopenmp: the slow search (simulated annealing over bands + vertex fuzz)
# evaluates its candidate renders across views in parallel.
rs2012-face-priorities: $(OBJ_DIR) $(RS2012_MODEL_TOOL_DEPS)
	$(CC) $(CFLAGS) -fopenmp -o $(OBJ_DIR)/rs2012_face_priorities $(TORIMEM_SRCS) \
		engine/proctex/test/rs2012_face_priorities.c \
		engine/torirs_model_from_rscache.c engine/toridraw_model_from_torirs.c \
		engine/toridraw_animation_from_rscache.c engine/torirs_types.c \
		$(RS2012_MODEL_TOOL_DEPS) $(LDFLAGS)

.PHONY: rs2012-model-diff
# Field-by-field decode diff of two OB3s: did a decode-modify-encode trip
# corrupt anything it was not supposed to touch? The write tools verify counts
# and priorities; this verifies colors, textures, uv, bones, alpha, vertices.
rs2012-model-diff: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o 		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs2012_model_diff 		engine/proctex/test/rs2012_model_diff.c 		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o 		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(LDFLAGS)

# Sound end-to-end test: cache -> synth render -> game queue -> platform.
# Links the SILENT audio backend instead of the SDL2 one (they define the same
# symbols), so this runs headless with no device.
AUDIO_TEST_OBJS = $(filter-out $(MAIN_OBJS) $(OBJ_DIR)/platform_audio_sdl2.o,$(OBJS))
test-sound: $(OBJ_DIR) $(AUDIO_TEST_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_audio_test \
		game/test/rs_audio_test.c platform/platform_audio_null.c \
		$(AUDIO_TEST_OBJS) $(LDFLAGS)
	./$(OBJ_DIR)/rs_audio_test

# Audio engine, with no device: the mixer's retained contract (assets, voices,
# loops, fades, buses, streams) and a real song rendered out of a real cache.
# Links only the audio units and rscache -- nothing here needs the client.
AUDIO_ENGINE_SRCS = audio/torirs_pcm.c audio/torirs_mixer.c audio/torirs_midi_file.c \
	audio/torirs_soundbank.c audio/torirs_midi_synth.c audio/torirs_music.c \
	audio/torirs_font_voice.c audio/torirs_sf2.c audio/torirs_midi_song.c
test-audio: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(OBJ_DIR)/bmp.o \
		$(OBJ_DIR)/ini.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/audio_test $(TORIMEM_SRCS) \
		audio/test/audio_test.c $(AUDIO_ENGINE_SRCS) \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(OBJ_DIR)/bmp.o $(OBJ_DIR)/ini.o \
		$(LDFLAGS)
	./$(OBJ_DIR)/audio_test ..

# General MIDI on a SoundFont (audio/test/font_music_test.c): the reader, the notes, the
# bank and the player's fade, on a font and songs the test makes itself.
.PHONY: test-font-music
test-font-music: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/font_music_test $(TORIMEM_SRCS) \
		audio/test/font_music_test.c $(AUDIO_ENGINE_SRCS) \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/font_music_test

# Native audio renders to the browser's bytes (audio/test/audio_bytes_test.c):
# sound effects and music patch samples, against hashes the wasm build made.
# audio-bytes-wasm builds the same program for node, to regenerate the table
# (audio/test/audio_bytes_pins.inc): node <objdir>/audio_bytes_test.js .. --print
AUDIO_BYTES_SRCS = $(TORIMEM_SRCS) audio/test/audio_bytes_test.c audio/tools/audio_songload.c $(AUDIO_ENGINE_SRCS)
AUDIO_BYTES_OBJS = $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o \
	$(OBJ_DIR)/xteas.o $(OBJ_DIR)/bmp.o $(OBJ_DIR)/ini.o
.PHONY: test-audio-bytes audio-bytes-wasm
test-audio-bytes: $(OBJ_DIR) $(AUDIO_BYTES_OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/audio_bytes_test $(AUDIO_BYTES_SRCS) \
		$(AUDIO_BYTES_OBJS) -lm
	./$(OBJ_DIR)/audio_bytes_test ..
audio-bytes-wasm: $(OBJ_DIR) $(AUDIO_BYTES_OBJS)
	$(CC) $(filter-out -DNDEBUG -flto -flto=thin -flto=auto,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/audio_bytes_test.js \
		$(AUDIO_BYTES_SRCS) $(AUDIO_BYTES_OBJS) -lm -sENVIRONMENT=node -sNODERAWFS=1 -sALLOW_MEMORY_GROWTH=1 \
		-sMAXIMUM_MEMORY=2147483648 -O2
	@echo "cd src && node $(OBJ_DIR)/audio_bytes_test.js .. --print  # rows for audio/test/audio_bytes_pins.inc"

# audioharness -- the audio engine with nothing else attached.
#
# Links audio/ and rscache and NOTHING else: no toridraw, no renderer, no game,
# no SDL. Audio work kept being blocked by unrelated build breaks elsewhere in
# the client, and a subsystem you cannot exercise is one you cannot fix. See the
# header of audio/tools/audioharness.c.
AUDIO_TOOL_SRCS = audio/tools/audioharness.c audio/tools/audio_songload.c \
	audio/tools/audio_analyse.c
audio-harness: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(OBJ_DIR)/bmp.o \
		$(OBJ_DIR)/ini.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/audioharness $(TORIMEM_SRCS) \
		$(AUDIO_TOOL_SRCS) $(AUDIO_ENGINE_SRCS) \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(OBJ_DIR)/bmp.o $(OBJ_DIR)/ini.o \
		-lm
	@echo "built $(OBJ_DIR)/audioharness"

# Derived-cache LRU eviction. Never fires during a boot (one scene is well under
# the keep threshold), so it needs a test of its own or it ships unexercised.
CACHE_TRIM_TEST_OBJS = $(OBJS_NO_MAIN)
test-cache-trim: $(OBJ_DIR) $(CACHE_TRIM_TEST_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cache_trim_test \
		engine/test/cache_trim_test.c $(CACHE_TRIM_TEST_OBJS) $(LDFLAGS)
	./$(OBJ_DIR)/cache_trim_test

# The scene bridge registers the chrome at its rational scale: the bake's
# hinted faces and area-averaged skin at a fractional q, the baked tiers at
# 4 / 8 / 12, the unloads when the scale moves, and the software blitter's
# coverage blend. Content-free (the faces and skin are compiled in); links
# the client's objects, as test-cache-trim does.
.PHONY: test-scene-bridge-chrome
test-scene-bridge-chrome: $(OBJ_DIR) $(CACHE_TRIM_TEST_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/scene_bridge_chrome_test \
		engine/test/uitree_scene_bridge_chrome_test.c $(CACHE_TRIM_TEST_OBJS) $(LDFLAGS)
	./$(OBJ_DIR)/scene_bridge_chrome_test

# DB_* opcode integration test: reuse the main link set minus main().
DB_TEST_OBJS = $(OBJS_NO_MAIN)
test-db: $(OBJ_DIR) $(DB_TEST_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/db_cache_test \
		game/test/db_cache_test.c $(DB_TEST_OBJS) $(LDFLAGS)
	./$(OBJ_DIR)/db_cache_test

$(OBJ_DIR)/hmap.o: $(HMAP_DIR)/hmap.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(HMAP_DIR)/hmap.c -o $@

$(OBJ_DIR)/ini.o: $(INI_SRC) | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $(INI_SRC) -o $@

# Lua 5.5, one object with its own flags (see plugin/lua_unity.c for what is
# deliberately left out of it). -w because a vendored library's warnings are
# not ours to fix and would drown the tree's own.
#
# -fno-lto for the same reason, and it is not redundant with -w: under OPT=1
# this object would otherwise carry GCC IR into the link, where lto1 re-runs the
# analyses with the LINK line's flags and -w no longer applies. That is where
# Lua's known str_gsub/luaL_addlstring -Wstringop-overflow false positive comes
# back (lto1 follows the resl == CAP_POSITION branch it cannot correlate). Lua
# is already a single translation unit and talks to the client only through its
# C API, so the cross-module inlining given up here is close to nothing.
LUA_CFLAGS = -std=c99 $(O_LEVEL) $(BUILD_DIAGNOSTIC_CFLAGS) $(OPT_RELEASE_CFLAGS) $(PLATFORM_BASE_CFLAGS) -I$(LUA_DIR)
$(OBJ_DIR)/lua_unity.o: $(SRC_DIR)/plugin/lua_unity.c | $(OBJ_DIR)
	$(CC) $(LUA_CFLAGS) -w -fno-lto -c $(SRC_DIR)/plugin/lua_unity.c -o $@

# The one TU that includes lua.h. Everything else in src/plugin/ is written
# against the plugin contract alone and needs no Lua on its include path.
$(OBJ_DIR)/torirs_plugin_lua.o: $(SRC_DIR)/plugin/torirs_plugin_lua.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(LUA_DIR) -c $(SRC_DIR)/plugin/torirs_plugin_lua.c -o $@

# The quest driver (docs/archive/2026-09/ARCHITECT.md): six test-only TUs that include BOTH
# app.h and lua.h. They are the deliberate exception to the comment above --
# a driver verb is "ask the client something and tell Lua" and splitting each
# one across a vtable would buy nothing but a second place to get it wrong.
define make-drive-goal
$(OBJ_DIR)/$(notdir $(1:.c=.o)): $(SRC_DIR)/$(1) | $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(LUA_DIR) -c $(SRC_DIR)/$(1) -o $$@
endef
$(foreach src,$(DRIVE_LUA_SRCS),$(eval $(call make-drive-goal,$(src))))

$(OBJ_DIR)/rscache_unity.o: $(RSCACHE_UNITY_SRC) | $(OBJ_DIR)
	$(CC) $(RSCACHE_CFLAGS) -w -c $(RSCACHE_UNITY_SRC) -o $@

# stb_image, JPEG only. -w for the same reason rscache_unity gets it: vendored
# code is not ours to make -Wall -Wextra clean, and keeping it in its own object
# is what lets engine/jpeg_decode.c keep every warning the build asks for.
$(OBJ_DIR)/stb_image_impl.o: $(STB_DIR)/stb_image_impl.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -w -c $(STB_DIR)/stb_image_impl.c -o $@

# The tests' and tools' stb: PNG + JPEG with stdio (3rd/stb/stb_image_tools_impl.c).
# Never in a client link -- it defines the same symbols as stb_image_impl.o.
$(OBJ_DIR)/stb_image_tools_impl.o: $(STB_DIR)/stb_image_tools_impl.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -w -c $(STB_DIR)/stb_image_tools_impl.c -o $@

$(OBJ_DIR)/rsprot_unity.o: $(RSPROT_UNITY_SRC) | $(OBJ_DIR)
	$(CC) $(RSPROT_CFLAGS) -w -c $(RSPROT_UNITY_SRC) -o $@

# The buffer, standing alone. Split out of the unity TU because it is the only
# dependency-free part and the part everything wants; see rsprot_unity.c's
# header for the link failures that caused.
$(OBJ_DIR)/rsprot_buf.o: $(RSPROT_DIR)/src/rsprot_buf.c | $(OBJ_DIR)
	$(CC) $(RSPROT_CFLAGS) -w -c $< -o $@

# The codec set. Warnings stay ON here, unlike the rest of 3rd/: these files are
# this project's own transcriptions of RSProt's Kotlin rather than vendored
# third-party source, and an implicit conversion in a codec is a wire bug.
$(OBJ_DIR)/rsprot_packets_unity.o: $(RSPROT_PACKETS_UNITY_SRC) | $(OBJ_DIR)
	$(CC) $(RSPROT_CFLAGS) -Wall -Wextra -Wno-unused-parameter -c $(RSPROT_PACKETS_UNITY_SRC) -o $@

# rsprot's executor (include/rsprot_exec.h) and the pools for the codecs whose
# arrays are caller-owned, for anything that runs a codec over a zeroed message
# (the sweep, the recording check). Both are the library's own sources.
$(OBJ_DIR)/pkt_exec.o: $(RSPROT_DIR)/src/rsprot_exec.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -c $< -o $@

$(OBJ_DIR)/pkt_codec_storage.o: $(RSPROT_DIR)/src/rsprot_storage.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -c $< -o $@


$(PROTO_OBJS): $(OBJ_DIR)/%.o: net/proto/%.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -c $< -o $@

# `make -C src rsprot` is the compile gate for all three, so a codec or an
# executor change is caught without building a whole client.
rsprot: $(OBJ_DIR) $(OBJ_DIR)/rsprot_unity.o $(OBJ_DIR)/rsprot_buf.o $(OBJ_DIR)/rsprot_packets_unity.o \
		$(OBJ_DIR)/pkt_exec.o

# rsprot's own unit tests. Shelled out because the test binaries link against
# rsprot's private build/ objects (its makefile builds its own isaac/rsa/mpi).
test-rsprot:
	$(SUBMAKE) -C $(RSPROT_DIR) test

# The executor's tests, and the packet-file convention tests. These live here
# and not in 3rd/rsprot/test/ for the same reason pkt_exec.c does: a codec
# cannot run without a host, so testing them here tests them as they are used.
#
# test-pktexec walks RSPROT_PRIM_LIST and fails on any primitive that is
# missing from the executor's table or that moves no bytes -- the two cannot
# drift. test-pktpackets pins each layout version's actual bytes, which is the
# only check that catches the wrong version being selected: two versions of the
# same packet are frequently the same width and each round-trips through itself
# perfectly.
# The isaac/rsa/tommath objects are on these link lines because rsprot_unity.o
# is one TU: it carries rsprot_crypto's adapters alongside rsprot_buf, and the
# adapters call into src/net's ISAAC and RSA rather than re-porting them. A
# buffer test does not use crypto, but it does have to resolve it.
RSPROT_TEST_DEPS = $(OBJ_DIR)/pkt_exec.o $(OBJ_DIR)/rsprot_unity.o $(OBJ_DIR)/rsprot_buf.o \
	$(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o

# Chat text: the compiled-in OldSchool Huffman table against cache.osrs242's
# file, round trips, the deob's "Cabbage", and LostCity's wordpack wrappers.
test-chat-huffman: $(OBJ_DIR) $(RSPROT_TEST_DEPS) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -o $(OBJ_DIR)/chat_huffman_test $(TORIMEM_SRCS) \
		net/test/chat_huffman_test.c net/chat_huffman.c net/wordpack.c \
		$(RSPROT_TEST_DEPS) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/chat_huffman_test

test-pktexec: $(OBJ_DIR) $(RSPROT_TEST_DEPS)
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -o $(OBJ_DIR)/pkt_exec_test \
		net/exec/test/pkt_exec_test.c $(RSPROT_TEST_DEPS) -lm
	./$(OBJ_DIR)/pkt_exec_test

test-pktpackets: $(OBJ_DIR) $(RSPROT_TEST_DEPS) $(OBJ_DIR)/rsprot_packets_unity.o
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -o $(OBJ_DIR)/pkt_packets_test \
		net/exec/test/pkt_packets_test.c \
		$(OBJ_DIR)/rsprot_packets_unity.o $(RSPROT_TEST_DEPS) -lm
	./$(OBJ_DIR)/pkt_packets_test

# Every codec at every revision 227-241, against the revision's prot table:
# coverage, described size, and a fill/encode/decode/encode round trip.
test-pktsweep: $(OBJ_DIR) $(RSPROT_TEST_DEPS) $(OBJ_DIR)/rsprot_packets_unity.o \
		$(OBJ_DIR)/pkt_codec_storage.o
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -o $(OBJ_DIR)/pkt_codec_sweep_test \
		net/exec/test/pkt_codec_sweep_test.c $(OBJ_DIR)/pkt_codec_storage.o \
		$(OBJ_DIR)/rsprot_packets_unity.o $(RSPROT_TEST_DEPS) -lm
	./$(OBJ_DIR)/pkt_codec_sweep_test

$(OBJ_DIR)/bzip.o: $(REPO_ROOT)/3rd/bzip/bzip.c | $(OBJ_DIR)
	$(CC) $(COMPRESS_CFLAGS) -c $< -o $@
# bzip_encode.c is the compression side (bzip.c is decompress-only). rscache's
# RSCache_CompressionBzipCompress calls into it, so it belongs in every link set
# that includes rscache_unity.o.
$(OBJ_DIR)/bzip_encode.o: $(REPO_ROOT)/3rd/bzip/bzip_encode.c | $(OBJ_DIR)
	$(CC) $(COMPRESS_CFLAGS) -c $< -o $@
$(OBJ_DIR)/miniz.o: $(REPO_ROOT)/3rd/miniz/miniz.c | $(OBJ_DIR)
	$(CC) $(COMPRESS_CFLAGS) -c $< -o $@
$(OBJ_DIR)/xteas.o: $(REPO_ROOT)/3rd/xteas/xteas.c | $(OBJ_DIR)
	$(CC) $(COMPRESS_CFLAGS) -c $< -o $@

# SQLite, vendored (3rd/sqlite/README.md): io_server's databases and
# torirsserver's account database link this object, never the system library.
# Single-threaded, because both processes are: no mutexes, and no pthread or dl
# to link on any platform. Extensions are never loaded. No -std: the
# amalgamation picks its own feature macros, and a strict c11 hides the POSIX
# calls it makes. -w like everything else under 3rd/.
SQLITE_DEFINES = -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION=1 \
	-DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_DQS=0
$(OBJ_DIR)/sqlite3.o: $(REPO_ROOT)/3rd/sqlite/sqlite3.c $(REPO_ROOT)/3rd/sqlite/sqlite3.h | $(OBJ_DIR)
	$(CC) $(O_LEVEL) $(BUILD_DIAGNOSTIC_CFLAGS) $(SQLITE_DEFINES) -w -c $< -o $@

$(OBJ_DIR)/toridraw_unity.o: $(TORIDRAW_UNITY_SRC) | $(OBJ_DIR)
	$(CC) $(TORIDRAW_CFLAGS) -w -c $(TORIDRAW_UNITY_SRC) -o $@

$(OBJ_DIR)/projection16.aarch64.o: $(TORIDRAW_DIR)/impl/projection/projection.perspective.prepared.aarch64.S | $(OBJ_DIR)
	$(CC) -c $< -o $@

# Assembled through $(CC) so the target architecture follows the lane's own
# compiler and the C preprocessor runs first -- the .S is cpp'd, and its two
# texture-width specialisations are macro expansions.
#
# It deliberately does NOT take $(PLATFORM_BASE_CFLAGS). Those carry the lane's
# -include win32_compat.h, and a force-included C header handed to the
# assembler is several hundred lines of "no such instruction". Nothing else in
# there can change what this file assembles to: it names its own registers.
ifneq ($(TEXSPAN_ASM_SRC),)
$(TEXSPAN_ASM_OBJ): $(TEXSPAN_ASM_SRC) | $(OBJ_DIR)
	$(CC) -I$(TORIDRAW_DIR) -c $< -o $@
endif

# Same treatment, and for the same two reasons: cpp runs first (the kernel is
# built out of macros) and PLATFORM_BASE_CFLAGS stays out (its -include of a C
# header would reach the assembler as a few hundred bad instructions).
ifneq ($(GOURAUD_TRI_ASM_SRC),)
$(GOURAUD_TRI_ASM_OBJ): $(GOURAUD_TRI_ASM_SRC) $(TORIDRAW_DIR)/graphics/raster/edge_slopes_i686.inc | $(OBJ_DIR)
	$(CC) -I$(TORIDRAW_DIR) -c $< -o $@
endif

# Same again for the flat pair.
ifneq ($(FLAT_TRI_ASM_SRC),)
$(FLAT_TRI_ASM_OBJ): $(FLAT_TRI_ASM_SRC) $(TORIDRAW_DIR)/graphics/raster/edge_slopes_i686.inc | $(OBJ_DIR)
	$(CC) -I$(TORIDRAW_DIR) -c $< -o $@
endif

# Third of the same shape. It also #includes span/tex_span_body.inc, so the
# -I is load-bearing here rather than merely conventional.
ifneq ($(TEXTRI_ASM_SRC),)
$(TEXTRI_ASM_OBJ): $(TEXTRI_ASM_SRC) $(TORIDRAW_DIR)/graphics/raster/texture/span/tex_span_body.inc | $(OBJ_DIR)
	$(CC) -I$(TORIDRAW_DIR) -c $< -o $@
endif

# The NEON presorted-run kernels. Same treatment as the i686 lanes: cpp first,
# no PLATFORM_BASE_CFLAGS. The ISA in the filename is the one the gate above
# picked for this target; edge_slopes_$(ISA).inc is the shared slope
# reciprocal, so every one of the three depends on it.
#
# $(PLATFORM_CC) matters on the cross lanes: the .S files are guarded on
# __arm__ / __aarch64__ and would assemble to nothing under the host compiler.
ifneq ($(NEON_TRI_ASM_OBJS),)
# HELPER_PROFILE=1's stubs (src/perf/memcpy_profile.h).
$(OBJ_DIR)/helper_profile_arm.o: perf/helper_profile_arm.S | $(OBJ_DIR)
	$(CC) -c $< -o $@

$(OBJ_DIR)/flat_tri_neon.o: $(TORIDRAW_DIR)/impl/raster/asm/tri.flat.presorted.$(NEON_TRI_ASM_ISA).S $(NEON_TRI_EDGE_INC) | $(OBJ_DIR)
	$(CC) -I$(TORIDRAW_DIR) $(NEON_TRI_ASM_FLAGS) -c $< -o $@
$(OBJ_DIR)/gouraud_tri_neon.o: $(TORIDRAW_DIR)/impl/raster/asm/tri.gouraudhsllightness.presorted.$(NEON_TRI_ASM_ISA).S $(NEON_TRI_EDGE_INC) | $(OBJ_DIR)
	$(CC) -I$(TORIDRAW_DIR) $(NEON_TRI_ASM_FLAGS) -c $< -o $@
$(OBJ_DIR)/tex_tri_neon.o: $(TORIDRAW_DIR)/impl/raster/asm/tri.tex.presorted.$(NEON_TRI_ASM_ISA).S $(NEON_TRI_EDGE_INC) | $(OBJ_DIR)
	$(CC) -I$(TORIDRAW_DIR) $(NEON_TRI_ASM_FLAGS) -c $< -o $@
endif

# Fourth of the same shape, and the simplest: no include, no template.
ifneq ($(FB_CLEAR_ASM_SRC),)
$(FB_CLEAR_ASM_OBJ): $(FB_CLEAR_ASM_SRC) | $(OBJ_DIR)
	$(CC) -I$(TORIDRAW_DIR) -c $< -o $@
endif

$(FRAME_AB_OBJ): $(TORIDRAW_DIR)/toridraw_frame_ab.c $(TORIDRAW_DIR)/toridraw_frame_ab.h | $(OBJ_DIR)
	$(CC) $(CFLAGS) $(TORIDRAW_CFLAGS) -c $< -o $@

$(EIP_SAMPLE_OBJ): $(TORIDRAW_DIR)/toridraw_eip_sample.c $(TORIDRAW_DIR)/toridraw_eip_sample.h | $(OBJ_DIR)
	$(CC) $(CFLAGS) $(TORIDRAW_CFLAGS) -c $< -o $@

$(OBJ_DIR)/trspk_unity.o: $(TRSPK_UNITY_SRC) | $(OBJ_DIR)
	$(CC) $(CFLAGS) -w -c $(TRSPK_UNITY_SRC) -o $@

$(OBJ_DIR)/opengl3_sdlgl.o: $(TRSPK_DIR)/opengl3/opengl3_sdlgl.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -w -c $(TRSPK_DIR)/opengl3/opengl3_sdlgl.c -o $@

# toridraw_font.c is part of toridraw_unity.c now -- the unity build's own
# header promises `-I<toridraw>` is enough to compile it, and it was not:
# toridraw_scene.c's font registry calls ToriDraw_FontFree, so a standalone
# link came up short by exactly this object. Building it here as well would
# now be a duplicate definition of every symbol in it.

$(OBJ_DIR)/toridraw_model_sprite.o: $(TORIDRAW_DIR)/toridraw_model_sprite.c | $(OBJ_DIR)
	$(CC) $(TORIDRAW_CFLAGS) -w -c $(TORIDRAW_DIR)/toridraw_model_sprite.c -o $@

run: $(TARGET)
	./$(TARGET)

test-varp: $(OBJ_DIR) varp/varp_manager.c varp/varp_manager_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/varp_manager_test $(TORIMEM_SRCS) varp/varp_manager.c varp/varp_manager_test.c
	./$(OBJ_DIR)/varp_manager_test

test-preview-state: $(OBJ_DIR) game/preview_state.c game/test/preview_state_test.c \
		game/rs_player_stats.c varp/varp_manager.c varc/varc_manager.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/preview_state_test $(TORIMEM_SRCS) \
		game/preview_state.c game/test/preview_state_test.c \
		game/rs_player_stats.c varp/varp_manager.c varc/varc_manager.c -lm
	./$(OBJ_DIR)/preview_state_test

# ---- map editor ------------------------------------------------------------
#
# The content root the editor edits. Both map-editor tests are read-only over
# it; neither writes into a content tree.
EDITOR_CONTENT_DIR ?= $(REPO_ROOT)/OSRS-Content/osrs-content
# The tree's own map squares: maps/<rev>/ (meta.ini [cache] rev_name), the
# folder of the first Jagex cache they appeared in (docs/PACK_REVCONFIG.md,
# "First seen"). A tree without that folder keeps them in maps/.
EDITOR_TREE_REV := $(shell sed -n 's/^[[:space:]]*rev_name[[:space:]]*=[[:space:]]*\([^[:space:];]*\).*/\1/p' $(EDITOR_CONTENT_DIR)/meta.ini 2>/dev/null | head -1)
EDITOR_TREE_MAPS ?= $(firstword $(wildcard $(EDITOR_CONTENT_DIR)/maps/$(EDITOR_TREE_REV)) $(EDITOR_CONTENT_DIR)/maps)
EDITOR_CACHE_DIR   ?= $(REPO_ROOT)/cache.$(OSRS_REV)

# Document and command layer: undo restoring an authored *absence*, strokes
# undoing as one step, edits at a square edge reaching the neighbour. Pure
# data â no cache, no window, runs in milliseconds.
# The plugin host against a FAKE engine -- no client, no cache, no window.
# That standalone link is the whole reason the engine is a vtable, so keeping
# this target buildable is what keeps the seam honest.
# The cache's HIGHLIGHT_* family, as state. Pure data -- no VM, no client, no
# cache. Every call in it is a real one lifted out of a decompiled clientscript,
# because the failure this guards is not the bookkeeping but which argument slot
# holds the group: three of the eight kinds put it somewhere different, and
# reading the wrong one gives a plausible group number every time.
test-highlight: $(OBJ_DIR) game/rs_highlight.c game/test/rs_highlight_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_highlight_test \
		game/rs_highlight.c game/rs_instance_grid.c game/test/rs_highlight_test.c cs2vm2/cs2_opcode_meta.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_highlight_test

# The tiles that the player marked: the file from one launch to the next, the tasks that
# carry it, the tile that an instance's tile is copied from, and what of it a scene shows.
test-marked-tiles: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_marked_tiles_test \
		game/test/rs_marked_tiles_test.c game/rs_marked_tiles.c game/rs_shown_tiles.c \
		game/rs_instance_grid.c game/rs_highlight.c game/rs_save_debounce.c cs2vm2/cs2_opcode_meta.c ../3rd/ini/ini.c \
		$(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/rs_marked_tiles_test

# The cache's CLIENTOP_* registry and its context getters. Pure data. Every
# registration in it is a real one lifted out of a decompiled clientscript,
# because the two things most likely to be wrong -- which KIND an opcode
# belongs to, and whether a context getter answers when it should not -- both
# show up only as "the row does nothing".
# Client triggers + the scripted-overlay store. Both are pure state modules, so
# this needs no cache and no renderer -- but the trigger hashes ARE checked
# against real cache.osrs239 group identifiers (see the file).
# The triggers the client does not raise (36 npc gone, 41/42 player shown and
# gone) are bound to no script in the cache: if an upgrade binds one, this
# fails and the trigger is wanted (fault E10).
.PHONY: check-client-triggers
check-client-triggers:
	@python3 -I $(REPO_ROOT)/tools/client_trigger_scan.py $(REPO_ROOT)/cache.$(OSRS_REV) --expect-none 36 41 42

test-client-trigger: $(OBJ_DIR) game/rs_client_trigger.c game/rs_entity_overlay.c game/test/rs_client_trigger_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_client_trigger_test \
		game/rs_client_trigger.c game/rs_entity_overlay.c game/test/rs_client_trigger_test.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_client_trigger_test

# The hitsplat multi-var selector -- settings 5 (tinting) and 279 (max hit),
# which the cache implements inside the .hitmark record and this client threw
# away until it resolved opcode 17/18. Uses the real decoder on the cache's own
# record bytes, because the failure is not "no splat" but "the wrong splat, on
# the right hit": both of the ways to get the resolution wrong still draw.
test-hitsplat: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o game/rs_hitsplat.c \
		varp/varp_manager.c game/test/rs_hitsplat_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_hitsplat_test $(TORIMEM_SRCS) \
		game/rs_hitsplat.c varp/varp_manager.c game/test/rs_hitsplat_test.c \
		$(OBJ_DIR)/rscache_unity.o $(LDFLAGS)
	./$(OBJ_DIR)/rs_hitsplat_test

# The character designer's client-side arrow step: which child is which arrow,
# and whether stepping a KIT ID lands where stepping the server's INDEX would.
# Both failures are one tick long -- the server's appearance corrects them --
# so neither is visible as anything but a flicker on the wrong row.
test-design-panel: $(OBJ_DIR) $(OBJS) game/test/rs_design_panel_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_design_panel_test \
		game/test/rs_design_panel_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/rs_design_panel_test

test-clientop: $(OBJ_DIR) game/rs_clientop.c game/test/rs_clientop_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_clientop_test \
		game/rs_clientop.c game/test/rs_clientop_test.c $(LDFLAGS)
	./$(OBJ_DIR)/rs_clientop_test

# The Activities builtins, against the same fake engine. They are hidden
# plugins with no roster row and no config page, so a broken one draws nothing
# and looks exactly like a setting somebody left switched off -- which is what
# the whole category looked like before they existed. This is where that shows.
test-nxt-plugins: $(OBJ_DIR) \
		plugin/test/nxt_activities_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/nxt_activities_test $(TORIMEM_SRCS) \
		plugin/torirs_plugin_host.c \
			ui/uitree_minimenu.c revconfig/revconfig.c \
		$(PORCELAIN_SRCS) \
		plugin/plugins/nxt_highlight.c \
		plugin/plugins/nxt_bird_nest.c plugin/plugins/nxt_cannon_ammo.c \
		plugin/plugins/nxt_cox_helper.c plugin/plugins/nxt_cox_helper_paint.c \
		plugin/plugins/nxt_cox_layout.c plugin/plugins/plugin_draw.c \
		plugin/test/nxt_activities_test.c $(LDFLAGS)
	./$(OBJ_DIR)/nxt_activities_test

# The Chambers of Xeric helper: the room walk against the server's own
# generator, and the paint against the C++ client's one published picture,
# pixel for pixel (plugin/test/data/cox_helper_wiki.png).
test-nxt-cox-helper: $(OBJ_DIR) $(OBJ_DIR)/stb_image_tools_impl.o \
		plugin/test/nxt_cox_helper_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/nxt_cox_helper_test $(TORIMEM_SRCS) \
		plugin/plugins/nxt_cox_layout.c plugin/plugins/nxt_cox_helper_paint.c \
		plugin/plugins/plugin_draw.c $(OBJ_DIR)/stb_image_tools_impl.o \
		plugin/test/nxt_cox_helper_test.c $(LDFLAGS)
	./$(OBJ_DIR)/nxt_cox_helper_test

# The LuaLS declarations are a public API too. Derive the callable/table
# inventory from the real registration arrays and compare it bidirectionally
# with plugin_api.meta.lua, so neither a missing completion nor a documented
# nil function can ship unnoticed.
.PHONY: test-plugin-lua-api-inventory
test-plugin-lua-api-inventory: plugin/torirs_plugin_lua.c plugin/torirs_plugin_api.h \
		plugin/test/plugin_lua_api_inventory_test.py \
		$(REPO_ROOT)/script/plugins/plugin_api.meta.lua
	@cd $(REPO_ROOT) && python3 src/plugin/test/plugin_lua_api_inventory_test.py

# Native-V2 Lua runtime smoke test. Its fake host captures the dynamic
# definitions, runs scoped callbacks, exercises source reload, and compiles all
# bundled scripts inside the real sandboxed Lua VM.
PLUGIN_TEST_ENV =
ifneq ($(strip $(ASAN_DYLD_SHIM)),)
PLUGIN_TEST_ENV = DYLD_INSERT_LIBRARIES=$(abspath $(ASAN_DYLD_SHIM))
endif
.PHONY: plugin-engine-cache-hooks
.PHONY: test-plugin-native-hooks
test-plugin-native-hooks:
	python3 $(REPO_ROOT)/tools/test_plugin_engine_script_hooks.py

PLUGIN_HOOK_CACHE_BASE ?= $(REPO_ROOT)/cache.$(OSRS_REV)-curses
PLUGIN_HOOK_CACHE_DIR ?= $(REPO_ROOT)/cache.$(OSRS_REV)-plugin-hooks
plugin-engine-cache-hooks:
	python3 $(REPO_ROOT)/tools/plugin_engine_script_hooks.py --build \
		--base "$(PLUGIN_HOOK_CACHE_BASE)" --cache "$(PLUGIN_HOOK_CACHE_DIR)"

.PHONY: test-plugin-lua
test-plugin-lua: $(OBJ_DIR) $(OBJ_DIR)/torirs_plugin_lua.o $(OBJ_DIR)/lua_unity.o \
		plugin/torirs_plugin_lua.c \
		plugin/test/plugin_lua_test.c plugin/test/porcelain_pump_counters.lua \
		$(PORCELAIN_SRCS) \
		plugin/porcelain/test/porcelain_testbed.c \
		test-plugin-lua-api-inventory \
		$(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -DTORIRS_PLUGIN_LUA_TESTING=1 -I$(LUA_DIR) \
		-o $(OBJ_DIR)/torirs_plugin_lua_v2_test $(TORIMEM_SRCS) \
		plugin/torirs_plugin_lua.c plugin/test/plugin_lua_test.c \
		$(PORCELAIN_SRCS) \
		plugin/porcelain/test/porcelain_testbed.c \
		$(OBJ_DIR)/lua_unity.o $(LDFLAGS)
	$(PLUGIN_TEST_ENV) ./$(OBJ_DIR)/torirs_plugin_lua_v2_test

# The item-stats tooltip, against a hand-built api table rather than the host:
# the whole plugin is "given a hovered item and a set of levels, what does the
# panel say", and every input to that is an api verb. It reads the real
# text.ini, so a rebaked atlas whose metrics moved shows up here as a row count
# that no longer matches.
test-item-stats: $(OBJ_DIR) plugin/plugins/item_stats.c \
		$(PORCELAIN_SRCS) plugin/test/item_stats_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/item_stats_test $(TORIMEM_SRCS) \
		plugin/plugins/item_stats.c engine/png_decode.c \
		$(PORCELAIN_SRCS) \
		$(REPO_ROOT)/3rd/miniz/miniz.c plugin/test/item_stats_test.c $(LDFLAGS)
	ITEM_STATS_TEST_BMP=$(OBJ_DIR)/item_stats_test.bmp ./$(OBJ_DIR)/item_stats_test

# The XP tracker and the loot tracker, against a hand-built api table rather
# than the host: both plugins are entirely "given these events and these api
# answers, what does the page say", and the page is what the fake keeps. The
# arithmetic each is a port of -- xp/hr over TRAINING time, and attributing a
# drop to the despawn it landed on -- is what the cases pin.
# What the two trackers LOOK like: the real strips composed out of the real
# shipped art, written to PNGs. The layout is the half no assertion holds, so
# this pins the few numbers a regression moves (strip height, box pitch) and
# leaves the rest to the picture.
TRACKER_TEST_ENV =
ifneq ($(strip $(ASAN_DYLD_SHIM)),)
TRACKER_TEST_ENV = DYLD_INSERT_LIBRARIES=$(abspath $(ASAN_DYLD_SHIM))
endif
test-tracker-render: $(OBJ_DIR) plugin/plugins/xp_tracker.c plugin/plugins/loot_tracker.c \
		plugin/plugins/plugin_draw.c $(PORCELAIN_SRCS) \
		plugin/test/tracker_render_test.c $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/tracker_render_test $(TORIMEM_SRCS) \
		plugin/plugins/xp_tracker.c plugin/plugins/loot_tracker.c \
		plugin/plugins/plugin_draw.c engine/png_decode.c $(PORCELAIN_SRCS) \
		$(REPO_ROOT)/3rd/miniz/miniz.c plugin/test/tracker_render_test.c $(LDFLAGS)
	$(TRACKER_TEST_ENV) TRACKER_RENDER_XP_PNG=$(OBJ_DIR)/xp_strip.png \
		TRACKER_RENDER_LOOT_PNG=$(OBJ_DIR)/loot_strip.png \
		./$(OBJ_DIR)/tracker_render_test

test-trackers: $(OBJ_DIR) plugin/plugins/xp_tracker.c plugin/plugins/loot_tracker.c \
		plugin/plugins/plugin_draw.c $(PORCELAIN_SRCS) \
		plugin/test/tracker_test.c $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/tracker_test $(TORIMEM_SRCS) \
		plugin/plugins/xp_tracker.c plugin/plugins/loot_tracker.c \
		plugin/plugins/plugin_draw.c $(PORCELAIN_SRCS) \
		plugin/test/tracker_test.c $(LDFLAGS)
	$(TRACKER_TEST_ENV) ./$(OBJ_DIR)/tracker_test

# Every chat line the client adds reaches a plugin's on_chat_message, the
# private echo, friend-channel and clan-channel kinds included: the packets go
# through the client's executor into a PluginHost over the client's own engine
# (app_plugin_engine), so it links the app object set minus main. It lives in
# app/test because it builds an App.
.PHONY: test-plugin-chat-kinds
test-plugin-chat-kinds: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/plugin_chat_kinds_test \
		app/test/app_plugin_chat_kinds_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/plugin_chat_kinds_test

test-plugin-host: $(OBJ_DIR) plugin/torirs_plugin_host.c \
		plugin/test/torirs_plugin_host_test.c $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/plugin_host_test $(TORIMEM_SRCS) \
		plugin/torirs_plugin_host.c \
		ui/uitree_minimenu.c revconfig/revconfig.c \
		plugin/test/torirs_plugin_host_test.c $(LDFLAGS)
	$(PLUGIN_TEST_ENV) ./$(OBJ_DIR)/plugin_host_test

# The Porcelain layer, against ONE shared fake engine. The record's seventh
# bug class is that every unit test shipped its own fake, 1,256 to 3,382 lines
# of it, so a new engine callback had to be added to all of them; there is one
# here, it records every call in order, and the recorded log is the
# hand-expansion into raw api-> calls that the layer promises. Every rule the
# cases pin names, in a comment above itself, the mutation that turns it red.
.PHONY: test-porcelain
test-porcelain: $(OBJ_DIR) $(PORCELAIN_SRCS) \
		plugin/porcelain/test/porcelain_testbed.c plugin/porcelain/test/porcelain_test.c \
		$(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/porcelain_test $(TORIMEM_SRCS) \
		$(PORCELAIN_SRCS) \
		plugin/porcelain/test/porcelain_testbed.c plugin/porcelain/test/porcelain_test.c \
		$(LDFLAGS)
	$(PLUGIN_TEST_ENV) ./$(OBJ_DIR)/porcelain_test

# Public major-3 source contract. This target stays parse/type-check only so an API
# header regression is reported directly; runtime registration and behavior
# are covered by test-plugin-host and the bundled-plugin suites.
.PHONY: test-plugin-api
test-plugin-api: plugin/torirs_plugin_api.h plugin/test/plugin_api_compile_test.c \
		plugin/test/plugin_api_single_version_test.py
	$(CC) -std=c11 -fsyntax-only -Wall -Wextra -Werror=incompatible-pointer-types \
		-I$(SRC_DIR) plugin/test/plugin_api_compile_test.c
	@cd $(REPO_ROOT) && python3 src/plugin/test/plugin_api_single_version_test.py
	@echo "test-plugin-api: ok"

# First bundled v2 consumer. The fake modules pin the tile indicator's drawing
# ORDER, its colours and all six arguments of each call, while proving it needs
# no global API pointer.
#
# The Porcelain layer is linked in because the plugin opens a handle to declare
# the one refusal it cannot read, and because the layer's own counters are how
# the test says "after on_start this plugin makes no layer call at all" instead
# of believing it.
.PHONY: test-tileind-v2
test-tileind-v2: $(OBJ_DIR) plugin/plugins/tileind.c \
		$(PORCELAIN_SRCS) \
		plugin/test/tileind_v2_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/tileind_v2_test $(TORIMEM_SRCS) \
		plugin/plugins/tileind.c $(PORCELAIN_SRCS) \
		plugin/test/tileind_v2_test.c $(LDFLAGS)
	./$(OBJ_DIR)/tileind_v2_test

.PHONY: test-plugin-panel-route
test-plugin-panel-route: $(OBJ_DIR) plugin/test/plugin_panel_route_test.c \
		plugin/torirs_plugin_panel_route.h ui/torirs_chrome_rail.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/plugin_panel_route_test \
		plugin/test/plugin_panel_route_test.c ui/torirs_chrome_rail.c $(LDFLAGS)
	./$(OBJ_DIR)/plugin_panel_route_test

# The client-owned settings page against a fake engine seam. It is a seam test
# and not an adapter one: what is checked is what reaches api->panel -- a click
# always sends the canonical catalogue id, a resolver move costs two setters
# and no rebuild, a catalogue that grows or shrinks costs one setter, and a
# settled page costs nothing at all. The Porcelain row reconciler is linked in
# because it is the half under test.
.PHONY: test-client-settings
test-client-settings: $(OBJ_DIR) plugin/plugins/client_settings.c \
		$(PORCELAIN_SRCS) \
		plugin/test/client_settings_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/client_settings_test $(TORIMEM_SRCS) \
		$(PORCELAIN_SRCS) \
		plugin/plugins/client_settings.c plugin/test/client_settings_test.c $(LDFLAGS)
	./$(OBJ_DIR)/client_settings_test

# The Feature Flags plugin against a fake engine that publishes three flags,
# one of each shape. What is under test is the round trip -- the page built
# from the engine's list, a pick reaching the engine, the ini keeping the words
# rather than an ordinal, and "Revision default" restoring rather than merely
# stopping. Not which flags the client publishes: that is app.c's statement
# about what is client-only, and a test restating it would only compare two
# hand-typed lists.
.PHONY: test-feature-flags
test-feature-flags: $(OBJ_DIR) plugin/torirs_plugin_host.c \
		plugin/plugins/feature_flags.c \
		$(PORCELAIN_SRCS) \
		plugin/test/feature_flags_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/feature_flags_test $(TORIMEM_SRCS) \
		plugin/torirs_plugin_host.c \
			ui/uitree_minimenu.c revconfig/revconfig.c \
		$(PORCELAIN_SRCS) \
		plugin/plugins/feature_flags.c \
		plugin/test/feature_flags_test.c $(LDFLAGS)
	./$(OBJ_DIR)/feature_flags_test

.PHONY: test-plugin-engine-content
test-plugin-engine-content:
	$(SUBMAKE) -C $(RSCACHE_DIR)/tools cachepack cs2
	python3 ../tools/test_cachepack_param_assets.py
	python3 ../tools/test_cs2_proc_headers.py

.PHONY: test-plugin-contract test-plugin-contract-native
test-plugin-contract: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/plugin_contract_test \
		plugin/torirs_plugin_contract.c plugin/test/torirs_plugin_contract_test.c $(LDFLAGS)
	./$(OBJ_DIR)/plugin_contract_test

# M1 red cases; uses the existing UITree harness rather than another runner.
test-plugin-contract-native:
	TORIRS_TEST_CONTRACT_V3=1 $(MAKE) test-uitree

test-touch: $(OBJ_DIR) input/torirs_touch.c input/torirs_gesture.c input/test/torirs_touch_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/torirs_touch_test $(TORIMEM_SRCS) \
		input/torirs_touch.c input/torirs_gesture.c input/torirs_input.c input/torirs_input_cmd.c \
		cmd/cmdbus.c cmd/cmdring.c \
		input/test/torirs_touch_test.c $(LDFLAGS)
	./$(OBJ_DIR)/torirs_touch_test

# The gesture frames (TORIRS_CMD_GESTURE_PAN / _PINCH / _TWIST): recorded and
# replayed bit for bit, the decode's guards, the per-frame list's lifetime and
# overflow, the stream's phases and the pair's start thresholds, the touch
# policy's frames under ToriRS_TouchSetGestureFrames and its unchanged notches
# and keys without it, and TORIRS_SIM_GESTURE's grammar. -UNDEBUG: the
# contracts are asserts.
test-gesture: $(OBJ_DIR) input/torirs_gesture.c input/test/torirs_gesture_test.c
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/torirs_gesture_test $(TORIMEM_SRCS) \
		input/torirs_gesture.c input/torirs_touch.c input/torirs_input.c input/torirs_input_cmd.c \
		cmd/cmdbus.c cmd/cmdring.c \
		input/test/torirs_gesture_test.c $(LDFLAGS)
	./$(OBJ_DIR)/torirs_gesture_test $(OBJ_DIR)/torirs_gesture_test.trscmd

# enum LibToriRS_KeyCode's config names: every code round-trips, the legacy
# aliases resolve, case is ignored, an unknown name is TORIRSK_UNKNOWN.
test-keymap: $(OBJ_DIR) input/torirs_keymap.c input/test/torirs_keymap_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/torirs_keymap_test \
		input/torirs_keymap.c input/test/torirs_keymap_test.c $(LDFLAGS)
	./$(OBJ_DIR)/torirs_keymap_test

test-editor-cmd: $(OBJ_DIR) editor/editor_jm2.c editor/editor_doc.c editor/editor_cmd.c \
		editor/editor_spawn.c editor/test/editor_cmd_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/editor_cmd_test $(TORIMEM_SRCS) \
		editor/editor_jm2.c editor/editor_doc.c editor/editor_cmd.c editor/editor_spawn.c \
		editor/test/editor_cmd_test.c $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/editor_cmd_test

# Codec fidelity over the whole content tree: every .jm2/.jl2 must survive
# parse -> emit byte for byte. The editor's save path rewrites the file it
# loaded, so any asymmetry here is a diff the user never asked for, landing
# across thousands of squares at once.
test-editor-jm2: $(OBJ_DIR) editor/editor_jm2.c editor/editor_doc.c editor/editor_spawn.c \
		editor/test/editor_jm2_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/editor_jm2_test $(TORIMEM_SRCS) \
		editor/editor_jm2.c editor/editor_doc.c editor/editor_spawn.c editor/editor_if.c \
		editor/test/editor_jm2_test.c $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/editor_jm2_test $(EDITOR_CONTENT_DIR)

# The editor renders what the game renders: a square loaded from text derives
# to exactly the terrain the cache decodes, resolved heights included. This is
# the one test that exercises the Perlin height fixup end to end.
test-editor-derive: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		editor/editor_jm2.c editor/editor_doc.c editor/editor_derive.c editor/editor_spawn.c \
		engine/torirs_map_from_rscache.c editor/test/editor_derive_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/editor_derive_test $(TORIMEM_SRCS) \
		editor/editor_jm2.c editor/editor_doc.c editor/editor_derive.c editor/editor_spawn.c \
		engine/torirs_map_from_rscache.c editor/test/editor_derive_test.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(LDFLAGS) $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/editor_derive_test $(EDITOR_CONTENT_DIR) $(EDITOR_CACHE_DIR) 600

# The save path through the real host: only the dirty half is written, the
# untouched half stays byte-identical, the file reloads, no .tmp is stranded,
# and a session without the lock cannot write at all.
test-editor-save: $(OBJ_DIR) editor/editor_jm2.c editor/editor_doc.c editor/editor_cmd.c \
		editor/editor_spawn.c editor/editor_host_local.c editor/editor_records.c editor/editor_alloc.c editor/test/editor_save_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/editor_save_test $(TORIMEM_SRCS) \
		editor/editor_jm2.c editor/editor_doc.c editor/editor_cmd.c editor/editor_spawn.c \
		editor/editor_host_local.c editor/editor_records.c editor/editor_alloc.c editor/test/editor_save_test.c $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/editor_save_scratch/maps
	mkdir -p $(OBJ_DIR)/editor_save_scratch/maps
	./$(OBJ_DIR)/editor_save_test $(OBJ_DIR)/editor_save_scratch \
		$(EDITOR_TREE_MAPS)/m50_50.jm2 $(EDITOR_TREE_MAPS)/m50_50.jl2

# The whole ToriRSMapEd loop with no socket: the client-side remote binding,
# the frame protocol, the server core, and the real file layer, end to end
# through the embed pipes. Everything the save test proves about files must
# still hold across the wire, plus the wire-only properties (absent != empty,
# a second embed finding the tree locked, no stranded lock).
test-torirsmaped-embed: $(OBJ_DIR) torirsmaped/torirs_maped.c torirsmaped/torirs_maped_buf.c \
		torirsmaped/torirs_maped_cmdwire.c \
		torirsmaped/torirs_maped_embed.c editor/editor_host_local.c editor/editor_records.c \
		editor/editor_host_remote.c editor/editor_doc.c editor/editor_cmd.c \
		editor/editor_spawn.c editor/editor_jm2.c torirsmaped/test/maped_embed_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/maped_embed_test $(TORIMEM_SRCS) \
		torirsmaped/torirs_maped.c torirsmaped/torirs_maped_buf.c \
		torirsmaped/torirs_maped_cmdwire.c \
		torirsmaped/torirs_maped_embed.c editor/editor_host_local.c editor/editor_records.c \
		editor/editor_host_remote.c editor/editor_doc.c editor/editor_cmd.c \
		editor/editor_spawn.c editor/editor_jm2.c platform/launch_sessions.c \
		torirsmaped/test/maped_embed_test.c -lm $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/maped_scratch
	mkdir -p $(OBJ_DIR)/maped_scratch/maps
	./$(OBJ_DIR)/maped_embed_test $(OBJ_DIR)/maped_scratch \
		$(EDITOR_TREE_MAPS)/m50_50.jm2 $(EDITOR_TREE_MAPS)/m50_50.jl2

# The multi-PROCESS half: a real daemon, several client processes, and the
# Client scoping that decides who hears what. Covers what the in-process test
# structurally cannot â that the same protocol works between processes, and
# that one Client's selection never reaches another's.
#
# Every daemon binds port 0 and the script reads the port from its
# --port-file (no fixed port to collide on). On Windows it
# runs under Git Bash's sh like the rest of the recipes (no fork, no fake
# binaries: only the real daemon and torirsmapedctl, and the lanes' links
# checked as "the same file", which a hard link is).
# Under CHECK_MAPED_PREBUILT (tools/check_maped.py) the runner's build linked
# both once; asked for here they would relink (phony) while another test runs
# them.
test-torirsmaped-daemon: $(if $(CHECK_MAPED_PREBUILT),,torirsmaped torirsmapedctl)
	sh torirsmaped/test/maped_daemon_test.sh \
		$(OBJ_DIR)/torirsmaped$(PLATFORM_EXE_SUFFIX) $(OBJ_DIR)/torirsmapedctl$(PLATFORM_EXE_SUFFIX) \
		$(OBJ_DIR)/maped_daemon_scratch \
		$(EDITOR_TREE_MAPS)/m50_50.jm2 $(EDITOR_TREE_MAPS)/m50_50.jl2

# Convex hull (ToriDraw): the silhouette a loc highlight is drawn from, plus the
# degenerate shapes real footprints produce -- edge-on, collinear, duplicated
# corners shared between adjacent tiles.
test-convex-hull: $(OBJ_DIR) $(TORIDRAW_DIR)/graphics/convex_hull.c \
		$(TORIDRAW_DIR)/graphics/test/convex_hull_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/convex_hull_test \
		$(TORIDRAW_DIR)/graphics/convex_hull.c \
		$(TORIDRAW_DIR)/graphics/test/convex_hull_test.c
	./$(OBJ_DIR)/convex_hull_test

# Convex polygon span decomposition -- the geometry all four renderers share, so
# a bug in it is a bug in every backend at once.
test-polygon-fill: $(OBJ_DIR) render/torirs_polygon.c render/test/torirs_polygon_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/torirs_polygon_test \
		render/torirs_polygon.c render/test/torirs_polygon_test.c
	./$(OBJ_DIR)/torirs_polygon_test

# ToriRSChrome dropdown interaction, driven through the real input entry points:
# opening, choosing, dismissing by clicking away, wheel scrolling and clamping,
# and swapping the option list out from under an open one.
test-editor-dropdown: $(OBJ_DIR) ui/uitree_debug_overlay.c ui/test/uitree_test_dropdown.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/uitree_test_dropdown \
		ui/uitree_debug_overlay.c ui/test/uitree_test_dropdown.c $(TORIMEM_SRCS) -lm
	./$(OBJ_DIR)/uitree_test_dropdown

# Compound windows (a frame with a window attached under it: the map editor's
# panel groups) and the clip rule, through the chrome's real input entry
# points: the attached window placed in the same Build its parent moved in,
# Shift+Alt+drag anywhere on a window, the pair resized and maximised as one,
# and no prim with an empty clip (a zero scissor is "no scissor" downstream).
.PHONY: test-chrome-panel-attach
test-chrome-panel-attach: $(OBJ_DIR) ui/uitree_debug_overlay.c ui/test/chrome_panel_attach_test.c
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/chrome_panel_attach_test \
		ui/uitree_debug_overlay.c ui/test/chrome_panel_attach_test.c $(TORIMEM_SRCS)
	./$(OBJ_DIR)/chrome_panel_attach_test

test-editor: test-editor-cmd test-editor-dropdown test-chrome-panel-attach test-convex-hull test-polygon-fill
EDITOR_TREE_TESTS += test-editor-jm2 test-editor-save test-torirsmaped-embed test-torirsmaped-daemon
EDITOR_CACHE_TESTS += test-editor-derive

# The aggregate's members that read the OSRS-Content tree (EDITOR_TREE_TESTS)
# or the tree and the dat2 cache (EDITOR_CACHE_TESTS), collected from every
# src/maped/*.mk fragment (included above, so the lists are whole here). In a
# checkout without them the aggregate runs every content-free member and
# names each content member as skipped instead of failing on a missing file.
# Each stays a target of its own: `make test-editor-panels` runs it (and
# fails) wherever it is asked for.
EDITOR_TREE_READY := $(wildcard $(EDITOR_TREE_MAPS)/m50_50.jm2)
EDITOR_CACHE_READY := $(and $(EDITOR_TREE_READY),$(wildcard $(EDITOR_CACHE_DIR)))
test-editor: $(if $(EDITOR_TREE_READY),$(EDITOR_TREE_TESTS),test-editor-skip-tree)
test-editor: $(if $(EDITOR_CACHE_READY),$(EDITOR_CACHE_TESTS),test-editor-skip-cache)

.PHONY: test-editor-skip-tree test-editor-skip-cache
test-editor-skip-tree:
	@$(foreach t,$(EDITOR_TREE_TESTS),echo "test-editor: SKIPPED $(t) (needs the OSRS-Content tree: no $(EDITOR_TREE_MAPS)/m50_50.jm2)";)
test-editor-skip-cache:
	@$(foreach t,$(EDITOR_CACHE_TESTS),echo "test-editor: SKIPPED $(t) (needs the OSRS-Content tree and the cache at $(EDITOR_CACHE_DIR))";)

# NpcType.multiNpc (opcode 106) decode -> ToriRS_Npctype.transform_* -- pure
# struct plumbing, no cache file or App needed.
test-npctype-multi: $(OBJ_DIR) engine/torirs_npctype_from_rscache.c \
		engine/test/torirs_npctype_from_rscache_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/torirs_npctype_from_rscache_test $(TORIMEM_SRCS) \
		engine/torirs_npctype_from_rscache.c engine/torirs_types.c engine/torirs_component_hook.c \
		engine/test/torirs_npctype_from_rscache_test.c
	./$(OBJ_DIR)/torirs_npctype_from_rscache_test

test-varc: $(OBJ_DIR) varc/varc_manager.c varc/varc_manager_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/varc_manager_test $(TORIMEM_SRCS) varc/varc_manager.c varc/varc_manager_test.c
	./$(OBJ_DIR)/varc_manager_test

test-loot-store: $(OBJ_DIR) game/rs_loot_store.c game/test/rs_loot_store_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_loot_store_test $(TORIMEM_SRCS) game/rs_loot_store.c game/test/rs_loot_store_test.c
	./$(OBJ_DIR)/rs_loot_store_test

# Notable-moment recognition: the text patterns behind the plugin layer's
# game events. Pure text in, struct out -- no cache, no server, no window.
test-game-events: $(OBJ_DIR) game/rs_game_events.c game/test/rs_game_events_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_game_events_test \
		game/rs_game_events.c game/test/rs_game_events_test.c
	./$(OBJ_DIR)/rs_game_events_test

# ---------------------------------------------------------------------------
# ServerScript (LostCity RuneScript) reader / compiler / VM.
#
# Engine-agnostic by construction: libc plus rsprot's buffer and nothing else, so
# it links into the standalone ToriRSServer server without dragging in SDL, the task
# queue or the client's UI tree. Every target here links only the subsystem's
# own sources. See docs/archive/2026-07/serverscript.md.
#
# The generated tables (ss_opcode.h, ss_trigger.h, ss_meta.gen.h) are checked
# in. Regenerate them from the reference server with:
#     python3 serverscript/gen_opcode_meta.py [path-to-LostCity_Server]
# ---------------------------------------------------------------------------

# The compiler is a superset: it links the VM sources so a test can compile a
# script and immediately run it.
#
# SSC_TEST_DIR_SRC is SSC_CompileDir (ssc.h): a test's fixture folder compiled
# whole. Tests only: the compiler compiles what a world's script.packsources
# names and walks no folder for sources.
SSC_TEST_DIR_SRC = serverscript/test/ssc_test_dir.c
SSC_SRCS = $(SS_SRCS) serverscript/ssc_lex.c serverscript/ssc_symbols.c \
	content/content_register.c $(INI_SRC) \
	serverscript/ssc_compile.c serverscript/ssc_playerless.c \
	$(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_packsources.c

# Generated opcode/trigger tables: arities, pointer masks, ap->op trigger
# relation, and the 64-bit lookup key that a rev-230 component uid overflows.
test-ss-meta: $(OBJ_DIR) $(SS_SRCS) serverscript/test/ss_meta_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ss_meta_test $(TORIMEM_SRCS) \
		$(SS_SRCS) serverscript/test/ss_meta_test.c
	./$(OBJ_DIR)/ss_meta_test

# Reader + container against LostCity's real 5MB compiled corpus: exact byte
# consumption, names against script.pack, branch/switch deltas, index integrity.
# SKIPs when the reference server is not checked out beside this repo.
SS_CORPUS ?= $(REPO_ROOT)/../LostCity_Server
test-ss-corpus: $(OBJ_DIR) $(SS_SRCS) serverscript/test/ss_corpus_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ss_corpus_test $(TORIMEM_SRCS) \
		$(SS_SRCS) serverscript/test/ss_corpus_test.c
	./$(OBJ_DIR)/ss_corpus_test $(SS_CORPUS)

# decode -> encode -> memcmp over the whole corpus. A decoder can pass every
# structural check and still drop or normalise a field; reproducing the original
# bytes exactly is the only evidence it did not.
test-ss-roundtrip: $(OBJ_DIR) $(SS_SRCS) serverscript/test/ss_roundtrip_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ss_roundtrip_test $(TORIMEM_SRCS) \
		$(SS_SRCS) serverscript/test/ss_roundtrip_test.c
	./$(OBJ_DIR)/ss_roundtrip_test $(SS_CORPUS)

# The VM: core language, arithmetic, strings, frames, limits, suspend/resume.
# Scripts are assembled in memory and loaded through the real container, so
# these cases cover the encoder and reader on the way past. No corpus needed.
test-ss-vm: $(OBJ_DIR) $(SS_SRCS) serverscript/test/ss_vm_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ss_vm_test $(TORIMEM_SRCS) \
		$(SS_SRCS) serverscript/test/ss_vm_test.c -lm
	./$(OBJ_DIR)/ss_vm_test

# The trigger lookup order â exact type, then category, then the bare `_`, and
# nothing after that. Synthetic scripts, because every way of getting the order
# wrong still finds *a* script: swapping the first two rungs runs the category's
# script for an item that had its own, which looks entirely reasonable in a log.
test-ss-provider: $(OBJ_DIR) $(SS_SRCS) serverscript/test/ss_provider_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ss_provider_test $(TORIMEM_SRCS) \
		$(SS_SRCS) serverscript/test/ss_provider_test.c
	./$(OBJ_DIR)/ss_provider_test

# Static stack verifier: a CFG walk over every corpus instruction. Proves the
# generated arity table agrees with real compiled code, and turns the VM's stack
# size constants into measurements instead of guesses.
test-ss-verify: $(OBJ_DIR) $(SS_SRCS) serverscript/test/ss_verify_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ss_verify_test $(TORIMEM_SRCS) \
		$(SS_SRCS) serverscript/test/ss_verify_test.c
	./$(OBJ_DIR)/ss_verify_test $(SS_CORPUS)

# RuneScript compiler: .rs2 -> script.dat/.idx.
#
# Always -O3, whatever flavor the client is being built in. sscompile is a build
# tool, not the program under test: it reads ~15k scripts on every content
# change, and inheriting OPT=0 from a debug client build turns a five-second
# step into a much longer one for no diagnostic gain â nobody debugs the client
# by stepping through the script compiler. $(CFLAGS) is still the base, so the
# include paths, the C standard and the warning set stay identical; only the
# optimisation level is pinned. The trailing -O3 wins because the last -O on a
# command line is the one gcc and clang obey.
#
# The sanitizers are deliberately NOT stripped the same way. ENABLE_ASAN=1 is an
# explicit ask, and a compiler that reads 15k files is a good place for ASan to
# find something; -O3 and -fsanitize=address compose. What is being pinned here
# is the accident (a debug client build slowing the content loop), not the
# deliberate choice.
SSC_CFLAGS = $(CFLAGS) -O3
# The compiler recurses deep on large scripts: Linux and macOS runs give it
# an unlimited (or 8+ MB) stack, Windows a 1 MB one, which it overflows on
# the base script pack (exit 0xC00000FD). A 64-bit reservation costs address
# space only until it is touched.
ifeq ($(OS),Windows_NT)
SSC_CFLAGS += -Wl,--stack,268435456
# sscompile keys its incremental state on a hash of its own executable
# (serverscript/ssc_build.c), and a PE link stamps the wall clock into the
# header: a relink of unchanged code was "a new compiler", and every script
# of every lane compiled again. A zero stamp makes two builds of the same
# sources the same bytes (checked 2026-11-10: two builds, cmp equal).
SSC_CFLAGS += -Wl,--no-insert-timestamp
endif

# A file target behind the phony name: an unchanged compiler is not relinked on
# every pack build. That relink (-O3, LTO) cost more than an incremental
# compile of the whole tree (docs/serverpack.md).
SSC_BIN = $(OBJ_DIR)/sscompile$(PLATFORM_EXE_SUFFIX)
SSC_MAIN_SRCS = serverscript/ssc_build.c serverscript/ssc_service.c serverscript/ssc_main.c

sscompile: $(SSC_BIN)

# One file on Windows (TORIRSSERVER_STATIC_LDFLAGS): an editor session runs
# it, and torirspack and js5_server, as its children, with no MinGW on PATH.
$(SSC_BIN): $(SSC_SRCS) $(SSC_MAIN_SRCS) $(wildcard serverscript/*.h) $(wildcard content/*.h) | $(OBJ_DIR)
	$(CC) $(SSC_CFLAGS) -o $(OBJ_DIR)/sscompile $(TORIMEM_SRCS) $(SSC_SRCS) $(SSC_MAIN_SRCS) \
		$(TORIRSSERVER_STATIC_LDFLAGS)
	@echo "built $(OBJ_DIR)/sscompile"

# Compiler end to end: each case writes real RuneScript, compiles it, loads it
# back through the container and runs it on the VM. Bytecode that is structurally
# valid but semantically wrong only shows up when it runs.
test-ssc: $(OBJ_DIR) $(SSC_SRCS) serverscript/test/ssc_test.c $(SSC_TEST_DIR_SRC)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ssc_test $(TORIMEM_SRCS) $(SSC_SRCS) serverscript/test/ssc_test.c \
		$(SSC_TEST_DIR_SRC) -lm
	./$(OBJ_DIR)/ssc_test

# 32-bit ids in the VM and compiler (docs/PACK_REVCONFIG.md): a var operand's
# secondary flag at bit 30 in a version-128 pack and at bit 16 in a version-27
# one, the compiler's server-only varp operands, and table:column handles on a
# server-only dbtable beside Jagex's packing on a client one. Synthetic, no
# corpus. -lm: the VM's math ops (atan2, lround) need it on Linux.
test-ss-wide-ids: $(OBJ_DIR) $(SSC_SRCS) serverscript/test/ss_wide_ids_test.c $(SSC_TEST_DIR_SRC)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ss_wide_ids_test $(TORIMEM_SRCS) $(SSC_SRCS) \
		serverscript/test/ss_wide_ids_test.c $(SSC_TEST_DIR_SRC) -lm
	./$(OBJ_DIR)/ss_wide_ids_test $(OBJ_DIR)/ss_wide_ids_scratch

# sscompile's scripts-as-blobs writer (ssc_build.h, SSC_BlobsWrite): what the
# server's packer packs into the server cache's scripts index. Under $TMPDIR.
.PHONY: test-ssc-blobs
test-ssc-blobs: $(OBJ_DIR) $(SSC_SRCS) serverscript/ssc_build.c serverscript/test/ssc_blobs_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ssc_blobs_test $(TORIMEM_SRCS) $(SSC_SRCS) \
		serverscript/ssc_build.c serverscript/test/ssc_blobs_test.c -lm
	./$(OBJ_DIR)/ssc_blobs_test

# CS1 VM core is engine-agnostic, so the suite links only the VM sources.
test-cs1vm: $(OBJ_DIR) cs1vm/cs1vm.c cs1vm/cs1vm_script.c cs1vm/test/cs1vm_test.c
	$(CC) $(CFLAGS) -I$(SRC_DIR)/cs1vm -o $(OBJ_DIR)/cs1vm_test \
		cs1vm/cs1vm.c cs1vm/cs1vm_script.c cs1vm/test/cs1vm_test.c
	./$(OBJ_DIR)/cs1vm_test

# CS1 end-to-end: build path -> tree -> game host -> emit. Links the ui + state
# managers the host reads, but no cache/provider (it never touches disk).
test-cs1: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cs1_integration_test $(TORIMEM_SRCS) \
		cs1vm/cs1vm.c cs1vm/cs1vm_script.c \
		game/rs_cs1_host.c game/rs_player_stats.c \
		inv/inv_manager.c varp/varp_manager.c \
		ui/uitree.c ui/uitree_hook.c ui/uitree_component_options.c engine/torirs_component_hook.c ui/uitree_layout.c ui/uitree_build.c ui/uitree_host.c ui/uitree_frame.c ui/uitree_role.c \
		ui/uitree_scroll.c ui/uitree_emit.c ui/uitree_inv_view.c \
		ui/uitree_cross.c ui/uitree_minimenu.c ui/uitree_hovertext.c ui/torirs_chrome_inkwell.c \
		cs1vm/test/cs1_integration_test.c $(PLATFORM_STRIP_LDFLAGS) -lm
	./$(OBJ_DIR)/cs1_integration_test

# -UNDEBUG because assert() is how this suite checks: OPT=1 puts -DNDEBUG in
# CFLAGS (see the note above OPT_RELEASE_CFLAGS), which compiled every
# assertion in the file out and left it passing on values it was asserting
# against. TEST_CHECK survived, the payload comparisons did not.
test-cmdbus: $(OBJ_DIR) cmd/cmdring.c cmd/cmdbus.c cmd/test/cmdbus_test.c
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/cmdbus_test cmd/cmdring.c cmd/cmdbus.c cmd/test/cmdbus_test.c
	./$(OBJ_DIR)/cmdbus_test $(OBJ_DIR)/cmdbus_test_record.trscmd

# Login handshake + packet framing, deterministic (fixed seed + tommath RSA).
NET_CORE_OBJS = $(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/ringbuf.o \
	$(OBJ_DIR)/jbase37.o $(OBJ_DIR)/wordpack.o $(OBJ_DIR)/chat_huffman.o $(OBJ_DIR)/login_lc.o \
	$(OBJ_DIR)/packetbuffer.o $(OBJ_DIR)/gameproto_rev_params.o \
	$(OBJ_DIR)/proto_info.o $(OBJ_DIR)/pkt_player_appearance.o \
	$(OBJ_DIR)/sha256.o $(OBJ_DIR)/pow_sha256.o \
	$(OBJ_DIR)/login_osrs.o $(OBJ_DIR)/login_osrs_messages.o $(OBJ_DIR)/login_os1.o \
	$(OBJ_DIR)/login_os1_messages.o $(OBJ_DIR)/login_lc_messages.o $(OBJ_DIR)/system_random.o $(REV_EXEC_OBJS) \
	\
	$(OBJ_DIR)/revpacket.o $(OBJ_DIR)/tommath.o \
	$(RSPROT_PARSE_OBJS) \
	$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o

# The rsprot inbound path, as one name. net.c calls proto_decode_name before
# either hand-written parser, so anything linking net.o needs all four: the
# bridge, the codecs, the executor they call, and rsprot_buf underneath.
RSPROT_PARSE_OBJS = $(OBJ_DIR)/rsprot_packets_unity.o $(OBJ_DIR)/rsprot_buf.o \
	$(OBJ_DIR)/pkt_exec.o $(OBJ_DIR)/rsprot_unity.o $(PROTO_OBJS)
# The info streams' readers and the list they write (3rd/rsprot/streams, in the
# codec unity), for a test that links an entity reader without net.o. The codec
# unity's packet functions call the executor (rsprot_branch, rsprot_exec_fail,
# ...), so pkt_exec.o comes too: an OPT=1 link only got away without it because
# LTO drops the unreferenced codecs, and at OPT=0 every one is linked.
RSPROT_INFO_OBJS = $(OBJ_DIR)/rsprot_packets_unity.o $(OBJ_DIR)/rsprot_buf.o $(OBJ_DIR)/rsprot_unity.o \
	$(OBJ_DIR)/pkt_exec.o
# PLAYER_INFO v5 round-trip: rsprot's writer (3rd/rsprot/streams/
# player_info_write*.c) against its reader for the same revision; the tests live
# in 3rd/rsprot/test and also run under `make -C 3rd/rsprot test`. Catches the
# skip-run off-by-ones and misaligned bit sections that otherwise decode into
# the wrong players rather than erroring.
test-wire-player-info: $(OBJ_DIR) $(RSPROT_INFO_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/wire_player_info_test \
		$(RSPROT_DIR)/test/test_player_info_write.c $(RSPROT_INFO_OBJS) -lm
	./$(OBJ_DIR)/wire_player_info_test

# NPC_INFO_LARGE_V6: the 241 reader's 8-bit low-resolution deltas, against a
# record hand-packed in RSProx's read order (Brutus, index 4381 [640]).
.PHONY: test-osrs241-npcinfo-large
test-osrs241-npcinfo-large: $(OBJ_DIR) $(RSPROT_INFO_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/osrs241_npc_info_large_test $(TORIMEM_SRCS) \
		net/rev/test/osrs241_npc_info_large_test.c \
		net/proto/proto_info.c \
		$(RSPROT_INFO_OBJS) -lm
	./$(OBJ_DIR)/osrs241_npc_info_large_test

# osrs1 at codec level: golden bytes for the rev-1 table, its executor, its
# info streams and its client writers (net/rev/test/osrs1_codec_test.c).
.PHONY: test-osrs1-codec
test-osrs1-codec: $(OBJ_DIR) $(NET_CORE_OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/osrs1_codec_test \
		net/rev/test/osrs1_codec_test.c $(NET_CORE_OBJS) $(TORIMEM_SRCS) -lm
	./$(OBJ_DIR)/osrs1_codec_test

# NPC_INFO's typed customisations read their colours by the npc's type: two
# real recorded frames (rev 226, rev 234) and a rev 222 retype in the record.
.PHONY: test-npc-info-typed
test-npc-info-typed: $(OBJ_DIR) $(RSPROT_INFO_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/npc_info_typed_custom_test $(TORIMEM_SRCS) \
		net/rev/test/npc_info_typed_custom_test.c \
		net/proto/proto_info.c \
		$(RSPROT_INFO_OBJS) -lm
	./$(OBJ_DIR)/npc_info_typed_custom_test

# PLAYER_INFO's tail at every revision RSProt lays out for the server (241,
# 242, 243): player_info_layout_write from the revision's generated layout,
# read back by the client's generated reader for the same revision -- every
# block the server writes in one update (order, continuation bits, transforms).
test-player-info-layout: $(OBJ_DIR) $(RSPROT_INFO_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/player_info_layout_test \
		$(RSPROT_DIR)/test/test_player_info_write_layout.c $(RSPROT_INFO_OBJS) -lm
	./$(OBJ_DIR)/player_info_layout_test

# Golden client->server interface callback layouts. Kept independent of the
# world/server link so byte order, inner framing and typed-tail losslessness can
# fail directly rather than only as a click that appears to do nothing.
test-wire-if-inbound: $(OBJ_DIR) $(OBJ_DIR)/jbase37.o $(RSPROT_TEST_DEPS) $(OBJ_DIR)/rsprot_packets_unity.o
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -o $(OBJ_DIR)/wire_if_inbound_test \
		torirsserver/test/wire_if_inbound_test.c \
		torirsserver/wire/core/wire_if_inbound.c torirsserver/wire/core/wire_in.c \
		torirsserver/wire/osrs239/osrs239_inbound.c \
		$(OBJ_DIR)/jbase37.o $(OBJ_DIR)/rsprot_packets_unity.o $(RSPROT_TEST_DEPS) -lm
	./$(OBJ_DIR)/wire_if_inbound_test

# Full revision-239 RUNCLIENTSCRIPT argument alphabet. Literal bytes cover the
# scalar, array, string-array and long paths rather than round-tripping through
# a second implementation with the same possible mistake.
test-wire-runclientscript: $(OBJ_DIR) $(RSPROT_TEST_DEPS) $(OBJ_DIR)/rsprot_packets_unity.o
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -o $(OBJ_DIR)/wire_runclientscript_test \
		torirsserver/test/wire_runclientscript_test.c \
		torirsserver/wire/core/wire_runclientscript.c \
		$(OBJ_DIR)/rsprot_packets_unity.o $(RSPROT_TEST_DEPS) -lm
	./$(OBJ_DIR)/wire_runclientscript_test

# Every additional fixed-body rev239 model/interface setter. The expected
# bodies are independent literal RSProt fixtures, not a decode round-trip.
test-osrs239-interface-setters: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/osrs239_interface_setters_test \
		torirsserver/test/osrs239_interface_setters_test.c \
		torirsserver/wire/osrs239/osrs239_interface_setters.c $(RSPROT_BUF_SRC)
	./$(OBJ_DIR)/osrs239_interface_setters_test

test-osrs239-varp: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/osrs239_varp_test \
		torirsserver/test/osrs239_varp_test.c \
		torirsserver/wire/osrs239/osrs239_varp.c $(RSPROT_BUF_SRC)
	./$(OBJ_DIR)/osrs239_varp_test

# Server->client revision-239 interface authority and golden packet bodies.
# Expected bytes are literal fixtures taken from RSProt's encoders rather than
# decoded through a mirror of this implementation.
test-torirsserver-interface-state: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ToriRSServer_InterfaceStateTest \
		torirsserver/test/torirs_server_interface_state_test.c \
		torirsserver/torirs_server_interface_state.c $(RSPROT_BUF_SRC)
	./$(OBJ_DIR)/ToriRSServer_InterfaceStateTest

# The OSRS login block of a stock client, byte for byte against cf1cb42b's
# (net/test/login_osrs_golden.inc): the ToriRS agreement rides only in a
# block whose subVersion is ours (net/login/login_osrs_block.h).
.PHONY: test-login-osrs-golden
test-login-osrs-golden: $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/login_osrs_golden_test $(TORIMEM_SRCS) \
		net/test/login_osrs_golden_test.c $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o -lm
	./$(OBJ_DIR)/login_osrs_golden_test

# Two fresh processes log in on every generation's wire: no two cipher seeds
# are the same (net/system_random.h), and the OSRS block says so only
# of a seed that is the system's.
.PHONY: test-login-seed
test-login-seed: $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/login_seed_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		net/test/login_seed_test.c $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o -lm
	python3 net/test/login_seed_test.py $(TEST_RUNNER) ./$(OBJ_DIR)/login_seed_test$(PLATFORM_EXE_SUFFIX)

test-net-login: $(OBJ_DIR) $(NET_CORE_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/net_login_test $(TORIMEM_SRCS) \
		net/test/net_login_test.c $(NET_CORE_OBJS) -lm
	./$(OBJ_DIR)/net_login_test


# The clientscript-command packets, read back by RSProt's generated decoders.
.PHONY: test-net-out-clientscript-packets
test-net-out-clientscript-packets: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -o $(OBJ_DIR)/net_out_clientscript_packets_test \
		net/test/net_out_clientscript_packets_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/net_out_clientscript_packets_test

# Every client packet writer at every revision, as bytes (net/test/net_out_dump.c):
# diff two commits' output to see what a change to net_out.c sends.
.PHONY: net-out-dump
net-out-dump: $(OBJ_DIR) $(OBJS)
	@$(CC) $(CFLAGS) -o $(OBJ_DIR)/net_out_dump \
		net/test/net_out_dump.c $(OBJS_NO_MAIN) $(LDFLAGS)
	@./$(OBJ_DIR)/net_out_dump

test-net-out-resume: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/net_out_resume_test \
		net/test/net_out_resume_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/net_out_resume_test

# MESSAGE_PUBLIC of a line as it was typed: "wave:" and "green:" off it.
.PHONY: test-net-out-chat-line
test-net-out-chat-line: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/net_out_chat_line_test \
		net/test/net_out_chat_line_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/net_out_chat_line_test

# Where a wave puts each letter of a line over a head, and which colour it has.
.PHONY: test-overhead-speech
test-overhead-speech: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/overhead_speech_test \
		game/test/rs_overhead_speech_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/overhead_speech_test

# CAM_MOVETO_ARC's path (render/cam_arc.h, deob class561): header-only.
.PHONY: test-cam-arc
test-cam-arc: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cam_arc_test render/test/cam_arc_test.c -lm
	./$(OBJ_DIR)/cam_arc_test

# The editor free camera's scene clamp (app/app_camera_clamp.h): header-only.
.PHONY: test-cam-clamp
test-cam-clamp: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/cam_clamp_test app/test/cam_clamp_test.c -lm
	./$(OBJ_DIR)/cam_clamp_test

# Decode RSProx recordings at their own revision (227-241) with the generated
# executors, packet by packet: `RECORDINGS="a.bin.gz b.bin.gz"`. Not a suite
# test -- it needs recordings, which are not in the tree.
.PHONY: rsprox-multirev-check
rsprox-multirev-check: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -o $(OBJ_DIR)/rsprox_multirev_check \
		net/test/rsprox_multirev_check.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/rsprox_multirev_check $(RECORDINGS)

# An RSProx recording played through the replay transport into a real rev-241
# network: the answered handshake, the mirrored cipher, the map-build barrier
# and the closing LOGOUT (platform/net_transport_replay.c).
.PHONY: test-rsprox-replay
test-rsprox-replay: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rsprox_replay_test \
		net/test/rsprox_replay_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/rsprox_replay_test

# The replay scrubber's world ledger (replay/replay_ledger*.c): scenes, zone-op
# intervals and entity keys folded offline from a recording. Compiled here, not
# in the client's source list, and linked against the net core only: the ledger
# is a pure function of the recording and the revision table.
REPLAY_LEDGER_ONLY_SRCS = replay/replay_ledger.c replay/replay_ledger_entity.c \
	replay/replay_ledger_verify.c net/rsprox_recording.c

# Over a synthetic rev-241 recording: interval invariants, the live set against
# the full history, a key advanced to P against a fold from 0, the npc list's
# order, and the session's player table untouched.
.PHONY: test-replay-ledger
test-replay-ledger: $(OBJ_DIR) $(NET_CORE_OBJS)
	$(CC) $(CFLAGS) -UNDEBUG $(RSPROT_INCLUDES) -o $(OBJ_DIR)/replay_ledger_test $(TORIMEM_SRCS) \
		replay/test/replay_ledger_test.c $(REPLAY_LEDGER_ONLY_SRCS) \
		$(NET_CORE_OBJS) -lm
	./$(OBJ_DIR)/replay_ledger_test

# The same equalities on real recordings, with a size and timing report:
# `RECORDINGS="a.bin b.bin.gz"`. Not a suite test -- it needs recordings.
# `NPC_CACHE=<dat2 dir>` (the recordings' revision's cache) answers the typed
# npc customisation blocks from its npc configs (replay/replay_npc_types.c).
.PHONY: replay-ledger-check
replay-ledger-check: $(OBJ_DIR) $(NET_CORE_OBJS)
	$(CC) $(CFLAGS) -UNDEBUG $(RSPROT_INCLUDES) -o $(OBJ_DIR)/replay_ledger_check $(TORIMEM_SRCS) \
		replay/test/replay_ledger_check.c $(REPLAY_LEDGER_ONLY_SRCS) replay/replay_npc_types.c \
		$(NET_CORE_OBJS) -lm
	NPC_CACHE="$(NPC_CACHE)" ./$(OBJ_DIR)/replay_ledger_check $(RECORDINGS)

# The replay scrubber's timeline (replay/replay_timeline.c) over a synthetic
# rev-241 recording: the tick table, the time maps across a stall, the lanes,
# next / previous mark, the density pyramid and the page's timeline() JSON.
.PHONY: test-replay-timeline
test-replay-timeline: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/replay_timeline_test \
		replay/test/replay_timeline_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/replay_timeline_test

# The replay scrubber's playhead (replay/replay_scrub.c) driving the replay
# transport into a real rev-241 network: seeks forward and back (a restart from
# the login) land on the exact tick boundary, a hold stops the clock at one,
# step, a seek replaced in flight, and normal playback unchanged.
.PHONY: test-replay-scrub
test-replay-scrub: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/replay_scrub_test \
		replay/test/replay_scrub_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/replay_scrub_test

# Packet groups across a seek on a real recording (not a suite test: it needs
# one): every group adds up as the transport frames it; every group whose
# members arrive after its header is held open in a real network by the
# replay transport, a seek is begun inside it, and the seek must land with
# no byte counted into the group that its header did not state.
#   make -C src OPT=1 PLATFORM_OBJ_BASE=<objdir> replay-group-check RECORDINGS=<file.bin>
.PHONY: replay-group-check
replay-group-check: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/replay_group_check \
		replay/test/replay_group_check.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/replay_group_check $(RECORDINGS)

# The real client replays a real recording headless for REPLAY_EXIT_FRAMES
# frames and exits through App_Shutdown under TORIRS_MEM_STRICT=1, where a
# block any group still holds at exit is fatal: every table the replay lane
# fills (recording 96 boots the encrypted osrs227 cache, so the map keys too)
# has an owner that frees it. Not a suite test -- it needs a recording:
#   make -C src OPT=1 PLATFORM_OBJ_BASE=<b> PLATFORM_TARGET=<b>_opt/torirs <b>_opt/torirs
#   make -C src OPT=1 PLATFORM_OBJ_BASE=<b> replay-exit-check REPLAY_EXIT_BINARY=<b>_opt/torirs
REPLAY_EXIT_BINARY ?= $(TARGET)
REPLAY_EXIT_RECORDING ?= $(HOME)/.rsprox/binary/archive/96.bin
REPLAY_EXIT_FRAMES ?= 300
.PHONY: replay-exit-check
replay-exit-check: $(OBJ_DIR)
	cd $(REPO_ROOT) && env SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy TORIRS_PLUGINS=0 \
		TORIRS_PREFS="$(CURDIR)/$(OBJ_DIR)/replay_exit_prefs.ini" \
		TORIRS_EDITOR_LAYOUT="$(CURDIR)/$(OBJ_DIR)/replay_exit_layout.ini" \
		TORIRS_MAX_FRAMES=$(REPLAY_EXIT_FRAMES) TORIRS_MEM_STRICT=1 \
		"$(CURDIR)/$(REPLAY_EXIT_BINARY)" --manifest manifests/manifest_$(OSRS_REV)_replay.ini \
		--replay "$(REPLAY_EXIT_RECORDING)" --soft3d > "$(CURDIR)/$(OBJ_DIR)/replay_exit.log" 2>&1 \
		|| { grep "torimem" "$(CURDIR)/$(OBJ_DIR)/replay_exit.log"; echo "replay-exit-check FAILED"; exit 1; }
	@echo "replay-exit-check: $(REPLAY_EXIT_FRAMES) frames, nothing held at exit"

# A fast seek against linear play on a real recording: the private client
# runs each tick twice (TORIRS_REPLAY_SEEK=fullsim, then fast) and every
# --replay-digest domain is compared at the tick and 64 ticks later
# (replay/test/replay_seek_check.py). Not a suite test -- it needs a recording
# and a built client:
#   make -C src OPT=1 PLATFORM_OBJ_BASE=build_seek_opt PLATFORM_TARGET=build_seek_opt/torirs build_seek_opt/torirs
#   make -C src OPT=1 PLATFORM_OBJ_BASE=build_seek_opt replay-seek-check RECORDING=<file.bin> TICKS="t1 t2 ..."
# (the objdir is named so that this make's object verification looks at the
# private objdir, not the shared default). Optional: CHASE_CYCLES=1..30, OUT=<dir>,
# MANIFEST=<ini>.
REPLAY_SEEK_CHECK_BINARY ?= build_seek_opt/torirs
.PHONY: replay-seek-check
replay-seek-check:
	cd $(REPO_ROOT) && python3 -I $(SRC_DIR)/replay/test/replay_seek_check.py \
		"$(CURDIR)/$(REPLAY_SEEK_CHECK_BINARY)" "$(RECORDING)" "$(TICKS)" "$(MANIFEST)" \
		"$(CHASE_CYCLES)" "$(OUT)"

# Session checkpoints (replay/replay_checkpoint.h) on a real recording, with
# the real client headless, in an object directory of its own: the take /
# restore / take round trip and the two-pass completeness check per window
# (K,N: no REBUILD inside), a backward seek and a one-tick back-step through
# checkpoints compared by session digest with a seek from the login, and the
# stalled-seek watchdog. replay/test/replay_checkpoint_check.py says how.
CKPT_CHECK_RECORDING ?= $(HOME)/.rsprox/binary/archive/96.bin
CKPT_CHECK_WINDOWS ?= 1000,150 2110,130
.PHONY: replay-checkpoint-check
replay-checkpoint-check:
	$(MAKE) OPT=1 PLATFORM_OBJ_BASE=build_ckptcheck PLATFORM_TARGET=build_ckptcheck/torirs build_ckptcheck/torirs
	cd $(REPO_ROOT) && python3 -I $(SRC_DIR)/replay/test/replay_checkpoint_check.py \
		"$(SRC_DIR)/build_ckptcheck/torirs" "$(CKPT_CHECK_RECORDING)" manifests/manifest_$(OSRS_REV)_replay.ini \
		$(CKPT_CHECK_WINDOWS)

# Full login -> GAME -> parsed-packet pipeline through a scripted mock server.
test-net-loopback: $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/net_loopback_test $(TORIMEM_SRCS) \
		net/test/net_loopback_test.c net/test/mock_server.c \
		$(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o -lm
	./$(OBJ_DIR)/net_loopback_test

# osrs1 end to end: the client's JS5 client and network layer against the
# rev-1 test server (tools/os1_dummy_server) on a free port, over sockets.
test-os1-e2e: $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o js5-server
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/os1_e2e_client $(TORIMEM_SRCS) \
		net/test/os1_e2e_client.c js5/js5.c js5/js5_rscache.c platform/sockstream.c \
		platform/platform_mdns.c $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o \
		$(JS5_SOCKET_LIBS) -lm
	python3 -I $(REPO_ROOT)/tools/os1_dummy_server/run_e2e.py $(SRC_DIR)/$(OBJ_DIR)/os1_e2e_client \
		$(SRC_DIR)/$(OBJ_DIR)/js5_server$(JS5_EXE_SUFFIX)

# osrs1 against this repo's own server: torirsserver --rev osrs1 booted from
# the OS1 world's pair on a free port, the same harness logging in, walking and
# logging out (tools/os1_dummy_server/run_torirsserver.py).
#
# It needs the OS1 pair, and nothing of the 243 tree (no torirsserver-servpack):
#   make torirsserver-servcache-world WORLD=osrs1 TORIRSSERVER_CONTENT_DIR=<tree>
# writes $(WORLD_SERVCACHE_OUT)/{client,server}; this target boots from them
# with TORIRSSERVER_CONTENT=<tree> (the same TORIRSSERVER_CONTENT_DIR) and
# presses OS1's logout button (182:6). A new character stands in Lumbridge
# (TORIRSSERVER_TUTORIAL_HOME). It refuses to run, naming the command, when the
# pair is not there.
.PHONY: test-os1-torirsserver
# (`torirsserver`, not $(TORIRSSERVER_BIN): that variable is defined further
# down, and a prerequisite list is expanded where it is read.)
test-os1-torirsserver: $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o torirsserver
	@if [ ! -d $(WORLD_SERVCACHE_OUT)/client ] || [ ! -d $(WORLD_SERVCACHE_OUT)/server ]; then \
		echo "test-os1-torirsserver: no OS1 pair in $(WORLD_SERVCACHE_OUT); build it first:" >&2; \
		echo "  make -C src torirsserver-servcache-world WORLD=osrs1 TORIRSSERVER_CONTENT_DIR=<content tree>" >&2; \
		exit 1; \
	fi
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/os1_e2e_client $(TORIMEM_SRCS) \
		net/test/os1_e2e_client.c js5/js5.c js5/js5_rscache.c platform/sockstream.c \
		platform/platform_mdns.c $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o \
		$(JS5_SOCKET_LIBS) -lm
	TORIRSSERVER_CACHE=$(WORLD_SERVCACHE_OUT)/client \
	TORIRSSERVER_SERVER_CACHE=$(WORLD_SERVCACHE_OUT)/server \
	TORIRSSERVER_CONTENT=$(WORLD_TREE) OS1_E2E_LOGOUT_COM=182:6 \
	python3 -I $(REPO_ROOT)/tools/os1_dummy_server/run_torirsserver.py \
		$(SRC_DIR)/$(TORIRSSERVER_BIN) $(SRC_DIR)/$(OBJ_DIR)/os1_e2e_client

test-inv: $(OBJ_DIR) inv/inv_manager.c inv/inv_manager_test.c
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/inv_manager_test $(TORIMEM_SRCS) inv/inv_manager.c inv/inv_manager_test.c
	./$(OBJ_DIR)/inv_manager_test

test-world: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/world -I$(SRC_DIR)/world/test -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/world_test $(TORIMEM_SRCS) \
		world/entity_pool.c world/world_entity.c world/entity_pathing.c \
		world/entity_registry.c world/world_pickset.c world/world.c world/world_cycle.c world/wev_deck.c world/worldview.c \
		world/map/heightmap.c world/map/collision_map.c \
		world/map/minimap.c painters/painters.c painters/scene_occluders.c engine/world_builder/world_paint.c \
		features/features.c world/world_wire.c painters/painters_wire.c \
		world/test/world_test_unit.c world/test/world_test_sim.c \
		world/test/world_test_route.c world/test/world_test_wire.c world/test/world_test_main.c \
		$(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/world_test

# An npc's body customisation keeps every model the wire sent: 0, 8, 9 and 255
# read back whole, through a replacement, both despawns and World_Free (FAULTS
# E12). CFLAGS as given, so OPT=1 runs it with asserts compiled out.
.PHONY: test-npc-body-models
test-npc-body-models: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/world -I$(SRC_DIR)/world/test -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/npc_body_models_test $(TORIMEM_SRCS) \
		world/entity_pool.c world/world_entity.c world/entity_pathing.c \
		world/entity_registry.c world/world_pickset.c world/world.c world/world_cycle.c world/wev_deck.c world/worldview.c \
		world/map/heightmap.c world/map/collision_map.c \
		world/map/minimap.c painters/painters.c painters/scene_occluders.c engine/world_builder/world_paint.c \
		features/features.c world/test/npc_body_models_test.c \
		$(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/npc_body_models_test

# An actor's attached graphics are kept per wire slot, every slot byte its own
# (the rev-239 actor's table keyed by slot): slots 0, 7, 8, 9, 12 and 255 read
# back apart, replace and clear singly, and the lists go with both despawns and
# World_Free. CFLAGS as given, so OPT=1 runs it with asserts compiled out.
.PHONY: test-spotanim-slots
test-spotanim-slots: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/world -I$(SRC_DIR)/world/test -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/spotanim_slots_test $(TORIMEM_SRCS) \
		world/entity_pool.c world/world_entity.c world/entity_pathing.c \
		world/entity_registry.c world/world_pickset.c world/world.c world/world_cycle.c world/wev_deck.c world/worldview.c \
		world/map/heightmap.c world/map/collision_map.c \
		world/map/minimap.c painters/painters.c painters/scene_occluders.c engine/world_builder/world_paint.c \
		features/features.c world/test/spotanim_slots_test.c \
		$(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/spotanim_slots_test

test-pick: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/pick_face_test \
		render/test/pick_face_test.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/pick_face_test

# The terrain pick's level guard. Links the world the same way test-world does,
# because the guard's whole subject is a bridge column's tile flags.
test-pick-level: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/pick_level_test $(TORIMEM_SRCS) \
		render/test/pick_level_test.c render/torirs_pick.c \
		world/entity_pool.c world/world_entity.c world/entity_pathing.c \
		world/entity_registry.c world/world_pickset.c world/world.c world/world_cycle.c world/wev_deck.c \
		world/worldview.c world/wev.c \
		world/map/heightmap.c world/map/collision_map.c \
		world/map/minimap.c painters/painters.c painters/scene_occluders.c engine/world_builder/world_paint.c \
		features/features.c \
		$(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/pick_level_test

.PHONY: test-wev-deck-objstack
test-wev-deck-objstack: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/wev_deck_objstack_test $(TORIMEM_SRCS) \
		world/test/wev_deck_objstack_test.c \
		world/entity_pool.c world/world_entity.c world/entity_pathing.c \
		world/entity_registry.c world/world_pickset.c world/world.c world/world_cycle.c world/wev_deck.c \
		world/worldview.c world/wev.c \
		world/map/heightmap.c world/map/collision_map.c \
		world/map/minimap.c painters/painters.c painters/scene_occluders.c engine/world_builder/world_paint.c \
		features/features.c \
		$(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/wev_deck_objstack_test

.PHONY: test-world-player-hidden
test-world-player-hidden: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/world_player_hidden_test $(TORIMEM_SRCS) \
		world/test/world_player_hidden_test.c \
		world/entity_pool.c world/world_entity.c world/entity_pathing.c \
		world/entity_registry.c world/world_pickset.c world/world.c world/world_cycle.c world/wev_deck.c \
		world/worldview.c world/wev.c \
		world/map/heightmap.c world/map/collision_map.c \
		world/map/minimap.c painters/painters.c painters/scene_occluders.c engine/world_builder/world_paint.c \
		features/features.c \
		$(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/world_player_hidden_test

.PHONY: test-wev-population
test-wev-population: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/wev_population_test $(TORIMEM_SRCS) \
		world/test/wev_population_test.c \
		world/entity_pool.c world/world_entity.c world/entity_pathing.c \
		world/entity_registry.c world/world_pickset.c world/world.c world/world_cycle.c world/wev_deck.c \
		world/worldview.c world/wev.c \
		world/map/heightmap.c world/map/collision_map.c \
		world/map/minimap.c painters/painters.c painters/scene_occluders.c engine/world_builder/world_paint.c \
		features/features.c \
		$(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/wev_population_test

test-trig-tables-share: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/trig_tables_share_test \
		render/test/trig_tables_share_test.c \
		$(TORIDRAW_DIR)/graphics/shared_tables.c $(TORIDRAW_DIR)/toridraw_math.c \
		$(RSCACHE_DIR)/src/datatypes/noise.c -lm
	./$(OBJ_DIR)/trig_tables_share_test

test-painters-occluders: $(OBJ_DIR) $(OBJ_DIR)/occluder_buildmap.o $(OBJ_DIR)/heightmap.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/painters -I$(SRC_DIR)/engine/world_builder \
		-o $(OBJ_DIR)/painters_test_occluders $(TORIMEM_SRCS) \
		painters/test/painters_test_occluders.c \
		painters/scene_occluders.c \
		$(OBJ_DIR)/occluder_buildmap.o $(OBJ_DIR)/heightmap.o
	./$(OBJ_DIR)/painters_test_occluders

test-painters-terrain-levels: $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/painters \
		-o $(OBJ_DIR)/painters_test_terrain_levels $(TORIMEM_SRCS) \
		painters/test/painters_test_terrain_levels.c \
		painters/painters.c painters/painters_cull_project.c painters/scene_occluders.c \
		$(TORIDRAW_DIR)/graphics/shared_tables.c
	./$(OBJ_DIR)/painters_test_terrain_levels

test-painters-ground-decor: $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/painters \
		-o $(OBJ_DIR)/painters_test_ground_decor_dynamic $(TORIMEM_SRCS) \
		painters/test/painters_test_ground_decor_dynamic.c \
		painters/painters.c painters/painters_cull_project.c painters/scene_occluders.c \
		$(TORIDRAW_DIR)/graphics/shared_tables.c
	./$(OBJ_DIR)/painters_test_ground_decor_dynamic

# Painter descent into nested world views (sailing, SAILING_PLAN C3): a boat's
# painter run to completion between BEGIN_WORLD/END_WORLD, in the PARENT
# painter's draw order (a loc behind the boat before the pair, a loc in front
# after it), plus the two refusals that must still balance the marker stream
# (unbound view, A -> B -> A cycle), nesting to the 16-view registry bound on
# the explicit stack, and zero-boat parity. Bare painter, no cache, no world.
#
# C5 extends the same family to actors: an actor routed onto a deck emits
# between that boat's markers and one left ashore does not, plus the deck <->
# parent transform and the half-open footprint that decide which of the two an
# actor is (world/wev_deck.c -- pure arithmetic, still no cache and no world).
# The painter's per-cycle dynamic pass: the scenery pool must not grow across
# frames (the static high-water hands dynamic nodes back), and the registration
# journal (TORIRS_PAINTER_DYN_SKIP) must paint byte-identical streams whether a
# cycle was skipped or rebuilt. Bare painter, no cache, no world.
test-painters-dynamic-pool: $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/painters \
		-o $(OBJ_DIR)/painters_dynamic_pool_test $(TORIMEM_SRCS) \
		engine/test/painters_dynamic_pool_test.c \
		painters/painters.c painters/painters_cull_project.c painters/scene_occluders.c \
		$(TORIDRAW_DIR)/graphics/shared_tables.c
	./$(OBJ_DIR)/painters_dynamic_pool_test

test-painters-world-entity: $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/painters \
		-o $(OBJ_DIR)/painters_test_world_entity $(TORIMEM_SRCS) \
		painters/test/painters_test_world_entity.c \
		painters/painters.c painters/painters_cull_project.c painters/scene_occluders.c \
		world/wev_deck.c \
		$(TORIDRAW_DIR)/graphics/shared_tables.c
	./$(OBJ_DIR)/painters_test_world_entity

# The painter's index ceilings (painters.h PAINTER_INDEX_WIDE): 40,000 locs past
# the old int16 ceiling name their own elements and unlink cleanly cycle after
# cycle (the 4x4-window spawn-preview hang, 2026-12-13); an add at a lowered
# ceiling is refused, counted and links nothing; a cycled chain is cut, not
# walked forever. Built twice: wide (the default) and narrow (the phone's
# int16, where the same adds stop at 32,767). Bare painter, no cache, no world.
.PHONY: test-painters-index-ceiling
test-painters-index-ceiling: $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/painters \
		-o $(OBJ_DIR)/painters_test_index_ceiling $(TORIMEM_SRCS) \
		painters/test/painters_test_index_ceiling.c \
		painters/painters.c painters/painters_cull_project.c painters/scene_occluders.c \
		$(TORIDRAW_DIR)/graphics/shared_tables.c
	./$(OBJ_DIR)/painters_test_index_ceiling
	$(CC) $(CFLAGS) -DPAINTER_INDEX_WIDE=0 -I$(SRC_DIR)/painters \
		-o $(OBJ_DIR)/painters_test_index_ceiling_narrow $(TORIMEM_SRCS) \
		painters/test/painters_test_index_ceiling.c \
		painters/painters.c painters/painters_cull_project.c painters/scene_occluders.c \
		$(TORIDRAW_DIR)/graphics/shared_tables.c
	./$(OBJ_DIR)/painters_test_index_ceiling_narrow

.PHONY: test-sailing-paint-order
test-sailing-paint-order: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -o $(OBJ_DIR)/sailing_paint_order_test $(TORIMEM_SRCS) \
		game/test/sailing_paint_order_test.c
	./$(OBJ_DIR)/sailing_paint_order_test

.PHONY: test-wev-visibility
test-wev-visibility: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/wev_visibility_test \
		world/test/wev_visibility_test.c $(WORLD_MODULE_SRCS) $(WORLD_MODULE_DEPS) -lm
	./$(OBJ_DIR)/wev_visibility_test

# The model tests link no platform, so they deliberately exercise the internal
# BUFFER fallback. Strip every external executor advertised by the selected
# platform; otherwise a macOS test compile, for example, selects BROWSER while
# this focused harness quite correctly links no browser transport or executor.
CHROME_EXEC_TEST_CFLAGS = -UTORIRS_CHROME_EXEC_WEB_AVAILABLE \
	-UTORIRS_CHROME_EXEC_BROWSER_AVAILABLE

UITREE_TEST_ENV =
ifneq ($(strip $(ASAN_DYLD_SHIM)),)
UITREE_TEST_ENV = DYLD_INSERT_LIBRARIES=$(abspath $(ASAN_DYLD_SHIM))
endif

test-uitree: $(OBJ_DIR) $(ASAN_DYLD_SHIM)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(SRC_DIR)/ui -I$(SRC_DIR)/ui/test -o $(OBJ_DIR)/uitree_test $(TORIMEM_SRCS) \
		ui/uitree.c ui/uitree_checkpoint.c ui/uitree_hook.c ui/uitree_component_options.c engine/torirs_component_hook.c ui/uitree_layout.c ui/uitree_build.c ui/uitree_host.c ui/uitree_frame.c ui/uitree_role.c \
		ui/uitree_input.c ui/uitree_hover.c ui/uitree_scroll.c ui/uitree_emit.c \
		ui/uitree_inv_view.c ui/uitree_obj_cell.c ui/uitree_cross.c ui/uitree_ink.c ui/uitree_minimenu.c \
		ui/torirs_chrome_inkwell.c \
		ui/uitree_hovertext.c ui/uitree_debug_overlay.c \
		ui/uitree_interact.c input/torirs_input.c input/torirs_keymap.c \
		ui/test/uitree_test_main.c ui/test/uitree_test_canvas.c ui/test/uitree_test_canvas_floor.c ui/uitree_canvas_floor.c ui/test/uitree_test_overlay_off_canvas.c ui/test/uitree_test_overlay_retain.c ui/test/uitree_test_dirty.c ui/test/uitree_test_frame_metadata.c ui/test/uitree_test_widget_anchor.c ui/test/uitree_test_widget_skin.c ui/test/uitree_test_layer_clip.c ui/test/uitree_test_held_drag.c ui/test/uitree_test_anchor_reorder.c ui/test/uitree_test_widget_idempotent.c ui/test/uitree_test_owned_budget.c ui/test/uitree_test_input_walk.c ui/test/uitree_test_visible_children.c \
		ui/test/uitree_test_walk.c ui/test/uitree_test_mounted_world.c \
		ui/test/uitree_test_hover.c \
		ui/test/uitree_test_layout_build.c ui/test/uitree_test_mount_layout.c ui/test/uitree_test_mutate_emit.c \
		ui/test/uitree_test_drag.c ui/test/uitree_test_scroll_hit.c \
		ui/test/uitree_test_drag_scrolled.c ui/test/uitree_test_emit_icons.c \
		ui/test/uitree_test_emit_golden.c \
		ui/test/uitree_test_minimenu.c ui/test/uitree_test_keys.c \
		ui/test/uitree_test_input_field.c ui/test/uitree_test_plugin_contract.c \
		ui/test/uitree_test_id_index.c ui/test/uitree_test_component_params.c \
		ui/test/uitree_test_open_close.c ui/test/uitree_test_bounded.c ui/test/uitree_test_live_sets.c ui/test/uitree_test_hook_store.c \
		ui/test/uitree_test_debug_overlay.c \
		ui/test/uitree_test_chrome_exec.c ui/torirs_chrome_exec.c \
		ui/test/uitree_test_chrome_panel_draw.c ui/torirs_chrome_panel_draw.c \
		ui/torirs_chrome_rail.c \
		ui/torirs_chrome_exec_kind.c \
		ui/test/uitree_test_chrome_shell.c ui/torirs_chrome_shell.c \
		ui/torirs_chrome_mirror.c \
		$(CHROME_EXEC_TEST_CFLAGS) \
		ui/test/uitree_test_entity_overlay_order.c \
		ui/test/uitree_test_server_viewport.c ui/test/uitree_test_frame.c \
		ui/test/uitree_test_roles.c \
		ui/test/uitree_test_scripted_overlay.c render/torirs_arc.c -lm
	$(UITREE_TEST_ENV) ./$(OBJ_DIR)/uitree_test

# The attached plugin pane's WINDOW-SIZE policy alone (grow only where the
# display has room, never while maximised, Close gives back what was grown,
# the pump relayouts a pane that changed inside the frame). This is platform
# window geometry only; plugin chrome itself is presented by a web executor.
.PHONY: test-sdl-chrome-geometry
ifneq ($(filter $(PLATFORM),macos linux),)
test-sdl-chrome-geometry: $(OBJ_DIR)
	$(CC) $(CFLAGS) $(PLATFORM_OBJC_CFLAGS) -o $(OBJ_DIR)/sdl_chrome_geometry_test $(TORIMEM_SRCS) \
		platform/test/sdl_chrome_geometry_test.c platform/platform_sdl2.c \
		$(PLATFORM_OBJC_SRCS) \
		ui/torirs_chrome_rail.c ui/torirs_chrome_picture.c ui/torirs_chrome_bake.c engine/torirs_chrome_ui_fonts_baked.c engine/torirs_chrome_skin_baked.c engine/torirs_chrome_skin_tiers.c \
		platform/platform_app_icon.c cmd/cmdbus.c cmd/cmdring.c \
		input/torirs_keymap.c input/torirs_touch.c input/torirs_gesture.c $(LDFLAGS)
	SDL_VIDEODRIVER=dummy ./$(OBJ_DIR)/sdl_chrome_geometry_test
else
test-sdl-chrome-geometry:
	@echo "test-sdl-chrome-geometry requires PLATFORM=macos or PLATFORM=linux"
	@false
endif

# The SDL desktop's wheel events on the command bus: the integer wheel as it
# always was, the exact deltas (TORIRS_CMD_INPUT_SCROLL) beside it with the
# trackpad and natural-scrolling flags, no pinch from a fingerless gesture.
.PHONY: test-sdl-gesture
ifneq ($(filter $(PLATFORM),macos linux),)
test-sdl-gesture: $(OBJ_DIR)
	$(CC) $(CFLAGS) $(PLATFORM_OBJC_CFLAGS) -UNDEBUG -o $(OBJ_DIR)/sdl_gesture_test $(TORIMEM_SRCS) \
		platform/test/sdl_gesture_test.c platform/platform_sdl2.c \
		$(PLATFORM_OBJC_SRCS) \
		ui/torirs_chrome_rail.c ui/torirs_chrome_picture.c ui/torirs_chrome_bake.c engine/torirs_chrome_ui_fonts_baked.c engine/torirs_chrome_skin_baked.c engine/torirs_chrome_skin_tiers.c \
		platform/platform_app_icon.c cmd/cmdbus.c cmd/cmdring.c \
		input/torirs_keymap.c input/torirs_touch.c input/torirs_gesture.c $(LDFLAGS)
	SDL_VIDEODRIVER=dummy ./$(OBJ_DIR)/sdl_gesture_test
else
test-sdl-gesture:
	@echo "test-sdl-gesture requires PLATFORM=macos or PLATFORM=linux"
	@false
endif

# The SDL desktop's native rail and surface page (no embedded browser): rail
# presses, the pop-out mark and the aux window's close box against a fake
# strip. Host-only C; TORIRS_SURFACE_TEST_BMP=<path> dumps the painted strip.
.PHONY: test-chrome-surface-sdl
test-chrome-surface-sdl: $(OBJ_DIR)
	$(CC) $(CFLAGS) -DTORIRS_CHROME_SURFACE_SDL=1 -UNDEBUG \
		-o $(OBJ_DIR)/chrome_surface_sdl_test $(TORIMEM_SRCS) \
		ui/test/torirs_chrome_surface_sdl_test.c ui/torirs_chrome_surface_sdl.c \
		ui/torirs_chrome_rail.c engine/torirs_chrome_skin_baked.c engine/torirs_chrome_skin_tiers.c \
		$(REPO_ROOT)/3rd/bmp/bmp.c
	./$(OBJ_DIR)/chrome_surface_sdl_test

# Where a mouse press lands in the layout against where the present draws it
# (raid seam25, watched_client_mouse_mapping): the pure mapping
# (platform/platform_pointer_map.h) across density, pane, title/in-game layout
# and window size, then platform_sdl2.c's own MapMouse under the dummy driver
# at 1x and at a claimed 2x drawable (TORIRS_SIM_PIXEL_DENSITY=2).
.PHONY: test-sdl-pointer-map
ifneq ($(filter $(PLATFORM),macos linux),)
test-sdl-pointer-map: $(OBJ_DIR)
	$(CC) $(CFLAGS) $(PLATFORM_OBJC_CFLAGS) -o $(OBJ_DIR)/sdl_pointer_map_test $(TORIMEM_SRCS) \
		platform/test/sdl_pointer_map_test.c platform/platform_sdl2.c \
		$(PLATFORM_OBJC_SRCS) \
		ui/torirs_chrome_rail.c ui/torirs_chrome_picture.c ui/torirs_chrome_bake.c engine/torirs_chrome_ui_fonts_baked.c engine/torirs_chrome_skin_baked.c engine/torirs_chrome_skin_tiers.c \
		platform/platform_app_icon.c cmd/cmdbus.c cmd/cmdring.c \
		input/torirs_keymap.c input/torirs_touch.c input/torirs_gesture.c $(LDFLAGS)
	SDL_VIDEODRIVER=dummy ./$(OBJ_DIR)/sdl_pointer_map_test
	SDL_VIDEODRIVER=dummy TORIRS_SIM_PIXEL_DENSITY=2 ./$(OBJ_DIR)/sdl_pointer_map_test
else
test-sdl-pointer-map:
	@echo "test-sdl-pointer-map requires PLATFORM=macos or PLATFORM=linux"
	@false
endif

# What PlatformWindow_SetTextInput(off) may do on a backend with no on-screen
# keyboard: nothing. This needs only the platform window/input path.
.PHONY: test-sdl-text-input
ifneq ($(filter $(PLATFORM),macos linux),)
test-sdl-text-input: $(OBJ_DIR)
	$(CC) $(CFLAGS) $(PLATFORM_OBJC_CFLAGS) -o $(OBJ_DIR)/sdl_text_input_test $(TORIMEM_SRCS) \
		platform/test/sdl_text_input_test.c platform/platform_sdl2.c \
		$(PLATFORM_OBJC_SRCS) \
		ui/torirs_chrome_rail.c ui/torirs_chrome_picture.c ui/torirs_chrome_bake.c engine/torirs_chrome_ui_fonts_baked.c engine/torirs_chrome_skin_baked.c engine/torirs_chrome_skin_tiers.c \
		platform/platform_app_icon.c cmd/cmdbus.c cmd/cmdring.c \
		input/torirs_keymap.c input/torirs_touch.c input/torirs_gesture.c $(LDFLAGS)
	SDL_VIDEODRIVER=dummy ./$(OBJ_DIR)/sdl_text_input_test
else
test-sdl-text-input:
	@echo "test-sdl-text-input requires PLATFORM=macos or PLATFORM=linux"
	@false
endif

# Font markup grammar + the rules it strokes (<str>, <u>), rasterised into a
# plain buffer with the baked font. Pixel-level, but needs no cache and no
# renderer â ToriDraw2D_DrawString writes the buffer itself.
test-font-markup: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/font_markup_test \
		ui/test/font_markup_test.c engine/torirs_debug_font_baked.c \
		$(BMP_DIR)/bmp.c \
		$(TORIDRAW_UNITY_LINK_OBJS) -lm
	$(UITREE_TEST_ENV) ./$(OBJ_DIR)/font_markup_test

# Debug-overlay raster tests: display list -> emit desc -> ToriRS_Frame -> Soft3D,
# with the *baked* fonts, one BMP per feature into build/. This is the only test
# that proves the pictures are right (baselines, scissor boxes, the slot -> font
# mapping); test-uitree covers the model. It links the real frame translator and
# the real software rasteriser but NOT world.c â torirs_frame.c only reaches the
# two World_* symbols on the UITREE_EMIT_WORLD path, which an overlay-only emit
# buffer never takes, and the test closes the link itself rather than dragging
# painters/collision/heightmap/minimap into a rectangles-and-text test.
# Shared browser protocol serializer/parser, with a fake PlatformWindow
# transport. This runs on every host; WebView2/MSHTML engine tests are separate.
.PHONY: test-chrome-browser-exec
test-chrome-browser-exec: $(OBJ_DIR)
	$(CC) $(CFLAGS) -DTORIRS_CHROME_EXEC_BROWSER_AVAILABLE=1 \
		-o $(OBJ_DIR)/chrome_browser_exec_test $(TORIMEM_SRCS) \
		ui/test/torirs_chrome_exec_browser_test.c \
		ui/torirs_chrome_exec_winbrowser.c ui/torirs_chrome_mirror.c
	./$(OBJ_DIR)/chrome_browser_exec_test

# The web executor's half of the skin: the real base64 encoder over the real
# bake, decoded back and checked for what the pixels MEAN. See the file comment
# on why a byte-order slip is invisible to every other test.
#
# ui/torirs_chrome_exec_web.c is a web-lane source, and it compiles natively
# because it stubs EM_JS itself -- which is what lets this run on the host.
.PHONY: test-chrome-web-skin
test-chrome-web-skin: $(OBJ_DIR)
	$(CC) $(CFLAGS) -Wno-unused-parameter -o $(OBJ_DIR)/chrome_web_skin_test $(TORIMEM_SRCS) \
		ui/test/uitree_test_chrome_web_skin.c \
		ui/torirs_chrome_mirror.c engine/torirs_chrome_skin_baked.c engine/torirs_chrome_skin_tiers.c
	./$(OBJ_DIR)/chrome_web_skin_test

# The web panel channel: the wire codec, and a two-tab handshake driven through
# the real torirs_channel.js with two fake windows. Node only -- no browser, no
# wasm, no build step, because the channel deliberately has none of those.
.PHONY: test-web-channel
test-web-channel:
	node plugin_chrome/test/runtime_test.js
	node plugin_chrome/test/runtime_legacy_test.js
	node plugin_chrome/test/compat_test.js
	node web/test/channel_codec_test.js
	node web/test/channel_handshake_test.js
	node web/test/chrome_enum_sync_test.js
	node web/test/chrome_dom_test.js
	node web/test/chrome_layout_test.js
	node web/test/idb_batch_write_test.js
	node web/test/host_plugin_files_test.js
	node web/test/hostio_read_file_test.js
	node web/test/hostio_files_service_test.js
	node web/test/js5_reconnect_test.js
	node web/test/session_resume_test.js
	node web/test/lowmem_decide_test.js
	node web/test/gl_loss_decide_test.js
	$(MAKE) test-web-cache-invalidate
	$(MAKE) test-web-owed-files
	$(MAKE) test-web-derived
	$(MAKE) test-chrome-web-skin

# The web client keeps its WebGL renderer through what browsers do to it
# (tools/web/web_gl_survive.mjs): a lost context at launch, mid-build and with
# the world drawn is restored onto the same renderer with the same picture; a
# refused world buffer is answered by holding one world build; a context that
# never comes back, and only that, is a failure (software, and it stays so
# across a reload); a hidden tab's lost context is not timed; and malloc's
# peak over a boot stays under WEB_GL_HEAP_BUDGET_MB. Runs the shipped page in
# headless Chromium: needs build-web/ (emsdk: `make PLATFORM=web OPT=1 web`),
# node with Playwright and its browser (PLAYWRIGHT_DIR: a folder whose
# node_modules has playwright), io_server, js5_server and cache.osrs243, and
# says SKIPPED without any of them. Ports: WEB_GL_SURVIVE_PORT and the next.
WEB_GL_SURVIVE_PORT ?= $(if $(CHECK_MAPED_PORT_BASE),$(CHECK_MAPED_PORT_BASE),47581)
.PHONY: test-web-gl-survive
test-web-gl-survive:
	@if ! command -v node >/dev/null 2>&1; then echo "test-web-gl-survive: SKIPPED: no node on PATH"; exit 0; fi; \
	if [ ! -f ../build-web/torirs.wasm ]; then echo "test-web-gl-survive: SKIPPED: no web build (build-web/torirs.wasm)"; exit 0; fi; \
	if [ ! -d ../cache.osrs243 ]; then echo "test-web-gl-survive: SKIPPED: no cache.osrs243"; exit 0; fi; \
	if ! (cd "$${PLAYWRIGHT_DIR:-.}" && node -e "require.resolve('playwright')") >/dev/null 2>&1; then \
	  echo "test-web-gl-survive: SKIPPED: no playwright (set PLAYWRIGHT_DIR)"; exit 0; fi; \
	$(MAKE) js5-server io-server >/dev/null || exit 1; \
	io=$(WEB_GL_SURVIVE_PORT); js5=$$(( $(WEB_GL_SURVIVE_PORT) + 1 )); out=$(abspath $(OBJ_DIR))/web_gl_survive; \
	rm -rf $$out; mkdir -p $$out; \
	( cd .. && ./src/$(JS5_SERVER_BIN) --cache cache.osrs243 --port $$js5 --revision 243 > $$out/js5.log 2>&1 & echo $$! > $$out/js5.pid ); \
	( cd .. && ./src/$(IO_SERVER_OBJ_DIR)/io_server --manifest manifests/manifest_osrs243_bench.ini --root build-web \
	  --port $$io > $$out/io.log 2>&1 & echo $$! > $$out/io.pid ); \
	sleep 3; \
	WEB_GL_URL=http://localhost:$$io/ WEB_GL_JS5=ws://localhost:$$js5/ node ../tools/web/web_gl_survive.mjs $$out; rc=$$?; \
	kill $$(cat $$out/js5.pid) $$(cat $$out/io.pid) 2>/dev/null; exit $$rc

# The web map editor end to end through the session service
# (tools/web/websession_e2e.mjs, docs/MAPED_WEB.md): the front page, Open
# (first pair and game server), the wasm editor's world, an edit, Save,
# Submit, a play tab's login, the Script panel's open-edit-save-reopen, its
# conflict prompt, Submit scripts, the language server and the debugger. Needs
# the web build, node with Playwright (PLAYWRIGHT_DIR) and the session's tools;
# SKIPPED without them. Port: WEBSESSION_E2E_PORT. Builds a world: slow.
WEBSESSION_E2E_PORT ?= $(if $(CHECK_MAPED_PORT_BASE),$(CHECK_MAPED_PORT_BASE),48000)
# The service's --test-latency-ms: the editor link's messages delayed this much
# each way (the zero-synchronous-reads check is run at 200).
WEBSESSION_E2E_LATENCY ?= 0
.PHONY: test-websession-browser
test-websession-browser:
	@if ! command -v node >/dev/null 2>&1; then echo "test-websession-browser: SKIPPED: no node on PATH"; exit 0; fi; \
	if [ ! -f ../build-web/torirs.wasm ]; then echo "test-websession-browser: SKIPPED: no web build (build-web/torirs.wasm)"; exit 0; fi; \
	if [ ! -d ../cache.osrs243 ]; then echo "test-websession-browser: SKIPPED: no cache.osrs243"; exit 0; fi; \
	if ! (cd "$${PLAYWRIGHT_DIR:-.}" && node -e "require.resolve('playwright')") >/dev/null 2>&1; then \
	  echo "test-websession-browser: SKIPPED: no playwright (set PLAYWRIGHT_DIR)"; exit 0; fi; \
	$(MAKE) torirsmaped js5-server torirsserver sscompile torirspack >/dev/null || exit 1; \
	$(MAKE) -C ../tools/runescript-lsp >/dev/null || exit 1; \
	out=$(abspath $(OBJ_DIR))/websession_e2e; rm -rf $$out; mkdir -p $$out; tok=e2e$$$$; \
	( cd .. && python3 tools/websession/websession.py --port $(WEBSESSION_E2E_PORT) --token $$tok \
	  --test-latency-ms $(WEBSESSION_E2E_LATENCY) \
	  --bin-dir src/$(OBJ_DIR) > $$out/service.log 2>&1 & echo $$! > $$out/service.pid ); sleep 2; \
	WEBSESSION_URL=http://localhost:$(WEBSESSION_E2E_PORT)/ WEBSESSION_TOKEN=$$tok \
	WEBSESSION_SCRIPT=$${WEBSESSION_SCRIPT:-$$(grep -m1 '/thistle_den\.rs2$$' $(abspath $(TORIRSSERVER_CONTENT_DIR))/pack/torirs/script.packsources)} \
	  node ../tools/web/websession_e2e.mjs $$out; rc=$$?; \
	kill $$(cat $$out/service.pid) 2>/dev/null; exit $$rc

# The map editor's Script panel (web/script_panel.mjs): its maped frames, the
# splitting of an edit into TEXT_SPLICEs, the copy hash, and (with the
# grammars built: script-grammars) the highlight query and an incremental
# reparse. Node only.
.PHONY: test-web-script-panel
test-web-script-panel:
	@if command -v node >/dev/null 2>&1; then node web/test/script_panel_wire_test.mjs; \
	else echo "test-web-script-panel: SKIPPED: no node on PATH (the test is a Node script)"; fi

# The CS2 jit pack in the browser (docs/archive/2026-11/CS2_JIT.md 4.6): the web IO
# executor's DERIVED_READ / _WRITE kinds against a stub heap, and the derived
# IndexedDB database and the host's readDerived / writeDerived against a fake
# IndexedDB. Node only; part of test-web-channel.
.PHONY: test-web-derived
test-web-derived:
	node platform/test/platform_web_io_derived_test.js
	node web/test/idb_derived_store_test.js

# The small files a page that closes owes the browser's database (web/torirs_idb.js).
.PHONY: test-web-owed-files
test-web-owed-files:
	node web/test/idb_owed_file_test.js

# The web client's half of a live reload (CACHE_INVALIDATE): the IO executor
# drops its decoded, resident and reference-table copies of the archive
# (platform/platform_web_io.js), and the JS5 client re-primes the index
# against IndexedDB -- 255/255, 255/<index>, only the rewritten groups
# (web/torirs_js5.js invalidateArchive, through web/torirs_hostio.js). Node
# only; part of test-web-channel.
.PHONY: test-web-cache-invalidate
test-web-cache-invalidate:
	node web/test/web_io_invalidate_test.js
	node web/test/js5_invalidate_test.js
	node web/test/web_io_login_crcs_test.js
	node web/test/js5_returning_browser_test.js

test-debug-overlay-visual: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o
	@mkdir -p build
	$(CC) $(CFLAGS) $(PLATFORM_STRIP_LDFLAGS) -I$(BMP_DIR) -o $(OBJ_DIR)/debug_overlay_visual $(TORIMEM_SRCS) \
		ui/test/uitree_debug_overlay_visual.c \
		ui/uitree_debug_overlay.c engine/torirs_debug_font_baked.c \
		engine/torirs_chrome_skin_baked.c engine/torirs_chrome_skin_tiers.c \
		render/torirs_frame.c render/torirs_pick.c \
		render/torirs_polygon.c render/torirs_arc.c \
		platform/platform_renderer_soft3d.c \
		$(BMP_DIR)/bmp.c \
		$(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o -lm
	./$(OBJ_DIR)/debug_overlay_visual

# A plugin image is carried through UITREE's entity-overlay list. Positive
# destination dimensions must select the renderers' scaled/IF3 sprite path;
# built-in hitsplats and headicons leave those dimensions zero and stay 1:1.
.PHONY: test-frame-entity-overlay-sprite
ifneq ($(strip $(ASAN_DYLD_SHIM)),)
FRAME_ENTITY_OVERLAY_TEST_ENV = DYLD_INSERT_LIBRARIES=$(abspath $(ASAN_DYLD_SHIM))
endif
test-frame-entity-overlay-sprite: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/frame_entity_overlay_sprite_test $(TORIMEM_SRCS) \
		render/test/torirs_frame_entity_overlay_sprite_test.c \
		render/torirs_frame.c render/torirs_arc.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	$(FRAME_ENTITY_OVERLAY_TEST_ENV) ./$(OBJ_DIR)/frame_entity_overlay_sprite_test

# A tile marker the cache did not flag "always on top" is drawn WITH the tile's
# ground rather than over the finished scene, so the player standing on the
# tile covers it. The whole of that is an order inside the world walk, and this
# is where the order is pinned.
.PHONY: test-frame-tile-mark
test-frame-tile-mark: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -o $(OBJ_DIR)/frame_tile_mark_test $(TORIMEM_SRCS) \
		render/test/torirs_frame_tile_mark_test.c \
		render/torirs_frame.c render/torirs_arc.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	$(FRAME_ENTITY_OVERLAY_TEST_ENV) ./$(OBJ_DIR)/frame_tile_mark_test

# A frame picked without a picture (render/torirs_pick_pass.h) hits what the
# software renderer hits as it draws it, over a grid of points.
.PHONY: test-pick-pass
test-pick-pass: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/pick_pass_test $(TORIMEM_SRCS) \
		render/test/pick_pass_test.c render/torirs_pick_pass.c \
		platform/platform_renderer_soft3d.c \
		render/torirs_frame.c render/torirs_pick.c \
		render/torirs_polygon.c render/torirs_arc.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	$(FRAME_ENTITY_OVERLAY_TEST_ENV) ./$(OBJ_DIR)/pick_pass_test

# Soft3D's Linear/Bicubic interface filter: coverage is what a 2D segment drew
# (not what differs from the world under it), and its per-segment cache.
.PHONY: test-soft3d-interface-filter
test-soft3d-interface-filter: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/soft3d_interface_filter_test $(TORIMEM_SRCS) \
		platform/test/soft3d_interface_filter_test.c \
		platform/platform_renderer_soft3d.c \
		render/torirs_frame.c render/torirs_pick.c \
		render/torirs_polygon.c render/torirs_arc.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	$(FRAME_ENTITY_OVERLAY_TEST_ENV) ./$(OBJ_DIR)/soft3d_interface_filter_test

# Soft3D's outline/shadow cache: more distinct icons in a frame than it ever
# held (the bank), stale entries, the ceiling, an unloaded sprite and a second
# scene all draw exactly what a renderer with no cache draws.
.PHONY: test-soft3d-outline-cache
test-soft3d-outline-cache: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/soft3d_outline_cache_test $(TORIMEM_SRCS) \
		platform/test/soft3d_outline_cache_test.c \
		platform/platform_renderer_soft3d.c \
		render/torirs_frame.c render/torirs_pick.c \
		render/torirs_polygon.c render/torirs_arc.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	$(FRAME_ENTITY_OVERLAY_TEST_ENV) ./$(OBJ_DIR)/soft3d_outline_cache_test

# Soft3D's world through each of ToriDraw's frame kernels: the picture and the picks of
# one model after another, with a tile mark in the middle of the pass.
.PHONY: test-soft3d-frame-kernel
test-soft3d-frame-kernel: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/soft3d_frame_kernel_test $(TORIMEM_SRCS) \
		platform/test/soft3d_frame_kernel_test.c \
		platform/platform_renderer_soft3d.c \
		render/torirs_frame.c render/torirs_pick.c \
		render/torirs_polygon.c render/torirs_arc.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm -lpthread
	$(FRAME_ENTITY_OVERLAY_TEST_ENV) ./$(OBJ_DIR)/soft3d_frame_kernel_test

# The software renderers' speed check, which both launchers run: its village is the same
# picture in every mode, and the painter is kept unless another is clearly faster.
.PHONY: test-soft3d-check
test-soft3d-check: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/soft3d_check_test $(TORIMEM_SRCS) \
		platform/test/soft3d_check_test.c \
		platform/platform_renderer_soft3d_check.c \
		platform/platform_renderer_soft3d.c \
		render/torirs_frame.c render/torirs_pick.c \
		render/torirs_polygon.c render/torirs_arc.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm -lpthread
	$(FRAME_ENTITY_OVERLAY_TEST_ENV) ./$(OBJ_DIR)/soft3d_check_test

# A scene element's allocation serial: a recycled element id gets a new one,
# and a freed id reads 0, so a key held across a wait (a parked sequence bind)
# can tell the element it was made for from whoever inherited its id.
.PHONY: test-scene-element-serial
test-scene-element-serial: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/scene_element_serial_test $(TORIMEM_SRCS) \
		render/test/scene_element_serial_test.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	./$(OBJ_DIR)/scene_element_serial_test

# The static world's zones by version (toridraw_scene_zones.h).
.PHONY: test-scene-zones
test-scene-zones: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/scene_zones_test $(TORIMEM_SRCS) \
		render/test/scene_zones_test.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	./$(OBJ_DIR)/scene_zones_test

# A model through the wire with its cold block's optional parts absent: what
# follows it reads back where it was written (render/test/model_wire_test.c).
.PHONY: test-model-wire
test-model-wire: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/model_wire_test $(TORIMEM_SRCS) \
		render/test/model_wire_test.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	./$(OBJ_DIR)/model_wire_test

.PHONY: test-frame-flat
test-frame-flat: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -o $(OBJ_DIR)/frame_flat_test $(TORIMEM_SRCS) \
		render/test/torirs_frame_flat_test.c \
		render/torirs_frame.c render/torirs_arc.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	$(FRAME_ENTITY_OVERLAY_TEST_ENV) ./$(OBJ_DIR)/frame_flat_test

# The message store the cache's chatbox scripts read: per-type rings, the uid
# walk rebuildchatbox drives, ring recycling, friend/ignore state.
test-chat-store: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/chat_store_test $(TORIMEM_SRCS) \
		game/rs_chat.c game/rs_chat_text.c game/rs_social.c net/jbase37.c app/app_plugin_drive_events.c \
		game/rs_event_ring.c game/rs_effect_log.c \
		ui/uitree.c ui/uitree_hook.c ui/uitree_component_options.c engine/torirs_component_hook.c ui/uitree_layout.c ui/uitree_scroll.c ui/uitree_host.c \
		ui/uitree_frame.c ui/uitree_input.c ui/uitree_minimenu.c ui/uitree_cross.c ui/uitree_hover.c \
		ui/uitree_ink.c ui/torirs_chrome_inkwell.c ui/uitree_emit.c ui/uitree_inv_view.c ui/uitree_obj_cell.c \
		ui/uitree_build.c ui/uitree_role.c ui/uitree_interact.c input/torirs_input.c input/torirs_keymap.c \
		game/test/rs_chat_store_test.c -lm
	./$(OBJ_DIR)/chat_store_test

# Widget-rebuild burst benchmark (cc_deleteall + a run of cc_create). Always
# optimized â the point is the algorithm, not -O0 call overhead. Override the
# shape with BENCH_ROWS / BENCH_ITERS / BENCH_STATIC_CHILDREN.
BENCH_ROWS ?= 400
BENCH_ITERS ?= 20
BENCH_STATIC_CHILDREN ?= 20
bench-uitree: $(OBJ_DIR)
	$(CC) -std=c11 -O2 -g -I$(SRC_DIR) -I$(SRC_DIR)/ui -I$(REPO_ROOT) \
		-I$(RSCACHE_DIR)/include -I$(TORIDRAW_DIR) -I$(BMP_DIR) -I$(HMAP_DIR) \
		-DBENCH_ROWS=$(BENCH_ROWS) -DBENCH_ITERS=$(BENCH_ITERS) \
		-DBENCH_STATIC_CHILDREN=$(BENCH_STATIC_CHILDREN) \
		-o $(OBJ_DIR)/uitree_bench $(TORIMEM_SRCS) \
		ui/uitree.c ui/uitree_hook.c ui/uitree_component_options.c engine/torirs_component_hook.c ui/uitree_layout.c ui/uitree_scroll.c ui/uitree_host.c \
		ui/test/uitree_bench.c -lm
	./$(OBJ_DIR)/uitree_bench

# TEMPORARY (perf audit): the anchor-reorder microbenchmark.
BENCH_NODES ?= 7202
BENCH_RECORDS ?= 677
BENCH_ANCHORS ?= 1
bench-uitree-anchor: $(OBJ_DIR)
	$(CC) -std=c11 -O2 -g -I$(SRC_DIR) -I$(SRC_DIR)/ui -I$(SRC_DIR)/ui/test -I$(REPO_ROOT) \
		-I$(RSCACHE_DIR)/include -I$(TORIDRAW_DIR) -I$(BMP_DIR) -I$(HMAP_DIR) \
		-DBENCH_NODES=$(BENCH_NODES) -DBENCH_RECORDS=$(BENCH_RECORDS) \
		-DBENCH_ANCHORS=$(BENCH_ANCHORS) -DBENCH_ITERS=$(BENCH_ITERS) \
		-o $(OBJ_DIR)/uitree_bench_anchor $(TORIMEM_SRCS) \
		ui/uitree.c ui/uitree_hook.c ui/uitree_component_options.c engine/torirs_component_hook.c \
		ui/uitree_layout.c ui/uitree_scroll.c ui/uitree_host.c ui/uitree_frame.c ui/uitree_role.c \
		ui/uitree_input.c ui/uitree_minimenu.c ui/uitree_hover.c ui/uitree_inv_view.c ui/uitree_obj_cell.c \
		ui/test/uitree_bench_anchor.c -lm
	./$(OBJ_DIR)/uitree_bench_anchor

test-uitree-builder: $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/engine/uitree_builder -o $(OBJ_DIR)/uitree_builder_test $(TORIMEM_SRCS) \
		engine/uitree_builder/uitree_builder_manifest.c \
		revconfig/revconfig.c revconfig/revconfig_load.c ui/torirs_chrome_inkwell.c $(INI_SRC) \
		engine/uitree_builder/test/uitree_builder_test_manifest.c
	./$(OBJ_DIR)/uitree_builder_test

# Title-screen model: typing, focus, submit, per-revision caps and charsets.
# A leaf model, so this links two files and needs neither cache nor server.
test-rs-title: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_title_test \
		game/test/rs_title_test.c game/rs_title.c
	./$(OBJ_DIR)/rs_title_test

# The device's saved accounts (the title's Play Now cards) and the flat JSON
# reader the account server's answers go through. No IO: the file's text.
test-rs-accounts: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_accounts_test \
		game/test/rs_accounts_test.c game/rs_accounts.c net/flat_json.c $(TORIMEM_SRCS)
	./$(OBJ_DIR)/rs_accounts_test

# The startup progress bar, against the references' own measurements. Asserted
# rather than screenshotted: the exit-frame capture re-renders after boot, so
# it cannot contain this bar at all.
test-boot-bar: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/boot_bar_test \
		engine/test/boot_bar_test.c engine/boot_bar.c
	./$(OBJ_DIR)/boot_bar_test

# The title screen's fire. Deterministic by construction (private seeded LCG),
# so these are assertions about how it burns rather than eyeballing.
test-title-flames: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/title_flames_test $(TORIMEM_SRCS) \
		engine/test/title_flames_test.c engine/title_flames.c -lm
	./$(OBJ_DIR)/title_flames_test

# The login-reply table, read from the shipped profile: a rejection the profile
# has no words for shows a blank box, which is the one failure a login screen
# cannot afford.
# The loading screen's work list, read from the profiles that ship: the bar
# never moves backwards, every caption names a string that exists, and each
# lane names work its own machinery can do.
test-preload: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_preload_test $(TORIMEM_SRCS) \
		game/test/rs_preload_test.c game/rs_preload.c game/rs_login_replies.c \
		revconfig/revconfig.c revconfig/revconfig_load.c ui/torirs_chrome_inkwell.c $(INI_SRC)
	./$(OBJ_DIR)/rs_preload_test $(OBJ_DIR)

test-login-replies: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_login_replies_test $(TORIMEM_SRCS) \
		game/test/rs_login_replies_test.c game/rs_login_replies.c \
		revconfig/revconfig.c revconfig/revconfig_load.c ui/torirs_chrome_inkwell.c $(INI_SRC)
	./$(OBJ_DIR)/rs_login_replies_test

# JPEG decode over the real title backgrounds on disk. Skips a cache that is
# not checked out; the point is the RS caches' corrupted SOI byte, not stb.
test-jpeg-decode: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/stb_image_impl.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/jpeg_decode_test $(TORIMEM_SRCS) \
		engine/test/jpeg_decode_test.c engine/jpeg_decode.c \
		$(OBJ_DIR)/stb_image_impl.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(LDFLAGS)
	./$(OBJ_DIR)/jpeg_decode_test


# The player TINT colour rule (world/entity_tint.h, the rev-239 deob's
# class158.method5310 / Statics.method3506) against hand-worked numbers.
test-entity-tint: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/entity_tint_test world/test/entity_tint_test.c
	./$(OBJ_DIR)/entity_tint_test

# The npc TRANSPARENCY fade (world/entity_transparency.h, the rev-239 deob's
# class657 / Model.method4912) against hand-worked numbers.
test-entity-transparency: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/entity_transparency_test world/test/entity_transparency_test.c
	./$(OBJ_DIR)/entity_transparency_test

# PLAYER_INFO / NPC_INFO bit decode + appearance blob.
test-entity-decode: $(OBJ_DIR) $(RSPROT_INFO_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/entity_decode_test $(TORIMEM_SRCS) $(RSPROT_INFO_OBJS) \
		net/test/entity_decode_test.c \
		net/rev/packets/pkt_player_appearance.c \
		net/jbase37.c $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o \
		$(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/entity_decode_test

# RUNCLIENTSCRIPT (op 84): revision 239's layout read back by its executor â
# the mixed int/string payload, and the argument-count guard that used to
# accept an over-long packet as PKT_RUNCLIENTSCRIPT_ARG_MAX garbage arguments.
.PHONY: test-runclientscript
test-runclientscript: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/runclientscript_test \
		net/test/runclientscript_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/runclientscript_test

# A task can interrupt the settle loop to have the screen drawn, and says
# what should be on it. Opt-in: a plain yield still settles straight through.
test-task-render-yield: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/task_render_yield_test $(TORIMEM_SRCS) game/test/task_render_yield_test.c -lm
	./$(OBJ_DIR)/task_render_yield_test

# Serial-FIFO ordering guarantee (head-only task execution across IO yields).
test-task-order: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/task_order_test $(TORIMEM_SRCS) game/test/task_order_test.c -lm
	./$(OBJ_DIR)/task_order_test

# The sibling join: a fan-out on the parallel asset queue goes out in one pass
# and its parent resumes when every loader has ENDED, refused ones included.
# Asserts live.
test-task-join: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/task_join_test $(TORIMEM_SRCS) game/test/task_join_test.c -lm
	./$(OBJ_DIR)/task_join_test

# Task_Spawn: an awaited child goes where its parent's children go (main ->
# parallel, parallel -> parallel, background -> background; an inline child as
# its queued ancestor), records its parent, and the stall report's tree prints
# who awaits whom. Asserts live.
test-task-spawn: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/task_spawn_test $(TORIMEM_SRCS) game/test/task_spawn_test.c -lm
	./$(OBJ_DIR)/task_spawn_test

# The deferred queue's rules (task_runner.h): a task that stops of its own
# accord waits a pump without ending the round for the others; the deferred
# pass's load pump stays in its slice; what a main head needs now is found
# down its chain (engine/asset_load_task.h); the wait rules. Asserts live.
test-task-deferred: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/task_deferred_test $(TORIMEM_SRCS) game/test/task_deferred_test.c engine/asset_requests.c engine/asset_load_task.c -lm
	./$(OBJ_DIR)/task_deferred_test

# The queue that is given time: a deadline stops a pass between tasks, a task
# stops itself for it (TASK_YIELD_IF_SPENT), a joined fan-out completes over
# several slices, and a drained pass never reads the clock.
test-task-budget: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/task_budget_test $(TORIMEM_SRCS) game/test/task_budget_test.c -lm
	./$(OBJ_DIR)/task_budget_test

# The frame contract's queue half (app.h): results by queue, the parallel pump
# drains, every task gets its turn, who steps the background queue. Asserts
# live (the death checks fork and expect SIGABRT).
# Built twice: as this build is (TASK_PROFILING off: no clock read for any
# measurement) and with the measurements compiled in (the compute check, the
# unit meter).
test-queue-contract: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/queue_contract_test $(TORIMEM_SRCS) game/test/queue_contract_test.c \
		game/rs_pending.c engine/asset_requests.c -lm
	./$(OBJ_DIR)/queue_contract_test
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -DTASK_PROFILING=1 -o $(OBJ_DIR)/queue_contract_test_prof $(TORIMEM_SRCS) \
		game/test/queue_contract_test.c game/rs_pending.c engine/asset_requests.c -lm
	./$(OBJ_DIR)/queue_contract_test_prof

# What a test of sealed tasks over the platform's worker thread links.
COMMA := ,
TASK_TEST_SRCS = $(TORIMEM_SRCS) $(TASK_SRCS) $(TASK_KINDS_ENGINE_SRCS) engine/png_decode.c \
	$(TASK_WORLD_ABSENT_SRCS) $(PLATFORM_WORKER_SRCS)
TASK_TEST_OBJS = $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
	$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
ifneq ($(filter win32 win64,$(PLATFORM)),)
TASK_TEST_LIBS = -lm -static -static-libgcc $(filter -Wl$(COMMA)--subsystem% -mcrtdll%,$(PLATFORM_LDFLAGS)) -lkernel32
else
TASK_TEST_LIBS = -lm -lpthread
endif
# The worker's load executor (platform/platform_worker_io.h) under
# real load tasks on a provider instance of their own, against the game
# thread's path for the same keys: full store, a store with records missing,
# no maps reference table. Needs ../cache.osrs242. `-tsan`: two runners at once
# under ThreadSanitizer, every source instrumented (PLATFORM_CC with
# -fsanitize=thread on its own PLATFORM_OBJ_BASE, as for UBSan; CLAUDE.md).
.PHONY: test-worker-io-exec test-worker-io-exec-tsan
test-worker-io-exec: $(OBJS_NO_MAIN) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/worker_io_exec_test$(PLATFORM_EXE_SUFFIX) \
		platform/test/worker_io_exec_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/worker_io_exec_test$(PLATFORM_EXE_SUFFIX) ..

# A provider instance's own budgets and the seams its owner supplies (audio
# loads, boot marks): engine/test/cache_provider_budget_test.c. Asserts live.
.PHONY: test-cache-provider-budgets
test-cache-provider-budgets: $(OBJS_NO_MAIN) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/cache_provider_budget_test$(PLATFORM_EXE_SUFFIX) \
		engine/test/cache_provider_budget_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/cache_provider_budget_test$(PLATFORM_EXE_SUFFIX)

# The world rebuild's sealed tasks (task/test/task_world_test.c): twelve scenes
# made here, on the worker and in a shuffled order, the same bytes each time;
# then the worker lost, a window superseded, a worker with too little memory,
# and an encrypted cache's keys. WRW_ROOT: the directory holding cache.osrs242,
# cache.osrs231 and cache.osrs184 (read only).
WRW_ROOT ?= ..
TASK_WORLD_TEST_BIN = $(OBJ_DIR)/task_world_test$(PLATFORM_EXE_SUFFIX)
.PHONY: test-task-world
$(TASK_WORLD_TEST_BIN): task/test/task_world_test.c engine/world_builder/test/scene_bytes.u.c $(OBJS_NO_MAIN) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $@ task/test/task_world_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
test-task-world: $(TASK_WORLD_TEST_BIN)
	./$(TASK_WORLD_TEST_BIN) $(WRW_ROOT) memory
	./$(TASK_WORLD_TEST_BIN) $(WRW_ROOT) events
	./$(TASK_WORLD_TEST_BIN) $(WRW_ROOT) xtea
	./$(TASK_WORLD_TEST_BIN) $(WRW_ROOT) nowhere
	./$(TASK_WORLD_TEST_BIN) $(WRW_ROOT) threads
	./$(TASK_WORLD_TEST_BIN) $(WRW_ROOT) skeletal
	./$(TASK_WORLD_TEST_BIN) $(WRW_ROOT) skeletal worker

# ModelFacts alone (modelfacts/modelfacts.h): its test links it and ToriMem,
# and its sources may include nothing else of src/.
.PHONY: test-modelfacts
test-modelfacts: | $(OBJ_DIR)
	@! grep -hE '^#include "' modelfacts/*.[ch] | grep -vE '"(modelfacts|mem)/' || { echo "test-modelfacts: FAIL (an include it does not declare)"; exit 1; }
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/modelfacts_test$(PLATFORM_EXE_SUFFIX) \
		modelfacts/test/modelfacts_test.c modelfacts/modelfacts.c $(TORIMEM_SRCS) -lm
	./$(OBJ_DIR)/modelfacts_test$(PLATFORM_EXE_SUFFIX)

# Zone light alone (zonelight/zone_light_task.h): its test links it, ToriDraw's
# lighting and ToriMem, and its sources may include nothing else. Asserts live.
ZONELIGHT_SRCS = zonelight/zone_lights.c zonelight/zone_light_task.c
ZONELIGHT_TEST_SRCS = zonelight/test/zonelight_test.c $(ZONELIGHT_SRCS) $(TORIDRAW_DIR)/toridraw_lighting.c \
	$(TORIDRAW_DIR)/toridraw_face_infos.c $(TORIDRAW_DIR)/toridraw_alloc.c $(TORIMEM_SRCS)
.PHONY: test-zonelight
test-zonelight: | $(OBJ_DIR)
	@! grep -hE '^#include "' zonelight/*.[ch] | grep -vE '"(zonelight/|mem/|toridraw_(lighting|face_infos|types)\.h)' || { echo "test-zonelight: FAIL (an include it does not declare)"; exit 1; }
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/zonelight_test$(PLATFORM_EXE_SUFFIX) \
		$(ZONELIGHT_TEST_SRCS) -lm -lpthread
	./$(OBJ_DIR)/zonelight_test$(PLATFORM_EXE_SUFFIX)

# What the sealed tasks make, as one hash a scene, for the twelve scenes above
# against the committed ones (tools/world_build_hash.py). A change to the ORDER
# the build works in must not move one. WRW_ROOT: the directory holding
# cache.osrs242 (read only). -update rewrites the committed file, for a change
# that is meant to change the scene.
WRW_CANON_BIN = $(OBJ_DIR)/scene_canon$(PLATFORM_EXE_SUFFIX)
WRW_HASHES = engine/world_builder/test/world_build_hashes_osrs242.txt
$(WRW_CANON_BIN): engine/world_builder/test/scene_canon.c $(OBJS_NO_MAIN) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $@ engine/world_builder/test/scene_canon.c $(OBJS_NO_MAIN) $(LDFLAGS)
.PHONY: test-world-build-hash test-world-build-hash-update
test-world-build-hash: $(TASK_WORLD_TEST_BIN) $(WRW_CANON_BIN)
	python3 $(REPO_ROOT)/tools/world_build_hash.py $(OBJ_DIR) $(WRW_ROOT) $(WRW_HASHES)
test-world-build-hash-update: $(TASK_WORLD_TEST_BIN) $(WRW_CANON_BIN)
	python3 $(REPO_ROOT)/tools/world_build_hash.py $(OBJ_DIR) $(WRW_ROOT) $(WRW_HASHES) --update

# On macOS a sanitizer binary needs the dyld shim (CLAUDE.md; a bare TSan
# binary segfaults before main here, as an ASan one spins).
ifeq ($(PLATFORM),macos)
SANITIZER_SHIM = $(OBJ_DIR)/asan_dyld_shim.dylib
SANITIZER_ENV = DYLD_INSERT_LIBRARIES=$(abspath $(OBJ_DIR)/asan_dyld_shim.dylib)
endif

# test-cs2-two-clients under ThreadSanitizer.
.PHONY: test-cs2-two-clients-tsan
test-cs2-two-clients-tsan: $(OBJ_DIR) $(SANITIZER_SHIM)
	$(CC) $(filter-out -DNDEBUG -flto=thin -flto,$(CFLAGS)) -UNDEBUG -O1 -g -fsanitize=thread \
		-o $(OBJ_DIR)/cs2_two_clients_test_tsan cs2vm2/test/two_clients_test.c $(CS2_VM_ALONE_SRCS) -lm -lpthread
	$(SANITIZER_ENV) TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 \
		./$(OBJ_DIR)/cs2_two_clients_test_tsan

# test-worker-io-exec as wasm under node (PLATFORM=web): the same C answers
# through platform_web_worker_io.c/.js and their pool, the store a page reader
# the test supplies (worker_io_exec_test.js). The game thread's digests are the
# native run's: `worker_io_exec_test .. --emit <file>`, then
# WORKER_IO_EXEC_EXPECT=<file>. Linked from an archive of the page's objects,
# so only what the test reaches is linked.
.PHONY: test-worker-io-exec-wasm
test-worker-io-exec-wasm: $(OBJS_NO_MAIN) | $(OBJ_DIR)
	test -n "$(WORKER_IO_EXEC_EXPECT)"
	rm -f $(OBJ_DIR)/worker_io_exec_objs.a && emar rcs $(OBJ_DIR)/worker_io_exec_objs.a $(OBJS_NO_MAIN)
	$(CC) -std=c11 -O1 -g -DTORIRS_PLATFORM_WEB=1 -UNDEBUG $(filter -I%,$(CFLAGS)) \
		-o $(OBJ_DIR)/worker_io_exec_test.js platform/test/worker_io_exec_test.c $(OBJ_DIR)/worker_io_exec_objs.a \
		--js-library platform/platform_worker_web.js --js-library platform/platform_web_worker_io.js \
		--post-js platform/test/worker_io_exec_test.js -lm -sENVIRONMENT=node -sNODERAWFS=1 -sMALLOC=dlmalloc \
		-sINITIAL_MEMORY=16777216 -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=1073741824 -sSTACK_SIZE=1048576 \
		-sINVOKE_RUN=0 -sEXIT_RUNTIME=0 -sEXPORTED_FUNCTIONS=_main,_malloc,_free \
		-sEXPORTED_RUNTIME_METHODS=callMain,HEAPU8,HEAP32
	node $(OBJ_DIR)/worker_io_exec_test.js $(abspath ..) --expect $(WORKER_IO_EXEC_EXPECT)

# test-worker-io-exec's two runners under ThreadSanitizer (see above), linked
# from an archive of the objects with no window layer or SDL. Run with
# PLATFORM_CC='cc -fsanitize=thread' on its own PLATFORM_OBJ_BASE so every
# object is instrumented. TORIRS_ARENAS=0: no arena pool, whose spin lock would
# order the two threads' allocations and hide a race between them.
# The dyld shim for it, built WITHOUT the sanitizer (an instrumented shim
# crashes before main): PLATFORM_CC carries -fsanitize=thread here.
ifeq ($(PLATFORM),macos)
WORKER_IO_EXEC_TSAN_SHIM = $(OBJ_DIR)/tsan_dyld_shim.dylib
WORKER_IO_EXEC_TSAN_ENV = DYLD_INSERT_LIBRARIES=$(abspath $(OBJ_DIR)/tsan_dyld_shim.dylib)
endif
$(OBJ_DIR)/tsan_dyld_shim.dylib: platform/asan_dyld_shim.c | $(OBJ_DIR)
	$(filter-out -fsanitize=%,$(CC)) -dynamiclib -fblocks -DTORIRS_ENABLE_ASAN=1 \
		-install_name @loader_path/$(notdir $(OBJ_DIR))/tsan_dyld_shim.dylib -o $@ $<
test-worker-io-exec-tsan: $(OBJS_NO_MAIN) $(WORKER_IO_EXEC_TSAN_SHIM) | $(OBJ_DIR)
	rm -f $(OBJ_DIR)/worker_io_exec_objs.a && ar rcs $(OBJ_DIR)/worker_io_exec_objs.a $(OBJS_NO_MAIN)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -DWORKER_IO_EXEC_NO_GAME_THREAD \
		-o $(OBJ_DIR)/worker_io_exec_test_tsan$(PLATFORM_EXE_SUFFIX) \
		platform/test/worker_io_exec_test.c $(OBJ_DIR)/worker_io_exec_objs.a -lm -lpthread
	$(WORKER_IO_EXEC_TSAN_ENV) TORIRS_ARENAS=0 TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 \
		./$(OBJ_DIR)/worker_io_exec_test_tsan$(PLATFORM_EXE_SUFFIX) .. --two-runners

# test-zonelight's scenes lit by 2 and 4 threads at once, under ThreadSanitizer.
.PHONY: test-zonelight-tsan
test-zonelight-tsan: $(WORKER_IO_EXEC_TSAN_SHIM) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG -flto=thin -flto,$(CFLAGS)) -UNDEBUG -O1 -g -fsanitize=thread \
		-o $(OBJ_DIR)/zonelight_test_tsan$(PLATFORM_EXE_SUFFIX) $(ZONELIGHT_TEST_SRCS) -lm -lpthread
	$(WORKER_IO_EXEC_TSAN_ENV) TSAN_OPTIONS=halt_on_error=1 ./$(OBJ_DIR)/zonelight_test_tsan$(PLATFORM_EXE_SUFFIX) threads-only

# task_world_test `threads` under a sanitizer: a rebuild on this thread while the
# worker makes another. PLATFORM_CC='cc -fsanitize=thread' (or address) on its
# own PLATFORM_OBJ_BASE, as test-worker-io-exec-tsan. NO SDL -- sdl2-compat's
# initializer fails to load SDL3 under a sanitizer's environment and puts a
# modal alert on the desktop before main. Linked from an archive of the
# objects, so only what the test reaches comes in; the window layer's SDL
# references in a member it pulls are never called, and left to the loader.
SAN_COMMA := ,
SAN_LIBS = -lm -lpthread \
	$(if $(filter macos,$(PLATFORM)),-framework Cocoa -framework OpenGL -framework WebKit -Wl$(SAN_COMMA)-undefined$(SAN_COMMA)dynamic_lookup,)
SAN_ENV = $(WORKER_IO_EXEC_TSAN_ENV) TORIRS_ARENAS=0 TSAN_OPTIONS=halt_on_error=0:second_deadlock_stack=1 \
	ASAN_OPTIONS=detect_leaks=0
.PHONY: test-task-world-san
test-task-world-san: $(OBJS_NO_MAIN) $(WORKER_IO_EXEC_TSAN_SHIM) | $(OBJ_DIR)
	rm -f $(OBJ_DIR)/task_world_objs.a && ar rcs $(OBJ_DIR)/task_world_objs.a $(OBJS_NO_MAIN)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/task_world_test_san$(PLATFORM_EXE_SUFFIX) \
		task/test/task_world_test.c $(OBJ_DIR)/task_world_objs.a $(SAN_LIBS)
	$(SAN_ENV) ./$(OBJ_DIR)/task_world_test_san$(PLATFORM_EXE_SUFFIX) $(WRW_ROOT) threads
	$(SAN_ENV) ./$(OBJ_DIR)/task_world_test_san$(PLATFORM_EXE_SUFFIX) $(WRW_ROOT) events

# The tasks that can go on, by age (task/task_ready.h).
test-task-ready: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/task_ready_test task/test/task_ready_test.c
	./$(OBJ_DIR)/task_ready_test

# What a parked task waits on (task_trigger.h): prime, await, fire, the
# owner's end, a second prime, cancel, loops, turns, counts, cycles, the
# rebuild's trigger, a child's park. Asserts live (the death
# checks fork and expect SIGABRT).
test-task-trigger: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/task_trigger_test $(TORIMEM_SRCS) game/test/task_trigger_test.c \
		game/rs_pending.c engine/asset_requests.c -lm
	./$(OBJ_DIR)/task_trigger_test

# CS2 visual transactions: ready work drains past the old per-frame caps, while
# genuine external waits retain the last complete display list until settlement.
test-cs2-frame-settle: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -o $(OBJ_DIR)/cs2_frame_settle_test $(TORIMEM_SRCS) game/test/cs2_frame_settle_test.c -lm
	./$(OBJ_DIR)/cs2_frame_settle_test

# A world run to its end (App_WorldStreamFinish) is for loads with no server and
# edits of the map editor: its callers are these, and no other.
WORLD_FINISH_CALLERS = app/app_world_load.c app/app_world_edit.c
# No blocking IO outside tests: TaskRunner_Drain must appear only under */test/.
check-no-drain:
	@! grep -rn "TaskRunner_Drain" --include="*.c" --include="*.h" . \
		| grep -v "/test/" | grep -v "task/task_runner.h" \
		&& echo "check-no-drain: PASS (no runtime Drain)" \
		|| (echo "check-no-drain: FAIL â runtime TaskRunner_Drain found" && exit 1)
	@bad=$$(grep -rln "App_WorldStreamFinish(" --include="*.c" . | sed 's#^\./##' | grep -v "/test/" \
		| grep -vxF app/app_world_stream.c $(foreach f,$(WORLD_FINISH_CALLERS),| grep -vxF $(f))); \
		if [ -n "$$bad" ]; then echo "check-no-drain: FAIL -- App_WorldStreamFinish called in $$bad"; exit 1; fi
	@echo "check-no-drain: PASS (a world is run to its end by $(WORLD_FINISH_CALLERS) alone)"

# No switch inside a protothread body: PT_BEGIN is a switch on the resume
# point and every await is a case label, so a nested switch captures the label
# and the task resumes into a dead end (the placeholder task, 2026-09-18).
# Undefined behaviour in the shared cache, sound and render code: the unit
# tests that reach it, built with UBSan set to abort on the first report, in
# their own object directory. On arm64 a shift into the sign bit, a signed
# wrap or a misaligned load happens to do what was meant; another compiler or
# optimisation level need not (fx-ub, 2026-11-20). A test that passes plain and
# fails here has met one.
UBSAN_UNIT_OBJ_BASE ?= build_ubsan_units
#
# Also the raster kernels and spans that no client run dispatches with every
# triangle shape (test-segment, test-kernel-matrix, test-gouraudrgb and the
# two setup-shift targets reach them), the 2D packs, and rsprot's own tests,
# built in a directory of their own because rsprot's makefile keeps its
# objects in one place (fx3-toolchain, 2026-11-20).
UBSAN_UNIT_TESTS = test-js5 test-varp test-raster-kernel test-render-hd \
	test-painters-occluders test-uitree-builder-dat1 test-cs2-math \
	test-sailing-navigation test-audio test-entity-apply \
	test-segment test-kernel-matrix test-gouraudrgb \
	test-toridraw-setup-shift test-toridraw-setup-shift-x86 test-toridraw-2d-wrap test-toridraw-brightness
check-ubsan-units:
	$(MAKE) OPT=0 PLATFORM_OBJ_BASE=$(UBSAN_UNIT_OBJ_BASE) \
		PLATFORM_CC='$(PLATFORM_CC) -fsanitize=undefined -fno-sanitize-recover=all' \
		$(UBSAN_UNIT_TESTS)
	$(MAKE) -C $(RSPROT_DIR) BUILD=../../src/$(UBSAN_UNIT_OBJ_BASE)_rsprot \
		CC='$(HOST_CC) -fsanitize=undefined -fno-sanitize-recover=all' test
	@echo "check-ubsan-units: PASS ($(UBSAN_UNIT_TESTS) rsprot)"

# rscache and its tools (cachepack) include nothing from src/: the dependency
# runs one way, and what crosses is data (fields/<type>.ini) and an injected
# binding (rscache_band.h), never a header.
check-rscache-isolation:
	@python3 $(REPO_ROOT)/tools/check_rscache_isolation.py

# Every test-* target compiled and linked at OPT=0, none of them run
# (tools/test_build/sweep.py; make runs each recipe through a SHELL that keeps
# the build commands and drops the run). Most test rules build and run in one
# recipe, so a test whose sources stopped compiling, or a link that only
# worked because OPT=1's thin LTO dropped the code naming a missing symbol,
# was found by whoever next ran that one test (fx4-build O1, 2026-11-20: 25
# targets). Its own object directory; about 7 minutes from empty at -j4.
TEST_BUILD_OBJ_BASE ?= build_testbuild
.PHONY: check-test-builds
check-test-builds:
	python3 -I $(REPO_ROOT)/tools/test_build/sweep.py --src $(SRC_DIR) \
		--objbase $(TEST_BUILD_OBJ_BASE) --jobs 4

# A client script never waits (game/cs2_call.h): the host's answers have no
# "not ready", the script path makes no task and asks the assets table for
# nothing itself, and the VM asks its host in one place.
.PHONY: check-cs2-asset-waits
check-cs2-asset-waits:
	@python3 $(REPO_ROOT)/tools/cs2_asset_waits_audit.py

# The world module, whole: src/world and src/world/map, and the only code
# outside them they may reach (the memory groups, the feature table, toridraw's
# trig tables, a wire's block -- tools/world_deps_audit.py's allowed set).
WORLD_MODULE_SRCS = $(filter-out %.u.c,$(wildcard world/*.c world/map/*.c))
WORLD_MODULE_DEPS = $(TORIMEM_SRCS) features/features.c $(TORIDRAW_DIR)/graphics/shared_tables.c \
	$(TORIDRAW_DIR)/toridraw_wire_out.c $(TORIDRAW_DIR)/toridraw_alloc.c

# The module linked alone, with no dead-code strip: every symbol it names must
# be its own or an allowed dependency's (world/test/world_module_test.c).
.PHONY: test-world-module
test-world-module: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -o $(OBJ_DIR)/world_module_test \
		world/test/world_module_test.c $(WORLD_MODULE_SRCS) $(WORLD_MODULE_DEPS) -lm
	./$(OBJ_DIR)/world_module_test

check-world-deps: test-world-module
	@python3 $(REPO_ROOT)/tools/world_deps_audit.py . | tail -1 | grep -q "^total 0$$" \
		&& echo "check-world-deps: PASS (src/world links alone, reaches no painter, scene, builder or App, and takes no callback)" \
		|| (python3 $(REPO_ROOT)/tools/world_deps_audit.py . && echo "check-world-deps: FAIL" && exit 1)

# What runs sealed tasks (src/task): the module map (tools/task_modules.py) and its
# proof -- each module includes only what it declares, its test links with that
# and src/mem alone, and it holds no mutable static -- and that the proof can
# fail: a throwaway copy is broken three ways and each must be caught.
.PHONY: check-task-modules
check-task-modules:
	@python3 $(REPO_ROOT)/tools/task_modules.py . --self-test
	@python3 $(REPO_ROOT)/tools/task_modules.py . \
		&& echo "check-task-modules: PASS" || (echo "check-task-modules: FAIL" && exit 1)

# Who reads the cache around the store, each with why (tools/store_readers.py).
.PHONY: check-store-readers
check-store-readers:
	@python3 $(REPO_ROOT)/tools/store_readers.py . \
		&& echo "check-store-readers: PASS" || (echo "check-store-readers: FAIL" && exit 1)

# A whole client in small over the sealed tasks (task/test/task_sim_test.c):
# schedules drawn from seeds, worker threads, workers killed in the middle of a
# rebuild, and a threaded run replayed frame for frame on one thread.
TASK_SIM_SRCS = task/test/task_sim_test.c task/test/task_sim_carriers.c $(TASK_RUNTIME_SRCS) mem/torirs_mem.c
TASK_SIM_CC = $(CC) $(filter-out -DNDEBUG -flto=thin -flto,$(CFLAGS)) -UNDEBUG
.PHONY: test-task-sim test-task-sim-asan test-task-sim-tsan test-task-kinds test-task-kinds-asan test-task-kinds-tsan \
	test-task-workers test-task-fetch
test-task-sim: | $(OBJ_DIR)
	$(TASK_SIM_CC) -o $(OBJ_DIR)/task_sim_test $(TASK_SIM_SRCS) -lpthread
	./$(OBJ_DIR)/task_sim_test
test-task-sim-asan: $(SANITIZER_SHIM) | $(OBJ_DIR)
	$(TASK_SIM_CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
		-o $(OBJ_DIR)/task_sim_test_asan $(TASK_SIM_SRCS) -lpthread
	$(SANITIZER_ENV) ./$(OBJ_DIR)/task_sim_test_asan 100
test-task-sim-tsan: $(SANITIZER_SHIM) | $(OBJ_DIR)
	$(TASK_SIM_CC) -O1 -g -fsanitize=thread -o $(OBJ_DIR)/task_sim_test_tsan $(TASK_SIM_SRCS) -lpthread
	$(SANITIZER_ENV) TSAN_OPTIONS=halt_on_error=1 ./$(OBJ_DIR)/task_sim_test_tsan 40

# The client's kinds of sealed task over a real cache, here and on the
# platform's worker, killed and out of memory included. TASK_TEST_ROOT: the
# directory that holds cache.osrs242.
TASK_TEST_ROOT ?= ..
TASK_KINDS_TEST_SRCS = $(TASK_TEST_SRCS) \
	task/test/task_kinds_test.c task/test/task_kinds_run.c
TASK_KINDS_SAN_SRCS = $(TASK_KINDS_TEST_SRCS) $(RSCACHE_UNITY_SRC) -I$(REPO_ROOT)/3rd/bzip -I$(REPO_ROOT)/3rd/miniz \
	-I$(REPO_ROOT)/3rd/xteas -w $(filter-out $(OBJ_DIR)/rscache_unity.o,$(TASK_TEST_OBJS))
test-task-kinds: $(TASK_TEST_OBJS) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/task_kinds_test \
		$(TASK_KINDS_TEST_SRCS) $(TASK_TEST_OBJS) $(TASK_TEST_LIBS)
	./$(OBJ_DIR)/task_kinds_test $(TASK_TEST_ROOT) $(OBJ_DIR)/task_kinds_set.bin
# The bridge to the task queues: awaiting, a deadline, landings, the lock.
test-task-workers: $(OBJS_NO_MAIN) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/task_workers_test task/test/task_workers_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/task_workers_test $(TASK_TEST_ROOT)
# The join with its children's work on the worker: reverse landings, a refused
# one, one shared with a task of the landing queue, a scope cancelled in the middle,
# and the task behind (TASK_TEST_ROOT holds cache.osrs242). Built from its sources
# alone, so that the sanitizer's build sees all of it.
TASK_JOIN_WORKER_SRCS = $(filter-out task/test/%,$(TASK_KINDS_TEST_SRCS)) \
	game/test/task_join_worker_test.c game/rs_pending.c engine/asset_requests.c task/workers/task_workers.c task/workers/task_fetch.c
.PHONY: test-task-join-worker test-task-join-worker-tsan test-worker-share test-worker-share-tsan
# The platform chart, and this build's row of it held to what its thread does: a
# renderer's work shared with the worker while engine work runs on it too.
WORKER_SHARE_SRCS = $(filter-out task/test/%,$(TASK_KINDS_TEST_SRCS)) platform/test/worker_share_test.c
test-worker-share: $(TASK_TEST_OBJS) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/worker_share_test \
		$(WORKER_SHARE_SRCS) $(TASK_TEST_OBJS) $(TASK_TEST_LIBS)
	./$(OBJ_DIR)/worker_share_test
test-worker-share-tsan: $(TASK_TEST_OBJS) $(SANITIZER_SHIM) | $(OBJ_DIR)
	$(TASK_SIM_CC) -O1 -g -fsanitize=thread -o $(OBJ_DIR)/worker_share_test_tsan $(WORKER_SHARE_SRCS) \
		$(TASK_TEST_OBJS) $(TASK_TEST_LIBS)
	$(SANITIZER_ENV) TSAN_OPTIONS=halt_on_error=1 ./$(OBJ_DIR)/worker_share_test_tsan
test-task-join-worker: $(TASK_TEST_OBJS) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/task_join_worker_test \
		$(TASK_JOIN_WORKER_SRCS) $(TASK_TEST_OBJS) $(TASK_TEST_LIBS)
	./$(OBJ_DIR)/task_join_worker_test $(TASK_TEST_ROOT)
test-task-join-worker-tsan: $(TASK_TEST_OBJS) $(SANITIZER_SHIM) | $(OBJ_DIR)
	$(TASK_SIM_CC) -O1 -g -fsanitize=thread -o $(OBJ_DIR)/task_join_worker_test_tsan $(TASK_JOIN_WORKER_SRCS) \
		$(RSCACHE_UNITY_SRC) -I$(REPO_ROOT)/3rd/bzip -I$(REPO_ROOT)/3rd/miniz -I$(REPO_ROOT)/3rd/xteas -w \
		$(filter-out $(OBJ_DIR)/rscache_unity.o,$(TASK_TEST_OBJS)) $(TASK_TEST_LIBS)
	$(SANITIZER_ENV) TSAN_OPTIONS=halt_on_error=1 ./$(OBJ_DIR)/task_join_worker_test_tsan $(TASK_TEST_ROOT) 5
# What the store reads for a key, in every space of keys (TASK_TEST_ROOT holds
# cache.osrs242, cache.rs254_zuk and cache.osrs184).
test-task-fetch: $(OBJS_NO_MAIN) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/task_fetch_test task/test/task_fetch_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/task_fetch_test $(TASK_TEST_ROOT)
test-task-kinds-asan: $(TASK_TEST_OBJS) $(SANITIZER_SHIM) | $(OBJ_DIR)
	$(TASK_SIM_CC) -O1 -g -fsanitize=address -o $(OBJ_DIR)/task_kinds_test_asan $(TASK_KINDS_SAN_SRCS) $(TASK_TEST_LIBS)
	$(SANITIZER_ENV) ./$(OBJ_DIR)/task_kinds_test_asan $(TASK_TEST_ROOT)
test-task-kinds-tsan: $(TASK_TEST_OBJS) $(SANITIZER_SHIM) | $(OBJ_DIR)
	$(TASK_SIM_CC) -O1 -g -fsanitize=thread -o $(OBJ_DIR)/task_kinds_test_tsan $(TASK_KINDS_SAN_SRCS) $(TASK_TEST_LIBS)
	$(SANITIZER_ENV) TSAN_OPTIONS=halt_on_error=1 ./$(OBJ_DIR)/task_kinds_test_tsan $(TASK_TEST_ROOT)

# The frame ledger (src/ledger): its test on a clock of its own, and the module
# copied out by itself, so that what it includes and links is libc and itself.
LEDGER_ALONE = $(OBJ_DIR)/ledger_alone
.PHONY: test-ledger
test-ledger: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/ledger_test$(PLATFORM_EXE_SUFFIX) \
		ledger/test/ledger_test.c
	./$(OBJ_DIR)/ledger_test$(PLATFORM_EXE_SUFFIX)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/work_steps_test$(PLATFORM_EXE_SUFFIX) \
		ledger/test/work_steps_test.c
	./$(OBJ_DIR)/work_steps_test$(PLATFORM_EXE_SUFFIX)

.PHONY: check-ledger-module
check-ledger-module: $(OBJ_DIR)
	@rm -rf $(LEDGER_ALONE) && mkdir -p $(LEDGER_ALONE) && cp -R ledger $(LEDGER_ALONE)/
	$(CC) -std=c11 -Wall -Wextra -Werror -I$(LEDGER_ALONE) -o $(LEDGER_ALONE)/ledger_test \
		$(LEDGER_ALONE)/ledger/test/ledger_test.c
	./$(LEDGER_ALONE)/ledger_test
	@printf '#include "ledger/ledger.h"\n#include "ledger/ledger_kinds.h"\n#include "ledger/work_steps.h"\n' > $(LEDGER_ALONE)/alone.c
	$(CC) -std=c11 -Wall -Wextra -Werror -Wno-unused-function -I$(LEDGER_ALONE) -c -o $(LEDGER_ALONE)/alone.o $(LEDGER_ALONE)/alone.c
	@! nm $(LEDGER_ALONE)/alone.o | grep -E ' [BbDdCSs] ' \
		&& echo "check-ledger-module: PASS (src/ledger builds and links alone and holds no state)" \
		|| (echo "check-ledger-module: FAIL (the module has data of its own)" && exit 1)

# The world stream (src/worldstream): its rules over real places (stream_areas.h, made
# from the client by tools/worldstream_areas.py), what the client can do coming in the
# order of so many seeds, in four processes; the module
# copied out with the ledger alone, so that what it includes and links is libc
# and those two; and a rebuild on made-up machines, which may cost no frame.
# SEEDS: of the test's journeys (a tenth where nothing is optimised: check-unit-tests), and of each machine and scenario in the simulation.
WORLDSTREAM_ALONE = $(OBJ_DIR)/worldstream_alone
WORLDSTREAM_CC = $(CC) $(filter-out -DNDEBUG -flto=thin -flto,$(CFLAGS)) -UNDEBUG
# The simulation tries larger parts than the module takes.
WORLDSTREAM_SIM_SRCS = -DWORLD_STREAM_PART_BYTES=1048576u worldstream/test/worldstream_sim.c worldstream/worldstream.c \
	worldstream/zone_owners.c
.PHONY: test-worldstream test-worldstream-asan check-worldstream-module test-worldstream-sim worldstream-sim
test-worldstream: $(OBJ_DIR)
	$(WORLDSTREAM_CC) -o $(OBJ_DIR)/worldstream_test worldstream/test/worldstream_test.c worldstream/worldstream.c \
		worldstream/zone_owners.c
	./$(OBJ_DIR)/worldstream_test $(or $(SEEDS),$(if $(filter 0,$(OPT)),400,4000)) 4
test-worldstream-asan: $(SANITIZER_SHIM) | $(OBJ_DIR)
	$(WORLDSTREAM_CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
		-o $(OBJ_DIR)/worldstream_test_asan worldstream/test/worldstream_test.c worldstream/worldstream.c \
		worldstream/zone_owners.c
	$(SANITIZER_ENV) ./$(OBJ_DIR)/worldstream_test_asan $(or $(SEEDS),100) 4
check-worldstream-module: $(OBJ_DIR)
	@rm -rf $(WORLDSTREAM_ALONE) && mkdir -p $(WORLDSTREAM_ALONE) && cp -R ledger worldstream $(WORLDSTREAM_ALONE)/
	$(CC) -std=c11 -Wall -Wextra -Werror -Wno-unused-function -I$(WORLDSTREAM_ALONE) -c \
		-o $(WORLDSTREAM_ALONE)/worldstream.o $(WORLDSTREAM_ALONE)/worldstream/worldstream.c
	$(CC) -std=c11 -Wall -Wextra -Werror -Wno-unused-function -I$(WORLDSTREAM_ALONE) -c \
		-o $(WORLDSTREAM_ALONE)/zone_owners.o $(WORLDSTREAM_ALONE)/worldstream/zone_owners.c
	$(CC) -std=c11 -Wall -Wextra -Werror -Wno-unused-function -I$(WORLDSTREAM_ALONE) -o $(WORLDSTREAM_ALONE)/worldstream_test \
		$(WORLDSTREAM_ALONE)/worldstream/test/worldstream_test.c $(WORLDSTREAM_ALONE)/worldstream.o \
		$(WORLDSTREAM_ALONE)/zone_owners.o
	./$(WORLDSTREAM_ALONE)/worldstream_test 100 4
	@! nm $(WORLDSTREAM_ALONE)/worldstream.o $(WORLDSTREAM_ALONE)/zone_owners.o | grep -E ' [BbDdCS] ' \
		&& ! nm -u $(WORLDSTREAM_ALONE)/worldstream.o $(WORLDSTREAM_ALONE)/zone_owners.o | grep -vE '^ *U? *_*(assert|mem|bzero|stack_chk|qsort)|:$$|^$$' | grep . \
		&& echo "check-worldstream-module: PASS (builds and links with the ledger alone, holds no state, calls only assert, memcpy, memset and qsort)" \
		|| (echo "check-worldstream-module: FAIL (data of its own, or a call it may not make)" && exit 1)
test-worldstream-sim: $(OBJ_DIR)
	$(WORLDSTREAM_CC) -o $(OBJ_DIR)/worldstream_sim $(WORLDSTREAM_SIM_SRCS) -lm
	./$(OBJ_DIR)/worldstream_sim gate $(or $(SEEDS),20)
worldstream-sim: $(OBJ_DIR)
	$(WORLDSTREAM_CC) -o $(OBJ_DIR)/worldstream_sim $(WORLDSTREAM_SIM_SRCS) -lm
	./$(OBJ_DIR)/worldstream_sim all $(or $(SEEDS),20)

# The ledger on made-up frames, beside what it replaced (ledger_sim.c).
.PHONY: ledger-sim
ledger-sim: $(OBJ_DIR)
	$(CC) -std=c11 -O2 -Wall -Wextra -I. -o $(OBJ_DIR)/ledger_sim$(PLATFORM_EXE_SUFFIX) ledger/test/ledger_sim.c -lm
	./$(OBJ_DIR)/ledger_sim$(PLATFORM_EXE_SUFFIX)

# The client's one telemetry module (src/telemetry/telemetry.h,
# docs/TELEMETRY.md): every source documented, every alias named, no alias
# read with getenv outside the module, no ported line printed around it, the
# page signal used only for the events the page acts on. Shaped like
# check-pt-switch: the tool is the gate.
.PHONY: check-telemetry
check-telemetry:
	@python3 $(REPO_ROOT)/tools/telemetry_audit.py . | tail -1 | grep -q "^total 0$$" \
		&& echo "check-telemetry: PASS (one telemetry module, every source documented)" \
		|| (python3 $(REPO_ROOT)/tools/telemetry_audit.py . && echo "check-telemetry: FAIL" && exit 1)

# check-game-clock: no game logic reads the wall clock (docs/archive/2026-12/GAME_CLOCK.md):
# every PlatformWindow_Ticks64 read outside the clock, platform/, perf/,
# telemetry/, main/main_pacing.c and tests says why it is not game time.
.PHONY: check-game-clock
check-game-clock:
	@python3 $(REPO_ROOT)/tools/game_clock_audit.py . | tail -1 | grep -q "^total 0$$" \
		&& echo "check-game-clock: PASS (one game clock; every other wall read is marked)" \
		|| (python3 $(REPO_ROOT)/tools/game_clock_audit.py . && echo "check-game-clock: FAIL" && exit 1)

# What a main screen of ours sends when it opens, against what the recordings always
# send (tools/rsprox/screen_openings.tsv): its size, its clientscripts, its events.
# The bank was 331 px tall for five months because nothing asked (2026-12-31).
.PHONY: check-screen-openings
check-screen-openings:
	@python3 $(REPO_ROOT)/tools/rsprox/rsprox_openings.py check | tail -1 | grep -q "^total 0$$" \
		&& echo "check-screen-openings: PASS (every main screen opens as recorded, or its gap is a known row)" \
		|| (python3 $(REPO_ROOT)/tools/rsprox/rsprox_openings.py check; echo "check-screen-openings: FAIL" && exit 1)

check-pt-switch:
	@python3 $(REPO_ROOT)/tools/pt_switch_audit.py . | tail -1 | grep -q "^total 0$$" \
		&& echo "check-pt-switch: PASS (no switch inside a protothread)" \
		|| (python3 $(REPO_ROOT)/tools/pt_switch_audit.py . && echo "check-pt-switch: FAIL" && exit 1)

# No include goes up a layer (tools/check_layers.py: the layers, and what each
# holds). What went up when it was written is in tools/layers_today.txt, a list
# that only gets shorter.
.PHONY: check-layers
check-layers:
	@python3 $(REPO_ROOT)/tools/check_layers.py --self-test
	@python3 $(REPO_ROOT)/tools/check_layers.py $(REPO_ROOT) \
		&& echo "check-layers: PASS" || (echo "check-layers: FAIL" && exit 1)

# Work is started through app/work/app_work.h, whose call says whether the
# picture waits (tools/check_work_door.py: who may put a task on a queue by name).
.PHONY: check-work-door
check-work-door:
	@python3 $(REPO_ROOT)/tools/check_work_door.py --self-test
	@python3 $(REPO_ROOT)/tools/check_work_door.py $(REPO_ROOT) \
		&& echo "check-work-door: PASS" || (echo "check-work-door: FAIL" && exit 1)

# How the client is put together, all of it: run this before a change lands. Each
# part is a target of its own; under a minute with -j4 -k.
STRUCTURE_CHECKS = check-layers check-work-door check-app-boundary check-world-deps check-worldstream-module check-ledger-module \
	check-task-modules check-store-readers check-rscache-isolation check-cs2-asset-waits check-no-drain \
	check-pt-switch check-pt-wait check-tree-walks check-game-clock check-telemetry check-bare-alloc check-group-ends
.PHONY: check-structure
check-structure: $(STRUCTURE_CHECKS)
	@echo "check-structure: PASS ($(words $(STRUCTURE_CHECKS)) checks)"

# check-doc-citations: every `docs/X.md "Heading"` citation in a tracked file
# names a heading docs/X.md has (tools/check_doc_citations.py). A bold label or
# a table row is not a heading: cite the heading it sits under.
.PHONY: check-doc-citations
check-doc-citations:
	@python3 $(REPO_ROOT)/tools/check_doc_citations.py --repo $(REPO_ROOT) \
		&& echo "check-doc-citations: PASS" \
		|| (echo "check-doc-citations: FAIL" && exit 1)

# No client task suspends with PT_WAITING (PT_WAIT_UNTIL / _WHILE / PT_RESTART):
# the task queues assert on it (asyncio.h). A map load's reprime wait did,
# and the first rebuild after a live reload stopped there (fault A8).
.PHONY: check-pt-wait
check-pt-wait:
	@python3 $(REPO_ROOT)/tools/pt_wait_audit.py . | tail -1 | grep -q "^total 0$$" \
		&& echo "check-pt-wait: PASS (every wait of a task says what it is on)" \
		|| (python3 $(REPO_ROOT)/tools/pt_wait_audit.py . && echo "check-pt-wait: FAIL" && exit 1)

# Every loop over a whole UI tree says what it is: metered (the frame loop's
# scan meter fails a steady frame that keeps walking -- @see UITREE_SCAN_METER)
# or exempt with a reason (boot, teardown, a debug dump). An unmarked one is how
# an uncached per-frame lookup got in unseen: the Stone Drawer at 68 ms a frame
# on the phone, 2026-09-21.
.PHONY: check-tree-walks
check-tree-walks:
	@python3 $(REPO_ROOT)/tools/tree_walk_audit.py . | tail -1 | grep -q "^total 0$$" \
		&& echo "check-tree-walks: PASS (every whole-tree walk is metered or exempt)" \
		|| (python3 $(REPO_ROOT)/tools/tree_walk_audit.py . && echo "check-tree-walks: FAIL" && exit 1)

# The runtime half of check-tree-walks: the real client, headless, under every
# frame provider (and the phone's mobile identity), with the scan meter set to
# abort. Its own objects and binary, so it never races another session's build.
.PHONY: check-scan-meter
check-scan-meter:
	$(MAKE) EMBED_SERVER=1 OPT=1 PLATFORM_OBJ_BASE=build_scanmeter \
		PLATFORM_TARGET=torirs_scanmeter torirs_scanmeter
	OSRS_REV=$(OSRS_REV) $(REPO_ROOT)/tools/scan_meter_gate.sh $(SRC_DIR)/torirs_scanmeter

# The fast, self-contained unit tests (tools/unit_tests.list), each built and
# run at OPT=0 -- asserts on: at OPT=1 every client object is -DNDEBUG and
# several tests were green only because their asserts could not fire -- in an
# object directory of its own (UNIT_TESTS_OBJ_BASE, default build_unit_tests),
# so it runs beside other sessions' builds. One line per test that did not pass
# and a total; non-zero on any failure. Until 2026-12-02 nothing ran these and
# twenty had rotted (logs/taskq/fix_broken_tests/NOTES.md). A test that reads a
# cache takes it from UNIT_TESTS_CACHES (default: the main checkout) and is a
# printed SKIP when neither place has it. No quest, content or server-pack test
# is in the list: those build or read the packs, and are run one at a time.
# UNIT_TESTS_ONLY='test-a test-b' runs just those of the list.
# Ten targets to a make (UNIT_TESTS_GROUP; 1: each its own): the whole list, from
# an empty folder, is nine minutes at UNIT_TESTS_JOBS=2 (2026-12-28).
UNIT_TESTS_OBJ_BASE ?= build_unit_tests
.PHONY: check-unit-tests
check-unit-tests:
	@python3 $(REPO_ROOT)/tools/check_unit_tests.py --obj-base $(UNIT_TESTS_OBJ_BASE) \
		--make "$(MAKE)" $(if $(UNIT_TESTS_CACHES),--caches "$(UNIT_TESTS_CACHES)")

# Generated revconfig roles must match the cache packs they were generated
# from, and every derive= fact must be one App_RoleDeriveFallback knows. Shaped
# like check-pt-switch: the tool is the gate, the makefile only names it.
.PHONY: check-revconfig-roles
check-revconfig-roles:
	python3 $(REPO_ROOT)/tools/revconfig_roles_from_pack.py --content $(TORIRSSERVER_CONTENT_DIR) --check

# The quest driver's Lua/C ABI: every api_drive.<name>(...) call site in
# script/plugins/quest_driver/*.lua matched against its C registration
# (arity read, values pushed) in src/plugin/torirs_plugin_drive*.c. Shaped
# like check-pt-switch and check-revconfig-roles: the tool is the gate, the
# makefile only names it. A permanent gate (R3) -- it stays after the verbs
# it currently flags are fixed.
.PHONY: check-drive-abi
check-drive-abi:
	python3 $(REPO_ROOT)/tools/quest_gate/check_drive_abi.py

# A quest port that dropped a LostCity camera cutscene (DROPPED: LostCity
# frames the camera, the port never does; PARTIAL: fewer moveto/lookat ops)
# fails here -- the guide never asks for a cutscene, so no quest test would
# notice (Fight Arena's ogre pen, 2026-09-30). WIKI_MISSING never fails it:
# the post-LostCity quests are the wiki backlog specced in docs/quests/
# cutscenes/, not a port that lost something. gate.py's cutscene_row_required
# is the other half: a quest whose content frames the camera must assert it.
.PHONY: check-quest-cutscenes
check-quest-cutscenes:
	python3 $(REPO_ROOT)/tools/quest_gate/cutscene_sweep.py --repo $(REPO_ROOT) --only-open --fail-on-dropped

# Every statically known landing (p_teleport / p_telejump / a maplink row's dest) classified
# against the map: a landing on a solid tile with nowhere to step, or in a sealed pocket, strands
# the player (b70/b71: a dozen quests and minigames did). Fails on such a landing that
# tools/quest_gate/landing_audit_baseline.tsv does not list with a reason; the baseline only
# shrinks. ~15 s, no client boot. Report: build/orchestrator/landing_audit.tsv.
.PHONY: check-landings
check-landings:
	python3 $(REPO_ROOT)/tools/quest_gate/landing_audit.py --root $(REPO_ROOT) --quiet --gate

# Every statically known npc spawn whose type has an [opnpcN] handler, classified by whether a player
# can stand where the op reaches it: an npc behind a counter, bar, booth or cell bars answers "I
# can't reach that!" unless the op has an [apnpcN] twin with p_aprange (b72: bankers, Hunter Guild,
# Krystilia, the Mos Le'Harmless shops). Fails on such a hit that
# tools/quest_gate/npc_reach_audit_baseline.tsv does not list with a reason; the baseline only
# shrinks. ~30 s, no client boot. Report: build/orchestrator/npc_reach_audit.tsv.
.PHONY: check-npc-reach
check-npc-reach:
	python3 $(REPO_ROOT)/tools/quest_gate/npc_reach_audit.py --root $(REPO_ROOT) --quiet --gate

# The quest gate: static lint first (cheap, no client boot needed to catch a
# numeric id, a self-completing setup cheat, a pinned "PASS", a duplicate
# t.do name or an unknown content symbol), then one private-session client
# process per quest test, a ledger and a numbered screenshot per interaction,
# red on any FAIL row, any missing or undersized shot, any duplicate shot
# MD5, a shot matching the boot/Character-Creator fingerprint, or (once a
# quest's own source uses the scaffold these describe) a shape short of the
# minimum -- see tools/quest_gate/gate.py's own module docstring. QUEST=<name>
# runs/checks/lints one quest (test/quests/<name>.lua); with no QUEST, every
# discovered quest runs (test/quests/[!_]*.lua -- the underscore prefix is
# _conformance.lua's, never a quest, same rule quest_list.py's own discover()
# applies).
.PHONY: test-quests
test-quests:
	python3 $(REPO_ROOT)/tools/quest_gate/lint_quest.py $(if $(QUEST),$(REPO_ROOT)/test/quests/$(QUEST).lua,$(REPO_ROOT)/test/quests/[!_]*.lua)
	python3 $(REPO_ROOT)/tools/quest_gate/run.py $(if $(QUEST),$(QUEST),--all)
	python3 $(REPO_ROOT)/tools/quest_gate/gate.py $(if $(QUEST),$(QUEST))

# Verb conformance: call EVERY verb the quest driver exposes on `t`, exactly
# once, against a live world, and record what each one actually did. This is
# the gate that replaces "it compiles" -- a driver change is believed only
# when this table moves. It builds its own binary into its own objdir, ensures
# the script pack, runs test/quests/_conformance.lua in a private session,
# prints one row per verb, and is red while ANY verb fails, aborts or is
# missing a row. tools/quest_gate/verb_list.py --check runs first, so a verb
# added to the driver with no row in the harness fails here rather than being
# quietly never called.
.PHONY: test-quest-conformance check-quest-verbs
test-quest-conformance:
	python3 $(REPO_ROOT)/tools/quest_gate/conformance.py

check-quest-verbs:
	python3 $(REPO_ROOT)/tools/quest_gate/verb_list.py --check

# Every content name a test or the driver passes as a literal -- in a cheat
# line, a symbol verb, a variable read -- exists in the present content
# (tools/quest_gate/test_names.py). A renamed variable otherwise leaves a test
# that passes having tested nothing. The first line is the reader's own test.
.PHONY: check-test-names
check-test-names:
	python3 $(REPO_ROOT)/tools/quest_gate/test_names_test.py
	python3 $(REPO_ROOT)/tools/quest_gate/test_names.py

# The cheat ladder, proved from a real client run. test/quests/_cheats.lua is
# not a quest (the leading underscore keeps it out of `run.py --all`): it is
# one ledger row per command `t.cheat` now has to be able to reach --
# ::give, ::setlevel, ::setvar, ::spawn, ::kill, ::tele, and a bogus line that
# must answer `no_row`. Before ToriRSServer_RunCheatForTest existed, every one
# of those but ::tele answered `no_row` and did nothing at all to the test that
# asked for it, which is a setup that silently states nothing
# (docs/QUEST_SERVER_CHEATS.md B).
#
# Red twice over, deliberately: the script itself finishes non-zero on any
# failed row, and the ledger is re-read afterwards so a run that died before it
# could write its own verdict cannot pass by leaving no evidence.
.PHONY: test-quest-cheats
test-quest-cheats:
	python3 $(REPO_ROOT)/tools/quest_gate/run.py --script $(REPO_ROOT)/test/quests/_cheats.lua --name cheats --no-publish
	python3 -c 'import sys; sys.path.insert(0, "$(REPO_ROOT)/tools/quest_gate"); import ledger; rows, summary = ledger.read("$(REPO_ROOT)/build/quest_gate/cheats/ledger.tsv"); bad = [r for r in (rows or []) if r["verdict"] != "PASS"]; [print("FAIL row:", r["step"], r["detail"]) for r in bad]; print("no ledger.tsv") if rows is None else None; sys.exit(1 if (bad or not rows or summary is None) else 0)'

# Walkmerge blend (Model.maskAnimate port) + seq-meta plumbing.
test-walkmerge: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/walkmerge_test \
		world/test/walkmerge_test.c $(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/walkmerge_test

# Parity of the `segment` raster family against the shipping `branching`
# kernels: every flat / gouraudhsllightness / textured variant over a triangle
# set covering interior, clipped, degenerate and inverted-winding cases.
# Standalone TU, no cache or disk.
test-segment: $(OBJ_DIR)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
		-I$(TORIDRAW_DIR) -o $(OBJ_DIR)/segment_parity_test \
		$(TORIDRAW_DIR)/toridraw_segment_parity_test.c -lm
	./$(OBJ_DIR)/segment_parity_test

# toridraw_trunc_div.h -- a truncating quotient compared with a bound, asked
# as a multiply -- against the divide it replaced, on every boundary and on
# random operands over the cull-point test's ranges. Standalone TU.
test-toridraw-trunc-div: $(OBJ_DIR)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -I$(TORIDRAW_DIR) -o $(OBJ_DIR)/toridraw_trunc_div_test \
		$(TORIDRAW_DIR)/toridraw_trunc_div_test.c
	./$(OBJ_DIR)/toridraw_trunc_div_test

# The fixed-point setup of the C triangle kernels and texture spans, reached:
# negative edge deltas, clipped vertices, shade planes and texture steps on
# every triangle shape, including kernels nothing else calls. It exists for
# check-ubsan-units, where a left shift of a negative int stops it, and it
# prints one digest per kernel so a change to the setup arithmetic can be
# proved bit-for-bit by diffing two runs. The native build takes the lane's
# span (NEON here); the second build takes the scalar span. Standalone TU.
SETUP_SHIFT_TEST_CFLAGS = -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter \
	-Wno-unused-function -Wno-pointer-sign -I$(TORIDRAW_DIR)
test-toridraw-setup-shift: $(OBJ_DIR)
	$(CC) $(SETUP_SHIFT_TEST_CFLAGS) -o $(OBJ_DIR)/setup_shift_test \
		$(TORIDRAW_DIR)/toridraw_setup_shift_test.c -lm
	$(CC) $(SETUP_SHIFT_TEST_CFLAGS) -DNEON_DISABLED=1 -DAVX2_DISABLED=1 \
		-DSSE41_DISABLED=1 -DSSE2_DISABLED=1 -DSSE_DISABLED=1 \
		-o $(OBJ_DIR)/setup_shift_test_scalar $(TORIDRAW_DIR)/toridraw_setup_shift_test.c -lm
	@for t in setup_shift_test setup_shift_test_scalar; do \
		./$(OBJ_DIR)/$$t > $(OBJ_DIR)/$$t.txt || { cat $(OBJ_DIR)/$$t.txt; exit 1; }; \
		echo "$$t: $$(tail -1 $(OBJ_DIR)/$$t.txt)"; \
	done

# The same test on the x86 spans the win32, win64, web and Android x86 lanes
# select: SSE2, SSE4.1 and AVX2. On an arm64 Mac they are built for x86_64
# and run under Rosetta; on an x86_64 host natively (AVX2 only where the CPU
# has it); anywhere else they are skipped, and the target says so.
test-toridraw-setup-shift-x86: $(OBJ_DIR)
	@host="$$(uname -s)-$$(uname -m)"; arch=""; run=""; avx2=1; \
	if [ "$$host" = "Darwin-arm64" ] && arch -x86_64 /usr/bin/true 2>/dev/null; then \
		arch="-arch x86_64"; run="arch -x86_64"; \
	elif [ "$$(uname -m)" = "x86_64" ]; then \
		grep -qw avx2 /proc/cpuinfo 2>/dev/null || sysctl -n machdep.cpu.leaf7_features 2>/dev/null | grep -qw AVX2 || avx2=0; \
	else echo "test-toridraw-setup-shift-x86: no x86_64 on $$host; skipped"; exit 0; fi; \
	for lane in "sse2:-mno-sse4.1 -mno-sse4.2 -mno-avx" "sse41:-msse4.1" "avx2:-mavx2"; do \
		n=$${lane%%:*}; f=$${lane#*:}; \
		if [ $$n = avx2 ] && [ $$avx2 = 0 ]; then echo "setup_shift_test_$$n: no AVX2 on this CPU; skipped"; continue; fi; \
		$(CC) $(SETUP_SHIFT_TEST_CFLAGS) $$arch $$f -o $(OBJ_DIR)/setup_shift_test_$$n \
			$(TORIDRAW_DIR)/toridraw_setup_shift_test.c -lm || exit 1; \
		$$run ./$(OBJ_DIR)/setup_shift_test_$$n > $(OBJ_DIR)/setup_shift_test_$$n.txt \
			|| { cat $(OBJ_DIR)/setup_shift_test_$$n.txt; exit 1; }; \
		echo "setup_shift_test_$$n: $$(tail -1 $(OBJ_DIR)/setup_shift_test_$$n.txt)"; \
	done

# The same parity, on every pixel format the library claims to support.
#
# This is the proof that the raster families are format-agnostic: a solid face
# reaches the framebuffer through the palette and alpha_blend, and a textured
# one composes in 8-bit texel lanes and converts once at the store. Neither a
# channel order nor a channel width is a term in what they compute, so every
# format runs every arm -- solid and textured -- and all of them must agree
# with the same branching references.
#
# -Werror=incompatible-pointer-types is the point of the compile: a kernel that
# has not been converted cannot silently accept a native buffer.
TORIDRAW_PIXEL_FORMATS = \
	XRGB8888:1 ARGB8888:2 RGBA8888:3 ABGR8888:4 BGRA8888:5 RGB565:6 ARGB1555:7 \
	RGB565_BE:8

.PHONY: test-segment-formats
test-segment-formats: $(OBJ_DIR)
	@fail=""; \
	for spec in $(TORIDRAW_PIXEL_FORMATS); do \
		name=$${spec%%:*}; val=$${spec##*:}; \
		$(CC) -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
			-Werror=incompatible-pointer-types -DTORIDRAW_PIXEL_FORMAT=$$val \
			-I$(TORIDRAW_DIR) -o $(OBJ_DIR)/segment_parity_$$name \
			$(TORIDRAW_DIR)/toridraw_segment_parity_test.c -lm \
			|| { echo "  $$name: COMPILE FAILED"; fail="$$fail $$name"; continue; }; \
		out=$$(./$(OBJ_DIR)/segment_parity_$$name 2>&1); \
		bad=$$(printf '%s\n' "$$out" | grep -c '  FAIL ' || true); \
		if [ "$$bad" -ne 0 ]; then \
			echo "  $$name: $$bad failure(s)"; fail="$$fail $$name"; \
		else \
			echo "  $$name: all families agree"; \
		fi; \
	done; \
	if [ -n "$$fail" ]; then echo "segment format matrix FAILED:$$fail"; exit 1; fi; \
	echo "segment format matrix: all green"

# Public model-face dispatch: four typed SD slots, six typed HD slots, complete
# vtables, pass-requirement flags, and per-call selection. CPU-only, no cache/disk.
ifneq ($(strip $(ASAN_DYLD_SHIM)),)
RASTER_KERNEL_TEST_ENV = DYLD_INSERT_LIBRARIES=$(abspath $(ASAN_DYLD_SHIM))
endif

test-raster-kernel: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) $(filter -fsanitize=%,$(LDFLAGS)) -lm $(PLATFORM_STRIP_LDFLAGS) \
		-o $(OBJ_DIR)/raster_kernel_test \
		$(TORIDRAW_DIR)/toridraw_raster_kernel_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o $(ASAN_COMPAT_SRC)
	$(RASTER_KERNEL_TEST_ENV) ./$(OBJ_DIR)/raster_kernel_test

# The player's brightness: the palette at the slider's 21 steps against the client's arithmetic, three
# known colours, textures, and that the default is what it was to the last bit.
.PHONY: test-toridraw-brightness
test-toridraw-brightness: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) $(filter -fsanitize=%,$(LDFLAGS)) -lm $(PLATFORM_STRIP_LDFLAGS) \
		-o $(OBJ_DIR)/toridraw_brightness_test \
		$(TORIDRAW_DIR)/toridraw_brightness_test.c $(TORIDRAW_UNITY_LINK_OBJS) $(ASAN_COMPAT_SRC)
	$(RASTER_KERNEL_TEST_ENV) ./$(OBJ_DIR)/toridraw_brightness_test

# The 2D library's ARGB packs and rotated-blit start, which shift an alpha
# into bit 31 and a negative pivot: run for check-ubsan-units.
test-toridraw-2d-wrap: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) $(filter -fsanitize=%,$(LDFLAGS)) -lm $(PLATFORM_STRIP_LDFLAGS) \
		-o $(OBJ_DIR)/toridraw_2d_wrap_test \
		$(TORIDRAW_DIR)/toridraw_2d_wrap_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o $(ASAN_COMPAT_SRC)
	$(RASTER_KERNEL_TEST_ENV) ./$(OBJ_DIR)/toridraw_2d_wrap_test

# The same routing contract, compiled and linked under a SECOND pixel format.
#
# It used to be "the 16-bit ABI", and the test carried a set of #ifdefs saying
# what a 16-bit build could not do: textured faces collapsed to solid classes,
# the depth family was absent, HD was six no-op callbacks. None of that is true
# any more, and the test has no format conditionals left -- the same source
# asserts the same contract, and the point of building it twice is that it HAS
# to.
#
# RGB565 is the arm that proves the most, because it differs from the default
# in both of the ways a format can: channel width and the pack that follows
# from it. The asm lanes stay in $(TORIDRAW_CFLAGS) deliberately -- each door
# is gated on TORIPIXEL_IS_XRGB8888 and declines on its own, and this recipe
# not needing to strip them is the check that they do.
TORIDRAW_ALT_FORMAT = TORIDRAW_PF_RGB565
TORIDRAW_ALT_FORMAT_NAME = rgb565

# The font object is gone from this list for the same reason as its
# XRGB8888 twin: toridraw_unity.c compiles toridraw_font.c itself.
RASTER_KERNEL_ALTFMT_OBJS = $(OBJ_DIR)/toridraw_unity_altfmt.o \
	$(OBJ_DIR)/bmp_altfmt.o

TORIDRAW_ALTFMT_CFLAGS = $(TORIDRAW_CFLAGS) -DTORIDRAW_PIXEL_FORMAT=$(TORIDRAW_ALT_FORMAT)

$(OBJ_DIR)/toridraw_unity_altfmt.o: $(TORIDRAW_UNITY_SRC) | $(OBJ_DIR)
	$(CC) $(TORIDRAW_ALTFMT_CFLAGS) -w -c $< -o $@


$(OBJ_DIR)/bmp_altfmt.o: $(BMP_DIR)/bmp.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -DTORIDRAW_PIXEL_FORMAT=$(TORIDRAW_ALT_FORMAT) -w -c $< -o $@

test-raster-kernel-altformat: $(OBJ_DIR) $(RASTER_KERNEL_ALTFMT_OBJS) $(TORIDRAW_PROJECTION_ASM_OBJ) $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -DTORIDRAW_PIXEL_FORMAT=$(TORIDRAW_ALT_FORMAT) \
		$(filter -fsanitize=%,$(LDFLAGS)) \
		-lm $(PLATFORM_STRIP_LDFLAGS) \
		-o $(OBJ_DIR)/raster_kernel_$(TORIDRAW_ALT_FORMAT_NAME)_test \
		$(TORIDRAW_DIR)/toridraw_raster_kernel_test.c $(RASTER_KERNEL_ALTFMT_OBJS) \
		$(TORIDRAW_PROJECTION_ASM_OBJ) $(ASAN_COMPAT_SRC)
	$(RASTER_KERNEL_TEST_ENV) ./$(OBJ_DIR)/raster_kernel_$(TORIDRAW_ALT_FORMAT_NAME)_test

# ToriDraw2D_BlitArgbScaledAlpha's 1:1 shortcut against the stepping loop it
# skips. Every if3 interface sprite reaches that call whether or not its
# component box differs from the image, and in a measured client frame all of
# them were 1:1 -- so the shortcut is the common path, not the rare one, and it
# has to be exact. Standalone TU, no cache or disk.
# Gouraud span-fill kernels: bit-exactness against the reference twin first,
# then ns/pixel over a replayed trace of real spans. The scene bench's `render`
# p50 repeats to +/-1-3% and the whole span fill is a few percent of it, so a
# kernel change is smaller than that harness's own spread and has to be scored
# here instead. TRACE=<file> replays a capture made with -DTORIDRAW_SPAN_TRACE=1;
# without one it falls back to a synthetic distribution and says so.
test-span-bench: $(OBJ_DIR)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
		-I$(TORIDRAW_DIR) -o $(OBJ_DIR)/span_bench \
		$(TORIDRAW_DIR)/toridraw_span_bench.c -lm
	./$(OBJ_DIR)/span_bench $(TRACE)

# The hand-written texture span kernel against the C twin it replaces: every
# pixel of 8000 spans compared, then a timing of both, interleaved, best-of.
#
# Interleaved and best-of because the two are within a factor of two of each
# other and this machine's clock drifts more than that difference over a run of
# consecutive passes -- alternating them puts both sides in the same weather.
#
# Only the two x86 Windows lanes have a kernel; anywhere else there is nothing
# to score, and saying so is better than silently testing the C against itself.
test-texspan-asm: $(OBJ_DIR)
ifeq ($(TEXSPAN_ASM_SRC),)
	@echo "test-texspan-asm: no kernel for PLATFORM=$(PLATFORM) -- nothing to score"
else
	@# Two steps, and for the same reason $(TEXSPAN_ASM_OBJ) is its own rule:
	@# the C half needs $(PLATFORM_BASE_CFLAGS) or the lane's ISA floor is not
	@# the one being tested -- win32 without -march=pentium4 has no SSE2 and
	@# the reference twin does not compile -- while the asm half must not see
	@# them, because -include win32_compat.h reaches the assembler as several
	@# hundred lines of "no such instruction".
	$(CC) -I$(TORIDRAW_DIR) -c $(TEXSPAN_ASM_SRC) -o $(OBJ_DIR)/texspan_asm_test_kernel.o
	$(CC) -std=c11 -O2 -g -Wall -Wno-unused-parameter -Wno-unused-function 		-Wno-unused-but-set-variable $(PLATFORM_BASE_CFLAGS) 		-I$(TORIDRAW_DIR) -o $(OBJ_DIR)/texspan_asm_test 		$(TORIDRAW_DIR)/toridraw_texspan_asm_test.c 		$(OBJ_DIR)/texspan_asm_test_kernel.o -lm
	./$(OBJ_DIR)/texspan_asm_test
endif

# The hand-written gouraud triangle against the C twin it replaces: every pixel
# of a framebuffer, over randomised triangles, compared exactly.
#
# Exactly, not approximately. The 4-pixel colour quantization in
# toridraw_gouraud_span_fill_short is visible output -- toridraw_segment_parity
# _test pins it separately -- so a kernel that merely looked the same would be
# changing what the client draws.
#
# The generators are the point, not the count: uniform random triangles are
# almost all interior and would never reach the degenerate, flat-topped, sliver
# and fully-offscreen cases where a hand-written walk actually breaks.
#
# i686 only; anywhere else there is nothing to score, and saying so beats
# silently testing the C against itself.
test-gouraud-tri-asm: $(OBJ_DIR)
ifeq ($(GOURAUD_TRI_ASM_SRC),)
	@echo "test-gouraud-tri-asm: no kernel for PLATFORM=$(PLATFORM) -- nothing to score"
else
	@# Split for the same reason as test-texspan-asm: the C half needs
	@# $(PLATFORM_BASE_CFLAGS) or it is not the lane's ISA floor under test,
	@# and the asm half must not see them, because -include win32_compat.h
	@# reaches the assembler as several hundred bad instructions.
	$(CC) -I$(TORIDRAW_DIR) -c $(GOURAUD_TRI_ASM_SRC) -o $(OBJ_DIR)/gouraud_tri_asm_test_kernel.o
	$(CC) -std=c11 -O2 -g -Wall -Wno-unused-parameter -Wno-unused-function 		-Wno-unused-but-set-variable $(PLATFORM_BASE_CFLAGS) 		-I$(TORIDRAW_DIR) -o $(OBJ_DIR)/gouraud_tri_asm_test 		$(TORIDRAW_DIR)/toridraw_gouraud_tri_asm_test.c 		$(OBJ_DIR)/gouraud_tri_asm_test_kernel.o -lm
	./$(OBJ_DIR)/gouraud_tri_asm_test
endif

# The hand-written flat triangle kernels against the C twins they replace --
# all four entries, because each can fail in a way the others cannot: the
# single walk, the blend, the batch's draw order, and the batch's per-row
# alpha. Same split-compile argument as test-gouraud-tri-asm.
#
# i686 only; anywhere else there is nothing to score.
test-flat-tri-asm: $(OBJ_DIR)
ifeq ($(FLAT_TRI_ASM_SRC),)
	@echo "test-flat-tri-asm: no kernel for PLATFORM=$(PLATFORM) -- nothing to score"
else
	$(CC) -I$(TORIDRAW_DIR) -c $(FLAT_TRI_ASM_SRC) -o $(OBJ_DIR)/flat_tri_asm_test_kernel.o
	$(CC) -std=c11 -O2 -g -Wall -Wno-unused-parameter -Wno-unused-function \
		-Wno-unused-but-set-variable $(PLATFORM_BASE_CFLAGS) \
		-I$(TORIDRAW_DIR) -o $(OBJ_DIR)/flat_tri_asm_test \
		$(TORIDRAW_DIR)/toridraw_flat_tri_asm_test.c \
		$(OBJ_DIR)/flat_tri_asm_test_kernel.o -lm
	./$(OBJ_DIR)/flat_tri_asm_test
endif

# The hand-written perspective-textured triangle against the C twin it
# replaces. Same argument as test-gouraud-tri-asm, plus two of its own.
#
# The framebuffer is compared WITH guard bands on both sides, not just the
# picture: this walk clamps its own row count, and a kernel that ran one row
# past the bottom would write outside the viewport, which a picture-only
# comparison would score as a pass.
#
# Both texture widths are generated, because the kernel hoists the 64-vs-128
# dispatch out of the row loop and into the prologue -- so the two widths are
# two separately assembled copies of the fill, and testing one says nothing
# about the other.
#
# i686 only; anywhere else there is nothing to score.
test-textri-asm: $(OBJ_DIR)
ifeq ($(TEXTRI_ASM_SRC),)
	@echo "test-textri-asm: no kernel for PLATFORM=$(PLATFORM) -- nothing to score"
else
	@# Split for the same reason as the two above: the C half needs
	@# $(PLATFORM_BASE_CFLAGS) or it is not the lane's ISA floor under test,
	@# and the asm half must not see them.
	$(CC) -I$(TORIDRAW_DIR) -c $(TEXTRI_ASM_SRC) -o $(OBJ_DIR)/textri_asm_test_kernel.o
	$(CC) -std=c11 -O2 -g -Wall -Wno-unused-parameter -Wno-unused-function -Wno-unused-but-set-variable $(PLATFORM_BASE_CFLAGS) -I$(TORIDRAW_DIR) -o $(OBJ_DIR)/textri_asm_test $(TORIDRAW_DIR)/toridraw_textri_asm_test.c $(OBJ_DIR)/textri_asm_test_kernel.o -lm
	./$(OBJ_DIR)/textri_asm_test
endif

test-blit-scaled: $(OBJ_DIR)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
		-I$(TORIDRAW_DIR) -o $(OBJ_DIR)/blit_scaled_test \
		$(TORIDRAW_DIR)/toridraw_blit_scaled_test.c $(TORIDRAW_DIR)/toridraw_alloc.c -lm
	./$(OBJ_DIR)/blit_scaled_test

test-blit-opaque: $(OBJ_DIR)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
		-I$(TORIDRAW_DIR) -o $(OBJ_DIR)/blit_opaque_test \
		$(TORIDRAW_DIR)/toridraw_blit_opaque_test.c $(TORIDRAW_DIR)/toridraw_alloc.c -lm
	./$(OBJ_DIR)/blit_opaque_test

# The `gouraudrgb` family: per-channel RGB interpolation, as opposed to
# `gouraudhsllightness`, which walks a packed HSL16 word through the palette.
# No reference rasterizer produces the same pixels, so the checks are
# properties - coverage against the HSL twin (same walker), the colour plane
# against a double-precision plane, the channel clamp, and the alpha algebra.
# Standalone TU, no cache or disk.
test-gouraudrgb: $(OBJ_DIR)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
		-I$(TORIDRAW_DIR) -o $(OBJ_DIR)/gouraudrgb_test \
		$(TORIDRAW_DIR)/toridraw_gouraudrgb_test.c -lm
	./$(OBJ_DIR)/gouraudrgb_test

.PHONY: test-segment test-raster-kernel test-raster-kernel-altformat test-gouraudrgb test-texture-matrix test-texmap test-render-hd

# The `texplane` compositing matrix on the `branching` family:
# gate {texopaque,textrans,texalpha} x facealpha x modulate, plus clamp
# addressing. Twelve variants, each driven into a configuration where it must
# equal a plain SIMD kernel bit-exactly, with the algebra chained off that
# anchor. Also covers the arctangent table. Standalone TU, no cache or disk.
test-texture-matrix: $(OBJ_DIR)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
		-I$(TORIDRAW_DIR) -o $(OBJ_DIR)/texture_matrix_test \
		$(TORIDRAW_DIR)/toridraw_texture_matrix_test.c -lm
	./$(OBJ_DIR)/texture_matrix_test

# The mapped texture families - texcylinder / texcube / texsphere, twelve
# variants each. Checks the projections against a libm reference, the
# fixed-point uv plane setup against a double reference at real pixels, the
# compositing identity chain, that the three projections actually differ, and
# the cube face selection. Standalone TU, no cache or disk.
test-texmap: $(OBJ_DIR)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
		-I$(TORIDRAW_DIR) -o $(OBJ_DIR)/texmap_test \
		$(TORIDRAW_DIR)/toridraw_texmap_test.c -lm
	./$(OBJ_DIR)/texmap_test

# ToriDraw_RenderHD's per-face routing: does each face reach the kernel its
# render type, material gate and alpha name? Asserts on ToriDraw_HDRenderStats,
# because a mis-routed face still produces pixels and the image cannot tell.
test-render-hd: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/render_hd_test \
		$(TORIDRAW_DIR)/toridraw_render_hd_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		
	./$(OBJ_DIR)/render_hd_test

# Side-by-side viewer: a textured, alpha-blended model out of a dat1 cache
# rendered with both raster families plus an amplified difference pane.
# Run: ./build/segment_compare ../cache254 [model_id]
segment-compare: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/segment_compare \
		render/test/segment_compare_sdl.c engine/world_builder/test/world_whole.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	@echo "built $(OBJ_DIR)/segment_compare â run: $(OBJ_DIR)/segment_compare $(DAT1_CACHE)"

# Angle-unit guard for the compass/minimap rotated blit (camera yaw, 2048/turn).
test-rotate-blit: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/rotate_blit_test $(TORIMEM_SRCS) \
		render/test/rotate_blit_test.c render/trspk_sprite.c $(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/rotate_blit_test

# The indexed arena find must answer what the old linear scan answered.
# The depth renderers' draw order: radix words against a stable sort.
test-trspk-order-sort: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/trspk_order_sort_test $(TORIMEM_SRCS) \
		render/test/trspk_order_sort_test.c $(TRSPK_UNITY_SRC) \
		$(TORIDRAW_UNITY_LINK_OBJS) -lm
	./$(OBJ_DIR)/trspk_order_sort_test

test-trspk-modelarena-index: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/trspk_modelarena_index_test $(TORIMEM_SRCS) \
		render/test/trspk_modelarena_index_test.c $(TRSPK_UNITY_SRC) \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	./$(OBJ_DIR)/trspk_modelarena_index_test

# The bake scheduler (3rd/trspk/core/trspk_bake.h) beside its zones, against a
# fake back end: the frame's ledger, the frame-locked rule, a withheld
# frame, the retained group's page pool, the stage decision's rules.
# test-trspk-modelarena-index links the same toridraw
# objects: the trspk unity's bake module talks to the scene (ToriDraw_Scene*),
# which an OPT=0 link needs (LTO dropped the calls at OPT=1).
test-trspk-bake: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/trspk_bake_test $(TORIMEM_SRCS) \
		render/test/trspk_bake_test.c $(TRSPK_UNITY_SRC) \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	./$(OBJ_DIR)/trspk_bake_test

# The static world's zones (3rd/trspk/core/trspk_zone.h) against a fake back
# end: the table, the queue under the budget, prepared and present, the
# buffers' frames in flight and their bound, held records, kept zones and
# hides, a GPU loss, determinism, the largest window; and the scene's side
# (toridraw_scene.c) fed to it.
.PHONY: test-trspk-atlas
test-trspk-atlas: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/trspk_atlas_test $(TORIMEM_SRCS) \
		render/test/trspk_atlas_test.c $(TRSPK_UNITY_SRC) \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o $(LDFLAGS)
	./$(OBJ_DIR)/trspk_atlas_test

.PHONY: test-trspk-zone
test-trspk-zone: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/trspk_zone_test $(TORIMEM_SRCS) \
		render/test/trspk_zone_test.c $(TRSPK_UNITY_SRC) \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	./$(OBJ_DIR)/trspk_zone_test

# The same tests in a BAKE_PROFILING build (the telemetry source bake_profile):
# every report one well-formed JSON object, and the captures closed whole.
.PHONY: test-trspk-bake-profile
test-trspk-bake-profile: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -DTORIRS_BAKE_PROFILING=1 -o $(OBJ_DIR)/trspk_bake_profile_test $(TORIMEM_SRCS) \
		render/test/trspk_bake_test.c $(TRSPK_UNITY_SRC) \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/toridraw_model_sprite.o -lm
	./$(OBJ_DIR)/trspk_bake_profile_test

# The ES 3.0 painter's index packer. Header-only and GL-free, so it builds and
# runs natively whatever lane the core it belongs to is linked into.
test-es3-index-pack: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/es3_index_pack_test \
		platform/test/es3_index_pack_test.c
	./$(OBJ_DIR)/es3_index_pack_test

# The SSE2 sprite swizzle must reproduce the per-pixel rule bit for bit.
test-trspk-swizzle-simd: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/trspk_swizzle_simd_test \
		render/test/trspk_swizzle_simd_test.c
	./$(OBJ_DIR)/trspk_swizzle_simd_test

# The SSE2 colour kernel must reproduce the scalar one exactly.
test-trspk-color-simd: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/trspk_color_simd_test \
		render/test/trspk_color_simd_test.c
	./$(OBJ_DIR)/trspk_color_simd_test

# Vertex-bake microbenchmark: the inner loop of d3d9_bake_pose_vertices.
# It drives the REAL bake functions, never a copy, so a change to the
# shipping path is what moves this number. Run it with OPT=1 -- the frame
# it stands in for is an OPT=1 frame.
bench-trspk-bake: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/trspk_bake_bench \
		render/test/trspk_bake_bench.c render/trspk_toridraw.c $(TRSPK_UNITY_SRC) \
		$(TORIDRAW_UNITY_LINK_OBJS) $(PLATFORM_STRIP_LDFLAGS) -lm
	./$(OBJ_DIR)/trspk_bake_bench

# Packet exec seam against bare managers (no cache/disk). Links the app
# object set (exec calls into RS_UISlots which references App) minus main.
test-net-exec: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/net_exec_test \
		game/test/rs_gameproto_exec_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/net_exec_test

# The one table of packet kinds (net/rev/revpacket.c): every name has a row,
# the latch and flush sets the packet pump reads are derived from it, and every
# packet the executor handles is in it (tools/packet_kinds_check.py).
.PHONY: test-packet-kinds
test-packet-kinds: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/packet_kinds_test \
		net/rev/test/packet_kinds_test.c net/rev/revpacket.c $(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/packet_kinds_test
	python3 -I ../tools/packet_kinds_check.py --root .

# The packet model (game/rs_server_state.h) with no App and no UI tree: a
# packet in, the records and the stamped events out, per family it applies.
# Asserts on: the model and the test compile without NDEBUG, so the model's
# contract asserts are live here even in an OPT build.
.PHONY: test-rs-server-state
test-rs-server-state: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/world -I$(SRC_DIR)/world/test \
		-o $(OBJ_DIR)/rs_server_state_test \
		game/test/rs_server_state_test.c game/rs_server_state.c \
		$(filter-out $(MAIN_OBJS) $(OBJ_DIR)/rs_server_state.o,$(OBJS)) $(LDFLAGS)
	./$(OBJ_DIR)/rs_server_state_test

# The headless client's shadow of the packet model (scriptrun/scriptrun_shadow.h,
# TORIRS_SCRIPTRUN_SHADOW) against a hand-built core holding its own model
# (scriptrun/scriptrun_model.h): agreement writes nothing, a difference is one
# row until it changes, the event stream is aligned, the row names the packet
# that last touched the key, a group's unload drops what the bare model keeps.
# Asserts on, as above.
.PHONY: test-scriptrun-shadow
test-scriptrun-shadow: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG \
		-o $(OBJ_DIR)/scriptrun_shadow_test \
		scriptrun/test/scriptrun_shadow_test.c scriptrun/scriptrun_model.c \
		scriptrun/scriptrun_shadow.c scriptrun/scriptrun_zone.c game/rs_server_state.c \
		$(filter-out $(MAIN_OBJS) $(OBJ_DIR)/rs_server_state.o,$(OBJS)) $(LDFLAGS)
	./$(OBJ_DIR)/scriptrun_shadow_test

# The headless client's zone families (scriptrun/scriptrun_zone.h) and the
# effect log both clients keep (game/rs_effect_log.h): the real client's rule
# for each, at the records. Asserts on.
.PHONY: test-scriptrun-zone
test-scriptrun-zone: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG \
		-o $(OBJ_DIR)/scriptrun_zone_test \
		scriptrun/test/scriptrun_zone_test.c scriptrun/scriptrun_zone.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/scriptrun_zone_test

# The headless client's parallel queue (scriptrun/scriptrun_tasks.h) running
# the loc tasks both clients share (game/rs_loc_tasks.h): a change applies in
# the pump after its packet, a LOC_MERGE hides at start+1 and restores at
# end+1 on the bot's cycle, a rebuild drops it, a zone reset or a newer change
# cancels it, an unservable config drops a change, a tick ends with nothing
# but cycle waits. The bot's loc table is a recording stand-in. Asserts on.
.PHONY: test-scriptrun-tasks
test-scriptrun-tasks: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG \
		-o $(OBJ_DIR)/scriptrun_tasks_test \
		scriptrun/test/scriptrun_tasks_test.c scriptrun/scriptrun_tasks.c scriptrun/scriptrun_zone.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/scriptrun_tasks_test

# World entities (sailing, SAILING_PLAN C1): the WORLDENTITY_INFO delta
# reader, the class458 interpolator (incl. the 2047->1 wraparound arc), the
# footprint corner bake, and the archive-72 WevConfig decode against the real
# cache at ../cache.osrs239 (loud SKIP when absent).
test-wev: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/wev_test \
		world/test/wev_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/wev_test

# How a flattened hull is drawn (render/wev_flat.h): the strategy lookup,
# both strategies' frame transforms, and each bound against a real shared
# scene and worldview registry with no App.
.PHONY: test-wev-flat
test-wev-flat: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -o $(OBJ_DIR)/wev_flat_test \
		render/test/wev_flat_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/wev_flat_test

# World entities (sailing, SAILING_PLAN C2): REBUILD_WORLDENTITY_V4 (op 109)
# — the raw-carry parse arm, the view-sized bit-grid decode (13x13 stride,
# whole-stream rejection), and a 1-zone raft deck rebuilt through
# world_whole.h into a boat world sharing the root's ToriDraw scene,
# height-checked against a real root Lumbridge rebuild. Also the per-view
# element pools that make one shared scene safe: each view rebuilt with the
# other already built, plus the despawn sweep. Cache-backed against
# ../cache.osrs239 (loud SKIP when absent; the parse/decode/pool checks run).
test-wev-rebuild: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/wev_rebuild_test \
		world/test/wev_rebuild_test.c \
		engine/world_builder/test/world_whole.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/wev_rebuild_test

# The CLIENT half of friends / ignore / private chat: the store, the CS2 host
# ops, the friend-transmit registration, and the generated stack shapes. The
# server half already has two gates (`ToriRSServer --selftest` and
# `test-torirsserver-embed`); every bug this feature actually hit was on this side of
# the wire, and it had none. Needs no cache and no server on purpose â a gate
# that can SKIP is a gate that eventually only ever skips.
.PHONY: test-cs2-client-parity-ops
# The opcodes that decoded as raw `_<number>` (216, 1506, 4127, the indexed
# minimenu, hiscores, enum_getinputs, the friend sort chain), through the real
# VM dispatch and the real host, each against its reference client's behaviour.
test-cs2-client-parity-ops: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_cs2_client_parity_ops_test \
		game/test/rs_cs2_client_parity_ops_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/rs_cs2_client_parity_ops_test

test-social: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_social_test \
		game/test/rs_social_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/rs_social_test

# The friends-chat and clan stores fed server-shaped payloads: the decoders
# behind 3611-3627 and 3800-3890. Needs no cache.
.PHONY: test-clan
test-clan: $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/rs_clan_test $(TORIMEM_SRCS) \
		game/test/rs_clan_test.c game/rs_clan.c game/rs_friends_chat.c game/rs_social.c \
		net/jbase37.c
	./$(OBJ_DIR)/rs_clan_test

# The ground-item pile ops (7120..7122, 6859..6863) -- the whole input to the
# cache's ground-items overlay. All eight used to reach CS2VM2_Op_StackMetaStub
# and fake a zero, which for OBJSTACK_COUNT reads as "the tile is empty".
test-ground-items: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_ground_items_test \
		game/test/rs_ground_items_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/rs_ground_items_test

# Player-pick stack expansion + local-skip (Client-TS addViewportOptions).
test-sailing-navigation: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/sailing_navigation_test \
		game/test/sailing_navigation_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/sailing_navigation_test

# A game socket whose send failed is closed, not quiet: a real local socket
# reset by its peer, then a send (platform/test/platform_socket_dead_test.c).
.PHONY: test-platform-socket-dead
test-platform-socket-dead: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/platform_socket_dead_test \
		platform/test/platform_socket_dead_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/platform_socket_dead_test

# The logout button asks; the SERVER ends the session. Ending it locally was
# fine against a server that always says yes, and wrong against every rule that
# can refuse -- combat delay, a script that says not here -- because the client
# had already gone to the title screen with the socket shut.
test-logout-wait: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/world -I$(SRC_DIR)/world/test -o $(OBJ_DIR)/app_logout_wait_test \
		app/test/app_logout_wait_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/app_logout_wait_test

# The locs family's parallel tasks (app/app_tasks_locs.c) on a real root
# world, builder and parallel runner with a fake loader: one pending change
# per tile and layer (the newest replaces it, a delete waits for nothing,
# another tile's slow change holds nothing), a LOC_ANIM as a field on the
# pending change, a merge timed in its own view, a zone reset cancelling what
# is pending in its zone, zone packets held for an unbuilt view applied in
# arrival order once THAT view is built, a rebuild carrying a pending change
# over, and a logout cancelling it all. Asserts live in the test.
.PHONY: test-loc-tasks
test-loc-tasks: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/world -I$(SRC_DIR)/world/test \
		-o $(OBJ_DIR)/app_loc_tasks_test app/test/app_loc_tasks_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/app_loc_tasks_test

# A hull's sequences are wanted where they change, not every frame
# (app/app_wev.c): a spawn wants its idle once, a one-shot is wanted where it
# is set, and steady frames want nothing.
.PHONY: test-wev-seq-wants
test-wev-seq-wants: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG \
		-o $(OBJ_DIR)/app_wev_seq_want_test app/test/app_wev_seq_want_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/app_wev_seq_want_test

# The scripts family's parallel tasks (app/app_tasks_scripts.c): a visual
# script operation is one listed task that a newer set cancels and a closed
# interface drops; and TRIGGER_ONDIALOGABORT's listeners keep wire order (U9).
.PHONY: test-music-load test-tasks-scripts
# A song's loader reads on the asset queue and decodes on the compute queue
# (the background queue), and the song is installed only after the decode
# job: engine/dat2/task_dat2_music_load.c, against the real osrs239 cache.
test-music-load: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -DTASK_PROFILING=1 -o $(OBJ_DIR)/music_load_split_test \
		engine/dat2/test/music_load_split_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/music_load_split_test ..

# The world map's loader reads on the asset queue and decodes on the compute
# queue (the background queue), in bounded steps: engine/dat2/
# task_dat2_worldmap_load.c, against the real osrs242 cache.
.PHONY: test-worldmap-load
test-worldmap-load: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -DTASK_PROFILING=1 -o $(OBJ_DIR)/worldmap_load_split_test \
		engine/dat2/test/worldmap_load_split_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/worldmap_load_split_test ..

# A skeletal sequence's record, then its matrices when something shows it, and what
# the scene keeps of them (engine/dat2/task_dat2_skeletal_load.c), against the real
# osrs243 cache. SKELETAL_NTH=1: every sequence there is.
.PHONY: test-skeletal-load
SKELETAL_NTH ?= 20
test-skeletal-load: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -DTASK_PROFILING=1 -o $(OBJ_DIR)/skeletal_load_test \
		engine/dat2/test/skeletal_load_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/skeletal_load_test $(TASK_TEST_ROOT) $(SKELETAL_NTH)

# An animated loc whose sequence binds after the build (WorldBuilder_BindLocSequence)
# looks as one bound during it: its post transforms and its lighting, against
# the real osrs242 cache (engine/world_builder/world_scenery.u.c).
.PHONY: test-loc-seq-bind
test-loc-seq-bind: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/painters -I$(SRC_DIR)/engine/world_builder \
		-I$(SRC_DIR)/world -o $(OBJ_DIR)/loc_seq_late_bind_test \
		engine/world_builder/test/loc_seq_late_bind_test.c \
		engine/world_builder/test/world_whole.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/loc_seq_late_bind_test ..

# A sound effect's loader reads on the asset queue and renders on the compute
# queue (the background queue), in bounded steps, and adds the sound the moment
# the render ends: engine/dat2/task_dat2_sound_load.c, against the real
# osrs242 cache (the longest render, 8787, and three short effects).
# The loc config load on the time-sliced background queue, against the real
# cache.osrs242 (engine/dat2/test/loc_load_split_test.c): the loc group's
# split is made a bounded number of entries at a time, shared by every load
# waiting for it, and is the per-member decode byte for byte.
.PHONY: test-loc-load-split
test-loc-load-split: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -DTASK_PROFILING=1 -o $(OBJ_DIR)/loc_load_split_test \
		engine/dat2/test/loc_load_split_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/loc_load_split_test ..

.PHONY: test-sound-load
test-sound-load: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -DTASK_PROFILING=1 -o $(OBJ_DIR)/sound_load_split_test \
		engine/dat2/test/sound_load_split_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/sound_load_split_test ..

# The same split for a dat1 effect (engine/dat1/task_dat1_sound_load.c):
# read on the asset queue, rendered on the compute queue in bounded steps,
# against the real cache254.lostcity.
.PHONY: test-dat1-sound-load
test-dat1-sound-load: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -DTASK_PROFILING=1 -o $(OBJ_DIR)/dat1_sound_load_split_test \
		engine/dat1/test/dat1_sound_load_split_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/dat1_sound_load_split_test ..

# A song of 2004 (engine/dat1/task_dat1_music_load.c): from the cache, by its name from the
# server's web port, or in the jingle's packet; its SoundFont, fetched once. The server is a
# thread of the test. POSIX sockets + pthreads.
.PHONY: test-dat1-music-load
test-dat1-music-load: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/dat1_music_load_test \
		engine/dat1/test/dat1_music_load_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/dat1_music_load_test ..

# When a song of the 2004 clients begins and ends (game/rs_old_music.c).
.PHONY: test-old-music
test-old-music: $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_old_music_test \
		game/test/rs_old_music_test.c game/rs_old_music.c -lm
	./$(OBJ_DIR)/rs_old_music_test

# The music install (app/app_tick.c, Task_MusicInstallContinuation): a
# continuation that awaits the song; a newer song cancels the older task and loads after the
# older loader ends; a failed song is told to the player.
.PHONY: test-music-install
test-music-install: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/music_install_test \
		app/test/music_install_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/music_install_test

test-tasks-scripts: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/app_tasks_scripts_test \
		app/test/app_tasks_scripts_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/app_tasks_scripts_test

# The height an actor's overheads hang from is this frame's pose, drawn or not.
.PHONY: test-entity-height
test-entity-height: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/app_entity_height_test \
		app/test/app_entity_height_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/app_entity_height_test

# The mouseover ENTRY's four halves all come from one row (`_7100` / the FIND
# ops, `_7101`, `_7110`, `_7109`). The subject half used to come from the pick
# set instead, which is a different entry.
test-mouseover-entry: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/world -I$(SRC_DIR)/world/test -o $(OBJ_DIR)/app_mouseover_entry_test \
		app/test/app_mouseover_entry_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/app_mouseover_entry_test

test-minimenu-world: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/world -I$(SRC_DIR)/world/test -o $(OBJ_DIR)/rs_minimenu_world_test \
		game/test/rs_minimenu_world_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/rs_minimenu_world_test

# The one copy of PLAYER_INFO / NPC_INFO's rules both clients call
# (game/rs_entity_apply.h) against a recording host. Asserts on.
.PHONY: test-entity-apply
test-entity-apply: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/rs_entity_apply_test \
		game/test/rs_entity_apply_test.c game/rs_entity_apply.c \
		$(filter-out $(MAIN_OBJS) $(OBJ_DIR)/rs_entity_apply.o,$(OBJS)) $(LDFLAGS)
	./$(OBJ_DIR)/rs_entity_apply_test

# NPC_INFO / PLAYER_INFO count-shrinkage despawn (plane-change orphans).
test-entity-info-shrink: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/world -I$(SRC_DIR)/world/test -o $(OBJ_DIR)/task_exec_entity_info_test \
		game/test/task_exec_entity_info_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/task_exec_entity_info_test

# NpcType.minimap (config opcode 93) gating the yellow npc dot.
test-minimap-dots: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/world -I$(SRC_DIR)/world/test -o $(OBJ_DIR)/minimap_dots_test \
		game/test/minimap_dots_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/minimap_dots_test

# A player's overheads against deob Statics.method6709's player branch: what a
# hidden player keeps, the names "show names" draws and where.
test-player-overheads: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/world -I$(SRC_DIR)/world/test -o $(OBJ_DIR)/player_overheads_test \
		app/test/player_overheads_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/player_overheads_test

# RS_CS2_PumpTransmits' early-return guard, one dirty flag at a time. The guard
# was a hand-written condition list that had drifted from the clear-down in the
# same function: `stat_transmit_dirty` was cleared but was never a guard key, so
# a tick carrying only UPDATE_STAT â an xp gain â early-returned AND kept the
# flag, and the XP-drop panel (interface 122) drew nothing. That was mis-blamed
# on the CS2 VM for two lanes. Each case sets exactly ONE flag, because with any
# second flag set the guard opens and the bug is invisible. Needs no cache and
# no server.
test-cs2-transmit-pump: $(OBJ_DIR) $(OBJS) $(ASAN_DYLD_SHIM)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_cs2_transmit_pump_test \
		game/test/rs_cs2_transmit_pump_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	$(UITREE_TEST_ENV) ./$(OBJ_DIR)/rs_cs2_transmit_pump_test

# Runtime interface-slot API contract test (IF_OPENMAIN/IF_OPENSIDE/IF_SETTAB
# surface) against the real dat1 cache + rs245_2lc RevConfig build.
test-ui-slots: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/rs_ui_slots_test \
		game/test/rs_ui_slots_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/rs_ui_slots_test $(DAT1_CACHE)

# quest-driver events-core gate (docs/archive/2026-09/QUEST_DRIVER_PLAN.md 5.1): the drive
# event ring's stamp order, a stale-cursor wraparound refusal, and the
# chat_opened/slot_mounted stamps against a real dat1 cache.
test-drive-event-ring: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/app_drive_event_ring_test \
		app/test/app_drive_event_ring_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/app_drive_event_ring_test $(DAT1_CACHE)

# Projectiles and map graphics exist at their packet and only their bodies
# wait (app/app_tasks_effects.c): rows at once, a CHANGE finds a projectile
# still loading, a second ADD for a slot is dropped, a failed or cancelled
# graphic takes its row, a deck's graphic is the deck's, a projectile held
# through a rebuild lands in its scene, and the effect log's rows.
.PHONY: test-effects
test-effects: $(OBJ_DIR) $(OBJS)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/app_tasks_effects_test \
		app/test/app_tasks_effects_test.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/app_tasks_effects_test

# End-to-end dat1 RevConfig build against a dat1 cache (default
# ../cache254.lostcity, the name this tree actually ships -- test-ui-slots
# and test-drive-event-ring were red by default under the old ../cache254
# spelling, which does not exist here).
# Links the app objects (minus main) since the build task reaches CS2/game code.
DAT1_CACHE ?= ../cache254.lostcity
test-uitree-builder-dat1: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/uitree_builder_dat1_test \
		engine/uitree_builder/test/uitree_builder_test_dat1.c \
		$(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/uitree_builder_dat1_test $(DAT1_CACHE)

test-revconfig: $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/revconfig -I$(SRC_DIR)/revconfig/test -o $(OBJ_DIR)/revconfig_test $(TORIMEM_SRCS) \
		revconfig/revconfig.c revconfig/revconfig_load.c revconfig/revconfig_refs.c \
		revconfig/revconfig_profile.c ui/torirs_chrome_inkwell.c $(INI_SRC) \
		revconfig/test/revconfig_test_main.c revconfig/test/revconfig_test_buffer.c \
		revconfig/test/revconfig_test_items.c revconfig/test/revconfig_test_load.c \
		revconfig/test/revconfig_test_parse.c revconfig/test/revconfig_test_refs.c \
		revconfig/test/revconfig_test_profile.c revconfig/test/revconfig_test_roles.c \
		revconfig/test/revconfig_test_tabs.c
	./$(OBJ_DIR)/revconfig_test

# Standalone TCP mock server for the OSRS rev-230 protocol: login handshake,
# on-login burst, and a 600 ms game tick driving movement, npcs, inventory and
# equipment. Run: src/build/torirsserver [port]. See docs/archive/2026-07/osrs230_mockserver.md.
#
# Everything but main(). Split out so the same server can be linked into a host
# that has its own entry point â the in-process build (test-torirsserver-embed) is
# the first, and src/platform/net_transport_embed.c is the second.
# jbase37 and chat_huffman are here rather than in TORIRSSERVER_CORE_SRCS because the
# embed test already links both as objects out of NET_CORE_OBJS, and the client
# under EMBED_SERVER=1 already has both in SRCS â listing them in both places is
# a duplicate symbol. The appearance encoder needs jbase37: a player's name goes
# on the wire base-37 packed. MESSAGE_PRIVATE needs the chat Huffman in *both*
# directions: the client's outbound builder packs it, so the server unpacks to
# read the message and packs again to relay it (docs/archive/2026-08/FRIENDS_PRIVATE_CHAT.md
# Â§3.4 â a plaintext override on the inbound side was rejected because it would
# make the two halves of net_out.c/torirsserver disagree).
# `torirs_server_host.c` sits here rather than in TORIRSSERVER_CORE_SRCS because
# it is the *socket* host -- the core loop, accept(), a listening descriptor. The
# core list is also what EMBED_SERVER=1 links into the client, which has no
# listener and drives ToriRSServer_EmbedPump itself. TORIRSSERVER_LOOP_SRCS is
# the loop's machinery: coroutines, the blocking-call pool and the poller (one
# file per platform, each empty elsewhere).
TORIRSSERVER_LOOP_SRCS = torirsserver/torirs_server_core.c torirsserver/torirs_server_pool.c \
	torirsserver/torirs_server_poll_kqueue.c torirsserver/torirs_server_poll_epoll.c \
	torirsserver/torirs_server_poll_wsapoll.c
TORIRSSERVER_SRCS = torirsserver/torirs_server_main.c torirsserver/torirs_server_host.c \
	$(TORIRSSERVER_LOOP_SRCS) \
	$(TORIRSSERVER_ACCOUNT_SRCS) \
	net/jbase37.c net/wordpack.c net/chat_huffman.c $(TORIRSSERVER_CORE_SRCS) $(SCRIPTRUN_SRCS)
# The world's side of the other servers, standalone only -- the core list is
# also the embedded client's and the browser build's, which keep no accounts
# and send no records: the hiscores spool and its non-blocking sender, the
# record line, the account server it hosts or asks, the clients `--account`
# asks the hiscores and the website with, and the signature they all carry.
# No sqlite: the hiscores and the website alone open databases.
TORIRSSERVER_ACCOUNT_SRCS = torirsserver/torirs_server_hiscoreslink.c \
	$(HISCORES_CLIENT_SRCS) websiteserver/website_client.c \
	platform/platform_x_http.c platform/sockstream.c platform/platform_mdns.c \
	$(ACCOUNT_SERVER_CORE_SRCS) $(SERVICE_SRCS)
# --scriptrun (torirsserver/torirs_server_scriptrun.c): the in-process script
# runner, standalone server only -- never TORIRSSERVER_CORE_SRCS, which the
# embedded client also compiles and which would then carry a second copy of the
# client files below and of scriptrun_stubs.c's link stand-ins. Its bots perceive
# through the CLIENT's own parser, entity decoders and world model, listed here.
SCRIPTRUN_SRCS = torirsserver/torirs_server_scriptrun.c scriptrun/scriptrun_core.c \
	game/rs_event_ring.c render/cam_script.c \
	scriptrun/scriptrun_stubs.c ui/uitree_if_events.c \
	net/rev/revpacket.c net/proto/proto_adapt.c $(REV_EXEC_SRCS) net/rev/gameproto_rev_params.c \
	net/login/login_osrs.c net/login/login_osrs_messages.c net/login/login_os1.c net/login/login_os1_messages.c \
	net/login/login_lc.c net/login/login_lc_messages.c net/system_random.c net/pow_sha256.c net/sha256.c \
	net/rev/packets/pkt_player_appearance.c \
	world/world.c world/world_cycle.c world/wev_deck.c world/entity_pool.c world/world_entity.c \
	world/entity_pathing.c world/entity_registry.c game/rs_entity_sync.c game/rs_entity_apply.c \
	game/entity_info_scratch.c game/rs_scene_frame.c \
	scriptrun/scriptrun_collision.c engine/torirs_types.c engine/torirs_map_from_rscache.c \
	engine/torirs_location_from_rscache.c \
	scriptrun/scriptrun_tasks.c game/rs_loc_tasks.c game/rs_pending.c engine/asset_requests.c \
	$(SCRIPTRUN_SHADOW_SRCS)
# The packet model (game/rs_server_state.c) and the records it writes, the real
# client's own modules, as a headless client holds them (scriptrun/scriptrun_model.c):
# the bot's own set, and its shadow's (scriptrun/scriptrun_shadow.h,
# TORIRS_SCRIPTRUN_SHADOW), a second set fed the bare packets to compare against.
SCRIPTRUN_SHADOW_SRCS = scriptrun/scriptrun_model.c scriptrun/scriptrun_shadow.c game/rs_server_state.c \
	scriptrun/scriptrun_zone.c game/rs_effect_log.c \
	varp/varp_manager.c game/rs_player_stats.c inv/inv_manager.c ui/uitree_if_store.c \
	ui/uitree_if_models.c ui/uitree_kept_mounts.c game/rs_chat.c game/rs_chat_text.c game/rs_social.c game/rs_session_info.c net/session_end.c \
	game/rs_server_tick.c game/rs_player_ops.c game/rs_hint_arrow.c \
	game/rs_npc_update_origin.c game/rs_interaction_mode.c world/worldview.c
# Dedicated read-only, multi-client JS5 cache service.
#
# It is separate from ToriRSServer because a client uses ONE port for JS5 and the
# game, choosing with its first byte â so the two cannot both own 43594 in a
# finished deployment, and the branch belongs in ToriRSServer_Session's handshake.
# This binary exists because it is the half that can be verified today against
# a real OldSchool client and against Jagex's own service:
#
#   src/build/js5_server --cache cache.osrs239 --revision 239
#   tools/js5_probe.py --host 127.0.0.1 --rev 239 --archive 255 --group 255
#
# See docs/archive/2026-08/RSPROT_OSRS239_PORT.md.
# The two ws_ units are what lets a browser reach this server at all: an
# emscripten client's connect() is a WebSocket, so the reactor sniffs the first
# byte and speaks either raw JS5 or RFC 6455 on the same port.
JS5_SERVER_SRCS = js5/server/js5_server_main.c js5/server/js5_server.c \
	js5/server/js5_server_conn.c \
	js5/server/js5_server_session.c js5/server/js5_server_cache.c \
	platform/net_transport_ws_frame.c platform/net_transport_ws_handshake.c

# THE TARGET IS THE BINARY (2026-11-10). `js5-server` was the rule itself: a
# name with no file behind it, so it compiled and linked on every build that
# asked for it -- 8 s of every `launch run` on win64 with nothing changed. The
# name now stands for the file the linker writes, which is rebuilt when a
# source, an object it links or one of the headers those sources can reach is
# newer. The header list is every directory `gcc -MM` names for these
# sources (js5/server, platform, mem, the cache library's own), whole: wider
# than what one edit touches, and not able to miss one.
JS5_SERVER_BIN  := $(OBJ_DIR)/js5_server$(PLATFORM_EXE_SUFFIX)
JS5_SERVER_HDRS := $(wildcard js5/*.h js5/server/*.h platform/*.h mem/*.h \
		$(RSCACHE_DIR)/src/*.h $(RSCACHE_DIR)/include/*.h)
.PHONY: js5-server
js5-server: $(JS5_SERVER_BIN)
$(JS5_SERVER_BIN): $(TORIMEM_SRCS) $(JS5_SERVER_SRCS) $(JS5_SERVER_HDRS) \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o | $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/js5_server $(TORIMEM_SRCS) $(JS5_SERVER_SRCS) \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm $(JS5_SOCKET_LIBS) $(TORIRSSERVER_STATIC_LDFLAGS)
	@echo "built $(JS5_SERVER_BIN)"

mock-js5: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/mock_js5 $(TORIMEM_SRCS) $(JS5_SERVER_SRCS) \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm $(JS5_SOCKET_LIBS)
	@echo "built $(OBJ_DIR)/mock_js5 (compatibility name)"

# $(TORIRSSERVER_SRCS) is listed as a prerequisite, not just on the command
# line. Without it this target depends only on the third-party .o files, which
# almost never change -- so editing the server's own C left `make torirsserver`
# reporting "up to date" and the old binary in place. That is worse than a slow
# build: a selftest row added to torirs_server_world_selftest.c was silently
# absent from the binary that ran, and an absent row cannot fail, so it reads
# exactly like a passing one. Found after a mutation refused to bite twice.
# --scriptrun (torirs_server_scriptrun.c) hosts the quest driver's Lua parts
# inside the server, so the server links the same Lua 5.5 object the client's
# plugin host does (lua_unity.o) and compiles with its include path.
#
# THE TARGET IS THE BINARY. This rule was named `torirsserver`, which is also
# the name of the src/torirsserver DIRECTORY: make compared the sources against
# the directory's mtime (when a file was last added to it), so an edit could
# leave `make torirsserver` "up to date" -- the reason `-B` became the habit.
# And `ToriRSServer`, the name run-runelite.sh and profile-mac.sh build, was a
# .PHONY with no rule at all: "Nothing to be done", every time. The RuneLite
# world ran a server from 2026-10-08 against content that had moved on; an
# absorbed Maiden crab called `npc_die` (2026-10-09), the old binary aborted
# the script on the unknown opcode right after stopping the crab's timer, and
# the crab stood at her edge until it was killed (owner 2026-10-10, "the
# nylocas get stuck at the edge of maiden"). Both names now build this file,
# and the headers count. This list is the coarse rule; each object's own .d
# file (included at the end of this makefile) names every header it read.
TORIRSSERVER_HDRS := $(wildcard torirsserver/*.h scriptrun/*.h serverscript/*.h content/*.h \
		net/*.h net/login/*.h net/proto/*.h net/rev/*.h torirsserver/wire/*/*.h net/rev/packets/*.h \
		world/*.h engine/*.h engine/world_builder/*.h features/*.h game/rs_entity_sync.h \
		platform/net_transport_ws*.h js5/server/*.h plugin/torirs_plugin_drive_parts.h \
		plugin/torirs_drive_plan_lua.h accountserver/*.h hiscoresserver/*.h service/*.h \
		websiteserver/website_client.h websiteserver/website_users.h torirspack/torirspack_format.h)
# THE TARGET IS THE FILE THE LINKER WRITES, AND EACH SOURCE IS ITS OWN OBJECT
# (2026-11-10). Until then this was one command, `$(CC) $(CFLAGS) -o
# $(OBJ_DIR)/torirsserver <160 sources>`, under a target of that name. Two
# things were wrong with it, both invisible on macOS:
#
#   - On Windows the linker writes torirsserver.exe. The file make was told
#     to produce never existed, so the rule ran on EVERY build that asked for
#     the server -- every `launch run` -- whether or not anything had changed.
#   - One command compiles its sources one after another, whatever -j says,
#     and then links.
#
# Measured on win64, 32 threads, nothing else running:
#
#   one command, LTRANS serial (what `-flto=auto` was here)   122 s
#   one command, LTRANS parallel                               74 s
#   160 objects at -j32, then the link                         10 s + 33 s
#
# and with nothing changed the first two were paid again each time, where the
# third is no work at all. The link keeps an LTO cache of its own beside the
# client's, so an edit to one source is that source's compile and the
# partitions it reaches.
#
# The headers stay a prerequisite of every object, as they were of the one
# command: a header edit recompiles all of them (ten seconds now), which is
# coarser than a .d file and cannot go stale the way the notes above describe.
TORIRSSERVER_BIN     := $(OBJ_DIR)/torirsserver$(PLATFORM_EXE_SUFFIX)
TORIRSSERVER_OBJ_DIR := $(OBJ_DIR)/torirsserver_objs
TORIRSSERVER_OBJS    := $(addprefix $(TORIRSSERVER_OBJ_DIR)/,$(notdir $(TORIRSSERVER_SRCS:.c=.o)))
ifneq ($(words $(TORIRSSERVER_OBJS)),$(words $(sort $(TORIRSSERVER_OBJS))))
$(error two torirsserver sources share a file name, so their objects would be one file: name the objects by path)
endif
# The server core's objects, for the tests that link the core without the
# server's main, host and loop (test-torirsserver-revconfig, test-live-reload):
# they used to compile TORIRSSERVER_CORE_SRCS from source in their own one
# command, one file after another and the 65,000-line selftest at -O3 inside
# LTO, which made each of them ten minutes of a Windows table run. These are
# the objects the server's own build already made (proto_info.c is the net
# core's, as there).
TORIRSSERVER_CORE_TEST_OBJS = $(addprefix $(TORIRSSERVER_OBJ_DIR)/,$(notdir \
	$(patsubst %.c,%.o,$(filter-out net/proto/proto_info.c,$(TORIRSSERVER_CORE_SRCS)))))
# ... and those objects with the net core, LTO-linked ONCE into one
# relocatable object (maped_prelink, as the panel tests' client): each of the
# two tests was a whole-program LTO link of the server, most of its time in a
# Windows table run (test-torirsserver-revconfig: 418 s alone, of which the
# test itself ran 89 s). A test links it with its own sources compiled
# without LTO.
SERVER_TEST_CORE = $(OBJ_DIR)/server_test_core.o
SERVER_TEST_CORE_OBJS = $(TORIRSSERVER_CORE_TEST_OBJS) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o
SERVER_TEST_CORE_LINK = torirsserver/test/server_test_core_stubs.c $(SERVER_TEST_CORE) -fno-lto
$(SERVER_TEST_CORE): $(SERVER_TEST_CORE_OBJS)
	$(call maped_prelink,$(SERVER_TEST_CORE_OBJS),$(OBJ_DIR)/tmp/server_test_core_lt,$@)
TORIRSSERVER_LINK_OBJS := $(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(OBJ_DIR)/lua_unity.o \
		$(OBJ_DIR)/rsprot_unity.o $(OBJ_DIR)/rsprot_packets_unity.o $(OBJ_DIR)/pkt_exec.o
TORIRSSERVER_LTO_CACHE_DIR = $(OBJ_DIR)/lto_cache_torirsserver
TORIRSSERVER_LTO_CACHE     = $(subst $(LTO_CACHE_DIR),$(TORIRSSERVER_LTO_CACHE_DIR),$(LTO_CACHE_LDFLAGS))
# The same response file the client's link uses, for the same reason
# (LINK_OBJS_ARG): 160 object paths on one cmd.exe line.
ifeq ($(firstword $(sort 4.0 $(MAKE_VERSION))),4.0)
TORIRSSERVER_OBJS_ARG = @$(TORIRSSERVER_OBJ_DIR)/link_objs.rsp
else
TORIRSSERVER_OBJS_ARG = $(TORIRSSERVER_OBJS)
endif
.PHONY: torirsserver ToriRSServer
torirsserver ToriRSServer: $(TORIRSSERVER_BIN)
# Where a build with the same variables puts its binaries, for a script that
# has to pick up what make built (tools/deploy/build_package.py). The
# suffixes follow the environment (ASAN, PROFILE, ...), so it is asked, not
# guessed.
.PHONY: print-obj-dir
print-obj-dir:
	@echo "OBJ_DIR=$(OBJ_DIR)"
$(TORIRSSERVER_OBJ_DIR): | $(OBJ_DIR)
	@mkdir -p $@

# THE SELFTEST IS NOT OPTIMISED WITH THE PROGRAM. torirs_server_world_selftest.c
# is 65,000 lines of rows that run once under --selftest, and at -O3 it is 45 s
# of codegen on its own; every other server source is under 5 s. Inside LTO
# that one file WAS the link: 36 s with everything else cached, and paid again
# after any edit to a file it calls into, torirs_server_world.c above all.
# Compiled as an ordinary object at -Og it costs 9 s once, beside the other
# compiles, and the link never sees it again:
#
#   torirsserver link, win64       nothing cached   after an edit to world.c
#   selftest inside LTO at -O3     36 s             37 s
#   selftest outside, at -Og       5.7 s            4.8 s
#
# (Its own compile: 45 s at -O3, 20 s at -O1, 9 s at -Og, 5 s at -O0.) The
# flags come last so they win over CFLAGS' -O3 and -flto.
SELFTEST_CFLAGS := -fno-lto -Og

# One rule a source: its object is named by the source's file name.
define TORIRSSERVER_OBJ_RULE
$(TORIRSSERVER_OBJ_DIR)/$(notdir $(1:.c=.o)): $(1) $$(TORIRSSERVER_HDRS) | $$(TORIRSSERVER_OBJ_DIR)
	$$(CC) $$(CFLAGS) -I$$(LUA_DIR) $$(RSPROT_INCLUDES) $$(if $$(filter %_selftest.c,$(1)),$$(SELFTEST_CFLAGS)) -c $(1) -o $$@
endef
$(foreach src,$(TORIRSSERVER_SRCS),$(eval $(call TORIRSSERVER_OBJ_RULE,$(src))))

# A flag change rebuilds these as it rebuilds the client's objects (objverify
# reads the objdir's own level only, so the stamps are what these have).
ifneq ($(WINDOWS_FLAGS_STAMP),)
$(TORIRSSERVER_OBJS): $(WINDOWS_FLAGS_STAMP)
endif
ifneq ($(LTO_MODE_STAMP),)
$(TORIRSSERVER_OBJS): $(LTO_MODE_STAMP)
endif

# The server compiles the shared World (world/world.c, world_cycle.c) and a
# few client units whose scene-side functions it never calls; they name the
# painter, heightmap, minimap, scene element, world builder and UI tree host,
# none of which is linked here. -flto drops them at OPT=1; without LTO only
# the dead-code strip does, as it does for the client and the world tests,
# so an asserts-live (OPT=0) server links on macOS too.
# One file on Windows, as the client is (platform.mk's -static note): the
# repository MinGW is threads=posix, so without -static the server imports
# libwinpthread-1.dll and, run from anywhere but a shell with the toolchain's
# bin/ on PATH, dies before main with STATUS_DLL_NOT_FOUND (0xC0000135, exit
# 3221225781) -- what a run on Windows 11 found. The same holds for every
# program an editor session starts: sscompile, torirspack (`torirspack serve`,
# the session's build service: dynamically linked, a Submit's build ended
# 0xC0000135 before it answered) and js5_server.
TORIRSSERVER_STATIC_LDFLAGS := $(if $(filter win32 win64,$(PLATFORM)),-static -static-libgcc)
$(TORIRSSERVER_BIN): $(TORIRSSERVER_OBJS) $(TORIRSSERVER_LINK_OBJS) | $(OBJ_DIR)
	@mkdir -p $(TORIRSSERVER_OBJ_DIR) $(if $(TORIRSSERVER_LTO_CACHE),$(TORIRSSERVER_LTO_CACHE_DIR))
	$(file >$(TORIRSSERVER_OBJ_DIR)/link_objs.rsp,$(TORIRSSERVER_OBJS))
	$(LTO_CACHE_LINK) $(CC) $(CFLAGS) -I$(LUA_DIR) $(RSPROT_INCLUDES) -o $(OBJ_DIR)/torirsserver $(call link_rsp,$(TORIRSSERVER_OBJS_ARG)) \
		$(TORIRSSERVER_LINK_OBJS) \
		-lm $(JS5_SOCKET_LIBS) $(TORIRSSERVER_STATIC_LDFLAGS) $(PLATFORM_STRIP_LDFLAGS) $(TORIRSSERVER_LTO_CACHE)
	@echo "built $(TORIRSSERVER_BIN)"

# The headless client's core fed the server's own osrs242 wire bytes (encoded
# by the RSProt codecs the 242 writer uses): IF_MOVESUB moves a mount, the
# models set on MODEL components are kept until the slot changes group, and
# the per-player entity setters reach its World through the packet model.
# Links the server's objects but its main. Asserts on in the test itself.
.PHONY: test-scriptrun-core
test-scriptrun-core: $(TORIRSSERVER_OBJS) $(TORIRSSERVER_LINK_OBJS) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(LUA_DIR) $(RSPROT_INCLUDES) \
		-o $(OBJ_DIR)/scriptrun_core_test scriptrun/test/scriptrun_core_test.c \
		$(filter-out %/torirs_server_main.o,$(TORIRSSERVER_OBJS)) $(TORIRSSERVER_LINK_OBJS) \
		-lm $(JS5_SOCKET_LIBS) $(PLATFORM_STRIP_LDFLAGS)
	./$(OBJ_DIR)/scriptrun_core_test

# The map spawns gate: the server's spawn tables from the `.spawn` text (the
# boot's content load, TORIRSSERVER_CONTENT / TORIRSSERVER_PACK_DIR) against
# the same tables from a server cache's mapspawns index
# (ToriRSServer_ContentLoadSpawnsFromCache): every row in roster order.
#   make -C src PLATFORM_OBJ_BASE=<objdir> test-torirsserver-mapspawns \
#        MAPSPAWNS_CACHE=<torirspack build's --server-out> [MAPSPAWNS_DUMP=<file>]
# Default: the server cache `make -C src torirsserver-servcache` writes.
MAPSPAWNS_CACHE ?= $(SERVCACHE_OUT)/server
.PHONY: test-torirsserver-mapspawns
test-torirsserver-mapspawns: $(TORIRSSERVER_OBJS) $(TORIRSSERVER_LINK_OBJS) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(LUA_DIR) $(RSPROT_INCLUDES) \
		-o $(OBJ_DIR)/mapspawns_test torirsserver/test/mapspawns_test.c \
		$(filter-out %/torirs_server_main.o,$(TORIRSSERVER_OBJS)) $(TORIRSSERVER_LINK_OBJS) \
		-lm $(JS5_SOCKET_LIBS) $(PLATFORM_STRIP_LDFLAGS)
	@test -d "$(MAPSPAWNS_CACHE)" || { echo "test-torirsserver-mapspawns: no server cache at" \
		"'$(MAPSPAWNS_CACHE)' -- run \`make -C src torirsserver-servcache\` first, or set MAPSPAWNS_CACHE" >&2; exit 2; }
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/mapspawns_test $(MAPSPAWNS_CACHE) $(MAPSPAWNS_DUMP)

# ---- ToriRSMapEd -----------------------------------------------------------
#
# The map editor's server: the EditorHost operations (square list/load/save,
# spawn save, bake, the content-tree lock) served as length-prefixed frames.
# The client's editor session is its client, through editor_host_remote.c,
# and the manifest picks the deployment: `[editor:boot] server=embed` hosts
# it inside the client's process, `server=tcp` dials this daemon.
#
# Unlike the game server there is no EMBED flag: the embedded ToriRSMapEd is
# in every client build, because it is a file server measured in kilobytes
# with no content-tree build dependency â the cost that made EMBED_SERVER
# opt-in does not exist here.
#
#   src/build/torirsmaped [port] [--content-dir <dir>] [--repo-root <dir>]
#
# The two ws_ units are what lets a BROWSER reach this daemon at all: an
# emscripten client's connect() is a WebSocket, so the reactor sniffs the
# first byte and speaks either raw frames or RFC 6455 on the same port.
TORIRSMAPED_SRCS = torirsmaped/torirs_maped_main.c torirsmaped/torirs_maped.c \
	torirsmaped/torirs_maped_buf.c torirsmaped/torirs_maped_cmdwire.c \
	platform/net_transport_ws_frame.c platform/net_transport_ws_handshake.c \
	editor/editor_host_local.c editor/editor_records.c \
	editor/editor_doc.c editor/editor_cmd.c editor/editor_jm2.c editor/editor_spawn.c \
	$(MAPED_SERVER_SRCS)

# Winsock is ws2_32, not the CRT, on Windows (as IO_SERVER_SOCKET_LIBS).
ifeq ($(OS),Windows_NT)
TORIRSMAPED_SOCKET_LIBS := -lws2_32
else
TORIRSMAPED_SOCKET_LIBS :=
endif

# Every editor test binary's link ends with this (src/maped/*.mk). On Windows:
# winsock, which the editor server's live link and listener use, and the
# stack the suites run with elsewhere ('ulimit -s unlimited'; Windows gives
# a process 1 MB and test-editor-panels-accounts overflowed it, 0xC00000FD).
# A 64-bit reservation costs address space only until it is touched.
# Elsewhere: dead-code stripping, so an OPT=0 link (no LTO to drop them) does not
# need the definitions of what only unreached code names (check-test-builds).
ifeq ($(OS),Windows_NT)
MAPED_TEST_LDFLAGS := -lws2_32 -Wl,--stack,268435456
else
MAPED_TEST_LDFLAGS := $(PLATFORM_STRIP_LDFLAGS)
endif

# The cache profile the editor's C tests open their fixture trees with
# (RSCache_ProfileByName(MAPED_TEST_REV)): the tree's own revision, so a
# revision bump is OSRS_REV and not a string in every test source.
MAPED_TEST_REV_CFLAGS := -DMAPED_TEST_REV='"$(OSRS_REV)"'

# Phony: `torirsmaped` is also the sources' directory, and with only the
# objdir as a prerequisite make took that directory for the target and never
# relinked, so test-torirsmaped-daemon ran whatever server was built last.
.PHONY: torirsmaped torirsmapedctl
# Linked in a directory of its own and renamed into place: two test makes at
# once (test-torirsmaped-daemon and test-editor-views, both asking for this)
# each relink it, and one must never exec the file while the other writes it.
# (The directory, not a temp name beside it: -MMD names its .d after -o, and a
# stray torirsmaped.tmp<pid>.d would be read back by every make.)
# One file on Windows (TORIRSSERVER_STATIC_LDFLAGS, below's reason): the editor
# starts it as its child, from Explorer or the launcher too, with no MinGW on
# PATH -- dynamically linked it died 0xC0000135 before main (2026-12-13).
torirsmaped: $(OBJ_DIR)
	mkdir -p $(OBJ_DIR)/tmp/torirsmaped_link.$$$$ && $(CC) $(CFLAGS) -o $(OBJ_DIR)/tmp/torirsmaped_link.$$$$/torirsmaped$(PLATFORM_EXE_SUFFIX) \
		$(TORIMEM_SRCS) $(TORIRSMAPED_SRCS) -lm $(TORIRSMAPED_SOCKET_LIBS) $(TORIRSSERVER_STATIC_LDFLAGS) \
		&& mv -f $(OBJ_DIR)/tmp/torirsmaped_link.$$$$/torirsmaped$(PLATFORM_EXE_SUFFIX) $(OBJ_DIR)/torirsmaped$(PLATFORM_EXE_SUFFIX) \
		&& rm -rf $(OBJ_DIR)/tmp/torirsmaped_link.$$$$
	@echo "built $(OBJ_DIR)/torirsmaped"

# The controller client: a ToriRSMapEd connection in its own process with no
# world, no renderer and no cache â the design's "controllers have no world at
# all" made literal. It drives and follows a session through exactly the API
# the game client's editor uses (editor_host_remote.c), so what it can do a
# panel can do.
#
#   src/build/torirsmapedctl --client <id> watch
#
# The `--client <id>` is the Client the viewer printed at boot; without it this
# connection is its own Client and hears only its own state.
# No server, by construction: TORIRS_MAPED_NO_EMBED compiles the client
# binding's TCP half only, so this binary cannot contain a document, a content
# tree or a bake even by accident.
TORIRSMAPEDCTL_SRCS = torirsmaped/torirs_mapedctl_main.c torirsmaped/torirs_maped_buf.c \
	torirsmaped/torirs_maped_cmdwire.c editor/editor_host_remote.c

torirsmapedctl: $(OBJ_DIR)
	$(CC) $(CFLAGS) -DTORIRS_MAPED_NO_EMBED=1 -o $(OBJ_DIR)/torirsmapedctl $(TORIMEM_SRCS) $(TORIRSMAPEDCTL_SRCS) $(TORIRSMAPED_SOCKET_LIBS)
	@echo "built $(OBJ_DIR)/torirsmapedctl"

# A second binary from the same sources, listening on 43597 rather than 43595.
# It exists so two people (or two agents) can each hold a live session against
# their own server without fighting over the port or over one output file.
# A manifest reaches it with [net:boot] port=43597; everything else is identical.
#
# The name is `dev_torirsserver`, not `ToriRSServer_Dev`, on purpose: the usual way to
# stop a stray server is `pkill -f build/torirsserver`, and that pattern is a prefix
# match â anything named `ToriRSServer*` in the same directory dies with it.
torirsserver-dev: $(OBJ_DIR) $(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(OBJ_DIR)/lua_unity.o \
		$(OBJ_DIR)/rsprot_unity.o $(OBJ_DIR)/rsprot_packets_unity.o $(OBJ_DIR)/pkt_exec.o
	$(CC) $(CFLAGS) -I$(LUA_DIR) $(RSPROT_INCLUDES) -DTORIRSSERVER_DEFAULT_PORT=43597 -DTORIRSSERVER_DEFAULT_DEV=1 -o $(OBJ_DIR)/dev_torirsserver $(TORIRSSERVER_SRCS) \
		$(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(OBJ_DIR)/lua_unity.o \
		$(OBJ_DIR)/rsprot_unity.o $(OBJ_DIR)/rsprot_packets_unity.o $(OBJ_DIR)/pkt_exec.o $(PLATFORM_STRIP_LDFLAGS) -lm $(JS5_SOCKET_LIBS)
	@echo "built $(OBJ_DIR)/dev_torirsserver"

# MallocScribble is not a debugging flourish here, it is what makes this
# suite a gate at all.
#
# Measured 2026-08-06: six identical runs produce exactly TWO distinct failure
# sets, three each, differing in a pair of npc-pathing checks. Under
# MallocScribble/MallocPreScribble the result is the same every run. That
# signature â varies with heap contents, stabilises when the heap is poisoned â
# is a read of dead memory, and it is somewhere under the interaction re-flood
# path (`collision_flood` initialises its own dir/dist maps, so it is not those).
#
# **The site was found on 2026-08-08, and it was a use-after-free in the
# selftest's own fixture, not an uninitialised read in the engine.** The
# re-flood stanza took `ToriRSServer_SceneFindLoc` for the castle door, then called
# `selftest_park_player`, then dereferenced the loc. A park ends in
# `maybe_rebuild` -> `ToriRSServer_SceneBuild` -> `ToriRSServer_SceneFree`, which
# `free()`s `g_locs` â so both the slot index and the pointer died at the park,
# and the interaction was latched on whatever the freed page happened to hold.
# Under scribble that reads 0x55555555 every time, which is why poisoning made
# it deterministic. When the garbage happened to spell a routable loc the checks
# PASSED for the wrong reason, routing 74 steps to a loc 34 tiles away.
#
# The fixture now resolves the loc after the park (the same rule `p_oploc`
# states for itself in torirs_server_ops_player.c: a rebuild reallocates the array
# underneath anything holding into it). Both checks were mutation-tested
# afterwards â skipping `queue_path_as_waypoints` in the re-flood turns exactly
# those two red â so they measure the engine path they name rather than the heap.
#
# Scribble stays, because it turned a 1-in-8 flake into a reproducible failure
# and that is what made this findable. It deliberately errs the loud way:
# poisoned memory makes an affected check FAIL consistently rather than pass
# consistently, so the bug stays visible and the count stays comparable between
# runs. A suite whose failure count wandered 10..14 could not answer "did I
# break something", which is exactly how four regressions reached a user with
# "baseline, no regression" attached to them.
test-torirsserver-dev: torirsserver-dev
	cd $(REPO_ROOT) && MallocScribble=1 MallocPreScribble=1 \
		./src/$(OBJ_DIR)/dev_torirsserver --selftest

# A third binary on 43599, same deal as torirsserver-dev above â one more parallel
# session that owns its own port and its own output file.
# A manifest reaches it with [net:boot] port=43599.
torirsserver-alt: $(OBJ_DIR) $(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(OBJ_DIR)/lua_unity.o \
		$(OBJ_DIR)/rsprot_unity.o $(OBJ_DIR)/rsprot_packets_unity.o $(OBJ_DIR)/pkt_exec.o
	$(CC) $(CFLAGS) -I$(LUA_DIR) $(RSPROT_INCLUDES) -DTORIRSSERVER_DEFAULT_PORT=43599 -DTORIRSSERVER_DEFAULT_DEV=1 -o $(OBJ_DIR)/alt_torirsserver $(TORIRSSERVER_SRCS) \
		$(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(OBJ_DIR)/lua_unity.o \
		$(OBJ_DIR)/rsprot_unity.o $(OBJ_DIR)/rsprot_packets_unity.o $(OBJ_DIR)/pkt_exec.o $(PLATFORM_STRIP_LDFLAGS) -lm $(JS5_SOCKET_LIBS)
	@echo "built $(OBJ_DIR)/alt_torirsserver"

test-torirsserver-alt: torirsserver-alt
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/alt_torirsserver --selftest

# A fourth binary on 43601, for the bank work. Same sources, same reason as the
# two above: a live session that owns its own port and its own output file.
# A manifest reaches it with [net:boot] port=43601.
# `rsprot_buf.o` is in this list because $(TORIRSSERVER_SRCS) includes
# wire_if_inbound.c, which wraps the rev-239 buffer readers. `ToriRSServer`
# links it and this target did not, so `torirsserver-bank` had been failing to link
# since that file joined the sources â a build break nothing ran often enough to
# notice.
torirsserver-bank: $(OBJ_DIR) $(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(OBJ_DIR)/lua_unity.o \
		$(OBJ_DIR)/rsprot_unity.o $(OBJ_DIR)/rsprot_packets_unity.o $(OBJ_DIR)/pkt_exec.o
	$(CC) $(CFLAGS) -I$(LUA_DIR) $(RSPROT_INCLUDES) -DTORIRSSERVER_DEFAULT_PORT=43601 -DTORIRSSERVER_DEFAULT_DEV=1 -o $(OBJ_DIR)/bank_torirsserver $(TORIRSSERVER_SRCS) \
		$(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(OBJ_DIR)/lua_unity.o \
		$(OBJ_DIR)/rsprot_unity.o $(OBJ_DIR)/rsprot_packets_unity.o $(OBJ_DIR)/pkt_exec.o $(PLATFORM_STRIP_LDFLAGS) -lm $(JS5_SOCKET_LIBS)
	@echo "built $(OBJ_DIR)/bank_torirsserver"

test-torirsserver-bank: torirsserver-bank
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/bank_torirsserver --selftest

# Mock server game logic with no socket: movement, scene rebuild, equipment
# (including the cache's wearpos_2/3 slot claims), inventory drag, npc roaming.
# Runs from the repo root so the default cache path (cache.osrs230) resolves â
# the equipment checks need the cache's wearpos fields to mean anything.
# Compile the mock's own content. The content itself lives in the OSRS-Content
# submodule, so a checkout without `git submodule update --init` has none of it.
# The output lands in ToriRSServer/scripts/build, which that repo's .gitignore
# excludes (`build/`), so a fresh checkout has no script pack until this runs.
# That IS fatal now, in the sense that matters: the engine's fallbacks are gated
# on a pack being loaded (enum ToriRSServerFallback), so a server without one prints
# a banner and then does almost nothing, rather than answering every trigger out
# of C and playing a second, silently different game.
# Ids are rev-230 ids from cache.osrs239, NOT LostCity's.
#
# `?=` so a content tree elsewhere (a second clone parked on a porting branch)
# can be selected by
# exporting TORIRSSERVER_CONTENT_DIR once, instead of repeating it on every make
# command line. A command-line assignment still wins over both.
TORIRSSERVER_CONTENT_DIR ?= $(REPO_ROOT)/OSRS-Content/osrs-content
# The world the tree packs (`cachepack pack --revconfig`: the server pack, the
# bake, the editor's live client cache) is named by its pack revconfig, never
# found by its revision's folder: the tree revision's world by default.
TORIRSSERVER_TREE_REVCONFIG ?= $(TORIRSSERVER_CONTENT_DIR)/pack/$(OSRS_REV)/pack_revconfig_$(OSRS_REV).ini
# A world's own content is its pack revconfig (pack/<world>/,
# docs/PACK_REVCONFIG.md): the files its lists (pack/<world>/*.packsources)
# name, wherever they are. Nothing here names one, and nothing here spells
# where a world's script pack goes: its pack revconfig's `[sources] scripts`
# says (WORLD_SCRIPTS_DIR, below).
#
# `pack/` is the one symbol file per namespace (docs/archive/2026-07/CONTENT_PACK_PLAN.md Â§3).
# `names/` is the layer it replaced and may not exist; sscompile skips a missing
# --pack directory with a warning rather than failing, so both layouts build.
# This cross-boundary gate exists because ::crystal_set once failed on both
# sides at once: CS2 prefix-matched it as the local `cry` emote, and content had
# two global debugprocs with the same name. Run it before either half is built so
# neither a server-only script rebuild nor a client-cache bake can ship half a
# fix. The cache-independent command is ::~crystal_set; the server must remove
# that marker before both debugproc and built-in dispatch. Full incident:
# docs/archive/2026-08/CRYSTAL_SET_COMMAND.md.
check-crystal-set-contract:
	@python3 $(REPO_ROOT)/tools/check_crystal_set_contract.py --self-test \
		--content $(TORIRSSERVER_CONTENT_DIR)

check-gauntlet-contract:
	@cd $(REPO_ROOT) && python3 tools/check_gauntlet_contract.py

# Every Agility course against the per-lap experience its own wiki page states.
# The XP lives in triggers rather than a table, so ::agilityrun cannot see it
# and only this can: four courses were paying the wrong amount when it was
# written, and nothing in the tree noticed.
check-agility-xp:
	@cd $(REPO_ROOT) && python3 tools/agility_xp_audit.py --tree $(TORIRSSERVER_CONTENT_DIR)

.PHONY: check-wintertodt-rewards
check-wintertodt-rewards:
	@cd $(REPO_ROOT) && python3 tools/wintertodt_reward_audit.py --tree $(TORIRSSERVER_CONTENT_DIR)

# Audits that are settled, and no longer gate a script build.
#
# These three answered questions that are now closed: the Agility courses were
# reconciled against their wiki lap totals, the Wintertodt reward table against
# its published coefficients, and the ::~crystal_set client/server contract
# after the incident in docs/archive/2026-08/CRYSTAL_SET_COMMAND.md. Each re-derives the same
# verdict from content that no longer moves, so hanging them off
# torirsserver-scripts meant every launch that touched a script re-proved three
# settled facts. They run here, in test-content, and on demand:
#
#     make -C src check-content-audits
#
# The cache half of the crystal-set gate is unchanged: torirsserver-cache
# still depends on check-crystal-set-contract directly, so the
# bake that packs the clientscript half cannot ship half a fix. What is gone is
# only the per-compile repeat on the server half.
.PHONY: check-content-audits
check-content-audits: check-crystal-set-contract check-agility-xp check-wintertodt-rewards

# The one check torirsserver-scripts (and so every launch) runs: every world's
# pack files and lists name files that exist. No file is checked against a
# generator: a generator writes a file once and the file is kept by hand
# (docs/PACK_REVCONFIG.md, "Generators").
.PHONY: check-content-staleness
check-content-staleness: check-pack-revconfigs

# The content contracts: wiki agreement, coverage and authoring-rule sweeps.
# Tests, not staleness, so they no longer gate a script build; they run here
# and in test-content:
#
#     make -C src check-content-contracts
.PHONY: check-content-contracts
check-content-contracts: check-design-colours check-selftest-registration check-stronghold-contract check-dks-contract check-boss-contract check-dbtable-rows check-agility-courses check-pickpocket check-stalls check-thieving-tables check-mining check-smelting check-smithing check-superior-coverage check-godwars-contract check-quest-combat-contract check-npc-script-player-suspend check-chatnpc-without-npc check-quest-journal-banner check-charter-contract check-tob-pillar-contract

check-godwars-contract:
	@cd $(REPO_ROOT) && python3 tools/check_godwars_contract.py

# These targets consume the already-compiled full content pack. Keeping the
# script build separate lets a God Wars evidence run diagnose itself even
# when an unrelated content contract blocks the aggregate torirsserver-scripts gate.
.PHONY: godwars-evidence check-godwars-evidence test-godwars-restart
godwars-evidence: torirsserver check-godwars-contract
	@cd $(REPO_ROOT) && python3 tools/capture_godwars_evidence.py --content $(TORIRSSERVER_CONTENT_DIR) --skip-contracts \
		--server src/$(OBJ_DIR)/torirsserver

check-godwars-evidence: torirsserver check-godwars-contract
	@cd $(REPO_ROOT) && python3 tools/capture_godwars_evidence.py --content $(TORIRSSERVER_CONTENT_DIR) --check --skip-contracts \
		--server src/$(OBJ_DIR)/torirsserver

test-godwars-restart: torirsserver
	@cd $(REPO_ROOT) && python3 tools/test_godwars_restart.py \
		--server src/$(OBJ_DIR)/torirsserver \
		--scripts $(TORIRSSERVER_SCRIPT_OUT)

check-quest-combat-contract:
	@cd $(REPO_ROOT) && python3 tools/check_quest_combat_contract.py

# The two repo-wide sweeps alone, listed: every name-specific [opnpc2]/[apnpc2]
# that reaches ~npc_retaliate must also reach @player_combat_start/_ap
# (QUEST_AUTHORING.md trap 31), and every quest's progress varp (or its
# varbit's carrier) must be transmit=yes scope=perm. Exits non-zero on a miss.
# check-quest-combat-contract runs both too, so check-content-contracts refuses one.
check-quest-contract-sweeps:
	@cd $(REPO_ROOT) && python3 tools/check_quest_combat_contract.py --sweeps

# Every npc-driven script ([ai_queue<n>], [ai_opplayer<n>], [ai_timer], ...)
# that reaches a player suspend -- a dialogue (p_pausebutton), p_delay,
# p_countdialog -- must bind the player first (npc_findhero / p_finduid) or
# queue() the dialogue onto the player. The engine aborts that script at the
# suspend (torirs_server_scripts.c SCRIPT_PTR_BORROWED_PLAYER, seam21; LostCity
# checkedHandler(ProtectedActivePlayer)), so this refuses it before a run.
check-npc-script-player-suspend:
	@cd $(REPO_ROOT) && python3 tools/check_npc_script_player_suspend.py --strict --brief

# Every ~chatnpc/~chatnpc_anim reached from a trigger that binds no npc
# ([oploc*], [opheld*], [queue], [softtimer], ...) with no npc_find*/npc_add*
# before it: those procs read npc_type/npc_name/npc_coord and abort, so the
# page mounts and the conversation dies on its first continue (Mountain
# Daughter's Shining Pool, seam23). Speak through npc_find, the npc-free
# ~chatnpc_specific_anim, or ~mesbox instead. Known open hits are listed in
# the tool's KNOWN_OPEN; a new one fails check-content-contracts.
check-chatnpc-without-npc:
	@cd $(REPO_ROOT) && python3 tools/check_chatnpc_without_npc.py --strict --brief

# Every quest journal (a script body calling ~quest_journal) must carry the red
# "QUEST COMPLETE!" banner in its done branch, as all 57 LostCity quest
# journals do. Without it the journal reads unfinished after a real completion
# and the quest driver's quest.journal row FAILs (Recruitment Drive, seam25).
check-quest-journal-banner:
	@cd $(REPO_ROOT) && python3 tools/check_quest_journal_banner.py --brief

check-charter-contract:
	@cd $(REPO_ROOT) && python3 tools/check_charter_contract.py

# Every selftest stanza must actually run somewhere. Written after a false
# pass: a stanza whose registration edit was lost reported green and then
# survived a mutation that should have failed it, because a stanza that never
# runs cannot fail. Neither the C loop's null-script check nor
# tools/trail_selftest_check.sh can see that -- the first looks for the
# opposite direction, the second reads FAIL lines and an absent stanza emits
# none. So this runs from the outside, over the tree.
check-selftest-registration:
	@cd $(REPO_ROOT) && python3 tools/check_selftest_registration.py

check-stronghold-contract:
	@cd $(REPO_ROOT) && python3 tools/check_stronghold_contract.py

# The Dagannoth Kings are four authored npc params and nothing else, and those
# cannot be asserted from a script: `nc_param` reads the cache's param table
# while an authored `param=` row lands in the server's own def, which only
# `npc_param` sees â and that needs a live npc, which the C-driven selftest has
# no scene to provide. So the config is held to the pinned wiki here instead.
check-dks-contract:
	@cd $(REPO_ROOT) && python3 tools/check_dks_contract.py

# The solo bosses whose whole encounter is a combat contract â attack rate,
# attack style, and a hitpoints cross-check against the cache record. Same
# reason as check-dks-contract: an authored npc param cannot be asserted from a
# script here. The hitpoints check is on the CACHE rather than the config and
# catches a record picked by the wrong name, which is the likeliest mistake in a
# batch and the hardest to see afterwards.
check-superior-coverage:
	@cd $(REPO_ROOT) && python3 tools/check_superior_coverage.py

# The five character-design palettes live in the client and their LENGTHS live
# in content, because the server does not link the renderer and the panel's
# arrows have to know where to wrap. Two copies of one fact; this is the check
# that stops them drifting into an arrow that quietly does nothing.
check-design-colours:
	@cd $(REPO_ROOT) && python3 tools/check_design_colours.py

# The same shape one level down: the design panel's arrows are addressed by
# child id in rs_design_panel.c, and the panel they index is content. A row
# inserted into it slides every id after it, and the only symptom would be the
# client-side step moving the wrong row for one tick.
check-design-panel:
	@cd $(REPO_ROOT) && python3 tools/check_player_design_panel.py \
		--content $(TORIRSSERVER_CONTENT_DIR) --world $(OSRS_REV)

check-smithing:
	@cd $(REPO_ROOT) && python3 tools/check_smithing_contract.py

check-smelting:
	@cd $(REPO_ROOT) && python3 tools/check_smelting_contract.py

check-mining:
	@cd $(REPO_ROOT) && python3 tools/check_mining_contract.py

check-thieving-tables:
	@cd $(REPO_ROOT) && python3 tools/check_thieving_tables.py

check-stalls:
	@cd $(REPO_ROOT) && python3 tools/check_stall_contract.py

check-pickpocket:
	@cd $(REPO_ROOT) && python3 tools/check_pickpocket_contract.py

check-agility-courses:
	@cd $(REPO_ROOT) && python3 tools/check_agility_course_contract.py

check-dbtable-rows:
	@cd $(REPO_ROOT) && python3 tools/check_dbtable_rows.py --content $(TORIRSSERVER_CONTENT_DIR) --check

check-boss-contract:
	@cd $(REPO_ROOT) && python3 tools/check_boss_contract.py

# The Theatre's Nylocas pillars are the one npc in the raid whose hitpoints go UP
# as the party shrinks (Jagex published 130 at five players and 330 solo). That
# inverts the convention every boss here uses, and the failure mode is silent:
# `npc_statheal` cannot raise an npc above its config base, so a support authored
# at the five-man 130 would hand every smaller party a five-man pillar with the
# scaling line still compiling and still running. No script command can read
# another npc type's base, so `~tobrun` cannot assert this and it lives here.
check-tob-pillar-contract:
	@cd $(REPO_ROOT) && python3 tools/check_tob_pillar_contract.py

test-construction-catalog:
	@cd $(REPO_ROOT) && python3 tools/check_construction_catalog.py --self-test \
		--content $(TORIRSSERVER_CONTENT_DIR)

test-poh-menagerie:
	@cd $(REPO_ROOT) && python3 tools/check_poh_menagerie.py

test-poh-league-hall:
	@cd $(REPO_ROOT) && python3 tools/check_poh_league_hall.py

test-poh-house-styles:
	@cd $(REPO_ROOT) && python3 tools/check_poh_house_styles.py

test-torirsserver-poh: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ToriRSServer_PohTest \
		torirsserver/test/torirs_server_poh_test.c torirsserver/torirs_server_poh.c
	./$(OBJ_DIR)/ToriRSServer_PohTest

test-poh-servants:
	@cd $(REPO_ROOT) && python3 tools/check_poh_servants.py

# ---------------------------------------------------------------------------
# The script pack
# ---------------------------------------------------------------------------
#
# The two --pack defaults sscompile applies with no --pack at all are exactly
# the tree's revision folder, $(TORIRSSERVER_CONTENT_DIR)/pack/<meta.ini rev_name>
# (pack/osrs243: there is no pack/ root), and /configs. What it compiles is
# what pack/<rev>/script.packsources names (with dbtable.packsources and
# varp.packsources beside it): nothing is walked. A world's scripts are its own build
# (torirsserver-scripts-<world>, below).
#
# Where a world's script pack is: its pack revconfig's `[sources] scripts`
# (pack/<world>/pack_revconfig_<world>.ini, relative to that folder), read by
# tools/server_scripts_stale.py --print-out; the place is never spelled here.
# WORLD_SCRIPTS_DIR is the make function ($(call WORLD_SCRIPTS_DIR,<world>),
# expanded when a recipe runs); SCRIPTS_PLACE is the command, for a recipe's
# shell loop (`$$($(SCRIPTS_PLACE) $$w)`). A world with no such line stops
# the build, naming the file.
SCRIPTS_PLACE = $(if $(filter Windows_NT,$(OS)),python,python3) \
	$(abspath $(REPO_ROOT))/tools/server_scripts_stale.py \
	--tree $(abspath $(TORIRSSERVER_CONTENT_DIR)) --print-out --world
WORLD_SCRIPTS_DIR = $(or $(shell $(SCRIPTS_PLACE) $(1)),$(error the $(1) script pack's place is not known: \
	pack/$(1)/pack_revconfig_$(1).ini names no [sources] scripts))
TORIRSSERVER_SCRIPT_OUT ?= $(call WORLD_SCRIPTS_DIR,$(OSRS_REV))

# No allocation step: a `.enum` or `.dbtable` block declares a record by name,
# and its id is the name table's (pack/<rev>/<ns>.pack, numbered by
# 3rd/rscache/src/rscache_nameids.c at load), so nothing runs before sscompile.
#
# It carries only check-content-staleness (the world files check). The content
# contracts are tests and run from check-content-contracts / test-content
# instead, so a launch that touches a script does not re-prove them all.
torirsserver-scripts: check-content-staleness sscompile
	@mkdir -p $(TORIRSSERVER_SCRIPT_OUT)
	./$(OBJ_DIR)/sscompile$(PLATFORM_EXE_SUFFIX) \
		--sources $(TORIRSSERVER_CONTENT_DIR)/pack/$(OSRS_REV)/script.packsources \
		--out $(TORIRSSERVER_SCRIPT_OUT) \
		--content-root $(TORIRSSERVER_CONTENT_DIR)

test-summoning-phase3: test-wire-player-info
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase3.py --tree $(TORIRSSERVER_CONTENT_DIR)

# The server band, `torirsserver-scripts`' sibling (PORTING_GUIDE Â§3.6 item 1): the
# npc/loc server fields the boot reads from <content>/build/serverpack instead of
# re-parsing the text overlays. `--server-only` is the cheap form â no cache is
# copied or opened; a full `cachepack pack` writes the identical bands. Without
# this the boot warns and falls back to the text parse â which is still a real
# fallback, unlike the script pack's, whose absence now turns the engine's
# trigger fallbacks off rather than on (osrs230_mockserver.md Â§3.18).
.PHONY: test-content-cache-stale test-droptable-versions test-loc-var-audit check-loc-var-carriers

# The freshness predicate the launchers (run-live.sh, run-live.ps1) apply before
# asking for the content bake (torirsserver-cache) at all. Its failure mode is a
# session run against content that was never packed. Hermetic and sub-second.
test-content-cache-stale:
	@cd $(REPO_ROOT) && python3 tools/test_content_cache_stale.py

# tools/loc_var_audit.py's own tests. Hermetic and sub-second.
test-loc-var-audit:
	@cd $(REPO_ROOT) && python3 tools/test_loc_var_audit.py

# A varbit is a bit range inside a varp, and only the varp goes on the wire: a
# script that sets a loc's transform varbit whose carrier is not declared
# `transmit=yes` updates the server and nothing else, and the multiloc never
# moves for anybody. Nothing else in the build can see it â sscompile only
# checks that the varbit resolves, and ToriRSServer_WorldMarkVarp drops the packet
# without a word. 204 written varbits were in that state, over 1,811 loc
# placements, before this ran.
check-loc-var-carriers:
	@cd $(REPO_ROOT) && python3 tools/loc_var_audit.py --tree $(TORIRSSERVER_CONTENT_DIR) \
		--check-carriers

# The two drop-table invariants that shipped broken and that nothing else can
# see: every osrs243 npc record must *state* `param=death_drop` rather than inherit the
# tree-wide `[default] param=death_drop,bones`, and a page carrying several
# `dropversion` tables must bind each npc to its own rather than to the first
# one written. Reads the hand-kept wiki_*.rs2 tables (first written by
# tools/wiki_droptable.py), and tests that tool's grouping. Hermetic and sub-second; see
# docs/archive/2026-08/NPC_WIKI_DROPTABLES_PLAN.md Â§9.
test-droptable-versions:
	@cd $(REPO_ROOT) && python3 tools/test_droptable_versions.py

# The server pack: every config record the server boots from (it reads no config
# text). Run before every boot -- it is incremental (cp_incremental.c), so an
# unchanged tree costs a stat of its inputs (~0.1 s), and the server names every
# input that changed since it was built (pack.manifest; docs/serverpack.md).
# A pack elsewhere:
#   make torirsserver-servpack SERVPACK_OUT=<dir>
# and the server reads it through TORIRSSERVER_PACK_DIR=<dir>.
SERVPACK_OUT ?=
# What a record leaving a server field to a default is: `warn` reports it,
# `error` refuses the pack (cachepack --defaults; no implicit defaults).
CACHEPACK_DEFAULTS ?= warn
#
# This target used to clear the stamp and rewrite <content>/build/serverpack in place
# for ~150 s, and every run booting meanwhile died "has no stamp"; the default
# tree's pack then went through tools/quest_gate/pack_fingerprint.py, which built
# into a staging directory and swapped it in whole. The quest runners still call
# that helper (for their own pack lock), and it now calls the target below.
#
# cachepack is incremental now (cp_incremental.c): it repacks only the config
# types whose files or lookups moved, holds `<pack>/.pack.lock` while it works,
# and replaces the store file by file, so the build goes straight at the live
# pack — there is no staging directory to swap any more.
torirsserver-servpack:
	@$(MAKE) --no-print-directory torirsserver-servpack-direct
.PHONY: torirsserver-servpack-direct
torirsserver-servpack-direct:
	$(SUBMAKE) -C $(RSCACHE_DIR)/tools cachepack
	cd $(REPO_ROOT) && $(CACHEPACK_BIN) pack \
		--revconfig $(TORIRSSERVER_TREE_REVCONFIG) --server-only \
		$(if $(SERVPACK_OUT),--server-out $(SERVPACK_OUT),) \
		--defaults=$(CACHEPACK_DEFAULTS)

# ---------------------------------------------------------------------------
# Every server pack, full or incremental: one command (docs/serverpack.md)
# ---------------------------------------------------------------------------
#
#   make -C src torirsserver-packs
#
# Two builds side by side: the script pack (TORIRSSERVER_SCRIPT_OUT) and the
# server pack (SERVPACK_OUT, default <content>/build/serverpack). Each is incremental — a script edit recompiles that
# file and what depends on it, a config edit repacks that record's type — and a
# build with nothing to do takes a fraction of a second, so there is no separate
# "is it fresh?" step to run first. Every tool's output is printed in full, in
# order, with one line per unit it rebuilt and why; the complete per-unit logs
# are `pack.log` beside each pack.
#
# This is what tools/tob_build_packs.sh runs. It does not run the content
# contracts (`torirsserver-scripts` does, for the default pack).
.PHONY: torirsserver-packs
torirsserver-packs: sscompile
	@$(SUBMAKE) --no-print-directory -C $(RSCACHE_DIR)/tools cachepack > /dev/null
	@cd $(REPO_ROOT) && python3 tools/build_packs.py \
		--sscompile src/$(SSC_BIN) --cachepack $(CACHEPACK_BIN) \
		--content $(TORIRSSERVER_CONTENT_DIR) \
		--out $(TORIRSSERVER_SCRIPT_OUT) \
		--revconfig $(TORIRSSERVER_TREE_REVCONFIG) \
		$(if $(SERVPACK_OUT),--servpack-out $(SERVPACK_OUT),) \
		--defaults $(CACHEPACK_DEFAULTS) $(PACKS_ARGS)

# The client half of the same bake: the tree written back into a cache the
# client can boot (PORTING_GUIDE Â§1, `cachepack pack âââº client cache (--out)`).
#
# `cache.osrs239` is the pristine unpack source and stays frozen, so nothing the
# tree says about a *client-visible* record reached a running client until this
# existed â a `.cs2` edit packed into no cache is an edit that ships nowhere, and
# the Display panel's layout dropdown was the case that found it. Server-side
# `.rs2` needs no bake because the ServerScript VM loads `script.dat` directly;
# CS2, interfaces and configs are read out of the cache and do.
#
# When is a bake required at all? Only for CLIENT-visible edits: CS2 recompiles,
# interface imports, sprites, native config fields, authored client patches.
# Pure server work â scripts, db tables, params, varps, npc/loc server fields â
# travels by `torirsserver-scripts` + `torirsserver-servpack` alone, and the world boots
# from the pristine cache by default (the one-cache rule: the world reads what
# JS5 serves; TORIRSSERVER_CACHE_DIR_DEFAULT in torirs_server.h). When you do bake, point
# BOTH the world and JS5 at the result.
#
# The bake is the world's client output, built the way a world's pair is
# (torirsserver-servcache-world): `torirspack client --exact` reads no base
# cache; every group and reference table is stated from the statements beside
# the world's pack revconfig (TORIRSSERVER_TREE_REVCONFIG). A labelled revision
# (pack/osrs243) comes out as Jagex's cache byte for byte; a client-visible edit
# is made in a world (pack/torirs), whose pair torirsserver-servcache-<world>
# builds. The old `cachepack pack --base` bake wrote tree fields Jagex's client
# never carried (npc desc, loc category) into config groups 6, 9 and 10, which
# cachepack's labelled-revision check refuses.
#
# The output is a variable, so a bake can be aimed somewhere else without
# editing this file:
#
#   make -C src torirsserver-cache TORIRSSERVER_CACHE_DIR=$(REPO_ROOT)/cache.osrs243_packed
#
# TORIRSSERVER_CACHE_BASE is the pristine cache the staleness and contract
# checks below read; the bake itself does not.
TORIRSSERVER_CACHE_BASE ?= $(REPO_ROOT)/cache.$(OSRS_REV)
TORIRSSERVER_CACHE_DIR ?= $(REPO_ROOT)/cache.$(OSRS_REV).baked
torirsserver-cache: check-crystal-set-contract check-design-panel
	@$(MAKE) --no-print-directory torirspack
	rm -rf $(TORIRSSERVER_CACHE_DIR)
	cd $(REPO_ROOT) && \
		$(abspath $(TORIRSPACK_BIN)) client $(TORIRSSERVER_TREE_REVCONFIG) \
		--out $(TORIRSSERVER_CACHE_DIR) --exact --rev $(OSRS_REV)
	@$(MAKE) --no-print-directory torirsserver-cache-check TORIRSSERVER_CACHE_DIR=$(TORIRSSERVER_CACHE_DIR)

# Every dat2 table an OldSchool cache carries, by idx id â the OSRS column of
# DAT2_TABLE_IDS_OSRS in 3rd/rscache/src/dat2disk.c. 16/17 and 23 are unused in
# this era; 255 is the reference-table index, without which nothing else in the
# cache is reachable.
#
# A bake is only "the whole cache" if every one of these lands. They come from
# three different writers (configs from the pack itself, the asset tables from
# --assets, gamevals from --gamevals), so a missing flag silently costs
# a table rather than failing â which is exactly what --gamevals did before it
# was added above.
TORIRSSERVER_CACHE_TABLES = 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 18 19 20 21 22 24 255

torirsserver-cache-check:
	@test -f "$(TORIRSSERVER_CACHE_DIR)/main_file_cache.dat2" || { \
		echo "torirsserver-cache-check: no cache at $(TORIRSSERVER_CACHE_DIR)" >&2; exit 1; }
	@missing=""; for t in $(TORIRSSERVER_CACHE_TABLES); do \
		[ -f "$(TORIRSSERVER_CACHE_DIR)/main_file_cache.idx$$t" ] || missing="$$missing $$t"; \
	done; \
	if [ -n "$$missing" ]; then \
		echo "torirsserver-cache-check: $(TORIRSSERVER_CACHE_DIR) is missing idx:$$missing" >&2; \
		echo "  A table with no .idx file is a table the client cannot read." >&2; \
		exit 1; \
	fi; \
	echo "torirsserver-cache-check: all $(words $(TORIRSSERVER_CACHE_TABLES)) tables present in $(TORIRSSERVER_CACHE_DIR)"

# Phase 5b admits one exact closure beside the held review-only experiment.
# It runs before a feature-on bake, never before the ordinary cache path.
test-summoning-phase5b:
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase5b.py \
		--tree $(TORIRSSERVER_CONTENT_DIR)

# Phase 6a adds only a cache-native, player-owned BoB inventory foundation.
# UI, actual familiar transfer rules, and shared shop scope remain separate.
test-summoning-phase6:
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase6.py \
		--tree $(TORIRSSERVER_CONTENT_DIR)

test-summoning-phase6-cache: torirsserver-servcache-torirs_extras
	$(SUBMAKE) -C $(RSCACHE_DIR)/tools cachepack
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase6_cache.py \
		--pair $(SERVCACHE_EXTRAS_OUT) --cachepack $(CACHEPACK_BIN)

# Every active familiar has a source scroll mapping. Shared scrolls collapse
# those 78 mappings to 67 rev-530 objects; the guide's later Fetch Casket row
# adds one rev-727 object, for 68 packed icons and 63 inventory models total.
test-summoning-scroll-assets:
	@cd $(REPO_ROOT) && python3 tools/test_summoning_scroll_assets.py \
		--tree $(TORIRSSERVER_CONTENT_DIR)

# The Pets subsection has 33 rows sourced from the rev-727 guide.  Each row
# owns a packed display object and inventory model so script 1904 can render it.
test-summoning-pet-guide-assets:
	@cd $(REPO_ROOT) && python3 tools/test_summoning_pet_guide_assets.py \
		--tree $(TORIRSSERVER_CONTENT_DIR)

test-summoning-specials:
	@cd $(REPO_ROOT) && python3 tools/test_summoning_specials.py
	@cd $(REPO_ROOT) && python3 tools/test_summoning_source_provenance.py

test-summoning-source-provenance:
	@cd $(REPO_ROOT) && python3 tools/test_summoning_source_provenance.py

# Runtime proof is intentionally separate from the cache and port gates. It
# retains the Phase-5b structural/staging fingerprint as a prerequisite, builds
# a normal non-ASAN embedded client, and drives a fresh real pouch UI.
test-summoning-phase5b-runtime: test-summoning-phase5b torirsserver-servcache-torirs_extras
	@$(MAKE) --no-print-directory PLATFORM_OBJ_BASE=$(PLATFORM_OBJ_BASE) \
		EMBED_SERVER=1 TORIDRAW_OPT=1 ENABLE_ASAN=0 all
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase5b_runtime.py \
		--client $(SRC_DIR)/torirs --pair $(SERVCACHE_EXTRAS_OUT) \
		--manifest $(REPO_ROOT)/manifests/manifest_$(SERVCACHE_EXTRAS_NAME).ini

test-summoning-phase6b: torirsserver-servcache-torirs_extras
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase6b.py --pair $(SERVCACHE_EXTRAS_OUT)

test-summoning-phase7d: torirsserver-servcache-torirs_extras
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase7d.py --pair $(SERVCACHE_EXTRAS_OUT)

# Familiar npc op1. Needs the client because the proof is the real OPNPC1
# packet; --static-only drops that and checks the bindings and source values.
test-summoning-interact: torirsserver-servcache-torirs_extras
	@cd $(REPO_ROOT) && python3 tools/test_summoning_interact.py --pair $(SERVCACHE_EXTRAS_OUT)

# The familiar leash: an owner who teleports away gets their familiar back.
# Needs the client because where an npc stands is only observable through a
# live session; --static-only drops that and checks the shared leash range.
test-summoning-leash: torirsserver-servcache-torirs_extras
	@cd $(REPO_ROOT) && python3 tools/test_summoning_leash.py --pair $(SERVCACHE_EXTRAS_OUT)

# The same leash across a map instance, for both kinds of follower. Nobody walks
# into a private copy of a square, so this is the crossing `playerfollow` cannot
# make â and a pet had no tick to leash from at all. Two client runs.
test-summoning-instance: torirsserver-servcache-torirs_extras
	@cd $(REPO_ROOT) && python3 tools/test_summoning_instance.py --pair $(SERVCACHE_EXTRAS_OUT)

test-summoning-phase7f: torirsserver-pack
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase7f.py

summoning-texture-review: torirsserver-servcache-torirs_extras
	@cd $(REPO_ROOT) && python3 tools/build_summoning_texture_review.py
	@cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/ToriRSServer_Pack$(PLATFORM_EXE_SUFFIX) \
		--content $(TORIRSSERVER_CONTENT_DIR) --cache $(TORIRSSERVER_CACHE_BASE) --check-only


test-summoning-phase1: torirsserver-servcache-torirs_extras torirsserver-servcache-torirs
	@$(MAKE) --no-print-directory PLATFORM_OBJ_BASE=$(PLATFORM_OBJ_BASE) \
		EMBED_SERVER=1 TORIDRAW_OPT=1 all
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase1.py \
		--client $(SRC_DIR)/torirs --pair $(SERVCACHE_EXTRAS_OUT) \
		--base-pair $(SERVCACHE_WORLD_OUT) --manifest $(REPO_ROOT)/manifests/manifest_$(SERVCACHE_EXTRAS_NAME).ini

test-summoning-phase4: torirsserver-servcache-torirs_extras
	@$(MAKE) --no-print-directory PLATFORM_OBJ_BASE=$(PLATFORM_OBJ_BASE) \
		EMBED_SERVER=1 TORIDRAW_OPT=1 all
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase4.py \
		--client $(SRC_DIR)/torirs --pair $(SERVCACHE_EXTRAS_OUT) \
		--manifest $(REPO_ROOT)/manifests/manifest_$(SERVCACHE_EXTRAS_NAME).ini

test-summoning-phase4c: torirsserver-servcache-torirs_extras
	@$(MAKE) --no-print-directory PLATFORM_OBJ_BASE=$(PLATFORM_OBJ_BASE) \
		EMBED_SERVER=1 TORIDRAW_OPT=1 all
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase4c.py \
		--client $(SRC_DIR)/torirs --pair $(SERVCACHE_EXTRAS_OUT) \
		--manifest $(REPO_ROOT)/manifests/manifest_$(SERVCACHE_EXTRAS_NAME).ini

test-summoning-phase4d: torirsserver-servcache-torirs_extras
	@$(MAKE) --no-print-directory PLATFORM_OBJ_BASE=$(PLATFORM_OBJ_BASE) \
		EMBED_SERVER=1 TORIDRAW_OPT=1 all
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase4d.py \
		--client $(SRC_DIR)/torirs --pair $(SERVCACHE_EXTRAS_OUT) \
		--manifest $(REPO_ROOT)/manifests/manifest_$(SERVCACHE_EXTRAS_NAME).ini

# Ordinary world replies must not be mistaken for unfinished CS2/UI ticks, and
# a real settlement pause must not discard its pending mouse-up. This burst used
# to inject ten releases but reach the world-click path only six or seven times.
test-cs2-world-click-responsiveness: torirsserver-servcache-torirs_extras
	@$(MAKE) --no-print-directory PLATFORM_OBJ_BASE=$(PLATFORM_OBJ_BASE) \
		EMBED_SERVER=1 TORIDRAW_OPT=1 all
	@cd $(REPO_ROOT) && python3 tools/test_cs2_world_click_responsiveness.py \
		--client $(SRC_DIR)/torirs --pair $(SERVCACHE_EXTRAS_OUT) \
		--content $(TORIRSSERVER_CONTENT_DIR) \
		--manifest $(REPO_ROOT)/manifests/manifest_$(SERVCACHE_EXTRAS_NAME).ini

test-summoning-phase4e: torirsserver-servcache-torirs_extras
	@$(MAKE) --no-print-directory PLATFORM_OBJ_BASE=$(PLATFORM_OBJ_BASE) \
		EMBED_SERVER=1 TORIDRAW_OPT=1 all
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase4e.py \
		--client $(SRC_DIR)/torirs --pair $(SERVCACHE_EXTRAS_OUT) \
		--manifest $(REPO_ROOT)/manifests/manifest_$(SERVCACHE_EXTRAS_NAME).ini

test-summoning-phase4f: torirsserver-servcache-torirs_extras
	@$(MAKE) --no-print-directory PLATFORM_OBJ_BASE=$(PLATFORM_OBJ_BASE) \
		EMBED_SERVER=1 TORIDRAW_OPT=1 all
	@cd $(REPO_ROOT) && python3 tools/test_summoning_phase4f.py \
		--client $(SRC_DIR)/torirs --pair $(SERVCACHE_EXTRAS_OUT) \
		--manifest $(REPO_ROOT)/manifests/manifest_$(SERVCACHE_EXTRAS_NAME).ini

# Content validator + cache exporter. Separate binary from the server: it needs
# the same content and cache readers but none of the socket or tick code, and it
# is run by hand rather than as part of a build.
#
# The name tables (pack/<rev>/<ns>.pack) come in through rscache_unity.o's
# rscache_nameids.c, the one loader every reader of them shares.
TORIRSSERVER_PACK_SRCS = torirsserver/torirs_server_pack.c torirsserver/torirs_server_content.c \
	torirsserver/torirs_spawn_text.c torirsserver/torirs_mapspawns.c \
	torirsserver/torirs_server_boot.c torirsserver/torirs_server_structinfo.c \
	torirsserver/torirs_server_db.c \
	torirsserver/torirs_server_ids.c \
	torirsserver/torirs_server_objinfo.c torirsserver/torirs_server_npcinfo.c torirsserver/torirs_server_seqinfo.c \
	torirsserver/torirs_server_dbinfo.c torirsserver/torirs_server_healthbarinfo.c \
	torirsserver/torirs_server_locinfo.c torirsserver/torirs_server_paramtable.c \
	torirsserver/torirs_server_servercodec.c torirsserver/torirs_server_servpack.c torirsserver/torirs_server_packcheck.c \
	torirsserver/torirs_pack_lock.c torirsserver/torirs_pack_inputs.c \
	torirsserver/torirs_server_servcache.c $(DEVSTORE_CODEC_SRCS) torirspack/torirspack_format.c \
	torirsserver/torirs_server_zone_index.c torirsserver/torirs_server_varbit.c \
	torirsserver/torirs_server_scene.c torirsserver/torirs_server_loc_ops.c torirsserver/torirs_server_mapinstance.c \
	torirsserver/torirs_server_shop.c torirsserver/torirs_server_bank_tables.c \
	world/map/collision_map.c features/features.c \
	torirsserver/torirs_server_pack_stubs.c torirsserver/torirs_server_revconfig.c \
	content/content_register.c content/content_fields.c $(INI_SRC)
torirsserver-pack: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -I$(RSCACHE_DIR)/tools/cachepack \
		-o $(OBJ_DIR)/ToriRSServer_Pack $(TORIMEM_SRCS) $(TORIRSSERVER_PACK_SRCS) \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(PLATFORM_STRIP_LDFLAGS) -lm
	@echo "built $(OBJ_DIR)/ToriRSServer_Pack"

# `ToriRSServer` (capitalised) is DELIBERATELY not the prerequisite here any
# more, and the reason is the same hazard this comment block is about.
#
# It is listed in .PHONY and has no rule anywhere in this file. On the
# case-insensitive filesystem this tree is developed on it resolves to the
# already-built `torirsserver`, so make answers "Nothing to be done" and moves
# on -- which means `test-torirsserver` ran whatever binary happened to be on
# disk, however old. That is the C-side twin of the stale-script hazard below,
# and it is worse: the stale-script guard at least refuses to run. This one
# reported green for a binary built before the change under test, which is a
# negative control that cannot go red.
#
# Found by mutating a function the suite asserts on and watching the suite stay
# green. The other three users of the empty phony (godwars-evidence,
# check-godwars-evidence, test-godwars-restart) had the same hole and are fixed
# the same way.
#
# `torirsserver-scripts` and not just `torirsserver`: combat, prayer and the interface
# arming are content now, so an assertion about them is an assertion about
# `script.dat`. Without this the selftest happily runs a binary built from
# today's C against a script pack built days ago â which is not a stale-result
# hazard in theory. Removing the prayer multiplier from
# `[proc,combat_effective_stat]` and re-running left the suite fully green,
# because the .rs2 edit had never been compiled. A negative control that cannot
# go red is worse than no negative control, since it reads as proof.
test-torirsserver: torirsserver torirsserver-scripts torirsserver-servpack check-crystal-set-contract check-gauntlet-contract check-screen-openings
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/torirsserver --selftest

# The opcode-coverage table is derived from the `case SS_OP_*:` labels in the VM
# core and the host command seam, so it cannot disagree with them â provided it
# is regenerated when either changes. This fails when it is not.
#
# The failure direction is safe either way: a stale table over-reports, so the
# load-time gap report nags about an opcode that is actually implemented rather
# than hiding one that is not.
test-torirsserver-coverage:
	python3 torirsserver/gen_opcode_coverage.py --check

# The `*_param` family: the loc and struct tables, and the stack the result
# lands on. Links the server minus its main(), plus the three compiler-only
# sources â `TORIRSSERVER_CORE_SRCS` already carries the VM, the register and ini,
# which is why `SSC_SRCS` cannot be used whole here.
#
# It needs the real cache and the real content tree, and it is exhaustive over
# both param groups, so it is a second-long test rather than an instant one.
# `net/chat_huffman.c` for the same reason TORIRSSERVER_SRCS carries it: MESSAGE_PRIVATE
# put chat text calls into torirs_server_encode.c and torirs_server_world.c, both of which are
# in TORIRSSERVER_CORE_SRCS, so every consumer of CORE needs it. These three targets
# were authored on a branch where that was not yet true, which is why the merge
# was textually clean and then failed at `_wordpack_pack, referenced from`.
PARAM_TEST_SRCS = $(TORIRSSERVER_CORE_SRCS) net/jbase37.c net/wordpack.c net/chat_huffman.c \
	serverscript/ssc_lex.c serverscript/ssc_symbols.c serverscript/ssc_compile.c $(SSC_TEST_DIR_SRC)
.PHONY: test-torirsserver-param
test-torirsserver-param: $(OBJ_DIR) $(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/param_test \
		torirsserver/test/param_test.c $(PARAM_TEST_SRCS) \
		$(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(PLATFORM_STRIP_LDFLAGS) -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/param_test

# The server's dbrow store: every lookup (by id, a table's n-th row in load
# order and in ascending id, the row count) against the linear walk it
# replaced, across rows added after a lookup, a row moving table, and a
# free and reload. No cache and no content tree; well under a second.
.PHONY: test-torirsserver-db
test-torirsserver-db: $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/server_db_test $(TORIMEM_SRCS) \
		torirsserver/test/server_db_test.c torirsserver/torirs_server_db.c \
		$(RSCACHE_DIR)/src/rscache_valuetype.c
	./$(OBJ_DIR)/server_db_test

# The two run-energy models the era table selects between, and the era/name
# wiring that selects them. Two source files and no fixtures: the formulas were
# split out of the world tick precisely so they could be checked without a
# server, a player or a cache.
.PHONY: test-run-energy
test-run-energy: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/run_energy_test \
		torirsserver/test/run_energy_test.c torirsserver/torirs_server_runenergy.c features/features.c
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/run_energy_test

# Shared dynamic-map session registers: bounded slots, signed values and the
# important handle-reuse invariant (a new tenant never inherits the old
# tenant's game phase, score or prize balance).
.PHONY: test-torirsserver-mapinstance
test-torirsserver-mapinstance: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) $(PLATFORM_STRIP_LDFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/ToriRSServer_MapInstanceTest $(TORIMEM_SRCS) \
		torirsserver/test/torirs_server_mapinstance_test.c torirsserver/torirs_server_mapinstance.c \
		torirsserver/torirs_server_scene.c torirsserver/torirs_server_loc_ops.c \
		torirsserver/torirs_server_servpack.c torirsserver/torirs_server_servcache.c $(DEVSTORE_CODEC_SRCS) \
		torirspack/torirspack_format.c world/map/collision_map.c features/features.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/ToriRSServer_MapInstanceTest

# The script debugger's pure halves: the zone/instance/world halt registry and
# the DAP JSON reader and writer (docs/SCRIPT_DEBUGGER.md). No world, no cache.
.PHONY: test-torirsserver-debug
test-torirsserver-debug: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/debug_test $(TORIMEM_SRCS) torirsserver/test/debug_test.c \
		torirsserver/torirs_server_debug_halt.c torirsserver/torirs_server_debug_json.c \
		torirsserver/torirs_server_zone_index.c
	./$(OBJ_DIR)/debug_test

# The script debugger end to end over its socket: a DAP client drives
# ToriRSServer_DebugPump through breakpoints, two halted scripts stepped
# independently, locals read and written, zone and world pauses. Links the
# server's objects but its main; the scripts are a fixture compiled by
# sscompile, so no cache or server pack is needed. sscompile is named by its
# absolute path: the test runs it through system(), and Windows' cmd.exe reads
# `./dir/sscompile.exe` as a command named `.`.
.PHONY: test-torirsserver-dap
test-torirsserver-dap: $(TORIRSSERVER_OBJS) $(TORIRSSERVER_LINK_OBJS) $(SSC_BIN) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(LUA_DIR) $(RSPROT_INCLUDES) \
		-I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/debug_dap_test torirsserver/test/debug_dap_test.c \
		$(filter-out %/torirs_server_main.o,$(TORIRSSERVER_OBJS)) $(TORIRSSERVER_LINK_OBJS) \
		-lm $(JS5_SOCKET_LIBS) $(PLATFORM_STRIP_LDFLAGS)
	./$(OBJ_DIR)/debug_dap_test $(abspath $(SSC_BIN))

# `split_init`: which markup a continuation row inherits. Links the splitter and
# the string pool only -- the world and the VM are supplied as two stub seams in
# the test itself, so this stays instant despite needing the real cache font.
.PHONY: test-torirsserver-split
test-torirsserver-split: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) $(PLATFORM_STRIP_LDFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/split_test $(TORIMEM_SRCS) \
		torirsserver/test/split_test.c torirsserver/torirs_server_split.c \
		serverscript/ssvm_strpool.c torirsserver/torirs_server_mapinstance.c \
		torirsserver/torirs_server_scene.c torirsserver/torirs_server_loc_ops.c \
		torirsserver/torirs_server_servpack.c torirsserver/torirs_server_servcache.c $(DEVSTORE_CODEC_SRCS) \
		torirspack/torirspack_format.c world/map/collision_map.c features/features.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/split_test

# The collision map the server routes on, against real map squares: wall bits
# paired on both tiles of every edge, closed doors blocking their own edge, no
# diagonal step across any doorway open or shut, and a door that opens and
# closes leaving the map byte-identical. That last one is the regression â a
# door swinging flush against a wall used to clear the wall's bits when it shut,
# on 75 of the game's doors.
#
# Only the scene builder and the collision map link here: no content, no VM, no
# world. `ToriRSServer_VarbitGet` is stubbed in the test for the multiloc resolve.
# TORIRS_COLLISION_DOORS_FULL=1 sweeps the whole overworld instead of the
# curated squares (~45s).
.PHONY: test-collision-doors
test-collision-doors: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/collision_doors_test $(TORIMEM_SRCS) \
		torirsserver/test/collision_doors_test.c \
		torirsserver/torirs_server_scene.c torirsserver/torirs_server_loc_ops.c torirsserver/torirs_server_mapinstance.c \
		torirsserver/torirs_server_servpack.c torirsserver/torirs_server_servcache.c $(DEVSTORE_CODEC_SRCS) \
		torirspack/torirspack_format.c \
		world/map/collision_map.c features/features.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(PLATFORM_STRIP_LDFLAGS) -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/collision_doors_test

# A blockwalk ground decoration that is not active, per era, on a real map
# square: Old School blocks it (deob class85.method6698), osrs1 and the 2004
# clients do not (ToriRS_FeatureTable::ground_decor_blocks_inactive; the
# client's half is test-world-builder). Same link line as test-collision-doors.
# GROUND_DECOR_CACHE: the client cache (cache.osrs243, or a world pair's
# client); GROUND_DECOR_SERVER_CACHE: that pair's server half, which then
# supplies the loc records (else the server pack does).
GROUND_DECOR_CACHE ?= cache.osrs243
.PHONY: test-collision-ground-decor
test-collision-ground-decor: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/collision_ground_decor_test $(TORIMEM_SRCS) \
		torirsserver/test/collision_ground_decor_test.c \
		torirsserver/torirs_server_scene.c torirsserver/torirs_server_loc_ops.c torirsserver/torirs_server_mapinstance.c \
		torirsserver/torirs_server_servpack.c torirsserver/torirs_server_servcache.c $(DEVSTORE_CODEC_SRCS) \
		torirspack/torirspack_format.c \
		world/map/collision_map.c features/features.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(PLATFORM_STRIP_LDFLAGS) -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/collision_ground_decor_test $(GROUND_DECOR_CACHE) $(GROUND_DECOR_SERVER_CACHE)

# "Is this tile standable, and what is standable near it?" â the geometry
# question authoring an agility course asks nine times per course. Same link
# line as test-collision-doors (scene builder + collision map, no content, no
# world), because it asks the same collision map the server routes on.
.PHONY: loc-placement-probe
# "Where is this loc placed, and which way does it face?" â the companion to
# walkable-probe, and the other half of what authoring an obstacle handler
# needs. Same link line: it builds a real scene out of real map squares.
loc-placement-probe: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/loc_placement_probe $(TORIMEM_SRCS) \
		torirsserver/test/loc_placement_probe.c \
		torirsserver/torirs_server_scene.c torirsserver/torirs_server_loc_ops.c torirsserver/torirs_server_mapinstance.c \
		world/map/collision_map.c features/features.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	@echo "built $(OBJ_DIR)/loc_placement_probe"

.PHONY: walkable-probe
walkable-probe: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/walkable_probe $(TORIMEM_SRCS) \
		torirsserver/test/walkable_probe.c \
		torirsserver/torirs_server_scene.c torirsserver/torirs_server_loc_ops.c torirsserver/torirs_server_mapinstance.c \
		world/map/collision_map.c features/features.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	@echo "built $(OBJ_DIR)/walkable_probe"

# The `loc_*` / `lc_*` config reads. Same two halves as test-torirsserver-param and
# the same link line, plus one thing that test does not need: it builds a real
# scene and adds a real loc to it, because `loc_param` and `loc_name` read the
# *active* loc and a fixture that set the pointer to a made-up slot would prove
# nothing about the slot-not-pointer convention that exists to survive a rebuild.
.PHONY: test-torirsserver-loc
# The collision store's 64x64 map squares at their edges: the store against one
# build spanning each edge (tiles, steps, lines, routes), loc changes that
# cross an edge with the neighbouring squares dropped and reloaded, occupancy
# across an edge, the edge of the loaded world, and squares lingering out.
.PHONY: test-torirsserver-squares
test-torirsserver-squares: $(OBJ_DIR) $(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/square_test \
		torirsserver/test/square_test.c $(PARAM_TEST_SRCS) \
		$(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(PLATFORM_STRIP_LDFLAGS) -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/square_test

test-torirsserver-loc: $(OBJ_DIR) $(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/loc_test \
		torirsserver/test/loc_test.c $(PARAM_TEST_SRCS) \
		$(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(PLATFORM_STRIP_LDFLAGS) -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/loc_test

# The `npc_*` / `nc_*` reads and the hunt searches. Same two halves and the same
# link line again, plus the one thing the other two do not need: a real (zeroed,
# heap-allocated) `struct ToriRSServer`, because `npc_hunt` and `npc_huntall`
# walk the npc roster and write the shared iterator. Still no world, no socket
# and no pack â the npcs go straight into the pool.
# The server's config readers against the full-key markers: a synthetic content
# tree (no cache, no real content) with `key=default`, `key=empty`, `\default`
# and an overlay `key=default` clearing an earlier block, loaded through the real
# ToriRSServer_ContentLoad / ToriRSServer_DbLoad. Same link line as the three above.
# The server cache (TORIRSSERVER_SERVER_CACHE) gives the server what today's
# server pack and script pack give it, from one tree's build of all three:
# every record, band/section, `[default]`, register, client-id bound, name
# table and script through the server's own door, then two whole boots (one
# per source, each in a child) whose tables must dump identically. Links the
# server's objects but its main. SERVCACHE_ARGS = <content> <server pack>
# <server cache> <script pack dir> <client cache> <scratch dir>; the client
# cache must be the one the same `torirspack build` wrote (the stamp check).
# Defaults: the tree's own inputs and the pair `make -C src torirsserver-servcache`
# writes, so the target runs from a clean checkout once that has.
SERVCACHE_ARGS ?= $(TORIRSSERVER_CONTENT_DIR) $(TORIRSSERVER_CONTENT_DIR)/build/serverpack \
	$(SERVCACHE_OUT)/server $(TORIRSSERVER_SCRIPT_OUT) \
	$(SERVCACHE_OUT)/client $(abspath $(OBJ_DIR))/servcache_equal_scratch
.PHONY: test-torirsserver-servcache
test-torirsserver-servcache: $(TORIRSSERVER_OBJS) $(TORIRSSERVER_LINK_OBJS) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/torirsserver -I$(LUA_DIR) \
		$(RSPROT_INCLUDES) -o $(OBJ_DIR)/servcache_equal_test torirsserver/test/servcache_equal_test.c \
		torirsserver/test/servcache_dump.c \
		$(filter-out %/torirs_server_main.o,$(TORIRSSERVER_OBJS)) $(TORIRSSERVER_LINK_OBJS) \
		-lm $(JS5_SOCKET_LIBS) $(PLATFORM_STRIP_LDFLAGS)
	@test -d "$(word 3,$(SERVCACHE_ARGS))" || { echo "test-torirsserver-servcache: no server cache at" \
		"'$(word 3,$(SERVCACHE_ARGS))' -- run \`make -C src torirsserver-servcache\` first, or set" \
		"SERVCACHE_ARGS = <content> <server pack> <server cache> <script pack dir> <client cache> <scratch dir>" >&2; exit 2; }
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/servcache_equal_test $(SERVCACHE_ARGS)

# The semantic checker's dumper: boots the server's content loader on one cache
# pair and writes what the engine holds per record, as effective values
# (torirsserver/test/servcache_semantic.c). tools/servcache_semantic_check.py
# runs it on two pairs and compares; it is the acceptance test for a content
# change that may move server bytes but must not move behaviour.
.PHONY: servcache-semantic
servcache-semantic: $(OBJ_DIR)/servcache_semantic
$(OBJ_DIR)/servcache_semantic: torirsserver/test/servcache_semantic.c $(TORIRSSERVER_OBJS) $(TORIRSSERVER_LINK_OBJS) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/torirsserver -I$(LUA_DIR) \
		$(RSPROT_INCLUDES) -o $@ torirsserver/test/servcache_semantic.c \
		$(filter-out %/torirs_server_main.o,$(TORIRSSERVER_OBJS)) $(TORIRSSERVER_LINK_OBJS) \
		-lm $(JS5_SOCKET_LIBS) $(PLATFORM_STRIP_LDFLAGS)

# A live reload in the server-cache mode leaves the world holding what today's
# reload does, edit by edit (an npc's server field, a script body, a `.spawn`
# row added and removed, a suppression row, nothing at all), and the reload's
# refusals (another world, a stamp that no longer matches, a build
# holding the lock). The driver copies the content tree, rebuilds each mode's
# inputs the way a developer would (cachepack + sscompile + the text for
# today's mode; sscompile + `torirspack build` into the existing directories
# for the server cache) and compares the two worlds' dumps.
# SERVCACHE_RELOAD_ARGS = <a content tree of your own: it is edited and put back> <its pack
# revconfig> <scratch dir> [<another world's revconfig, for the world refusal>].
# Unset, where rsync exists: a private copy of the tree under
# $(OBJ_DIR)/tmp/servcache_reload, synced (only what changed) on each run.
# SERVCACHE_RELOAD_BASE: the cache the tree was unpacked from, for the
# server-only rebuilds (servcache_reload_test.sh); SERVCACHE_RELOAD_REBUILD=full
# makes every step a whole `torirspack build`.
SERVCACHE_RELOAD_BASE ?= $(wildcard $(REPO_ROOT)/cache.$(OSRS_REV))
SERVCACHE_RELOAD_REBUILD ?= server
SERVCACHE_RELOAD_TREE = $(abspath $(OBJ_DIR))/tmp/servcache_reload/tree
SERVCACHE_RELOAD_ARGS ?= $(if $(shell command -v rsync 2>/dev/null),$(SERVCACHE_RELOAD_TREE) \
	$(SERVCACHE_RELOAD_TREE)/pack/$(OSRS_REV)/pack_revconfig_$(OSRS_REV).ini \
	$(abspath $(OBJ_DIR))/tmp/servcache_reload/scratch)
.PHONY: test-torirsserver-servcache-reload
test-torirsserver-servcache-reload: $(TORIRSSERVER_OBJS) $(TORIRSSERVER_LINK_OBJS) $(SSC_BIN) | $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/torirsserver -I$(LUA_DIR) \
		$(RSPROT_INCLUDES) -o $(OBJ_DIR)/servcache_reload_test torirsserver/test/servcache_reload_test.c \
		torirsserver/test/servcache_dump.c \
		$(filter-out %/torirs_server_main.o,$(TORIRSSERVER_OBJS)) $(TORIRSSERVER_LINK_OBJS) \
		-lm $(JS5_SOCKET_LIBS) $(PLATFORM_STRIP_LDFLAGS)
	$(MAKE) torirspack
	$(MAKE) -C $(RSCACHE_DIR)/tools cachepack
	@test -n "$(SERVCACHE_RELOAD_ARGS)" || { echo "test-torirsserver-servcache-reload: set" \
		"SERVCACHE_RELOAD_ARGS = <a COPY of the content tree (the test edits it)> <that copy's" \
		"pack/osrs243/pack_revconfig_osrs243.ini> <scratch dir>; e.g. cp -a" \
		"OSRS-Content/osrs-content /tmp/tree && make -C src test-torirsserver-servcache-reload" \
		"SERVCACHE_RELOAD_ARGS='/tmp/tree /tmp/tree/pack/osrs243/pack_revconfig_osrs243.ini /tmp/reload'." \
		"No default without rsync: it edits the tree it is given, and must not be given the real one" >&2; exit 2; }
	@if [ "$(word 1,$(SERVCACHE_RELOAD_ARGS))" = "$(SERVCACHE_RELOAD_TREE)" ]; then mkdir -p $(SERVCACHE_RELOAD_TREE) && \
		echo "test-torirsserver-servcache-reload: syncing a private copy of the tree" && \
		rsync -a --delete $(TORIRSSERVER_CONTENT_DIR)/ $(SERVCACHE_RELOAD_TREE)/; fi
	cd $(REPO_ROOT) && SERVCACHE_RELOAD_BASE=$(SERVCACHE_RELOAD_BASE) SERVCACHE_RELOAD_REBUILD=$(SERVCACHE_RELOAD_REBUILD) \
		bash src/torirsserver/test/servcache_reload_test.sh \
		$(abspath $(OBJ_DIR)/servcache_reload_test) $(abspath $(SSC_BIN)) \
		$(abspath $(OBJ_DIR)/torirspack) $(abspath $(RSCACHE_DIR)/tools/cachepack/cachepack) \
		$(SERVCACHE_RELOAD_ARGS)

.PHONY: test-torirspack-incremental test-torirspack-incremental-quick
# A pair build that follows the previous one (torirspack build --previous-*,
# 3rd/rscache/tools/cachepack/cp_prevbuild.h) writes the bytes a build from
# nothing writes: an .rs2 body, a `.spawn` row, a map square and a record
# edited in turn, each built both ways and compared (tools/
# torirspack_incremental_check.sh). It edits the tree it is given:
#   cp -a OSRS-Content/osrs-content /tmp/tree && make -C src test-torirspack-incremental \
#       INCREMENTAL_CHECK_ARGS='/tmp/tree /tmp/incremental'
# With rsync the default is a private copy under $(OBJ_DIR)/tmp/incremental,
# synced (only what changed) on each run, as test-torirsserver-servcache-reload's.
# Every case (the slow tier); test-torirspack-incremental-quick is one case per
# edit kind (the full tier). The builds from nothing run side by side at the
# end (the script's JOBS).
INCREMENTAL_CASES ?= all
INCREMENTAL_CHECK_DIR = $(abspath $(OBJ_DIR))/tmp/incremental$(if $(filter quick,$(INCREMENTAL_CASES)),_quick)
INCREMENTAL_CHECK_TREE = $(INCREMENTAL_CHECK_DIR)/tree
# The builds from nothing, kept per content commit, case list and
# torirspack/sscompile bytes (the script's REF_CACHE): a second run on the
# same content with the same programs builds none; a packer built from other
# code builds its own.
INCREMENTAL_REF_CACHE ?= $(abspath $(OBJ_DIR))/tmp/incremental_refs
INCREMENTAL_CHECK_ARGS ?= $(if $(shell command -v rsync 2>/dev/null),$(INCREMENTAL_CHECK_TREE) \
	$(INCREMENTAL_CHECK_DIR)/scratch)
test-torirspack-incremental-quick:
	@$(MAKE) --no-print-directory test-torirspack-incremental INCREMENTAL_CASES=quick
# A world's record files are the files its lists name, wherever they are
# (tools/test_world_files.py): on a small tree the test writes (every config
# type, packed from text into the revision's cache), a world's files moved to
# arbitrary paths build the same client; a name, op and param edited into a
# world's loc, npc and obj reach its client; the same in the revision's own
# file is refused by file:line; a listed file taken out of a world's list is
# refused naming its records. No Jagex cache, no content tree.
.PHONY: test-world-files
test-world-files:
	$(if $(CHECK_MAPED_PREBUILT),,$(SUBMAKE) --no-print-directory -C $(RSCACHE_DIR)/tools cachepack > /dev/null)
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/test_world_files.py --cachepack $(CACHEPACK_BIN)

test-torirspack-incremental: torirspack sscompile
	@test -n "$(INCREMENTAL_CHECK_ARGS)" || { echo "test-torirspack-incremental: set" \
		"INCREMENTAL_CHECK_ARGS = <a COPY of the content tree (the test edits it)> <scratch dir>" >&2; exit 2; }
	@if [ "$(word 1,$(INCREMENTAL_CHECK_ARGS))" = "$(INCREMENTAL_CHECK_TREE)" ]; then mkdir -p $(INCREMENTAL_CHECK_TREE) && \
		echo "test-torirspack-incremental: syncing a private copy of the tree" && \
		rsync -a --delete $(TORIRSSERVER_CONTENT_DIR)/ $(INCREMENTAL_CHECK_TREE)/; fi
	@key="$$(git -C $(TORIRSSERVER_CONTENT_DIR) rev-parse HEAD 2>/dev/null)"; \
	if [ -n "$$(git -C $(TORIRSSERVER_CONTENT_DIR) status --porcelain 2>/dev/null | head -1)" ]; then \
		echo "test-torirspack-incremental: the content checkout has changes: no kept references"; key=; fi; \
	[ -n "$$key" ] && key="$$key $(word 1,$(INCREMENTAL_CHECK_ARGS))"; \
	CASES=$(INCREMENTAL_CASES) \
		REF_CACHE=$(INCREMENTAL_REF_CACHE) REF_KEY="$$key" \
		bash $(REPO_ROOT)/tools/torirspack_incremental_check.sh $(abspath $(TORIRSPACK_BIN)) \
		$(abspath $(SSC_BIN)) $(word 1,$(INCREMENTAL_CHECK_ARGS)) $(SERVCACHE_WORLD_NAME) \
		$(word 2,$(INCREMENTAL_CHECK_ARGS))

.PHONY: test-torirspack-seed
# A session's first generation follows the repository's seed of its pair
# (torirspack submit --seed, torirspack/torirspack_seed.h) only when the seed
# is whole and this torirspack's, and writes the bytes a build from nothing
# writes either way: a seed of the same tree, one built while a record
# differed, one truncated, another torirspack's, one without its server half,
# one with a stray file, one mid-write, one of another pack revconfig, and a
# following generation whose previous pair another torirspack built
# (torirspack/test/seed_check.sh). It edits the tree it is given, a private
# copy under $(OBJ_DIR)/tmp/seed with rsync (synced on each run).
SEED_CHECK_DIR = $(abspath $(OBJ_DIR))/tmp/seed
SEED_CHECK_ARGS ?= $(if $(shell command -v rsync 2>/dev/null),$(SEED_CHECK_DIR)/tree $(SEED_CHECK_DIR)/scratch)
test-torirspack-seed: torirspack sscompile
	@test -n "$(SEED_CHECK_ARGS)" || { echo "test-torirspack-seed: set" \
		"SEED_CHECK_ARGS = <a COPY of the content tree (the test edits it)> <scratch dir>" >&2; exit 2; }
	@if [ "$(word 1,$(SEED_CHECK_ARGS))" = "$(SEED_CHECK_DIR)/tree" ]; then mkdir -p $(SEED_CHECK_DIR)/tree && \
		echo "test-torirspack-seed: syncing a private copy of the tree" && \
		rsync -a --delete $(TORIRSSERVER_CONTENT_DIR)/ $(SEED_CHECK_DIR)/tree/; fi
	bash torirspack/test/seed_check.sh $(abspath $(TORIRSPACK_BIN)) $(abspath $(SSC_BIN)) \
		$(word 1,$(SEED_CHECK_ARGS)) $(word 2,$(SEED_CHECK_ARGS)) $(abspath $(REPO_ROOT)) \
		$(abspath $(TORIRSSERVER_CACHE_BASE))

.PHONY: test-torirsserver-servpack-boot
# The server boots from the pack alone: a real tree's pack loads with every
# table populated, and a missing pack or a damaged archive is a refusal, never a
# fallback to config text. Skips (exit 0, says so) when the tree has no pack.
test-torirsserver-servpack-boot: $(OBJ_DIR) $(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/servpack_boot_test \
		torirsserver/test/servpack_boot_test.c $(PARAM_TEST_SRCS) \
		$(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(PLATFORM_STRIP_LDFLAGS) -lm
	@cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/servpack_boot_test $(TORIRSSERVER_CONTENT_DIR) \
		src/$(OBJ_DIR)/servpack_boot_scratch

.PHONY: test-torirsserver-npc
test-torirsserver-npc: $(OBJ_DIR) $(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/npc_test \
		torirsserver/test/npc_test.c $(PARAM_TEST_SRCS) \
		$(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(PLATFORM_STRIP_LDFLAGS) -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/npc_test

# 32-bit content ids on the server (docs/PACK_REVCONFIG.md): the id-to-slot
# mapping, a server-only varp set/read/saved by name/reloaded, `%varp` and
# `.%varp` on one compiled and run through the real host (secondary flag at bit
# 30), db_getfield through a server column handle on a server-only dbtable, and
# the wire asserts. Synthetic ids, no cache, no content tree. Always built with
# asserts on: the wire checks are asserts. The rsprot objects because the
# encoders and the script host it calls reach the packet executor.
.PHONY: test-torirsserver-wide-ids
test-torirsserver-wide-ids: $(OBJ_DIR) $(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(OBJ_DIR)/rsprot_unity.o $(OBJ_DIR)/rsprot_packets_unity.o $(OBJ_DIR)/pkt_exec.o \
		$(OBJ_DIR)/pkt_player_appearance.o
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/wide_ids_test \
		torirsserver/test/wide_ids_test.c $(PARAM_TEST_SRCS) \
		$(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(OBJ_DIR)/rsprot_unity.o $(OBJ_DIR)/rsprot_packets_unity.o \
		$(OBJ_DIR)/pkt_exec.o $(OBJ_DIR)/pkt_player_appearance.o $(PLATFORM_STRIP_LDFLAGS) -lm
	./$(OBJ_DIR)/wide_ids_test $(OBJ_DIR)/wide_ids_scratch

# The namespace register: defaults, [namespace:*] overlay, pack-filename
# resolution. Its failure mode is silence â a misspelled content.ini loads
# perfectly with everything it meant to declare ignored â so the assertions that
# matter are the ones proving the file was read.
# Every content bar in one command.
#
# There was no aggregate target, and that is the second reason the sscompile
# regression stayed invisible for a day: each bar was a separate thing to remember
# to run, so the one that would have caught it was simply never run. A regression
# that only shows up in a command nobody types is not covered.
#
# Deliberately does not include `make -C 3rd/rscache test` â that needs a cache and
# takes minutes; it is the other half and is run on its own.
.PHONY: test-servercodec test-content test-port test-dbindex
test-content: check-content-audits check-content-contracts test-content-register test-servercodec test-ss-symbols test-construction-catalog torirsserver-scripts torirsserver-servpack torirsserver-pack test-server-clean test-port
	@echo "--- content: validating the tree against the cache ---"
	@cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/ToriRSServer_Pack$(PLATFORM_EXE_SUFFIX)
	@echo "test-content: all content bars passed"

# The separation property, pinned as a command: pure server work touches no
# client-side file. After the full server pipeline (the compiler and the server
# pack, run by this target's prerequisites), the client's sources must be
# exactly as git left them: configs/ (the raw tables a revconfig names),
# pack/ (every world's id tables, lists and pack files) and clientscripts/.
# The compiler writes the world's script pack (TORIRSSERVER_SCRIPT_OUT, under
# build/scripts/), the server pack goes to build/serverpack -- and nothing
# else moves.
# This is the gate that turns "server content stays out of the client cache"
# from a design intent into a failure you can see; it failed on the tree the
# server/client split started from (ss_allocate appended to the compacks).
test-server-clean: torirsserver-scripts torirsserver-servpack
	@echo "--- server-clean: a server build must not touch client-side files ---"
	@cd $(TORIRSSERVER_CONTENT_DIR) && \
	DIRTY=$$(git status --porcelain -- configs pack clientscripts 2>/dev/null); \
	if [ -n "$$DIRTY" ]; then \
		echo "test-server-clean: the server pipeline modified client-side files:"; \
		echo "$$DIRTY"; \
		exit 1; \
	fi
	@echo "test-server-clean: configs/, pack/ and clientscripts/ untouched"

# The port's name-resolution gate (docs/archive/2026-07/LOSTCITY_PORT_TRIAGE.md Â§9 step 2).
#
# Two bars the compilers and the validator cannot state:
#
#   ss_unresolved --check   every name an *authored config* references resolves,
#                           and no content file carries a bare id (Â§13 bars 1
#                           and 5). The script half is already exact â sscompile
#                           refuses an unresolved name â so this is the half that
#                           had no checker.
#   port_name_diff --check  every name present in BOTH trees has a signed row
#                           saying the two records are the same thing (Â§4.1,
#                           bar 6). A name resolving proves a spelling exists;
#                           only this proves it means what it meant there.
#                           `obj rock_sample1` is id 671 in both trees and is
#                           'Rock sample 1' there and 'Animal skull' here â every
#                           other check in this file passes on it.
#   port_category_crawl     `category` is the tree's one DERIVED namespace â the
#   --check                 reference never authors it, it crawls the `category=`
#                           key out of every record (CategoryType.ts). So the
#                           port re-runs that crawl â for BOTH domains, npc into
#                           `port/categories.map` and loc into
#                           `port/categories_loc.map` (config opcode 61, readable
#                           since 2026-08-02) â and holds the tree to what each
#                           file states about each of the reference's 53 npc and
#                           91 loc categories: a minted name whose
#                           members no longer agree on an id, and â the one that
#                           matters â a name held back for a human that got
#                           minted anyway. `black_demon`'s members all read 275
#                           and 275 is the *demon* category; minting it gives 33
#                           lesser and greater demons the black demon's drops.
#   port_constant_diff      the same bar for `.constant`, which the two above are
#   --check                 structurally blind to: a constant names nothing in any
#                           pack, so it has nothing to fail to resolve. 14 of the
#                           111 constants both trees spell agree on the name and
#                           disagree on the number (Â§9 step 3a); this holds the
#                           tree to `port/constants.map`'s statement about each.
#   port_config_diff        and the same bar for the five namespaces whose ids
#   --check                 are *ours* â param, struct, enum, dbtable, dbrow
#                           (Â§9 step 3c). Those resolve against nothing in the
#                           cache by design, so the name gate is blind to them
#                           too; what `port/configs.map` states instead is what
#                           this tree does with each of the reference's 1,619
#                           blocks, and this fails when the tree and that
#                           statement drift. The row that matters most is
#                           `collision`: `music` is dbtable 44 here with fifteen
#                           columns starting `sortname` and four starting `name`
#                           there, and 195 LostCity dbrows name it.
#   port_vars_diff          and the same bar for `%name` (Â§9 step 3d / Â§7.5),
#   --check                 which is the one namespace where resolving is not
#                           evidence of anything: osrs239 kept the legacy
#                           `prayerN` labels on ids it reused, so `%prayer9`
#                           resolves â to the Clan Wars block. `port/vars.map`
#                           states what each of the reference's 357 `%name`
#                           references becomes here, and this fails on a new one,
#                           on a resolution that changed under a decision already
#                           made, and on a false friend this tree's own scripts
#                           have started to spell. The *mechanism* half is not
#                           here: sscompile refuses a whole-varp write to a
#                           carrier and the selftest asserts the engine made none.
#   port_names_diff         and the last of the six, for the namespaces where the
#   --check                 reference names a record this tree has no spelling for
#                           (Â§9 step 3e). Every one of those *does* fail loudly
#                           the moment a script naming it is ported, which is bar
#                           1 working â so what this checks is the other side: the
#                           524 rows of `port/names.map` claiming two records are
#                           the same thing, each with facts re-derived from both
#                           trees on every run. It fails on a new reference name
#                           with no row, on a target whose display/size/frames/
#                           model no longer agree, on a port-manifest id that
#                           stopped holding its record, and on two names claiming
#                           one target. `npc macro_bigfish` is why it exists:
#                           unique display, same vislevel, injective, no
#                           collision â and this tree's only 'Big Fish' is a
#                           Shadow-of-the-Storm troll.
#
# Folded into `test-content` rather than given its own top-level target, for the
# reason stated above it: a bar in a command nobody types is not covered. The
# name diff needs the LostCity checkout and says so and passes when it is absent
# â a bar that cannot run has not failed.
test-port: test-summoning-phase5b test-summoning-phase6 test-summoning-scroll-assets test-summoning-pet-guide-assets
	@echo "--- port: the name-resolution gate ---"
	@cd $(REPO_ROOT) && python3 tools/ss_unresolved.py \
		--sources $(TORIRSSERVER_CONTENT_DIR)/pack/$(OSRS_REV)/script.packsources \
		--content-root $(TORIRSSERVER_CONTENT_DIR) \
		--pack $(TORIRSSERVER_CONTENT_DIR)/pack/$(OSRS_REV) \
		--check
	@cd $(REPO_ROOT) && python3 tools/port_name_diff.py \
		--tree $(TORIRSSERVER_CONTENT_DIR) --check
	@cd $(REPO_ROOT) && python3 tools/port_constant_diff.py \
		--tree $(TORIRSSERVER_CONTENT_DIR) --check
	@cd $(REPO_ROOT) && python3 tools/port_category_crawl.py \
		--tree $(TORIRSSERVER_CONTENT_DIR) --check -v
	@cd $(REPO_ROOT) && python3 tools/port_config_diff.py \
		--tree $(TORIRSSERVER_CONTENT_DIR) --check -v
	@cd $(REPO_ROOT) && python3 tools/port_vars_diff.py --check
	@cd $(REPO_ROOT) && python3 tools/cs2_varp_audit.py --check
	@cd $(REPO_ROOT) && python3 tools/port_names_diff.py \
		--tree $(TORIRSSERVER_CONTENT_DIR) --check
	@cd $(REPO_ROOT) && python3 tools/port_droptables_check.py \
		--tree $(TORIRSSERVER_CONTENT_DIR) --check -v
	@cd $(REPO_ROOT) && python3 tools/port_summoning_ids.py \
		--tree $(TORIRSSERVER_CONTENT_DIR) --check
	@cd $(REPO_ROOT) && python3 tools/check_summoning_isolation.py \
		--tree $(TORIRSSERVER_CONTENT_DIR) --check

test-dbindex:
	@cd $(REPO_ROOT) && python3 tools/test_gen_dbindex.py

# The compiler's symbol table, against the register and the live tree.
#
# Exists because `pack/npc.pack` moving to `pack/osrs243/npc.pack` and three
# namespaces being renamed silently cost sscompile almost every symbol, and the
# stale `script.dat` on disk meant the server kept booting. The corpus tests run
# against a vendored LostCity tree and cannot see any of that.
test-ss-symbols: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ssc_symbols_test $(TORIMEM_SRCS) \
		serverscript/test/ssc_symbols_test.c $(SSC_SRCS)
	./$(OBJ_DIR)/ssc_symbols_test $(OBJ_DIR) $(TORIRSSERVER_CONTENT_DIR)

# The npc server-band codec, and its agreement with `fields/npc.ini`.
#
# The opcodes and widths live in the register alone and the codec is rscache's;
# the server holds only a binding of field name to struct member. The test holds
# those bindings to the tree's register both ways (the same ToriRSServer_ServerCheck
# the boot runs), round-trips every bound field, and pins presence: a stated 0 and
# a stated -1 survive, an unstated field keeps its seed, and nothing is omitted
# for being equal to a default.
# The binding tables' apply functions write into the engine's tables (shops,
# the db, obj requirements), so the codec test links the server core.
test-servercodec: $(OBJ_DIR) $(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/servercodec_test \
		torirsserver/test/torirs_server_servercodec_test.c $(PARAM_TEST_SRCS) \
		$(OBJ_DIR)/isaac.o $(OBJ_DIR)/rsa.o $(OBJ_DIR)/tommath.o \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o \
		$(OBJ_DIR)/rsprot_buf.o $(PLATFORM_STRIP_LDFLAGS) -lm
	@cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/servercodec_test $(TORIRSSERVER_CONTENT_DIR)

# LOC_ADD_CHANGE_V2's per-placement right-click menu, server writer against
# client reader.
#
# The slot index is offset-encoded (the wire byte is the zero-based slot; the
# codec's XFORM puts the one-based op number back on decode), and an off-by-one
# in either direction is silent: the packet still frames and the door still
# swings, the label just lands on the wrong row â or on a row the op mask hid,
# which reads as a door that cannot be clicked. Only a round trip catches it.
.PHONY: test-loc-ops-wire
test-loc-ops-wire: $(OBJ_DIR) $(RSPROT_TEST_DEPS) $(OBJ_DIR)/rsprot_packets_unity.o \
		$(OBJ_DIR)/jbase37.o $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -o $(OBJ_DIR)/loc_ops_wire_test $(TORIMEM_SRCS) \
		torirsserver/test/loc_ops_wire_test.c \
		$(TORIRSSERVER_WIRE_SRCS) torirsserver/torirs_server_loc_ops.c \
		torirsserver/torirs_server_interface_state.c torirsserver/torirs_server_mapkeys.c \
		net/wordpack.c \
		$(OBJ_DIR)/rsprot_packets_unity.o $(RSPROT_TEST_DEPS) \
		$(OBJ_DIR)/jbase37.o $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/loc_ops_wire_test

# Wide ids on the wire (docs/PACK_REVCONFIG.md, "Wide ids on the client"):
# every osrs243 wire (osrs243 and its derived revisions osrs243_<set>) against
# the client's codec for the same revision, both directions -- a narrow row is
# byte for byte osrs243's and refuses an id it cannot hold, a wide row carries
# ids above 65,535.
.PHONY: test-wide-ids-wire
test-wide-ids-wire: $(OBJ_DIR) $(RSPROT_TEST_DEPS) $(OBJ_DIR)/rsprot_packets_unity.o \
		$(OBJ_DIR)/jbase37.o $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o \
		$(OBJ_DIR)/xteas.o
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG $(RSPROT_INCLUDES) -o $(OBJ_DIR)/wide_ids_wire_test $(TORIMEM_SRCS) \
		torirsserver/test/wide_ids_wire_test.c \
		$(TORIRSSERVER_WIRE_SRCS) torirsserver/torirs_server_loc_ops.c \
		torirsserver/torirs_server_interface_state.c torirsserver/torirs_server_mapkeys.c \
		net/wordpack.c \
		$(OBJ_DIR)/rsprot_packets_unity.o $(RSPROT_TEST_DEPS) \
		$(OBJ_DIR)/jbase37.o $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o \
		$(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/wide_ids_wire_test

# The chatbox's two reports, as each revision's client writes them, on every wire
# the server has: BUG_REPORT's fields change places at almost every revision.
.PHONY: test-wire-report
test-wire-report: $(OBJ_DIR) $(RSPROT_TEST_DEPS) $(OBJ_DIR)/rsprot_packets_unity.o \
		$(OBJ_DIR)/jbase37.o $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o \
		$(OBJ_DIR)/xteas.o
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG $(RSPROT_INCLUDES) -o $(OBJ_DIR)/wire_report_test $(TORIMEM_SRCS) \
		torirsserver/test/wire_report_test.c \
		$(TORIRSSERVER_WIRE_SRCS) torirsserver/torirs_server_loc_ops.c \
		torirsserver/torirs_server_interface_state.c torirsserver/torirs_server_mapkeys.c \
		net/wordpack.c \
		$(OBJ_DIR)/rsprot_packets_unity.o $(RSPROT_TEST_DEPS) \
		$(OBJ_DIR)/jbase37.o $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o \
		$(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/wire_report_test

# The chatbox's reports in the world: kept, too soon, too many, empty, over the
# term (torirsserver/test/report_selftest.u.h).
# Boots from the live world's pair (make torirsserver-servcache-torirs).
.PHONY: test-server-report
test-server-report: torirsserver
	cd $(REPO_ROOT) && TORIRSSERVER_SELFTEST_REPORT_ONLY=1 TORIRSSERVER_REV=osrs243 \
		TORIRSSERVER_SERVER_CACHE=build/servcache/torirs/server TORIRSSERVER_CACHE=build/servcache/torirs/client \
		./src/$(OBJ_DIR)/torirsserver --selftest

# Two players in one world: the options on each other, Follow, and a trade with every
# item counted after every step (torirsserver/test/player_trade_selftest.u.h).
# TORIRSSERVER_SELFTEST_TRADE_SEED=<n> and _STEPS=<n> choose its random part.
.PHONY: test-server-trade
test-server-trade: torirsserver torirsserver-packs
	cd $(REPO_ROOT) && TORIRSSERVER_SELFTEST_TRADE_ONLY=1 TORIRSSERVER_REV=osrs243 \
		./src/$(OBJ_DIR)/torirsserver --selftest

# The Grand Exchange's offer slot goes out under the number of the body that is
# written, on every wire the server has.
.PHONY: test-wire-stockmarket-slot
test-wire-stockmarket-slot: $(OBJ_DIR) $(RSPROT_TEST_DEPS) $(OBJ_DIR)/rsprot_packets_unity.o \
		$(OBJ_DIR)/jbase37.o $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o \
		$(OBJ_DIR)/xteas.o
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG $(RSPROT_INCLUDES) -o $(OBJ_DIR)/wire_stockmarket_slot_test $(TORIMEM_SRCS) \
		torirsserver/test/wire_stockmarket_slot_test.c \
		$(TORIRSSERVER_WIRE_SRCS) torirsserver/torirs_server_loc_ops.c \
		torirsserver/torirs_server_interface_state.c torirsserver/torirs_server_mapkeys.c \
		net/wordpack.c \
		$(OBJ_DIR)/rsprot_packets_unity.o $(RSPROT_TEST_DEPS) \
		$(OBJ_DIR)/jbase37.o $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o \
		$(OBJ_DIR)/xteas.o -lm
	./$(OBJ_DIR)/wire_stockmarket_slot_test

test-content-register: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/content_register_test $(TORIMEM_SRCS) \
		content/test/content_register_test.c content/content_register.c $(INI_SRC)
	./$(OBJ_DIR)/content_register_test

# The full-key config text's two markers (`key=default` absent, `key=empty`
# present-empty, `\default` the escaped word), as content/content_value.h
# classifies them for every C reader. Header-only, so no link line to speak of.
.PHONY: test-content-value
test-content-value: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/content_value_test content/test/content_value_test.c
	./$(OBJ_DIR)/content_value_test

# content/content_name_index.h, the loader's name -> position index (enum
# symbols, .constant names), against the first-match scan it replaced.
# Header-only, like content_value.h.
.PHONY: test-content-name-index
test-content-name-index: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/content_name_index_test $(TORIMEM_SRCS) content/test/content_name_index_test.c
	./$(OBJ_DIR)/content_name_index_test

# The server hosted in-process: a real client subsystem and a real server joined
# by two byte buffers, no socket and no thread. Links the server core (no
# main()) against the client's net stack. If this hangs, the login handshake has
# gone back to blocking â see torirsserver/test/embed_test.c.
# net_out.c and the rs-family readers (RSProt's streams/) are here because the
# two-client half of the test drives the *client's* encoder for a ground click
# and the client's own readers for PLAYER_INFO and NPC_INFO â asserting on the
# server's own view of its stream would be asserting the encoder against itself.
#
# Nothing the client links through $(NET_CORE_OBJS) may be named here as well:
# a second copy in the same link is a duplicate-symbol failure (net/bitbuffer.c
# did exactly that, and the client's entity readers after it).
# This target had been unbuildable for that, which is worse
# than it sounds: it is the only test that asserts the two-peer zone replay (a
# door one client opens being open for a client that connects later), so the
# whole multi-client half of the zone work was going unverified with nothing
# saying so.
test-torirsserver-embed: $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o
	$(CC) $(CFLAGS) $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/ToriRSServer_EmbedTest \
		torirsserver/test/embed_test.c $(filter-out net/proto/proto_info.c,$(TORIRSSERVER_CORE_SRCS)) \
		net/net_out.c \
		$(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/ToriRSServer_EmbedTest

# The party link's framing (torirs_server_embed.h): torn frames, a 3 MB DATA
# frame byte-exact, frame order, a closed peer read as closed. Over a
# socketpair, no world booted -- the three-client run in test/raids/README.md
# ("A party run") is the end-to-end proof. Native POSIX only, like the link.
# And the lock step's own rules (raid seam21, "Lockstep, pinned"): SEAT's
# protocol version and k, a member running F frames per tick accepted and one
# running F-1 refused (at k=1 and k=10), and one TICK's digest read the same
# by two members and moved by a tile, a hitpoint or an npc.
.PHONY: test-embed-party-link
test-embed-party-link: $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o
	$(CC) $(CFLAGS) $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/ToriRSServer_EmbedPartyLinkTest \
		torirsserver/test/embed_party_link_test.c $(filter-out net/proto/proto_info.c,$(TORIRSSERVER_CORE_SRCS)) \
		net/net_out.c \
		$(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/ToriRSServer_EmbedPartyLinkTest

# Revision 239's login response states the local player's index, and it is the
# only statement of it. Two clients, so the index is allowed to be wrong: with
# one player "slot 1" is right by coincidence. Links the same way the embed test
# does and for the same reason -- the index is read by the CLIENT's own login
# machine, not by the server checking its own arithmetic.
test-torirsserver-login-index: $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o
	$(CC) $(CFLAGS) $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/ToriRSServer_LoginIndexTest \
		torirsserver/test/login_index_test.c $(filter-out net/proto/proto_info.c,$(TORIRSSERVER_CORE_SRCS)) \
		net/net_out.c \
		$(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/ToriRSServer_LoginIndexTest

# The login's answer is the first thing a session hears, whatever the save
# holds: a character aboard a boat, in an instance or in a house logs in fresh
# and by GAMERECONNECT through the real client login machine.
.PHONY: test-torirsserver-login-answer-first
test-torirsserver-login-answer-first: $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o
	$(CC) $(CFLAGS) $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/ToriRSServer_LoginAnswerFirstTest \
		torirsserver/test/login_answer_first_test.c $(filter-out net/proto/proto_info.c,$(TORIRSSERVER_CORE_SRCS)) \
		net/net_out.c \
		$(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/ToriRSServer_LoginAnswerFirstTest

# The server revconfig (torirs_server_revconfig.h): its parser, the boot's
# pack-revconfig check, and the login CRC check it turns on (game updated).
.PHONY: test-torirsserver-revconfig
test-torirsserver-revconfig: $(OBJ_DIR)
	$(MAKE) $(SERVER_TEST_CORE)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/ToriRSServer_RevconfigTest \
		torirsserver/test/server_revconfig_test.c net/net_out.c \
		$(SERVER_TEST_CORE_LINK) -lm $(JS5_SOCKET_LIBS)
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/ToriRSServer_RevconfigTest

# Revision 239 GAMERECONNECT: a reload hands the character back in the slot the
# client holds, only to the session's own key, and never seats a second copy.
test-torirsserver-reconnect-claim: $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o
	$(CC) $(CFLAGS) $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/ToriRSServer_ReconnectClaimTest \
		torirsserver/test/reconnect_claim_test.c $(filter-out net/proto/proto_info.c,$(TORIRSSERVER_CORE_SRCS)) \
		net/net_out.c \
		$(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/ToriRSServer_ReconnectClaimTest

# The socket host keeps a player whose link went in the world, and a reconnect
# re-attaches it instead of reloading it from the save; a reloaded page (a
# fresh boot with a resume key) still gets a whole login. The real server
# binary on a loopback port against the real client login machine over TCP.
.PHONY: test-torirsserver-host-reattach
test-torirsserver-host-reattach: $(TORIRSSERVER_BIN) $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o
	$(CC) $(CFLAGS) $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/ToriRSServer_HostReattachTest \
		torirsserver/test/host_reattach_test.c $(filter-out net/proto/proto_info.c,$(TORIRSSERVER_CORE_SRCS)) \
		net/net_out.c \
		$(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/ToriRSServer_HostReattachTest ./src/$(TORIRSSERVER_BIN) ./src/$(OBJ_DIR)

# Who a GAMERECONNECT gives a character to: the web login it was played under,
# behind the sign-in gate; a seed that is the system's random bytes, where only
# passwords are checked (torirs_server_session_key.h). The rule alone, then the
# real server binary on a loopback port, with a gate and without.
.PHONY: test-torirsserver-session-key
test-torirsserver-session-key: $(TORIRSSERVER_BIN) $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o
	$(CC) $(CFLAGS) -UNDEBUG $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/ToriRSServer_SessionKeyTest \
		torirsserver/test/session_key_test.c $(filter-out net/proto/proto_info.c,$(TORIRSSERVER_CORE_SRCS)) \
		net/net_out.c \
		$(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/ToriRSServer_SessionKeyTest ./src/$(TORIRSSERVER_BIN) ./src/$(OBJ_DIR)

# Passwords (torirs_server_auth.h): PBKDF2-HMAC-SHA256 against published
# vectors, then logins through the real client login machine -- a first login
# sets the password, a wrong one is refused with response 3 and does not take
# over the session playing, development mode lets anything in.
test-torirsserver-login-password: $(OBJ_DIR) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o $(SERVERS_SQLITE_OBJ)
	$(CC) $(CFLAGS) $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/ToriRSServer_LoginPasswordTest $(TORIMEM_SRCS) \
		torirsserver/test/login_password_test.c $(filter-out net/proto/proto_info.c,$(TORIRSSERVER_CORE_SRCS)) \
		net/net_out.c hiscoresserver/hiscores_db.c hiscoresserver/hiscores_proto.c \
		hiscoresserver/hiscores_server.c websiteserver/website_users_db.c \
		$(SERVICE_SRCS) torirsserver/torirs_server_history.c \
		torirsserver/torirs_server_hiscoreslink.c platform/platform_x_http.c platform/sockstream.c \
		platform/platform_mdns.c \
		$(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o -lm $(SERVERS_SQLITE_OBJ) $(JS5_SOCKET_LIBS)
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/ToriRSServer_LoginPasswordTest

# mDNS response parser: name compression (including a pointer chain and a
# self-referential one), truncation, out-of-range RDLENGTH, reserved label
# types, and the `.local` suffix classifier. No socket -- every packet is built
# by hand, because a cooperating responder never sends the malformed ones and
# those are exactly the cases that would read out of bounds.
test-mdns: $(OBJ_DIR)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/mdns_parse_test platform/test/mdns_parse_test.c
	./$(OBJ_DIR)/mdns_parse_test

# WebSocket frame codec: mask/deframe/ping/incomplete/back-to-back, no socket.
test-ws-frame: $(OBJ_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/platform -o $(OBJ_DIR)/ws_frame_test \
		platform/net_transport_ws_frame.c platform/test/ws_frame_test.c
	./$(OBJ_DIR)/ws_frame_test

# Boot-manifest loader: parse a fixture, assert field values + relative-path
# joining + CLI-override composition against a stub AppConfig.
test-bootmanifest: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/bootmanifest -o $(OBJ_DIR)/bootmanifest_test $(TORIMEM_SRCS) \
		bootmanifest/bootmanifest.c executor_config.c features/features.c \
		ui/torirs_chrome_exec_kind.c input/torirs_keymap.c $(INI_SRC) \
		bootmanifest/test/bootmanifest_test.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	./$(OBJ_DIR)/bootmanifest_test

# Every boot manifest in manifests/ and every launcher profile in profiles/
# resolves its client revconfig (docs/PACK_REVCONFIG.md, phase 8): loaded with
# the real manifest loader (which refuses the pre-phase-8 keys and names), each
# named client_revconfig*.ini opened and read as the client reads it.
.PHONY: check-client-revconfig
check-client-revconfig: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/bootmanifest -I$(SRC_DIR)/revconfig -o $(OBJ_DIR)/client_revconfig_check \
		$(TORIMEM_SRCS) bootmanifest/bootmanifest.c executor_config.c features/features.c \
		ui/torirs_chrome_exec_kind.c input/torirs_keymap.c $(INI_SRC) \
		revconfig/revconfig.c revconfig/revconfig_load.c revconfig/revconfig_refs.c \
		revconfig/revconfig_profile.c ui/torirs_chrome_inkwell.c \
		bootmanifest/test/client_revconfig_check.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	cd $(REPO_ROOT) && $(SRC_DIR)/$(OBJ_DIR)/client_revconfig_check manifests/*.ini profiles/*.ini
	cd $(REPO_ROOT) && TORIRS_LOW_MEMORY=1 $(SRC_DIR)/$(OBJ_DIR)/client_revconfig_check manifests/*.ini
	cd $(REPO_ROOT) && python3 tools/check_client_revconfig_twins.py
	cd $(REPO_ROOT) && python3 tools/check_lowmemory_blocks.py
	cd $(REPO_ROOT) && python3 tools/test_check_lowmemory_blocks.py

# Every game agent verb called with no arguments on a client in a world: an
# absent optional argument is the verb's case to answer, never a NULL handed to
# a helper that asserts it (npcs once segfaulted the release client that way).
# The client dials the tree's standalone server on a free port, private saves.
.PHONY: test-agent-game-verbs
test-agent-game-verbs: all torirsserver torirsserver-scripts torirsserver-servpack
	cd $(REPO_ROOT) && python3 tools/agent/test_game_verbs.py --exe src/$(TARGET) \
		--server src/$(OBJ_DIR)/torirsserver

# Agent verbs against a slow editor server (tools/agent/test_verb_waits.py):
# each verb's effect lands exactly once (History rows, unsaved counts, the
# files a Save writes, byte for byte), Make copy and Add trigger as the first
# verb after start, and wait until=settled. The real client, headless (SDL's
# dummy video driver), on its own content tree (a git worktree of
# OSRS-Content), every editor-server request delayed VERB_WAITS_DELAY_MS.
# Slow: the checkout and a few minutes of verbs.
VERB_WAITS_DELAY_MS ?= 1500
VERB_WAITS_LOOPS ?= 3
.PHONY: test-verb-waits
test-verb-waits: all torirsmaped
	cd $(REPO_ROOT) && TORIRS_MAPED_BINARY=$(abspath $(OBJ_DIR))/torirsmaped$(PLATFORM_EXE_SUFFIX) \
		python3 tools/agent/test_verb_waits.py --exe src/$(TARGET) --delay-ms $(VERB_WAITS_DELAY_MS) \
		--loops $(VERB_WAITS_LOOPS)

# Half-shared placements: the seam hide one placement performs must not reach
# its siblings through the borrowed face arrays.
test-shared-model: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/shared_model_test 		$(TORIDRAW_DIR)/toridraw_shared_model_test.c $(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/shared_model_test

# Actor vs scene model-light regimes (toridraw profiles + LightSetProfiles).
test-light-model: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/light_model_test \
		$(TORIDRAW_DIR)/toridraw_light_model_test.c $(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/light_model_test

# A chat head's vertices are drawn at the whole-pixel positions its faces were
# sorted and culled by, on every GPU renderer.
test-widget-model-place: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/widget_model_place_test \
		$(TORIDRAW_DIR)/toridraw_widget_model_place_test.c $(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/widget_model_place_test

# ToriDraw_SceneElementApplyAnimation skips a pose the model already holds;
# every mutator that can change a pose must force a re-pose.
test-scene-anim-skip: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/scene_anim_skip_test \
		$(TORIDRAW_DIR)/toridraw_scene_anim_skip_test.c $(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/scene_anim_skip_test

# The dual-core GLES2 lane's model stage on a scratch view of the scene
# against the same stage on the scene itself: parity, bench independence,
# the depth path's sort gate, arena exhaustion, view sync. GL-free.
test-gles2-dualcore-stage: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/gles2_dualcore_stage_test $(TORIMEM_SRCS) \
		platform/platform_androidarmv7_renderer_opengles2_dualcore_stage.c \
		platform/test/gles2_dualcore_stage_test.c $(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/gles2_dualcore_stage_test
	# Again with every model past the bitonic limit: the radix sort path, which
	# the concurrent case exists for (its tables must not be shared).
	TORIDRAW_SORT_BITONIC_MAX=4 ./$(OBJ_DIR)/gles2_dualcore_stage_test

# DynamicObject sequence termination: frameStep governs the final location pose.
test-animation-object-step: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS)
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/animation_object_step_test \
		$(TORIDRAW_DIR)/toridraw_animation_test.c $(TORIDRAW_UNITY_LINK_OBJS)
	./$(OBJ_DIR)/animation_object_step_test

# Public scene scratch-capacity profile contract and independent SMALL/lazy
# texture behavior.
# --- the small-client surface -------------------------------------------
#
# toridraw_mini.h / toridraw_arena.h: a model drawn into a buffer out of
# memory the caller owns. See 3rd/toridraw/MINI.md.
#
# Built against toridraw_unity.o ALONE, with -I$(TORIDRAW_DIR) and nothing
# else -- that is the claim the unity build's header makes and this recipe is
# what holds it to it. Adding a -I here to make a link work means the claim
# has been broken, not that the recipe needs fixing.
#
# The --wrap flags are what make the zero-allocation check mean anything: the
# test counts every malloc/calloc/realloc the library reaches for while
# drawing, and holds it to zero. Apple's ld64 has no --wrap: there the test
# counts through the allocator every ToriDraw allocation goes through
# (toridraw_alloc.h) instead.
ifeq ($(shell uname -s),Darwin)
TORIDRAW_MINI_WRAP_LDFLAGS =
TORIDRAW_MINI_WRAP_CFLAGS =
else
TORIDRAW_MINI_WRAP_LDFLAGS = -Wl,--wrap=malloc -Wl,--wrap=calloc \
	-Wl,--wrap=realloc -Wl,--wrap=free
TORIDRAW_MINI_WRAP_CFLAGS = -DTORIDRAW_MINI_TEST_WRAP_MALLOC
endif

# -fno-lto, and the four -fno-builtin-*, are load-bearing rather than tidy.
#
# `--wrap` rewrites an UNDEFINED reference at link time. Under -flto the
# plugin resolves those before the wrap runs, so the library's own
# allocations stop being counted -- and the test then reports zero for the
# best possible reason and the worst possible one, indistinguishably. The
# builtins matter for the same reason from the other end: GCC recognises a
# malloc whose result is freed on the same path and simply removes the pair,
# which is what made the first two attempts to make this test FAIL appear to
# pass.
#
# So this test builds its own object rather than sharing the lane's.
TORIDRAW_MINI_TEST_CFLAGS = -fno-lto -fno-builtin-malloc -fno-builtin-calloc \
	-fno-builtin-realloc -fno-builtin-free

$(OBJ_DIR)/toridraw_unity_nolto.o: $(TORIDRAW_UNITY_SRC) | $(OBJ_DIR)
	$(CC) $(TORIDRAW_CFLAGS) $(TORIDRAW_MINI_TEST_CFLAGS) -w -c $< -o $@

# toridraw_model_sprite.c is not in the unity, and the parity check needs it:
# ToriDraw_SpriteNewFromModelRaster is the independent spelling of the same
# reference pose the mini API reproduces.
$(OBJ_DIR)/toridraw_model_sprite_nolto.o: \
		$(TORIDRAW_DIR)/toridraw_model_sprite.c | $(OBJ_DIR)
	$(CC) $(TORIDRAW_CFLAGS) $(TORIDRAW_MINI_TEST_CFLAGS) -w -c $< -o $@

$(OBJ_DIR)/toridraw_model_sprite_nolto_altfmt.o: \
		$(TORIDRAW_DIR)/toridraw_model_sprite.c | $(OBJ_DIR)
	$(CC) $(TORIDRAW_ALTFMT_CFLAGS) $(TORIDRAW_MINI_TEST_CFLAGS) -w -c $< -o $@

$(OBJ_DIR)/toridraw_unity_nolto_altfmt.o: $(TORIDRAW_UNITY_SRC) | $(OBJ_DIR)
	$(CC) $(TORIDRAW_ALTFMT_CFLAGS) $(TORIDRAW_MINI_TEST_CFLAGS) -w -c $< -o $@

# Compiled to an object first, then linked WITHOUT -fno-lto: the flag belongs
# on the compiles (so nothing is folded away and the wrap has real references
# to rewrite), and passing it to the link as well drops the LTO plugin, which
# this lane's sidecar objects need.
$(OBJ_DIR)/toridraw_mini_test.o: $(TORIDRAW_DIR)/toridraw_mini_test.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) $(TORIDRAW_MINI_TEST_CFLAGS) \
		$(TORIDRAW_MINI_WRAP_CFLAGS) -I$(TORIDRAW_DIR) -c $< -o $@

test-toridraw-mini: $(OBJ_DIR) $(OBJ_DIR)/toridraw_mini_test.o \
		$(OBJ_DIR)/toridraw_unity_nolto.o $(OBJ_DIR)/toridraw_model_sprite_nolto.o \
		$(TORIDRAW_UNITY_SIDECAR_OBJS)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/toridraw_mini_test \
		$(OBJ_DIR)/toridraw_mini_test.o $(OBJ_DIR)/toridraw_unity_nolto.o $(OBJ_DIR)/toridraw_model_sprite_nolto.o \
		$(TORIDRAW_UNITY_SIDECAR_OBJS) \
		$(TORIDRAW_MINI_WRAP_LDFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS)
	./$(OBJ_DIR)/toridraw_mini_test

# The same, at the 16-bit format the small clients actually run. A separate
# target rather than a variable, because the point is that BOTH are built.
test-toridraw-mini-16bpp: $(OBJ_DIR) $(OBJ_DIR)/toridraw_unity_nolto_altfmt.o \
		$(OBJ_DIR)/toridraw_model_sprite_nolto_altfmt.o $(TORIDRAW_PROJECTION_ASM_OBJ)
	$(CC) $(CFLAGS) $(TORIDRAW_MINI_TEST_CFLAGS) \
		-DTORIDRAW_PIXEL_FORMAT=$(TORIDRAW_ALT_FORMAT) \
		$(TORIDRAW_MINI_WRAP_CFLAGS) -I$(TORIDRAW_DIR) \
		-o $(OBJ_DIR)/toridraw_mini_test_altfmt \
		$(TORIDRAW_DIR)/toridraw_mini_test.c \
		$(OBJ_DIR)/toridraw_unity_nolto_altfmt.o $(OBJ_DIR)/toridraw_model_sprite_nolto_altfmt.o \
		$(TORIDRAW_PROJECTION_ASM_OBJ) $(TORIDRAW_MINI_WRAP_LDFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS)
	./$(OBJ_DIR)/toridraw_mini_test_altfmt

# --- the RSCache adaptor -------------------------------------------------
#
# 3rd/toridraw_rscache is its own library: it depends on ToriDraw and RSCache
# and nothing depends on it. Compiled here from its own unity file with its
# own three include paths, exactly as the README tells an outside project to.
TORIDRAW_RSCACHE_DIR := $(REPO_ROOT)/3rd/toridraw_rscache
# RSCache's own link set, spelled out as the other rscache-linking targets in
# this file spell it (test-io-wire and friends).
TORIDRAW_RSCACHE_LINK_OBJS = $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
	$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
TORIDRAW_RSCACHE_CFLAGS = -I$(TORIDRAW_RSCACHE_DIR)/include -I$(TORIDRAW_DIR) \
	-I$(RSCACHE_DIR)/include -I$(RSCACHE_DIR)/src

$(OBJ_DIR)/toridraw_rscache_unity.o: \
		$(TORIDRAW_RSCACHE_DIR)/toridraw_rscache_unity.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) $(TORIDRAW_RSCACHE_CFLAGS) -w -c $< -o $@

test-toridraw-rscache: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_rscache_unity.o $(TORIDRAW_RSCACHE_LINK_OBJS)
	$(CC) $(CFLAGS) $(TORIDRAW_RSCACHE_CFLAGS) \
		-o $(OBJ_DIR)/toridraw_rscache_test \
		$(TORIDRAW_RSCACHE_DIR)/toridraw_rscache_test.c \
		$(OBJ_DIR)/toridraw_rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) \
		$(TORIDRAW_RSCACHE_LINK_OBJS) -lm $(PLATFORM_STRIP_LDFLAGS)
	./$(OBJ_DIR)/toridraw_rscache_test

# The worked example: a model blob in, a PPM out, one static arena.
toridraw-model-to-ppm: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/toridraw_rscache_unity.o $(TORIDRAW_RSCACHE_LINK_OBJS)
	$(CC) $(CFLAGS) $(TORIDRAW_RSCACHE_CFLAGS) \
		-o $(OBJ_DIR)/model_to_ppm$(PLATFORM_EXE_SUFFIX) \
		$(TORIDRAW_RSCACHE_DIR)/examples/model_to_ppm.c \
		$(OBJ_DIR)/toridraw_rscache_unity.o $(TORIDRAW_UNITY_LINK_OBJS) \
		$(TORIDRAW_RSCACHE_LINK_OBJS) -lm $(PLATFORM_STRIP_LDFLAGS)

# --- precomputed tables ---------------------------------------------------
#
# Turns the 193 KB of lookup tables ToriDraw_Init builds into `const` arrays a
# linker script can put in ROM. The generator is built with the SAME pixel
# format as the target, because the palette's element is toripixel_t.
#
# Not wired into any lane's build: which format a target wants and where its
# .rodata goes are the target's decisions. This target is how you get the file.
TORIDRAW_TABLES_FORMAT ?= TORIDRAW_PF_RGB565

toridraw-tables-gen: $(OBJ_DIR)
	$(CC) $(CFLAGS) -DTORIDRAW_PIXEL_FORMAT=$(TORIDRAW_TABLES_FORMAT) \
		-I$(TORIDRAW_DIR) -w \
		-o $(OBJ_DIR)/toridraw_tables_gen$(PLATFORM_EXE_SUFFIX) \
		$(TORIDRAW_DIR)/tools/toridraw_tables_gen.c -lm
	./$(OBJ_DIR)/toridraw_tables_gen$(PLATFORM_EXE_SUFFIX) \
		> $(OBJ_DIR)/toridraw_tables_precomputed.c
	@echo 'wrote $(OBJ_DIR)/toridraw_tables_precomputed.c'

# That the precomputed unit and the runtime builders agree, and that the
# resulting library still draws. A generated table that is subtly wrong does
# not fail -- it looks slightly wrong on the target and nowhere else -- so the
# check is that the SAME test passes against both.
test-toridraw-tables-precomputed: toridraw-tables-gen
	$(CC) $(CFLAGS) -DTORIDRAW_PIXEL_FORMAT=$(TORIDRAW_TABLES_FORMAT) \
		-DTORIDRAW_TABLES_PRECOMPUTED -I$(TORIDRAW_DIR) -w \
		-c $(TORIDRAW_UNITY_SRC) -o $(OBJ_DIR)/toridraw_unity_precomputed.o
	$(CC) $(CFLAGS) -DTORIDRAW_PIXEL_FORMAT=$(TORIDRAW_TABLES_FORMAT) \
		-DTORIDRAW_TABLES_PRECOMPUTED -I$(TORIDRAW_DIR) -w \
		-c $(OBJ_DIR)/toridraw_tables_precomputed.c \
		-o $(OBJ_DIR)/toridraw_tables_precomputed.o
	$(CC) $(CFLAGS) -DTORIDRAW_PIXEL_FORMAT=$(TORIDRAW_TABLES_FORMAT) \
		-DTORIDRAW_TABLES_PRECOMPUTED -I$(TORIDRAW_DIR) -w \
		-c $(TORIDRAW_DIR)/toridraw_model_sprite.c \
		-o $(OBJ_DIR)/toridraw_model_sprite_precomputed.o
	$(CC) $(CFLAGS) -DTORIDRAW_PIXEL_FORMAT=$(TORIDRAW_TABLES_FORMAT) \
		-I$(TORIDRAW_DIR) -o $(OBJ_DIR)/toridraw_mini_test_precomputed \
		$(TORIDRAW_DIR)/toridraw_mini_test.c \
		$(OBJ_DIR)/toridraw_unity_precomputed.o \
		$(OBJ_DIR)/toridraw_model_sprite_precomputed.o \
		$(OBJ_DIR)/toridraw_tables_precomputed.o -lm $(PLATFORM_STRIP_LDFLAGS)
	./$(OBJ_DIR)/toridraw_mini_test_precomputed

test-toridraw-small: test-toridraw-mini test-toridraw-mini-16bpp \
		test-toridraw-rscache test-toridraw-tables-precomputed
	@echo 'small-client surface: all checks passed'
test-scene-profiles: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/scene_profile_test \
		$(TORIDRAW_DIR)/toridraw_scene_profile_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/scene_profile_test

# The NEON presorted-run kernels against the C per-face kernels, all eight
# doors. The default arm is the reciprocal one (a triangle/pixel ppm budget,
# as the i686 ladder is scored); NEON_TRI_ASM_FLAGS=-DTORIDRAW_EDGE_IDIV
# assembles the exact-divide lane, under which the test demands zero -- that
# is what separates a regression in the walk from the approximation in the
# slope, and BOTH kernels are held to it.
# Scores whichever encoding the gate picked: aarch64 on Apple arm64 and
# Android arm64-v8a, aarch32 on Android armeabi-v7a.
# The test includes the unity source itself (it reaches the static C
# kernels), so it links the three asm objects alone, not the unity object.
#
# HOW IT IS RUN. A cross-compiled lane cannot execute on the build host, and a
# target that quietly skipped the run would report a pass nothing observed --
# so the Android lanes push to an attached device and run there, and say so
# loudly if there is none. ANDROID_SERIAL picks one when several are attached.
# adb shell on an older device does not propagate an exit status, hence the
# RC= marker rather than trusting adb's own.
ifeq ($(PLATFORM),android)
ADB := adb $(if $(ANDROID_SERIAL),-s $(ANDROID_SERIAL),)
define NEON_TEST_RUN
	@$(ADB) get-state >/dev/null 2>&1 || { \
		echo "test-presorted-neon: built for $(ANDROID_ABI), but no adb device is attached."; \
		echo "  The kernels cannot run on the build host. Attach a device (or set"; \
		echo "  ANDROID_SERIAL) and re-run; nothing was scored."; \
		exit 1; }
	$(ADB) push $(1) /data/local/tmp/presorted_neon_test >/dev/null
	@$(ADB) shell "chmod 755 /data/local/tmp/presorted_neon_test && \
		/data/local/tmp/presorted_neon_test; echo RC=\$$?" 2>&1 \
		| grep -v -i "warning: linker" | tee $(1).log
	@grep -q "RC=0" $(1).log || { echo "test-presorted-neon: FAILED on device"; exit 1; }
endef
else
define NEON_TEST_RUN
	./$(1)
endef
endif

test-presorted-neon: $(OBJ_DIR) $(NEON_TRI_ASM_OBJS)
ifeq ($(NEON_TRI_ASM_OBJS),)
	@echo "test-presorted-neon: no kernel for PLATFORM=$(PLATFORM) ABI=$(ANDROID_ABI) -- nothing to score"
else
	$(CC) -std=c11 -O2 -g -Wall -Wno-unused-parameter -Wno-unused-function \
		-Wno-unused-but-set-variable $(PLATFORM_BASE_CFLAGS) $(NEON_TRI_ASM_CFLAGS) \
		$(NEON_TRI_ASM_FLAGS) -I$(TORIDRAW_DIR) -I$(BMP_DIR) \
		-o $(OBJ_DIR)/presorted_neon_test \
		$(TORIDRAW_DIR)/toridraw_presorted_neon_test.c $(NEON_TRI_ASM_OBJS) -lm
	$(call NEON_TEST_RUN,$(OBJ_DIR)/presorted_neon_test)
endif

# --- the Xtensa lane, as far as a host can take it -------------------------
#
# tri.flat.presorted.rgb565.xtensa.S ASSEMBLES. That is the whole claim, and it is worth
# a target because the file is reached by no other build on this machine and
# would rot silently otherwise: a stray register name or a frame offset off
# the grammar is caught here rather than by someone flashing a part.
#
# It is NOT a test and must not be described as one -- the assembler does not
# police the ISA's zero-overhead-loop restrictions, and it accepts a loop
# ending in a branch, which is architecturally illegal. The proof runs on the
# device: 3rd/toridraw/test/xtensa, an ESP-IDF app that scores both doors
# against the same C references. Nothing a host does substitutes for it.
#
# Skips rather than fails without an ESP toolchain. This is the one lane whose
# compiler is not a normal cross-compiler to have lying around.
XTENSA_AS := $(shell command -v xtensa-esp32s3-elf-gcc 2>/dev/null)

.PHONY: check-xtensa-asm
check-xtensa-asm:
ifeq ($(XTENSA_AS),)
	@echo "check-xtensa-asm: no xtensa-esp32s3-elf-gcc on PATH -- skipped"
else
	@mkdir -p $(OBJ_DIR)
	$(XTENSA_AS) -mlongcalls -mtext-section-literals -I$(TORIDRAW_DIR) \
		-c -x assembler-with-cpp \
		$(TORIDRAW_DIR)/impl/raster/asm/tri.flat.presorted.rgb565.xtensa.S \
		-o $(OBJ_DIR)/tri_flat_rgb565_xtensa.o
	$(XTENSA_AS) -mlongcalls -mtext-section-literals -I$(TORIDRAW_DIR) \
		-DTORIDRAW_XTENSA_NO_PIE=1 -c -x assembler-with-cpp \
		$(TORIDRAW_DIR)/impl/raster/asm/tri.flat.presorted.rgb565.xtensa.S \
		-o $(OBJ_DIR)/tri_flat_rgb565_xtensa_nopie.o
	@echo "check-xtensa-asm: both fills assemble"
endif

# The bitonic+radix face sort (SIMD cull + bitonic/radix) against the bucket
# sort it replaces: order for order, across clip candidates, priorities, the
# radix threshold and tail faces. Runs on every lane; the SIMD body has a
# scalar twin, so a lane without NEON still has the sort to hold to the
# reference -- there it is the radix half alone, and the kernel says so.
# How much of a projection call is fixed per MODEL rather than per vertex.
# 59% of projections are four-vertex terrain tiles, where the 4-wide loop runs
# once and everything around it is amortised over nothing -- so this is what
# says whether a frame-start terrain arena is worth building at all.
# How far outside a triangle's vertices the raster paints. The number it
# prints is the padding a cull box derived from projected vertices needs, and
# the test is what keeps that number true when a kernel changes.
test-raster-overshoot: $(OBJ_DIR)
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/raster_overshoot_test \
		$(TORIDRAW_DIR)/toridraw_raster_overshoot_test.c
	./$(OBJ_DIR)/raster_overshoot_test
test-proj-model-bench: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/proj_model_bench \
		$(TORIDRAW_DIR)/toridraw_proj_model_bench.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/proj_model_bench

test-face-sort-bitonic-radix: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/face_sort_bitonic_radix_test \
		$(TORIDRAW_DIR)/toridraw_face_sort_bitonic_radix_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/face_sort_bitonic_radix_test

# Depth-tested raster family: a model tagged TORIDRAW_MODEL_FLAG_ZBUFFER
# resolves its own faces per pixel, the result does not depend on face order,
# and the buffer is reset per model so nothing leaks between them.
test-zbuffer: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/zbuffer_test \
		$(TORIDRAW_DIR)/toridraw_zbuffer_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/zbuffer_test

# The rev-241 depth-buffered renderer (the zbuffered_osrs tables): its
# rasterizer against hashes the client's own class162 produced
# (tools/zbuf_osrs_oracle), and its face walk through the real tables.
test-zbuf-osrs: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/zbuf_osrs_test \
		$(TORIDRAW_DIR)/toridraw_zbuf_osrs_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/zbuf_osrs_test

# The ToriRS -> ToriDraw adaptor must not forward decode flags into the render
# flag word: the two `flags` bytes are different namespaces, and bit 0 on the
# ToriDraw side is TORIDRAW_MODEL_FLAG_ZBUFFER, which drops face priorities.
test-model-render-flags: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/model_render_flags_test $(TORIMEM_SRCS) \
		engine/test/model_render_flags_test.c engine/toridraw_model_from_torirs.c \
		engine/torirs_types.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/model_render_flags_test

# TORIDRAW_MODEL_FLAG_AFFINE_TEXTURES reaches the raster: a model carrying it
# draws exactly what the camera's texture_affine draws, and not what the
# perspective walk draws. Run on both arms of the batcher where the lane has
# run kernels (the second run forces the per-face C path); a lane without
# them takes the per-face path both times.
test-affine-flag: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/affine_flag_test \
		$(TORIDRAW_DIR)/toridraw_affine_flag_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/affine_flag_test
	TORIDRAW_RASTER_BATCH=0 ./$(OBJ_DIR)/affine_flag_test

# The tile decoder sets that flag on exactly the textured tiles.
test-terrain-affine-flag: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/terrain_affine_flag_test $(TORIMEM_SRCS) \
		engine/test/terrain_affine_flag_test.c engine/world_builder/world_decode_tile.c \
		$(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/terrain_affine_flag_test

# Client-TS near-plane parity: sentinel faces bypass the meaningless pre-clip
# winding, then the clipped polygon receives the real front-face test.
# bmp.o: ToriDraw_SpriteWriteBmpFile is in the unity, so every target that links
# it needs bmp_write_file. Without it these two fail to LINK, which reads as a
# failing test rather than a missing object.
# The screen box ToriDraw_Project leaves in scene->aabb, against one computed
# straight from the projected vertices: exercises the AArch64 kernel's
# in-register accumulation (and its tail hand-off) where that lane is built,
# and the C sweep everywhere else. Sizes 1..390, yaw and no-yaw, textured and
# not, and a camera-straddling placement for the clipping family.

# The two stock projection kernels against each other, vertex for vertex. They
# differ only in the two perspective vtable slots, so a divergence means the
# prepared-camera kernel and the portable ladder are not interchangeable --
# which is the whole premise of making them selectable.
test-projection-kernel: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/projection_kernel_test \
		$(TORIDRAW_DIR)/toridraw_projection_kernel_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/projection_kernel_test

test-projected-bound: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/projected_bound_test \
		$(TORIDRAW_DIR)/toridraw_projected_bound_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/projected_bound_test

test-near-clip: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/near_clip_test \
		$(TORIDRAW_DIR)/toridraw_near_clip_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/near_clip_test


# The kernel TABLE matrix: the agreements BETWEEN the three stages.
#
# Every other kernel target here holds one seam. This one renders a fixture
# built to make face order matter -- overlapping triangles at descending
# depths, all four SD classes, translucency -- through every prebaked table x
# {bucket,bitonic_radix} x batch{0,1}, and hashes the frame.
#
# Within a table the hash must not move: which sort ran and whether the run
# doors were armed are speed decisions. Across rasterisers it must move, or
# the matrix is agreeing about a blank screen. Nothing is pinned to a golden
# constant -- the goldens come from the first arm of the same run, so a
# legitimate kernel change stays green and a change that moves one arm and
# not its twin does not.
test-kernel-matrix: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o
	$(CC) $(CFLAGS) -lm $(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/kernel_matrix_test \
		$(TORIDRAW_DIR)/toridraw_kernel_matrix_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o
	./$(OBJ_DIR)/kernel_matrix_test

# The frame slot (toridraw_frame_kernel.h): every table names one, and random frames
# come out of `reverse`, `bands` and `sheets`, on one to five threads, as they do of
# one model after another. FRAME_KERNEL_TEST_ARGS="<frames> <seed>" for more.
FRAME_KERNEL_TEST_ARGS ?= 60
.PHONY: test-frame-kernel
test-frame-kernel: $(OBJ_DIR) $(TORIDRAW_UNITY_LINK_OBJS) $(OBJ_DIR)/bmp.o $(ASAN_DYLD_SHIM)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) $(filter -fsanitize=%,$(LDFLAGS)) \
		$(PLATFORM_STRIP_LDFLAGS) -o $(OBJ_DIR)/frame_kernel_test \
		$(TORIDRAW_DIR)/toridraw_frame_kernel_test.c $(TORIDRAW_UNITY_LINK_OBJS) \
		$(OBJ_DIR)/bmp.o $(ASAN_COMPAT_SRC) -lm -lpthread
	$(RASTER_KERNEL_TEST_ENV) ./$(OBJ_DIR)/frame_kernel_test $(FRAME_KERNEL_TEST_ARGS)

# Which kernel is fastest here: every one, on every ISA this machine can run.
# It builds its own copies of the library, one per ISA, so it shares nothing
# with this Makefile's objects. See 3rd/toridraw/bench/toribench/README.md.
TORIBENCH_DIR := $(TORIDRAW_DIR)/bench/toribench
.PHONY: bench-toridraw bench-toridraw-full bench-toridraw-window check-bench-toridraw
bench-toridraw:
	$(MAKE) -C $(TORIBENCH_DIR) run
bench-toridraw-full:
	$(MAKE) -C $(TORIBENCH_DIR) full
bench-toridraw-window:
	$(MAKE) -C $(TORIBENCH_DIR) window
check-bench-toridraw:
	$(MAKE) -C $(TORIBENCH_DIR) check

# The kernel naming grammar, as a check.
#
# The variant space under 3rd/toridraw is only navigable if a filename is a
# complete coordinate in it. tools/kernel_names.py holds that grammar in one
# place and answers two questions with it: what every file WOULD be called
# (the rename map, reviewed by a person before any move runs), and whether
# every file can be placed at all.
#
# It moves nothing and is safe to run at any time.
check-kernel-names:
	python3 $(REPO_ROOT)/tools/kernel_names.py --check

# What may reach into `struct App`, as a check.
#
# The APP LAYER is src/app.c plus every unit under src/app/. Its units share
# `struct App` by design: each is a subsystem of the orchestrator, not a module
# lifted out of it, and what crosses from one unit to another is declared in
# app/app_internal.h -- which is the layer's map, and which nothing outside the
# layer may include.
#
# This fails on a .c outside the layer that names App and is not recorded in
# tools/appc_map_baseline.txt, and equally on a baseline line that has become
# clean -- so the baseline only shrinks. `.u.c` unity files are exempt: they
# are textually part of whatever includes them.
#
# It also fails when `struct App` has more top-level fields than the baseline
# records, and when it has fewer -- the list of files cannot see a module that
# forward-declares App and keeps a pointer, and the field count can.
#
# And it fails when app.c itself grows. app.c is the layer's COMPOSITION ROOT:
# construction, teardown, and the globals main.c shares. A subsystem put there
# is a subsystem nobody will find, which is how the file reached 36,000 lines
# the first time.
#
# `make -C src appc-map` prints the per-slice coupling table and the field
# families beneath it: the first is how the extraction order WAS chosen, the
# second is how it is chosen now. Neither target builds or moves anything.
.PHONY: check-app-boundary appc-map appc-fields
check-app-boundary:
	@cd $(REPO_ROOT) && python3 tools/appc_map.py check --root src

appc-map:
	@cd $(REPO_ROOT) && python3 tools/appc_map.py summary --source src/app.c
	@cd $(REPO_ROOT) && python3 tools/appc_map.py slices --source src/app.c --top 30
	@echo
	@cd $(REPO_ROOT) && python3 tools/appc_map.py fields --top 24

# Which unit of the translation unit owns, borrows, or reaches into what. A
# unit with a full `own` column and an empty `foreign` one is a subsystem that
# is only declared inside App; one with two own fields and eleven handles is
# the orchestrator, and it stays.
appc-fields:
	@cd $(REPO_ROOT) && python3 tools/appc_map.py fields --units

# ---- The kernel suite -------------------------------------------------
#
# Every proof the three-stage kernel system rests on, in one target.
#
# A kernel, a table, a family, or the scratch two stages hand each other is
# not done until this passes. The individual targets each hold ONE seam --
# the four SD face classes, the two projection kernels against each other,
# the bitonic+radix sort against the bucket sort, the segment family against
# the
# branching one -- and the seams only mean anything together: a change that
# keeps every kernel correct in isolation and breaks the agreement between
# two of them passes each of these alone.
#
# A lane with no assembly to score (test-presorted-neon off Apple arm64)
# prints that and succeeds. It stays in the list on every platform, because
# "there is nothing to run here" is a different report from "it was not run".
.PHONY: test-toridraw-kernels test-kernel-matrix check-kernel-names
TORIDRAW_KERNEL_TESTS = \
	test-raster-kernel \
	test-raster-kernel-altformat \
	test-kernel-matrix \
	test-frame-kernel \
	check-kernel-names \
	test-projection-kernel \
	test-projected-bound \
	test-near-clip \
	test-face-sort-bitonic-radix \
	test-zbuffer \
	test-zbuf-osrs \
	test-scene-profiles \
	test-render-hd \
	test-raster-overshoot \
	test-segment \
	test-segment-formats \
	test-texture-matrix \
	test-texmap \
	test-gouraudrgb \
	test-presorted-neon

test-toridraw-kernels:
	@fail=""; \
	for t in $(TORIDRAW_KERNEL_TESTS); do \
		echo "=== $$t"; \
		$(MAKE) --no-print-directory $$t >/dev/null 2>$(OBJ_DIR)/tdk_$$t.log \
			|| { fail="$$fail $$t"; tail -20 $(OBJ_DIR)/tdk_$$t.log; }; \
	done; \
	if [ -n "$$fail" ]; then echo "toridraw kernel suite FAILED:$$fail"; exit 1; fi; \
	echo "toridraw kernel suite: all green"

# CPU-only, but deliberately compiled with the Win32 compiler: it links the
# real fixed-function D3D9 command dispatcher and drives its retained resource
# path without creating a window or D3D device.
.PHONY: test-retained-renderer-leak
ifeq ($(PLATFORM),win32)
test-retained-renderer-leak:
	$(MAKE) -C $(REPO_ROOT)/test/trspk_leak check CC="$(CC)"
else
test-retained-renderer-leak:
	@echo "test-retained-renderer-leak requires PLATFORM=win32"
	@false
endif

# Real Win32 message/timer regressions with a hidden HWND. These are standalone
# so they run under either repository MinGW lane without booting the client.
.PHONY: test-win32-platform
ifneq ($(filter $(PLATFORM),win32 win64),)
WIN32_PLATFORM_TEST_CFLAGS := -std=c11 -O2 -Wall -Wextra -g \
	-I$(SRC_DIR) -I$(REPO_ROOT) -I$(BMP_DIR) -I$(TORIDRAW_DIR) \
	$(PLATFORM_CFLAGS)
WIN32_PLATFORM_TEST_LDFLAGS := -static -static-libgcc \
	-lgdi32 -luser32 -lole32 -loleaut32 -luuid -lwinmm -lkernel32
WIN32_CHROME_CAPTURE_BMP ?= $(OBJ_DIR)/plugin_chrome_browser_capture.bmp
WIN32_CHROME_CAPTURE_OUT ?= $(OBJ_DIR)/plugin_chrome_browser_capture.png
ifeq ($(PLATFORM),win32)
WIN32_CHROME_BROWSER_BACKEND := platform/platform_win32_mshtml.c
WIN32_CHROME_CAPTURE_RUN_ENV :=
else
WIN32_CHROME_BROWSER_BACKEND := platform/platform_win32_webview2.c
WIN32_CHROME_CAPTURE_RUN_ENV := \
	TORIRS_WEBVIEW2_LOADER="$(WEBVIEW2_SDK_DIR)/x64/WebView2Loader.dll"
endif
test-win32-platform: $(OBJ_DIR)
	$(CC) $(WIN32_PLATFORM_TEST_CFLAGS) -DTORIRS_WIN32_GDI_TEST_API=1 \
		-o $(OBJ_DIR)/win32_gdi_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		platform/test/win32_gdi_test.c platform/platform_win32gdi.c \
		platform/test/win32_browser_backend_fake.c $(BMP_DIR)/bmp.c \
		platform/platform_win32_timing.c platform/platform_app_icon.c \
		$(CHROME_WIN32_TEST_SRCS) \
		cmd/cmdbus.c cmd/cmdring.c \
		input/torirs_keymap.c input/torirs_touch.c input/torirs_gesture.c $(WIN32_PLATFORM_TEST_LDFLAGS)
	./$(OBJ_DIR)/win32_gdi_test$(PLATFORM_EXE_SUFFIX)
	$(CC) $(WIN32_PLATFORM_TEST_CFLAGS) \
		-o $(OBJ_DIR)/win32_timing_test$(PLATFORM_EXE_SUFFIX) \
		platform/test/win32_timing_test.c platform/platform_win32_timing.c \
		$(WIN32_PLATFORM_TEST_LDFLAGS)
	./$(OBJ_DIR)/win32_timing_test$(PLATFORM_EXE_SUFFIX)

.PHONY: build-win32-plugin-chrome-capture capture-win32-plugin-chrome
build-win32-plugin-chrome-capture: $(OBJ_DIR)
	@if [ "$(PLATFORM)" = "win64" ] && \
		[ ! -f "$(WEBVIEW2_SDK_DIR)/x64/WebView2Loader.dll" ]; then \
		echo "capture-win32-plugin-chrome: set WEBVIEW2_SDK_DIR to Microsoft.Web.WebView2 build/native"; \
		exit 1; \
	fi
	$(CC) $(WIN32_PLATFORM_TEST_CFLAGS) \
		-DTORIRS_CHROME_EXEC_BROWSER_AVAILABLE=1 \
		-DTORIRS_WIN32_BROWSER_CAPTURE_API=1 \
		-o $(OBJ_DIR)/win32_plugin_chrome_capture$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		platform/test/win32_plugin_chrome_capture.c \
		platform/platform_win32gdi.c platform/platform_win32_timing.c \
		platform/platform_app_icon.c $(WIN32_CHROME_BROWSER_BACKEND) \
		$(CHROME_WIN32_TEST_SRCS) \
		ui/torirs_chrome_exec_winbrowser.c ui/torirs_chrome_mirror.c \
		cmd/cmdbus.c cmd/cmdring.c input/torirs_keymap.c input/torirs_touch.c input/torirs_gesture.c \
		-lm $(WIN32_PLATFORM_TEST_LDFLAGS)

capture-win32-plugin-chrome: build-win32-plugin-chrome-capture
	$(WIN32_CHROME_CAPTURE_RUN_ENV) \
		./$(OBJ_DIR)/win32_plugin_chrome_capture$(PLATFORM_EXE_SUFFIX) \
		"$(WIN32_CHROME_CAPTURE_BMP)"
ifeq ($(PLATFORM),win64)
	powershell.exe -NoProfile -Command '$$ErrorActionPreference="Stop"; Add-Type -AssemblyName System.Drawing; $$main=[System.Drawing.Bitmap]::FromFile("$(WIN32_CHROME_CAPTURE_BMP)"); $$pane=[System.Drawing.Bitmap]::FromFile("$(WIN32_CHROME_CAPTURE_BMP).browser.png"); $$graphics=[System.Drawing.Graphics]::FromImage($$main); $$graphics.DrawImageUnscaled($$pane,$$main.Width-$$pane.Width,0); $$graphics.Dispose(); $$main.Save("$(WIN32_CHROME_CAPTURE_OUT)",[System.Drawing.Imaging.ImageFormat]::Png); $$pane.Dispose(); $$main.Dispose()'
	@echo "capture-win32-plugin-chrome: wrote $(WIN32_CHROME_CAPTURE_OUT)"
else
	@echo "capture-win32-plugin-chrome: wrote $(WIN32_CHROME_CAPTURE_BMP)"
endif
else
test-win32-platform:
	@echo "test-win32-platform requires PLATFORM=win32 or PLATFORM=win64"
	@false

.PHONY: build-win32-plugin-chrome-capture capture-win32-plugin-chrome
build-win32-plugin-chrome-capture:
	@echo "build-win32-plugin-chrome-capture requires PLATFORM=win32 or PLATFORM=win64"
	@false

capture-win32-plugin-chrome:
	@echo "capture-win32-plugin-chrome requires PLATFORM=win32 or PLATFORM=win64"
	@false
endif

# Recursing over PLATFORM_LIST rather than spelling the objdirs out keeps this
# correct when a platform is added -- the old hardcoded list had already gone
# stale and never removed build_win32*/, build_win64*/, or their executables.
# Each pass re-includes
# platform.mk with that PLATFORM, so $(PLATFORM_OBJ_BASE)/$(PLATFORM_TARGET)
# below are that lane's, and the glob covers every flavor suffix
# (_opt/_mt/_tdo/_es) OBJ_DIR can grow.
clean:
	@for p in $(PLATFORM_LIST); do $(MAKE) --no-print-directory PLATFORM=$$p clean-lane; done
	rm -f .last_flavor
	# Only our own outputs: build-web/ is a plain output directory that other
	# experiments have also written into.
	rm -f $(REPO_ROOT)/build-web/torirs.js $(REPO_ROOT)/build-web/torirs.wasm \
		$(REPO_ROOT)/build-web/torirs.data $(REPO_ROOT)/build-web/torirs.wasm.map \
		$(REPO_ROOT)/build-web/index.html $(REPO_ROOT)/build-web/torirs_host.js \
		$(REPO_ROOT)/build-web/torirs_hostio.js $(REPO_ROOT)/build-web/torirs_idb.js \
		$(REPO_ROOT)/build-web/torirs_js5.js $(REPO_ROOT)/build-web/torirs_ondemand.js \
		$(REPO_ROOT)/build-web/torirs_channel.js $(REPO_ROOT)/build-web/torirs_chrome.js \
		$(REPO_ROOT)/build-web/torirs_credentials.js \
		$(REPO_ROOT)/build-web/torirs_telemetry.js \
		$(REPO_ROOT)/build-web/torirs_devicecheck.js \
		$(REPO_ROOT)/build-web/devicebench.html $(REPO_ROOT)/build-web/devicebench_lumbridge.tscn.gz \
		$(REPO_ROOT)/build-web/compat.html $(REPO_ROOT)/build-web/torirs_pagecore.js \
		$(REPO_ROOT)/build-web/panel.html \
		$(REPO_ROOT)/build-web/viewer.html \
		$(REPO_ROOT)/build-web/favicon.ico $(REPO_ROOT)/build-web/icon-16.png \
		$(REPO_ROOT)/build-web/icon-32.png \
		$(REPO_ROOT)/build-web/apple-touch-icon.png \
		$(REPO_ROOT)/build-web/site.webmanifest \
		$(REPO_ROOT)/build-web/icon-192.png $(REPO_ROOT)/build-web/icon-512.png \
		$(REPO_ROOT)/build-web/icon-maskable-512.png
	rm -rf $(REPO_ROOT)/build-web/plugin_chrome
	rm -rf $(REPO_ROOT)/build-web/site-art

# Every flavor suffix OBJ_DIR can grow, in the order the top of this file
# appends them. Enumerated rather than globbed on purpose: PLATFORM_OBJ_BASE
# values are prefixes of one another (build, build_web, build_win32,
# build_win64), so `build_*` from the macos lane would delete other lanes too.
CLEAN_FLAVOR_SUFFIXES := _opt _mt _opt_mt _tdo _opt_tdo _es _opt_es \
	_mt_es _opt_mt_es _tdo_es _opt_tdo_es

# One lane's objdirs and link outputs. `clean` below runs this once per lane.
clean-lane:
	rm -rf $(PLATFORM_OBJ_BASE) \
		$(foreach s,$(CLEAN_FLAVOR_SUFFIXES),$(PLATFORM_OBJ_BASE)$(s)) \
		$(PLATFORM_TARGET) $(PLATFORM_TARGET)$(PLATFORM_TARGET_MEMTRACE_SUFFIX)

# Those .d files answer "which objects does this header reach". They cannot
# answer "is this object actually built from the source on disk" -- make settles
# that by comparing mtimes, and mtimes in this tree are not trustworthy. A tree
# copy (rsync, tar, a worktree synced back) stamps sources AND objects with
# whole-second times from the copy, so an object can carry an mtime equal to its
# source while holding pre-copy code, and make will never rebuild it.
#
# It has already shipped a wrong binary: on 2026-08-15 run-live.sh aborted in
# ToriRS_ModelAssertPnmTextureInvariant on an assert the source on disk cannot
# reach, because build_asan_opt_asan_ubsan_nosimd_es/torirs_types.o predated the
# commit that added the render-type gate while every neighbouring object was
# current. Nine objects in that directory were in that state.
#
# So verify by content before make evaluates anything: objverify.py hashes each
# object's whole prerequisite set plus the flag signature, remembers the verdict
# in $(OBJ_DIR)/.objverify, and deletes any object whose sources have moved
# underneath it. $(shell) at parse time is the point of it -- the deletions have
# to land before make builds its DAG. Silent when the directory is clean.
# tools/test_objverify.py covers the cases.
OBJVERIFY := $(REPO_ROOT)/tools/objverify.py
# CC and the compile flag sets only: LDFLAGS cannot invalidate an object, and
# putting it here would rebuild the world every time a link option moved.
OBJVERIFY_SIG := $(CC)|$(CFLAGS)|$(RSCACHE_CFLAGS)|$(RSPROT_CFLAGS)|$(TORIDRAW_CFLAGS)
# OBJVERIFY_SKIP=1 leaves the directory unverified: a make that compiles
# nothing of it (the map editor's RUN builds packs and a client cache with
# tools already built) pays half a second per invocation for nothing, and
# whatever it finds stale is the next client build's to rebuild anyway.
OBJVERIFY_SKIP ?=
ifeq ($(OBJVERIFY_SKIP),)
OBJVERIFY_REPORT := $(shell command -v python3 >/dev/null 2>&1 && \
	python3 '$(OBJVERIFY)' '$(OBJ_DIR)' --sig '$(OBJVERIFY_SIG)' 2>&1)
$(if $(OBJVERIFY_REPORT),$(info $(OBJVERIFY_REPORT)))
endif

# Its cases are built by hand in a temp directory: the failure being tested is a
# timestamp relationship between an object and its sources, and no real compile
# can be made to produce one on demand.
.PHONY: test-objverify
test-objverify:
	python3 $(REPO_ROOT)/tools/test_objverify.py

# The web OPT=1 link's map move + function-size check (see $(TARGET)), run
# against this makefile with a stub compiler in a temp dir: no emcc, no objects.
.PHONY: test-wasm-link-recipe
test-wasm-link-recipe:
	python3 -I $(REPO_ROOT)/tools/test_wasm_link_recipe.py

# Header dependency tracking: -MMD writes a .d next to each .o; include them so
# editing a header rebuilds every object that includes it (stale objects read
# struct fields at old offsets otherwise).
#
# The map editor's Build and RUN goals compile no object of $(OBJ_DIR): their
# only compiled prerequisites are sscompile and maped_script_check, each one
# command from its sources. Reading every object's .d for them is the largest
# single cost of a warm RUN on Windows -- 719 files, 11.8 MB, 2.1 s of a 6.8 s
# build that changed nothing (2026-11-10; a .d names each header once per
# object, and make stats none of them but still parses them all). So a make
# whose goals are ALL in PACK_ONLY_GOALS reads those two tools' .d files and
# no other. Any other goal beside them, or no goal at all, reads everything.
PACK_ONLY_GOALS := maped-script-check sscompile \
	torirsserver-scripts-% torirspack torirspack-lib
# The last line: a world's scripts and the packer (the session's tools step
# makes the packer). The packer is built from
# its sources in one command and its library by its own makefile, so none
# reads an object's .d: on Windows each of those makes read all of them, a
# second of every RUN on a world apiece (2026-12-13).
# CHECK_MAPED_PREBUILT=1 (tools/check_maped.py, after its one build with every
# .d read): the test makes it runs side by side compile tests from sources and
# ask only for objects that build left current, so none reads 24 MB of .d
# files again -- 3 s of each test's make on Windows, times eighty.
ifneq ($(CHECK_MAPED_PREBUILT),)
else ifeq ($(and $(MAKECMDGOALS),$(if $(filter-out $(PACK_ONLY_GOALS),$(MAKECMDGOALS)),,pack-only)),pack-only)
-include $(wildcard $(OBJ_DIR)/sscompile.d $(OBJ_DIR)/maped_script_check.d)
else
-include $(wildcard $(OBJ_DIR)/*.d)
# The server's objects are compiled one source each into a directory of their
# own, with the -MMD in CFLAGS, so each has a .d file there: without these an
# edit to any header outside TORIRSSERVER_HDRS (game/rs_effect_rules.h, read
# by seven of them) rebuilt nothing.
-include $(wildcard $(TORIRSSERVER_OBJ_DIR)/*.d)
endif
# A source that has moved since an object was built: the object's .d still names it where it
# was. -MP gives each header an empty rule for that, and the source none, so make would stop
# ("No rule to make target 'task_trigger.c'") in every object directory older than the move.
# With an empty rule the object is only out of date, and is built from where the source is now.
DEP_SRCS := $(shell cat $(OBJ_DIR)/*.d $(TORIRSSERVER_OBJ_DIR)/*.d 2>/dev/null | tr ' ' '\n' | grep '\.c$$' | sort -u)
GONE_SRCS := $(filter-out $(wildcard $(DEP_SRCS)),$(DEP_SRCS))
ifneq ($(GONE_SRCS),)
$(GONE_SRCS):
endif

# The three revision-239 music packets: encode as RSProt does, parse back.
test-midi-packets: $(OBJ_DIR) $(OBJS)
	$(CC) $(CFLAGS) $(RSPROT_INCLUDES) -o $(OBJ_DIR)/midi_packet_test \
		net/rev/test/midi_packet_test.c $(OBJS_NO_MAIN) $(LDFLAGS)
	./$(OBJ_DIR)/midi_packet_test

# seal_rig_scan: which sequence can drive which model, computed from the cache.
# Model labels vs framemap bone groups â see src/engine/test/seal_rig_scan.c.
test-seal-rig: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/seal_rig_scan \
		engine/test/seal_rig_scan.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(LDFLAGS)
	cd .. && ./src/$(OBJ_DIR)/seal_rig_scan

# Sea terrain and hull geometry use a map distinct from walking collision.
ifeq ($(shell uname -s),Darwin)
SAILING_COLLISION_GC = -Wl,-dead_strip
else
SAILING_COLLISION_GC = -ffunction-sections -fdata-sections -Wl,--gc-sections
endif
.PHONY: test-sailing-collision
test-sailing-collision: $(OBJ_DIR) $(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o \
		$(OBJ_DIR)/bzip_encode.o $(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o
	$(CC) $(CFLAGS) -I$(SRC_DIR)/torirsserver -o $(OBJ_DIR)/sailing_collision_test $(TORIMEM_SRCS) \
		torirsserver/test/sailing_collision_test.c \
		torirsserver/torirs_server_scene.c torirsserver/torirs_server_loc_ops.c \
		torirsserver/torirs_server_mapinstance.c torirsserver/torirs_server_vessel.c \
		torirsserver/torirs_server_servpack.c torirsserver/torirs_server_servcache.c $(DEVSTORE_CODEC_SRCS) \
		torirspack/torirspack_format.c \
		world/wev.c world/wev_deck.c \
		$(TORIDRAW_DIR)/graphics/shared_tables.c $(TORIDRAW_DIR)/toridraw_math.c \
		world/map/collision_map.c features/features.c \
		$(OBJ_DIR)/rscache_unity.o $(OBJ_DIR)/bzip.o $(OBJ_DIR)/bzip_encode.o \
		$(OBJ_DIR)/miniz.o $(OBJ_DIR)/xteas.o $(SAILING_COLLISION_GC) -lm
	cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/sailing_collision_test

# Persistent content acceptance client. Its output cannot replace a live torirs.
.PHONY: content-test-client test-canoes-server
content-test-client:
	$(MAKE) OPT=1 EMBED_SERVER=1 PLATFORM_TARGET=torirs_contenttest torirs_contenttest

test-canoes-server:
	$(MAKE) OPT=1 torirsserver
	cd $(REPO_ROOT) && TORIRSSERVER_SELFTEST_CANOES_ONLY=1 TORIRSSERVER_CACHE=cache.$(OSRS_REV) ./src/build_opt/torirsserver --selftest

# Same S0/S1/S2 runtime assertions as the complete world selftest, without
# requiring unrelated content suites to reach the sailing section first.
.PHONY: test-sailing-server
test-sailing-server: torirsserver
	cd $(REPO_ROOT) && TORIRSSERVER_SELFTEST_SAILING_ONLY=1 TORIRSSERVER_REV=osrs239 \
		TORIRSSERVER_CACHE=cache.$(OSRS_REV) ./src/$(OBJ_DIR)/torirsserver --selftest

# torirspack: the game server's packer (docs/PACK_REVCONFIG.md, phase 3). Its
# id policy and the carried lines it reads ([ids] wide, [sources], [pack]
# renames) are src/torirspack/; the client output is written by cachepack's
# revconfig source (3rd/rscache/tools/cachepack/cp_revconfig.c), linked as a
# library built into this objdir. Nothing a live build uses depends on it.
#   make -C src PLATFORM_OBJ_BASE=<objdir> torirspack
#   ./src/<objdir>/torirspack check <pack_revconfig>
#   ./src/<objdir>/torirspack client <pack_revconfig> --out DIR
#   ./src/<objdir>/torirspack build <pack_revconfig> --client-out D1 --server-out D2
#   ./src/<objdir>/torirspack stamp-check D1 D2
#   ./src/<objdir>/torirspack compare-server <server pack> D2 --content <tree>
#   ./src/<objdir>/torirspack compare-scripts <sscompile output> D2
TORIRSPACK_TOOLS = $(abspath $(OBJ_DIR))/torirspack_tools
TORIRSPACK_INCLUDES = -I$(SRC_DIR)/torirspack -I$(RSCACHE_DIR)/include -I$(RSCACHE_DIR)/src \
	-I$(RSCACHE_DIR) -I$(RSCACHE_DIR)/tools/common -I$(RSCACHE_DIR)/tools/cachepack \
	-I$(RSCACHE_DIR)/tools/port_lostcity -I$(SRC_DIR) -I$(REPO_ROOT)
TORIRSPACK_CFLAGS = -std=c11 -g -O2 -Wall -Wextra -Wno-unused-parameter -D_GNU_SOURCE

.PHONY: torirspack torirspack-lib test-torirspack torirspack-lib-force
torirspack-lib: $(TORIRSPACK_TOOLS)/libcachepack.a

# The library is its own makefile's to judge (it tracks its headers), so its
# rule always asks that makefile; make reads the archive's time again after,
# and the packer below relinks only when the archive or one of its own sources
# moved. The packer was relinked on every `make torirspack`: 6 s of every map
# editor RUN on a world on Windows (maped-world-pair), with nothing changed.
$(TORIRSPACK_TOOLS)/libcachepack.a: torirspack-lib-force
	$(SUBMAKE) -C $(RSCACHE_DIR)/tools BUILD=$(TORIRSPACK_TOOLS) \
		CP_HOOK_CFLAGS="$(TORIRSPACK_HOOK)" $(TORIRSPACK_TOOLS)/libcachepack.a
torirspack-lib-force:

TORIRSPACK_BIN = $(OBJ_DIR)/torirspack$(PLATFORM_EXE_SUFFIX)
# Defined before the rule below reads it (a prerequisite list is expanded
# where the rule stands).
TORIRSPACK_SPAWNS_SRCS = torirspack/torirspack_mapspawns.c torirsserver/torirs_spawn_text.c \
	torirsserver/torirs_mapspawns.c
TORIRSPACK_SRCS = torirspack/torirspack_main.c torirspack/torirspack_policy.c \
	torirspack/torirspack_server.c torirspack/torirspack_compare.c \
	torirspack/torirspack_clientids.c \
	torirspack/torirspack_format.c $(TORIRSPACK_SPAWNS_SRCS) torirsserver/torirs_pack_lock.c \
	torirsserver/torirs_pack_inputs.c torirspack/torirspack_track.c torirspack/torirspack_submit.c \
	torirspack/torirspack_seed.c torirspack/torirspack_devstore.c torirspack/torirspack_gen.c devstore/devstore.c devstore/devstore_read.c devstore/devstore_write.c \
	devstore/devstore_scripts.c
# What the build reads, for the next build's reuse (cachepack/cp_prevbuild.h):
# every fopen, stat and opendir of the packer goes through
# torirspack_track.c. MinGW-w64 names stat() stat64i32. ld64 (macOS) has no
# --wrap: there the tracking reports itself absent and nothing is reused.
# There the compile-time hooks do it instead (cachepack/cp_track_hook.h,
# force-included into the packer's sources and its library);
# TORIRSPACK_HOOK=-include... on the command line tries them anywhere.
TORIRSPACK_HOOK_FLAG = -include $(RSCACHE_DIR)/tools/cachepack/cp_track_hook.h
ifeq ($(OS),Windows_NT)
TORIRSPACK_WRAP = -Wl,--wrap=fopen -Wl,--wrap=opendir -Wl,--wrap=stat64i32
TORIRSPACK_HOOK ?=
else ifeq ($(shell uname -s),Darwin)
TORIRSPACK_WRAP =
TORIRSPACK_HOOK ?= $(TORIRSPACK_HOOK_FLAG)
else
TORIRSPACK_WRAP = -Wl,--wrap=fopen -Wl,--wrap=opendir -Wl,--wrap=stat
TORIRSPACK_HOOK ?=
endif
# Every header those sources can reach, by directory, as sscompile's rule
# lists its own (a one-command build writes no usable .d).
TORIRSPACK_HDRS = $(wildcard torirspack/*.h torirsserver/*.h serverscript/*.h content/*.h devstore/*.h \
	platform/*.h mem/*.h $(RSCACHE_DIR)/include/*.h $(RSCACHE_DIR)/src/*.h \
	$(RSCACHE_DIR)/tools/common/*.h $(RSCACHE_DIR)/tools/cachepack/*.h \
	$(RSCACHE_DIR)/tools/port_lostcity/*.h)

torirspack: $(TORIRSPACK_BIN)

# The script compiler kept resident (src/serverscript/ssc_service.h): the
# build service compiles a Submit's scripts in its own process. Built with the
# compiler's own flags into one relocatable object; rscache's name ids come
# from the packer's library (its unity holds them).
TORIRSPACK_SSC_OBJ = $(OBJ_DIR)/torirspack_ssc.o
TORIRSPACK_SSC_SRCS = $(TORIMEM_SRCS) $(filter-out $(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_packsources.c,$(SSC_SERVICE_SRCS))

$(TORIRSPACK_SSC_OBJ): $(TORIRSPACK_SSC_SRCS) $(wildcard serverscript/*.h) $(wildcard content/*.h)
	@mkdir -p $(OBJ_DIR)
	$(CC) $(SSC_CFLAGS) -fno-lto -r -nostdlib -o $(TORIRSPACK_SSC_OBJ) $(TORIRSPACK_SSC_SRCS)

$(TORIRSPACK_BIN): $(TORIRSPACK_SRCS) $(TORIRSPACK_HDRS) $(TORIRSPACK_TOOLS)/libcachepack.a $(TORIRSPACK_SSC_OBJ)
	@mkdir -p $(OBJ_DIR)
	$(HOST_CC) $(TORIRSPACK_CFLAGS) $(TORIRSPACK_HOOK) $(TORIRSPACK_INCLUDES) -o $(TORIRSPACK_BIN) \
		$(TORIRSPACK_SRCS) $(TORIRSPACK_SSC_OBJ) $(TORIRSPACK_TOOLS)/libcachepack.a -lm -lpthread \
		$(TORIRSSERVER_STATIC_LDFLAGS) $(if $(TORIRSPACK_HOOK),,$(TORIRSPACK_WRAP))

# The pair `tools/deploy/build_package.py --server-cache` ships, for a developer,
# in one command: the tree's own world (the scripts torirsserver-scripts
# compiles, and the revision's pack revconfig), written into
# <content>/pack/$(SERVCACHE_NAME)/, then `torirspack build` of both caches into
# SERVCACHE_OUT and the stamp check the server makes. A world boots from them with
#   TORIRSSERVER_CACHE=$(SERVCACHE_OUT)/client TORIRSSERVER_SERVER_CACHE=$(SERVCACHE_OUT)/server
# A rebuild replaces both in place under their locks (docs/PACK_REVCONFIG.md,
# "Replacing a cache"), so a world running from them takes it on RELOAD. POSIX
# only: on Windows torirspack refuses a target that already holds a cache.
SERVCACHE_NAME ?= $(OSRS_REV)
SERVCACHE_OUT ?= $(REPO_ROOT)/build/servcache/$(SERVCACHE_NAME)
# The live world (docs/PACK_REVCONFIG.md, "The live world is its own pack revconfig"): the 243 cache
# with the world's own records and files (<kind>/torirs; what its lists name)
# over it, on the 243 wire; its pair is what build_package.py ships.
SERVCACHE_WORLD_NAME ?= torirs
SERVCACHE_WORLD_OUT ?= $(REPO_ROOT)/build/servcache/$(SERVCACHE_WORLD_NAME)
# The extras world (docs/PACK_REVCONFIG.md, "The extras world: torirs_extras"):
# torirs plus Summoning, the Queen Black Dragon and Tormented Demons, and the
# Ancient Curses, each the world's own files (the ones its lists name, and
# <kind>/torirs_extras). Never the live world.
SERVCACHE_EXTRAS_NAME ?= torirs_extras
SERVCACHE_EXTRAS_OUT ?= $(REPO_ROOT)/build/servcache/$(SERVCACHE_EXTRAS_NAME)

# Both pairs are built from a COMMITTED pack revconfig and never write one
# (docs/PACK_REVCONFIG.md, "The pure client"). Every file of pack/<name>/ is
# hand-kept source: nothing regenerates it, and `check-pack-revconfigs` holds
# each line to a file that exists (tools/check_world_files.py).
#
#   torirsserver-servcache         pack/osrs243: the 243 cache and nothing else,
#                                  byte for byte.
#   torirsserver-servcache-torirs  pack/torirs: the live world, the 243 cache
#                                  plus exactly the records its lists and the
#                                  files under <kind>/torirs its pack lines name.
#
# Neither reads a base cache: both are --exact, every group restated from
# pack/osrs243/*.groups (the torirs layout reads them through `statements`).
# A group a layout does not change is therefore the 243 cache's own bytes,
# and a player holding that cache downloads only the groups the world
# changes (10 for torirs on 2026-12-11). A --base build is not offered: it
# decodes to the same records but re-compresses every group it copies
# (121,653 of them), so it cannot be checked equal and would make every
# player download the whole cache.
.PHONY: torirsserver-servcache
torirsserver-servcache:
	@echo "torirsserver-servcache: the PURE $(SERVCACHE_NAME) pair (pack/$(SERVCACHE_NAME), --exact, no base cache): its client is cache.$(SERVCACHE_NAME) byte for byte and nothing else; for the live world's client use make torirsserver-servcache-torirs"
	@$(MAKE) --no-print-directory torirsserver-scripts
	@$(MAKE) --no-print-directory torirspack
	@mkdir -p $(SERVCACHE_OUT)
	./$(OBJ_DIR)/torirspack$(PLATFORM_EXE_SUFFIX) build \
		$(TORIRSSERVER_CONTENT_DIR)/pack/$(SERVCACHE_NAME)/pack_revconfig_$(SERVCACHE_NAME).ini \
		--exact \
		--client-out $(SERVCACHE_OUT)/client --server-out $(SERVCACHE_OUT)/server \
		--state $(SERVCACHE_OUT)/pack.state --seed
	./$(OBJ_DIR)/torirspack$(PLATFORM_EXE_SUFFIX) stamp-check $(SERVCACHE_OUT)/client $(SERVCACHE_OUT)/server
	./$(OBJ_DIR)/torirspack$(PLATFORM_EXE_SUFFIX) client-ids $(SERVCACHE_OUT)/client \
		$(TORIRSSERVER_CONTENT_DIR)

# No server-only id in a client cache: the body decoding `torirspack
# client-ids` judges client records by (the real cache is checked at the end
# of torirsserver-servcache). The wire's half is the world selftest's leak
# check and test-torirsserver-wide-ids.
.PHONY: test-client-ids
test-client-ids: torirspack-lib
	@mkdir -p $(OBJ_DIR)
	$(HOST_CC) $(TORIRSPACK_CFLAGS) $(TORIRSPACK_INCLUDES) -o $(OBJ_DIR)/torirspack_clientids_test $(TORIMEM_SRCS) \
		torirspack/test/torirspack_clientids_test.c torirspack/torirspack_clientids.c \
		$(TORIRSPACK_TOOLS)/libcachepack.a -lm -lpthread
	./$(OBJ_DIR)/torirspack_clientids_test

# Any world: a folder pack/<name>/ that is not a labelled revision (osrs<n>;
# docs/PACK_REVCONFIG.md, "Creating a world") builds with the same two
# targets, and no world is named here:
#   torirsserver-scripts-<name>      compile pack/<name>/script.packsources into
#                                    the world's script pack (its pack
#                                    revconfig's `[sources] scripts`)
#   torirsserver-servcache-<name>    the world's pair into build/servcache/<name>
# What differs between worlds is read from the world's own files by
# tools/revconfig_new.py (`make-args`): the revision (its pack revconfig's
# `[sources] rev`: the wire) and the names its scripts compile against (its
# own pack folder, pack/<world>/: its id tables restate every name it packs).
# tools/revconfig_new.py new and new-from make a world (with its pack
# revconfig).
WORLD_ARGS = cd $(REPO_ROOT) && python3 tools/revconfig_new.py \
	--content $(abspath $(TORIRSSERVER_CONTENT_DIR)) make-args
WORLD_LIST = cd $(REPO_ROOT) && python3 tools/revconfig_new.py \
	--content $(abspath $(TORIRSSERVER_CONTENT_DIR)) worlds
# A pair target's first line, per world (a world with none says only its name).
SERVCACHE_ABOUT_torirs = the LIVE WORLD: cache.$(OSRS_REV)'s groups byte for byte, except the ones the world's own records and files change
SERVCACHE_ABOUT_torirs_extras = the EXTRAS WORLD: torirs plus Summoning, QBD/Tormented Demons and the Ancient Curses

# A world's scripts: every .rs2 and .constant pack/<name>/script.packsources
# names (a world's own version of a script is the file its list names), with
# the .dbtable and .varp files of dbtable.packsources and varp.packsources,
# compiled against the world's own pack folder (--pack pack/<name>: its id
# tables, which restate every name it packs, its stat.pack and its index
# packs; tools/revconfig_new.py make-args). Nothing of another world's is read.
# WORLD_SCRIPTS_OUT: where they are compiled (and sscompile's ssc.state kept).
# Unset: the place the committed pack/<name>/ layout names (its `[sources]
# scripts`, WORLD_SCRIPTS_DIR). An editor session compiles into its own folder
# (maped-world-pair) and tells torirspack and the server where
# (--scripts-dir, TORIRSSERVER_SCRIPTS_DIR), so its tree holds no build output.
WORLD_SCRIPTS_OUT ?=
torirsserver-scripts-%: sscompile
	@packs="$$($(WORLD_ARGS) $* scripts)" || exit 1; \
	out="$(or $(WORLD_SCRIPTS_OUT),$(call WORLD_SCRIPTS_DIR,$*))" && \
	mkdir -p "$$out" && set -x && \
	$(abspath $(SSC_BIN)) \
		--sources $(abspath $(TORIRSSERVER_CONTENT_DIR))/pack/$*/script.packsources \
		--out "$$out" \
		$$packs --content-root $(abspath $(TORIRSSERVER_CONTENT_DIR))

# Every script source the boot would find under a compiled pack's roots is an
# input of that pack (tools/check_script_pack_inputs.py; the boot's walk is
# torirs_server_packcheck.c's walk_new_sources). A pack the compiler just wrote
# must boot fresh; on 2026-12-12 the torirs world's own .varp files were in no
# manifest and a freshly built torirs pair booted "2 stale". Every world.
.PHONY: check-script-pack-inputs
check-script-pack-inputs:
	@$(MAKE) --no-print-directory torirsserver-scripts
	@worlds="$$($(WORLD_LIST))" || exit 1; manifests=; \
	for w in $$worlds; do \
		$(MAKE) --no-print-directory torirsserver-scripts-$$w || exit 1; \
		out="$$($(SCRIPTS_PLACE) $$w)" || exit 1; \
		manifests="$$manifests $$out/pack.manifest"; \
	done; set -x; \
	python3 $(REPO_ROOT)/tools/check_script_pack_inputs.py $(TORIRSSERVER_CONTENT_DIR) \
		$(TORIRSSERVER_SCRIPT_OUT)/pack.manifest $$manifests

# A world's pair, built from its COMMITTED pack revconfig with --exact (no base
# cache) and stamp-checked. The live world's build compiles and checks the
# tree's own scripts first, as it always has (torirsserver-scripts runs
# check-content-staleness). A build from the committed pack first holds every
# pack line to a file that exists (tools/check_world_files.py: each line parses,
# is stated once and names a file a build can read); no hashing, so it stays
# fast enough to run before every build.
WORLD_FILES_CHECK = cd $(REPO_ROOT) && $(if $(filter Windows_NT,$(OS)),python,python3) \
	tools/check_world_files.py --content $(TORIRSSERVER_CONTENT_DIR)
torirsserver-servcache-torirs: torirsserver-scripts
# The world's scripts are compiled beside the pair (build/servcache/<world>/
# scripts, sscompile's state kept there), not into the content tree: the
# tree holds no build output (WORLD_SCRIPTS_OUT, torirspack --scripts-dir).
torirsserver-servcache-%:
	@echo "torirsserver-servcache-$*: the $* world's pair (pack/$*, its revision's wire, --exact, no base cache)$(if $(SERVCACHE_ABOUT_$*),: $(SERVCACHE_ABOUT_$*))"
	@$(WORLD_FILES_CHECK) $*
	@$(MAKE) --no-print-directory torirsserver-scripts-$* \
		WORLD_SCRIPTS_OUT=$(abspath $(REPO_ROOT))/build/servcache/$*/scripts
	@$(MAKE) --no-print-directory torirspack
	@mkdir -p $(REPO_ROOT)/build/servcache/$*
	./$(OBJ_DIR)/torirspack$(PLATFORM_EXE_SUFFIX) build \
		$(TORIRSSERVER_CONTENT_DIR)/pack/$*/pack_revconfig_$*.ini \
		--exact \
		--client-out $(REPO_ROOT)/build/servcache/$*/client \
		--server-out $(REPO_ROOT)/build/servcache/$*/server \
		--state $(REPO_ROOT)/build/servcache/$*/pack.state --seed \
		--scripts-dir $(abspath $(REPO_ROOT))/build/servcache/$*/scripts
	./$(OBJ_DIR)/torirspack$(PLATFORM_EXE_SUFFIX) stamp-check $(REPO_ROOT)/build/servcache/$*/client \
		$(REPO_ROOT)/build/servcache/$*/server

# Every world's pack files are valid (tools/check_world_files.py, every world
# meta.ini's [worlds] list names): each pack file the revconfig names exists,
# each line parses, names a file that exists and is stated once, the client
# group list agrees, each [statements] file exists. Nothing is regenerated and
# no base cache is read: the files are hand-kept source (docs/PACK_REVCONFIG.md).
.PHONY: check-pack-revconfigs
check-pack-revconfigs:
	@$(WORLD_FILES_CHECK)

# A revision's own world, the same pair for a cache that is not the tree's:
#   make -C src torirsserver-servcache-world WORLD=osrs1
# (docs/PACK_REVCONFIG.md, "A second revision: OS1"). Everything it reads is
# committed in the content tree: the revision's pack files, records and
# statements (pack/$(WORLD)/, configs/$(WORLD)/), the asset files they name
# (`file("...")` under <kind>/), and the world's own server files
# (pack/$(WORLD)/world.ini names them). No unpack runs: tools/content_assets.py
# is how those files are regenerated from the cache, and says "unchanged" on a
# tree that is at the committed state. In order: the scripts
# pack/$(WORLD)/script.packsources lists, compiled against the revision's names
# into the world's script pack (its pack revconfig's `[sources] scripts`,
# WORLD_SCRIPTS_DIR); `torirspack build` of the COMMITTED
# pack/$(WORLD) revconfig (hand-kept; check-pack-revconfigs holds each line
# to a file that exists) with --exact: no base
# cache, the client packed from the tree alone and equal to cache.$(WORLD)
# byte for byte; the stamp check; and `torirsserver
# --check-world` (an engine name the world neither has nor states absent
# fails the build, naming its feature). The wire is the one the world's
# server revconfig states (pack/$(WORLD)/server_revconfig_$(WORLD).ini), not
# the world's name: torirs and torirs_extras speak osrs243. Boot it with
#   TORIRSSERVER_SERVER_REVCONFIG=$(WORLD_PACK)/server_revconfig_$(WORLD).ini
#   TORIRSSERVER_CONTENT=<content tree>
#   TORIRSSERVER_CACHE=$(WORLD_SERVCACHE_OUT)/client
#   TORIRSSERVER_SERVER_CACHE=$(WORLD_SERVCACHE_OUT)/server
WORLD ?= osrs1
WORLD_SERVCACHE_OUT ?= $(REPO_ROOT)/build/servcache/$(WORLD)
WORLD_TREE = $(abspath $(TORIRSSERVER_CONTENT_DIR))
WORLD_PACK = $(WORLD_TREE)/pack/$(WORLD)
WORLD_SOURCES = $(WORLD_PACK)/script.packsources
# The world's names are its own pack folder's id tables.
.PHONY: torirsserver-servcache-world
torirsserver-servcache-world: $(SSC_BIN)
	@$(WORLD_FILES_CHECK) $(WORLD)
	@$(MAKE) --no-print-directory torirspack
	@if [ -f $(WORLD_SOURCES) ]; then \
		scripts="$(call WORLD_SCRIPTS_DIR,$(WORLD))" && \
		mkdir -p "$$scripts" && cd $(WORLD_TREE) && \
		$(abspath $(SSC_BIN)) --sources $(WORLD_SOURCES) --out "$$scripts" \
			--pack pack/$(WORLD) --content-root . || exit 1; \
	fi
	@mkdir -p $(WORLD_SERVCACHE_OUT)
	./$(OBJ_DIR)/torirspack$(PLATFORM_EXE_SUFFIX) build \
		$(WORLD_PACK)/pack_revconfig_$(WORLD).ini --exact \
		--client-out $(WORLD_SERVCACHE_OUT)/client --server-out $(WORLD_SERVCACHE_OUT)/server \
		--state $(WORLD_SERVCACHE_OUT)/pack.state --seed
	./$(OBJ_DIR)/torirspack$(PLATFORM_EXE_SUFFIX) stamp-check $(WORLD_SERVCACHE_OUT)/client \
		$(WORLD_SERVCACHE_OUT)/server
	@$(MAKE) --no-print-directory torirsserver
	TORIRSSERVER_SERVER_REVCONFIG=$(WORLD_PACK)/server_revconfig_$(WORLD).ini \
		TORIRSSERVER_CONTENT=$(WORLD_TREE) \
		TORIRSSERVER_CACHE=$(WORLD_SERVCACHE_OUT)/client \
		TORIRSSERVER_SERVER_CACHE=$(WORLD_SERVCACHE_OUT)/server \
		./$(OBJ_DIR)/torirsserver$(PLATFORM_EXE_SUFFIX) --check-world

# The pack revconfig generator, the first-seen unpack (tools/content_assets.py)
# and the script pack's staleness check, on small trees they write
# (tools/test_pack_revconfig_init.py, tools/test_content_assets.py,
# tools/test_server_scripts_stale.py). Hermetic, a few seconds.
.PHONY: test-pack-revconfig-init test-server-scripts-stale
test-pack-revconfig-init:
	@cd $(REPO_ROOT) && python3 tools/test_pack_revconfig_init.py
	@cd $(REPO_ROOT) && python3 tools/test_content_assets.py
	@cd $(REPO_ROOT) && python3 tools/test_new_revision_scripts.py
test-server-scripts-stale:
	@cd $(REPO_ROOT) && python3 tools/test_server_scripts_stale.py

# Making a world (tools/revconfig_new.py new, new-from; the name rule, the dry
# run, the rollback) on a small tree and repository it writes. Hermetic, a
# few seconds, Windows too.
.PHONY: test-revconfig-new
test-revconfig-new:
	@cd $(REPO_ROOT) && python3 tools/test_revconfig_new.py

# The web session service (tools/websession/websession.py, docs/MAPED_WEB.md):
# path safety, the token and Host/Origin gate, open/join/close and idle stop
# of sessions, the maped pipe and the DAP relay, against a fake editor server.
# Hermetic, a few seconds, Windows too.
.PHONY: test-websession
test-websession:
	@cd $(REPO_ROOT) && python3 tools/websession/test_websession.py

# The build lock both torirspack and the server take, `<dir>/.pack.lock`
# (torirsserver/torirs_pack_lock.h): shared against exclusive between
# processes, each waiter saying so. POSIX.
.PHONY: test-pack-lock
test-pack-lock: | $(OBJ_DIR)
	$(HOST_CC) $(TORIRSPACK_CFLAGS) -I$(SRC_DIR) -o $(OBJ_DIR)/pack_lock_test \
		torirsserver/test/pack_lock_test.c torirsserver/torirs_pack_lock.c
	./$(OBJ_DIR)/pack_lock_test

# The server cache's input manifest (torirsserver/torirs_pack_inputs.h): written,
# read back and checked against a small tree the test writes, each class of
# input edited, removed and added in turn. No cache, no content tree.
.PHONY: test-pack-inputs
test-pack-inputs: torirspack-lib
	@mkdir -p $(OBJ_DIR)/tmp
	$(HOST_CC) $(TORIRSPACK_CFLAGS) $(TORIRSPACK_INCLUDES) -o $(OBJ_DIR)/pack_inputs_test $(TORIMEM_SRCS) \
		torirsserver/test/pack_inputs_test.c torirsserver/torirs_pack_inputs.c \
		torirsserver/torirs_spawn_text.c $(TORIRSPACK_TOOLS)/libcachepack.a -lm -lpthread
	TMPDIR=$(abspath $(OBJ_DIR)/tmp) ./$(OBJ_DIR)/pack_inputs_test

# The mapspawns index (torirspack_mapspawns.h): the server's own `.spawn`
# parser and the index's byte format, both under torirsserver/ and linked
# by the game server too (no server dependency in either). Its sources
# (TORIRSPACK_SPAWNS_SRCS) are named above, with the packer's.

# The `.spawn` parser and the mapspawns index on a small tree and revconfig
# the test writes: the format's round trip and refusals, order across files
# and squares, suppressions, events, the index through RSCache_PackBuild,
# and the build errors (unknown npc / obj / event, malformed rows, off the
# map), each with its file and line. No cache, no content tree.
.PHONY: test-torirspack-mapspawns
test-torirspack-mapspawns: torirspack-lib
	@mkdir -p $(OBJ_DIR)
	$(HOST_CC) $(TORIRSPACK_CFLAGS) $(TORIRSPACK_INCLUDES) -o $(OBJ_DIR)/torirspack_mapspawns_test $(TORIMEM_SRCS) \
		torirspack/test/torirspack_mapspawns_test.c torirspack/torirspack_server.c \
		torirspack/torirspack_format.c torirspack/torirspack_policy.c $(TORIRSPACK_SPAWNS_SRCS) \
		torirsserver/torirs_pack_inputs.c \
		$(TORIRSPACK_TOOLS)/libcachepack.a -lm -lpthread
	./$(OBJ_DIR)/torirspack_mapspawns_test

# The policy and the carried lines on small revconfigs it writes; no cache.
test-torirspack: torirspack-lib
	@mkdir -p $(OBJ_DIR)
	$(HOST_CC) $(TORIRSPACK_CFLAGS) $(TORIRSPACK_INCLUDES) -o $(OBJ_DIR)/torirspack_policy_test $(TORIMEM_SRCS) \
		torirspack/test/torirspack_policy_test.c torirspack/torirspack_policy.c \
		$(TORIRSPACK_TOOLS)/libcachepack.a -lm -lpthread
	./$(OBJ_DIR)/torirspack_policy_test

# The list of sources behind the session tools' stamp, read whole however long
# its one line is. No cache: a scratch folder of small files.
.PHONY: test-torirspack-tools-stamp
test-torirspack-tools-stamp: torirspack
	sh torirspack/test/tools_stamp_test.sh $(abspath $(TORIRSPACK_BIN)) $(OBJ_DIR)/tools_stamp_scratch

# Wide ids: the stamp torirspack writes into a client cache, against the
# client's check of its [features] wide_ids (src/cache/cache_wide_ids.h). No
# cache: scratch directories holding a pack.stamp.
.PHONY: test-wide-ids-stamp
test-wide-ids-stamp: torirspack-lib
	@mkdir -p $(OBJ_DIR)
	$(HOST_CC) $(TORIRSPACK_CFLAGS) $(TORIRSPACK_INCLUDES) -I$(SRC_DIR) -o $(OBJ_DIR)/wide_ids_stamp_test $(TORIMEM_SRCS) \
		cache/test/cache_wide_ids_test.c torirspack/torirspack_server.c \
		torirspack/torirspack_format.c torirspack/torirspack_policy.c \
		torirsserver/torirs_pack_inputs.c torirsserver/torirs_spawn_text.c \
		$(TORIRSPACK_TOOLS)/libcachepack.a -lm -lpthread
	rm -rf $(OBJ_DIR)/wide_ids_stamp_scratch
	./$(OBJ_DIR)/wide_ids_stamp_test $(OBJ_DIR)/wide_ids_stamp_scratch

# A wide build against a narrow build of the same tree (src/cache/test/
# cache_wide_compare.c): only the loc/npc/obj groups move, every record reads
# the same. Needs the two client caches torirspack wrote:
#   make -C src cache-wide-compare NARROW=<dir> WIDE=<dir> IDS="70000 70001"
.PHONY: cache-wide-compare
cache-wide-compare: torirspack-lib
	@mkdir -p $(OBJ_DIR)
	$(HOST_CC) $(TORIRSPACK_CFLAGS) $(TORIRSPACK_INCLUDES) -I$(SRC_DIR) -o $(OBJ_DIR)/cache_wide_compare \
		cache/test/cache_wide_compare.c $(TORIRSPACK_TOOLS)/libcachepack.a -lm -lpthread
	./$(OBJ_DIR)/cache_wide_compare $(NARROW) $(WIDE) $(IDS)

# The server output's formats (two-section records, client_ids, name tables,
# the stamp) on a small revconfig it writes; no cache, no content tree.
.PHONY: test-torirspack-server
test-torirspack-server: torirspack-lib
	@mkdir -p $(OBJ_DIR)
	$(HOST_CC) $(TORIRSPACK_CFLAGS) $(TORIRSPACK_INCLUDES) -o $(OBJ_DIR)/torirspack_server_test $(TORIMEM_SRCS) \
		torirspack/test/torirspack_server_test.c torirspack/torirspack_server.c \
		torirspack/torirspack_format.c torirspack/torirspack_policy.c \
		torirsserver/torirs_pack_inputs.c torirsserver/torirs_spawn_text.c \
		$(TORIRSPACK_TOOLS)/libcachepack.a -lm -lpthread
	./$(OBJ_DIR)/torirspack_server_test

# ---- the _unpack process (package pu, append-only) ----
# `cachepack unpack <rev> <cache> [<previous cache>]` (docs/UNPACK.md): the raw
# dump's form, unpack twice = identical, a cache against itself = nothing, one
# added and one changed record = exactly those. Two tiny caches packed from
# text in a scratch folder; no Jagex cache, no content tree.
UNPACK_TEST_PYTHON ?= $(if $(filter Windows_NT,$(OS)),python,python3)
.PHONY: test-unpack-dump
test-unpack-dump:
	$(if $(CHECK_MAPED_PREBUILT),,$(SUBMAKE) --no-print-directory -C $(RSCACHE_DIR)/tools cachepack > /dev/null)
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/test_unpack_dump.py --cachepack $(CACHEPACK_BIN)

# ---- the organize command (package pk3, append-only) ----
# tools/organize_apply.py resolve: the organize mapping (tools/organize_data/)
# resolved to one home per record, each precedence rule and check on a small
# tree and mapping the test writes. No cache, no content tree.
.PHONY: test-organize-apply
test-organize-apply:
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/test_organize_apply.py

# tools/organize_folders.py: a revision's feature folder renamed or merged
# (records files moved or merged, a same-named script renamed, every list line
# rewritten, other mentions reported) on a small tree the test writes.
.PHONY: test-organize-folders
test-organize-folders:
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/test_organize_folders.py

# tools/organize_records.py / organize_unpack.py evidence: a `server_param=`
# line is the record's param like `param=` (typed by the param, a declared
# default no use); on a small tree the test writes.
.PHONY: test-organize-evidence
test-organize-evidence:
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/test_organize_evidence.py

# tools/organize_worlds.py: a world's own two-file records made whole in the
# first file its list names, or left split when its client would change; on a
# small tree the test writes. No cache, no content tree.
.PHONY: test-organize-worlds
test-organize-worlds:
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/test_organize_worlds.py

# `server_param=<name>,<value>` (docs/ORGANIZE.md, "The server's own params"):
# never in a client body, the server's record as a `param` line, a name stated
# both ways refused; on test_organize's small world.
# tools/scripts_move.py (package pk12): a content tree moved to the
# area-then-world layout (scripts/<feature>/<world>/) on a small tree and
# repository the test writes: lists line for line, mentions, the rs2012
# splits (all four), the joins, a clash, a stale plan, a CRLF tree refused,
# and a second plan that finds nothing. No cache, no content tree.
.PHONY: test-scripts-move
test-scripts-move:
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/test_scripts_move.py

# 3rd/rscache/src/rscache_treehome.{h,c}, the C twin of tools/content_layout.py:
# where a new file of the content tree goes (scripts/<feature>/<world>/,
# clientscripts/<world>/, the unpack dump, the build outputs). Its own checks, then
# both held to one table of cases (3rd/rscache/test/treehome_cases.tsv).
.PHONY: test-treehome
test-treehome:
	@mkdir -p $(OBJ_DIR)
	$(HOST_CC) -std=c11 -D_GNU_SOURCE -g -O1 -I$(RSCACHE_DIR)/src -I$(RSCACHE_DIR)/test -o $(OBJ_DIR)/test_treehome$(PLATFORM_EXE_SUFFIX) \
		$(RSCACHE_DIR)/test/test_treehome.c $(RSCACHE_DIR)/src/rscache_treehome.c
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/test_content_layout.py --c-test $(OBJ_DIR)/test_treehome$(PLATFORM_EXE_SUFFIX)

# tools/check_old_paths.py (package pk12): no reader in src/, 3rd/, tools/ or
# test/ still spells a place of the content tree's old layout (its docstring
# names them; the moved layout is tools/content_layout.py's). Its allow list
# names the history docs, and, marked pending, the files packages pk8 and pk11
# still own; the pending part is emptied when the layout move is applied.
.PHONY: test-old-paths
test-old-paths:
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/test_check_old_paths.py
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/check_old_paths.py --repo $(REPO_ROOT) --content $(TORIRSSERVER_CONTENT_DIR)

# tools/check_engine_ids.py: every param, varp or varbit id the engine pins
# (a `#define ... /* engine-id <type> <name> */`) is the id every world's
# pack/<world>/<type>.pack gives that name, and no world gives the id to
# another name. The client has no names for these, so a moved id is read
# silently as someone else's value.
.PHONY: test-engine-ids
test-engine-ids:
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/test_check_engine_ids.py
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/check_engine_ids.py --repo $(REPO_ROOT) --content $(TORIRSSERVER_CONTENT_DIR)

.PHONY: test-server-param
test-server-param:
	$(if $(CHECK_MAPED_PREBUILT),,$(SUBMAKE) --no-print-directory -C $(RSCACHE_DIR)/tools cachepack > /dev/null)
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/test_server_param.py --cachepack $(CACHEPACK_BIN)

# `cachepack organize` (docs/ORGANIZE.md) on a small world the test writes: a
# revision's inv records in every shape (an authored section with comments, a
# generated layer, a record the export alone states, a parked contradiction, a
# server-only record) and a world over it, packed before and after: every group
# the same, the dump regenerated byte for byte, a second run changes nothing,
# and the revision's checksum check and `unpack --organized`'s value check
# fire on a changed home block. No Jagex cache, no content tree.
.PHONY: test-organize
test-organize:
	$(if $(CHECK_MAPED_PREBUILT),,$(SUBMAKE) --no-print-directory -C $(RSCACHE_DIR)/tools cachepack > /dev/null)
	$(UNPACK_TEST_PYTHON) $(REPO_ROOT)/tools/test_organize.py --cachepack $(CACHEPACK_BIN)
