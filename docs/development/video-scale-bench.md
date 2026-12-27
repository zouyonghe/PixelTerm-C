# Video playback scaling benchmark

Apple M1 Pro, macOS, default `-O2` build, baseline `4cda245`. The test drains the
real decode and render queues without playback pacing or terminal writes. Input:
32 frames of 3840×2160 YUV420 with a repeating luma ramp, 120×40 cells, 10×20
fallback cell pixels. All 1,152 output frames used a 120×34 canvas. Direct Kitty
used RGB24 at 1200×675 (2,430,000 bytes per queued pixel buffer, down from
33,177,600); the separate full-size seek buffer remains allocated.

Mean microseconds per frame, three alternating runs per build. Discard the first
four observations of each stage per mode per run (84 samples per mode per stage). The
sum measures worker time; stages overlap, so it does not measure FPS or latency.

| Mode | Convert before → after | Render before → after | Sum before → after |
| --- | ---: | ---: | ---: |
| Text | 2631 → 6031 | 17854 → 4334 | 20485 → 10365 |
| Direct Kitty | 1908 → 5725 | 16246 → 1046 | 18154 → 6771 |
| Kitty SHM | 1833 → 1857 | 1110 → 1170 | 2943 → 3027 |
| Text, gamma 1.5 | 2167 → 6064 | 28637 → 5192 | 30804 → 11256 |
| Sixel | 2046 → 5918 | 13556 → 3378 | 15602 → 9296 |
| iTerm2 | 2409 → 6000 | 23250 → 11874 | 25659 → 17874 |

An earlier SHM experiment increased the sum from 3879 to 6283 µs. Default SHM
therefore keeps its fused nearest-neighbour copy. Adjusted Kitty frames use
Chafa so gamma and vivid are applied. Scaling precedes color adjustment, so
pixel values can differ from full-resolution adjustment followed by resampling.

The decode-thread, pre-scaled RGB24 path applies only to raw video; compressed
Direct Kitty still scales and converts to RGB24 on the render thread. On the
benchmark suite's 4K H.264 clip, moving scaling onto the decode thread increased
`video play-off` wall time from 268.6 to 337.5 ms for 24 frames (seven
alternating runs). Keeping compressed Direct Kitty scaling on the render thread
restored overlap. Against `83da87a`, the integrated build with PRs #103–106
measured 262.6 → 262.0 ms off and 384.7 → 379.7 ms vivid (15 alternating runs
after one warmup, medians, 128×36 cells, matching output hashes). These
differences are within run-to-run variation.

Run from the repository root, with stdout redirected for fallback cell sizes.
The temporary directory needs about 400 MiB for the video plus build space.

```sh
set -eu
work=$(mktemp -d "$PWD/.video-bench.XXXXXX")
trap 'rm -rf "$work"' EXIT
git archive 4cda245 | tar -x -C "$work"
cp tests/test_video_player.c "$work/tests/"
unset TMUX STY KONSOLE_VERSION
export PIXELTERM_DEBUG_VIDEO=1 PT_SCALE_Y4M="$work/input.y4m"
python3 - "$PT_SCALE_Y4M" <<'PY'
import sys
with open(sys.argv[1], 'wb') as f:
    f.write(b'YUV4MPEG2 W3840 H2160 F25:1 Ip A1:1 C420jpeg\n')
    for _ in range(32):
        f.write(b'FRAME\n' + bytes(range(256))*32400 + bytes([128])*4147200)
PY
make -C "$work" -B -j6 all bin/pixelterm-tests
make -B -j6 all bin/pixelterm-tests
for i in 1 2 3; do
    PIXELTERM_DEBUG_VIDEO_LOG="$work/pre$i" "$work/bin/pixelterm-tests" -p /bench/scale >"$work/pre$i.tap"
    PIXELTERM_DEBUG_VIDEO_LOG="$work/post$i" bin/pixelterm-tests -p /bench/scale >"$work/post$i.tap"
done
python3 - "$work" <<'PY'
import sys
for build in ('pre', 'post'):
    for stage in ('convert', 'render'):
        runs = []
        for i in range(1, 4):
            with open(f'{sys.argv[1]}/{build}{i}') as log:
                run = [int(line.split()[3][2:]) for line in log if f'worker-{stage}-time' in line]
            assert len(run) == 192
            runs.append(run)
        print(build, stage, [round(sum(sum(run[j+4:j+32]) for run in runs)/84)
                            for j in range(0, 192, 32)])
PY
```
