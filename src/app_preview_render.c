#include "app_preview_render_internal.h"
#include "app_preview_shared_internal.h"
#include "media_utils.h"
#include "preloader.h"
#include "terminal_output.h"
#include "text_utils.h"
#include "ui_render_utils.h"
#include "video_player.h"

typedef struct {
    PixelTermApp *app;
    ImageRenderer *renderer;
    gint next_index;
    GArray *pending;
    gboolean completing;
} PreviewGridRenderContext;

typedef struct {
    GridRenderCell cell;
    gboolean submitted;
} PendingCell;

static GridRenderResult app_preview_render_cell(const GridRenderContext *context,
                                                const GridRenderCell *cell,
                                                void *userdata) {
    PreviewGridRenderContext *render_ctx = (PreviewGridRenderContext *)userdata;
    if (!render_ctx || !render_ctx->app || !render_ctx->renderer) {
        return GRID_RENDER_STOP_ALL;
    }

    if (!render_ctx->app->image_files ||
        (guint)render_ctx->next_index >= render_ctx->app->image_files->len) {
        return GRID_RENDER_STOP_ALL;
    }

    PixelTermApp *app = render_ctx->app;
    const gchar *filepath =
        g_ptr_array_index(render_ctx->app->image_files, render_ctx->next_index++);
    if (!filepath) {
        return GRID_RENDER_STOP_ROW;
    }

    MediaKind media_kind = media_classify(filepath);
    gboolean is_video = media_is_video(media_kind);

    const char *border_style =
        (app->return_to_mode == RETURN_MODE_PREVIEW_VIRTUAL) ? "\033[33;1m" : "\033[34;1m";
    app_draw_grid_cell_background(context->layout,
                                  cell->cell_x,
                                  cell->cell_y,
                                  cell->use_border,
                                  border_style);

    GBytes *cached = NULL;
    GString view = {0};
    GString *rendered = NULL;
    gint rendered_w = 0;
    gint rendered_h = 0;
    gboolean graphics_mode = FALSE;
    gboolean cacheable = !app->help_visible && app->preloader && app->preload_enabled;
    PreloadFileSignature before = {0};

    if (cacheable) {
        cached = preloader_ref_cached_image(app->preloader, filepath, context->content_width,
                                             context->content_height, &rendered_w, &rendered_h, &graphics_mode);
        if (cached) {
            view.str = (gchar *)g_bytes_get_data(cached, &view.len);
            rendered = &view;
        }
    }

    if (!rendered && render_ctx->pending && (is_video || is_image_file(filepath))) {
        ErrorCode result = preloader_add_task(app->preloader, filepath, PRELOAD_VISIBLE_PRIORITY,
                                              context->content_width, context->content_height);
        PendingCell pending = {*cell, result == ERROR_NONE};
        g_array_append_val(render_ctx->pending, pending);
        terminal_output_printf("\033[%d;%dH%.*s", cell->content_y + context->content_height / 2,
                               cell->content_x + MAX(0, (context->content_width - 3) / 2),
                               context->content_width, "...");
        return GRID_RENDER_CONTINUE;
    }

    if (!rendered) {
        if (cacheable) before = preload_file_signature(filepath);
        if (is_video) {
            gboolean worker_failed =
                render_ctx->completing &&
                preloader_has_failed_render(app->preloader, filepath, context->content_width,
                                            context->content_height);
            if (!worker_failed)
                rendered = video_player_render_thumbnail(render_ctx->renderer, filepath);
        } else {
            rendered = renderer_render_image_file(render_ctx->renderer, filepath);
        }
    }

    if (!rendered) {
        if (is_video) {
            const char *label = "VIDEO";
            gint label_len = (gint)strlen(label);
            gint label_row = cell->content_y + context->content_height / 2;
            gint label_col = cell->content_x + (context->content_width - label_len) / 2;
            if (label_row < cell->content_y) label_row = cell->content_y;
            if (label_col < cell->content_x) label_col = cell->content_x;
            terminal_output_printf("\033[%d;%dH\033[35m%s\033[0m", label_row, label_col, label);
        }
        return GRID_RENDER_CONTINUE;
    }

    if (!cached) {
        renderer_get_rendered_dimensions(render_ctx->renderer, &rendered_w, &rendered_h);
        graphics_mode = renderer_is_graphics_mode(render_ctx->renderer);
    }

    app_draw_preview_content(cell->content_x,
                             cell->content_y,
                             context->content_width,
                             context->content_height,
                             rendered_w,
                             rendered_h,
                             graphics_mode,
                             rendered);
    if (cached) {
        g_bytes_unref(cached);
    } else if (before.valid) {
        preloader_cache_take(app->preloader,
                            filepath,
                            rendered,
                            rendered_w,
                            rendered_h,
                            graphics_mode,
                            context->content_width,
                            context->content_height, before);
    } else {
        g_string_free(rendered, TRUE);
    }

    return GRID_RENDER_CONTINUE;
}

static gboolean preview_pending_layout_matches(const PixelTermApp *app) {
    return app && app->image_files && app->image_files == app->preview_pending_files &&
           app->total_images == app->preview_pending_total &&
           (gint)app->image_files->len == app->preview_pending_total &&
           app->ui_text_hidden == app->preview_pending_ui_hidden &&
           app->preview.scroll == app->preview_pending_scroll &&
           app->preview.zoom == app->preview_pending_zoom &&
           app->term_width == app->preview_pending_width &&
           app->term_height == app->preview_pending_height;
}

void app_preview_render_cells(const GridRenderContext *context, PixelTermApp *app,
                              ImageRenderer *renderer, gint start_index) {
    if (!context || !app || !renderer) {
        return;
    }

    PreviewGridRenderContext render_ctx = {
        .app = app, .renderer = renderer, .next_index = start_index};
    ImagePreloader *p = app->preloader;
    if (p && p->preview_pending)
        g_array_set_size(p->preview_pending, 0);
    if (app->preload_enabled && !app->help_visible && preloader_can_notify(p)) {
        // Old visible tasks have equal priority and can fill the entire queue.
        if (p->preview_pending && !preview_pending_layout_matches(app))
            preloader_clear_queue(p);
        if (!p->preview_pending)
            p->preview_pending = g_array_new(FALSE, FALSE, sizeof(PendingCell));
        render_ctx.pending = p->preview_pending;
        app->preview_pending_files = app->image_files;
        app->preview_pending_scroll = app->preview.scroll;
        app->preview_pending_zoom = app->preview.zoom;
        app->preview_pending_width = app->term_width;
        app->preview_pending_height = app->term_height;
        app->preview_pending_total = app->total_images;
        app->preview_pending_ui_hidden = app->ui_text_hidden;
    }
    grid_render_cells(context, app_preview_render_cell, &render_ctx);
}

void app_process_preview_completions(PixelTermApp *app) {
    ImagePreloader *p = app ? app->preloader : NULL;
    GArray *pending = p ? p->preview_pending : NULL;
    if (!pending || !pending->len)
        return;
    if (!app_is_preview_mode(app) || app->help_visible || !preview_pending_layout_matches(app)) {
        g_array_set_size(pending, 0);
        return;
    }
    if (!terminal_output_ready(g_get_monotonic_time()))
        return;

    PreviewLayout layout = preview_layout_new(
        app->term_width, app->term_height, ui_preview_header_lines(app),
        app_preview_bottom_reserved_lines(app), app->preview.zoom, app->total_images);
    preview_layout_scroll_to(&layout, app->preview.scroll);
    gint w = MAX(1, layout.cell_width - 2), h = MAX(1, layout.cell_height - 2);
    GridRenderContext grid = {&layout, w, h, app->preview.selected};
    PreviewGridRenderContext render = {.app = app, .completing = TRUE};
    gboolean async = app->preload_enabled && preloader_can_notify(p);
    GArray *remaining = g_array_new(FALSE, FALSE, sizeof(PendingCell));
    GPtrArray *completed_paths = g_ptr_array_new();
    for (guint i = 0; i < pending->len; i++) {
        PendingCell item = g_array_index(pending, PendingCell, i);
        gint idx = item.cell.index;
        if (idx < 0 || (guint)idx >= app->image_files->len)
            continue;
        const char *path = g_ptr_array_index(app->image_files, idx);
        if (async && !item.submitted) {
            item.submitted =
                preloader_add_task(p, path, PRELOAD_VISIBLE_PRIORITY, w, h) == ERROR_NONE;
            g_array_index(pending, PendingCell, i) = item;
        }
        if (async && (!item.submitted || preloader_has_pending_task(p, path, w, h))) {
            g_array_append_val(remaining, item);
            continue;
        }
        // Recheck cache and file signature; fall back once on failure or eviction.
        if (!render.renderer) {
            render.renderer = app_create_grid_renderer(app, w, h, NULL);
            if (!render.renderer) {
                for (guint j = i; j < pending->len; j++) {
                    PendingCell tail = g_array_index(pending, PendingCell, j);
                    g_array_append_val(remaining, tail);
                }
                g_ptr_array_unref(completed_paths);
                g_array_unref(p->preview_pending);
                p->preview_pending = remaining;
                app->needs_redraw = TRUE;
                return;
            }
        }
        item.cell.use_border =
            idx == app->preview.selected && layout.cell_width >= 4 && layout.cell_height >= 4;
        render.next_index = idx;
        app_preview_render_cell(&grid, &item.cell, &render);
        g_ptr_array_add(completed_paths, (gpointer)path);
    }
    if (render.renderer) {
        renderer_destroy(render.renderer);
        if (!terminal_output_flush()) {
            /* Retain pending cells and failure markers so output recovery repaints cleanly. */
            g_ptr_array_unref(completed_paths);
            g_array_unref(remaining);
            app->needs_redraw = TRUE;
            app->needs_screen_clear = TRUE;
            return;
        }
    }
    for (guint i = 0; i < completed_paths->len; i++) {
        preloader_clear_failed_render(p, g_ptr_array_index(completed_paths, i), w, h);
    }
    g_ptr_array_unref(completed_paths);
    g_array_unref(p->preview_pending);
    p->preview_pending = remaining;
}

void app_preview_render_selected_filename(PixelTermApp *app) {
    if (!app || app->ui_text_hidden || app->term_height < 3) {
        return;
    }

    const gchar *sel_path = app_preview_get_selected_filepath(app);
    if (!sel_path) {
        return;
    }

    gchar *base = g_path_get_basename(sel_path);
    gchar *safe = sanitize_for_terminal(base);
    gint max_width = ui_filename_max_width(app);
    if (max_width <= 0) {
        max_width = app->term_width;
    }
    gchar *display_name = truncate_utf8_middle_keep_suffix(safe, max_width);
    gint row = app->term_height - 2;
    ui_render_centered_row(row, app->term_width, display_name, "\033[34m");
    g_free(display_name);
    g_free(safe);
    g_free(base);
}

void app_preview_clear_cell_border(const PixelTermApp *app, const PreviewLayout *layout,
                                   gint index) {
    if (!app || !layout) {
        return;
    }

    gint cell_x = 0;
    gint cell_y = 0;
    if (!preview_layout_cell_origin(layout, index, &cell_x, &cell_y)) {
        return;
    }
    app_grid_clear_cell_border(layout, cell_x, cell_y);
}

void app_preview_draw_cell_border(const PixelTermApp *app, const PreviewLayout *layout,
                                  gint index) {
    if (!app || !layout) {
        return;
    }

    gint cell_x = 0;
    gint cell_y = 0;
    if (!preview_layout_cell_origin(layout, index, &cell_x, &cell_y)) {
        return;
    }
    const char *border_style = (app->return_to_mode == RETURN_MODE_PREVIEW_VIRTUAL)
                                   ? "\033[33;1m"
                                   : "\033[34;1m";
    app_grid_draw_cell_border(layout, cell_x, cell_y, border_style);
}

ErrorCode app_preview_print_info(PixelTermApp *app) {
    if (!app) {
        return ERROR_MEMORY_ALLOC;
    }
    if (!app_is_preview_mode(app)) {
        return ERROR_INVALID_ARGS;
    }
    if (!app_has_images(app)) {
        return ERROR_INVALID_IMAGE;
    }
    if (!terminal_output_ready(g_get_monotonic_time())) {
        return ERROR_OUTPUT_IO;
    }

    const gchar *filepath = app_preview_get_selected_filepath(app);
    gint display_index = app->preview.selected;
    if (!filepath) {
        return ERROR_FILE_NOT_FOUND;
    }

    gchar *basename = g_path_get_basename(filepath);
    gchar *dirname = g_path_get_dirname(filepath);
    gchar *safe_basename = sanitize_for_terminal(basename);
    gchar *safe_dirname = sanitize_for_terminal(dirname);
    gint width = 0;
    gint height = 0;
    renderer_get_media_dimensions(filepath, &width, &height);
    gint64 file_size = get_file_size(filepath);
    gdouble file_size_mb = file_size > 0 ? file_size / (1024.0 * 1024.0) : 0.0;
    const char *ext = get_file_extension(filepath);
    gdouble aspect = (height > 0) ? (gdouble)width / height : 0.0;

    get_terminal_size(&app->term_width, &app->term_height);

    gint start_row = app->term_height - 8;
    if (start_row < 1) start_row = 1;

    const char *labels[7] = {
        "📁 Filename:",
        "📂 Path:",
        "📄 Index:",
        "💾 File size:",
        "📐 Dimensions:",
        "🎨 Format:",
        "📏 Aspect ratio:"
    };

    char values[7][256];
    g_snprintf(values[0], sizeof(values[0]), "%s", safe_basename ? safe_basename : "");
    g_snprintf(values[1], sizeof(values[1]), "%s", safe_dirname ? safe_dirname : "");
    g_snprintf(values[2], sizeof(values[2]), "%d/%d", display_index + 1, app->total_images);
    g_snprintf(values[3], sizeof(values[3]), "%.1f MB", file_size_mb);
    g_snprintf(values[4], sizeof(values[4]), "%d x %d pixels", width, height);
    g_snprintf(values[5], sizeof(values[5]), "%s", ext ? ext + 1 : "unknown");
    g_snprintf(values[6], sizeof(values[6]), "%.2f", aspect);

    for (gint i = 0; i < 7; i++) {
        gint row = start_row + i;
        terminal_output_printf("\033[%d;1H", row);
        for (gint c = 0; c < app->term_width; c++)
            terminal_output_putc(' ');
        terminal_output_printf("\033[%d;1H\033[36m%s\033[0m %s", row, labels[i], values[i]);
    }
    terminal_output_printf("\033[0m");
    gboolean output_ok = terminal_output_flush();

    g_free(safe_basename);
    g_free(safe_dirname);
    g_free(basename);
    g_free(dirname);
    return output_ok ? ERROR_NONE : ERROR_OUTPUT_IO;
}
