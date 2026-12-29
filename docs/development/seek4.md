# Text seek preview, 4K24

On macOS (Chafa 1.18.3, libswscale 10.5.100), timing decode, conversion and
render separately on `6ead1cb` gave representative medians of 7.8, 6.0 and
3.3 ms. With 10×20 fallback cells, Chafa reduced the 1200×675 conversion to
120×34 symbols. Targeting their 8×8 sample grids directly gives 960×272
RGBA. Only shrink an already scaled text preview; keep source dimensions for
canvas layout. Graphics and alpha/palette fallback paths are unchanged.

| Build | Median ms | p95 ms | Peak RSS MiB (median / max) | RGBA bytes load / preview |
| --- | ---: | ---: | ---: | ---: |
| d3f22c2 | 16.982 | 19.822 | 92.93 / 102.05 | 33177600 / 33177600 |
| 6ead1cb | 17.706 | 19.440 | 64.16 / 73.28 | 0 / 3240000 |
| Symbol grid | 15.385 | 16.118 | 61.20 / 69.67 | 0 / 1044480 |

Build each with `make -j2 EXTRA_CFLAGS=-Werror bin/pixelterm-tests`. For
`d3f22c2` copy only `bench_seek_preview` and its registration from `6ead1cb`.
Generate `clip-4k24.mp4` into `$FIXTURES` with `python3 benchmarks/generate.py "$FIXTURES"`.
Run without a TTY, reversing build order each round for ten rounds under
`fcntl.flock(open_lock, fcntl.LOCK_EX)` on `os.path.join(tempfile.gettempdir(), 'opencode', 'pt4.lock')`:

```sh
PT_SEEK_VIDEO="$FIXTURES/clip-4k24.mp4" \
  /usr/bin/time -l bin/pixelterm-tests -p /bench/seek/preview
```

Clip SHA-256: `5144d9332ece5d1cb9e0f87fa3ba1dbee6c6dc2cea3dbe70bf827e33c36cce86`.
Each process reports mean µs over 16 previews from zero. Nearest-rank p95
is the slowest process mean here. This excludes terminal writes and random seeks.

Resampling changes colors and glyph selection. Comparing first-frame Chafa
cells against `6ead1cb`, 3845/4080 glyphs matched; on those cells mean
absolute foreground/background channel difference was 2.13/255. The buffer
test checks dark/light bands, canvas geometry, reuse and resize.
