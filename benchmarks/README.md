# PixelTerm benchmarks

Small, repeatable C benchmarks for image loading/rendering, directory scans,
preview pages, cache lookups, pixel operations, and video decode/render. Sources
link against the same objects and compiler flags as the application. Fixture
media and benchmark binaries stay outside Git.

## Build and fixtures

From the repository root:

```sh
make -f benchmarks/Makefile
python3 benchmarks/generate.py /tmp/pixelterm-bench-fixtures
```

Fixture generation requires FFmpeg with `libx264`. It creates 24 frames of
3840x2160 H.264 video and uses `image setup` to generate deterministic 4K JPEG,
PNG, and a mixed directory containing 1,024 image hard links, 512 non-images,
and 100 directories. The output path must be empty. If you already have a
benchmark photos directory, pass it directly to the image benchmark instead.

## Cases

Every successful case prints one line beginning with `ms=`. Errors return a
nonzero status.

```sh
# Image probes/rendering (16 fixtures; rgba uses 24 synthetic frames)
bin/benchmarks/image probe-jpg /tmp/pixelterm-bench-fixtures/image-fixtures
bin/benchmarks/image probe-png /tmp/pixelterm-bench-fixtures/image-fixtures
bin/benchmarks/image render-jpg /tmp/pixelterm-bench-fixtures/image-fixtures
bin/benchmarks/image render-png /tmp/pixelterm-bench-fixtures/image-fixtures
bin/benchmarks/image render-mixed /tmp/pixelterm-bench-fixtures/image-fixtures/mixed
bin/benchmarks/image render-vivid /tmp/pixelterm-bench-fixtures/image-fixtures
bin/benchmarks/image rgba

# Scan the generated 1,636-entry mixed directory
bin/benchmarks/image scan /tmp/pixelterm-bench-fixtures/image-fixtures/mixed

# Cache eviction: 64 steps per round after warmup (default 64 rounds, range 1..1000000).
# Reports warm, final and peak RSS plus final minus warm RSS in KiB.
bin/benchmarks/soak 512

# Preview-grid first paint and completion; flip changes pages with work queued
bin/benchmarks/preview grid /tmp/pixelterm-bench-fixtures/clip-4k24.mp4
bin/benchmarks/preview flip /tmp/pixelterm-bench-fixtures/clip-4k24.mp4

# Cache signature, GBytes ref, and compatibility-copy paths
bin/benchmarks/cache stat
bin/benchmarks/cache small-ref
bin/benchmarks/cache small-copy
bin/benchmarks/cache large-ref
bin/benchmarks/cache large-copy

# Fused pixel adjustment and text-row comparison microbenchmarks
bin/benchmarks/micro gamma-gradient-1080p
bin/benchmarks/micro gamma-gradient-4k
bin/benchmarks/micro gamma-block-1080p
bin/benchmarks/micro gamma-noise-4k
bin/benchmarks/micro vivid-noise-4k
bin/benchmarks/micro lines-strcmp-same
bin/benchmarks/micro lines-strcmp-changed
bin/benchmarks/micro lines-memcmp-same
bin/benchmarks/micro lines-memcmp-changed

# Decode/render playback and thumbnail extraction/scaling
bin/benchmarks/video play-off /tmp/pixelterm-bench-fixtures/clip-4k24.mp4
bin/benchmarks/video play-vivid /tmp/pixelterm-bench-fixtures/clip-4k24.mp4
bin/benchmarks/video play-gamma /tmp/pixelterm-bench-fixtures/clip-4k24.mp4
bin/benchmarks/video thumbnail-full /tmp/pixelterm-bench-fixtures/clip-4k24.mp4
bin/benchmarks/video thumbnail-scaled /tmp/pixelterm-bench-fixtures/clip-4k24.mp4

# Isolated FFmpeg conversion: one large RGBA intermediate vs direct scaling
bin/benchmarks/sws two-stage /tmp/pixelterm-bench-fixtures/clip-4k24.mp4
bin/benchmarks/sws direct /tmp/pixelterm-bench-fixtures/clip-4k24.mp4
```

`image` cases without a directory argument use `image-fixtures/` in the current
working directory. Cases with an explicit photo directory only read it:

```sh
bin/benchmarks/image render-jpg /path/to/photos
```

## Repeated and baseline comparisons

`run.py` runs each sample in a fresh temporary working directory so setup files
cannot leak between trials. It reports median and median absolute deviation
(MAD), and alternates baseline/candidate order. Image fixtures are generated
before each process and excluded from the reported case time.

```sh
python3 benchmarks/run.py --runs 9 -- bin/benchmarks/image render-jpg
python3 benchmarks/run.py --runs 9 --baseline /path/to/old/bin/benchmarks/video \
  -- bin/benchmarks/video play-vivid /tmp/pixelterm-bench-fixtures/clip-4k24.mp4
```

### PR regression checks

Run `bash benchmarks/check.sh /path/to/clean/base-checkout` from the candidate
root. Linux and macOS PR jobs run this against the PR base with `-Werror`.
Both builds use the candidate harness and the same generated fixtures. Cases
cover mixed directory scanning, vivid image rendering, thumbnail grids, and
4K Kitty playback with color enhancement off and vivid.

`run.py --check --baseline ...` compares seven alternating samples by default
(minimum five), after one warmup per build. A median increase above 10% warns.
Above 20% it fails if the absolute increase also exceeds three times the sum
of both median absolute deviations. This applies to elapsed time and reported
peak RSS (bytes on macOS, KiB on Linux). Compare only within one runner.
Changes in workload counts, mode or geometry fail the check. Pixel hashes
can change with resampling and require separate visual review. A failed job
blocks merging only if configured as a required check in repository settings.

### Manual comparison

Build the candidate normally, then build the same harness sources against a
baseline checkout's application objects. `BENCH_DIR` lets the baseline checkout
use this checkout's benchmark sources even when that revision has no
`benchmarks/` directory:

```sh
make -f benchmarks/Makefile benchmarks
make -C /path/to/baseline -f "$PWD/benchmarks/Makefile" benchmarks
python3 benchmarks/run.py --runs 9 \
  --baseline /path/to/baseline/bin/benchmarks/video -- \
  bin/benchmarks/video play-vivid /tmp/pixelterm-bench-fixtures/clip-4k24.mp4
```

Keep compiler, flags, fixture, terminal environment, CPU affinity, and system
load the same. Run on a quiet host; repeat with CPU pinning on Linux when
comparing small differences.
The runner does not pin CPUs or normalize `getrusage` units. The video harness
selects Kitty explicitly; `TERM` does not need to be `xterm-kitty`. Its timing
includes decode and render-worker processing, but excludes terminal presentation
and I/O. Preview `flip` changes pages with work queued; one active stale decode
can continue. Micro row comparison cases isolate `strcmp`/`memcmp`; they are not
full player-frame timings.

Benchmark results depend on codec/build, CPU, cache state, and scheduler. Treat
differences smaller than run-to-run variation as inconclusive. Do not compare
RSS numbers across operating systems without converting the platform-specific
`ru_maxrss` units.
