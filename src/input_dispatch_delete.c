#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif

#include "input_dispatch_delete_internal.h"
#include "input_dispatch_helpers.h"
#include "app_preview_render_internal.h"

#include <errno.h>
#include <string.h>
#include <fcntl.h>
#include <glib/gstdio.h>

#include "input_dispatch_media_internal.h"
#include "text_utils.h"
#include "terminal_output.h"

static void enter_file_manager_or_refresh(PixelTermApp *app) {
    ErrorCode result = input_dispatch_record_output_error(app, app_enter_file_manager(app));
    if (result == ERROR_OUTPUT_IO) return;
    input_dispatch_record_output_error(app, result == ERROR_NONE ? app_render_file_manager(app)
                                                   : app_refresh_display(app));
}

static gint delete_prompt_display_width(const char *text) {
    return utf8_display_width(text);
}

static gint delete_prompt_row(const PixelTermApp *app) {
    if (!app) {
        return 1;
    }

    gint term_height = app->term_height > 0 ? app->term_height : 24;
    gint row = term_height - 1;

    if (app_is_single_mode(app)) {
        gint video_top_row = 0;
        gint video_height = 0;
        if (input_dispatch_current_is_video(app) &&
            video_player_get_last_frame_bounds(app->video_player,
                                               &video_top_row,
                                               &video_height)) {
            row = video_top_row + video_height;
        } else if (app->last_render_height > 0 && app->last_render_top_row > 0) {
            row = app->last_render_top_row + app->last_render_height;
        }
    }

    if (row < 1) {
        row = 1;
    } else if (row > term_height - 1) {
        row = term_height - 1;
    }

    return row;
}

static void delete_current_image_and_refresh(PixelTermApp *app);

static void app_show_delete_message(PixelTermApp *app, const gchar *message) {
    if (!app || app->last_error == ERROR_OUTPUT_IO) {
        return;
    }

    gchar *safe_message = sanitize_for_terminal(message);
    gint row = MAX(1, app->term_height > 0 ? app->term_height - 1 : 23);
    gchar *output = g_strdup_printf("\033[%d;1H\033[2K%s", row, safe_message);
    if (!terminal_output_write(output, strlen(output))) {
        app->last_error = ERROR_OUTPUT_IO;
    }
    g_free(output);
    g_free(safe_message);
}

static void app_show_delete_error(PixelTermApp *app, gint fs_error, guint recovery_count) {
    if (!app || fs_error == 0) return;
    const gchar *recovery_path = app->delete_recovery_paths &&
        app->delete_recovery_paths->len > recovery_count
        ? g_ptr_array_index(app->delete_recovery_paths, recovery_count) : NULL;
    gchar *message = recovery_path
        ? g_strdup_printf("Delete failed: %s; retained in %s", g_strerror(fs_error),
                          recovery_path)
        : g_strdup_printf("Delete failed: %s", g_strerror(fs_error));
    app_show_delete_message(app, message);
    g_free(message);
}

static void clear_delete_target(PixelTermApp *app) {
    g_clear_pointer(&app->delete_pending_filepath, g_free);
    if (app->delete_pending_identity_valid) close(app->delete_pending_fd);
    app->delete_pending_identity_valid = FALSE;
}

static gboolean capture_delete_target(PixelTermApp *app, gint *out_errno) {
    if (out_errno) *out_errno = 0;
    const gchar *filepath = app_is_preview_mode(app)
        ? app_preview_get_selected_filepath(app) : app_get_current_filepath(app);
    struct stat st;

    clear_delete_target(app);
    if (!filepath) {
        if (out_errno) *out_errno = ENOENT;
        return FALSE;
    }

    app->delete_pending_filepath = g_strdup(filepath);
    gchar *parent = g_path_get_dirname(filepath);
    struct stat parent_st;
#if defined(O_PATH)
    int fd = open(filepath, O_PATH | O_NOFOLLOW | O_CLOEXEC);
#elif defined(O_EVTONLY)
    int fd = open(filepath, O_EVTONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
#else
    int fd = open(filepath, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
#endif
    gint error = 0;
    if (fd < 0) {
        error = errno;
    } else if (fstat(fd, &st) != 0) {
        error = errno;
    } else if (!S_ISREG(st.st_mode)) {
        error = EINVAL;
    } else if (g_stat(parent, &parent_st) != 0) {
        error = errno;
    }
    if (error) {
        if (fd >= 0) close(fd);
        clear_delete_target(app);
        g_free(parent);
        if (out_errno) *out_errno = error;
        return FALSE;
    }

    app->delete_pending_fd = fd;
    app->delete_pending_parent_device = parent_st.st_dev;
    app->delete_pending_parent_inode = parent_st.st_ino;
    app->delete_pending_identity_valid = TRUE;
    g_free(parent);
    return TRUE;
}

static ErrorCode app_show_delete_prompt(PixelTermApp *app) {
    if (!app) {
        return ERROR_NONE;
    }

    const char *message = "Press y to delete; Esc to cancel";
    gint term_width = app->term_width > 0 ? app->term_width : 80;
    gint row = delete_prompt_row(app);

    gint message_len = delete_prompt_display_width(message);
    gint col = term_width > message_len ? (term_width - message_len) / 2 + 1 : 1;

    char *prompt = g_strdup_printf("\033[%d;1H\033[2K\033[%d;%dH\033[31m%s\033[0m",
                                   row, row, col, message);
    gboolean submitted = terminal_output_write(prompt, strlen(prompt));
    g_free(prompt);
    return input_dispatch_record_output_error(app, submitted ? ERROR_NONE : ERROR_OUTPUT_IO);
}

static ErrorCode app_clear_delete_prompt(PixelTermApp *app) {
    if (!app) {
        return ERROR_NONE;
    }

    gint row = delete_prompt_row(app);
    char prompt[32];
    gint length = g_snprintf(prompt, sizeof(prompt), "\033[%d;1H\033[2K", row);
    return input_dispatch_record_output_error(app, terminal_output_write(prompt, length)
                                      ? ERROR_NONE : ERROR_OUTPUT_IO);
}

ErrorCode input_dispatch_cancel_delete_request(PixelTermApp *app) {
    if (!app || !app->delete_pending) return ERROR_NONE;

    app->delete_pending = FALSE;
    clear_delete_target(app);
    return app_clear_delete_prompt(app);
}

static void handle_delete_current_in_preview(PixelTermApp *app) {
    gint fs_error = 0;
    guint recovery_count = app->delete_recovery_paths ? app->delete_recovery_paths->len : 0;
    if (app_has_images(app)) {
        app->current_index = app->preview.selected;
        if (input_dispatch_record_output_error(app, app_delete_current_image(app, &fs_error)) == ERROR_OUTPUT_IO) return;
    }

    if (app_has_images(app)) {
        if (app->current_index < 0) app->current_index = 0;
        if (app->current_index >= app->total_images) app->current_index = app->total_images - 1;
        app->preview.selected = app->current_index;
        app->needs_screen_clear = TRUE;
        if (input_dispatch_record_output_error(app, app_render_preview_grid(app)) == ERROR_OUTPUT_IO) return;
        app_show_delete_error(app, fs_error, recovery_count);
    } else {
        if (input_dispatch_record_output_error(app, app_transition_mode(app, APP_MODE_SINGLE)) != ERROR_NONE) return;
        app->needs_screen_clear = TRUE;
        enter_file_manager_or_refresh(app);
    }
}

gboolean input_dispatch_handle_delete_request(PixelTermApp *app, const InputEvent *event) {
    if (!app || !event || event->type != INPUT_KEY_PRESS) {
        return FALSE;
    }

    if (app_is_file_manager_mode(app) || app_is_book_preview_mode(app) || app_is_book_mode(app)) {
        return input_dispatch_cancel_delete_request(app) == ERROR_OUTPUT_IO;
    }

    if (app->delete_pending) {
        if (event->key_code == (KeyCode)'y') {
            if (app->delete_deadline_us && g_get_monotonic_time() >= app->delete_deadline_us) {
                /* Cancellation latches output errors; consume the expired key either way. */
                input_dispatch_cancel_delete_request(app);
                return TRUE;
            }
            if (app_is_preview_mode(app)) {
                handle_delete_current_in_preview(app);
            } else {
                delete_current_image_and_refresh(app);
            }
            app->delete_pending = FALSE;
            clear_delete_target(app);
            return TRUE;
        }
        ErrorCode cancelled = input_dispatch_cancel_delete_request(app);
        return cancelled == ERROR_OUTPUT_IO || event->key_code == KEY_ESCAPE;
    }

    if (event->key_code == (KeyCode)'r') {
        gint capture_error = 0;
        if (!capture_delete_target(app, &capture_error)) {
            gchar *message = g_strdup_printf("Cannot safely confirm deletion: %s",
                                             g_strerror(capture_error));
            app_show_delete_message(app, message);
            g_free(message);
            return TRUE;
        }
        app->delete_pending = app_show_delete_prompt(app) == ERROR_NONE;
        if (app->delete_pending) {
            app->delete_deadline_us = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
            /* A click queued before the prompt must not change its target later. */
            app->input.single_click.pending = FALSE;
            app->input.preview_click.pending = FALSE;
        } else {
            clear_delete_target(app);
        }
        return TRUE;
    }

    return FALSE;
}

static void delete_current_image_and_refresh(PixelTermApp *app) {
    if (!app) {
        return;
    }

    gint fs_error;
    guint recovery_count = app->delete_recovery_paths ? app->delete_recovery_paths->len : 0;
    ErrorCode err = input_dispatch_record_output_error(app, app_delete_current_image(app, &fs_error));
    if (err == ERROR_OUTPUT_IO) return;
    if (err != ERROR_NONE) {
        if (input_dispatch_record_output_error(app, app_render_by_mode(app)) == ERROR_OUTPUT_IO) return;
        app_show_delete_error(app, fs_error, recovery_count);
        return;
    }

    if (!app_has_images(app)) {
        app->needs_screen_clear = TRUE;
        enter_file_manager_or_refresh(app);
        return;
    }

    input_dispatch_record_output_error(app, app_render_by_mode(app));
}
