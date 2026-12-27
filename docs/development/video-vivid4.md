# Adjusted Kitty video, 4K

Apple M1 Pro, macOS, `-O2`, baseline `ef37956`. Debug logging on a separate
VIVID run showed 9.2 ms decode, 6.3 ms conversion and 16.9 ms rendering per
frame (means, overlapping stages). For downscaled compressed YUV420P with
Kitty SHM disabled, render workers now do the same bilinear conversion while
decode proceeds. Decode waits for pickup before reading another frame: without
that wait, median peak RSS increased by 9–12 MiB. Adjusting worker-owned pixels
in place saves two 1280×720 RGBA scratch buffers (7.03 MiB).

24 frames, 128×36 cells, unpaced queue drain including startup, no terminal
writes. Values are median / nearest-rank p95 over 11 runs (p95 = maximum).

| Mode | Baseline ms | Candidate ms | Baseline peak MiB | Candidate peak MiB | Output hash, both |
|---|---:|---:|---:|---:|---:|
| VIVID | 352.18 / 364.94 | 281.48 / 312.37 | 198.19 / 205.58 | 194.78 / 205.27 | 383954194 |
| Gamma 1.5 | 346.61 / 349.64 | 254.08 / 262.08 | 197.91 / 201.53 | 194.62 / 204.94 | 3696546579 |

Median RSS fell slightly; gamma's highest RSS rose 3.41 MiB. Every run matched
the baseline aggregate of the 24 timestamp-ordered Kitty output hashes.
`/renderer/video_adjustments` also compares adjusted RGBA bytes with the copy path.

## Combined with the fixed-stride VIVID rows (#112)

The table above isolates the video changes (`089deb6`). Repeating the same
11 pairs after combining them with #112 (`d0945a9`) gave 350.68 / 444.68 →
273.68 / 593.27 ms for VIVID and 346.49 / 350.12 → 257.35 / 266.25 ms for
gamma. Peak RSS (median / p95 MiB) was 198.16 / 208.08 → 194.92 / 204.70
and 197.98 / 207.56 → 194.92 / 204.92 respectively.

Because of the VIVID outlier, a separate 31-pair run (32 iterations including
warmup, p95 = second largest) measured 348.71 / 353.60 → 276.88 / 287.91 ms,
maximum 360.02 → 302.51 ms. Peak RSS was 198.00 / 207.97 → 194.73 / 195.97 MiB.
Hashes matched throughout. The initial spike remains unexplained.

## Reproduction

Set `export BASE_TREE=/absolute/path/to/clean/ef37956/worktree`. From this
revision, run `cp benchmarks/video.c "$BASE_TREE/benchmarks/video.c"` in that
disposable baseline setup to add `play-gamma` to both harnesses.
From each checkout run `make -j2 -f benchmarks/Makefile EXTRA_CFLAGS=-Werror
bin/benchmarks/image bin/benchmarks/video bin/pixelterm-tests`, then
`bin/pixelterm-tests -r /video_player -r /renderer`. From the candidate checkout set
`export BASE="$BASE_TREE/bin/benchmarks/video"` and `export FIXTURES=$(mktemp -d)`.
Run `python3 benchmarks/generate.py "$FIXTURES"` before timing.

```python
import fcntl, os, statistics, subprocess, tempfile
root = os.path.join(tempfile.gettempdir(), 'opencode')
os.makedirs(root, exist_ok=True)
lock = open(os.path.join(root, 'pt4.lock'), 'a')
fcntl.flock(lock, fcntl.LOCK_EX)
for mode in ('play-vivid', 'play-gamma'):
    runs = {os.environ['BASE']: [], 'bin/benchmarks/video': []}
    hashes = set()
    for i in range(12):  # first pair warms up
        for exe in list(runs)[::1 if i % 2 else -1]:
            clip = os.path.join(os.environ['FIXTURES'], 'clip-4k24.mp4')
            out = subprocess.check_output([exe, mode, clip], text=True)
            row = dict(s.split('=') for s in out.split())
            hashes.add(row['hash'])
            assert len(hashes) == 1
            if i:
                runs[exe].append((float(row['ms']), int(row['rss']) / 2**20))
    for exe, samples in runs.items():
        print(mode, exe, hashes, [(statistics.median(v), max(v)) for v in zip(*samples)])
```
