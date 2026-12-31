# globalraster

Times and checks the frame kernels (`toridraw_frame_kernel.h`) on toribench's scenes:
`reverse`, `bands` and `sheets` against ToriDraw's painter, which draws one model at a
time. What each of them does is in [KERNELS.md](../../KERNELS.md), under "The stages".

```
make          # build
make check    # every frame kernel against the C painter, pixel for pixel
make run      # time them: bands and sheets on 1 and on 4 cores
build/globalraster --cores 1 --cores 2 --cores 8 --scene village
build/globalraster --stress 100     # threads: any wrong frame?
build/globalraster --lane scalar    # another instruction set than the best one here
make wasm     # build/web-simd and build/web-scalar; run them in Chrome with
python3 ../toribench/web/tb_web_run.py --site build/web-simd --out DIR -- --cores 0
```

Scenes, world painter and lanes are toribench's, compiled from `../toribench`. No
cache and no outside library.

## Results

Speedup over the painter for a whole frame, Intel N100 (gcc, avx2 lane), 2026-12-28:

| Scene | painter, us | `reverse`, 1 core | `sheets`, 1 core | `bands`, 1 core | `sheets`, 4 cores | `bands`, 4 cores |
|---|---|---|---|---|---|---|
| `village` | 4692 | 1.22x | 0.76x | 1.06x | 2.13x | 2.99x |
| `forest` | 13178 | 1.77x | 0.97x | 1.33x | 2.98x | 3.99x |
| `vista` | 4412 | 1.03x | 0.73x | 0.90x | 1.98x | 2.40x |
| `hall` | 2399 | 1.19x | 0.81x | 1.13x | 2.39x | 3.24x |
| `marsh` | 5447 | 1.08x | 0.76x | 0.97x | 2.19x | 2.76x |
| `crowd` | 14263 | 1.31x | 0.87x | 1.12x | 2.60x | 3.10x |
| `lair` | 4200 | 1.28x | 1.02x | 1.23x | 2.93x | 3.04x |
| `falls` | 3712 | 1.17x | 0.89x | 1.15x | 2.71x | 3.07x |
| `fortis` | 6377 | 1.38x | 0.91x | 1.16x | 2.81x | 2.91x |
| `fortis2` | 6334 | 1.59x | 0.92x | 1.29x | 2.78x | 3.23x |
| `ardougne` | 4069 | 1.34x | 0.86x | 1.18x | 2.50x | 3.02x |
| `elven` | 3905 | 1.39x | 0.92x | 1.19x | 2.69x | 3.06x |
| `courtyard` | 3486 | 1.37x | 0.83x | 1.23x | 2.45x | 3.28x |
| `swamp` | 3107 | 1.06x | 0.73x | 0.99x | 2.13x | 2.69x |
| geometric mean | | 1.28x | 0.85x | 1.13x | 2.50x | 3.04x |

A frame is all models of one camera, 765x503; a scene's figure is the mean of its eight
cameras. World ordering is not in it. The painter runs on one core only.

The same machine, scenes and day by instruction set, geometric means over the painter
built the same way. The web is Chrome, three processes that agree within 0.01x; it has
one thread for this.

| Build | `reverse`, 1 core | `bands`, 1 core | `bands`, 2 cores |
|---|---|---|---|
| web, SIMD | 1.14x | | |
| web, no SIMD | 1.12x | | |
| scalar | 1.15x | 1.00x | 1.70x |
| sse2 | 1.19x | 1.03x | 1.66x |
| avx2 | 1.27x | 1.13x | 1.76x |
| neon-asm, 64-bit (Mac, busy with other work: rough) | 1.25x | 1.06x | 1.76x |
| neon-asm, 32-bit (Moto X; without `swamp`) | 0.84x | 0.77x | 1.52x |

On 32-bit ARM `reverse` loses in every scene but `forest`: the painter's assembly
triangles are that much faster than the C here, and the Moto X's core is slow at what
`reverse` does more of. So one thread keeps the painter there. In the client on that
phone, standing in Lumbridge: painter 41.3 ms a frame, `reverse` 46.2, `bands` with the
background thread 38.3.

`reverse` is not ahead in every scene: `hall`, `falls` and `swamp` are up to 8% slower
than the painter on the web, `swamp` 5% on scalar and sse2. Few of their triangles are
hidden, so there is little to win back.

`sheets` is behind `bands` everywhere. A sheet is drawn before anybody knows what will
be hidden, and then copied; a band draws only what shows.

## What decided the design

- Overdrawn pixels are nearly free. Spans average 2 to 7 pixels, and what a row costs
  is the mispredicted branch. A first version, with ordinary per-row tests, was slower
  than the painter in six of the seven scenes there were then.
- So triangles up to 16 pixels wide take kernels with no data-dependent branch inside a
  row (`frame_small`), and their boxes are tested against the pixel bits with a fixed
  number of reads. That is what turned it round.
- A near-first pass that only finds the visible triangles, for the library's own kernels
  to draw far to near, came out even with the painter (1.03x). It is not in the library.
- Drawing in several near-to-far rounds, each hiding models from the next, gained nothing:
  one round was the fastest setting. The cores wait for each other once more per round.

## Limits

- A core that is taken away in the middle of a model holds up the frame, so on a machine
  busy with something else several cores can be slower than one. A thread that is only
  slow to wake does not: the others finish without it.
- The near-plane clippers build their polygon in static arrays, so those faces take a
  lock.
