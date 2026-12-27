#include <errno.h>
#include <glib.h>
#include <string.h>

#include "app.h"
#include "app_book_cache_internal.h"
#include "grid_render.h"
#include "terminal_output.h"
#include "ui_render_utils.h"

/* Exercise TOC frame ownership with the same output sink as book pages. */
#include "../src/app_book_toc.c"

typedef struct {
    gint create_grid_renderer_calls;
    gint grid_render_calls;
    gboolean draw_cells;
    gint foreground, background, active;
    gint background_pages[16];
    GThread *owner;
    gint cell_width;
    gboolean oversized, fail_prefetch;
    gint renderer_initialize_calls;
    gint term_width;
    gint term_height;
    gboolean last_force_text;
    gboolean last_force_sixel;
    gboolean last_force_kitty;
    gboolean last_force_iterm2;
    gboolean renderer_fail;
    gint renderer_destroy_calls;
    gint help_calls;
    gboolean real_frame_controls;
    gboolean double_page;
    gint full_clears;
    gint partial_clears;
} BookPreviewStubState;

static BookPreviewStubState g_book_preview_stub_state;

ErrorCode app_prepare_mode_entry(PixelTermApp *app, gboolean clear_preloader_queue) {
    (void)app;
    (void)clear_preloader_queue;
    return ERROR_NONE;
}

ErrorCode app_transition_mode(PixelTermApp *app, AppMode mode) {
    app->mode = mode;
    app->info_visible = FALSE;
    app->help_visible = FALSE;
    return ERROR_NONE;
}

static void reset_book_preview_stubs(void) {
    memset(&g_book_preview_stub_state, 0, sizeof(g_book_preview_stub_state));
    g_book_preview_stub_state.owner = g_thread_self();
    g_book_preview_stub_state.cell_width = 10;
    g_book_preview_stub_state.term_width = 80;
    g_book_preview_stub_state.term_height = 30;
}

static void init_book_preview_app(PixelTermApp *app,
                                  gint page_count,
                                  gint zoom,
                                  gint term_width,
                                  gint term_height) {
    g_assert_nonnull(app);

    memset(app, 0, sizeof(*app));
    app->mode = APP_MODE_BOOK_PREVIEW;
    app->ui_text_hidden = TRUE;
    app->term_width = term_width;
    app->term_height = term_height;
    app->book.doc = (BookDocument *)0x1;
    app->book.page_count = page_count;
    app->book.preview_zoom = zoom;

    reset_book_preview_stubs();
    g_book_preview_stub_state.term_width = term_width;
    g_book_preview_stub_state.term_height = term_height;
}

static void cleanup_book_preview_app(PixelTermApp *app) {
    if (!app) {
        return;
    }

    g_clear_pointer(&app->book.cache, app_book_cache_free);
    app->book.doc = NULL;
    app->book.page_count = 0;
}

static void test_entry_with_previous_error(void) {
    PixelTermApp app;
    init_book_preview_app(&app, 4, 20, 80, 30);
    app.mode = APP_MODE_SINGLE;
    app.last_error = ERROR_OUTPUT_IO;
    g_assert_cmpint(app_enter_book_preview(&app), ==, ERROR_NONE);
    g_assert_cmpint(app.mode, ==, APP_MODE_BOOK_PREVIEW);
    g_assert_cmpint(app.last_error, ==, ERROR_OUTPUT_IO);
    g_assert_cmpint(app_enter_book_page(&app, 2), ==, ERROR_NONE);
    g_assert_cmpint(app.mode, ==, APP_MODE_BOOK);
    g_assert_cmpint(app.book.page, ==, 2);
    g_assert_cmpint(app.last_error, ==, ERROR_OUTPUT_IO);
    cleanup_book_preview_app(&app);
}

static void test_scroll_pages_keeps_last_page_non_overlapping(void) {
    PixelTermApp app;

    init_book_preview_app(&app, 10, 40, 80, 63);
    app.book.preview_selected = 5;

    g_assert_cmpint(app_book_preview_scroll_pages(&app, 1), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_scroll, ==, 3);

    cleanup_book_preview_app(&app);
}

static void test_scroll_pages_persists_destination_page_after_render(void) {
    PixelTermApp app;

    init_book_preview_app(&app, 10, 40, 80, 63);
    app.book.preview_selected = 5;

    g_assert_cmpint(app_book_preview_scroll_pages(&app, 1), ==, ERROR_NONE);
    g_assert_cmpint(app_render_book_preview(&app), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_selected, ==, 9);
    g_assert_cmpint(app.book.preview_scroll, ==, 3);
    g_assert_cmpint(g_book_preview_stub_state.create_grid_renderer_calls, ==, 1);
    g_assert_cmpint(g_book_preview_stub_state.grid_render_calls, ==, 1);

    cleanup_book_preview_app(&app);
}

static void test_render_book_preview_normalizes_last_page_to_page_boundary(void) {
    PixelTermApp app;

    init_book_preview_app(&app, 10, 40, 80, 63);
    app.book.preview_selected = 9;

    g_assert_cmpint(app_render_book_preview(&app), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_scroll, ==, 3);
    g_assert_cmpint(g_book_preview_stub_state.create_grid_renderer_calls, ==, 1);
    g_assert_cmpint(g_book_preview_stub_state.grid_render_calls, ==, 1);

    cleanup_book_preview_app(&app);
}

static void test_page_move_round_trip_restores_selection_on_short_last_page(void) {
    PixelTermApp app;

    init_book_preview_app(&app, 10, 40, 80, 63);
    app.book.preview_selected = 5;

    g_assert_cmpint(app_book_preview_page_move(&app, 1), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_selected, ==, 9);
    g_assert_cmpint(app.book.preview_scroll, ==, 3);

    g_assert_cmpint(app_book_preview_page_move(&app, -1), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_selected, ==, 5);
    g_assert_cmpint(app.book.preview_scroll, ==, 0);

    cleanup_book_preview_app(&app);
}

static void test_page_move_round_trip_restores_middle_row_on_short_last_page(void) {
    PixelTermApp app;

    init_book_preview_app(&app, 10, 40, 80, 63);
    app.book.preview_selected = 3;

    g_assert_cmpint(app_book_preview_page_move(&app, 1), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_selected, ==, 7);
    g_assert_cmpint(app.book.preview_scroll, ==, 3);

    g_assert_cmpint(app_book_preview_page_move(&app, -1), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_selected, ==, 3);
    g_assert_cmpint(app.book.preview_scroll, ==, 0);

    cleanup_book_preview_app(&app);
}

static void test_page_move_clamps_top_slot_on_short_last_page_after_render(void) {
    PixelTermApp app;

    init_book_preview_app(&app, 10, 40, 80, 63);
    app.book.preview_selected = 1;

    g_assert_cmpint(app_book_preview_page_move(&app, 1), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_selected, ==, 7);
    g_assert_cmpint(app.book.preview_scroll, ==, 3);

    g_assert_cmpint(app_render_book_preview(&app), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_selected, ==, 7);
    g_assert_cmpint(app.book.preview_scroll, ==, 3);
    g_assert_cmpint(g_book_preview_stub_state.create_grid_renderer_calls, ==, 1);
    g_assert_cmpint(g_book_preview_stub_state.grid_render_calls, ==, 1);

    cleanup_book_preview_app(&app);
}

static void test_page_move_round_trip_uses_clamped_column_on_partial_final_row(void) {
    PixelTermApp app;

    init_book_preview_app(&app, 15, 20, 80, 30);
    app.book.preview_selected = 7;

    g_assert_cmpint(app_book_preview_page_move(&app, 1), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_selected, ==, 14);
    g_assert_cmpint(app.book.preview_scroll, ==, 2);

    g_assert_cmpint(app_book_preview_page_move(&app, -1), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_selected, ==, 6);
    g_assert_cmpint(app.book.preview_scroll, ==, 0);

    cleanup_book_preview_app(&app);
}

static void test_book_page_help_overlay_forces_text_rendering(void) {
    PixelTermApp app;

    memset(&app, 0, sizeof(app));
    app.mode = APP_MODE_BOOK;
    app.term_width = 120;
    app.term_height = 40;
    app.book.doc = (BookDocument *)0x1;
    app.book.page_count = 1;
    app.render_profile.protocol = RENDER_PROTOCOL_KITTY;
    app.help_visible = TRUE;

    reset_book_preview_stubs();
    g_book_preview_stub_state.term_width = app.term_width;
    g_book_preview_stub_state.term_height = app.term_height;

    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    g_assert_cmpint(g_book_preview_stub_state.renderer_initialize_calls, ==, 1);
    g_assert_true(g_book_preview_stub_state.last_force_text);
    g_assert_false(g_book_preview_stub_state.last_force_kitty);
    g_assert_false(g_book_preview_stub_state.last_force_sixel);
    g_assert_false(g_book_preview_stub_state.last_force_iterm2);

    cleanup_book_preview_app(&app);
}

gint app_preview_bottom_reserved_lines(const PixelTermApp *app) {
    (void)app;
    return 0;
}

ImageRenderer *app_create_grid_renderer(const PixelTermApp *app,
                                        gint content_width,
                                        gint content_height,
                                        ErrorCode *out_error) {
    (void)app;
    (void)content_width;
    (void)content_height;
    g_book_preview_stub_state.create_grid_renderer_calls++;
    if (g_book_preview_stub_state.renderer_fail) {
        if (out_error) *out_error = ERROR_INVALID_IMAGE;
        return NULL;
    }
    if (out_error) {
        *out_error = ERROR_NONE;
    }
    return g_new0(ImageRenderer, 1);
}

void get_terminal_size(gint *width, gint *height) {
    if (width) {
        *width = g_book_preview_stub_state.term_width;
    }
    if (height) {
        *height = g_book_preview_stub_state.term_height;
    }
}

void grid_render_cells(const GridRenderContext *context,
                       GridRenderCellFn callback,
                       void *userdata) {
    if (g_book_preview_stub_state.draw_cells) {
        for (int i = 0; i < 2; ++i) {
            GridRenderCell cell = {.index = i};
            callback(context, &cell, userdata);
        }
    }
    g_book_preview_stub_state.grid_render_calls++;
}

void renderer_destroy(ImageRenderer *renderer) {
    g_book_preview_stub_state.renderer_destroy_calls++;
    g_free(renderer);
}

ImageRenderer *renderer_create(void) {
    return g_new0(ImageRenderer, 1);
}

ErrorCode renderer_initialize(ImageRenderer *renderer, const RendererConfig *config) {
    if (!renderer || !config) {
        return ERROR_MEMORY_ALLOC;
    }
    renderer->config = *config;
    g_book_preview_stub_state.renderer_initialize_calls++;
    g_book_preview_stub_state.last_force_text = (config->profile.protocol == RENDER_PROTOCOL_TEXT);
    g_book_preview_stub_state.last_force_sixel =
        (config->profile.protocol == RENDER_PROTOCOL_SIXEL);
    g_book_preview_stub_state.last_force_kitty =
        (config->profile.protocol == RENDER_PROTOCOL_KITTY);
    g_book_preview_stub_state.last_force_iterm2 =
        (config->profile.protocol == RENDER_PROTOCOL_ITERM2);
    return ERROR_NONE;
}

void app_draw_grid_cell_background(const PreviewLayout *layout,
                                   gint cell_x,
                                   gint cell_y,
                                   gboolean use_border,
                                   const char *border_style) {
    (void)layout;
    (void)cell_x;
    (void)cell_y;
    (void)use_border;
    (void)border_style;
}

void app_draw_preview_content(gint content_x,
                              gint content_y,
                              gint content_width,
                              gint content_height,
                              gint rendered_width,
                              gint rendered_height,
                              gboolean graphics_mode,
                              const GString *rendered) {
    (void)content_x;
    (void)content_y;
    (void)content_width;
    (void)content_height;
    (void)rendered_width;
    (void)rendered_height;
    (void)graphics_mode;
    (void)rendered;
}

ErrorCode book_render_page(BookDocument *doc,
                           gint page_index,
                           gint target_cols,
                           gint target_rows,
                           BookPageImage *out_image) {
    (void)doc;
    BookPreviewStubState *state = &g_book_preview_stub_state;
    g_assert_cmpint(g_atomic_int_add(&state->active, 1), ==, 0);
    if (g_thread_self() == state->owner)
        state->foreground++;
    else {
        if (state->background < (gint)G_N_ELEMENTS(state->background_pages))
            state->background_pages[state->background] = page_index;
        state->background++;
        if (state->fail_prefetch) {
            g_atomic_int_dec_and_test(&state->active);
            return ERROR_INVALID_IMAGE;
        }
    }
    (void)page_index;
    (void)target_cols;
    (void)target_rows;
    if (out_image) {
        memset(out_image, 0, sizeof(*out_image));
        out_image->pixels = (guint8 *)"x";
        out_image->width = 1;
        out_image->height = 1;
        out_image->stride = 4;
        out_image->channels = 4;
    }
    g_atomic_int_dec_and_test(&state->active);
    return ERROR_NONE;
}

void book_page_image_free(BookPageImage *image) {
    (void)image;
}

GString *renderer_render_image_data(ImageRenderer *renderer,
                                    const guint8 *pixel_data,
                                    gint width,
                                    gint height,
                                    gint rowstride,
                                    gint n_channels) {
    (void)renderer;
    (void)pixel_data;
    (void)width;
    (void)height;
    (void)rowstride;
    (void)n_channels;
    if (g_book_preview_stub_state.oversized)
        return g_string_sized_new(33 * 1024 * 1024);
    return g_string_new("X");
}

void renderer_get_rendered_dimensions(ImageRenderer *renderer, gint *width, gint *height) {
    (void)renderer;
    if (width) {
        *width = 0;
    }
    if (height) {
        *height = 0;
    }
}

gboolean renderer_is_graphics_mode(const ImageRenderer *renderer) {
    (void)renderer;
    return FALSE;
}

RendererConfig app_renderer_config_from_app(const PixelTermApp *app, gint max_width, gint max_height) {
    RendererConfig config = {0};
    config.max_width = max_width;
    config.max_height = max_height;
    config.profile = app ? app->render_profile
                         : (RenderProfile){
                               .protocol = RENDER_PROTOCOL_AUTO,
                               .text_symbol_mode = TEXT_SYMBOL_MODE_AUTO,
                               .gamma = 1.0,
                               .color_enhance = COLOR_ENHANCE_OFF,
                           };
    return config;
}

gboolean app_book_use_double_page(const PixelTermApp *app) {
    (void)app;
    return g_book_preview_stub_state.double_page;
}

void app_get_image_target_dimensions(const PixelTermApp *app, gint *max_width, gint *max_height) {
    if (max_width) {
        *max_width = app && app->term_width > 0 ? app->term_width : 80;
    }
    if (max_height) {
        gint height = app && app->term_height > 6 ? app->term_height - 6 : 1;
        *max_height = height;
    }
}

gboolean ui_begin_sync_update(void) {
    if (g_book_preview_stub_state.real_frame_controls) {
        if (terminal_output_write("\033[?2026h", 8)) return TRUE;
        terminal_output_defer("\033[?2026l", TERMINAL_OUTPUT_RESTORE);
        return FALSE;
    }
    return TRUE;
}

void ui_end_sync_update(void) {
    if (g_book_preview_stub_state.real_frame_controls)
        terminal_output_defer("\033[?2026l", TERMINAL_OUTPUT_RESTORE);
}

gboolean ui_clear_kitty_images(const PixelTermApp *app) {
    if (g_book_preview_stub_state.real_frame_controls &&
        (app->render_profile.protocol == RENDER_PROTOCOL_KITTY)) {
        const char command[] = "\033_Ga=d,q=2\033\\";
        return terminal_output_write(command, sizeof(command) - 1);
    }
    return TRUE;
}

void ui_clear_screen_for_refresh(const PixelTermApp *app) {
    (void)app;
    g_book_preview_stub_state.full_clears++;
}

void ui_clear_area(const PixelTermApp *app, gint top_row, gint height) {
    (void)app;
    (void)top_row;
    (void)height;
    g_book_preview_stub_state.partial_clears++;
}

gchar *sanitize_for_terminal(const gchar *text) {
    return g_strdup(text ? text : "");
}

gchar *truncate_utf8_middle_keep_suffix(const gchar *text, gint max_width) {
    (void)max_width;
    return g_strdup(text ? text : "");
}

gchar *truncate_utf8_for_display(const gchar *text, gint max_width) {
    (void)max_width;
    return g_strdup(text ? text : "");
}

gint ui_filename_max_width(const PixelTermApp *app) {
    return app ? app->term_width : 0;
}

void ui_print_centered_help_line(gint row,
                                 gint term_width,
                                 const HelpSegment *segments,
                                 gsize n) {
    (void)row;
    (void)term_width;
    (void)segments;
    (void)n;
    g_book_preview_stub_state.help_calls++;
}

gint utf8_display_width(const gchar *text) {
    return text ? (gint)strlen(text) : 0;
}

void ui_clear_single_view_lines(const PixelTermApp *app) {
    (void)app;
}

void app_grid_clear_cell_border(const PreviewLayout *layout, gint cell_x, gint cell_y) {
    (void)layout;
    terminal_output_printf("\033[%d;%dHclear-border", cell_y, cell_x);
}

void app_grid_draw_cell_border(const PreviewLayout *layout, gint cell_x, gint cell_y,
                               const char *border_style) {
    (void)layout;
    terminal_output_printf("\033[%d;%dH%sdraw-border", cell_y, cell_x, border_style);
}

typedef struct {
    gboolean fail;
    GString *attempted;
    GString *delivered;
} BookOutput;

static ssize_t book_output_write(void *data, const char *bytes, size_t length) {
    BookOutput *sink = data;
    g_string_append_len(sink->attempted, bytes, length);
    if (sink->fail) { errno = EIO; return -1; }
    if (sink->delivered) g_string_append_len(sink->delivered, bytes, length);
    return (ssize_t)length;
}

static void test_book_preview_output(gconstpointer data) {
    gint scenario = GPOINTER_TO_INT(data);
    gboolean selection = scenario & 1;
    gboolean pending = scenario & 2;
    gboolean success = scenario & 4;
    gboolean renderer_fail = scenario & 8;
    gboolean jump = scenario & 16;
    gboolean kitty_clear = scenario & 32;
    gboolean suppress_clear = scenario & 64;
    PixelTermApp app;
    init_book_preview_app(&app, 4, 20, 80, 30);
    app.book.preview_selected = 1;
    app.needs_screen_clear = kitty_clear;
    app.suppress_full_clear = suppress_clear;
    app.render_profile.protocol = kitty_clear ? RENDER_PROTOCOL_KITTY : RENDER_PROTOCOL_AUTO;
    g_book_preview_stub_state.real_frame_controls = kitty_clear;
    if (jump) {
        app.ui_text_hidden = FALSE;
        app.book.path = "book.pdf";
        app.book.jump_active = TRUE;
    }
    g_book_preview_stub_state.renderer_fail = renderer_fail;
    BookOutput sink = {.fail = !success && !renderer_fail, .attempted = g_string_new(NULL),
                       .delivered = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = book_output_write});
    if (pending) terminal_output_defer("pending-book", TERMINAL_OUTPUT_RESTORE);
    ErrorCode result = selection ? app_render_book_preview_selection_change(&app, 0)
                                 : app_render_book_preview(&app);
    gchar *attempted = g_strdup(sink.attempted->str);
    g_string_truncate(sink.delivered, 0);
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    terminal_output_set_sink(NULL);
    g_assert_cmpint(result, ==, success ? ERROR_NONE : renderer_fail ? ERROR_INVALID_IMAGE : ERROR_OUTPUT_IO);
    g_assert_true(recovered);
    g_assert_cmpstr(sink.delivered->str, ==, success || renderer_fail ? "" : pending ? "\033\\pending-book" : "\033\\");
    if (!success) {
        g_assert_true(app.needs_redraw);
        g_assert_true(app.needs_screen_clear);
    }
    if (kitty_clear) {
        g_assert_true(g_str_has_prefix(attempted, "\033_Ga=d,q=2\033\\"));
        if (success) {
            g_assert_true(g_str_has_prefix(attempted, suppress_clear
                ? "\033_Ga=d,q=2\033\\\033[H" : "\033_Ga=d,q=2\033\\\033[2J"));
            if (suppress_clear) g_assert_null(strstr(attempted, "\033[2J"));
            g_assert_false(app.needs_screen_clear);
            g_assert_false(app.suppress_full_clear);
        } else {
            g_assert_null(strstr(attempted, "\033[2J"));
            g_assert_cmpint(app.suppress_full_clear, ==, suppress_clear);
        }
    }
    if (pending) {
        g_assert_cmpstr(attempted, ==, "\033\\pending-book");
        g_assert_cmpint(g_book_preview_stub_state.create_grid_renderer_calls, ==, 0);
    } else if (!selection) {
        g_assert_cmpint(g_book_preview_stub_state.create_grid_renderer_calls, ==, 1);
        g_assert_cmpint(g_book_preview_stub_state.renderer_destroy_calls, ==, 0);
    }
    if (renderer_fail) g_assert_cmpstr(attempted, ==, "");
    if (jump) g_assert_cmpint(g_book_preview_stub_state.help_calls, ==, 0);
    g_free(attempted);
    g_string_free(sink.attempted, TRUE);
    g_string_free(sink.delivered, TRUE);
    cleanup_book_preview_app(&app);
    if (!pending && !selection)
        g_assert_cmpint(g_book_preview_stub_state.renderer_destroy_calls, ==,
                        renderer_fail ? 0 : 1);
}

static void test_book_output_backoff_and_prompt_failure(gconstpointer data) {
    gint scenario = GPOINTER_TO_INT(data);
    gint operation = scenario & 3;
    gboolean backoff = scenario & 4;
    PixelTermApp app;
    init_book_preview_app(&app, 4, 20, 80, 30);
    app.book.jump_active = TRUE;
    BookOutput sink = {.fail = TRUE, .attempted = g_string_new(NULL),
                       .delivered = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = book_output_write});
    if (backoff) {
        terminal_output_defer("pending-book", TERMINAL_OUTPUT_RESTORE);
        g_assert_false(terminal_output_flush());
    }
    ErrorCode result;
    switch (operation) {
        case 0: result = app_book_jump_render_prompt(&app); break;
        case 1: result = app_book_jump_clear_prompt(&app); break;
        case 2: result = app_render_book_preview(&app); break;
        default: result = app_render_book_preview_selection_change(&app, 1); break;
    }
    g_assert_cmpint(result, ==, ERROR_OUTPUT_IO);
    g_assert_true(app.needs_redraw);
    g_assert_true(app.needs_screen_clear);
    /* Retry timing is covered deterministically by test_terminal_output.c;
     * this integration checks error flags and retained recovery controls. */
    sink.fail = FALSE;
    g_assert_true(terminal_output_flush());
    terminal_output_set_sink(NULL);
    g_assert_cmpstr(sink.delivered->str, ==, backoff ? "\033\\pending-book" : "\033\\");
    g_string_free(sink.attempted, TRUE);
    g_string_free(sink.delivered, TRUE);
    cleanup_book_preview_app(&app);
}

typedef struct {
    gint writes;
    gint successful_writes;
    gboolean recovered;
    GString *delivered;
} PageOutput;

static ssize_t page_output_write(void *data, const char *bytes, size_t length) {
    PageOutput *sink = data;
    if (++sink->writes > sink->successful_writes && !sink->recovered) {
        errno = EIO;
        return -1;
    }
    g_string_append_len(sink->delivered, bytes, length);
    return (ssize_t)length;
}

static void test_book_page_frame_failure(gconstpointer data) {
    gint scenario = GPOINTER_TO_INT(data);
    gint stage = scenario & 3; /* begin, Kitty clear, jump prompt, final flush */
    PixelTermApp app;
    init_book_preview_app(&app, 2, 20, 80, 30);
    app.mode = APP_MODE_BOOK;
    BookToc toc = {0};
    BookTocItem items[40] = {0};
    gboolean is_toc = scenario & 8;
    app.book.toc = is_toc ? &toc : NULL;
    if (is_toc) {
        for (gsize i = 0; i < G_N_ELEMENTS(items); i++) {
            items[i].title = "Chapter";
            items[i].next = i + 1 < G_N_ELEMENTS(items) ? &items[i + 1] : NULL;
        }
        toc.items = items;
        toc.count = G_N_ELEMENTS(items);
        app.book.toc_selected = 30;
        app.book.toc_scroll = 2;
    }
    app.render_profile.protocol = stage == 1 ? RENDER_PROTOCOL_KITTY : RENDER_PROTOCOL_AUTO;
    app.book.jump_active = stage == 2;
    app.suppress_full_clear = TRUE;
    g_book_preview_stub_state.real_frame_controls = TRUE;
    g_book_preview_stub_state.double_page = scenario & 4;
    PageOutput sink = {.successful_writes = stage == 0 ? 0 : 1,
                       .delivered = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = page_output_write});
    ErrorCode result = is_toc ? app_render_book_toc(&app) : app_render_book_page(&app);
    gint writes_at_return = sink.writes;
    gchar *delivered_at_return = g_strdup(sink.delivered->str);
    g_string_truncate(sink.delivered, 0);
    sink.recovered = TRUE;
    gboolean recovered = terminal_output_flush();
    g_assert_cmpint(result, ==, ERROR_OUTPUT_IO);
    if (is_toc) g_assert_cmpint(app.book.toc_scroll, ==, 2);
    g_assert_true(app.needs_redraw);
    g_assert_true(app.needs_screen_clear);
    g_assert_false(app.suppress_full_clear);
    g_assert_true(recovered);
    /* No eager retry after the failing helper; sync-end remains owned by the queue. */
    g_assert_cmpint(writes_at_return, ==, stage == 1 ? 3 : 2);
    g_assert_cmpstr(delivered_at_return, ==, stage == 0 ? "" : "\033[?2026h");
    g_assert_cmpstr(sink.delivered->str, ==, stage == 3
        ? "\033\\\033[?2026l\033\\" : "\033\\\033\\\033[?2026l");
    gint full_clears = g_book_preview_stub_state.full_clears;
    app.suppress_full_clear = TRUE;
    app.book.jump_active = FALSE;
    g_assert_cmpint(is_toc ? app_render_book_toc(&app) : app_render_book_page(&app), ==, ERROR_NONE);
    if (is_toc) g_assert_cmpint(app.book.toc_scroll, ==, 19);
    g_assert_cmpint(g_book_preview_stub_state.full_clears, ==, full_clears + 1);
    g_assert_false(app.needs_screen_clear);
    terminal_output_set_sink(NULL);
    g_free(delivered_at_return);
    g_string_free(sink.delivered, TRUE);
    app.book.toc = NULL;
    cleanup_book_preview_app(&app);
}

static void test_book_preview_viewport_boundary(void) {
    PixelTermApp app;
    gboolean hit, redraw;
    init_book_preview_app(&app, 9, 40, 80, 63);
    app.book.preview_selected = 5;
    g_assert_cmpint(app_book_preview_move_selection(&app, 1, 0), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_selected, ==, 7);
    g_assert_cmpint(app.book.preview_scroll, ==, 3);
    app_handle_mouse_click_book_preview(&app, 41, 32, &redraw, &hit);
    g_assert_false(hit);
    app_handle_mouse_click_book_preview(&app, 1, 32, &redraw, &hit);
    g_assert_true(hit);
    g_assert_true(redraw);
    g_assert_cmpint(app.book.preview_selected, ==, 8);
    app.term_width = 1;
    app.book.preview_zoom = 0;
    g_assert_cmpint(app_book_preview_change_zoom(&app, 0), ==, ERROR_NONE);
    g_assert_cmpint(app.book.preview_zoom, ==, 1);
    cleanup_book_preview_app(&app);
}

static void test_book_preview_hit_bounds(void) {
    PixelTermApp app;
    gboolean hit;
    init_book_preview_app(&app, 3, 20, 41, 30);
    app_handle_mouse_click_book_preview(&app, 0, 6, NULL, &hit);
    g_assert_false(hit);
    app_handle_mouse_click_book_preview(&app, 21, 4, NULL, &hit);
    g_assert_false(hit);
    app_handle_mouse_click_book_preview(&app, 21, 5, NULL, &hit);
    g_assert_true(hit);
    g_assert_cmpint(app.book.preview_selected, ==, 1);
    app_handle_mouse_click_book_preview(&app, 41, 5, NULL, &hit);
    g_assert_false(hit);
    app_handle_mouse_click_book_preview(&app, 21, 16, NULL, &hit);
    g_assert_false(hit);
    app.term_width = 1;
    app_handle_mouse_click_book_preview(&app, 1, 15, NULL, &hit);
    g_assert_true(hit);
    cleanup_book_preview_app(&app);
    init_book_preview_app(&app, 0, 20, 41, 30);
    app_handle_mouse_click_book_preview(&app, 1, 15, NULL, &hit);
    g_assert_false(hit);
    cleanup_book_preview_app(&app);
}

void get_terminal_cell_metrics(gint *width, gint *height, gdouble *aspect) {
    *width = g_book_preview_stub_state.cell_width;
    *height = 20;
    *aspect = 0.5;
}

static void test_grid_cache(void) {
    PixelTermApp app;
    init_book_preview_app(&app, 4, 20, 80, 30);
    BookPreviewStubState *state = &g_book_preview_stub_state;
    state->draw_cells = TRUE;
    g_assert_cmpint(app_render_book_preview(&app), ==, ERROR_NONE);
    app.book.preview_selected++;
    g_assert_cmpint(app_render_book_preview(&app), ==, ERROR_NONE);
    g_assert_cmpint(state->foreground, ==, 2);
    g_assert_cmpint(state->create_grid_renderer_calls, ==, 1);
    app.render_profile.protocol = RENDER_PROTOCOL_KITTY;
    g_assert_cmpint(app_render_book_preview(&app), ==, ERROR_NONE);
    g_assert_cmpint(state->foreground, ==, 4);
    app.book.preview_zoom = 40;
    g_assert_cmpint(app_render_book_preview(&app), ==, ERROR_NONE);
    g_assert_cmpint(state->foreground, ==, 6);
    state->cell_width++;
    g_assert_cmpint(app_render_book_preview(&app), ==, ERROR_NONE);
    g_assert_cmpint(state->foreground, ==, 8);
    cleanup_book_preview_app(&app);
}

static void test_cache_bounds(void) {
    PixelTermApp app;
    init_book_preview_app(&app, 100, 20, 80, 30);
    BookPreviewStubState *state = &g_book_preview_stub_state;
    state->oversized = TRUE;
    state->draw_cells = TRUE;
    g_assert_cmpint(app_render_book_preview(&app), ==, ERROR_NONE);
    g_assert_cmpint(app_render_book_preview(&app), ==, ERROR_NONE);
    g_assert_cmpint(state->foreground, ==, 4);
    state->oversized = FALSE;
    for (int page = 0; page < 97; page++) {
        BookFrame frame;
        g_assert_cmpint(app_book_frame(app.book.cache, page, &frame), ==, ERROR_NONE);
        g_bytes_unref(frame.bytes);
    }
    g_assert_cmpint(app_render_book_preview(&app), ==, ERROR_NONE);
    g_assert_cmpint(state->foreground, ==, 103);
    cleanup_book_preview_app(&app);
}

static void test_prefetch_lifetime(void) {
    PixelTermApp app;
    init_book_preview_app(&app, 2, 20, 80, 30);
    app.mode = APP_MODE_BOOK;
    BookPreviewStubState *state = &g_book_preview_stub_state;
    state->fail_prefetch = TRUE;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    app.book.page = 1;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    g_assert_cmpint(state->background, ==, 1);
    g_assert_cmpint(state->foreground, ==, 2);
    state->fail_prefetch = FALSE;
    app.book.page = 0;
    app.term_width++;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    app.book.doc = (BookDocument *)0x2;
    app.book.page = 1;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    g_assert_cmpint(state->foreground, ==, 4);
    g_assert_cmpint(state->background, ==, 2);
    app.book.page = 0;
    app.term_width++;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    cleanup_book_preview_app(&app);
    g_assert_cmpint(state->background, ==, 3);
    g_assert_cmpint(state->active, ==, 0);
    g_assert_cmpint(state->renderer_destroy_calls, ==, 4);
}

static void test_prefetch_navigation(gconstpointer data) {
    PixelTermApp app;
    gint step = GPOINTER_TO_INT(data);
    init_book_preview_app(&app, 8 * step, 20, 80, 30);
    app.mode = APP_MODE_BOOK;
    BookPreviewStubState *state = &g_book_preview_stub_state;
    state->double_page = step == 2;
    for (gint i = 7; i >= 5; --i) {
        app.book.page = i * step;
        g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    }
    app.book.page = step;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    app.book.page = 3 * step;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    cleanup_book_preview_app(&app);
    /* Two reverse turns warmed adjacent pages; neither jump should start more work. */
    g_assert_cmpint(state->foreground, ==, 4 * step);
    g_assert_cmpint(state->background, ==, 2 * step);
}

static void test_spread_horizontal_turn(void) {
    PixelTermApp app;
    init_book_preview_app(&app, 8, 20, 80, 30);
    app.mode = APP_MODE_BOOK;
    g_book_preview_stub_state.double_page = TRUE;
    for (int page = 6; page >= 4; --page) {
        app.book.page = page;
        g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    }
    cleanup_book_preview_app(&app);
    g_assert_cmpint(g_book_preview_stub_state.foreground, ==, 3);
    g_assert_cmpint(g_book_preview_stub_state.background, ==, 2);
}

static void test_spread_backward_to_odd_page_prefetches_first_page(void) {
    PixelTermApp app;
    init_book_preview_app(&app, 6, 20, 80, 30);
    app.mode = APP_MODE_BOOK;
    BookPreviewStubState *state = &g_book_preview_stub_state;
    state->double_page = TRUE;
    app.book.page = 3;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    app.book.page = 1;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    app.book.page = 0;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    cleanup_book_preview_app(&app);
    /* Page 3->1 backward spread prefetches page 0 so landing on (0,1) needs no foreground render.
     */
    g_assert_cmpint(state->foreground, ==, 4);
    g_assert_cmpint(state->background, ==, 2);
    g_assert_cmpint(state->background_pages[0], ==, 5);
    g_assert_cmpint(state->background_pages[1], ==, 0);
}

static void test_reader_cache(gconstpointer data) {
    PixelTermApp app;
    int step = GPOINTER_TO_INT(data);
    init_book_preview_app(&app, 2 * step, 20, 80, 30);
    app.mode = APP_MODE_BOOK;
    BookPreviewStubState *state = &g_book_preview_stub_state;
    state->double_page = step == 2;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    app.book.page += step;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    g_assert_cmpint(state->renderer_initialize_calls, ==, 1);
    g_assert_cmpint(state->foreground, ==, step);
    g_assert_cmpint(state->background, ==, step);
    app.help_visible = TRUE;
    g_assert_cmpint(app_render_book_page(&app), ==, ERROR_NONE);
    g_assert_cmpint(state->renderer_initialize_calls, ==, 2);
    g_assert_true(state->last_force_text);
    cleanup_book_preview_app(&app);
    g_assert_cmpint(state->renderer_destroy_calls, ==, 2);
}

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/cache/prefetch_lifetime", test_prefetch_lifetime);
    g_test_add_data_func("/cache/navigation/single", GINT_TO_POINTER(1), test_prefetch_navigation);
    g_test_add_data_func("/cache/navigation/spread", GINT_TO_POINTER(2), test_prefetch_navigation);
    g_test_add_func("/cache/navigation/horizontal", test_spread_horizontal_turn);
    g_test_add_func("/cache/navigation/spread_backward_edge",
                    test_spread_backward_to_odd_page_prefetches_first_page);
    g_test_add_func("/cache/bounds", test_cache_bounds);
    g_test_add_func("/cache/grid", test_grid_cache);
    g_test_add_data_func("/cache/single", GINT_TO_POINTER(1), test_reader_cache);
    g_test_add_data_func("/cache/spread", GINT_TO_POINTER(2), test_reader_cache);
    g_test_add_func("/app_book_preview/hit_bounds", test_book_preview_hit_bounds);
    g_test_add_func("/app_book_preview/viewport_boundary", test_book_preview_viewport_boundary);
    g_test_add_data_func("/app_book_toc/output/begin_failure", GINT_TO_POINTER(8), test_book_page_frame_failure);
    g_test_add_data_func("/app_book_toc/output/clear_failure", GINT_TO_POINTER(9), test_book_page_frame_failure);
    g_test_add_data_func("/app_book_toc/output/final_failure", GINT_TO_POINTER(11), test_book_page_frame_failure);
    g_test_add_data_func("/app_book_page/output/begin_failure", GINT_TO_POINTER(0), test_book_page_frame_failure);
    g_test_add_data_func("/app_book_page/output/clear_failure", GINT_TO_POINTER(1), test_book_page_frame_failure);
    g_test_add_data_func("/app_book_page/output/prompt_failure", GINT_TO_POINTER(2), test_book_page_frame_failure);
    g_test_add_data_func("/app_book_page/output/final_failure", GINT_TO_POINTER(3), test_book_page_frame_failure);
    g_test_add_data_func("/app_book_page/output/spread_begin_failure", GINT_TO_POINTER(4), test_book_page_frame_failure);
    g_test_add_data_func("/app_book_page/output/spread_clear_failure", GINT_TO_POINTER(5), test_book_page_frame_failure);
    g_test_add_data_func("/app_book_page/output/spread_prompt_failure", GINT_TO_POINTER(6), test_book_page_frame_failure);
    g_test_add_data_func("/app_book_page/output/spread_final_failure", GINT_TO_POINTER(7), test_book_page_frame_failure);
    g_test_add_data_func("/app_preview_book/output/prompt_render_failure", GINT_TO_POINTER(0), test_book_output_backoff_and_prompt_failure);
    g_test_add_data_func("/app_preview_book/output/prompt_clear_failure", GINT_TO_POINTER(1), test_book_output_backoff_and_prompt_failure);
    g_test_add_data_func("/app_preview_book/output/prompt_render_backoff", GINT_TO_POINTER(4), test_book_output_backoff_and_prompt_failure);
    g_test_add_data_func("/app_preview_book/output/prompt_clear_backoff", GINT_TO_POINTER(5), test_book_output_backoff_and_prompt_failure);
    g_test_add_data_func("/app_preview_book/output/full_backoff", GINT_TO_POINTER(6), test_book_output_backoff_and_prompt_failure);
    g_test_add_data_func("/app_preview_book/output/selection_backoff", GINT_TO_POINTER(7), test_book_output_backoff_and_prompt_failure);
    g_test_add_func("/app_preview_book/entry/previous_error", test_entry_with_previous_error);
    g_test_add_data_func("/app_preview_book/output/full_final_failure", GINT_TO_POINTER(0), test_book_preview_output);
    g_test_add_data_func("/app_preview_book/output/selection_final_failure", GINT_TO_POINTER(1), test_book_preview_output);
    g_test_add_data_func("/app_preview_book/output/full_pending_failure", GINT_TO_POINTER(2), test_book_preview_output);
    g_test_add_data_func("/app_preview_book/output/selection_pending_failure", GINT_TO_POINTER(3), test_book_preview_output);
    g_test_add_data_func("/app_preview_book/output/full_success", GINT_TO_POINTER(4), test_book_preview_output);
    g_test_add_data_func("/app_preview_book/output/kitty_clear_before_redraw", GINT_TO_POINTER(36), test_book_preview_output);
    g_test_add_data_func("/app_preview_book/output/kitty_clear_failure", GINT_TO_POINTER(32), test_book_preview_output);
    g_test_add_data_func("/app_preview_book/output/kitty_clear_with_ansi_clear_suppressed", GINT_TO_POINTER(100), test_book_preview_output);
    g_test_add_data_func("/app_preview_book/output/kitty_clear_failure_with_ansi_clear_suppressed", GINT_TO_POINTER(96), test_book_preview_output);
    g_test_add_data_func("/app_preview_book/output/selection_success", GINT_TO_POINTER(5), test_book_preview_output);
    g_test_add_data_func("/app_preview_book/output/renderer_failure", GINT_TO_POINTER(8), test_book_preview_output);
    g_test_add_data_func("/app_preview_book/output/full_jump_failure", GINT_TO_POINTER(16), test_book_preview_output);
    g_test_add_data_func("/app_preview_book/output/selection_jump_failure", GINT_TO_POINTER(17), test_book_preview_output);

    g_test_add_func("/app_preview_book/scroll_pages/keeps_last_page_non_overlapping",
                    test_scroll_pages_keeps_last_page_non_overlapping);
    g_test_add_func("/app_preview_book/scroll_pages/persists_destination_page_after_render",
                    test_scroll_pages_persists_destination_page_after_render);
    g_test_add_func("/app_preview_book/render/normalizes_last_page_to_page_boundary",
                    test_render_book_preview_normalizes_last_page_to_page_boundary);
    g_test_add_func("/app_preview_book/page_move/round_trip_restores_selection_on_short_last_page",
                    test_page_move_round_trip_restores_selection_on_short_last_page);
    g_test_add_func("/app_preview_book/page_move/round_trip_restores_middle_row_on_short_last_page",
                    test_page_move_round_trip_restores_middle_row_on_short_last_page);
    g_test_add_func("/app_preview_book/page_move/clamps_top_slot_on_short_last_page_after_render",
                    test_page_move_clamps_top_slot_on_short_last_page_after_render);
    g_test_add_func("/app_preview_book/page_move/round_trip_uses_clamped_column_on_partial_final_row",
                    test_page_move_round_trip_uses_clamped_column_on_partial_final_row);
    g_test_add_func("/app_book_page/help_overlay/forces_text_rendering",
                    test_book_page_help_overlay_forces_text_rendering);

    return g_test_run();
}
