#include "app.h"
#include "app_preview_render_internal.h"
#include "app_preview_shared_internal.h"
#include "grid_render.h"
#include "preload_control.h"
#include "ui_render_utils.h"
#include "terminal_output.h"

static PreviewLayout app_preview_calculate_layout(PixelTermApp *app) {
    if (app->preview.zoom <= 0)
        app->preview.zoom = 30;
    return preview_layout_new(app->term_width, app->term_height, ui_preview_header_lines(app),
                              app_preview_bottom_reserved_lines(app), app->preview.zoom,
                              app->total_images);
}

static void app_preview_adjust_scroll(PixelTermApp *app, const PreviewLayout *layout) {
    app->preview.scroll = preview_layout_page_start(layout, app->preview.selected);
}

static const gchar *app_preview_get_filepath_at(const PixelTermApp *app, gint target_index) {
    if (!app || !app->image_files || target_index < 0) {
        return NULL;
    }
    if ((guint)target_index >= app->image_files->len) {
        return NULL;
    }

    return g_ptr_array_index(app->image_files, target_index);
}

static void app_preview_normalize_state(PixelTermApp *app, const PreviewLayout *layout) {
    if (!app || !layout || app->total_images <= 0) {
        return;
    }

    gint normalized_index = app->preview.selected;
    if (normalized_index < 0) {
        normalized_index = 0;
    }
    if (normalized_index >= app->total_images) {
        normalized_index = app->total_images - 1;
    }

    if (normalized_index != app->preview.selected) {
        app->preview.selected = normalized_index;
    }

    app_preview_adjust_scroll(app, layout);
}

// Queue preload tasks for currently visible (and adjacent) preview cells
static void app_preview_queue_preloads(PixelTermApp *app, const PreviewLayout *layout) {
    if (!app || !layout || !app->preloader || !app->preload_enabled) {
        return;
    }

    gint content_width = MAX(2, layout->cell_width - 2);
    gint content_height = MAX(2, layout->cell_height - 2);

    // Visible misses are already submitted by app_preview_render_cells().
    gint start_row = MAX(0, app->preview.scroll - 1);
    gint end_row = MIN(layout->rows, app->preview.scroll + layout->visible_rows + 1);
    for (gint row = start_row; row < end_row; row++) {
        if (row >= app->preview.scroll && row < app->preview.scroll + layout->visible_rows)
            continue;
        for (gint col = 0; col < layout->cols; col++) {
            gint idx = row * layout->cols + col;
            if (idx >= app->total_images) {
                break;
            }
            const gchar *filepath = app_preview_get_filepath_at(app, idx);
            gint distance = ABS(idx - app->preview.selected);
            gint priority = (distance == 0) ? 0 : (distance <= layout->cols ? 1 : 5 + distance);
            preloader_add_task(app->preloader, filepath, priority, content_width, content_height);
        }
    }
}

const gchar *app_preview_get_selected_filepath(PixelTermApp *app) {
    return app ? app_preview_get_filepath_at(app, app->preview.selected) : NULL;
}

// Move selection inside preview grid
ErrorCode app_preview_move_selection(PixelTermApp *app, gint delta_row, gint delta_col) {
    if (!app) {
        return ERROR_MEMORY_ALLOC;
    }
    if (!app_is_preview_mode(app)) {
        return ERROR_INVALID_ARGS;
    }
    if (!app_has_images(app)) {
        return ERROR_INVALID_IMAGE;
    }

    PreviewLayout layout = app_preview_calculate_layout(app);
    app_preview_normalize_state(app, &layout);
    gint old_scroll = app->preview.scroll;
    app->preview.selected =
        preview_layout_move(&layout, app->preview.selected, delta_row, delta_col);
    app_preview_adjust_scroll(app, &layout);
    if (app->preview.scroll != old_scroll) {
        app->needs_screen_clear = TRUE;
    }
    return ERROR_NONE;
}

// Jump a page up/down based on visible rows
ErrorCode app_preview_page_move(PixelTermApp *app, gint direction) {
    if (!app) {
        return ERROR_MEMORY_ALLOC;
    }
    if (!app_is_preview_mode(app)) {
        return ERROR_INVALID_ARGS;
    }
    if (!app_has_images(app)) {
        return ERROR_INVALID_IMAGE;
    }

    PreviewLayout layout = app_preview_calculate_layout(app);
    app_preview_normalize_state(app, &layout);
    gint old_scroll = app->preview.scroll;
    app->preview.selected = preview_layout_page_move(&layout, app->preview.selected, direction);
    app_preview_adjust_scroll(app, &layout);
    if (app->preview.scroll != old_scroll) {
        app->needs_screen_clear = TRUE;
    }
    return ERROR_NONE;
}

// Change preview zoom (target cell width) by stepping column count
ErrorCode app_preview_change_zoom(PixelTermApp *app, gint delta) {
    if (!app) {
        return ERROR_MEMORY_ALLOC;
    }
    if (!app_is_preview_mode(app)) {
        return ERROR_INVALID_ARGS;
    }

    gint usable_width = app->term_width > 0 ? app->term_width : 80;
    if (!preview_change_zoom(usable_width, 12, delta, &app->preview.zoom)) {
        return ERROR_NONE;
    }
    app->needs_screen_clear = TRUE;
    return app_render_preview_grid(app);
}

ErrorCode app_handle_mouse_click_preview(PixelTermApp *app,
                                         gint mouse_x,
                                         gint mouse_y,
                                         gboolean *redraw_needed,
                                         gboolean *out_hit) {
    if (!app) {
        if (redraw_needed) *redraw_needed = FALSE;
        if (out_hit) *out_hit = FALSE;
        return ERROR_MEMORY_ALLOC;
    }
    if (!app_is_preview_mode(app)) {
        if (redraw_needed) *redraw_needed = FALSE;
        if (out_hit) *out_hit = FALSE;
        return ERROR_INVALID_ARGS;
    }
    if (redraw_needed) *redraw_needed = FALSE; // Default to no redraw
    if (out_hit) *out_hit = FALSE; // Default to no hit

    PreviewLayout layout = app_preview_calculate_layout(app);
    preview_layout_scroll_to(&layout, app->preview.scroll);
    gint index = preview_layout_index_at(&layout, mouse_x, mouse_y);
    if (index >= 0) {
        if (out_hit) *out_hit = TRUE;
        if (app->preview.selected != index) { // Check if selection actually changed
            app->preview.selected = index;
            app->current_index = index; // Also update current index for consistency
            if (redraw_needed) *redraw_needed = TRUE;
        }
    }

    return ERROR_NONE;
}


ErrorCode app_enter_preview(PixelTermApp *app) {
    if (!app) {
        return ERROR_MEMORY_ALLOC;
    }
    if (!app_has_images(app)) {
        return ERROR_INVALID_IMAGE;
    }

    GArray *invalid = g_array_new(FALSE, FALSE, sizeof(guint));
    gint valid_count = 0, selected = -1;
    for (guint i = 0; app->image_files && i < app->image_files->len; i++) {
        if (!is_valid_media_file(g_ptr_array_index(app->image_files, i))) {
            g_array_append_val(invalid, i);
            continue;
        }
        if ((gint)i == app->current_index)
            selected = valid_count;
        valid_count++;
    }
    if (!valid_count) {
        g_array_free(invalid, TRUE);
        return ERROR_INVALID_IMAGE;
    }

    /* Stop before clearing; output failure intentionally leaves playback stopped.
     * Commit the list only after output succeeds. */
    ErrorCode prepared = app_prepare_mode_entry(app, TRUE);
    if (prepared != ERROR_NONE) {
        if (prepared == ERROR_OUTPUT_IO) {
            app->needs_redraw = TRUE;
            app->needs_screen_clear = TRUE;
        }
        g_array_free(invalid, TRUE);
        return prepared;
    }
    if (!ui_clear_kitty_images(app)) {
        app->needs_redraw = TRUE;
        app->needs_screen_clear = TRUE;
        g_array_free(invalid, TRUE);
        return ERROR_OUTPUT_IO;
    }
    ui_clear_screen_for_refresh(app);
    if (!terminal_output_flush()) {
        app->needs_redraw = TRUE;
        app->needs_screen_clear = TRUE;
        g_array_free(invalid, TRUE);
        return ERROR_OUTPUT_IO;
    }
    ErrorCode transitioned = app_transition_mode(app, APP_MODE_PREVIEW);
    if (transitioned != ERROR_NONE) {
        app->needs_redraw = TRUE;
        app->needs_screen_clear = TRUE;
        g_array_free(invalid, TRUE);
        return transitioned;
    }
    for (gint i = (gint)invalid->len - 1; i >= 0; i--)
        g_ptr_array_remove_index(app->image_files, g_array_index(invalid, guint, i));
    g_array_free(invalid, TRUE);
    app->total_images = valid_count;
    if (selected >= 0) app->current_index = selected;
    else if (app->current_index >= valid_count) app->current_index = 0;

    app->preview.selected = app->current_index >= 0 ? app->current_index : 0;

    // For yellow border mode (RETURN_MODE_PREVIEW_VIRTUAL), always select first image
    if (app->return_to_mode == RETURN_MODE_PREVIEW_VIRTUAL) {
        app->preview.selected = 0;
    }

    app->needs_redraw = TRUE;

    return ERROR_NONE;
}


ErrorCode app_exit_preview(PixelTermApp *app, gboolean open_selected) {
    if (!app) {
        return ERROR_MEMORY_ALLOC;
    }
    if (!app_is_preview_mode(app)) {
        return ERROR_NONE;
    }

    if (open_selected && app_has_images(app)) {
        if (app->preview.selected >= 0 && app->preview.selected < app->total_images) {
            app->current_index = app->preview.selected;
        }
        app_reset_image_view(app);
    }

    (void)app_transition_mode(app, APP_MODE_SINGLE);
    app->info_visible = FALSE;
    app->needs_redraw = TRUE;
    app_preloader_queue_directory(app);
    return ERROR_NONE;
}

// Render preview grid of images
ErrorCode app_render_preview_grid(PixelTermApp *app) {
    if (!app) {
        return ERROR_MEMORY_ALLOC;
    }
    if (!app_is_preview_mode(app)) {
        return ERROR_INVALID_ARGS;
    }
    if (!app_has_images(app)) {
        return ERROR_INVALID_IMAGE;
    }
    if (app->preloader && app->preloader->preview_pending) {
        g_array_set_size(app->preloader->preview_pending, 0);
    }
    if (!terminal_output_ready(g_get_monotonic_time())) {
        app->needs_redraw = TRUE;
        app->needs_screen_clear = TRUE;
        return ERROR_OUTPUT_IO;
    }

    // Update terminal dimensions and force full clear if size changed
    gint prev_width = app->term_width;
    gint prev_height = app->term_height;
    get_terminal_size(&app->term_width, &app->term_height);
    if ((prev_width > 0 && prev_width != app->term_width) ||
        (prev_height > 0 && prev_height != app->term_height)) {
        app->needs_screen_clear = TRUE;
    }

    PreviewLayout layout = app_preview_calculate_layout(app);
    app_preview_normalize_state(app, &layout);

    gboolean cleared_screen = app->needs_screen_clear;
    if (app->needs_screen_clear) {
        // An ANSI screen clear can leave Kitty placements from the old layout visible.
        if (!ui_clear_kitty_images(app)) {
            app->needs_redraw = TRUE;
            return ERROR_OUTPUT_IO;
        }
        terminal_output_printf("\033[2J\033[H\033[0m");  // Clear screen and move cursor to top-left
        app->needs_screen_clear = FALSE;
    } else {
        terminal_output_printf(
            "\033[H\033[0m");  // Move cursor to top-left (don't clear screen to avoid flicker)
    }

    // Renderer reused for all cells to avoid repeated init/decode overhead
    gint content_width = layout.cell_width - 2;
    gint content_height = layout.cell_height - 2;
    if (content_width < 1) content_width = 1;
    if (content_height < 1) content_height = 1;
    ErrorCode renderer_error = ERROR_NONE;
    ImageRenderer *renderer = app_create_grid_renderer(app, content_width, content_height, &renderer_error);
    if (!renderer) {
        terminal_output_discard();
        app->needs_redraw = TRUE;
        if (cleared_screen) {
            app->needs_screen_clear = TRUE;
        }
        return renderer_error != ERROR_NONE ? renderer_error : ERROR_MEMORY_ALLOC;
    }

    if (!app->ui_text_hidden) {
        ui_render_centered_row(1, app->term_width, "Preview Grid", NULL);

        gint rows_per_page = layout.visible_rows > 0 ? layout.visible_rows : 1;
        gint total_pages = (layout.rows + rows_per_page - 1) / rows_per_page;
        if (total_pages < 1) total_pages = 1;
        gint current_page = (app->preview.scroll + rows_per_page - 1) / rows_per_page + 1;
        if (current_page < 1) current_page = 1;
        if (current_page > total_pages) current_page = total_pages;
        char page_text[32];
        g_snprintf(page_text, sizeof(page_text), "%d/%d", current_page, total_pages);
        ui_render_centered_row(2, app->term_width, "", NULL);
        ui_render_centered_row(3, app->term_width, page_text, NULL);
    }

    preview_layout_scroll_to(&layout, app->preview.scroll);
    gint start_index = layout.start_row * layout.cols;
    GridRenderContext grid_context = {.layout = &layout,
                                      .content_width = content_width,
                                      .content_height = content_height,
                                      .selected_index = app->preview.selected};
    app_preview_render_cells(&grid_context, app, renderer, start_index);
    app_preview_queue_preloads(app, &layout);

    app_preview_render_selected_filename(app);

    // Footer hints centered on last line
    if (app->term_height > 0 && !app->ui_text_hidden) {
        const HelpSegment segments[] = {
            {"←/→/↑/↓", "Move"},
            {"PgUp/PgDn", "Page"},
            {"Enter", "Open"},
            {"TAB", "Toggle"},
            {"?", "Help"},
            {"r", "Delete"},
            {"+/-", "Zoom"},
            {"~", "Zen"},
            {"ESC", "Exit"}
        };
        ui_print_centered_help_line(app->term_height, app->term_width, segments, G_N_ELEMENTS(segments));
    }

    gboolean output_success = terminal_output_flush();
    renderer_destroy(renderer);
    if (!output_success) {
        if (app->preloader && app->preloader->preview_pending) {
            g_array_set_size(app->preloader->preview_pending, 0);
        }
        app->needs_redraw = TRUE;
        app->needs_screen_clear = TRUE;
    }
    return output_success ? ERROR_NONE : ERROR_OUTPUT_IO;
}

ErrorCode app_render_preview_selection_change(PixelTermApp *app, gint old_index) {
    if (!app) {
        return ERROR_MEMORY_ALLOC;
    }
    if (!app_is_preview_mode(app)) {
        return ERROR_INVALID_ARGS;
    }
    if (!app_has_images(app)) {
        return ERROR_INVALID_IMAGE;
    }
    if (app->preloader && app->preloader->preview_pending) {
        g_array_set_size(app->preloader->preview_pending, 0);
    }
    if (!terminal_output_ready(g_get_monotonic_time())) {
        app->needs_redraw = TRUE;
        app->needs_screen_clear = TRUE;
        return ERROR_OUTPUT_IO;
    }

    gint old_scroll = app->preview.scroll;
    PreviewLayout layout = app_preview_calculate_layout(app);
    app_preview_adjust_scroll(app, &layout);
    if (app->preview.scroll != old_scroll) {
        return app_render_preview_grid(app);
    }

    gint selected_row = app->preview.selected / layout.cols;
    if (selected_row < app->preview.scroll ||
        selected_row >= app->preview.scroll + layout.visible_rows) {
        return app_render_preview_grid(app);
    }

    app_preview_queue_preloads(app, &layout);

    preview_layout_scroll_to(&layout, app->preview.scroll);

    if (old_index != app->preview.selected) {
        app_preview_clear_cell_border(app, &layout, old_index);
    }
    app_preview_draw_cell_border(app, &layout, app->preview.selected);
    app_preview_render_selected_filename(app);

    ui_end_sync_update();
    if (!terminal_output_flush()) {
        app->needs_redraw = TRUE;
        app->needs_screen_clear = TRUE;
        return ERROR_OUTPUT_IO;
    }
    return ERROR_NONE;
}
