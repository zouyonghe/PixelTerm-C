#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "app_preview_shared_internal.h"
#include "test_output.h"
#include "ui_render_utils.h"

typedef struct {
    gint content_x;
    gint content_y;
    gint content_width;
    gint content_height;
    gint rendered_width;
    gint rendered_height;
    gboolean graphics_mode;
    GString *rendered;
} PreviewCaptureArgs;

typedef struct {
    gint row;
    gint term_width;
    const char *text;
    const char *style;
} UiRowCaptureArgs;

typedef struct {
    gint row;
    gint term_width;
    const HelpSegment *segments;
    gsize count;
} HelpLineCaptureArgs;

typedef struct {
    gint term_width;
    gint term_height;
    UIPanel panel;
} UIPanelCaptureArgs;

static void draw_lines_capture(gpointer user_data) {
    PreviewCaptureArgs *args = (PreviewCaptureArgs *)user_data;
    app_draw_rendered_lines(args->content_x,
                            args->content_y,
                            args->content_width,
                            args->content_height,
                            args->rendered);
}

static void draw_graphics_capture(gpointer user_data) {
    PreviewCaptureArgs *args = (PreviewCaptureArgs *)user_data;
    app_draw_rendered_graphics(args->content_x,
                               args->content_y,
                               args->content_width,
                               args->content_height,
                               args->rendered_width,
                               args->rendered_height,
                               args->rendered);
}

static void draw_preview_content_capture(gpointer user_data) {
    PreviewCaptureArgs *args = (PreviewCaptureArgs *)user_data;
    app_draw_preview_content(args->content_x,
                             args->content_y,
                             args->content_width,
                             args->content_height,
                             args->rendered_width,
                             args->rendered_height,
                             args->graphics_mode,
                             args->rendered);
}

static void draw_centered_row_capture(gpointer user_data) {
    UiRowCaptureArgs *args = (UiRowCaptureArgs *)user_data;
    ui_render_centered_row(args->row, args->term_width, args->text, args->style);
}

static void draw_help_line_capture(gpointer user_data) {
    HelpLineCaptureArgs *args = (HelpLineCaptureArgs *)user_data;
    ui_print_centered_help_line(args->row, args->term_width, args->segments, args->count);
}

static void draw_panel_capture(gpointer user_data) {
    UIPanelCaptureArgs *args = (UIPanelCaptureArgs *)user_data;
    ui_render_panel(args->term_width, args->term_height, &args->panel);
}

static void draw_null_panel_rows_capture(gpointer user_data) {
    (void)user_data;
    UIPanel panel = {
        .title = "Safe Panel",
        .line_count = 1,
        .row_count = 1,
        .min_inner_width = 24,
        .max_inner_width = 46
    };
    ui_render_panel(50, 10, &panel);
}

static gchar *capture_draw_output(gint content_x,
                                  gint content_y,
                                  gint content_width,
                                  gint content_height,
                                  const gchar *text) {
    PreviewCaptureArgs args = {
        .content_x = content_x,
        .content_y = content_y,
        .content_width = content_width,
        .content_height = content_height,
        .rendered = g_string_new(text ? text : "")
    };
    gchar *output = capture_output(draw_lines_capture, &args);
    g_string_free(args.rendered, TRUE);
    return output;
}

static gchar *capture_graphics_output(gint content_x,
                                      gint content_y,
                                      gint content_width,
                                      gint content_height,
                                      gint rendered_width,
                                      gint rendered_height,
                                      const gchar *payload) {
    PreviewCaptureArgs args = {
        .content_x = content_x,
        .content_y = content_y,
        .content_width = content_width,
        .content_height = content_height,
        .rendered_width = rendered_width,
        .rendered_height = rendered_height,
        .rendered = g_string_new(payload ? payload : "")
    };
    gchar *output = capture_output(draw_graphics_capture, &args);
    g_string_free(args.rendered, TRUE);
    return output;
}

static gchar *capture_preview_content_output(gint content_x,
                                             gint content_y,
                                             gint content_width,
                                             gint content_height,
                                             gint rendered_width,
                                             gint rendered_height,
                                             gboolean graphics_mode,
                                             const gchar *payload) {
    PreviewCaptureArgs args = {
        .content_x = content_x,
        .content_y = content_y,
        .content_width = content_width,
        .content_height = content_height,
        .rendered_width = rendered_width,
        .rendered_height = rendered_height,
        .graphics_mode = graphics_mode,
        .rendered = g_string_new(payload ? payload : "")
    };
    gchar *output = capture_output(draw_preview_content_capture, &args);
    g_string_free(args.rendered, TRUE);
    return output;
}

static gchar *capture_centered_row_output(gint row,
                                          gint term_width,
                                          const char *text,
                                          const char *style) {
    UiRowCaptureArgs args = {
        .row = row,
        .term_width = term_width,
        .text = text,
        .style = style
    };
    return capture_output(draw_centered_row_capture, &args);
}

static gchar *capture_panel_output(UIPanelCaptureArgs *args) {
    return capture_output(draw_panel_capture, args);
}

static void test_draw_rendered_lines_centers_both_axes(void) {
    gchar *output = capture_draw_output(11, 5, 6, 6, "AA\nBB");

    g_assert_nonnull(g_strstr_len(output, -1, "\033[7;13HAA"));
    g_assert_nonnull(g_strstr_len(output, -1, "\033[8;13HBB"));

    g_free(output);
}

static void test_draw_rendered_lines_trailing_newline_does_not_shift_center(void) {
    gchar *output = capture_draw_output(2, 4, 5, 6, "A\nB\n");

    g_assert_nonnull(g_strstr_len(output, -1, "\033[6;4HA"));
    g_assert_nonnull(g_strstr_len(output, -1, "\033[7;4HB"));
    g_assert_null(g_strstr_len(output, -1, "\033[5;4HA"));

    g_free(output);
}

static void test_draw_rendered_graphics_centers_payload_as_single_block(void) {
    gchar *output = capture_graphics_output(10,
                                            4,
                                            20,
                                            10,
                                            8,
                                            3,
                                            "\033_Gf=100;payload\033\\");

    g_assert_true(g_str_has_prefix(output, "\033[7;16H\033_Gf=100;payload\033\\"));
    g_assert_null(g_strstr_len(output, -1, "\033[8;"));

    g_free(output);
}

static void test_draw_rendered_graphics_resets_terminal_attributes(void) {
    gchar *output = capture_graphics_output(3,
                                            2,
                                            12,
                                            6,
                                            4,
                                            2,
                                            "\033[31mGRAPHIC");

    g_assert_true(g_str_has_suffix(output, "\033[0m"));

    g_free(output);
}

static void test_draw_preview_content_uses_text_path_for_symbol_mode(void) {
    gchar *output = capture_preview_content_output(11, 5, 6, 6, 2, 2, FALSE, "AA\nBB");

    g_assert_nonnull(g_strstr_len(output, -1, "\033[7;13HAA"));
    g_assert_nonnull(g_strstr_len(output, -1, "\033[8;13HBB"));
    g_free(output);
}

static void test_draw_preview_content_uses_graphics_path_for_graphics_mode(void) {
    gchar *output = capture_preview_content_output(10,
                                                   4,
                                                   20,
                                                   10,
                                                   8,
                                                   3,
                                                   TRUE,
                                                   "\033_Gf=100;payload\033\\");

    g_assert_true(g_str_has_prefix(output, "\033[7;16H\033_Gf=100;payload\033\\"));
    g_assert_null(g_strstr_len(output, -1, "\033[8;"));
    g_free(output);
}

static void test_ui_render_centered_row_centers_and_styles_text(void) {
    gchar *output = capture_centered_row_output(3, 20, "Preview Grid", "\033[34m");

    g_assert_nonnull(g_strstr_len(output, -1, "\033[3;1H\033[2K    \033[34mPreview Grid\033[0m"));
    g_free(output);
}

static void test_ui_single_view_layout_contract_is_stable(void) {
    PixelTermApp app = {0};
    app.ui_text_hidden = FALSE;

    g_assert_cmpint(ui_single_view_content_top_row(&app), ==, 4);
    g_assert_cmpint(ui_single_view_bottom_reserved_lines(&app), ==, 3);

    app.ui_text_hidden = TRUE;
    g_assert_cmpint(ui_single_view_content_top_row(&app), ==, 4);
    g_assert_cmpint(ui_single_view_bottom_reserved_lines(&app), ==, 3);
}

static void test_ui_preview_header_lines_follow_visibility(void) {
    PixelTermApp app = {0};

    app.ui_text_hidden = FALSE;
    g_assert_cmpint(ui_preview_header_lines(&app), ==, 3);

    app.ui_text_hidden = TRUE;
    g_assert_cmpint(ui_preview_header_lines(&app), ==, 0);
}

static void test_grid_renderer_forces_text_when_help_overlay_visible(void) {
    PixelTermApp app = {0};
    app.render_profile.protocol = RENDER_PROTOCOL_KITTY;
    app.help_visible = TRUE;
    app.render_profile.work_factor = 1;
    app.render_profile.text_symbol_mode = TEXT_SYMBOL_MODE_AUTO;
    app.render_profile.gamma = 1.0;

    ErrorCode error = ERROR_NONE;
    ImageRenderer *renderer = app_create_grid_renderer(&app, 8, 4, &error);

    g_assert_nonnull(renderer);
    g_assert_cmpint(error, ==, ERROR_NONE);
    g_assert_true(renderer->config.profile.protocol == RENDER_PROTOCOL_TEXT);
    g_assert_false(renderer->config.profile.protocol == RENDER_PROTOCOL_KITTY);
    g_assert_false(renderer->config.profile.protocol == RENDER_PROTOCOL_ITERM2);
    g_assert_false(renderer->config.profile.protocol == RENDER_PROTOCOL_SIXEL);

    renderer_destroy(renderer);
}

static void test_ui_render_panel_draws_title_rows_and_truncates_columns(void) {
    const char *lines[] = {"Summary line"};
    const UIPanelRow rows[] = {
        {"LongShortcutName", "Very long action label that should be truncated"},
        {"?", "Close help"}
    };
    UIPanelCaptureArgs args = {
        .term_width = 58,
        .term_height = 12,
        .panel = {
            .title = "Panel Title",
            .lines = lines,
            .line_count = G_N_ELEMENTS(lines),
            .rows = rows,
            .row_count = G_N_ELEMENTS(rows),
            .min_inner_width = 24,
            .max_inner_width = 46
        }
    };

    gchar *output = capture_panel_output(&args);

    g_assert_nonnull(g_strstr_len(output, -1, "Panel Title"));
    g_assert_nonnull(g_strstr_len(output, -1, "Summary line"));
    g_assert_nonnull(g_strstr_len(output, -1, "LongShortcutName"));
    g_assert_nonnull(g_strstr_len(output, -1, "..."));
    g_assert_nonnull(g_strstr_len(output, -1, "Close help"));

    g_free(output);
}

static void test_ui_help_line_keeps_help_on_narrow_width(void) {
    const HelpSegment segments[] = {
        {"A", "One"},
        {"B", "Two"},
        {"C", "Three"},
        {"?", "Help"}
    };
    HelpLineCaptureArgs args = {
        .row = 1,
        .term_width = 16,
        .segments = segments,
        .count = G_N_ELEMENTS(segments)
    };

    gchar *output = capture_output(draw_help_line_capture, &args);

    g_assert_nonnull(g_strstr_len(output, -1, "A\033[0m One"));
    g_assert_nonnull(g_strstr_len(output, -1, "?\033[0m Help"));
    g_assert_null(g_strstr_len(output, -1, "B\033[0m Two"));
    g_assert_null(g_strstr_len(output, -1, "C\033[0m Three"));

    g_free(output);
}

static void test_ui_help_line_preserves_prefix_order_before_help(void) {
    const HelpSegment segments[] = {
        {"A", "One"},
        {"B", "Two"},
        {"C", "Three"},
        {"?", "Help"}
    };
    HelpLineCaptureArgs args = {
        .row = 1,
        .term_width = 20,
        .segments = segments,
        .count = G_N_ELEMENTS(segments)
    };

    gchar *output = capture_output(draw_help_line_capture, &args);

    const gchar *first = g_strstr_len(output, -1, "A\033[0m One");
    const gchar *second = g_strstr_len(output, -1, "B\033[0m Two");
    const gchar *help = g_strstr_len(output, -1, "?\033[0m Help");
    g_assert_nonnull(first);
    g_assert_nonnull(second);
    g_assert_nonnull(help);
    g_assert_true(first < second);
    g_assert_true(second < help);
    g_assert_null(g_strstr_len(output, -1, "C\033[0m Three"));

    g_free(output);
}

static void test_ui_render_panel_keeps_pair_rows_inside_narrow_panel(void) {
    const UIPanelRow rows[] = {
        {"LongShortcutName", "LongAction"}
    };
    UIPanelCaptureArgs args = {
        .term_width = 32,
        .term_height = 8,
        .panel = {
            .title = "Help",
            .rows = rows,
            .row_count = G_N_ELEMENTS(rows),
            .min_inner_width = 28,
            .max_inner_width = 68
        }
    };

    gchar *output = capture_panel_output(&args);

    g_assert_null(g_strstr_len(output, -1, "\033[4;34H"));
    g_assert_null(g_strstr_len(output, -1, "\033[4;35H"));
    g_assert_null(g_strstr_len(output, -1, "\033[4;36H"));

    g_free(output);
}

static void test_ui_render_panel_tolerates_null_line_and_row_arrays(void) {
    gchar *output = capture_output(draw_null_panel_rows_capture, NULL);

    g_assert_nonnull(g_strstr_len(output, -1, "Safe Panel"));

    g_free(output);
}

static void test_layout_last_page_coordinates(void) {
    PreviewLayout layout = preview_layout_new(61, 30, 3, 3, 20, 11);
    preview_layout_scroll_to(&layout, 2);
    g_assert_cmpint(layout.cols, ==, 3);
    g_assert_cmpint(layout.end_row, ==, 4);
    gint x, y;
    g_assert_false(preview_layout_cell_origin(&layout, 5, &x, &y));
    for (gint i = 6; i < 11; i++) {
        g_assert_true(preview_layout_cell_origin(&layout, i, &x, &y));
        g_assert_cmpint(preview_layout_index_at(&layout, x, y), ==, i);
        g_assert_cmpint(preview_layout_index_at(&layout, x + 19, y + 10), ==, i);
    }
    g_assert_false(preview_layout_cell_origin(&layout, 11, &x, &y));
    g_assert_cmpint(preview_layout_index_at(&layout, 1, 4), ==, -1);
    g_assert_cmpint(preview_layout_index_at(&layout, 1, 27), ==, -1);
    layout = preview_layout_new(61, 10, 3, 3, 20, 3);
    g_assert_cmpint(layout.cell_height, ==, 4);
    g_assert_cmpint(layout.visible_rows, ==, 1);
    g_assert_cmpint(preview_layout_index_at(&layout, 1, 7), ==, 0);
    g_assert_cmpint(preview_layout_index_at(&layout, 1, 8), ==, -1);

    /* Zero available viewport height draws no rows and keeps navigation safe. */
    layout = preview_layout_new(61, 6, 3, 3, 20, 5);
    g_assert_cmpint(layout.visible_rows, ==, 0);
    g_assert_cmpint(layout.end_row, ==, layout.start_row);
    g_assert_cmpint(preview_layout_index_at(&layout, 1, 4), ==, -1);
    g_assert_cmpint(preview_layout_move(&layout, 0, 1, 0), ==, 3);

    /* Narrow terminals keep at least two columns per cell when possible. */
    layout = preview_layout_new(2, 20, 3, 3, 4, 4);
    g_assert_cmpint(layout.cols, ==, 1);
    g_assert_cmpint(layout.cell_width, ==, 2);

    /* Zoom respects effective layout column cap and never stalls on integer division. */
    gint zoom = 4;
    g_assert_false(preview_change_zoom(16, 12, -1, &zoom));
    zoom = 8;
    g_assert_true(preview_change_zoom(80, 12, 1, &zoom));
    g_assert_cmpint(preview_layout_new(80, 30, 3, 3, zoom, 20).cols, <, 10);
}

#include <poll.h>

#include "../src/app_preview_render.c"
#include "../src/grid_render.c"

static void draw_image_page(gpointer data) {
    PixelTermApp *app = data;
    gint width = app->term_width > 0 ? app->term_width : 120;
    gint height = app->term_height > 0 ? app->term_height : 80;
    gint zoom = app->preview.zoom > 0 ? app->preview.zoom : 30;
    PreviewLayout layout = preview_layout_new(width, height, 0, 0, zoom, app->total_images);
    preview_layout_scroll_to(&layout, app->preview.scroll);
    GridRenderContext grid = {&layout, layout.cell_width - 2, layout.cell_height - 2, 0};
    ImageRenderer *renderer =
        app_create_grid_renderer(app, grid.content_width, grid.content_height, NULL);
    g_assert_nonnull(renderer);
    app_preview_render_cells(&grid, app, renderer, layout.start_row * layout.cols);
    renderer_destroy(renderer);
}

static void complete_page(gpointer data) {
    app_process_preview_completions(data);
}

static void unlink_temp_path(gpointer data) {
    gchar *path = data;
    if (path) {
        g_unlink(path);
        g_free(path);
    }
}

static gchar *create_test_video_fixture(void) {
    gchar *path = NULL;
    gint fd = g_file_open_tmp("grid-XXXXXX.mp4", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    gchar frame[] = "YUV4MPEG2 W16 H8 F25:1 Ip A1:1 C420jpeg\nFRAME\n";
    gchar video[sizeof(frame) - 1 + 192];
    memset(video, 128, sizeof(video));
    memcpy(video, frame, sizeof(frame) - 1);
    g_assert_true(g_file_set_contents(path, video, sizeof(video), NULL));
    g_test_queue_destroy(unlink_temp_path, g_strdup(path));
    return path;
}

static void test_visible_video_page(void) {
    gint fds[2];
    g_assert_cmpint(pipe(fds), ==, 0);
    PixelTermApp app = {.mode = APP_MODE_PREVIEW,
                        .render_profile = render_profile_default(),
                        .preloader = preloader_create(),
                        .preload_enabled = TRUE,
                        .image_files = g_ptr_array_new_with_free_func(g_free),
                        .total_images = 3,
                        .term_width = 120,
                        .term_height = 80,
                        .ui_text_hidden = TRUE};
    app.preview.zoom = 30;
    gchar *path = create_test_video_fixture();
    g_ptr_array_add(app.image_files, path);
    g_ptr_array_add(app.image_files, g_strconcat(path, ".missing.mp4", NULL));
    g_ptr_array_add(app.image_files, g_strdup("tests/fixtures/terminal-startup.png"));
    preloader_set_wakeup_fd(app.preloader, fds[1]);
    g_assert_cmpint(preloader_start(app.preloader), ==, ERROR_NONE);
    gchar *output = capture_output(draw_image_page, &app);
    g_assert_nonnull(strstr(output, "..."));
    g_assert_null(strstr(output, "VIDEO"));
    g_free(output);
    g_assert_cmpuint(app.preloader->preview_pending->len, ==, 3);
    gboolean failed_label = FALSE;
    while (app.preloader->preview_pending->len) {
        struct pollfd wait = {.fd = fds[0], .events = POLLIN};
        g_assert_cmpint(poll(&wait, 1, 5000), ==, 1);
        char bytes[64];
        g_assert_cmpint(read(fds[0], bytes, sizeof(bytes)), >, 0);
        output = capture_output(complete_page, &app);
        failed_label |= strstr(output, "VIDEO") != NULL;
        g_free(output);
    }
    g_assert_true(failed_label);
    output = capture_output(draw_image_page, &app);
    g_assert_cmpuint(app.preloader->preview_pending->len, ==, 1);
    g_assert_cmpint(g_array_index(app.preloader->preview_pending, PendingCell, 0).cell.index, ==,
                    1);
    g_free(output);
    struct pollfd wake = {.fd = fds[0], .events = POLLIN};
    g_assert_cmpint(poll(&wake, 1, 2000), ==, 1);
    app.preview.scroll++;
    output = capture_output(complete_page, &app);
    g_assert_cmpstr(output, ==, "");
    g_free(output);
    preloader_destroy(app.preloader);
    g_ptr_array_unref(app.image_files);
    close(fds[0]);
    close(fds[1]);
}

static void test_visible_video_evicted_renders_thumbnail(void) {
    gint fds[2];
    g_assert_cmpint(pipe(fds), ==, 0);
    PixelTermApp app = {.mode = APP_MODE_PREVIEW,
                        .render_profile = render_profile_default(),
                        .preloader = preloader_create(),
                        .preload_enabled = TRUE,
                        .image_files = g_ptr_array_new_with_free_func(g_free),
                        .total_images = 1,
                        .term_width = 120,
                        .term_height = 80,
                        .ui_text_hidden = TRUE};
    app.preview.zoom = 30;
    /* Force cache rejection so the valid thumbnail misses cache on completion. */
    app.preloader->max_cache_bytes = 1;
    g_ptr_array_add(app.image_files, create_test_video_fixture());
    preloader_set_wakeup_fd(app.preloader, fds[1]);
    g_assert_cmpint(preloader_start(app.preloader), ==, ERROR_NONE);

    gchar *output = capture_output(draw_image_page, &app);
    g_assert_nonnull(strstr(output, "..."));
    g_free(output);
    g_assert_cmpuint(app.preloader->preview_pending->len, ==, 1);

    GString *completed = g_string_new(NULL);
    while (app.preloader->preview_pending->len) {
        struct pollfd wait = {.fd = fds[0], .events = POLLIN};
        g_assert_cmpint(poll(&wait, 1, 5000), ==, 1);
        char bytes[64];
        g_assert_cmpint(read(fds[0], bytes, sizeof(bytes)), >, 0);
        output = capture_output(complete_page, &app);
        g_string_append(completed, output);
        g_free(output);
    }
    PreviewLayout layout = preview_layout_new(
        app.term_width, app.term_height, ui_preview_header_lines(&app),
        app_preview_bottom_reserved_lines(&app), app.preview.zoom, app.total_images);
    ImageRenderer *expected_renderer = app_create_grid_renderer(
        &app, MAX(1, layout.cell_width - 2), MAX(1, layout.cell_height - 2), NULL);
    g_assert_nonnull(expected_renderer);
    GString *expected =
        video_player_render_thumbnail(expected_renderer, g_ptr_array_index(app.image_files, 0));
    g_assert_nonnull(expected);
    gchar *newline = strchr(expected->str, '\n');
    gchar *first_line = newline ? g_strndup(expected->str, (gsize)(newline - expected->str))
                                : g_strdup(expected->str);
    g_assert_cmpuint(completed->len, >, 0);
    g_assert_null(strstr(completed->str, "..."));
    g_assert_null(strstr(completed->str, "VIDEO"));
    g_assert_nonnull(strstr(completed->str, first_line));
    g_free(first_line);
    g_string_free(expected, TRUE);
    renderer_destroy(expected_renderer);
    g_string_free(completed, TRUE);

    preloader_destroy(app.preloader);
    g_ptr_array_unref(app.image_files);
    close(fds[0]);
    close(fds[1]);
}

static void test_page_change_discards_queued_previews(void) {
    gint fds[2];
    g_assert_cmpint(pipe(fds), ==, 0);
    ImagePreloader *p = preloader_create();
    // Keep the queue deterministic by simulating an available worker without starting it.
    p->status = PRELOADER_ACTIVE;
    p->live_workers = 1;
    preloader_set_wakeup_fd(p, fds[1]);
    PixelTermApp app = {.mode = APP_MODE_PREVIEW,
                        .render_profile = render_profile_default(),
                        .preloader = p,
                        .preload_enabled = TRUE,
                        .image_files = g_ptr_array_new_with_free_func(g_free),
                        .total_images = 32,
                        .term_width = 120,
                        .term_height = 80,
                        .ui_text_hidden = TRUE};
    app.preview.zoom = 30;
    for (gint i = 0; i < app.total_images; i++)
        g_ptr_array_add(app.image_files, g_strdup_printf("clip%d.mp4", i));
    g_free(capture_output(draw_image_page, &app));
    g_assert_cmpuint(p->task_queue->length, ==, p->max_queue_size);
    app.preview.scroll = 4;
    g_free(capture_output(draw_image_page, &app));
    g_assert_cmpuint(p->task_queue->length, ==, p->max_queue_size);
    PreloadTask *first = g_queue_peek_head(p->task_queue);
    g_assert_cmpstr(first->filepath, ==, "clip16.mp4");
    gint old_width = first->target_width;

    /* Zooming without changing scroll must also drop stale-size queued tasks. */
    app.preview.zoom = 20;
    g_free(capture_output(draw_image_page, &app));
    g_assert_cmpuint(p->task_queue->length, >, 0);
    first = g_queue_peek_head(p->task_queue);
    g_assert_cmpint(first->target_width, !=, old_width);
    p->live_workers = 0;
    p->status = PRELOADER_IDLE;
    preloader_destroy(p);
    g_ptr_array_unref(app.image_files);
    close(fds[0]);
    close(fds[1]);
}

static void test_visible_image_page(void) {
    gint fds[2];
    g_assert_cmpint(pipe(fds), ==, 0);
    PixelTermApp app = {.mode = APP_MODE_PREVIEW,
                        .render_profile = render_profile_default(),
                        .preloader = preloader_create(),
                        .preload_enabled = TRUE,
                        .image_files = g_ptr_array_new_with_free_func(g_free),
                        .total_images = 16,
                        .term_width = 120,
                        .term_height = 80,
                        .ui_text_hidden = TRUE};
    app.preview.zoom = 30;
    for (gint i = 0; i < app.total_images; i++) {
        gchar *dots = g_strnfill(i, '/');
        g_ptr_array_add(app.image_files,
                        g_strdup_printf("tests/fixtures/%sterminal-startup.png", dots));
        g_free(dots);
    }
    preloader_set_wakeup_fd(app.preloader, fds[1]);
    g_assert_cmpint(preloader_start(app.preloader), ==, ERROR_NONE);
    gint64 start = g_get_monotonic_time();
    gchar *output = capture_output(draw_image_page, &app);
    g_test_message("16-cell first paint: %lld us", (long long)(g_get_monotonic_time() - start));
    g_assert_nonnull(strstr(output, "..."));
    g_free(output);
    g_assert_cmpuint(app.preloader->worker_count, >=, 2);
    g_assert_cmpuint(app.preloader->worker_count, <=, 4);
    guint redraws = 0;
    while (app.preloader->preview_pending->len) {
        struct pollfd wait = {.fd = fds[0], .events = POLLIN};
        g_assert_cmpint(poll(&wait, 1, 5000), ==, 1);
        char bytes[64];
        g_assert_cmpint(read(fds[0], bytes, sizeof(bytes)), >, 0);
        output = capture_output(complete_page, &app);
        if (*output)
            redraws++;
        g_assert_null(strstr(output, "..."));
        g_free(output);
    }
    g_test_message("16-cell complete: %lld us", (long long)(g_get_monotonic_time() - start));
    g_assert_cmpuint(redraws, >, 0);
    preloader_destroy(app.preloader);
    g_ptr_array_unref(app.image_files);
    close(fds[0]);
    close(fds[1]);
}

typedef struct {
    GString *bytes;
    gboolean fail;
} PreviewCompletionSink;

static gssize preview_completion_sink_write(gpointer data, const char *bytes, gsize length) {
    PreviewCompletionSink *sink = data;
    if (sink->fail) {
        return -1;
    }
    g_string_append_len(sink->bytes, bytes, (gssize)length);
    return (gssize)length;
}

static void test_preview_completion_retains_cells_on_flush_failure(void) {
    gint fds[2];
    g_assert_cmpint(pipe(fds), ==, 0);
    PixelTermApp app = {.mode = APP_MODE_PREVIEW,
                        .render_profile = render_profile_default(),
                        .preloader = preloader_create(),
                        .preload_enabled = TRUE,
                        .image_files = g_ptr_array_new_with_free_func(g_free),
                        .total_images = 2,
                        .term_width = 120,
                        .term_height = 80,
                        .ui_text_hidden = TRUE};
    app.preview.zoom = 30;
    g_ptr_array_add(app.image_files, g_strdup("tests/fixtures/terminal-startup.png"));
    g_ptr_array_add(app.image_files, g_strdup("tests/fixtures//terminal-startup.png"));
    preloader_set_wakeup_fd(app.preloader, fds[1]);
    g_assert_cmpint(preloader_start(app.preloader), ==, ERROR_NONE);

    gchar *initial = capture_output(draw_image_page, &app);
    g_assert_nonnull(strstr(initial, "..."));
    g_free(initial);
    g_assert_cmpuint(app.preloader->preview_pending->len, ==, 2);

    /* Wait until both tasks finish preloading in the background. */
    for (gint wait_ms = 0; wait_ms < 5000; wait_ms += 10) {
        if (!preloader_has_pending_task(app.preloader, g_ptr_array_index(app.image_files, 0), 28,
                                        14) &&
            !preloader_has_pending_task(app.preloader, g_ptr_array_index(app.image_files, 1), 28,
                                        14)) {
            break;
        }
        g_usleep(10000);
    }

    PreviewCompletionSink sink = {.bytes = g_string_new(NULL), .fail = TRUE};
    terminal_output_set_sink(
        &(TerminalSink){.data = &sink, .write = preview_completion_sink_write});
    app_process_preview_completions(&app);
    g_assert_true(app.needs_redraw);
    g_assert_cmpuint(app.preloader->preview_pending->len, ==, 2);

    sink.fail = FALSE;
    g_assert_true(terminal_output_ready(g_get_monotonic_time() + 200000));
    g_string_truncate(sink.bytes, 0);
    app_process_preview_completions(&app);
    terminal_output_set_sink(NULL);

    g_assert_cmpuint(app.preloader->preview_pending->len, ==, 0);
    g_assert_cmpuint(sink.bytes->len, >, 0);
    g_assert_null(strstr(sink.bytes->str, "..."));

    g_string_free(sink.bytes, TRUE);
    preloader_destroy(app.preloader);
    g_ptr_array_unref(app.image_files);
    close(fds[0]);
    close(fds[1]);
}

static void test_preview_completion_discards_stale_ui_or_count(void) {
    gint fds[2];
    g_assert_cmpint(pipe(fds), ==, 0);
    PixelTermApp app = {.mode = APP_MODE_PREVIEW,
                        .render_profile = render_profile_default(),
                        .preloader = preloader_create(),
                        .preload_enabled = TRUE,
                        .image_files = g_ptr_array_new_with_free_func(g_free),
                        .total_images = 2,
                        .term_width = 120,
                        .term_height = 80,
                        .ui_text_hidden = TRUE};
    app.preview.zoom = 30;
    g_ptr_array_add(app.image_files, g_strdup("tests/fixtures/terminal-startup.png"));
    g_ptr_array_add(app.image_files, g_strdup("tests/fixtures//terminal-startup.png"));
    preloader_set_wakeup_fd(app.preloader, fds[1]);
    g_assert_cmpint(preloader_start(app.preloader), ==, ERROR_NONE);

    gchar *initial = capture_output(draw_image_page, &app);
    g_free(initial);
    g_assert_cmpuint(app.preloader->preview_pending->len, ==, 2);

    /* Toggling Zen mode invalidates cached placeholder cell coordinates. */
    app.ui_text_hidden = FALSE;
    gchar *output = capture_output(complete_page, &app);
    g_assert_cmpstr(output, ==, "");
    g_assert_cmpuint(app.preloader->preview_pending->len, ==, 0);
    g_free(output);

    /* In-place deletion mutates image_files length while keeping the same pointer. */
    app.ui_text_hidden = TRUE;
    initial = capture_output(draw_image_page, &app);
    g_free(initial);
    g_assert_cmpuint(app.preloader->preview_pending->len, ==, 2);
    g_ptr_array_remove_index(app.image_files, 0);
    app.total_images = 1;
    output = capture_output(complete_page, &app);
    g_assert_cmpstr(output, ==, "");
    g_assert_cmpuint(app.preloader->preview_pending->len, ==, 0);
    g_free(output);

    preloader_destroy(app.preloader);
    g_ptr_array_unref(app.image_files);
    close(fds[0]);
    close(fds[1]);
}

void register_preview_shared_tests(void) {
    g_test_add_func("/preview_shared/visible_page", test_visible_image_page);
    g_test_add_func("/preview_shared/page_change", test_page_change_discards_queued_previews);
    g_test_add_func("/preview_shared/visible_video", test_visible_video_page);
    g_test_add_func("/preview_shared/visible_video_evicted_fallback",
                    test_visible_video_evicted_renders_thumbnail);
    g_test_add_func("/preview_shared/completion_retains_on_flush_failure",
                    test_preview_completion_retains_cells_on_flush_failure);
    g_test_add_func("/preview_shared/completion_discards_stale_ui_or_count",
                    test_preview_completion_discards_stale_ui_or_count);
    g_test_add_func("/preview_shared/layout/last_page", test_layout_last_page_coordinates);
    g_test_add_func("/preview_shared/draw_rendered_lines/centers_both_axes",
                    test_draw_rendered_lines_centers_both_axes);
    g_test_add_func("/preview_shared/draw_rendered_lines/trailing_newline_does_not_shift_center",
                    test_draw_rendered_lines_trailing_newline_does_not_shift_center);
    g_test_add_func("/preview_shared/draw_rendered_graphics/centers_payload_as_single_block",
                    test_draw_rendered_graphics_centers_payload_as_single_block);
    g_test_add_func("/preview_shared/draw_rendered_graphics/resets_terminal_attributes",
                    test_draw_rendered_graphics_resets_terminal_attributes);
    g_test_add_func("/preview_shared/draw_preview_content/uses_text_path_for_symbol_mode",
                    test_draw_preview_content_uses_text_path_for_symbol_mode);
    g_test_add_func("/preview_shared/draw_preview_content/uses_graphics_path_for_graphics_mode",
                    test_draw_preview_content_uses_graphics_path_for_graphics_mode);
    g_test_add_func("/preview_shared/ui_render/centered_row_centers_and_styles_text",
                    test_ui_render_centered_row_centers_and_styles_text);
    g_test_add_func("/preview_shared/ui_render/single_view_layout_contract_is_stable",
                    test_ui_single_view_layout_contract_is_stable);
    g_test_add_func("/preview_shared/ui_render/preview_header_lines_follow_visibility",
                    test_ui_preview_header_lines_follow_visibility);
    g_test_add_func("/preview_shared/ui_render/panel_draws_title_rows_and_truncates_columns",
                    test_ui_render_panel_draws_title_rows_and_truncates_columns);
    g_test_add_func("/preview_shared/ui_render/help_line_keeps_help_on_narrow_width",
                    test_ui_help_line_keeps_help_on_narrow_width);
    g_test_add_func("/preview_shared/ui_render/help_line_preserves_prefix_order_before_help",
                    test_ui_help_line_preserves_prefix_order_before_help);
    g_test_add_func("/preview_shared/ui_render/panel_keeps_pair_rows_inside_narrow_panel",
                    test_ui_render_panel_keeps_pair_rows_inside_narrow_panel);
    g_test_add_func("/preview_shared/ui_render/panel_tolerates_null_line_and_row_arrays",
                    test_ui_render_panel_tolerates_null_line_and_row_arrays);
    g_test_add_func("/preview_shared/grid_renderer/forces_text_when_help_overlay_visible",
                    test_grid_renderer_forces_text_when_help_overlay_visible);
}
