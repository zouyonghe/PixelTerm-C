#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#include "renderer.h"
#include "renderer_test_internal.h"
#include "pixbuf_utils.h"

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

static void test_renderer_file_render_rereads_path(void) {
    ImageRenderer *renderer = renderer_create();
    g_assert_cmpint(renderer_initialize(renderer, NULL), ==, ERROR_NONE);
    gchar *path = create_png_file();
    GString *result = renderer_render_image_file(renderer, path);
    g_assert_nonnull(result);
    g_assert_true(g_file_set_contents(path, "invalid image", -1, NULL));
    g_assert_null(renderer_render_image_file(renderer, path));
    g_string_free(result, TRUE);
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

static void test_large_view_matches_serial_scale(void) {
    for (int alpha = 0; alpha <= 1; alpha++) {
        GdkPixbuf *src = gdk_pixbuf_new(GDK_COLORSPACE_RGB, alpha, 8, 2587, 1781);
        guchar *pixels = gdk_pixbuf_get_pixels(src);
        for (gsize i = 0; i < gdk_pixbuf_get_byte_length(src); i++)
            pixels[i] = i * 23 + i / 97;
        GdkPixbuf *expected = gdk_pixbuf_new(GDK_COLORSPACE_RGB, alpha, 8, 1281, 721);
        gdk_pixbuf_scale(src, expected, 0, 0, 1281, 721, -380, -376, 1661.0 / 2587, 1097.0 / 1781,
                         GDK_INTERP_BILINEAR);
        GdkPixbuf *view = pixbuf_utils_scale_view(src, 1661, 1097, 380, 376, 1300, 750);
        g_assert_cmpint(gdk_pixbuf_get_height(view), ==, 721);
        g_assert_cmpint(gdk_pixbuf_get_width(view), ==, 1281);
        for (int y = 0; y < 721; y++) {
            g_assert_cmpmem(gdk_pixbuf_get_pixels(view) + y * gdk_pixbuf_get_rowstride(view),
                            1281 * (3 + alpha),
                            gdk_pixbuf_get_pixels(expected) +
                                y * gdk_pixbuf_get_rowstride(expected),
                            1281 * (3 + alpha));
        }
        g_object_unref(view);
        g_object_unref(expected);
        g_object_unref(src);
    }
}

static void test_pixbuf_utils_load_from_stream_at_scale(void) {
    gchar *path = create_temp_path(".png");
    GdkPixbuf *source = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 8, 4);
    g_assert_nonnull(source);
    gdk_pixbuf_fill(source, 0xff336699);
    GError *error = NULL;
    g_assert_true(gdk_pixbuf_save(source, path, "png", &error, NULL));
    g_assert_no_error(error);
    g_object_unref(source);

    GdkPixbuf *pixbuf = pixbuf_utils_load_from_stream_at_scale(path, 1, 1, &error);

    g_assert_no_error(error);
    g_assert_nonnull(pixbuf);
    g_assert_cmpint(gdk_pixbuf_get_width(pixbuf), ==, 1);
    g_assert_cmpint(gdk_pixbuf_get_height(pixbuf), ==, 1);
    g_object_unref(pixbuf);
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

static void test_renderer_color_enhance_unpadded_last_row(void) {
    /* RGB rows have stride 4, but the final row has only three bytes. */
    const guint8 pixels[] = {120, 80, 70, 0xee, 24, 171, 215};
    const guint8 first[] = {125, 78, 66};
    const guint8 last[] = {5, 178, 230};
    guint8 *adjusted = renderer_color_enhance_copy_for_test(pixels, 1, 2, 4, 3,
                                                            COLOR_ENHANCE_VIVID);
    g_assert_nonnull(adjusted);
    g_assert_cmpmem(adjusted, 3, first, sizeof(first));
    g_assert_cmpmem(adjusted + 4, 3, last, sizeof(last));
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

static void test_renderer_adjustments_apply_gamma_then_vivid_in_one_copy(void) {
    const guint8 pixels[] = {64, 128, 192, 255};
    const guint8 expected[] = {8, 65, 160, 255};
    guint8 *adjusted = renderer_adjustments_copy_for_test(pixels, 1, 1, 4, 4, 2.0,
                                                          COLOR_ENHANCE_VIVID);
    g_assert_nonnull(adjusted);
    g_assert_cmpmem(adjusted, sizeof(expected), expected, sizeof(expected));
    g_free(adjusted);
}

static void test_renderer_vivid_matches_float_reference(void) {
    guint8 pixels[16 * 16 * 16 * 3];
    for (int i = 0; i < 4096; i++) {
        pixels[3 * i] = (i >> 8) * 17;
        pixels[3 * i + 1] = ((i >> 4) & 15) * 17;
        pixels[3 * i + 2] = (i & 15) * 17;
    }
    guint8 *adjusted =
        renderer_adjustments_copy_for_test(pixels, 64, 64, 64 * 3, 3, 1.0, COLOR_ENHANCE_VIVID);
    g_assert_nonnull(adjusted);
    for (gsize i = 0; i < sizeof(pixels); i += 3) {
        double luma = 0.299 * pixels[i] + 0.587 * pixels[i + 1] + 0.114 * pixels[i + 2];
        for (int c = 0; c < 3; c++) {
            double value = luma + (pixels[i + c] - luma) * 1.18;
            int reference = (int)(CLAMP(value, 0.0, 255.0) + 0.5);
            g_assert_cmpint(ABS(adjusted[i + c] - reference), <=, 1);
        }
    }
    g_free(adjusted);
}

static void test_renderer_vivid_fixed_point_preserves_pixel_layout(void) {
    const guint8 pixels[] = {
        0,   0, 85,  17, 120, 80,  70,  255, 0xee, 0xee, 0xee, 0xee,
        255, 0, 127, 0,  64,  128, 192, 81,  0xee, 0xee, 0xee, 0xee,
    };
    const guint8 expected[] = {
        0, 0, 98, 17, 125, 78, 66, 255, 0, 0, 0, 0, 255, 0, 133, 0, 55, 130, 206, 81, 0, 0, 0, 0,
    };

    guint8 *adjusted =
        renderer_adjustments_copy_for_test(pixels, 2, 2, 12, 4, 1.0, COLOR_ENHANCE_VIVID);
    g_assert_nonnull(adjusted);
    g_assert_cmpmem(adjusted, sizeof(expected), expected, sizeof(expected));
    g_free(adjusted);
}

static void test_vivid_vector_tail(void) {
    guint8 rgb[2 * 104], rgba[2 * 140];
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 33; x++) {
            for (int c = 0; c < 3; c++)
                rgb[y * 104 + x * 3 + c] = rgba[y * 140 + x * 4 + c] = (x * 37 + y + c * 79) % 256;
            rgba[y * 140 + x * 4 + 3] = x;
        }
    }
    guint8 *a = renderer_adjustments_copy_for_test(rgb, 33, 2, 104, 3, 1.0, COLOR_ENHANCE_VIVID);
    guint8 *b = renderer_adjustments_copy_for_test(rgba, 33, 2, 140, 4, 1.0, COLOR_ENHANCE_VIVID);
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 33; x++) {
            g_assert_cmpmem(a + y * 104 + x * 3, 3, b + y * 140 + x * 4, 3);
            g_assert_cmpint(b[y * 140 + x * 4 + 3], ==, x);
        }
        g_assert_cmpint(a[y * 104 + 96], !=, rgb[y * 104 + 96]);
        for (int i = 99; i < 104; i++)
            g_assert_cmpint(a[y * 104 + i], ==, 0);
        for (int i = 132; i < 140; i++)
            g_assert_cmpint(b[y * 140 + i], ==, 0);
    }
    g_free(a);
    g_free(b);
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

static void test_renderer_color_enhance_preserves_extra_channels_and_padding(void) {
    const guint8 rgba_pixels[] = {
        32, 96, 160, 17, 160, 96, 32, 231, 0xdd, 0xdd,
    };
    guint8 *rgba_adjusted =
        renderer_color_enhance_copy_for_test(rgba_pixels, 2, 1, 10, 4, COLOR_ENHANCE_VIVID);
    g_assert_nonnull(rgba_adjusted);
    g_assert_cmpuint(rgba_adjusted[3], ==, 17);
    g_assert_cmpuint(rgba_adjusted[7], ==, 231);
    g_assert_cmpuint(rgba_adjusted[8], ==, 0);
    g_assert_cmpuint(rgba_adjusted[9], ==, 0);
    g_free(rgba_adjusted);

    const guint8 pixels[] = {32, 96, 160, 17, 231, 0xee, 0xee, 0xee};
    guint8 *adjusted =
        renderer_color_enhance_copy_for_test(pixels, 1, 1, 8, 5, COLOR_ENHANCE_VIVID);
    g_assert_nonnull(adjusted);
    g_assert_cmpuint(adjusted[3], ==, 17);
    g_assert_cmpuint(adjusted[4], ==, 231);
    g_assert_cmpuint(adjusted[5], ==, 0);
    g_assert_cmpuint(adjusted[6], ==, 0);
    g_assert_cmpuint(adjusted[7], ==, 0);
    g_free(adjusted);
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

static void test_terminal_refresh_modes_and_override(void) {
    ImageRenderer *renderer = renderer_create();
    g_assert_cmpint(renderer_initialize(renderer, NULL), ==, ERROR_NONE);
    renderer->config.profile.protocol = RENDER_PROTOCOL_TEXT;
    renderer->config.color_space = CHAFA_COLOR_SPACE_DIN99D;
    g_assert_cmpint(renderer_update_terminal_size(renderer), ==, ERROR_NONE);
    g_assert_cmpint(chafa_canvas_config_get_color_space(renderer->canvas_config), ==,
                    CHAFA_COLOR_SPACE_DIN99D);

    ChafaCanvasConfig *config = chafa_canvas_config_copy(renderer->canvas_config);
    chafa_canvas_config_set_pixel_mode(config, CHAFA_PIXEL_MODE_KITTY);
    renderer_set_canvas_config_for_test(renderer, config);
    chafa_canvas_config_unref(config);
    g_assert_cmpint(renderer_update_terminal_size(renderer), ==, ERROR_NONE);
    g_assert_cmpint(chafa_canvas_config_get_pixel_mode(renderer->canvas_config), ==,
                    CHAFA_PIXEL_MODE_KITTY);
    g_assert_cmpint(renderer_initialize(renderer, NULL), ==, ERROR_NONE);
    renderer_destroy(renderer);
}

static void test_video_adjustments(void) {
    ImageRenderer *r = renderer_create();
    RendererConfig config = {.max_width = 2, .max_height = 1, .profile = render_profile_default()};
    config.profile.protocol = RENDER_PROTOCOL_KITTY;
    config.profile.gamma = 1.5;
    config.profile.color_enhance = COLOR_ENHANCE_VIVID;
    g_assert_cmpint(renderer_initialize(r, &config), ==, ERROR_NONE);
    guint8 pixels[] = {128, 64, 32, 123, 9, 8, 72, 180, 230, 255};
    guint8 *expected =
        renderer_adjustments_copy_for_test(pixels, 1, 2, 6, 4, 1.5, COLOR_ENHANCE_VIVID);
    GString *s = renderer_render_video_frame(r, pixels, 1, 2, 6, 4, 2, 4);
    g_assert_nonnull(s);
    g_assert_null(r->adjust_buffer);
    g_assert_cmpmem(pixels, 4, expected, 4);
    g_assert_cmpmem(pixels + 6, 4, expected + 6, 4);
    g_assert_cmpuint(pixels[4], ==, 9);
    g_free(expected);
    g_string_free(s, TRUE);
    renderer_destroy(r);
}

static void test_adjustment_cache(void) {
    ImageRenderer *r = renderer_create();
    RendererConfig config = {.max_width = 2, .max_height = 1, .profile = render_profile_default()};
    config.profile.protocol = RENDER_PROTOCOL_TEXT;
    g_assert_cmpint(renderer_initialize(r, &config), ==, ERROR_NONE);
    guint8 pixels[16] = {128, 64, 32, 255};
    guint8 *previous = NULL;
    for (int i = 0; i < 4; i++) {
        r->config.profile.gamma = i == 3 ? 0.5 : 2.0;
        gint side = i == 1 ? 2 : 1;
        GString *s = renderer_render_image_data(r, pixels, side, side, side * 4, 4);
        g_assert_nonnull(s);
        g_string_free(s, TRUE);
        g_assert_cmpuint(r->adjust_capacity, ==, i ? 16 : 4);
        if (i > 1)
            g_assert_true(previous == r->adjust_buffer);
        previous = r->adjust_buffer;
        g_assert_cmpfloat(r->cached_gamma, ==, r->config.profile.gamma);
        g_assert_cmpuint(previous[0], ==, i == 3 ? 181 : 64);
        g_assert_cmpuint(previous[3], ==, 255);
    }
    renderer_destroy(r);
}

static void test_oversized_image_file(gconstpointer data) {
    const gchar *format = data;
    gboolean jpeg = g_str_equal(format, "jpeg");
    gchar *path = create_temp_path(jpeg ? ".jpg" : ".png");
    gint width = jpeg ? 6000 : 4000;
    gint height = jpeg ? 4000 : 6000;
    GdkPixbuf *source = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, width, height);
    gdk_pixbuf_fill(source, 0x804020ff);
    g_assert_true(gdk_pixbuf_save(source, path, format, NULL, NULL));
    g_object_unref(source);

    // Keep the 2x sampling target large enough that only the pixel cap forces scaling.
    gint cell_width, cell_height;
    gdouble font_ratio;
    get_terminal_cell_metrics(&cell_width, &cell_height, &font_ratio);
    RendererConfig config = {.max_width = MAX(480, (3000 + cell_width - 1) / cell_width),
                             .max_height = MAX(135, (3000 + cell_height - 1) / cell_height),
                             .preserve_aspect_ratio = TRUE,
                             .profile = render_profile_default()};
    config.profile.protocol = RENDER_PROTOCOL_TEXT;
    ImageRenderer *renderer = renderer_create();
    g_assert_cmpint(renderer_initialize(renderer, &config), ==, ERROR_NONE);
    GString *output = renderer_render_image_file(renderer, path);
    g_assert_nonnull(output);
    g_assert_cmpuint(output->len, >, 0);
    g_string_free(output, TRUE);
    gint rw, rh;
    renderer_get_rendered_dimensions(renderer, &rw, &rh);
    gint expected_width = config.max_width, expected_height = config.max_height;
    chafa_calc_canvas_geometry(width, height, &expected_width, &expected_height, font_ratio, TRUE,
                               FALSE);
    g_assert_cmpint(rw, ==, expected_width);
    g_assert_cmpint(rh, ==, expected_height);

    renderer->config.profile.gamma = 1.5;
    output = renderer_render_image_file(renderer, path);
    g_assert_nonnull(output);
    // The unscaled PNG stub produces only one padded RGB pixel (4 bytes).
    g_assert_cmpuint(renderer->adjust_capacity, >, 4);
    g_assert_cmpuint(renderer->adjust_capacity, <=, PIXELTERM_MAX_DECODED_PIXELS * 3);
    g_string_free(output, TRUE);
    renderer_destroy(renderer);
}

static void test_large_png_adjustments(void) {
    gchar *path = create_temp_path(".png");
    GdkPixbuf *png = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1024, 512);
    gdk_pixbuf_fill(png, 0x804020ff);
    g_assert_true(gdk_pixbuf_save(png, path, "png", NULL, NULL));
    g_object_unref(png);
    RendererConfig config = {.max_width = 2, .max_height = 1, .profile = render_profile_default()};
    config.profile.protocol = RENDER_PROTOCOL_TEXT;
    for (int i = 0; i < 3; i++) {
        ImageRenderer *r = renderer_create();
        g_assert_cmpint(renderer_initialize(r, &config), ==, ERROR_NONE);
        r->config.profile.gamma = i == 1 ? 1.5 : 1.0;
        r->config.profile.color_enhance = i == 2 ? COLOR_ENHANCE_VIVID : COLOR_ENHANCE_OFF;
        GString *s = renderer_render_image_file(r, path);
        g_assert_nonnull(s);
        g_string_free(s, TRUE);
        /* The unscaled stream stub returns 1x1. The scaled path decodes the actual PNG. */
        if (!i) {
            g_assert_null(r->adjust_buffer);
        } else {
            g_assert_cmpuint(r->adjust_capacity, >, 4);
            g_assert_cmpuint(r->adjust_capacity, <, 1024 * 512 * 3);
        }
        renderer_destroy(r);
    }
}

void register_renderer_tests(void) {
    g_test_add_func("/renderer/adjustment_cache", test_adjustment_cache);
    g_test_add_func("/renderer/video_adjustments", test_video_adjustments);
    g_test_add_func("/renderer/large_png_adjustments", test_large_png_adjustments);
    g_test_add_data_func("/renderer/oversized/jpeg", "jpeg", test_oversized_image_file);
    g_test_add_data_func("/renderer/oversized/png", "png", test_oversized_image_file);
    g_test_add_func("/renderer/canvas/refresh_modes_and_override",
                    test_terminal_refresh_modes_and_override);
    g_test_add_data_func("/renderer/canvas/reuse_text", NULL, test_renderer_canvas_reuse);
    g_test_add_data_func("/renderer/canvas/reuse_kitty", GINT_TO_POINTER(1), test_renderer_canvas_reuse);
    g_test_add_data_func("/renderer/canvas/reuse_sixel", GINT_TO_POINTER(2), test_renderer_canvas_reuse);
    g_test_add_func("/renderer/file_render_rereads_path", test_renderer_file_render_rereads_path);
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
    g_test_add_func("/pixbuf_utils/large_view", test_large_view_matches_serial_scale);
    g_test_add_func("/pixbuf_utils/load_from_stream_at_scale", test_pixbuf_utils_load_from_stream_at_scale);
    g_test_add_func("/renderer/get_image_dimensions/invalid", test_renderer_get_image_dimensions_invalid);
    g_test_add_func("/renderer/is_image_supported", test_renderer_is_image_supported);
    g_test_add_func("/renderer/color_enhance/off_keeps_pixels_unchanged",
                    test_renderer_color_enhance_off_keeps_pixels_unchanged);
    g_test_add_func("/renderer/color_enhance/vivid_boosts_color_separation",
                    test_renderer_color_enhance_vivid_boosts_color_separation);
    g_test_add_func("/renderer/color_enhance/unpadded_last_row",
                    test_renderer_color_enhance_unpadded_last_row);
    g_test_add_func("/renderer/color_enhance/skips_short_pixel_formats",
                    test_renderer_color_enhance_skips_short_pixel_formats);
    g_test_add_func("/renderer/adjustments/gamma_then_vivid",
                    test_renderer_adjustments_apply_gamma_then_vivid_in_one_copy);
    g_test_add_func("/renderer/adjustments/vivid_matches_float_reference",
                    test_renderer_vivid_matches_float_reference);
    g_test_add_func("/renderer/adjustments/vivid_vector_tail", test_vivid_vector_tail);
    g_test_add_func("/renderer/adjustments/fixed_point_vivid_preserves_layout",
                    test_renderer_vivid_fixed_point_preserves_pixel_layout);
    g_test_add_func("/renderer/validate_pixel_data/rejects_short_rowstride",
                    test_renderer_validate_pixel_data_rejects_short_rowstride);
    g_test_add_func("/renderer/validate_pixel_data/rejects_unsupported_channels",
                    test_renderer_validate_pixel_data_rejects_unsupported_channels);
    g_test_add_func("/renderer/validate_pixel_data/accepts_extra_channels",
                    test_renderer_validate_pixel_data_accepts_extra_channels);
    g_test_add_func("/renderer/color_enhance/preserves_extra_channels_and_padding",
                    test_renderer_color_enhance_preserves_extra_channels_and_padding);
    g_test_add_func("/renderer/validate_pixel_data/rejects_large_geometry",
                    test_renderer_validate_pixel_data_rejects_large_geometry);
}
