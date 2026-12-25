#include <glib.h>

#include "input.h"
#include "input_dispatch_book_internal.h"
#include "input_dispatch_pending_clicks_internal.h"

ErrorCode input_dispatch_process_pending_clicks(PixelTermApp *app) {
    ErrorCode result = ERROR_NONE;
    if (!app) {
        return ERROR_NONE;
    }
    if (app->book.toc_visible) {
        app->input.single_click.pending = FALSE;
        app->input.preview_click.pending = FALSE;
        return ERROR_NONE;
    }

    if (app->input.single_click.pending &&
        (app_is_single_mode(app) || app_is_book_mode(app))) {
        gint64 current_time = g_get_monotonic_time();
        if (current_time - app->input.single_click.pending_time > INPUT_DOUBLE_CLICK_THRESHOLD_US) {
            gboolean reverse = app->input.single_click.reverse;
            app->input.single_click.pending = FALSE;
            app->input.single_click.reverse = FALSE;
            if (app_is_book_mode(app)) {
                gint page_step = (app_book_use_double_page(app) ? 2 : 1) * (reverse ? -1 : 1);
                result = input_dispatch_book_change_page(app, page_step);
                if (result == ERROR_OUTPUT_IO)
                    return result;
            } else {
                result = reverse ? app_previous_image(app) : app_next_image(app);
                if (result == ERROR_OUTPUT_IO)
                    return result;
                if (result == ERROR_NONE && app->needs_redraw) {
                    app->suppress_full_clear = TRUE;
                    app->async.render_request = TRUE;
                    result = app_refresh_display(app);
                    if (result == ERROR_OUTPUT_IO)
                        return result;
                    app->needs_redraw = FALSE;
                }
            }
        }
    } else if (app->input.single_click.pending) {
        app->input.single_click.pending = FALSE;
        app->input.single_click.reverse = FALSE;
    }

    if (app->input.preview_click.pending &&
        (app_is_book_preview_mode(app) || app_is_preview_mode(app))) {
        gint64 current_time = g_get_monotonic_time();
        if (current_time - app->input.preview_click.pending_time > INPUT_DOUBLE_CLICK_THRESHOLD_US) {
            app->input.preview_click.pending = FALSE;
            gboolean redraw_needed = FALSE;
            if (app_is_book_preview_mode(app)) {
                gint old_selected = app->book.preview_selected;
                gint old_scroll = app->book.preview_scroll;
                result = app_handle_mouse_click_book_preview(app, app->input.preview_click.x,
                                                             app->input.preview_click.y,
                                                             &redraw_needed, NULL);
                if (result == ERROR_OUTPUT_IO)
                    return result;
                if (redraw_needed) {
                    if (app->book.preview_scroll != old_scroll) {
                        result = app_render_book_preview(app);
                        if (result == ERROR_OUTPUT_IO)
                            return result;
                    } else if (app->book.preview_selected != old_selected) {
                        result = app_render_book_preview_selection_change(app, old_selected);
                        if (result == ERROR_OUTPUT_IO)
                            return result;
                    }
                }
            } else if (app_is_preview_mode(app)) {
                gint old_selected = app->preview.selected;
                gint old_scroll = app->preview.scroll;
                result = app_handle_mouse_click_preview(app, app->input.preview_click.x,
                                                        app->input.preview_click.y, &redraw_needed,
                                                        NULL);
                if (result == ERROR_OUTPUT_IO)
                    return result;
                if (redraw_needed) {
                    if (app->preview.scroll != old_scroll) {
                        result = app_render_preview_grid(app);
                        if (result == ERROR_OUTPUT_IO)
                            return result;
                    } else if (app->preview.selected != old_selected) {
                        result = app_render_preview_selection_change(app, old_selected);
                        if (result == ERROR_OUTPUT_IO)
                            return result;
                    }
                }
            }
        }
    } else if (app->input.preview_click.pending) {
        app->input.preview_click.pending = FALSE;
    }

    if (app_is_file_manager_mode(app) && app->input.file_manager_click.pending) {
        gint64 current_time = g_get_monotonic_time();
        if (current_time - app->input.file_manager_click.pending_time > INPUT_DOUBLE_CLICK_THRESHOLD_US) {
            app->input.file_manager_click.pending = FALSE;
            gint old_selected = app->file_manager.selected_entry;
            gint old_scroll = app->file_manager.scroll_offset;
            result = app_handle_mouse_file_manager(app, app->input.file_manager_click.x,
                                                   app->input.file_manager_click.y);
            if (result == ERROR_OUTPUT_IO)
                return result;
            if (app->file_manager.selected_entry != old_selected || app->file_manager.scroll_offset != old_scroll) {
                return app_render_file_manager(app);
            }
        }
    } else if (!app_is_file_manager_mode(app) && app->input.file_manager_click.pending) {
        app->input.file_manager_click.pending = FALSE;
    }
    return result;
}
