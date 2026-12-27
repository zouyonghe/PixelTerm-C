/* Run bin/benchmarks/soak [rounds] directly to see memory fields; run.py summarizes ms. */
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif

#include "preloader.h"
#include "renderer.h"

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            fprintf(stderr, "soak:%d: %s\n", __LINE__, #expr);                                     \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

enum { FILES = 32, LIMIT = 16, WIDTH = 80, HEIGHT = 24 };

static char paths[FILES][sizeof "soak-XXXXXX"];
static int created;

static void cleanup(void) {
    while (created > 0)
        unlink(paths[--created]);
}

static long rss_kib(void) {
#ifdef __APPLE__
    mach_task_basic_info_data_t info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    CHECK(task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &count) ==
          KERN_SUCCESS);
    return (long)(info.resident_size / 1024);
#elif defined(__linux__)
    FILE *fp = fopen("/proc/self/statm", "r");
    long pages, page_size = sysconf(_SC_PAGESIZE);
    CHECK(fp && fscanf(fp, "%*s%ld", &pages) == 1 && page_size > 0);
    fclose(fp);
    return pages * (page_size / 1024);
#else
    return -1;
#endif
}

int main(int argc, char **argv) {
    char *end = NULL;
    long rounds = argc == 2 ? strtol(argv[1], &end, 10) : 64;
    if (argc > 2 || (end && *end) || rounds < 1 || rounds > 1000000) {
        fprintf(stderr, "usage: soak [rounds: 1..1000000]\n");
        return 2;
    }
    ImageRenderer *renderer = renderer_create();
    ImagePreloader *cache = preloader_create();
    CHECK(renderer && cache);
    cache->max_cache_size = LIMIT;
    RendererConfig config = renderer->config;
    config.max_width = WIDTH;
    config.max_height = HEIGHT;
    config.profile.protocol = RENDER_PROTOCOL_TEXT;
    config.profile.work_factor = 1;
    CHECK(renderer_initialize(renderer, &config) == ERROR_NONE);

    CHECK(atexit(cleanup) == 0);
    GdkPixbuf *image = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 320, 180);
    CHECK(image);
    for (int i = 0; i < FILES; i++) {
        g_strlcpy(paths[i], "soak-XXXXXX", sizeof paths[i]);
        int fd = g_mkstemp(paths[i]);
        CHECK(fd >= 0);
        created++;
        CHECK(close(fd) == 0);
        gdk_pixbuf_fill(image, (guint32)i * 0x79b90000u + 0x55ff);
        CHECK(gdk_pixbuf_save(image, paths[i], "png", NULL, NULL));
    }
    g_object_unref(image);

    long hits = 0, warm = 0;
    gint64 start = 0;
    for (long round = 0; round <= rounds; round++) {
        for (int step = 0; step < 2 * FILES; step++) {
            const char *path = paths[step < FILES ? step : 2 * FILES - 1 - step];
            GBytes *bytes =
                preloader_ref_cached_image(cache, path, WIDTH, HEIGHT, NULL, NULL, NULL);
            if (bytes) {
                CHECK(g_bytes_get_size(bytes) > 0);
                g_bytes_unref(bytes);
                hits++;
            } else {
                PreloadFileSignature sig = preload_file_signature(path);
                GString *text = renderer_render_image_file(renderer, path);
                gint w, h;
                renderer_get_rendered_dimensions(renderer, &w, &h);
                CHECK(sig.valid && text && text->len && w > 0 && h > 0);
                preloader_cache_take(cache, path, text, w, h, FALSE, WIDTH, HEIGHT, sig);
            }
            CHECK(g_hash_table_size(cache->preload_cache) <= LIMIT);
            CHECK(cache->lru_queue->length == g_hash_table_size(cache->preload_cache));
        }
        CHECK(cache->lru_queue->length == LIMIT);
        // After warmup each reversal revisits exactly LIMIT cached files.
        if (!round) {
            CHECK(hits == LIMIT);
            hits = 0;
            warm = rss_kib();
            start = g_get_monotonic_time();
        }
    }
    gint64 elapsed = g_get_monotonic_time() - start;
    long steps = rounds * 2 * FILES, final = rss_kib();
    CHECK(hits == rounds * 2 * LIMIT);
    struct rusage usage;
    CHECK(getrusage(RUSAGE_SELF, &usage) == 0);
    long peak = usage.ru_maxrss;
#ifdef __APPLE__
    peak /= 1024;
#endif
    printf("ms=%.3f steps=%ld hits=%ld renders=%ld entries=%u warm_rss_kib=%ld final_rss_kib=%ld "
           "growth_kib=%ld peak_rss_kib=%ld\n",
           elapsed / 1000.0, steps, hits, steps - hits, cache->lru_queue->length, warm, final,
           warm < 0 ? -1 : final - warm, peak);
    preloader_destroy(cache);
    renderer_destroy(renderer);
    while (created > 0)
        CHECK(unlink(paths[--created]) == 0);
    return 0;
}
