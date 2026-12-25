#include <glib.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/ioctl.h>

#include "renderer.h"
#include "renderer_test_internal.h"

GdkPixbuf *gdk_pixbuf_new_from_stream(GInputStream *stream, GCancellable *cancellable, GError **error) {
    (void)cancellable;
    if (error) {
        *error = NULL;
    }
    if (!stream) {
        return NULL;
    }

    static const guint8 k_png_signature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    guint8 header[8] = {0};
    gssize bytes = g_input_stream_read(stream, header, sizeof(header), NULL, NULL);
    if (bytes < (gssize)sizeof(header)) {
        return NULL;
    }
    if (memcmp(header, k_png_signature, sizeof(header)) != 0) {
        return NULL;
    }

    return gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1, 1);
}

static void remove_path(gpointer data) {
    gchar *path = data;
    if (!path) {
        return;
    }
    g_remove(path);
    g_free(path);
}

static gchar *create_temp_path(const gchar *suffix) {
    gchar *template = g_strdup_printf("%s/pixelterm-renderer-XXXXXX", g_get_tmp_dir());
    int fd = g_mkstemp(template);
    if (fd < 0) {
        g_error("Failed to create temp file");
    }
    close(fd);

    gchar *path = template;
    if (suffix && suffix[0] != '\0') {
        gchar *with_suffix = g_strconcat(template, suffix, NULL);
        if (g_rename(template, with_suffix) == 0) {
            g_free(template);
            path = with_suffix;
        } else {
            g_free(with_suffix);
        }
    }

    g_test_queue_destroy(remove_path, path);
    return path;
}

static gchar *create_png_file(void) {
    static const gchar k_png_base64[] =
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR4nGNg"
        "YAAAAAMAASsJTYQAAAAASUVORK5CYII=";

    gsize len = 0;
    guchar *data = g_base64_decode(k_png_base64, &len);
    if (!data || len == 0) {
        g_error("Failed to decode PNG data");
    }

    gchar *path = create_temp_path(".png");
    GError *error = NULL;
    if (!g_file_set_contents(path, (const gchar *)data, (gssize)len, &error)) {
        g_free(data);
        g_error("Failed to write png: %s", error ? error->message : "unknown error");
    }
    if (error) {
        g_error_free(error);
    }
    g_free(data);
    return path;
}

typedef enum {
    TEST_PATTERN_TOP_HALF = 0,
    TEST_PATTERN_BOTTOM_LEFT_QUARTER,
    TEST_PATTERN_LEFT_HALF
} RendererTestPattern;

typedef struct {
    gunichar code_point;
    gint raw_fg;
    gint raw_bg;
} RenderedCell;

static void fill_test_pattern_rgba(guint8 *pixels, RendererTestPattern pattern) {
    memset(pixels, 0, 8 * 8 * 4);

    for (gint y = 0; y < 8; y++) {
        for (gint x = 0; x < 8; x++) {
            gboolean on = FALSE;
            if (pattern == TEST_PATTERN_TOP_HALF) {
                on = y < 4;
            } else if (pattern == TEST_PATTERN_BOTTOM_LEFT_QUARTER) {
                on = x < 4 && y >= 4;
            } else if (pattern == TEST_PATTERN_LEFT_HALF) {
                on = x < 4;
            }

            guint8 *pixel = pixels + ((y * 8 + x) * 4);
            pixel[0] = on ? 255 : 0;
            pixel[1] = on ? 255 : 0;
            pixel[2] = on ? 255 : 0;
            pixel[3] = 255;
        }
    }
}

static RenderedCell render_test_pattern_cell(TextSymbolMode mode, RendererTestPattern pattern) {
    ImageRenderer *renderer = renderer_create();
    g_assert_nonnull(renderer);

    RendererConfig config = {.max_width = 1,
                             .max_height = 1,
                             .preserve_aspect_ratio = TRUE,
                             .color_space = CHAFA_COLOR_SPACE_RGB,
                             .profile = {.protocol = RENDER_PROTOCOL_TEXT,
                                         .work_factor = 6,
                                         .text_symbol_mode = mode,
                                         .gamma = 1.0},
                             .dither_mode = CHAFA_DITHER_MODE_NONE,
                             .color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE,
                             .optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES};

    g_assert_cmpint(renderer_initialize(renderer, &config), ==, ERROR_NONE);

    guint8 pixels[8 * 8 * 4];
    fill_test_pattern_rgba(pixels, pattern);
    chafa_canvas_draw_all_pixels(renderer->canvas,
                                 CHAFA_PIXEL_RGBA8_UNASSOCIATED,
                                 pixels,
                                 8,
                                 8,
                                 8 * 4);

    RenderedCell cell = {
        .code_point = chafa_canvas_get_char_at(renderer->canvas, 0, 0),
        .raw_fg = 0,
        .raw_bg = 0
    };
    chafa_canvas_get_raw_colors_at(renderer->canvas, 0, 0, &cell.raw_fg, &cell.raw_bg);
    renderer_destroy(renderer);
    return cell;
}

static gboolean rendered_cell_equals(const RenderedCell *a, const RenderedCell *b) {
    return a && b &&
           a->code_point == b->code_point &&
           a->raw_fg == b->raw_fg &&
           a->raw_bg == b->raw_bg;
}

static gboolean rendered_cell_is_left_half_split(const RenderedCell *cell) {
    if (!cell) {
        return FALSE;
    }

    return (cell->code_point == 0x258C && cell->raw_fg == 0xFFFFFF && cell->raw_bg == 0x000000) ||
           (cell->code_point == 0x2590 && cell->raw_fg == 0x000000 && cell->raw_bg == 0xFFFFFF);
}

static void test_renderer_cache_roundtrip(void) {
    ImageRenderer *renderer = renderer_create();
    g_assert_nonnull(renderer);

    GString *rendered = g_string_new("cached");
    renderer_cache_add(renderer, "path", rendered);

    GString *cached = renderer_cache_get(renderer, "path");
    g_assert_nonnull(cached);
    g_assert_cmpstr(cached->str, ==, "cached");

    renderer_cache_clear(renderer);
    g_assert_cmpstr(cached->str, ==, "cached");
    g_string_free(cached, TRUE);
    g_assert_null(renderer_cache_get(renderer, "path"));

    g_string_free(rendered, TRUE);
    renderer_destroy(renderer);
}

static void test_renderer_file_render_does_not_populate_cache(void) {
    ImageRenderer *renderer = renderer_create();
    g_assert_cmpint(renderer_initialize(renderer, NULL), ==, ERROR_NONE);
    gchar *path = create_png_file();
    GString *result = renderer_render_image_file(renderer, path);
    g_assert_nonnull(result);
    g_assert_null(renderer_cache_get(renderer, path));
    g_string_free(result, TRUE);
    renderer_destroy(renderer);
}

static void test_renderer_cache_replaces_previous_path(void) {
    ImageRenderer *renderer = renderer_create();
    GString *rendered = g_string_new("cached");
    renderer_cache_add(renderer, "first", rendered);
    renderer_cache_add(renderer, "second", rendered);
    g_assert_null(renderer_cache_get(renderer, "first"));
    GString *result = renderer_render_image_file(renderer, "second");
    g_assert_nonnull(result);
    g_assert_cmpstr(result->str, ==, "cached");
    g_string_free(result, TRUE);
    g_string_free(rendered, TRUE);
    renderer_destroy(renderer);
}

static void test_renderer_get_rendered_dimensions_defaults(void) {
    ImageRenderer *renderer = renderer_create();
    g_assert_nonnull(renderer);

    renderer->config.max_width = 123;
    renderer->config.max_height = 45;

    gint width = 0;
    gint height = 0;
    renderer_get_rendered_dimensions(renderer, &width, &height);
    g_assert_cmpint(width, ==, 123);
    g_assert_cmpint(height, ==, 45);

    renderer_destroy(renderer);
}

static void test_renderer_is_graphics_mode_false_for_text_mode(void) {
    ImageRenderer *renderer = renderer_create();
    g_assert_nonnull(renderer);

    RendererConfig config = {
        .max_width = 20,
        .max_height = 10,
        .preserve_aspect_ratio = TRUE,
        .color_space = CHAFA_COLOR_SPACE_RGB,
        .profile = {.protocol = RENDER_PROTOCOL_TEXT, .work_factor = 6, .gamma = 1.0},
        .dither_mode = CHAFA_DITHER_MODE_NONE,
        .color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE,
        .optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES};

    g_assert_cmpint(renderer_initialize(renderer, &config), ==, ERROR_NONE);
    g_assert_false(renderer_is_graphics_mode(renderer));

    renderer_destroy(renderer);
}

static void test_renderer_is_graphics_mode_true_for_forced_kitty_mode(void) {
    ImageRenderer *renderer = renderer_create();
    g_assert_nonnull(renderer);

    RendererConfig config = {
        .max_width = 20,
        .max_height = 10,
        .preserve_aspect_ratio = TRUE,
        .color_space = CHAFA_COLOR_SPACE_RGB,
        .profile = {.protocol = RENDER_PROTOCOL_KITTY, .work_factor = 6, .gamma = 1.0},
        .dither_mode = CHAFA_DITHER_MODE_NONE,
        .color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE,
        .optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES};

    g_assert_cmpint(renderer_initialize(renderer, &config), ==, ERROR_NONE);
    g_assert_true(renderer_is_graphics_mode(renderer));

    renderer_destroy(renderer);
}

static void test_renderer_text_symbol_mode_half_reduces_quadrant_detail(void) {
    RenderedCell auto_cell = render_test_pattern_cell(TEXT_SYMBOL_MODE_AUTO, TEST_PATTERN_BOTTOM_LEFT_QUARTER);
    RenderedCell half_cell = render_test_pattern_cell(TEXT_SYMBOL_MODE_HALF, TEST_PATTERN_BOTTOM_LEFT_QUARTER);

    g_assert_false(rendered_cell_equals(&auto_cell, &half_cell));
}

static void test_renderer_text_symbol_mode_quarter_preserves_quadrant_detail(void) {
    RenderedCell auto_cell = render_test_pattern_cell(TEXT_SYMBOL_MODE_AUTO, TEST_PATTERN_BOTTOM_LEFT_QUARTER);
    RenderedCell quarter_cell = render_test_pattern_cell(TEXT_SYMBOL_MODE_QUARTER, TEST_PATTERN_BOTTOM_LEFT_QUARTER);

    g_assert_true(rendered_cell_equals(&auto_cell, &quarter_cell));
}

static void test_renderer_text_symbol_mode_quarter_keeps_exact_half_split(void) {
    RenderedCell quarter_cell = render_test_pattern_cell(TEXT_SYMBOL_MODE_QUARTER, TEST_PATTERN_LEFT_HALF);
    g_assert_true(rendered_cell_is_left_half_split(&quarter_cell));
}

static void test_renderer_get_image_dimensions_valid(void) {
    gchar *path = create_png_file();

    gint width = 0;
    gint height = 0;
    g_assert_cmpint(renderer_get_image_dimensions(path, &width, &height), ==, ERROR_NONE);
    g_assert_cmpint(width, ==, 1);
    g_assert_cmpint(height, ==, 1);
}

static void test_renderer_get_image_dimensions_invalid(void) {
    gint width = 0;
    gint height = 0;
    g_assert_cmpint(renderer_get_image_dimensions(NULL, &width, &height), ==, ERROR_INVALID_IMAGE);
    g_assert_cmpint(renderer_get_image_dimensions("missing.png", NULL, &height), ==, ERROR_INVALID_IMAGE);
    g_assert_cmpint(renderer_get_image_dimensions("missing.png", &width, &height), ==, ERROR_INVALID_IMAGE);

    gchar *path = create_temp_path(".txt");
    GError *error = NULL;
    g_file_set_contents(path, "text", 4, &error);
    if (error) {
        g_error("Failed to write file: %s", error->message);
    }

    g_assert_cmpint(renderer_get_image_dimensions(path, &width, &height), ==, ERROR_INVALID_IMAGE);
}

static void test_renderer_is_image_supported(void) {
    g_assert_true(renderer_is_image_supported("photo.JPG"));
    g_assert_false(renderer_is_image_supported("note.txt"));

    gchar *path = create_png_file();
    g_assert_true(renderer_is_image_supported(path));
}

static void test_renderer_color_enhance_off_keeps_pixels_unchanged(void) {
    const guint8 pixels[] = {120, 80, 70, 255};

    guint8 *adjusted = renderer_color_enhance_copy_for_test(pixels,
                                                            1,
                                                            1,
                                                            4,
                                                            4,
                                                            COLOR_ENHANCE_OFF);

    g_assert_null(adjusted);
    g_assert_cmpuint(pixels[0], ==, 120);
    g_assert_cmpuint(pixels[1], ==, 80);
    g_assert_cmpuint(pixels[2], ==, 70);
    g_assert_cmpuint(pixels[3], ==, 255);
}

static void test_renderer_color_enhance_vivid_boosts_color_separation(void) {
    const guint8 pixels[] = {120, 80, 70, 255};

    guint8 *adjusted = renderer_color_enhance_copy_for_test(pixels,
                                                            1,
                                                            1,
                                                            4,
                                                            4,
                                                            COLOR_ENHANCE_VIVID);

    g_assert_nonnull(adjusted);
    g_assert_cmpuint(adjusted[0], >, pixels[0]);
    g_assert_cmpuint(adjusted[1], <, pixels[1]);
    g_assert_cmpuint(adjusted[2], <, pixels[2]);
    g_assert_cmpuint(adjusted[3], ==, pixels[3]);
    g_assert_cmpuint(adjusted[0], <=, 255);
    g_assert_cmpuint(adjusted[1], <=, 255);
    g_assert_cmpuint(adjusted[2], <=, 255);
    g_free(adjusted);
}

static void test_renderer_color_enhance_skips_short_pixel_formats(void) {
    const guint8 pixels[] = {120, 80};

    guint8 *adjusted = renderer_color_enhance_copy_for_test(pixels,
                                                            1,
                                                            1,
                                                            2,
                                                            2,
                                                            COLOR_ENHANCE_VIVID);

    g_assert_null(adjusted);
}

static void test_renderer_validate_pixel_data_rejects_short_rowstride(void) {
    gsize buffer_size = 0;

    g_assert_false(renderer_validate_pixel_data_for_test(4, 2, 11, 3, &buffer_size));
}

static void test_renderer_validate_pixel_data_rejects_unsupported_channels(void) {
    gsize buffer_size = 0;

    g_assert_false(renderer_validate_pixel_data_for_test(1, 1, 2, 2, &buffer_size));
}

static void test_renderer_validate_pixel_data_accepts_extra_channels(void) {
    gsize buffer_size = 0;

    g_assert_true(renderer_validate_pixel_data_for_test(1, 1, 5, 5, &buffer_size));
    g_assert_cmpuint(buffer_size, ==, 5);
}

static void test_renderer_validate_pixel_data_rejects_large_geometry(void) {
    gsize buffer_size = 0;

    g_assert_false(renderer_validate_pixel_data_for_test(1,
                                                         PIXELTERM_MAX_DECODED_PIXELS + 1,
                                                         3,
                                                         3,
                                                         &buffer_size));
}

static void test_renderer_canvas_reuse(gconstpointer data) {
    ImageRenderer *renderer = renderer_create();
    g_assert_nonnull(renderer);
    gint mode = GPOINTER_TO_INT(data);
    const ChafaPixelMode expected[] = {CHAFA_PIXEL_MODE_SYMBOLS, CHAFA_PIXEL_MODE_KITTY,
                                       CHAFA_PIXEL_MODE_SIXELS};
    renderer->config.profile.protocol = mode == 0   ? RENDER_PROTOCOL_TEXT
                                        : mode == 1 ? RENDER_PROTOCOL_KITTY
                                                    : RENDER_PROTOCOL_SIXEL;
    renderer->config.preserve_aspect_ratio = FALSE;
    renderer->config.max_width = 8;
    renderer->config.max_height = 4;
    g_assert_cmpint(renderer_initialize(renderer, NULL), ==, ERROR_NONE);
    g_assert_cmpint(chafa_canvas_config_get_pixel_mode(renderer->canvas_config), ==,
                    expected[mode]);
    guint8 pixels[] = {255, 0, 0, 255, 0, 0, 255, 255};
    GString *result = renderer_render_image_data(renderer, pixels, 2, 1, 8, 4);
    g_assert_nonnull(result);
    g_assert_cmpuint(result->len, >, 0);
    ChafaCanvas *previous = renderer->canvas;
    chafa_canvas_ref(previous);

    pixels[3] = 0;
    GString *reused = renderer_render_image_data(renderer, pixels, 2, 1, 8, 4);
    g_assert_nonnull(reused);
    g_assert_cmpuint(reused->len, >, 0);
    g_assert_cmpstr(reused->str, !=, result->str);
    g_string_free(result, TRUE);
    g_assert_true(renderer->canvas == previous);

    g_assert_cmpint(renderer_update_terminal_size(renderer), ==, ERROR_NONE);
    g_assert_cmpint(chafa_canvas_config_get_pixel_mode(renderer->canvas_config), ==,
                    expected[mode]);
    renderer->config.max_width = 8;
    renderer->config.max_height = 4;
    GString *fresh = renderer_render_image_data(renderer, pixels, 2, 1, 8, 4);
    g_assert_nonnull(fresh);
    g_assert_true(renderer->canvas == previous);
    g_string_free(fresh, TRUE);
    ChafaCanvas *reference = chafa_canvas_new(chafa_canvas_peek_config(previous));
    g_assert_nonnull(reference);
    chafa_canvas_draw_all_pixels(reference, CHAFA_PIXEL_RGBA8_UNASSOCIATED, pixels, 2, 1, 8);
    fresh = chafa_canvas_print(reference, renderer->term_info);
    g_assert_nonnull(fresh);
    chafa_canvas_unref(reference);
    g_assert_cmpmem(reused->str, reused->len, fresh->str, fresh->len);
    chafa_canvas_unref(previous);
    g_string_free(reused, TRUE);
    g_string_free(fresh, TRUE);

    previous = renderer->canvas;
    chafa_canvas_ref(previous);
    ChafaCanvasConfig *changed = chafa_canvas_config_copy(renderer->canvas_config);
    chafa_canvas_config_set_bg_color(changed, 0x123456);
    renderer_set_canvas_config_for_test(renderer, changed);
    chafa_canvas_config_unref(changed);
    g_assert_cmpint(renderer_setup_canvas(renderer, 2, 1), ==, ERROR_NONE);
    g_assert_true(renderer->canvas != previous);
    g_assert_cmpuint(chafa_canvas_config_get_bg_color(chafa_canvas_peek_config(renderer->canvas)), ==, 0x123456);
    chafa_canvas_unref(previous);

    previous = renderer->canvas;
    chafa_canvas_ref(previous);
    renderer->config.max_width = 0;
    g_assert_cmpint(renderer_setup_canvas(renderer, 2, 1), ==, ERROR_CHAFA_INIT);
    gint width, height;
    renderer_get_rendered_dimensions(renderer, &width, &height);
    g_assert_cmpint(width, ==, 8);
    g_assert_cmpint(height, ==, 4);
    renderer->config.max_width = 8;
    g_assert_cmpint(renderer_setup_canvas(renderer, 2, 1), ==, ERROR_NONE);
    g_assert_true(renderer->canvas == previous);

    renderer->config.max_width = 9;
    g_assert_cmpint(renderer_setup_canvas(renderer, 2, 1), ==, ERROR_NONE);
    g_assert_true(renderer->canvas != previous);
    chafa_canvas_unref(previous);
    renderer_destroy(renderer);
}

static void test_terminal_refresh_invalidates_on_cell_change(void) {
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    g_assert_cmpint(master, >=, 0);
    g_assert_cmpint(grantpt(master), ==, 0);
    g_assert_cmpint(unlockpt(master), ==, 0);
    int slave = open(ptsname(master), O_RDWR | O_NOCTTY);
    g_assert_cmpint(slave, >=, 0);
    fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    g_assert_cmpint(saved, >=, 0);
    g_assert_cmpint(dup2(slave, STDOUT_FILENO), ==, STDOUT_FILENO);
    struct winsize size = {.ws_col = 80, .ws_row = 24, .ws_xpixel = 800, .ws_ypixel = 480};
    g_assert_cmpint(ioctl(slave, TIOCSWINSZ, &size), ==, 0);
    ImageRenderer *renderer = renderer_create();
    g_assert_cmpint(renderer_initialize(renderer, NULL), ==, ERROR_NONE);
    g_assert_cmpint(renderer_update_terminal_size(renderer), ==, ERROR_NONE);
    GString *cached = g_string_new("old output");
    renderer_cache_add(renderer, "image", cached);
    g_assert_cmpint(renderer_update_terminal_size(renderer), ==, ERROR_NONE);
    GString *retained_entry = renderer_cache_get(renderer, "image");
    gboolean retained = retained_entry != NULL;
    if (retained_entry) {
        g_assert_cmpstr(retained_entry->str, ==, "old output");
        g_string_free(retained_entry, TRUE);
    }
    size.ws_xpixel *= 2;
    size.ws_ypixel *= 2;
    g_assert_cmpint(ioctl(slave, TIOCSWINSZ, &size), ==, 0);
    g_assert_cmpint(renderer_update_terminal_size(renderer), ==, ERROR_NONE);
    g_assert_cmpint(dup2(saved, STDOUT_FILENO), ==, STDOUT_FILENO);
    close(saved);
    close(slave);
    close(master);
    g_assert_true(retained);
    g_assert_null(renderer_cache_get(renderer, "image"));
    g_string_free(cached, TRUE);
    renderer_destroy(renderer);
}

static void test_terminal_refresh_cache_and_override(void) {
    ImageRenderer *renderer = renderer_create();
    g_assert_cmpint(renderer_initialize(renderer, NULL), ==, ERROR_NONE);
    GString *cached = g_string_new("old output");
    renderer_cache_add(renderer, "image", cached);
    renderer->config.profile.protocol = RENDER_PROTOCOL_TEXT;
    renderer->config.color_space = CHAFA_COLOR_SPACE_DIN99D;
    g_assert_cmpint(renderer_update_terminal_size(renderer), ==, ERROR_NONE);
    g_assert_null(renderer_cache_get(renderer, "image"));

    ChafaCanvasConfig *config = chafa_canvas_config_copy(renderer->canvas_config);
    chafa_canvas_config_set_pixel_mode(config, CHAFA_PIXEL_MODE_KITTY);
    renderer_set_canvas_config_for_test(renderer, config);
    chafa_canvas_config_unref(config);
    g_assert_cmpint(renderer_update_terminal_size(renderer), ==, ERROR_NONE);
    g_assert_cmpint(chafa_canvas_config_get_pixel_mode(renderer->canvas_config), ==, CHAFA_PIXEL_MODE_KITTY);
    renderer_cache_add(renderer, "image", cached);
    g_assert_cmpint(renderer_initialize(renderer, NULL), ==, ERROR_NONE);
    g_assert_null(renderer_cache_get(renderer, "image"));
    g_string_free(cached, TRUE);
    renderer_destroy(renderer);
}

void register_renderer_tests(void) {
    g_test_add_func("/renderer/canvas/refresh_invalidates_on_cell_change", test_terminal_refresh_invalidates_on_cell_change);
    g_test_add_func("/renderer/canvas/refresh_cache_and_override", test_terminal_refresh_cache_and_override);
    g_test_add_data_func("/renderer/canvas/reuse_text", NULL, test_renderer_canvas_reuse);
    g_test_add_data_func("/renderer/canvas/reuse_kitty", GINT_TO_POINTER(1), test_renderer_canvas_reuse);
    g_test_add_data_func("/renderer/canvas/reuse_sixel", GINT_TO_POINTER(2), test_renderer_canvas_reuse);
    g_test_add_func("/renderer/cache_roundtrip", test_renderer_cache_roundtrip);
    g_test_add_func("/renderer/file_render_does_not_populate_cache", test_renderer_file_render_does_not_populate_cache);
    g_test_add_func("/renderer/cache_replaces_previous_path", test_renderer_cache_replaces_previous_path);
    g_test_add_func("/renderer/get_rendered_dimensions", test_renderer_get_rendered_dimensions_defaults);
    g_test_add_func("/renderer/is_graphics_mode/text_mode",
                    test_renderer_is_graphics_mode_false_for_text_mode);
    g_test_add_func("/renderer/is_graphics_mode/forced_kitty_mode",
                    test_renderer_is_graphics_mode_true_for_forced_kitty_mode);
    g_test_add_func("/renderer/text_symbol_mode/half_reduces_quadrant_detail",
                    test_renderer_text_symbol_mode_half_reduces_quadrant_detail);
    g_test_add_func("/renderer/text_symbol_mode/quarter_preserves_quadrant_detail",
                    test_renderer_text_symbol_mode_quarter_preserves_quadrant_detail);
    g_test_add_func("/renderer/text_symbol_mode/quarter_keeps_exact_half_split",
                    test_renderer_text_symbol_mode_quarter_keeps_exact_half_split);
    g_test_add_func("/renderer/get_image_dimensions/valid", test_renderer_get_image_dimensions_valid);
    g_test_add_func("/renderer/get_image_dimensions/invalid", test_renderer_get_image_dimensions_invalid);
    g_test_add_func("/renderer/is_image_supported", test_renderer_is_image_supported);
    g_test_add_func("/renderer/color_enhance/off_keeps_pixels_unchanged",
                    test_renderer_color_enhance_off_keeps_pixels_unchanged);
    g_test_add_func("/renderer/color_enhance/vivid_boosts_color_separation",
                    test_renderer_color_enhance_vivid_boosts_color_separation);
    g_test_add_func("/renderer/color_enhance/skips_short_pixel_formats",
                    test_renderer_color_enhance_skips_short_pixel_formats);
    g_test_add_func("/renderer/validate_pixel_data/rejects_short_rowstride",
                    test_renderer_validate_pixel_data_rejects_short_rowstride);
    g_test_add_func("/renderer/validate_pixel_data/rejects_unsupported_channels",
                    test_renderer_validate_pixel_data_rejects_unsupported_channels);
    g_test_add_func("/renderer/validate_pixel_data/accepts_extra_channels",
                    test_renderer_validate_pixel_data_accepts_extra_channels);
    g_test_add_func("/renderer/validate_pixel_data/rejects_large_geometry",
                    test_renderer_validate_pixel_data_rejects_large_geometry);
}
