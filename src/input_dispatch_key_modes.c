#include "input_dispatch_key_modes_internal.h"
#include "app_mode_transaction_internal.h"
#include "input_dispatch_helpers.h"

ErrorCode input_dispatch_handle_key_press_preview(PixelTermApp *app, InputHandler *input_handler,
                                                  const InputEvent *event) {
    ErrorCode result = ERROR_NONE;
    switch ((gint)event->key_code) {
    case KEY_LEFT:
    case (KeyCode)'h': {
        gint old_selected = app->preview.selected;
        gint old_scroll = app->preview.scroll;
        app_preview_move_selection(app, 0, -1);
        if (app->preview.scroll != old_scroll) {
            result = app_render_preview_grid(app);
            if (result == ERROR_OUTPUT_IO)
                return result;
        } else if (app->preview.selected != old_selected) {
            result = app_render_preview_selection_change(app, old_selected);
            if (result == ERROR_OUTPUT_IO)
                return result;
        }
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_lr,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_lr));
        break;
    }
    case KEY_RIGHT:
    case (KeyCode)'l': {
        gint old_selected = app->preview.selected;
        gint old_scroll = app->preview.scroll;
        app_preview_move_selection(app, 0, 1);
        if (app->preview.scroll != old_scroll) {
            result = app_render_preview_grid(app);
            if (result == ERROR_OUTPUT_IO)
                return result;
        } else if (app->preview.selected != old_selected) {
            result = app_render_preview_selection_change(app, old_selected);
            if (result == ERROR_OUTPUT_IO)
                return result;
        }
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_lr,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_lr));
        break;
    }
    case (KeyCode)'k':
    case KEY_UP: {
        gint old_selected = app->preview.selected;
        gint old_scroll = app->preview.scroll;
        app_preview_move_selection(app, -1, 0);
        if (app->preview.scroll != old_scroll) {
            result = app_render_preview_grid(app);
            if (result == ERROR_OUTPUT_IO)
                return result;
        } else if (app->preview.selected != old_selected) {
            result = app_render_preview_selection_change(app, old_selected);
            if (result == ERROR_OUTPUT_IO)
                return result;
        }
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_ud,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_ud));
        break;
    }
    case (KeyCode)'j':
    case KEY_DOWN: {
        gint old_selected = app->preview.selected;
        gint old_scroll = app->preview.scroll;
        app_preview_move_selection(app, 1, 0);
        if (app->preview.scroll != old_scroll) {
            result = app_render_preview_grid(app);
            if (result == ERROR_OUTPUT_IO)
                return result;
        } else if (app->preview.selected != old_selected) {
            result = app_render_preview_selection_change(app, old_selected);
            if (result == ERROR_OUTPUT_IO)
                return result;
        }
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_ud,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_ud));
        break;
    }
    case KEY_PAGE_DOWN: {
        gint old_selected = app->preview.selected;
        gint old_scroll = app->preview.scroll;
        app_preview_page_move(app, 1);
        if (app->preview.scroll != old_scroll) {
            result = app_render_preview_grid(app);
            if (result == ERROR_OUTPUT_IO)
                return result;
        } else if (app->preview.selected != old_selected) {
            result = app_render_preview_selection_change(app, old_selected);
            if (result == ERROR_OUTPUT_IO)
                return result;
        }
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_page,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_page));
        break;
    }
    case KEY_PAGE_UP: {
        gint old_selected = app->preview.selected;
        gint old_scroll = app->preview.scroll;
        app_preview_page_move(app, -1);
        if (app->preview.scroll != old_scroll) {
            result = app_render_preview_grid(app);
            if (result == ERROR_OUTPUT_IO)
                return result;
        } else if (app->preview.selected != old_selected) {
            result = app_render_preview_selection_change(app, old_selected);
            if (result == ERROR_OUTPUT_IO)
                return result;
        }
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_page,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_page));
        break;
    }
    case (KeyCode)'+':
    case (KeyCode)'=':
        return app_preview_change_zoom(app, 1);
    case (KeyCode)'-':
        return app_preview_change_zoom(app, -1);
    case KEY_TAB:
        if (app->return_to_mode == RETURN_MODE_PREVIEW) {
            result = app_exit_preview(app, TRUE);
            if (result != ERROR_NONE)
                return result;
            return app_refresh_display(app);
        } else {
            ReturnMode saved_return_mode = app->return_to_mode;
            gint saved_index = app->current_index;
            if (app->preview.selected >= 0 && app->preview.selected < app->total_images) {
                app->current_index = app->preview.selected;
            }
            app->return_to_mode = RETURN_MODE_PREVIEW;
            ErrorCode entered = app_try_enter_file_manager(app);
            if (entered != ERROR_NONE) {
                app->current_index = saved_index;
                app->return_to_mode = saved_return_mode;
                app->needs_redraw = TRUE;
                app->needs_screen_clear = TRUE;
                app->suppress_full_clear = FALSE;
                if (entered != ERROR_OUTPUT_IO) {
                    return app_render_preview_grid(app);
                }
                return entered;
            }
            app_reset_image_view(app);
            if (saved_return_mode == RETURN_MODE_PREVIEW_VIRTUAL &&
                app->file_manager.previous_selected_entry >= 0) {
                app->file_manager.selected_entry = app->file_manager.previous_selected_entry;
                app->file_manager.previous_selected_entry = -1;
            }
            return app_render_file_manager(app);
        }
    case KEY_ENTER:
    case 13:
        if (app->return_to_mode == RETURN_MODE_PREVIEW_VIRTUAL) {
            app->return_to_mode = RETURN_MODE_PREVIEW;
        }
        result = app_exit_preview(app, TRUE);
        if (result != ERROR_NONE)
            return result;
        return app_refresh_display(app);
    default:
        break;
    }
    return result;
}
