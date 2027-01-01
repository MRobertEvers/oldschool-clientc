#!/bin/sh
# Tests under ASan and UBSan, side by side:   v4/tools/test_asan.sh "scheduler configs" scheduler_alone configs_alone
# First the directories to compile (MODS; "all": every one but the platform), then the tests.
# B=name: your own object directory (it holds v3's modules built so too: 30 s the first time).
# T=seconds: how long a test may take (60).
# SAN=thread: under TSan instead, for what runs beside the background thread (B: another directory).
#
# Three things a test needs here, each learned by a run that hung before main() or by an alert box on the
# owner's screen: the dyld shim (CLAUDE.md), started directly, for /usr/bin/perl or env drop the variable;
# and no SDL, so the three clock calls that v3's IO takes from the window are made here.
set -e
cd "$(dirname "$0")/../.."
mods=$1; shift
[ "$mods" = all ] && mods=$(cd v4 && ls -d */ | tr -d / | grep -vxE "build|test|tools|platform" | tr "\n" " ")
san=${SAN:-address,undefined}
obj=$PWD/v4/build/${B:-asan}
mkdir -p "$obj"
cc -dynamiclib -fblocks -DTORIRS_ENABLE_ASAN=1 -o "$obj/shim.dylib" src/platform/asan_dyld_shim.c
printf '#include <stdint.h>\n#include <time.h>\n#include <unistd.h>\nuint64_t PlatformWindow_Ticks64(void){return clock_gettime_nsec_np(CLOCK_MONOTONIC)/1000000u;}\nuint64_t PlatformWindow_TicksUs(void){return clock_gettime_nsec_np(CLOCK_MONOTONIC)/1000u;}\nvoid PlatformWindow_SleepUntil(uint64_t ms){uint64_t now=PlatformWindow_Ticks64();if(ms>now)usleep((useconds_t)(ms-now)*1000);}\n' > "$obj/clock.c"
# The plugins' window names the clipboard and v3's page in a browser. A test has neither.
printf 'int PlatformClipboard_SetText(char const* t){(void)t;return 0;}\nint PlatformClipboard_GetText(char* o,int n){(void)o;(void)n;return 0;}\nvoid ToriRSChromeExec_Browser(void){__builtin_trap();}\nvoid ToriRSChromeExec_BrowserShutdown(void){}\n' >> "$obj/clock.c"
cc -c "$obj/clock.c" -o "$obj/clock.o"
targets=; for t in "$@"; do targets="$targets $obj/test/$t"; done
# Of the platform only what touches no machine: that window, the renderers' vertices, the table of the thread's work, and
# the account server.
case " $mods " in *" game "*) some='$(ROOT)/v4/platform/plugin_window.c $(ROOT)/v4/platform/vertex_makers.c $(ROOT)/v4/platform/worker_kinds.c $(ROOT)/v4/platform/read_kind.c $(ROOT)/v4/platform/account_server.c $(ROOT)/v4/platform/http_post.c';; *) some=;; esac
make -C v4 -s -j4 B="${B:-asan}" MODS="$mods" PLATFORM_SRCS="$some" OPT="-O1 -g -fsanitize=$san" LIBS="$obj/clock.o -lpthread -lm -lz" $targets
# The arenas' lock would order the two threads, and hide what is not ordered.
[ "$san" = thread ] && export TORIRS_ARENAS=0
# All of what is fresh is filled with rubbish, not only its first 4 KB: a first offset that nobody wrote
# passed every test here, for the memory happened to hold zeros, and crashed on the phone.
export ASAN_OPTIONS="max_malloc_fill_size=1073741824:malloc_fill_byte=165${ASAN_OPTIONS:+:$ASAN_OPTIONS}"
one() {
    DYLD_INSERT_LIBRARIES="$obj/shim.dylib" UBSAN_OPTIONS=print_stacktrace=1 "$obj/test/$1" > "$obj/$1.log" 2>&1 &
    pid=$!; n=0
    while kill -0 $pid 2>/dev/null && [ $n -lt "${T:-60}" ]; do sleep 1; n=$((n + 1)); done
    if kill -9 $pid 2>/dev/null; then echo "$1: STOPPED after $n s ($obj/$1.log)"; return 1; fi
    if wait $pid && ! grep -qE "runtime error|ERROR: AddressSanitizer|WARNING: ThreadSanitizer" "$obj/$1.log"; then echo "$1: clean, $n s"
    else echo "$1: FAILED ($obj/$1.log)"; grep -nE "runtime error|ERROR|WARNING: Thread|FAIL|Assert" "$obj/$1.log" | head -5; return 1; fi
}
pids=; for t in "$@"; do one "$t" & pids="$pids $!"; done
bad=0; for p in $pids; do wait $p || bad=1; done
exit $bad
