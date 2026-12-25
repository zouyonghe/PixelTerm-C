#include "input_dispatch_core.h"

#include <glib.h>

#include "common.h"
#include "gif_player.h"
#include "input_dispatch.h"
#include "input_dispatch_book_internal.h"
#include "input_dispatch_delete_internal.h"
#include "input_dispatch_key_modes_internal.h"
#include "input_dispatch_media_internal.h"
#include "input_dispatch_mouse_modes_internal.h"
#include "input_dispatch_pending_clicks_internal.h"
#include "input_dispatch_router_internal.h"
#include "preload_control.h"
#include "video_player.h"

static const AppModeVTable *get_mode_vtable(const PixelTermApp *app);

static ErrorCode app_pause_video_for_resize(PixelTermApp *app) {
    if (!app || !app->video_player) {
        return ERROR_NONE;
    }
    if (!input_dispatch_current_is_video(app)) {
        app->video_was_playing_before_resize = FALSE;
        return ERROR_NONE;
    }
    if (video_player_is_playing(app->video_player)) {
        app->video_was_playing_before_resize = TRUE;
        return video_player_pause(app->video_player);
    }
    return ERROR_NONE;
}

static ErrorCode render_single(PixelTermApp *app) {
    get_terminal_size(&app->term_width, &app->term_height);
    app_preloader_update_terminal(app);
    if (app->gif_player)
        gif_player_update_terminal_size(app->gif_player);
    if (app->video_player)
        video_player_update_terminal_size(app->video_player);
    return app_render_current_image(app);
}
static ErrorCode render_preview(PixelTermApp *app) {
    return app_render_preview_grid(app);
}
static ErrorCode render_file_manager(PixelTermApp *app) {
    return app_render_file_manager(app);
}
static ErrorCode render_book(PixelTermApp *app) {
    return app_render_book_page(app);
}
static ErrorCode render_book_preview(PixelTermApp *app) {
    return app_render_book_preview(app);
}

static ErrorCode handle_mouse_press_book_toc(PixelTermApp *app, const InputEvent *event) {
    gboolean redraw_needed = FALSE;
    ErrorCode click =
        app_handle_mouse_click_book_toc(app, event->mouse_x, event->mouse_y, &redraw_needed, NULL);
    if (click != ERROR_NONE)
        return click;
    if (redraw_needed) {
        return app_render_book_toc(app);
    }
    return ERROR_NONE;
}

static ErrorCode handle_mouse_press(PixelTermApp *app, const InputEvent *event) {
    if (app && app->book.toc_visible) {
        return handle_mouse_press_book_toc(app, event);
    }
    const AppModeVTable *handlers = get_mode_vtable(app);
    if (handlers && handlers->mouse_press) {
        return handlers->mouse_press(app, event);
    }
    return ERROR_NONE;
}

static ErrorCode handle_mouse_double_click_book_toc(PixelTermApp *app, const InputEvent *event) {
    gboolean redraw_needed = FALSE;
    gboolean hit = FALSE;
    ErrorCode click =
        app_handle_mouse_click_book_toc(app, event->mouse_x, event->mouse_y, &redraw_needed, &hit);
    if (click != ERROR_NONE)
        return click;
    if (!hit) {
        return ERROR_NONE;
    }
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

static ErrorCode handle_mouse_double_click(PixelTermApp *app, const InputEvent *event) {
    if (app && app->book.toc_visible) {
        return handle_mouse_double_click_book_toc(app, event);
    }
    const AppModeVTable *handlers = get_mode_vtable(app);
    if (handlers && handlers->mouse_double_click) {
        return handlers->mouse_double_click(app, event);
    }
    return ERROR_NONE;
}

static ErrorCode handle_mouse_scroll_book_toc(PixelTermApp *app, const InputEvent *event) {
    if (!app || !app->book.toc_visible) {
        return ERROR_NONE;
    }
    gint old_selected = app->book.toc_selected;
    gint old_scroll = app->book.toc_scroll;

    if (event->mouse_button == MOUSE_SCROLL_UP) {
        app_book_toc_move_selection(app, -1);
    } else if (event->mouse_button == MOUSE_SCROLL_DOWN) {
        app_book_toc_move_selection(app, 1);
    }

    if (app->book.toc_selected != old_selected || app->book.toc_scroll != old_scroll) {
        return app_render_book_toc(app);
    }
    return ERROR_NONE;
}

static ErrorCode handle_mouse_scroll(PixelTermApp *app, const InputEvent *event) {
    if (app && app->book.toc_visible) {
        return handle_mouse_scroll_book_toc(app, event);
    }
    const AppModeVTable *handlers = get_mode_vtable(app);
    if (handlers && handlers->mouse_scroll) {
        return handlers->mouse_scroll(app, event);
    }
    return ERROR_NONE;
}

static void process_animation_events(PixelTermApp *app) {
    if (!app) {
        return;
    }

    gboolean animation_playing = (app->gif_player && gif_player_is_playing(app->gif_player)) ||
                                 (app->video_player && video_player_is_playing(app->video_player));
    if (!animation_playing) {
        return;
    }

    if (g_main_context_pending(NULL)) {
        g_main_context_iteration(NULL, FALSE);
    }
}

static ErrorCode handle_key_press_common(PixelTermApp *app, InputHandler *input_handler,
                                         const InputEvent *event, gboolean *handled) {
    *handled = TRUE;
    switch ((gint)event->key_code) {
        case KEY_ESCAPE:
            app->running = FALSE;
            input_handler->should_exit = TRUE;
            return ERROR_NONE;
        case (KeyCode)'d':
        case (KeyCode)'D':
            if (!app_is_single_mode(app)) {
                *handled = FALSE;
                return ERROR_NONE;
            }
            app->render_profile.dither_enabled = !app->render_profile.dither_enabled;
            if (app->preloader) {
                preloader_stop(app->preloader);
                preloader_cache_clear(app->preloader);
                preloader_initialize(app->preloader, &app->render_profile);
                preloader_start(app->preloader);
            }
            return app_render_by_mode(app);
        case (KeyCode)'i':
            if (app_is_book_mode(app) || app_is_book_preview_mode(app)) {
                return ERROR_NONE;
            }
            if (!app_is_preview_mode(app)) {
                return app_display_image_info(app);
            }
            return ERROR_NONE;
        case (KeyCode)'?':
            return app_display_help(app);
        case (KeyCode)'f':
        case (KeyCode)'F':
            return input_dispatch_key_modes_toggle_video_fps(app);
        case (KeyCode)'~':
        case (KeyCode)'`':
            if (!app_is_file_manager_mode(app)) {
                gboolean info_was_visible = app->info_visible;
                app->ui_text_hidden = !app->ui_text_hidden;
                if (app->ui_text_hidden) {
                    app->info_visible = FALSE;
                }
                if (app_is_book_preview_mode(app)) {
                    app->suppress_full_clear = TRUE;
                    app->needs_screen_clear = TRUE;
                } else if (app_is_preview_mode(app)) {
                    app->needs_screen_clear = TRUE;
                } else if (!info_was_visible) {
                    app->suppress_full_clear = TRUE;
                }
                gboolean preserve_pause = app->preserve_media_pause_on_redraw;
                if (input_dispatch_current_is_video(app) && app->video_player &&
                    video_player_has_video(app->video_player) && !video_player_is_playing(app->video_player)) {
                    app->preserve_media_pause_on_redraw = TRUE;
                }
                ErrorCode result = app_render_by_mode(app);
                app->preserve_media_pause_on_redraw = preserve_pause;
                return result;
            }
            return ERROR_NONE;
        default:
            *handled = FALSE;
            return ERROR_NONE;
    }
}

static const AppModeVTable *get_mode_vtable(const PixelTermApp *app) {
    static const AppModeVTable k_single = {
        .key_press = input_dispatch_handle_key_press_single,
        .mouse_press = input_dispatch_handle_mouse_press_single,
        .mouse_double_click = input_dispatch_handle_mouse_double_click_single,
        .mouse_scroll = input_dispatch_handle_mouse_scroll_single,
        .render = render_single,
        .resize = render_single,
    };
    static const AppModeVTable k_preview = {
        .key_press = input_dispatch_handle_key_press_preview,
        .mouse_press = input_dispatch_handle_mouse_press_preview,
        .mouse_double_click = input_dispatch_handle_mouse_double_click_preview,
        .mouse_scroll = input_dispatch_handle_mouse_scroll_preview,
        .render = render_preview,
        .resize = render_preview,
    };
    static const AppModeVTable k_file_manager = {
        .key_press = input_dispatch_handle_key_press_file_manager,
        .mouse_press = input_dispatch_handle_mouse_press_file_manager,
        .mouse_double_click = input_dispatch_handle_mouse_double_click_file_manager,
        .mouse_scroll = input_dispatch_handle_mouse_scroll_file_manager,
        .render = render_file_manager,
        .resize = render_file_manager,
    };
    static const AppModeVTable k_book = {
        .key_press = input_dispatch_handle_key_press_book,
        .mouse_press = input_dispatch_handle_mouse_press_book,
        .mouse_double_click = input_dispatch_handle_mouse_double_click_book,
        .mouse_scroll = input_dispatch_handle_mouse_scroll_book,
        .render = render_book,
        .resize = render_book,
    };
    static const AppModeVTable k_book_preview = {
        .key_press = input_dispatch_handle_key_press_book_preview,
        .mouse_press = input_dispatch_handle_mouse_press_preview,
        .mouse_double_click = input_dispatch_handle_mouse_double_click_book_preview,
        .mouse_scroll = input_dispatch_handle_mouse_scroll_book_preview,
        .render = render_book_preview,
        .resize = render_book_preview,
    };

    if (!app) {
        return &k_single;
    }
    if (app_is_book_preview_mode(app)) {
        return &k_book_preview;
    }
    if (app_is_book_mode(app)) {
        return &k_book;
    }
    if (app_is_preview_mode(app)) {
        return &k_preview;
    }
    if (app_is_file_manager_mode(app)) {
        return &k_file_manager;
    }
    return &k_single;
}

ErrorCode input_dispatch_core_render_mode(PixelTermApp *app) {
    if (!app)
        return ERROR_MEMORY_ALLOC;
    const AppModeVTable *handlers = get_mode_vtable(app);
    return handlers->render ? handlers->render(app) : ERROR_NONE;
}

ErrorCode input_dispatch_core_resize_mode(PixelTermApp *app) {
    if (!app)
        return ERROR_MEMORY_ALLOC;
    const AppModeVTable *handlers = get_mode_vtable(app);
    return handlers->resize ? handlers->resize(app) : ERROR_NONE;
}

typedef enum {
    OVERLAY_NONE,
    OVERLAY_DELETE,
    OVERLAY_JUMP,
    OVERLAY_CONTENTS,
    OVERLAY_HELP
} InputOverlay;

// Help over contents is the only nested pair. Jump consumes all keys; delete
// cancels before forwarding shortcuts. Derive both layers from their owners.
typedef struct {
    InputOverlay top;
    InputOverlay below;
} OverlayStack;

static OverlayStack input_overlays(const PixelTermApp *app) {
    OverlayStack stack = {0};
    if (!app)
        return stack;
    if (app_is_book_mode(app) || app_is_book_preview_mode(app)) {
        if (app->book.jump_active)
            stack.top = OVERLAY_JUMP;
        else if (app->book.toc_visible)
            stack.top = OVERLAY_CONTENTS;
    } else if (app->delete_pending) {
        stack.top = OVERLAY_DELETE;
    }
    if (app->help_visible) {
        stack.below = stack.top;
        stack.top = OVERLAY_HELP;
    }
    return stack;
}

static ErrorCode handle_key_press(PixelTermApp *app, InputHandler *input_handler,
                                  const InputEvent *event, InputOverlay focus) {
    gboolean handled;
    if (focus == OVERLAY_DELETE || focus == OVERLAY_NONE) {
        ErrorCode result = input_dispatch_handle_delete_request(app, event, &handled);
        if (handled || result != ERROR_NONE)
            return result;
    }
    if (focus == OVERLAY_JUMP) {
        return input_dispatch_key_modes_handle_book_jump_input(app, event);
    }
    gboolean close_contents = focus == OVERLAY_CONTENTS && event->key_code == KEY_ESCAPE;
    if (!close_contents) {
        ErrorCode result = handle_key_press_common(app, input_handler, event, &handled);
        if (handled || result != ERROR_NONE)
            return result;
    }
    const AppModeVTable *handlers = get_mode_vtable(app);
    if (handlers && handlers->key_press) {
        return handlers->key_press(app, input_handler, event);
    }
    return ERROR_NONE;
}

ErrorCode input_dispatch_core_handle_event(PixelTermApp *app, InputHandler *input_handler,
                                           const InputEvent *event) {
    if (!event) {
        return ERROR_NONE;
    }

    if (app) {
        if (event->type == INPUT_MOUSE_PRESS ||
            event->type == INPUT_MOUSE_DOUBLE_CLICK ||
            event->type == INPUT_MOUSE_SCROLL) {
            if (input_dispatch_cancel_delete_request(app) == ERROR_OUTPUT_IO)
                return ERROR_OUTPUT_IO;
            app->input.last_mouse_x = event->mouse_x;
            app->input.last_mouse_y = event->mouse_y;
        }
    }

    OverlayStack overlays = input_overlays(app);
    if (overlays.top == OVERLAY_HELP &&
        (event->type == INPUT_KEY_PRESS || event->type == INPUT_MOUSE_PRESS ||
         event->type == INPUT_MOUSE_DOUBLE_CLICK || event->type == INPUT_MOUSE_SCROLL)) {
        if (event->type == INPUT_MOUSE_PRESS ||
            event->type == INPUT_MOUSE_DOUBLE_CLICK ||
            event->type == INPUT_MOUSE_SCROLL) {
            input_handler_reset_mouse_timing(input_handler);
        }
        ErrorCode result = app_display_help(app);
        if (result == ERROR_NONE && overlays.below == OVERLAY_CONTENTS)
            return app_render_book_toc(app);
        return result;
    }

    switch (event->type) {
        case INPUT_MOUSE_PRESS:
            return handle_mouse_press(app, event);
        case INPUT_MOUSE_DOUBLE_CLICK:
            return handle_mouse_double_click(app, event);
        case INPUT_MOUSE_SCROLL:
            return handle_mouse_scroll(app, event);
        case INPUT_KEY_PRESS:
            return handle_key_press(app, input_handler, event, overlays.top);
        default:
            break;
    }
    return ERROR_NONE;
}

ErrorCode input_dispatch_core_process_pending(PixelTermApp *app) {
    if (app && app->delete_pending && app->delete_deadline_us &&
        g_get_monotonic_time() >= app->delete_deadline_us &&
        input_dispatch_cancel_delete_request(app) == ERROR_OUTPUT_IO)
        return ERROR_OUTPUT_IO;
    return input_dispatch_process_pending_clicks(app);
}

void input_dispatch_core_process_animations(PixelTermApp *app) {
    process_animation_events(app);
}

ErrorCode input_dispatch_core_pause_video_for_resize(PixelTermApp *app) {
    if (input_dispatch_cancel_delete_request(app) == ERROR_OUTPUT_IO)
        return ERROR_OUTPUT_IO;
    return app_pause_video_for_resize(app);
}
