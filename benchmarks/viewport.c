#include <stdio.h>
#include <sys/resource.h>

#include "pixbuf_utils.h"

int main(int argc, char **argv) {
    if (argc != 2)
        return 2;
    gint64 start = g_get_monotonic_time();
    GdkPixbuf *src = g_getenv("SAMPLED")
                         ? pixbuf_utils_load_from_stream_at_scale(argv[1], 1536, 864, NULL)
                         : pixbuf_utils_load_from_stream(argv[1], NULL);
    if (!src)
        return 1;
    gint64 decode = g_get_monotonic_time() - start;
    gint64 zoom = 0, pan = 0;
    for (int i = 0; i < 24; i++) {
        int step = i < 12 ? MIN(6 + i, 16) : 12;
        int x = i < 12 ? 128 * (step - 5) : (i - 12) * 160;
        int y = i < 12 ? 72 * (step - 5) : (i - 12) * 90;
        start = g_get_monotonic_time();
        GdkPixbuf *view = pixbuf_utils_scale_view(src, step * 256, step * 144, x, y, 1280, 720);
        gint64 elapsed = g_get_monotonic_time() - start;
        if (!view)
            return 1;
        if (i < 12)
            zoom += elapsed;
        else
            pan += elapsed;
        if (g_getenv("DUMP")) {
            for (int row = 0; row < 720; row++)
                if (fwrite(gdk_pixbuf_get_pixels(view) + row * gdk_pixbuf_get_rowstride(view),
                           1280 * gdk_pixbuf_get_n_channels(view), 1, stdout) != 1)
                    return 1;
        }
        g_object_unref(view);
    }
    g_object_unref(src);
    struct rusage usage;
    if (getrusage(RUSAGE_SELF, &usage))
        return 1;
    fprintf(stderr, "%.3f %.3f %.3f %ld\n", decode / 1000., zoom / 1000., pan / 1000.,
            usage.ru_maxrss);
    return fflush(stdout) != 0;
}
