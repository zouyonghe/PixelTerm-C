#include <math.h>
#include <stdio.h>
#include <string.h>

#include "renderer_test_internal.h"

enum Pattern { GRADIENT, BLOCK, NOISE };

static void fill_rgb(guint8 *pixels, int width, int height, enum Pattern pattern) {
    guint32 rng = 0x12345678;
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++, pixels += 3) {
            if (pattern == GRADIENT) {
                pixels[0] = x * 255 / width;
                pixels[1] = y * 255 / height;
                pixels[2] = (x + y) % 256;
            } else if (pattern == BLOCK) {
                int base = ((x / 24 + y / 24) & 1) ? 220 : 32;
                pixels[0] = base;
                pixels[1] = base + y % 36;
                pixels[2] = base + x % 36;
            } else {
                for (int c = 0; c < 3; c++) {
                    rng ^= rng << 13;
                    rng ^= rng >> 17;
                    rng ^= rng << 5;
                    pixels[c] = (guint8)rng;
                }
            }
        }
    }
}

static int gamma_vivid(int width, int height, enum Pattern pattern, double gamma) {
    gsize bytes = (gsize)width * height * 3;
    guint8 *src = g_malloc(bytes);
    fill_rgb(src, width, height, pattern);

    gint64 start = g_get_monotonic_time();
    guint8 *out = renderer_adjustments_copy_for_test(src, width, height, width * 3, 3, gamma,
                                                     COLOR_ENHANCE_VIVID);
    gint64 elapsed = g_get_monotonic_time() - start;
    if (!out) {
        g_free(src);
        return 1;
    }

    // Untimed floating-point reference, with the same tolerance as test_renderer.c.
    guint8 lut[256];
    for (int i = 0; i < 256; i++)
        lut[i] = (guint8)(pow(i / 255.0, gamma) * 255 + 0.5);
    int max_delta = 0;
    gsize changed = 0, total_delta = 0;
    for (gsize i = 0; i < bytes; i += 3) {
        double luma = 0.299 * lut[src[i]] + 0.587 * lut[src[i + 1]] + 0.114 * lut[src[i + 2]];
        for (int c = 0; c < 3; c++) {
            double value = luma + (lut[src[i + c]] - luma) * 1.18;
            int reference = (int)(CLAMP(value, 0.0, 255.0) + 0.5);
            int delta = ABS(out[i + c] - reference);
            max_delta = MAX(max_delta, delta);
            total_delta += delta;
            changed += delta != 0;
        }
    }
    g_free(out);
    g_free(src);
    if (elapsed <= 0 || max_delta > 1) {
        fprintf(stderr, "gamma + VIVID: elapsed_us=%" G_GINT64_FORMAT " max_delta=%d\n", elapsed,
                max_delta);
        return 1;
    }
    printf("ms=%.3f simulated=0 width=%d height=%d max_delta=%d changed=%zu mae=%.6f\n",
           elapsed / 1000.0, width, height, max_delta, changed, (double)total_delta / bytes);
    return 0;
}

// Simulate only text comparisons; the players also position and emit dirty lines.
enum { ROWS = 50, COLS = 120, FRAMES = 200000 };
typedef char Line[COLS + 1];

static int compare_frame(Line *a, Line *b, gboolean use_memcmp) {
    int equal = 0;
    for (int i = 0; i < ROWS; i++) {
        if (use_memcmp) {
            size_t len = strlen(a[i]);
            equal += len == strlen(b[i]) && memcmp(a[i], b[i], len) == 0;
        } else {
            equal += strcmp(a[i], b[i]) == 0;
        }
    }
    return equal;
}

static int lines(gboolean use_memcmp, gboolean changed) {
    Line a[ROWS] = {0}, b[ROWS];
    for (int i = 0; i < ROWS; i++)
        memset(a[i], 'A' + i % 20, COLS);
    memcpy(b, a, sizeof a);
    if (changed)
        b[ROWS / 2][COLS / 2] = 'Z';

    // Keep the compiler from folding repeated identical frames into a single scan.
    int (*volatile scan)(Line *, Line *, gboolean) = compare_frame;
    int equal = 0;
    gint64 start = g_get_monotonic_time();
    for (int i = 0; i < FRAMES; i++)
        equal += scan(a, b, use_memcmp);
    gint64 elapsed = g_get_monotonic_time() - start;
    if (elapsed <= 0 || equal != FRAMES * (ROWS - changed)) {
        fprintf(stderr, "line comparison failed: equal=%d\n", equal);
        return 1;
    }
    printf("ms=%.3f simulated=1 frames=%d comparisons=%d equal=%d\n", elapsed / 1000.0, FRAMES,
           FRAMES * ROWS, equal);
    return 0;
}

int main(int argc, char **argv) {
    const char *name = argc == 2 ? argv[1] : "";
    if (!strcmp(name, "gamma-gradient-1080p"))
        return gamma_vivid(1920, 1080, GRADIENT, 0.8);
    if (!strcmp(name, "gamma-gradient-4k"))
        return gamma_vivid(3840, 2160, GRADIENT, 0.8);
    if (!strcmp(name, "gamma-block-1080p"))
        return gamma_vivid(1920, 1080, BLOCK, 0.8);
    if (!strcmp(name, "gamma-noise-4k"))
        return gamma_vivid(3840, 2160, NOISE, 0.8);
    if (!strcmp(name, "vivid-noise-4k"))
        return gamma_vivid(3840, 2160, NOISE, 1.0);
    if (!strcmp(name, "lines-strcmp-same"))
        return lines(FALSE, FALSE);
    if (!strcmp(name, "lines-strcmp-changed"))
        return lines(FALSE, TRUE);
    if (!strcmp(name, "lines-memcmp-same"))
        return lines(TRUE, FALSE);
    if (!strcmp(name, "lines-memcmp-changed"))
        return lines(TRUE, TRUE);
    fprintf(stderr, "usage: micro gamma-gradient-1080p|gamma-gradient-4k|gamma-block-1080p|"
                    "gamma-noise-4k|vivid-noise-4k|lines-{strcmp,memcmp}-{same,changed}\n");
    return 2;
}
