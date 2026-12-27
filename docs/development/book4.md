# Rapid reverse book turns

On Apple M1 Pro, macOS 27.2.1, timing `g_thread_join` in `finish` with
`g_get_monotonic_time` showed 14 joins totaling 114.3 ms in 15 fast reverse
turns (123.2 ms total), versus 0.27 ms of joins at 30 ms pacing. The wait
includes rendering. A seven-pair trial disabling prefetch reduced fast reverse
median from 8.616 to 8.108 ms/frame but raised paced reverse from 0.700 to
16.369 ms/frame.

The candidate skipped the next worker for single-page reverse turns within
5 ms of the last display. Keep the existing policy: only 15 of 24 pairs
improved and paced reverse tail latency increased. Measure before joining so slow rendering
doesn't look like reading time. Existing workers still join before cache use.
The first turn after a burst may render synchronously before prefetch resumes.

## Reproduce

Fetch the harness from #109 with `git fetch origin pull/109/head` and check out
`54b67b7582c5de55b67465af2955f4c2cccb2de3` in a separate worktree. Its
`tests/bench_book.c` includes all ten modes below.
To recreate the experimental candidate on `54b67b7`, add `gint64 last_display_us`
and `gboolean rapid_turn` to `BookCache` in `src/app_book_cache.c`. Immediately
before `finish(cache)` in `app_book_cache_prepare`, inside the `if (cache)` guard
(add braces), set `cache->rapid_turn =
g_get_monotonic_time() - cache->last_display_us < 5000`. After assigning
`cache->previous` in `app_book_prefetch`, update `cache->last_display_us` from
the same clock. In the backward branch also return for `step == 1 && cache->rapid_turn`.

Build `54b67b7` and candidate separately with
`make -j2 -f Makefile -f tests/bench_book.mk EXTRA_CFLAGS=-Werror bench-book`.
Save each `bin/bench-book` as `base` or `new`. Run from that directory:

```python
import fcntl, os, subprocess
locks = os.path.join(os.environ.get('TMPDIR', '/tmp'), 'opencode')
os.makedirs(locks, exist_ok=True)
with open(os.path.join(locks, 'pt4.lock'), 'a') as lock:
    fcntl.flock(lock, fcntl.LOCK_EX)
    for i in range(24):
        for name in ['base', 'new'][::(-1)**i]:
            with open(name + '.log', 'a') as log:
                subprocess.run(['/usr/bin/time', '-l', './' + name], stdout=log, stderr=log, check=True)
```

Median / nearest-rank p95 of run means (ms/frame, excluding initial frame
and pacing sleeps); RSS is process peak in MiB per run. With 24 pairs p95
is the second-highest run mean. Two batches of 12 pairs, alternating AB/BA.

| Mode | 54b67b7 | Candidate |
|---|---:|---:|
| fast-reverse | 9.578 / 13.826 | 8.993 / 12.168 |
| reverse | 0.683 / 0.806 | 0.655 / 0.922 |
| fast-single | 9.687 / 11.823 | 9.200 / 11.371 |
| single | 0.056 / 0.100 | 0.060 / 0.297 |
| fast-spread | 18.672 / 26.121 | 18.427 / 21.773 |
| spread | 0.060 / 0.458 | 0.058 / 0.120 |
| horizontal | 0.698 / 0.904 | 0.679 / 0.972 |
| fast-skip | 9.788 / 12.033 | 10.397 / 12.296 |
| fast-skip-spread | 21.648 / 26.038 | 21.559 / 28.604 |
| grid | 0.064 / 0.067 | 0.066 / 0.078 |
| RSS | 22.570 / 23.359 | 22.523 / 23.344 |

Fast reverse improved in 15/24 pairs (median paired change −6.21%). Paced
reverse kept prefetch but had a higher p95 and one 7.993 ms/frame run
(baseline max 1.153). Peak RSS across all runs: 24.391 → 23.469 MiB.
