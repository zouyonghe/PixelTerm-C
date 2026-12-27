# Large still images: decode and zoom

Apple M1 Pro, macOS arm64, GdkPixbuf 2.44.8, `d3f22c2` vs two horizontal
bands on multiple CPUs for crops ≥921,600 pixels. Each process decoded one
3840×2160 image, then scaled 12 centered zooms (1.2–3.2×, capped at 4096)
and 12 diagonal pans at 2.4× into 1280×720. Timings exclude terminal output
and encoding. Eight runs per variant and format, alternating forward/reverse
order under `fcntl.flock` exclusive on `$TMPDIR/opencode/pt4.lock`.
Median / nearest-rank P95 (maximum here); RSS is process peak in MiB.

| Input | Variant | Decode ms | Zoom ms | Pan ms | RSS MiB |
|---|---|---:|---:|---:|---:|
| JPEG | base | 37.77/61.83 | 119.03/121.83 | 127.67/130.28 | 35.98/36.05 |
| JPEG | bands | 37.23/59.58 | 61.17/65.00 | 66.60/68.42 | 36.05/36.11 |
| JPEG | sampled | 47.24/48.93 | 37.01/37.95 | 36.87/37.43 | 21.87/21.94 |
| PNG | base | 67.64/72.75 | 118.73/120.20 | 127.86/128.82 | 35.68/35.73 |
| PNG | bands | 67.18/69.61 | 60.57/62.23 | 65.81/67.44 | 35.73/35.81 |
| PNG | sampled | 93.55/101.84 | 37.01/48.59 | 36.72/37.45 | 39.47/39.48 |

Bands use one extra joined thread per large view. All 24 RGB frames per
format matched base byte for byte. `/pixbuf_utils/large_view` also checks
odd-size, edge-clipped RGB and RGBA against serial bilinear scaling.

**Deferred: tiled source decode.** The current stream loader returns a whole
pixbuf; feeding smaller chunks gives no region selection. A codec-specific
tile reader would need separate seek, boundary and cache tests. As a cheaper
alternative, `SAMPLED=1` tested decoding at first zoom size (1536×864) on
base. Decode slowed and the last pan differed in 2,568,408 JPEG and 2,555,907
PNG channel bytes out of 2,764,800. Keep the full source cache. No source
memory savings claimed.

Reproduce from repository root (fresh `bin/image-fixtures`):

```bash
make -j2 -f benchmarks/Makefile EXTRA_CFLAGS=-Werror bin/benchmarks/image
(cd bin && benchmarks/image setup)
git show d3f22c2:src/pixbuf_utils.c > bin/old.c
for src in bin/old.c src/pixbuf_utils.c; do
  cc -O2 -Wall -Wextra -Werror -Iinclude benchmarks/viewport.c "$src" \
    $(pkg-config --cflags --libs gdk-pixbuf-2.0 gio-2.0) -o bin/$(basename "$src" .c)
done
for img in bin/image-fixtures/4k.{jpg,png}; do
  bin/old "$img"
  bin/pixbuf_utils "$img"
  SAMPLED=1 bin/old "$img"
  cmp <(DUMP=1 bin/old "$img") <(DUMP=1 bin/pixbuf_utils "$img")
done
```

For the eight alternating rounds, run from the same directory:

```python
import fcntl, os, pathlib, subprocess, tempfile
locks = pathlib.Path(tempfile.gettempdir()) / 'opencode'
locks.mkdir(exist_ok=True)
with (locks / 'pt4.lock').open('a') as lock:
    fcntl.flock(lock, fcntl.LOCK_EX)
    for ext in ('jpg', 'png'):
        for i in range(8):
            for name in ['old', 'pixbuf_utils', 'sampled'][::(-1)**i]:
                env = os.environ.copy()
                env.pop('SAMPLED', None)
                env.pop('DUMP', None)
                if name == 'sampled':
                    env['SAMPLED'] = '1'
                exe = 'old' if name == 'sampled' else name
                print(ext, i, name, flush=True)
                subprocess.run(['bin/' + exe, 'bin/image-fixtures/4k.' + ext], env=env, check=True)
```

Stderr: decode, zoom, pan (ms),
`ru_maxrss` (bytes on macOS). Run `make -j2 EXTRA_CFLAGS=-Werror test`.
