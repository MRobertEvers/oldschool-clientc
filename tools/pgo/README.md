# Profiles for the release builds

`<lane>.profdata` is what a training run counted: how often each function and branch ran,
and where indirect calls went. An `OPT=1` clang build of that lane reads it when it is here
(`-fprofile-use`, src/makefile, "A PROFILE (PGO)"); `PGO=0` builds without. A build does not
train.

| Lane | File | |
|---|---|---|
| web | `web.profdata` | in use |
| Android | `android_arm64-v8a.profdata`, `android_armeabi-v7a.profdata` | not made yet |
| macOS, Linux with clang | `macos_arm64.profdata`, `linux_x86_64.profdata` | not made yet |
| the servers on the NUC, win32, win64 | GCC, which keeps its counts as .gcda files | not supported yet |

A profile is made with the lane's own compiler: clang 18 (the NDK) refuses a file that clang 24
wrote, and counts are matched by each function's shape as that compiler sees it.

## The web profile

Trained 2026-12-30 at 5a40d8227 with emcc 6.0.10: RSProx recordings 4688, 4693, 4635,
4505, 4731 and 4558, WebGL2 z-buffer (ticks 60-300, weight 3) and software (60-160,
weight 1), camera turning. Timed on 4649 and 4678, which it did not see.

## When to train again

A function that changed since is built without its counts, so an old profile makes a
slower client, never a wrong one. Train again after a large change to the renderers, the
interface or the script VM, or when a new emcc refuses the file ("unsupported
instrumentation profile format version"; `PGO=0` builds meanwhile).

## How

1. The profile runtime. Emscripten's own copy can be older than its compiler's format
   (6.0.10: 10 against 11, "raw profile version mismatch"). Take
   `compiler-rt/lib/profile/InstrProfiling{,Buffer,Internal,Merge,PlatformLinux,Value,VersionVar,Writer,NameVar}.c`,
   their headers and `compiler-rt/include/profile/*` from llvm-project at the compiler's
   own commit. Compile each, and `pgo_hook.c`, with
   `emcc -O2 -Iinclude -Ilib -DCOMPILER_RT_HAS_ATOMICS=1 -D_GNU_SOURCE -c`, and join them:
   `wasm-ld -r -o pgo_rt.o *.o`.
2. The counting client, in its own object folder:

       make -C src PLATFORM=web OPT=1 PROFILE=1 PGO=0 WEB_LTO=0 \
         PLATFORM_OBJ_BASE=build_pgogen_web PLATFORM_TARGET=<dir>/torirs.js \
         PLATFORM_CC="emcc -fprofile-generate -mllvm -static-func-full-module-prefix=false -Wl,<abs>/pgo_rt.o -Wl,--unresolved-symbols=ignore-all" all

3. A site: `common/` holds the page, its scripts and `boot/` (what rsprox-index's
   `scripts/build_client.sh` stages), `arms/gen/` the module. Run
   `python3 site.py 8641 <site> <recordings>` and rsprox-index's js5_server on 43651 with
   `--max-pending 65535`.
4. Fill one browser profile first, or every run fetches 28,000 cache groups:
   `node play.mjs --arm gen --rec 4731 --from 25 --to 40 --prof $PWD/warm --waitfill`.
   Then each recording, for each renderer:
   `node play.mjs --arm gen --rec 4731 --from 60 --to 300 --r webgl2-zbuffer --pgo raw/gl_4731`.
5. `llvm-profdata merge -o web.profdata -weighted-input=3,<gl files> -weighted-input=1,<soft files>`
   (one flag a file), with the compiler's own llvm-profdata.

## Timing it

Run the same build twice as two arms. On a busy Mac those two differed by up to 34%; on
the i7-1165G7 by 0.6%. With no GPU there, `--nodraw` leaves only the client's own work.
