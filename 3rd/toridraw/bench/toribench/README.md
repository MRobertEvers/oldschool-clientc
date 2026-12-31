# toribench

Which ToriDraw kernel is fastest on this machine? Every kernel, on every
instruction set the machine can run, over RuneScape-like scenes, on one core.

```
make -C src bench-toridraw            # build, then the quick run
make -C src bench-toridraw-full       # every scene and every kernel
make -C src bench-toridraw-window     # look at the scenes (SDL2)
make -C src check-bench-toridraw      # coverage, and every kernel draws
```

or from here: `make`, `make run`, `make full`, `make window`, `make check`, and
`make self-test`, which times one lane against copies of itself: all should tie.
`make NO_SDL=1` builds without SDL and without the viewer. The program is
`build/toribench`; `--help` lists its options.

```
build/toribench --job sort            # only jobs with "sort" in the name
build/toribench --lane avx2           # that lane, and scalar
build/toribench --list
```

## Reading the report

A **job** is one task: `gouraud.opaque`, `sort.faces`, `frame.painter`. Kernels
compete only within a job. A score is 1000 x the reference's time / the kernel's
time, so twice as fast is 2000; the reference is the job's first kernel in the
scalar lane. `best` has the highest score, `tied` cannot be told from it.

`one kernel against itself` is what the job's leader showed when it was timed
against its own double. No smaller gap is believed, and no gap under 1% names a
winner.

The report ends with the lane and tables to use here, and the jobs where a
kernel from some other lane does better: the compile-time choice leaving speed
behind.

Kernels are taken as correct. Lanes round differently (the SSE2 projection uses
an unrefined reciprocal estimate, for one), and nothing is scored on that; the
library's own tests say whether a kernel is right.

## What is timed

| Kind | What runs |
|---|---|
| `frame.*` | a whole kernel table over a scene: project, sort faces, raster |
| `project.*`, `sort.*` | one stage, with the others held still |
| `world.*` | the world painter: which tile and model draws before which |
| the rest | one kernel, given triangles recorded from a scene |

The last exists because scenes do not reach everything. A sixth of the compiled
kernels are named by no kernel table, and no scene can time those. The recorder
is an ordinary raster kernel; `tb_leaves.def` lists what is replayed.

`sort.faces` and `sort.faces+corners` are two jobs because they are two amounts
of work: under the assembly triangles, a sort also writes out every face's
corners in y order.

A painter frame is charged for world order as well as for drawing. A
depth-buffered one is charged for the unordered visible list, which is all it
needs. The `whole frame` lines add the two up.

Frame kernels (`kernels/frame.*`) are timed by `../globalraster`.

`make coverage` fails when a kernel file is timed by nothing, and prints the
files this program knowingly leaves out.

## The variant grid

`--job variant` answers questions one kernel file cannot, by building kernels the
library does not have (`tb_variants.u.c`). Every `--full` run includes it, for the
village and the crowd.

| Job | What changes |
|---|---|
| `variant.flat.*`, `variant.gouraud.*` | the walk (branching, sort, segment) x the step (1, 4, 8), over all triangles and by row width |
| `variant.gouraud.opaque`, "... fill" | the span fills of `gouraud_span_fill.h`, in one walk |
| `variant.tex.opaque`, `variant.tex.keyed` | the three walks x five ways to fill a row: divide or reciprocal, checked or not, and dividing again at the start of each block (`tb_texture_tmpl.inc`) |
| `variant.scratch.*` | one lane against itself, with its scratch put in different places |

Where the library has the same cell, `--check` holds ours to it pixel for pixel.
Do not read much into gaps under about 7% here: adding one more cell and
rebuilding once moved another by that much, with not a line of it changed.

## In a browser

```
make wasm                             # needs emcc; writes build/web
web/tb_web_run.py --out DIR -- --quick
build/toribench --from DIR            # the report
```

Both web lanes (scalar, and SIMD as the web client is built) are linked into one
module. Each "process" is a new headless Chrome with a new profile. `--core N`
keeps it on one core on Linux. The clock is `performance.now`, in steps of 5
microseconds, so slices are 1 ms and not 0.1.

## Why it is built the way it is

`tb_contest.h` has the argument. The short version: one kernel timed against
itself came out 2.5% to 3.8% apart, a different way in each process, with
standard errors near 0.1%. The two sides shared everything but the addresses of
their scratch. More samples do not show that error. So scratch is reallocated several times in a
process, the whole thing is repeated in several processes, and error bars come
from the spread between processes.

The control is timed apart from the contest. Run inside it, the leader's code runs
twice as often as anyone else's and gets twice the practice in the branch
predictor; that once put a kernel 28% ahead of byte-for-byte the same code. `make
self-test` exists to catch that kind of mistake: it times four copies of one lane,
in four files, and every job should tie. Error bars are 95%, so on a busy machine
about one comparison in twenty may not. Run it after any change to `tb_contest.c`.

`rdtsc` and `cntvct` count at a fixed rate, not in core cycles. A chain of
dependent multiplies is timed round every round, and a round in which the core
changed speed is run again. macOS cannot pin a thread to a core; that chain is
what notices a move to a slow one.

## Lanes

A lane is the library compiled again with other flags (`tb_lane.c`), as a shared
library with one exported symbol. The Makefile lists them.

| Machine | Lanes |
|---|---|
| arm64 | scalar, neon, neon-asm |
| x86-64 | scalar, sse-float, sse2, sse41, avx2 |
| armv7 | scalar, neon, neon-asm (builds with the NDK; not yet run) |
| web | wasm, wasm-simd (`make wasm`) |

Not built here yet: the i686 and x64 Windows assembly, and the ESP32-S3.
`-DTB_STATIC_LANE` links one lane in, for places without `dlopen`; it runs in one
process, and the report says what that costs.

## The scenes

`tb_scene.c`. All are generated from a fixed seed and need no game files. The
fingerprint `--check` prints is a hash of every coordinate and colour: the same
on two machines when they draw the same scene. Clang on arm64 and gcc on x86-64
agree on all of them.

The village, the crowd and the seven places below are held near the real game's
proportions. The others each exaggerate one thing. A score averages every scene a
job runs on; a full run draws the realistic ones from two cameras, so they count
double.

Seven more are modelled on places in the game (`tb_scene_places.u.c`,
`tb_models_places.c`). They are drawn from code too: no geometry, texture or
colour is taken from the game's files. What was measured in the client is only
how much each place gives a renderer to do, at 765x503 and the client's own
projection scale, with the camera low and turning:

| Scene | After | Models | Triangles facing the camera | In the game |
|---|---|---|---|---|
| `falls` | the Baxtorian waterfall | 169-541 | 10-23k, half translucent | 290-415, 10-13k |
| `fortis` | Civitas illa Fortis, square 26_48 | 561-1395 | 26-51k | 890-1150, 36-65k |
| `fortis2` | Civitas illa Fortis, square 27_48 | 581-1052 | 32-53k | 720-1010, 39-61k |
| `ardougne` | East Ardougne market | 687-1409 | 17-27k | 550-1010, 15-25k |
| `elven` | the middle of Prifddinas | 599-1265 | 12-32k | 590-1230, 37-44k |
| `courtyard` | Lumbridge castle | 661-1224 | 13-22k | 490-960, 12-20k |
| `swamp` | Lumbridge swamp | 722-1053 | 14-20k | 520-600, 10-13k |

The game's figures are the median and the 93rd percentile of a full turn; ours
are the least and the most of eight cameras. The two Fortis squares are the
busiest of eight tried across the city. Known differences: `elven` is lighter
than the real place, `swamp` heavier, and Ardougne has more flat-shaded faces
(28% against 7%).

Their ground is drawn the way the game draws its own: tints blended over the
tiles around, light carried by the corners, and paths, paving and shores cut
along a smooth line that neighbouring tiles agree on (`TbLand`).

## painter/

The benchmark's own copy of `src/painters` at d09750245, with two small shims for
its logging and allocator. One line differs: the distance-metric traversals'
queues are larger, because a 104-tile world drawn to its edge overflows them. It is a copy so that the library
depends on nothing outside itself; it does not follow later changes to the
original. To refresh it, copy the same files again and
keep that line.
