# Preview video concurrency (d3f22c2)

**Keep the two-video cap for now.** On a 10-core M1 Pro with four workers,
caps 3 and 4 beat 2 in all eight paired video-only runs of each case. But
cap 4 raised grid peak RSS by 55 MiB, doubled stale thumbnails on flips
from two to four, and lost five of eight 50% video grids. Cap 3 cost 32 MiB
on video grids and also slowed the 50% median. A single host and codec do
not establish a safe CPU or queue threshold. Revisit with a memory budget
and measurements on fewer cores and lower-resolution clips.

Each entry: **completion median / p95 ms · maximum RSS MiB**. Nearest-rank
p95 is the slowest of eight observations, so tail estimates are noisy.

| Visible page | Cap 1 | Cap 2 (baseline) | Cap 3 | Cap 4 |
|---|---:|---:|---:|---:|
| 16 videos | 378.6/421.2 · 61.1 | 203.5/224.2 · 100.6 | 158.6/165.8 · 132.4 | 124.3/152.5 · 155.7 |
| Flip to 20 videos | 472.1/598.8 · 59.8 | 281.2/311.5 · 100.9 | 210.3/268.9 · 136.1 | 177.6/234.2 · 159.7 |
| 8 videos, 8 JPEGs | 201.2/211.1 · 70.7 | 146.6/182.9 · 98.2 | 153.5/175.3 · 99.0 | 153.5/166.1 · 104.0 |
| 12 videos, 4 JPEGs | 279.1/321.2 · 68.8 | 157.8/191.5 · 101.3 | 149.5/186.0 · 133.0 | 142.6/165.3 · 153.9 |
| Flip to 15 videos, 5 JPEGs | 375.7/379.0 · 71.3 | 227.1/246.8 · 103.1 | 191.0/241.0 · 133.9 | 198.0/212.5 · 138.2 |

First actual thumbnail (`first_render_ms`) on video flips: median/p95
55.9/80.8 ms at cap 2, 53.7/59.0 at 3, 58.4/106.9 at 4. Faster page
completion did not consistently improve first feedback.

## Reproduce on macOS

1. Generate [benchmark fixtures](../../benchmarks/README.md). In a scratch
   checkout vary only `videos >= 2` in `src/preloader.c` for caps 1–4.
   Build each with `make -j2 -f benchmarks/Makefile EXTRA_CFLAGS=-Werror bin/benchmarks/preview`
   and save each executable separately. For mixed cases change `copy_clips`
   in `benchmarks/preview.c` to select the absolute path to `image-fixtures/4k.jpg`
   under the generated fixture directory and a `.jpg`
   destination every second or fourth file (one-based), on both pages.
2. In a Python driver, `import fcntl, os, tempfile`, set
   `directory = os.path.join(tempfile.gettempdir(), 'opencode')`, run
   `os.makedirs(directory, exist_ok=True)` and open
   `lock = open(os.path.join(directory, 'pt4.lock'), 'a')`.
   Hold `fcntl.flock(lock, fcntl.LOCK_EX)` with the file open
   throughout timing. Run `/usr/bin/time -l <binary> grid <absolute-clip-4k24.mp4>`
   or `flip`, one process per sample. Warm each cap once. Rotate `[2,3,1,4]`
   left by round index modulo four for rounds 0–7; reverse each order in
   rounds 4–7. Require successful thumbnail checks.
3. Use harness `ms` (excludes fixture copies; flip starts at second draw)
   and process maximum resident set size in bytes divided by 1,048,576.
