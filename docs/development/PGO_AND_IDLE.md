# Profile-guided optimization and idle CPU

Baseline `d3f22c2`, M1 Pro, Apple Clang 21, macOS, `-O2 -Werror`.
Keep the current build defaults. PGO increased the executable from 315,224 to
321,496 bytes and showed no consistent latency win across these workloads.

Set `fixtures=$(mktemp -d)` and run `python3 benchmarks/generate.py "$fixtures"`.
Build application objects with `-fprofile-instr-generate`. Set `profiles=$(mktemp -d)`
and `export LLVM_PROFILE_FILE="$profiles/%p.profraw"`. From `bin/benchmarks`
run `./image render-jpg "$fixtures/image-fixtures"`, `./image scan "$fixtures/image-fixtures/mixed"`,
`./video play-off "$fixtures/clip-4k24.mp4"`, `./micro gamma-gradient-1080p`,
`./preview grid "$fixtures/clip-4k24.mp4"` and `../pixelterm
--version`. Merge the profiles with `xcrun llvm-profdata merge -o app.profdata
"$profiles"/*.profraw`. Recompile application objects with `-fprofile-instr-use=/absolute/path/to/app.profdata`.
Link both sets with the same unprofiled harnesses (separate programs share
the symbol `main`). This training set includes some evaluation workloads.

Nine paired runs, alternating order. Each cell shows baseline → PGO. P95 is
nearest rank (the maximum here); RSS is median process peak, decimal MB,
from `/usr/bin/time -l`. Output hashes matched where available.

| Case | Median ms | P95 ms | RSS MB |
|---|---:|---:|---:|
| gamma-noise-4k | 34.39 → 33.59 | 39.17 → 41.30 | 61.21 → 61.19 |
| render-vivid | 184.54 → 189.76 | 196.30 → 207.66 | 71.71 → 71.63 |
| scan | 60.14 → 60.05 | 79.70 → 66.59 | 11.75 → 11.73 |
| play-off | 264.90 → 263.95 | 274.69 → 278.49 | 140.54 → 148.57 |
| play-vivid | 356.72 → 354.57 | 374.38 → 380.92 | 212.43 → 208.95 |

## Idle check

Seven alternating pairs on an 80×24 pseudo-terminal, 4K JPEG, text protocol,
preloading disabled. After 400 ms of quiet, compare `ps -o time=,rss=` across
one second and check the terminal for further output. Neither build emitted
more data or advanced CPU time at 10 ms resolution (median and P95 both 0).
Median larger of the two RSS samples: 24,944 → 24,976 KiB; P95 25,200 → 25,264
KiB. These are snapshots, not lifetime peaks. The event loop already permits
an indefinite wait with no deadline. No idle-loop change is justified by
this test. It does not measure power, animated content or background preloading.
