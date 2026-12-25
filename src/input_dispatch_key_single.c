#include "app_mode_transaction_internal.h"
#include "app_preview_transaction_internal.h"
#include "input_dispatch_helpers.h"
#include "input_dispatch_key_modes_internal.h"
#include "input_dispatch_media_internal.h"
#include "media_playback.h"
#include "terminal_output.h"
#include "ui_render_utils.h"

static const gint64 k_protocol_toggle_debounce_us = 150000;
static gint64 g_last_protocol_toggle_us = 0;
static const gdouble k_video_scale_step = 0.1;
static const gint64 k_video_seek_step_ms = 5000;
static InputDispatchVideoSeekFunc g_video_seek_func;
static void handle_single_media_navigation(PixelTermApp *app,
                                           InputHandler *input_handler,
                                           ErrorCode (*navigate)(PixelTermApp *app),
                                           const KeyCode *keys,
                                           size_t key_count) {
    if (!app || !navigate) {
        return;
    }

    gint old_index = app_get_current_index(app);
    ErrorCode result = navigate(app);
    input_dispatch_record_output_error(app, result);
    if (result != ERROR_NONE) {
        return;
    }
    if (old_index != app_get_current_index(app)) {
        app->suppress_full_clear = TRUE;
        app->async.render_request = TRUE;
        if (input_dispatch_record_output_error(app, app_refresh_display(app)) != ERROR_NONE) return;
    }
    input_dispatch_skip_queued_navigation(input_handler, keys, key_count);
}

static gboolean handle_video_seek(PixelTermApp *app, gint64 delta_ms, ErrorCode *result);

static void drain_queued_video_seek_repeats(PixelTermApp *app,
                                            InputHandler *input_handler,
                                            KeyCode seek_key,
                                            gint64 delta_ms) {
    if (!app || !input_handler || delta_ms == 0) {
        return;
    }

    InputEvent queued_event = {0};
    while (input_has_pending_input(input_handler)) {
        if (input_get_event(input_handler, &queued_event) != ERROR_NONE) {
            break;
        }
        if (queued_event.type != INPUT_KEY_PRESS || queued_event.key_code != seek_key) {
            input_unget_event(input_handler, &queued_event);
            break;
        }
        ErrorCode result;
        if (!handle_video_seek(app, delta_ms, &result)) {
            input_unget_event(input_handler, &queued_event);
            break;
        }
        /* Seek can commit before output fails; replaying this event would seek twice. */
        if (result == ERROR_OUTPUT_IO) break;
    }
}

void input_dispatch_key_single_set_video_seek_for_test(InputDispatchVideoSeekFunc func) {
    g_video_seek_func = func;
}

gint64 input_dispatch_key_single_get_video_seek_step_ms_for_test(void) {
    return k_video_seek_step_ms;
}

void input_dispatch_key_modes_toggle_video_playback(PixelTermApp *app) {
    if (!app || !app->video_player) {
        return;
    }
    if (!input_dispatch_current_is_video(app)) {
        return;
    }
    MediaPlayback playback = media_playback_for_video(app->video_player);
    if (playback.vtable->is_playing(playback.player)) {
        playback.vtable->pause(playback.player);
    } else if (playback.vtable->has_media(playback.player)) {
        input_dispatch_record_output_error(app, playback.vtable->play(playback.player));
    }
}

void input_dispatch_key_modes_toggle_video_fps(PixelTermApp *app) {
    if (!app || !input_dispatch_current_is_video(app) || !app->video_player) {
        return;
    }
    app->show_fps = !app->show_fps;
    video_player_set_show_stats(app->video_player,
                                app->show_fps && !app->ui_text_hidden);
    if (!app->show_fps && !app->ui_text_hidden) {
        gint stats_row = VIDEO_PLAYER_STATS_ROW;
        if (stats_row >= 1 && stats_row <= app->term_height) {
            gchar *line = video_player_dup_cached_line_at_row(app->video_player,
                                                              stats_row);
            GString *output = g_string_new(NULL);
            g_string_append_printf(output, "\033[%d;1H\033[2K", stats_row);
            if (line) {
                g_string_append(output, line);
            }
            g_free(line);
            if (!terminal_output_write(output->str, output->len)) app->last_error = ERROR_OUTPUT_IO;
            g_string_free(output, TRUE);
        }
    }
}

static void handle_video_scale_change(PixelTermApp *app, gdouble delta) {
    if (!app || !input_dispatch_current_is_video(app)) {
        return;
    }
    gdouble next_scale = app->video_scale + delta;
    if (next_scale < APP_VIDEO_SCALE_MIN) {
        next_scale = APP_VIDEO_SCALE_MIN;
    } else if (next_scale > APP_VIDEO_SCALE_MAX) {
        next_scale = APP_VIDEO_SCALE_MAX;
    }
    if (delta > 0.0) {
        gint base_w = app->term_width > 0 ? app->term_width : 80;
        gint base_h = app->term_height > 0 ? app->term_height : 24;
        if (app->info_visible) {
            base_h -= 10;
        } else {
            base_h -= 6;
        }
        if (base_h < 1) {
            base_h = 1;
        }
        gint scaled_w = (gint)(base_w * next_scale + 0.5);
        gint scaled_h = (gint)(base_h * next_scale + 0.5);
        if (scaled_w > base_w || scaled_h > base_h) {
            next_scale = app->video_scale;
        }
    }
    if (next_scale == app->video_scale) {
        return;
    }
    MediaPlayback video = media_playback_for_video(app->video_player);
    gboolean was_playing = video.player && video.vtable->is_playing(video.player);
    if (video.player) {
        if (input_dispatch_record_output_error(app, video.vtable->stop(video.player)) != ERROR_NONE)
            return;
    }
    app->video_scale = next_scale;
    if (input_dispatch_record_output_error(app, app_render_current_image(app)) != ERROR_NONE) return;
    if (was_playing && app->video_player) {
        input_dispatch_record_output_error(app, video.vtable->play(app->video_player));
    }
}

static void handle_video_protocol_toggle(PixelTermApp *app) {
    if (!app || !input_dispatch_current_is_video(app) || !app->video_player) {
        return;
    }

    VideoPlayer *player = app->video_player;
    MediaPlayback playback = media_playback_for_video(player);
    gboolean was_playing = playback.vtable->is_playing(player);
    gboolean redraw = video_player_protocol_cycle_needs_redraw(player);
    if (was_playing) {
        if (input_dispatch_record_output_error(app, playback.vtable->stop(player)) != ERROR_NONE) {
            return;
        }
    }
    if ((was_playing || redraw) && app->render_profile.protocol == RENDER_PROTOCOL_KITTY &&
        !ui_clear_kitty_images(app)) {
        app->last_error = ERROR_OUTPUT_IO;
        return;
    }
    if ((was_playing || redraw) &&
        input_dispatch_record_output_error(app, video_player_clear_render_area(player)) != ERROR_NONE) return;
    if (input_dispatch_record_output_error(
            app, playback.vtable->cycle_protocol(playback.player, &redraw)) != ERROR_NONE)
        return;

    if (was_playing) {
        input_dispatch_record_output_error(app, playback.vtable->play(player));
    } else if (redraw) {
        input_dispatch_record_output_error(app, playback.vtable->refresh_paused_frame(player));
    }
}

static gboolean handle_video_seek(PixelTermApp *app, gint64 delta_ms, ErrorCode *result) {
    if (!app || !input_dispatch_current_is_video(app) || !app->video_player) {
        return FALSE;
    }
    MediaPlayback playback = media_playback_for_video(app->video_player);
    if (!playback.vtable->can_seek(playback.player))
        return FALSE;
    *result = input_dispatch_record_output_error(
        app, g_video_seek_func ? g_video_seek_func(app->video_player, delta_ms)
                               : playback.vtable->seek(playback.player, delta_ms));
    if (*result == ERROR_NONE) {
        app->video_progress_dirty = TRUE;
    }
    return *result == ERROR_NONE || *result == ERROR_OUTPUT_IO;
}

void input_dispatch_scroll_video_seek(PixelTermApp *app, gint direction) {
    ErrorCode result;
    handle_video_seek(app, direction > 0 ? k_video_seek_step_ms : -k_video_seek_step_ms, &result);
}

void input_dispatch_handle_key_press_single(PixelTermApp *app,
                                            InputHandler *input_handler,
                                            const InputEvent *event) {
    switch ((gint)event->key_code) {
        case (KeyCode)' ':
            input_dispatch_key_modes_toggle_video_playback(app);
            break;
        case (KeyCode)'+':
        case (KeyCode)'=':
            if (input_dispatch_current_is_video(app)) {
                handle_video_scale_change(app, k_video_scale_step);
            }
            break;
        case (KeyCode)'-':
            if (input_dispatch_current_is_video(app)) {
                handle_video_scale_change(app, -k_video_scale_step);
            }
            break;
        case (KeyCode)'p':
        case (KeyCode)'P':
            {
                gint64 now_us = g_get_monotonic_time();
                if (g_last_protocol_toggle_us > 0 &&
                    (now_us - g_last_protocol_toggle_us) < k_protocol_toggle_debounce_us) {
                    break;
                }
                g_last_protocol_toggle_us = now_us;
                handle_video_protocol_toggle(app);
            }
            break;
        case KEY_LEFT: {
            ErrorCode result;
            if (handle_video_seek(app, -k_video_seek_step_ms, &result)) {
                if (result != ERROR_OUTPUT_IO)
                    drain_queued_video_seek_repeats(app, input_handler, KEY_LEFT, -k_video_seek_step_ms);
                break;
            }
            handle_single_media_navigation(app,
                                           input_handler,
                                           app_previous_image,
                                           input_dispatch_nav_keys_lr,
                                           G_N_ELEMENTS(input_dispatch_nav_keys_lr));
            break;
        }
        case (KeyCode)'h': {
            handle_single_media_navigation(app,
                                           input_handler,
                                           app_previous_image,
                                           input_dispatch_nav_keys_lr,
                                           G_N_ELEMENTS(input_dispatch_nav_keys_lr));
            break;
        }
        case KEY_RIGHT: {
            ErrorCode result;
            if (handle_video_seek(app, k_video_seek_step_ms, &result)) {
                if (result != ERROR_OUTPUT_IO)
                    drain_queued_video_seek_repeats(app, input_handler, KEY_RIGHT, k_video_seek_step_ms);
                break;
            }
            handle_single_media_navigation(app,
                                           input_handler,
                                           app_next_image,
                                           input_dispatch_nav_keys_lr,
                                           G_N_ELEMENTS(input_dispatch_nav_keys_lr));
            break;
        }
        case (KeyCode)'l': {
            handle_single_media_navigation(app,
                                           input_handler,
                                           app_next_image,
                                           input_dispatch_nav_keys_lr,
                                           G_N_ELEMENTS(input_dispatch_nav_keys_lr));
            break;
        }
        case (KeyCode)'k':
        case KEY_UP: {
            handle_single_media_navigation(app,
                                           input_handler,
                                           app_previous_image,
                                           input_dispatch_nav_keys_ud,
                                           G_N_ELEMENTS(input_dispatch_nav_keys_ud));
            break;
        }
        case (KeyCode)'j':
        case KEY_DOWN: {
            handle_single_media_navigation(app,
                                           input_handler,
                                           app_next_image,
                                           input_dispatch_nav_keys_ud,
                                           G_N_ELEMENTS(input_dispatch_nav_keys_ud));
            break;
        }
        case KEY_TAB: {
            ReturnMode saved_return_mode = app->return_to_mode;
            app->return_to_mode = RETURN_MODE_SINGLE;
            ErrorCode entered = input_dispatch_record_output_error(app, app_try_enter_file_manager(app));
            if (entered == ERROR_NONE) {
                input_dispatch_record_output_error(app, app_render_file_manager(app));
            } else {
                app->return_to_mode = saved_return_mode;
                app->needs_redraw = TRUE;
                app->needs_screen_clear = TRUE;
                app->suppress_full_clear = FALSE;
                if (entered != ERROR_OUTPUT_IO) input_dispatch_record_output_error(app, app_refresh_display(app));
            }
            break;
        }
        case KEY_ENTER:
        case 13:
            input_dispatch_record_output_error(app, app_enter_preview_and_render(app));
            break;
        default:
            break;
    }
}
