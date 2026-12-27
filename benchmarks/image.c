#include <gdk-pixbuf/gdk-pixbuf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "browser.h"
#include "renderer.h"
#include "text_utils.h"

#define FIXTURES "image-fixtures"
#define MIXED FIXTURES "/mixed"
#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            fprintf(stderr, "image:%d: failed: %s\n", __LINE__, #expr);                            \
            exit(EXIT_FAILURE);                                                                    \
        }                                                                                          \
    } while (0)

enum { WIDTH = 3840, HEIGHT = 2160, SAMPLES = 16, IMAGES = 1024, OTHER = 512, DIRS = 100 };
enum { RGBA_WIDTH = 1920, RGBA_HEIGHT = 1080, FRAMES = 24 };

static char *image_path(guint i) {
    return g_strdup_printf(MIXED "/%04u.%s", i, i % 2 ? "png" : "jpg");
}

static void setup(void) {
    // Own a fresh directory before writing anything, even when run outside the runner.
    CHECK(mkdir(FIXTURES, 0700) == 0);
    CHECK(mkdir(MIXED, 0700) == 0);
    GdkPixbuf *pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, WIDTH, HEIGHT);
    CHECK(pixbuf);
    guint32 seed = 0x12345678;
    for (int y = 0; y < HEIGHT; ++y) {
        guchar *row = gdk_pixbuf_get_pixels(pixbuf) + y * gdk_pixbuf_get_rowstride(pixbuf);
        for (int x = 0; x < WIDTH; ++x) {
            seed = seed * 1664525u + 1013904223u;
            int grain = seed >> 27;
            *row++ = x * 224 / WIDTH + grain;
            *row++ = y * 224 / HEIGHT + grain;
            *row++ = ((x / 64 ^ y / 64) & 7) * 32 + grain;
        }
    }
    CHECK(gdk_pixbuf_save(pixbuf, FIXTURES "/4k.jpg", "jpeg", NULL, "quality", "90", NULL));
    CHECK(gdk_pixbuf_save(pixbuf, FIXTURES "/4k.png", "png", NULL, "compression", "6", NULL));
    g_object_unref(pixbuf);

    CHECK(g_file_set_contents(FIXTURES "/note.txt", "not an image\n", -1, NULL));
    for (guint i = 0; i < IMAGES; ++i) {
        char *path = image_path(i);
        CHECK(link(i % 2 ? FIXTURES "/4k.png" : FIXTURES "/4k.jpg", path) == 0);
        g_free(path);
    }
    const char *suffixes[] = {"txt", "bin", "png"};
    for (int i = 0; i < OTHER; ++i) {
        char *path = g_strdup_printf(MIXED "/note-%04d.%s", i, suffixes[i % 3]);
        CHECK(link(FIXTURES "/note.txt", path) == 0);
        g_free(path);
    }
    for (int i = 0; i < DIRS; ++i) {
        char *path = g_strdup_printf(MIXED "/d%03d", i);
        CHECK(mkdir(path, 0700) == 0);
        g_free(path);
    }
}

static void scan(const char *dir) {
    FileBrowser *browser = browser_create();
    CHECK(browser);
    gint64 start = g_get_monotonic_time();
    ErrorCode error = browser_scan_directory(browser, dir ? dir : MIXED);
    gint64 elapsed = g_get_monotonic_time() - start;
    CHECK(error == ERROR_NONE);
    GPtrArray *files = browser_get_all_files(browser);
    CHECK(files && files->len && browser_get_total_files(browser) == (gint)files->len);
    CHECK(dir || files->len == IMAGES);
    for (guint i = 0; i < files->len; ++i) {
        if (dir) {
            CHECK(!i || compare_path_basenames_aabb(&files->pdata[i - 1], &files->pdata[i]) < 0);
        } else {
            char *expected = image_path(i);
            CHECK(strcmp(files->pdata[i], expected) == 0);
            g_free(expected);
        }
    }
    printf("ms=%.3f files=%u\n", elapsed / 1000.0, files->len);
    browser_destroy(browser);
}

static GPtrArray *photos(const char *dir, gboolean jpg, gboolean png) {
    GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
    if (!dir) {
        for (guint i = 0; i < SAMPLES; ++i)
            g_ptr_array_add(files, image_path(jpg && png ? i : 2 * i + png));
        return files;
    }

    GDir *reader = g_dir_open(dir, 0, NULL);
    CHECK(reader);
    const char *name;
    while ((name = g_dir_read_name(reader))) {
        const char *ext = strrchr(name, '.');
        if (!ext)
            continue;
        if ((jpg && (!g_ascii_strcasecmp(ext, ".jpg") || !g_ascii_strcasecmp(ext, ".jpeg"))) ||
            (png && !g_ascii_strcasecmp(ext, ".png"))) {
            char *path = g_build_filename(dir, name, NULL);
            if (g_file_test(path, G_FILE_TEST_IS_REGULAR))
                g_ptr_array_add(files, path);
            else
                g_free(path);
        }
    }
    g_dir_close(reader);
    CHECK(files->len > 0);
    g_ptr_array_sort(files, compare_path_basenames_aabb);
    return files;
}

static ImageRenderer *create_renderer(gboolean vivid, gboolean rgba) {
    ImageRenderer *renderer = renderer_create();
    CHECK(renderer);
    RendererConfig config = renderer->config;
    config.max_width = vivid ? 80 : 16;
    config.max_height = vivid ? 24 : 8;
    config.profile.protocol = RENDER_PROTOCOL_TEXT;
    config.profile.work_factor = rgba ? 9 : 6;
    config.profile.gamma = vivid ? 1.6 : 1.0;
    config.profile.color_enhance = vivid ? COLOR_ENHANCE_VIVID : COLOR_ENHANCE_OFF;
    CHECK(renderer_initialize(renderer, &config) == ERROR_NONE &&
          !renderer_is_graphics_mode(renderer));
    return renderer;
}

static void run_images(const char *label, const char *dir) {
    gboolean probe = g_str_has_prefix(label, "probe-");
    gboolean rgba = !strcmp(label, "rgba");
    gboolean vivid = !strcmp(label, "render-vivid");
    gboolean both = vivid || !strcmp(label, "render-mixed");
    gboolean jpg = both || !strcmp(label, "probe-jpg") || !strcmp(label, "render-jpg");
    gboolean png = both || !strcmp(label, "probe-png") || !strcmp(label, "render-png");
    CHECK(jpg || png || rgba);

    GPtrArray *files = NULL;
    guint8 *pixels = NULL;
    if (rgba) {
        const int size = RGBA_WIDTH * RGBA_HEIGHT * 4;
        pixels = g_malloc(size);
        for (int i = 0; i < size; ++i)
            pixels[i] = i * 17 + i / 4096;
    } else {
        files = photos(dir, jpg, png);
    }
    ImageRenderer *renderer = probe ? NULL : create_renderer(vivid || rgba, rgba);
    guint count = rgba ? FRAMES : files->len;
    gint64 elapsed = 0;
    gsize bytes = 0;
    guint32 hash = 0;
    gint width = 0, height = 0;
    for (guint i = 0; i < count; ++i) {
        const char *path = rgba ? NULL : files->pdata[i];
        width = height = 0;
        if (probe) {
            gint64 start = g_get_monotonic_time();
            ErrorCode error = renderer_get_image_dimensions(path, &width, &height);
            elapsed += g_get_monotonic_time() - start;
            CHECK(error == ERROR_NONE && width > 0 && height > 0);
            CHECK(dir || (width == WIDTH && height == HEIGHT));
            continue;
        }

        if (rgba)
            pixels[0] = i;
        gint64 start = g_get_monotonic_time();
        GString *text = rgba ? renderer_render_image_data(renderer, pixels, RGBA_WIDTH, RGBA_HEIGHT,
                                                          RGBA_WIDTH * 4, 4)
                             : renderer_render_image_file(renderer, path);
        elapsed += g_get_monotonic_time() - start;
        CHECK(text && text->len && g_utf8_validate(text->str, text->len, NULL));
        renderer_get_rendered_dimensions(renderer, &width, &height);
        CHECK(width > 0 && width <= renderer->config.max_width);
        CHECK(height > 0 && height <= renderer->config.max_height);
        bytes += text->len;
        for (gsize j = 0; j < text->len; ++j)
            hash = hash * 31 + (guint8)text->str[j];
        g_string_free(text, TRUE);
    }
    printf("ms=%.3f count=%u geometry=%dx%d output_bytes=%zu hash=%u\n", elapsed / 1000.0, count,
           width, height, bytes, hash);
    if (renderer)
        renderer_destroy(renderer);
    if (files)
        g_ptr_array_unref(files);
    g_free(pixels);
}

int main(int argc, char **argv) {
    CHECK(argc == 2 || argc == 3);
    const char *dir = argc == 3 ? argv[2] : NULL;
    if (!strcmp(argv[1], "setup")) {
        gint64 start = g_get_monotonic_time();
        if (dir)
            g_ptr_array_unref(photos(dir, TRUE, TRUE));
        else
            setup();
        printf("ms=%.3f generated=%d\n", (g_get_monotonic_time() - start) / 1000.0, !dir);
    } else if (!strcmp(argv[1], "scan")) {
        scan(dir);
    } else {
        run_images(argv[1], dir);
    }
    return 0;
}
