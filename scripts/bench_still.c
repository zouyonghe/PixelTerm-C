/* From repository root: make -f Makefile -f scripts/bench_still.mk bench-still */
#include <glib/gstdio.h>
#include <unistd.h>

#include "app.h"

static void bench(PixelTermApp *app, ImageRenderer *renderer, const char *path, const char *label,
                  int count, int side) {
    guint8 *pixels = side ? g_malloc0(side * side * 4) : NULL;
    gint64 start = 0;
    for (int i = -1; i < count; i++) {
        if (!i)
            start = g_get_monotonic_time();
        if (app) {
            g_assert_cmpint(app_render_current_image(app), ==, ERROR_NONE);
        } else {
            GString *s = side
                             ? renderer_render_image_data(renderer, pixels, side, side, side * 4, 4)
                             : renderer_render_image_file(renderer, path);
            g_assert_nonnull(s);
            g_string_free(s, TRUE);
        }
    }
    g_printerr("%s %.2f us/frame\n", label, (g_get_monotonic_time() - start) / (double)count);
    g_free(pixels);
}

int main(void) {
    chafa_set_n_threads(1);
    PixelTermApp *app = app_create();
    app->image_files = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(app->image_files, g_strdup("tests/fixtures/terminal-startup.png"));
    app->total_images = 1;
    app->current_index = 0;
    app->term_width = 32;
    app->term_height = 14;
    app->image_zoom = 2.0;
    app->render_profile = render_profile_default();
    app->render_profile.protocol = RENDER_PROTOCOL_TEXT;
    app->render_profile.work_factor = 1;
    RendererConfig config = {
        .max_width = 16,
        .max_height = 8,
        .preserve_aspect_ratio = TRUE,
        .color_space = CHAFA_COLOR_SPACE_RGB,
        .profile = app->render_profile,
        .dither_mode = CHAFA_DITHER_MODE_NONE,
        .color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE,
        .optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES,
    };
    config.profile.gamma = 1.5;
    ImageRenderer *r = renderer_create();
    g_assert_cmpint(renderer_initialize(r, &config), ==, ERROR_NONE);
    gchar *path = NULL;
    int fd = g_file_open_tmp("pixelterm-bench-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    GdkPixbuf *png = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 3840, 2160);
    gdk_pixbuf_fill(png, 0x8742c3ff);
    g_assert_true(gdk_pixbuf_save(png, path, "png", NULL, NULL));
    g_object_unref(png);
    for (int i = 0; i < 5; i++) {
        bench(app, NULL, NULL, "zoom", 300, 0);
        r->config.profile.color_enhance = COLOR_ENHANCE_OFF;
        bench(NULL, r, NULL, "gamma32", 3000, 32);
        bench(NULL, r, NULL, "gamma1024", 30, 1024);
        bench(NULL, r, path, "png-gamma", 3, 0);
        r->config.profile.color_enhance = COLOR_ENHANCE_VIVID;
        bench(NULL, r, path, "png-both", 3, 0);
    }
    g_remove(path);
    g_free(path);
    renderer_destroy(r);
    app_destroy(app);
}
