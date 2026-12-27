# Kitty direct Base64

Apple M1 Pro, macOS arm64, `-O2 -Werror`, GLib 2.90.3, libavutil 61.19.100.
For 1920×1080 RGB, encoding 3072-byte blocks into a reusable 4097-byte
buffer took 2.632 ms/frame with `g_base64_encode_step` and 0.346 ms with
`av_base64_encode` (medians). The original full command took 2.626 ms in
that run. Packed frames can use libavutil directly in the existing GString:
3072 is divisible by three. Padded rows still stream through GLib to avoid
packing a second copy.

Full command construction and free, d3f22c2 → change. Ten fresh processes
per version, reversing order each pair; 40 frames/process. Times are median
and nearest-rank p95 (maximum here) of process means. RSS is the largest
process peak. No decoding, terminal I/O or display time included.

| Input | Median ms/frame | p95 ms/frame | Peak MiB |
|---|---:|---:|---:|
| RGB 1920×1080 | 2.568 → 0.386 | 2.606 → 0.404 | 24.812 → 24.891 |
| RGBA 1280×720 | 1.532 → 0.227 | 1.550 → 0.244 | 19.141 → 19.219 |
| RGBA 1280×720 + 3 bytes/row | 1.548 → 1.545 | 1.573 → 1.554 | 19.156 → 19.172 |

## Reproduce

Save as `encode.c` in each checkout. Run `make -j2 EXTRA_CFLAGS=-Werror`
then `make -j2 EXTRA_CFLAGS=-Werror -f Makefile -f - encode` with this stdin:

```make
encode: encode.c $(TEST_LINK_OBJECTS)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $(INCLUDES) $(LDFLAGS) -o $@ $^ $(LIBS)
```

```c
#include "kitty_graphics.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
int main(int argc, char **argv) {
    if (argc != 5) return 1;
    int c = atoi(argv[1]), w = atoi(argv[2]), h = atoi(argv[3]);
    int stride = w*c + atoi(argv[4]);
    guint8 *p = g_malloc(stride*h);
    for (int i=0; i<stride*h; i++) p[i] = (i*31+i/13)&255;
    gint64 t = g_get_monotonic_time();
    for (int i=0; i<40; i++) {
        KittyGraphicsFrame *f = c == 3 ?
            kitty_graphics_frame_new_direct_rgb(p,w,h,stride,80,24,42) :
            kitty_graphics_animation_new_direct_rgba(p,w,h,stride,80,24,42,80);
        if (!f) return 1;
        kitty_graphics_frame_free(f);
    }
    gint64 elapsed = g_get_monotonic_time()-t;
    struct rusage r;
    getrusage(RUSAGE_SELF,&r);
    printf("%.3f %.3f\n",elapsed/40000.,r.ru_maxrss/1048576.);
    g_free(p);
}
```

Run with the two executable paths as arguments (macOS RSS units):

```python
import fcntl, os, statistics, subprocess, sys
locks = os.path.join(os.environ.get('TMPDIR', '/tmp'), 'opencode')
os.makedirs(locks, exist_ok=True)
with open(os.path.join(locks, 'pt4.lock'), 'a') as lock:
    fcntl.flock(lock, fcntl.LOCK_EX)
    for args in ('3 1920 1080 0', '4 1280 720 0', '4 1280 720 3'):
        runs = {exe: [] for exe in sys.argv[1:]}
        for i in range(10):
            for exe in list(runs)[::(-1 if i%2 else 1)]:
                row = subprocess.check_output([exe, *args.split()])
                runs[exe].append(tuple(map(float, row.split())))
        for exe, rows in runs.items():
            t, rss = zip(*rows)
            print(args, exe, statistics.median(t), max(t), max(rss))
```
