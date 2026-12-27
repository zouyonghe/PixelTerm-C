# Directory loading and filename order

Darwin 27.2 arm64, `d3f22c2` vs this change. One warm-up pair, then 11
alternating pairs of fresh processes. Times cover the operation only; P95
is nearest rank (the maximum here). RSS is the largest process peak.

| 10,000 entries | Median ms, base → new | P95 ms | Peak MiB |
|---|---:|---:|---:|
| Sort shuffled `FrameN.png` paths | 9.397 → 4.426 | 9.881 → 4.988 | 12.52 → 12.50 |
| `app_load_directory`, warm PNG signatures | 356.671 → 340.622 | 441.282 → 362.491 | 12.97 → 12.53 |

The existing AaBb comparator orders `Frame10` before `Frame2`. Numeric
natural order would change navigation. Keep that ordering, borrow ordinary
basenames and weight only the first differing byte.

In a baseline diagnostic, `.mp4` hard links to the same files (no signature
read) took 72–76 ms warm vs 379–457 ms for `.png`. Keep validation, read
only the header, and retain the sorted array instead of copying every path.
Load time still depends heavily on filesystem state. This measures neither
decoding nor first paint. Progressive publication is deferred: a later entry
can sort before the first visible file, invalidating selection and preload
indices. Failed scans must also leave the prior listing intact.

## Reproduce on macOS

From this checkout, set `BASE` to a clean checkout of `d3f22c2`.
Both builds use the same harness. Use a fresh `bin/photos` directory.

```sh
for tree in "$BASE" .; do
    make -C "$tree" -j2 -f "$PWD/benchmarks/Makefile" EXTRA_CFLAGS=-Werror bin/benchmarks/dir4
done
python3 - "$BASE/bin/benchmarks/dir4" bin/benchmarks/dir4 <<'PY'
import fcntl, os, pathlib, re, statistics, subprocess, sys
p = pathlib.Path('bin/photos')
p.mkdir()
for i in range(10000):
    (p / f'Frame{i}.png').write_bytes(b'\x89PNG\r\n\x1a\n')
locks = pathlib.Path(os.environ.get('TMPDIR', '/tmp')) / 'opencode'
locks.mkdir(exist_ok=True)
with (locks / 'pt4.lock').open('a') as lock:
    fcntl.flock(lock, fcntl.LOCK_EX)
    for args in [[], [str(p)]]:
        samples = {exe: [] for exe in sys.argv[1:]}
        for i in range(12):
            for exe in list(samples)[::1 if i % 2 else -1]:
                r = subprocess.run(['/usr/bin/time', '-l', exe, *args],
                                   check=True, capture_output=True, text=True)
                rss = int(re.search(r'(\d+)\s+maximum resident', r.stderr)[1])
                if i:
                    samples[exe].append((int(r.stdout)/1000, rss/1048576))
        for exe, values in samples.items():
            ms, mib = zip(*values)
            print(args, exe, statistics.median(ms), max(ms), max(mib))
PY
```
