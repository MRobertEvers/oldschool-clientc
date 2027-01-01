# What a run counted, for the page

`web.profdata` says how often each function and branch ran while recordings were played. The release build of the
page (`make -C v4/platform/web`) reads it when it is here, and says at the end whether it did. `PROFILE=none` builds
without it, into a folder of its own. It holds counts and names of functions, and nothing of the recordings.

Trained on 2026-12-31 with emcc 6.0.12, v4 at 44202b6b6, on the recordings 4688, 4693, 4635, 4505, 4731, 4558
(rev 243), 4752 (596 interfaces), 4732 (a boat's deck), 4407 (a boat that sails) and 4578 (a raid), each with WebGL 2
(weight 3) and in software (weight 1), the camera turning, 45 to 100 s of each by the clock, with the background
thread, whose module is counted too. Timed on others: 4683, 4684 and 4708.

## When to make it again

A function that has changed since is built without its counts: an old profile makes a slower page, never a wrong one.
Make it again after a large change, or when a newer emcc refuses the file ("unsupported instrumentation profile
format version"; `PROFILE=none` builds meanwhile). The counts belong to the compiler: emcc 6.0.x reads this one.

## How

1. The object that writes the counts, `pgo_rt.o`: step 1 of `tools/pgo/README.md`. It has to be of the compiler's own
   format, and emscripten's copy may be older.
2. The page that counts, in `v4/build/web_counting/page`:

       make -C v4/platform/web -j8 PROFILE=make PROFILE_RUNTIME=<absolute>/pgo_rt.o

3. Play the recordings in it, each for some time, with both renderers. A `js5_server` (rsprox-index's
   `native/build`) gives out the caches:

       js5_server --cache cache.osrs243 --revision 243 --cache-for 241 cache.osrs241 --port 43651 --max-pending 65535
       node v4/platform/web/profile/play.mjs --page v4/build/web_counting/page --js5 43651 --out build/counts \
         idx4688.bin:webgl2:100 idx4578.bin:webgl2:80:1200 idx4688.bin:soft:50

4. Join them, with the compiler's own `llvm-profdata` (one flag a file):

       llvm-profdata merge -o web.profdata -weighted-input=3,<webgl2 files> -weighted-input=1,<soft files>

5. Try it on recordings that it was not made from, against `PROFILE=none`.
