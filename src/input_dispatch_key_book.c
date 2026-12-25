#include "input_dispatch_key_modes_internal.h"
#include "app_mode_transaction_internal.h"

#include <stdlib.h>
#include <string.h>

#include "input_dispatch_book_internal.h"
#include "input_dispatch_helpers.h"

static const gint k_book_jump_max_digits = 12;
static ErrorCode book_jump_start(PixelTermApp *app) {
    if (!app || app->book.jump_active) {
        return ERROR_NONE;
    }
    BookState previous = app->book;
    app->book.jump_buf[0] = '\0';
    app->book.jump_len = 0;
    app->book.jump_active = TRUE;
    app->book.jump_dirty = FALSE;
    ErrorCode result = app_book_jump_render_prompt(app);
    if (result != ERROR_NONE) {
        app->book = previous;
    }
    return result;
}

static ErrorCode book_jump_cancel(PixelTermApp *app) {
    if (!app || !app->book.jump_active) {
        return ERROR_NONE;
    }
    ErrorCode result = app_book_jump_clear_prompt(app);
    if (result != ERROR_NONE) return result;
    app->book.jump_active = FALSE;
    app->book.jump_dirty = FALSE;
    app->book.jump_len = 0;
    app->book.jump_buf[0] = '\0';
    return ERROR_NONE;
}

static ErrorCode book_jump_commit(PixelTermApp *app) {
    if (!app) {
        return ERROR_NONE;
    }
    if (!app->book.jump_active) {
        return ERROR_NONE;
    }
    if (!app->book.jump_dirty || app->book.jump_len <= 0) {
        return book_jump_cancel(app);
    }
    gint total = app->book.page_count;
    if (total < 1) total = 1;
    gint value = atoi(app->book.jump_buf);
    if (value < 1) value = 1;
    if (value > total) value = total;

    if (app_is_book_preview_mode(app)) {
        gint old_selected = app->book.preview_selected;
        gint old_scroll = app->book.preview_scroll;
        ErrorCode result = book_jump_cancel(app);
        if (result != ERROR_NONE)
            return result;
        app_book_preview_jump_to_page(app, value - 1);
        if (app->book.preview_scroll != old_scroll) {
            return app_render_book_preview(app);
        } else if (app->book.preview_selected != old_selected) {
            return app_render_book_preview_selection_change(app, old_selected);
        }
    } else if (app_is_book_mode(app)) {
        if (value - 1 == app->book.page) {
            return book_jump_cancel(app);
        }
        ErrorCode result = book_jump_cancel(app);
        if (result != ERROR_NONE)
            return result;
        app->suppress_full_clear = TRUE;
        return input_dispatch_book_enter_and_render_page(app, value - 1);
    }
    return ERROR_NONE;
}

ErrorCode input_dispatch_key_modes_handle_book_jump_input(PixelTermApp *app,
                                                          const InputEvent *event) {
    if (!app || !app->book.jump_active || !event || event->type != INPUT_KEY_PRESS) {
        return ERROR_NONE;
    }

    if (event->key_code == KEY_ESCAPE) {
        return book_jump_cancel(app);
    }
    if (event->key_code == (KeyCode)'p' || event->key_code == (KeyCode)'P') {
        return book_jump_cancel(app);
    }
    if (event->key_code == KEY_ENTER || event->key_code == 13) {
        return book_jump_commit(app);
    }
    if (event->key_code == KEY_BACKSPACE || event->key_code == KEY_DELETE) {
        if (app->book.jump_len > 0) {
            BookState previous = app->book;
            app->book.jump_len--;
            app->book.jump_buf[app->book.jump_len] = '\0';
            app->book.jump_dirty = TRUE;
            ErrorCode result = app_book_jump_render_prompt(app);
            if (result != ERROR_NONE) {
                app->book = previous;
            }
            return result;
        }
        return ERROR_NONE;
    }
    if (event->key_code >= (KeyCode)'0' && event->key_code <= (KeyCode)'9') {
        gint total = app->book.page_count;
        if (total < 1) total = 1;
        char total_text[16];
        g_snprintf(total_text, sizeof(total_text), "%d", total);
        gint total_len = (gint)strlen(total_text);
        gint max_len = total_len > 0 ? total_len : 1;
        if (max_len > k_book_jump_max_digits) max_len = k_book_jump_max_digits;
        if (max_len > (gint)(sizeof(app->book.jump_buf) - 1)) {
            max_len = (gint)(sizeof(app->book.jump_buf) - 1);
        }
        if (app->book.jump_len < max_len) {
            BookState previous = app->book;
            app->book.jump_buf[app->book.jump_len++] = (char)event->key_code;
            app->book.jump_buf[app->book.jump_len] = '\0';
            app->book.jump_dirty = TRUE;
            ErrorCode result = app_book_jump_render_prompt(app);
            if (result != ERROR_NONE) {
                app->book = previous;
            }
            return result;
        }
        return ERROR_NONE;
    }

    return ERROR_NONE;
}

static ErrorCode handle_key_press_book_toc(PixelTermApp *app, InputHandler *input_handler,
                                           const InputEvent *event) {
    if (!app || !app->book.toc || !event) {
        return ERROR_NONE;
    }

    gint old_selected = app->book.toc_selected;
    gint old_scroll = app->book.toc_scroll;

    switch ((gint)event->key_code) {
        case KEY_UP:
        case (KeyCode)'k':
            app_book_toc_move_selection(app, -1);
            input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_ud, G_N_ELEMENTS(input_dispatch_nav_keys_ud));
            break;
        case KEY_DOWN:
        case (KeyCode)'j':
            app_book_toc_move_selection(app, 1);
            input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_ud, G_N_ELEMENTS(input_dispatch_nav_keys_ud));
            break;
        case KEY_PAGE_UP:
            app_book_toc_page_move(app, -1);
            input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_page, G_N_ELEMENTS(input_dispatch_nav_keys_page));
            break;
        case KEY_PAGE_DOWN:
            app_book_toc_page_move(app, 1);
            input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_page, G_N_ELEMENTS(input_dispatch_nav_keys_page));
            break;
        case KEY_HOME:
            if (app->book.toc->count > 0) {
                app_book_toc_move_selection(app, -app->book.toc_selected);
            }
            break;
        case KEY_END:
            if (app->book.toc->count > 0) {
                gint delta = (app->book.toc->count - 1) - app->book.toc_selected;
                app_book_toc_move_selection(app, delta);
            }
            break;
        case KEY_ENTER:
        case 13: {
            gint page = app_book_toc_get_selected_page(app);
            app->book.toc_visible = FALSE;
            if (page >= 0) {
                ErrorCode result = input_dispatch_book_enter_and_render_page(app, page);
                if (result != ERROR_NONE) {
                    app->book.toc_visible = TRUE;
                    if (result != ERROR_OUTPUT_IO)
                        return app_render_book_toc(app);
                }
                return result;
            } else if (app_is_book_preview_mode(app)) {
                return app_render_book_preview(app);
            } else {
                return app_render_book_page(app);
            }
        }
        case KEY_ESCAPE:
        case (KeyCode)'t':
        case (KeyCode)'T':
            app->book.toc_visible = FALSE;
            if (app_is_book_preview_mode(app)) {
                return app_render_book_preview(app);
            } else {
                return app_render_book_page(app);
            }
        default:
            break;
    }

    if (app->book.toc_visible &&
        (app->book.toc_selected != old_selected || app->book.toc_scroll != old_scroll)) {
        return app_render_book_toc(app);
    }
    return ERROR_NONE;
}

ErrorCode input_dispatch_handle_key_press_book_preview(PixelTermApp *app,
                                                       InputHandler *input_handler,
                                                       const InputEvent *event) {
    if (app && app->book.toc_visible) {
        return handle_key_press_book_toc(app, input_handler, event);
    }
    if (app && app->book.jump_active) {
        return ERROR_NONE;
    }
    ErrorCode result = ERROR_NONE;
    switch ((gint)event->key_code) {
    case KEY_LEFT:
    case (KeyCode)'h': {
        gint old_selected = app->book.preview_selected;
        gint old_scroll = app->book.preview_scroll;
        app_book_preview_move_selection(app, 0, -1);
        if (app->book.preview_scroll != old_scroll) {
            result = app_render_book_preview(app);
        } else if (app->book.preview_selected != old_selected) {
            result = app_render_book_preview_selection_change(app, old_selected);
        }
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_lr,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_lr));
        break;
    }
    case KEY_RIGHT:
    case (KeyCode)'l': {
        gint old_selected = app->book.preview_selected;
        gint old_scroll = app->book.preview_scroll;
        app_book_preview_move_selection(app, 0, 1);
        if (app->book.preview_scroll != old_scroll) {
            result = app_render_book_preview(app);
        } else if (app->book.preview_selected != old_selected) {
            result = app_render_book_preview_selection_change(app, old_selected);
        }
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_lr,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_lr));
        break;
    }
    case (KeyCode)'k':
    case KEY_UP: {
        gint old_selected = app->book.preview_selected;
        gint old_scroll = app->book.preview_scroll;
        app_book_preview_move_selection(app, -1, 0);
        if (app->book.preview_scroll != old_scroll) {
            result = app_render_book_preview(app);
        } else if (app->book.preview_selected != old_selected) {
            result = app_render_book_preview_selection_change(app, old_selected);
        }
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_ud,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_ud));
        break;
    }
    case (KeyCode)'j':
    case KEY_DOWN: {
        gint old_selected = app->book.preview_selected;
        gint old_scroll = app->book.preview_scroll;
        app_book_preview_move_selection(app, 1, 0);
        if (app->book.preview_scroll != old_scroll) {
            result = app_render_book_preview(app);
        } else if (app->book.preview_selected != old_selected) {
            result = app_render_book_preview_selection_change(app, old_selected);
        }
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_ud,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_ud));
        break;
    }
    case KEY_PAGE_DOWN: {
        gint old_selected = app->book.preview_selected;
        gint old_scroll = app->book.preview_scroll;
        app_book_preview_page_move(app, 1);
        if (app->book.preview_scroll != old_scroll) {
            result = app_render_book_preview(app);
        } else if (app->book.preview_selected != old_selected) {
            result = app_render_book_preview_selection_change(app, old_selected);
        }
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_page,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_page));
        break;
    }
    case KEY_PAGE_UP: {
        gint old_selected = app->book.preview_selected;
        gint old_scroll = app->book.preview_scroll;
        app_book_preview_page_move(app, -1);
        if (app->book.preview_scroll != old_scroll) {
            result = app_render_book_preview(app);
        } else if (app->book.preview_selected != old_selected) {
            result = app_render_book_preview_selection_change(app, old_selected);
        }
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_page,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_page));
        break;
    }
    case (KeyCode)'p':
    case (KeyCode)'P':
        return book_jump_start(app);
    case (KeyCode)'+':
    case (KeyCode)'=':
        app_book_preview_change_zoom(app, 1);
        return app_render_book_preview(app);
    case (KeyCode)'-':
        app_book_preview_change_zoom(app, -1);
        return app_render_book_preview(app);
    case KEY_ENTER:
    case 13:
    case KEY_TAB: {
        ErrorCode entry = app_enter_book_page(app, app->book.preview_selected);
        if (entry == ERROR_NONE) {
            return app_render_book_page(app);
        } else if (entry != ERROR_OUTPUT_IO) {
            return app_refresh_display(app);
        }
        return entry;
    }
    case (KeyCode)'t':
    case (KeyCode)'T':
        if (app->book.toc) {
            app->book.toc_visible = !app->book.toc_visible;
            if (app->book.toc_visible) {
                app_book_toc_sync_to_page(app, app->book.preview_selected);
                return app_render_book_toc(app);
            } else {
                return app_render_book_preview(app);
            }
        } else {
            app->book.toc_visible = FALSE;
            return app_render_book_preview(app);
        }
    default:
        break;
    }
    return result;
}

ErrorCode input_dispatch_handle_key_press_book(PixelTermApp *app, InputHandler *input_handler,
                                               const InputEvent *event) {
    if (app && app->book.toc_visible) {
        return handle_key_press_book_toc(app, input_handler, event);
    }
    if (app && app->book.jump_active) {
        return ERROR_NONE;
    }
    gint page_step = app_book_use_double_page(app) ? 2 : 1;
    ErrorCode result = ERROR_NONE;
    switch ((gint)event->key_code) {
    case KEY_LEFT:
    case (KeyCode)'h':
        result = input_dispatch_book_change_page(app, -1);
        if (result == ERROR_OUTPUT_IO)
            return result;
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_lr,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_lr));
        break;
    case KEY_RIGHT:
    case (KeyCode)'l':
        result = input_dispatch_book_change_page(app, 1);
        if (result == ERROR_OUTPUT_IO)
            return result;
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_lr,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_lr));
        break;
    case KEY_UP:
    case (KeyCode)'k':
        result = input_dispatch_book_change_page(app, -page_step);
        if (result == ERROR_OUTPUT_IO)
            return result;
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_ud,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_ud));
        break;
    case KEY_DOWN:
    case (KeyCode)'j':
        result = input_dispatch_book_change_page(app, page_step);
        if (result == ERROR_OUTPUT_IO)
            return result;
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_ud,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_ud));
        break;
    case KEY_PAGE_UP:
        result = input_dispatch_book_change_page(app, -page_step * 10);
        if (result == ERROR_OUTPUT_IO)
            return result;
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_page,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_page));
        break;
    case KEY_PAGE_DOWN:
        result = input_dispatch_book_change_page(app, page_step * 10);
        if (result == ERROR_OUTPUT_IO)
            return result;
        input_dispatch_skip_queued_navigation(input_handler, input_dispatch_nav_keys_page,
                                              G_N_ELEMENTS(input_dispatch_nav_keys_page));
        break;
    case (KeyCode)'p':
    case (KeyCode)'P':
        return book_jump_start(app);
    case KEY_ENTER:
    case 13: {
        ErrorCode entry = app_enter_book_preview(app);
        if (entry == ERROR_NONE) {
            return app_render_book_preview(app);
        } else if (entry != ERROR_OUTPUT_IO) {
            return app_refresh_display(app);
        }
        return entry;
    }
    case KEY_TAB: {
        gchar *book_path = app->book.path ? g_strdup(app->book.path) : NULL;
        ErrorCode entry = app_try_enter_file_manager(app);
        if (entry != ERROR_NONE) {
            app->needs_redraw = TRUE;
            if (entry != ERROR_OUTPUT_IO) {
                app->suppress_full_clear = FALSE;
                entry = app_render_book_page(app);
            }
            g_free(book_path);
            return entry;
        }
        app_close_book(app);
        if (book_path) {
            app_file_manager_select_path(app, book_path);
            g_free(book_path);
        }
        return app_render_file_manager(app);
    }
    case (KeyCode)'t':
    case (KeyCode)'T':
        if (app->book.toc) {
            app->book.toc_visible = !app->book.toc_visible;
            if (app->book.toc_visible) {
                app_book_toc_sync_to_page(app, app->book.page);
                return app_render_book_toc(app);
            } else {
                return app_render_book_page(app);
            }
        } else {
            app->book.toc_visible = FALSE;
            return app_render_book_page(app);
        }
    default:
        break;
    }
    return result;
}
