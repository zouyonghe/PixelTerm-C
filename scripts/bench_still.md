# Still rendering benchmark

From the repository root run `make -f Makefile -f scripts/bench_still.mk bench-still`.
For the baseline, copy `scripts/bench_still.{c,mk}` into a clean checkout of
`4cda245` and run the same command. For the cache-only version, apply the
production changes except the `renderer_render_image_file` hunk. Save the three
built `bin/bench-still` binaries as `bin/bench-before`, `bin/bench-cache`, and
`bin/bench-still` in the same checkout before running:

```sh
for version in before cache still still cache before; do
    bin/bench-$version >/dev/null 2>>paired-$version.log || exit 1
done
```

Use fresh logs. Each process reports five batches per case to stderr. Each
batch discards one warm-up frame and measures monotonic wall time per frame.
Take the median of the ten batch means for each case and version. Example:

```sh
awk '$1=="zoom" {print $2}' paired-before.log | sort -n | awk 'NR==5{x=$1} NR==6{print (x+$1)/2}'
```

Apple M1 Pro, macOS arm64, project `-O2 -Wall -Wextra`, one Chafa thread,
text protocol, work factor 1. Results in µs/frame (lower is faster):

| Case | Frames/batch | Baseline | Cache only | Full optimization |
|---|---:|---:|---:|---:|
| zoom | 300 | 4363.60 | 4198.64 | 4252.79 |
| gamma32 | 3000 | 294.27 | 288.50 | 293.47 |
| gamma1024 | 30 | 1467.30 | 1456.48 | 1440.30 |
| png-gamma | 3 | 33434.50 | 32906.83 | 24491.50 |
| png-both | 3 | 54905.50 | 54129.33 | 23961.33 |

`zoom` redraws the startup fixture at 2× in a 32×14 terminal. Gamma cases
render zero-filled 32² and 1024² RGBA frames at gamma 1.5 into 16×8 cells.
These measure the full render path; small differences can reflect system load.
PNG cases include file decode of a solid 3840×2160 RGB image, gamma 1.5,
with VIVID added for `png-both`. PNG creation is outside the timed loop.
Scaling before nonlinear adjustments can change colors on detailed images.
