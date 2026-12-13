#include "app.h"
#include "app_media_session.h"
#include "renderer.h"
#include "preloader.h"
#include "media_utils.h"
#include "text_utils.h"
#include "preload_control.h"
#include "grid_render.h"
#include "pixbuf_utils.h"
#include "app_single_render_internal.h"
#include "app_single_render_test_internal.h"
#include "ui_render_utils.h"
#include "terminal_output.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>

static const AppSingleRenderTestHooks *app_single_render_test_hooks = NULL;
enum { VIDEO_TIMELINE_ROWS = 2 };

static void app_print_video_footer(PixelTermApp *app) {
    const HelpSegment segments[] = {
        {"←/→", "Seek"}, {"Space", "Pause/Play"}, {"F", "FPS"}, {"P", "Protocol"},
        {"+/-", "Scale"}, {"Enter", "Preview"}, {"TAB", "Toggle"},
        {"?", "Help"}, {"r", "Delete"}, {"~", "Zen"}, {"ESC", "Exit"}
    };
    printf("\033[%d;1H\033[2K", app->term_height);
    ui_print_centered_help_line(app->term_height, app->term_width, segments, G_N_ELEMENTS(segments));
}

ErrorCode app_update_video_progress(PixelTermApp *app) {
    if (!app || !app_is_single_mode(app) || app->help_visible || app->info_visible ||
        !app->video_player || app->term_width < 2) return ERROR_NONE;
    gint bar_row = app->term_height - ui_single_view_bottom_reserved_lines(app) - VIDEO_TIMELINE_ROWS + 1;
    if (bar_row <= ui_single_view_content_top_row(app)) return ERROR_NONE;
    gboolean visible = app->video_progress_active && !app->ui_text_hidden;
    if (!visible && !app->video_progress_drawn) {
        app->video_progress_dirty = FALSE;
        return ERROR_NONE;
    }

    gint64 position = 0, duration = 0;
    gint cells = 0, filled = 0;
    if (visible) {
        video_player_get_progress(app->video_player, &position, &duration);
        if (duration > 0) {
            position = MIN(position, duration);
            /* The track, including brackets, spans two thirds of the terminal. */
            cells = MAX(0, MIN(app->term_width - app->term_width / 3 - 2, app->term_width - 3));
            filled = (gint)((gdouble)position / duration * cells);
        }
        if (app->video_progress_drawn && !app->video_progress_dirty &&
            app->video_progress_seconds == position / 1000 &&
            app->video_progress_filled_cells == filled) return ERROR_NONE;
    }
    gint time_row = bar_row + 1;
    printf("\033[%d;1H\033[2K\033[%d;1H\033[2K", bar_row, time_row);
    if (visible) {
        gint64 current_s = position / 1000, total_s = duration / 1000;
        GString *line = g_string_new(NULL);
        g_string_append_printf(line, "%02" G_GINT64_FORMAT ":%02" G_GINT64_FORMAT,
                               current_s / 60, current_s % 60);
        if (duration > 0) {
            g_string_append_printf(line, " / %02" G_GINT64_FORMAT ":%02" G_GINT64_FORMAT,
                                   total_s / 60, total_s % 60);
            if (cells > 0) {
                gint column = (app->term_width - cells - 2) / 2 + 1;
                printf("\033[%d;%dH[\033[1;36m", bar_row, column);
                for (gint i = 0; i < filled; i++) putchar('=');
                fputs("\033[90m", stdout);
                for (gint i = filled; i < cells; i++) putchar('-');
                fputs("\033[0m]", stdout);
            }
        }
        g_string_truncate(line, MIN(line->len, (gsize)app->term_width - 1));
        gint time_column = (app->term_width - (gint)line->len) / 2 + 1;
        printf("\033[%d;%dH\033[1;36m%s\033[0m", time_row, time_column, line->str);
        g_string_free(line, TRUE);
    }
    app->video_progress_drawn = visible;
    app->video_progress_dirty = FALSE;
    app->video_progress_seconds = position / 1000;
    app->video_progress_filled_cells = filled;
    return terminal_output_flush() ? ERROR_NONE : ERROR_OUTPUT_IO;
}

static gboolean app_help_overlay_can_render(gint term_width, gint term_height) {
    return term_width >= 32 && term_height >= 8;
}

#define APP_SINGLE_RENDER_CALL(field, fallback, ...) \
    ((app_single_render_test_hooks && app_single_render_test_hooks->field) ? \
        app_single_render_test_hooks->field(__VA_ARGS__) : fallback(__VA_ARGS__))

void app_single_render_set_test_hooks(const AppSingleRenderTestHooks *hooks) {
    app_single_render_test_hooks = hooks;
}

void app_single_render_reset_test_hooks(void) {
    app_single_render_test_hooks = NULL;
}

static void app_queue_async_render(PixelTermApp *app, const gchar *filepath,
                                   gint target_width, gint target_height) {
    if (!app || !filepath) {
        return;
    }
    app->async.image_pending = TRUE;
    app->async.image_index = app->current_index;
    g_free(app->async.image_path);
    app->async.image_path = g_strdup(filepath);
    if (app->preloader && app->preload_enabled) {
        preloader_add_task(app->preloader, filepath, 0, target_width, target_height);
    }
}

static ErrorCode app_render_single_placeholder(PixelTermApp *app, const gchar *filepath) {
    if (!app || !filepath || app->ui_text_hidden) {
        return ERROR_NONE;
    }
    get_terminal_size(&app->term_width, &app->term_height);

    if (!ui_begin_sync_update()) return ERROR_OUTPUT_IO;
    printf("\033[H\033[0m");

    ui_render_centered_row(1, app->term_width, "Image View", NULL);
    ui_render_centered_row(2, app->term_width, "", NULL);

    gint current = app_get_current_index(app) + 1;
    gint total = app_get_total_images(app);
    if (current < 1) current = 1;
    if (total < 1) total = 1;
    char idx_text[32];
    g_snprintf(idx_text, sizeof(idx_text), "%d/%d", current, total);
    ui_render_centered_row(3, app->term_width, idx_text, NULL);

    gchar *basename = g_path_get_basename(filepath);
    gchar *safe_basename = sanitize_for_terminal(basename);
    gint max_width = ui_filename_max_width(app);
    if (max_width <= 0) {
        max_width = app->term_width;
    }
    gchar *display_name = truncate_utf8_middle_keep_suffix(safe_basename, max_width);
    gint filename_row = (app->term_height >= 3) ? (app->term_height - 2) : 1;
    ui_render_centered_row(filename_row, app->term_width, display_name, "\033[34m");
    g_free(display_name);
    g_free(safe_basename);
    g_free(basename);

    if (app->term_height > 0) {
        const HelpSegment segments[] = {
            {"←/→", "Prev/Next"},
            {"Enter", "Preview"},
            {"TAB", "Toggle"},
            {"i", "Info"},
            {"?", "Help"},
            {"r", "Delete"},
            {"~", "Zen"},
            {"ESC", "Exit"}
        };
        printf("\033[%d;1H\033[2K", app->term_height);
        ui_print_centered_help_line(app->term_height, app->term_width, segments, G_N_ELEMENTS(segments));
    }

    ui_end_sync_update();
    return terminal_output_flush() ? ERROR_NONE : ERROR_OUTPUT_IO;
}

static ErrorCode app_render_info_overlay(PixelTermApp *app,
                                     const gchar *filepath,
                                     gint image_area_top_row,
                                     gint image_area_height) {
    if (!app || !filepath || !app->info_visible) {
        return ERROR_NONE;
    }
    (void)image_area_top_row;
    (void)image_area_height;

    if (app->term_width < 28 || app->term_height < 10) {
        return ERROR_NONE;
    }

    gint width = 0;
    gint height = 0;
    gboolean have_dimensions = renderer_get_media_dimensions(filepath, &width, &height) == ERROR_NONE;
    gdouble aspect_ratio = (have_dimensions && height > 0) ? (gdouble)width / height : 0.0;

    gchar *basename = g_path_get_basename(filepath);
    gchar *dirname = g_path_get_dirname(filepath);
    gchar *safe_basename = sanitize_for_terminal(basename);
    gchar *safe_dirname = sanitize_for_terminal(dirname);
    gint64 file_size = get_file_size(filepath);
    const char *ext = get_file_extension(filepath);
    gdouble file_size_mb = app_single_render_file_size_mb_for_display(file_size);
    gint index = app_get_current_index(app) + 1;
    gint total = app_get_total_images(app);

    gchar *line_name = g_strdup_printf("Name: %s", safe_basename);
    gchar *line_path = g_strdup_printf("Path: %s", safe_dirname);
    gchar *line_index = g_strdup_printf("Index: %d/%d", index, total);
    gchar *line_size = g_strdup_printf("Size: %.1f MB", file_size_mb);
    gchar *line_dimensions = have_dimensions
                                 ? g_strdup_printf("Dimensions: %d x %d px", width, height)
                                 : g_strdup("Dimensions: unknown");
    gchar *line_format = g_strdup_printf("Format: %s", ext ? ext + 1 : "unknown");
    gchar *line_aspect = have_dimensions
                             ? g_strdup_printf("Aspect: %.2f", aspect_ratio)
                             : g_strdup("Aspect: unknown");
    const char *lines[] = {
        line_name,
        line_path,
        line_index,
        line_size,
        line_dimensions,
        line_format,
        line_aspect,
    };
    UIPanel panel = {
        .title = "File Info",
        .lines = lines,
        .line_count = G_N_ELEMENTS(lines),
        .min_inner_width = 50,
        .max_inner_width = 74
    };
    ErrorCode output_error = ui_render_panel(app->term_width, app->term_height, &panel);

    g_free(line_aspect);
    g_free(line_format);
    g_free(line_dimensions);
    g_free(line_size);
    g_free(line_index);
    g_free(line_path);
    g_free(line_name);
    g_free(safe_dirname);
    g_free(safe_basename);
    g_free(dirname);
    g_free(basename);
    return output_error;
}

static const char *app_mode_display_name(const PixelTermApp *app) {
    if (!app) {
        return "Help";
    }
    if (app_is_file_manager_mode(app)) {
        return "File Manager Help";
    }
    if (app_is_preview_mode(app)) {
        return "Preview Grid Help";
    }
    if (app_is_book_mode(app)) {
        return "Book Reader Help";
    }
    if (app_is_book_preview_mode(app)) {
        return "Book Preview Help";
    }
    return "Image View Help";
}

static const UIPanelRow *app_help_rows_for_mode(const PixelTermApp *app, gsize *out_count) {
    static const UIPanelRow single_rows[] = {
        {"h/k, Left/Up", "Previous media"},
        {"l/j, Right/Down", "Next media"},
        {"Enter", "Preview grid"},
        {"Tab", "File manager"},
        {"i", "File info"},
        {"r", "Delete"},
        {"~", "Zen mode"},
        {"?", "Close help"}
    };
    static const UIPanelRow preview_rows[] = {
        {"h/j/k/l", "Move selection"},
        {"Arrows", "Move selection"},
        {"PgUp/PgDn", "Page grid"},
        {"Enter", "Open selected media"},
        {"Tab", "File manager"},
        {"+/-", "Zoom grid"},
        {"r", "Delete"},
        {"?", "Close help"}
    };
    static const UIPanelRow file_manager_rows[] = {
        {"Left", "Parent directory"},
        {"Right", "Open selection"},
        {"Enter", "Open selection"},
        {"Up", "Move up"},
        {"Down", "Move down"},
        {"Tab", "Preview current folder"},
        {"Backspace", "Toggle hidden files"},
        {"A-Z / a-z", "Jump to matching entry"},
        {"?", "Close help"}
    };
    static const UIPanelRow book_rows[] = {
        {"h / Left", "Previous page"},
        {"l / Right", "Next page"},
        {"k / Up", "Previous page/spread"},
        {"j / Down", "Next page/spread"},
        {"P", "Jump to page"},
        {"T", "Table of contents"},
        {"Enter", "Page preview"},
        {"?", "Close help"}
    };
    static const UIPanelRow book_preview_rows[] = {
        {"h/j/k/l", "Move selection"},
        {"Arrows", "Move selection"},
        {"PgUp/PgDn", "Page grid"},
        {"P", "Jump to page"},
        {"T", "Table of contents"},
        {"Enter / Tab", "Open page"},
        {"+/-", "Zoom grid"},
        {"?", "Close help"}
    };

    const UIPanelRow *rows = single_rows;
    gsize count = G_N_ELEMENTS(single_rows);
    if (app_is_file_manager_mode(app)) {
        rows = file_manager_rows;
        count = G_N_ELEMENTS(file_manager_rows);
    } else if (app_is_preview_mode(app)) {
        rows = preview_rows;
        count = G_N_ELEMENTS(preview_rows);
    } else if (app_is_book_mode(app)) {
        rows = book_rows;
        count = G_N_ELEMENTS(book_rows);
    } else if (app_is_book_preview_mode(app)) {
        rows = book_preview_rows;
        count = G_N_ELEMENTS(book_preview_rows);
    }
    if (out_count) {
        *out_count = count;
    }
    return rows;
}

ErrorCode app_render_help_overlay(PixelTermApp *app) {
    if (!app || !app->help_visible) {
        return ERROR_NONE;
    }
    if (!app_help_overlay_can_render(app->term_width, app->term_height)) {
        app->help_visible = FALSE;
        return ERROR_NONE;
    }

    gsize line_count = 0;
    const UIPanelRow *rows = app_help_rows_for_mode(app, &line_count);
    const char *title = app_mode_display_name(app);
    UIPanel panel = {
        .title = title,
        .rows = rows,
        .row_count = line_count,
        .min_inner_width = 28,
        .max_inner_width = 68
    };
    return ui_render_panel(app->term_width, app->term_height, &panel);
}

static void app_apply_info_overlay_render_mode(const PixelTermApp *app,
                                               gboolean *force_text,
                                               gboolean *force_sixel,
                                               gboolean *force_kitty,
                                               gboolean *force_iterm2) {
    if (!app || (!app->info_visible && !app->help_visible)) {
        return;
    }
    if (force_text) {
        *force_text = TRUE;
    }
    if (force_sixel) {
        *force_sixel = FALSE;
    }
    if (force_kitty) {
        *force_kitty = FALSE;
    }
    if (force_iterm2) {
        *force_iterm2 = FALSE;
    }
}


static ErrorCode app_render_current_image_frame(PixelTermApp *app) {
    if (!app || !app_has_images(app)) {
        return ERROR_INVALID_IMAGE;
    }
    if (!terminal_output_flush()) return ERROR_OUTPUT_IO;

    const gchar *filepath = app_get_current_filepath(app);
    if (!filepath) {
        return ERROR_FILE_NOT_FOUND;
    }
    if (app->help_visible && !app_help_overlay_can_render(app->term_width, app->term_height)) {
        app->help_visible = FALSE;
    }

    // Check if it's an animated image/video file and handle animation
    MediaKind media_kind = APP_SINGLE_RENDER_CALL(media_classify, media_classify, filepath);
    gboolean is_animated_image = media_is_animated_image(media_kind);
    gboolean is_video = media_is_video(media_kind);
    gboolean gif_is_animated = FALSE;

    if (is_video && app->video_player) {
        if (!video_player_is_loaded_file(app->video_player, filepath)) {
            app->video_progress_active = FALSE;
            app->video_progress_drawn = app->video_progress_dirty = FALSE;
            ErrorCode load_result = APP_SINGLE_RENDER_CALL(video_player_load,
                                                           video_player_load,
                                                           app->video_player,
                                                           filepath);
            if (load_result != ERROR_NONE) {
                return load_result;
            }
        }
    }

    if (is_animated_image && app->gif_player && !is_video) {
        // First, check if we need to load the animated image
        if (!gif_player_is_loaded_file(app->gif_player, filepath)) {
            ErrorCode load_result = APP_SINGLE_RENDER_CALL(gif_player_load,
                                                           gif_player_load,
                                                           app->gif_player,
                                                           filepath);
            if (load_result != ERROR_NONE) {
                if (load_result == ERROR_OUTPUT_IO) return load_result;
                // If animation loading fails, just treat it as a regular image
                is_animated_image = FALSE;
            }
        }
    }
    if (is_animated_image && app->gif_player && !is_video) {
        gif_is_animated = APP_SINGLE_RENDER_CALL(gif_player_is_animated,
                                                 gif_player_is_animated,
                                                 app->gif_player);
    }

    MediaKind active_kind = MEDIA_KIND_IMAGE;
    if (is_video) {
        active_kind = MEDIA_KIND_VIDEO;
    } else if (is_animated_image) {
        active_kind = MEDIA_KIND_ANIMATED_IMAGE;
    }
    gboolean overlay_visible = app->info_visible || app->help_visible;
    if (overlay_visible && active_kind == MEDIA_KIND_ANIMATED_IMAGE) {
        active_kind = MEDIA_KIND_IMAGE;
    }
    if (overlay_visible && active_kind == MEDIA_KIND_VIDEO) {
        active_kind = MEDIA_KIND_IMAGE;
    }
    gboolean leaving_timeline = !is_video && app->video_progress_drawn;
    ErrorCode stopped = app_media_stop_inactive_players(app, active_kind);
    if (stopped != ERROR_NONE) return stopped;

    gint target_width = 0, target_height = 0;
    app_get_image_target_dimensions(app, &target_width, &target_height);
    if (is_video && target_height > VIDEO_TIMELINE_ROWS) target_height -= VIDEO_TIMELINE_ROWS;
    gint image_area_height = target_height;
    if (is_video) {
        gdouble scale = app->video_scale;
        if (scale < 0.3) {
            scale = 0.3;
        } else if (scale > 1.5) {
            scale = 1.5;
        }
        target_width = (gint)(target_width * scale + 0.5);
        target_height = (gint)(target_height * scale + 0.5);
        if (target_width < 1) {
            target_width = 1;
        }
        target_height = CLAMP(target_height, 1, image_area_height);
    }

    gint cell_w = 0, cell_h = 0;
    APP_SINGLE_RENDER_CALL(get_terminal_cell_geometry,
                           get_terminal_cell_geometry,
                           &cell_w,
                           &cell_h);
    if (cell_w <= 0) cell_w = 10;
    if (cell_h <= 0) cell_h = 20;
    app->image_viewport_px_w = MAX(1, target_width * cell_w);
    app->image_viewport_px_h = MAX(1, target_height * cell_h);

    gdouble image_zoom = app->image_zoom;
    if (image_zoom < 1.0) {
        image_zoom = 1.0;
    }
    app->image_zoom = image_zoom;
    if (image_zoom <= 1.0) {
        app->image_pan_x = 0.0;
        app->image_pan_y = 0.0;
    }

    gboolean async_request = app->async.render_request;
    app->async.render_request = FALSE;
    gboolean use_zoom = (!is_video && !gif_is_animated && image_zoom > 1.0 + 0.001);
    if (!app->async.render_force_sync &&
        async_request && !leaving_timeline &&
        app->preloader &&
        app->preload_enabled &&
        !is_video &&
        !gif_is_animated &&
        !use_zoom) {
        gint cached_width = 0, cached_height = 0;
        if (!preloader_get_cached_image_dimensions(app->preloader, filepath, target_width, target_height,
                                                   &cached_width, &cached_height)) {
            app_queue_async_render(app, filepath, target_width, target_height);
            return app_render_single_placeholder(app, filepath);
        }
    }
    if (app->async.render_force_sync) {
        app->async.render_force_sync = FALSE;
    }
    if (app->async.image_pending &&
        app->async.image_index == app->current_index &&
        g_strcmp0(app->async.image_path, filepath) == 0) {
        app_clear_async_render_state(app);
    }

    // Title + index area (single image view)
    gint image_area_top_row = ui_single_view_content_top_row(app); // Keep layout stable even in Zen (UI hidden)
    gint image_render_top_row = image_area_top_row;
    if (is_video && target_height > 0 && image_area_height > target_height) {
        gint vpad = (image_area_height - target_height) / 2;
        if (vpad > 0) {
            image_render_top_row += vpad;
        }
    }

    if (app->gif_player) {
        if (gif_is_animated && !overlay_visible && gif_player_is_playing(app->gif_player)) {
            ErrorCode cleanup_error = gif_player_prepare_for_redraw(app->gif_player);
            if (cleanup_error != ERROR_NONE) return cleanup_error;
        }
        ErrorCode layout_error = gif_player_set_render_area(app->gif_player,
            app->term_width, app->term_height, image_area_top_row, target_height,
            target_width, target_height);
        if (layout_error != ERROR_NONE) return layout_error;
    }
    if (!APP_SINGLE_RENDER_CALL(ui_begin_sync_update, ui_begin_sync_update)) return ERROR_OUTPUT_IO;
    if (!APP_SINGLE_RENDER_CALL(ui_clear_kitty_images, ui_clear_kitty_images, app)) {
        /* The owner retains sync-end until recovery; do not retry output here. */
        APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
        return ERROR_OUTPUT_IO;
    }
    // Clear screen and reset terminal state
    gboolean allow_partial_clear = app && !leaving_timeline && app->suppress_full_clear && !app->needs_screen_clear &&
                                   !app->info_visible && !app->help_visible;
    if (allow_partial_clear) {
        app->suppress_full_clear = FALSE;
        printf("\033[H\033[0m");
        if (app->ui_text_hidden) {
            APP_SINGLE_RENDER_CALL(ui_clear_single_view_lines, ui_clear_single_view_lines, app);
        }
        APP_SINGLE_RENDER_CALL(ui_clear_area, ui_clear_area, app, image_area_top_row, image_area_height);
        if (is_video && app->term_height - ui_single_view_bottom_reserved_lines(app) >
            image_area_top_row + VIDEO_TIMELINE_ROWS - 1) {
            gint row = app->term_height - ui_single_view_bottom_reserved_lines(app);
            APP_SINGLE_RENDER_CALL(ui_clear_area, ui_clear_area, app, row - VIDEO_TIMELINE_ROWS + 1, VIDEO_TIMELINE_ROWS);
        }
    } else {
        if (app) {
            app->suppress_full_clear = FALSE;
        }
        APP_SINGLE_RENDER_CALL(ui_clear_screen_for_refresh, ui_clear_screen_for_refresh, app);
        app->needs_screen_clear = FALSE;
    }
    if (app->video_player) {
        video_player_set_render_area(app->video_player,
                                     app->term_width,
                                     app->term_height,
                                     image_render_top_row,
                                     target_height,
                                     target_width,
                                     target_height);
        video_player_set_show_stats(app->video_player,
                                    app->show_fps && !app->ui_text_hidden);
    }
    if (!app->ui_text_hidden && app->term_height > 0) {
        const char *title = is_video ? "Video View" : "Image View";
        ui_render_centered_row(1, app->term_width, title, NULL);
        ui_render_centered_row(2, app->term_width, "", NULL);

        gint current = app_get_current_index(app) + 1;
        gint total = app_get_total_images(app);
        if (current < 1) current = 1;
        if (total < 1) total = 1;
        char idx_text[32];
        g_snprintf(idx_text, sizeof(idx_text), "%d/%d", current, total);
        ui_render_centered_row(3, app->term_width, idx_text, NULL);
    }

    if (is_video) {
        gint effective_width = target_width > 0 ? target_width : app->term_width;
        if (effective_width > app->term_width) {
            effective_width = app->term_width;
        }
        if (effective_width < 0) {
            effective_width = 0;
        }
        gint left_pad = (app->term_width > effective_width) ? (app->term_width - effective_width) / 2 : 0;
        if (left_pad < 0) left_pad = 0;

        if (filepath && !app->ui_text_hidden) {
            gchar *basename = g_path_get_basename(filepath);
            gchar *safe_basename = sanitize_for_terminal(basename);
            if (safe_basename) {
                gint max_width = ui_filename_max_width(app);
                if (max_width <= 0) {
                    max_width = app->term_width;
                }
                gchar *display_name = truncate_utf8_middle_keep_suffix(safe_basename, max_width);
                gint filename_len = utf8_display_width(display_name);
                gint image_center_col = effective_width / 2;
                gint filename_start_col = left_pad + image_center_col - filename_len / 2;
                if (filename_start_col < 0) filename_start_col = 0;
                if (filename_start_col + filename_len > app->term_width) {
                    filename_start_col = app->term_width - filename_len;
                }
                if (filename_start_col < 0) filename_start_col = 0;
                gint filename_row = (app->term_height >= 3) ? (app->term_height - 2) : 1;
                printf("\033[%d;1H\033[2K", filename_row);
                printf("\033[%d;%dH", filename_row, filename_start_col + 1);
                printf("\033[34m%s\033[0m", display_name);
                g_free(display_name);
                g_free(safe_basename);
                g_free(basename);
            }
        }

        if (app->term_height > 0 && !app->ui_text_hidden) app_print_video_footer(app);
        app->video_progress_active = !overlay_visible && app->video_player != NULL;
        app->video_progress_drawn = FALSE;
        app->video_progress_dirty = FALSE;

        if (overlay_visible) {
            ErrorCode overlay_error = app_render_info_overlay(app, filepath, image_area_top_row, target_height);
            if (overlay_error == ERROR_NONE) overlay_error = app_render_help_overlay(app);
            if (overlay_error != ERROR_NONE) {
                APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
                return overlay_error;
            }
        } else if (app->video_player) {
            ErrorCode play_result = app->preserve_media_pause_on_redraw ?
                APP_SINGLE_RENDER_CALL(video_player_refresh_paused_frame, video_player_refresh_paused_frame, app->video_player) :
                APP_SINGLE_RENDER_CALL(video_player_play, video_player_play, app->video_player);
            app->needs_redraw = play_result != ERROR_NONE;
            if (play_result != ERROR_NONE) {
                APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
                if (play_result != ERROR_OUTPUT_IO) {
                    fprintf(stderr, "Video playback failed: %s\n", error_code_to_string(play_result));
                }
                return play_result;
            }
        } else {
            APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
            return ERROR_INVALID_IMAGE;
        }

        APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
        return terminal_output_flush() ? ERROR_NONE : ERROR_OUTPUT_IO;
    }

    // Check if image is already cached
    GString *rendered = NULL;
    gint image_width = 0;
    gint image_height = 0;

    if (gif_is_animated && app->gif_player && !overlay_visible) {
        ErrorCode play_result = app->preserve_media_pause_on_redraw ?
            APP_SINGLE_RENDER_CALL(gif_player_refresh_paused_frame, gif_player_refresh_paused_frame, app->gif_player) :
            APP_SINGLE_RENDER_CALL(gif_player_play, gif_player_play, app->gif_player);
        if (play_result == ERROR_OUTPUT_IO) {
            APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
            return play_result;
        }
        if (play_result == ERROR_NONE) {
            app->needs_redraw = FALSE;
            rendered = g_string_new(NULL);
            if (app->gif_player->renderer) {
                APP_SINGLE_RENDER_CALL(renderer_get_rendered_dimensions,
                                       renderer_get_rendered_dimensions,
                                       app->gif_player->renderer,
                                       &image_width,
                                       &image_height);
            }
        }
    }

    if (!rendered && use_zoom) {
        GError *load_error = NULL;
        GdkPixbuf *pixbuf = pixbuf_utils_load_from_stream(filepath, &load_error);
        if (!pixbuf) {
            if (load_error) {
                g_error_free(load_error);
            }
            ui_end_sync_update();
            return ERROR_INVALID_IMAGE;
        }

        gint orig_w = gdk_pixbuf_get_width(pixbuf);
        gint orig_h = gdk_pixbuf_get_height(pixbuf);
        if (orig_w < 1) orig_w = 1;
        if (orig_h < 1) orig_h = 1;

        gdouble scale_w = (gdouble)app->image_viewport_px_w / (gdouble)orig_w;
        gdouble scale_h = (gdouble)app->image_viewport_px_h / (gdouble)orig_h;
        gdouble base_scale = scale_w < scale_h ? scale_w : scale_h;
        if (!isfinite(base_scale) || base_scale <= 0.0) {
            base_scale = 1.0;
        }
        gdouble desired_scale = base_scale * image_zoom;
        gdouble scaled_w = (gdouble)orig_w * desired_scale;
        gdouble scaled_h = (gdouble)orig_h * desired_scale;
        const gdouble max_dim = 4096.0;
        if (scaled_w > max_dim || scaled_h > max_dim) {
            gdouble descale = scaled_w / max_dim;
            gdouble descale_h = scaled_h / max_dim;
            if (descale_h > descale) {
                descale = descale_h;
            }
            if (descale > 1.0) {
                desired_scale /= descale;
                scaled_w = (gdouble)orig_w * desired_scale;
                scaled_h = (gdouble)orig_h * desired_scale;
            }
        }

        gint scaled_px_w = (gint)ceil(scaled_w);
        gint scaled_px_h = (gint)ceil(scaled_h);
        if (scaled_px_w < 1) scaled_px_w = 1;
        if (scaled_px_h < 1) scaled_px_h = 1;

        GdkPixbuf *scaled = gdk_pixbuf_scale_simple(pixbuf, scaled_px_w, scaled_px_h, GDK_INTERP_BILINEAR);
        g_object_unref(pixbuf);
        if (!scaled) {
            ui_end_sync_update();
            return ERROR_MEMORY_ALLOC;
        }

        gint crop_w = app->image_viewport_px_w;
        gint crop_h = app->image_viewport_px_h;
        if (crop_w < 1) crop_w = 1;
        if (crop_h < 1) crop_h = 1;
        if (crop_w > scaled_px_w) crop_w = scaled_px_w;
        if (crop_h > scaled_px_h) crop_h = scaled_px_h;

        gint max_pan_x = MAX(0, scaled_px_w - crop_w);
        gint max_pan_y = MAX(0, scaled_px_h - crop_h);
        if (app->image_pan_x < 0.0) app->image_pan_x = 0.0;
        if (app->image_pan_y < 0.0) app->image_pan_y = 0.0;
        if (app->image_pan_x > max_pan_x) app->image_pan_x = max_pan_x;
        if (app->image_pan_y > max_pan_y) app->image_pan_y = max_pan_y;

        gint crop_x = (gint)(app->image_pan_x + 0.5);
        gint crop_y = (gint)(app->image_pan_y + 0.5);
        if (crop_x < 0) crop_x = 0;
        if (crop_y < 0) crop_y = 0;
        if (crop_x > max_pan_x) crop_x = max_pan_x;
        if (crop_y > max_pan_y) crop_y = max_pan_y;

        GdkPixbuf *render_pixbuf = scaled;
        if (crop_w < scaled_px_w || crop_h < scaled_px_h) {
            render_pixbuf = gdk_pixbuf_new_subpixbuf(scaled, crop_x, crop_y, crop_w, crop_h);
            if (!render_pixbuf) {
                g_object_unref(scaled);
                ui_end_sync_update();
                return ERROR_MEMORY_ALLOC;
            }
        } else {
            g_object_ref(render_pixbuf);
        }

        ImageRenderer *renderer = APP_SINGLE_RENDER_CALL(renderer_create, renderer_create);
        if (!renderer) {
            g_object_unref(render_pixbuf);
            g_object_unref(scaled);
            APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
            return ERROR_MEMORY_ALLOC;
        }

        RendererConfig config = {
            .max_width = target_width,
            .max_height = target_height,
            .preserve_aspect_ratio = TRUE,
            .dither = app->dither_enabled,
            .color_space = CHAFA_COLOR_SPACE_RGB,
            .work_factor = app->render_work_factor,
            .force_text = app->force_text,
            .force_sixel = app->force_sixel,
            .force_kitty = app->force_kitty,
            .force_iterm2 = app->force_iterm2,
            .text_symbol_mode = app->text_symbol_mode,
            .gamma = app->gamma,
            .color_enhance = app->color_enhance,
            .dither_mode = app->dither_enabled ? CHAFA_DITHER_MODE_ORDERED : CHAFA_DITHER_MODE_NONE,
            .color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE,
            .optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES
        };
        app_apply_info_overlay_render_mode(app,
                                           &config.force_text,
                                           &config.force_sixel,
                                           &config.force_kitty,
                                           &config.force_iterm2);

        ErrorCode error = APP_SINGLE_RENDER_CALL(renderer_initialize,
                                                 renderer_initialize,
                                                 renderer,
                                                 &config);
        if (error != ERROR_NONE) {
            APP_SINGLE_RENDER_CALL(renderer_destroy, renderer_destroy, renderer);
            g_object_unref(render_pixbuf);
            g_object_unref(scaled);
            APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
            return error;
        }

        rendered = renderer_render_image_data(renderer,
                                              gdk_pixbuf_get_pixels(render_pixbuf),
                                              gdk_pixbuf_get_width(render_pixbuf),
                                              gdk_pixbuf_get_height(render_pixbuf),
                                              gdk_pixbuf_get_rowstride(render_pixbuf),
                                              gdk_pixbuf_get_n_channels(render_pixbuf));
        APP_SINGLE_RENDER_CALL(renderer_get_rendered_dimensions,
                               renderer_get_rendered_dimensions,
                               renderer,
                               &image_width,
                               &image_height);

        APP_SINGLE_RENDER_CALL(renderer_destroy, renderer_destroy, renderer);
        g_object_unref(render_pixbuf);
        g_object_unref(scaled);

        if (!rendered) {
            APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
            return ERROR_INVALID_IMAGE;
        }
    } else if (!rendered) {
        if (app->preloader && app->preload_enabled && !app->info_visible && !app->help_visible) {
            rendered = preloader_get_cached_image(app->preloader, filepath, target_width, target_height);
        }

        // If not in cache, render it normally
        if (!rendered) {
            // Create renderer
            ImageRenderer *renderer = APP_SINGLE_RENDER_CALL(renderer_create, renderer_create);
            if (!renderer) {
                APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
                return ERROR_MEMORY_ALLOC;
            }

            // Configure renderer
            RendererConfig config = {
                .max_width = target_width,
                .max_height = target_height, // Normal: use almost full height, Info: reserve space
                .preserve_aspect_ratio = TRUE,
                .dither = app->dither_enabled,
                .color_space = CHAFA_COLOR_SPACE_RGB,
                .work_factor = app->render_work_factor,
                .force_text = app->force_text,
                .force_sixel = app->force_sixel,
                .force_kitty = app->force_kitty,
                .force_iterm2 = app->force_iterm2,
                .text_symbol_mode = app->text_symbol_mode,
                .gamma = app->gamma,
                .color_enhance = app->color_enhance,
                .dither_mode = app->dither_enabled ? CHAFA_DITHER_MODE_ORDERED : CHAFA_DITHER_MODE_NONE,
                .color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE,
                .optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES
            };
            app_apply_info_overlay_render_mode(app,
                                               &config.force_text,
                                               &config.force_sixel,
                                               &config.force_kitty,
                                               &config.force_iterm2);

            ErrorCode error = APP_SINGLE_RENDER_CALL(renderer_initialize,
                                                     renderer_initialize,
                                                     renderer,
                                                     &config);
            if (error != ERROR_NONE) {
                APP_SINGLE_RENDER_CALL(renderer_destroy, renderer_destroy, renderer);
                APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
                return error;
            }

            // Render image
            gboolean cacheable = app->preloader && app->preload_enabled &&
                                 !app->info_visible && !app->help_visible;
            PreloadFileSignature before = cacheable ? preload_file_signature(filepath)
                                                     : (PreloadFileSignature){0};
            rendered = APP_SINGLE_RENDER_CALL(renderer_render_image_file,
                                              renderer_render_image_file,
                                              renderer,
                                              filepath);
            if (!rendered) {
                APP_SINGLE_RENDER_CALL(renderer_destroy, renderer_destroy, renderer);
                APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
                return ERROR_INVALID_IMAGE;
            }

            // Get rendered image dimensions
            APP_SINGLE_RENDER_CALL(renderer_get_rendered_dimensions,
                                   renderer_get_rendered_dimensions,
                                   renderer,
                                   &image_width,
                                   &image_height);

            // Add to cache if preloader is available
            if (cacheable && before.valid) {
                preloader_cache_add_versioned(app->preloader,
                                    filepath,
                                    rendered,
                                    image_width,
                                    image_height,
                                    renderer_is_graphics_mode(renderer),
                                    target_width,
                                    target_height, before);
            }

            APP_SINGLE_RENDER_CALL(renderer_destroy, renderer_destroy, renderer);
        } else {
            // For cached images, get the actual dimensions from cache
            if (!preloader_get_cached_image_dimensions(app->preloader, filepath, target_width, target_height, &image_width, &image_height)) {
                // Fallback: count lines in the rendered output to get actual height
                image_width = app->term_width;
                image_height = 1; // Start with 1 for first line

                for (gsize i = 0; i < rendered->len; i++) {
                    if (rendered->str[i] == '\n') {
                        image_height++;
                    }
                }
            }
        }
    }

    // Determine effective width for centering
    gint effective_width = image_width > 0 ? image_width : target_width;
    if (effective_width > app->term_width) {
        effective_width = app->term_width;
    }
    if (effective_width < 0) {
        effective_width = 0;
    }
    gint left_pad = (app->term_width > effective_width) ? (app->term_width - effective_width) / 2 : 0;
    if (left_pad < 0) left_pad = 0;

    // Vertically center the rendered image inside the image area
    gint image_top_row = image_area_top_row;
    if (target_height > 0 && image_height > 0 && image_height < target_height) {
        gint vpad = (target_height - image_height) / 2;
        if (vpad < 0) vpad = 0;
        image_top_row = image_area_top_row + vpad;
    }
    if (app) {
        gint stored_height = image_height > 0 ? image_height : (target_height > 0 ? target_height : 1);
        app->last_render_top_row = image_top_row;
        app->last_render_height = stored_height;
        app->image_view_left_col = left_pad + 1;
        app->image_view_top_row = image_top_row;
        app->image_view_width = image_width > 0 ? image_width : effective_width;
        app->image_view_height = stored_height;
    }

    gchar *pad_buffer = NULL;
    if (left_pad > 0) {
        pad_buffer = g_malloc(left_pad);
        memset(pad_buffer, ' ', left_pad);
    }

    const gchar *line_ptr = rendered->str;
    gint row = image_top_row;
    while (line_ptr && *line_ptr) {
        const gchar *newline = strchr(line_ptr, '\n');
        gint line_len = newline ? (gint)(newline - line_ptr) : (gint)strlen(line_ptr);
        printf("\033[%d;1H", row);
        if (left_pad > 0) {
            fwrite(pad_buffer, 1, left_pad, stdout);
        }
        if (line_len > 0) {
            fwrite(line_ptr, 1, line_len, stdout);
        }
        if (!newline) {
            break;
        }
        line_ptr = newline + 1;
        row++;
    }
    g_free(pad_buffer);

    ErrorCode overlay_error = app_render_info_overlay(app, filepath, image_area_top_row, target_height);
    if (overlay_error == ERROR_NONE) overlay_error = app_render_help_overlay(app);
    if (overlay_error != ERROR_NONE) {
        APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
        g_string_free(rendered, TRUE);
        return overlay_error;
    }

    // Calculate filename position relative to image center
    if (filepath && !app->ui_text_hidden) {
        gchar *basename = g_path_get_basename(filepath);
        gchar *safe_basename = sanitize_for_terminal(basename);
        if (safe_basename) {
            gint max_width = ui_filename_max_width(app);
            if (max_width <= 0) {
                max_width = app->term_width;
            }
            gchar *display_name = truncate_utf8_middle_keep_suffix(safe_basename, max_width);
            gint filename_len = utf8_display_width(display_name);
            // Center filename relative to image width, but ensure it stays within terminal bounds
            gint image_center_col = effective_width / 2;
            gint filename_start_col = left_pad + image_center_col - filename_len / 2;

            // Ensure filename doesn't go beyond terminal bounds
            if (filename_start_col < 0) filename_start_col = 0;
            if (filename_start_col + filename_len > app->term_width) {
                filename_start_col = app->term_width - filename_len;
            }
            if (filename_start_col < 0) filename_start_col = 0;

            // Keep filename on the third-to-last line to keep it outside the image area
            gint filename_row = (app->term_height >= 3) ? (app->term_height - 2) : 1;
            printf("\033[%d;1H\033[2K", filename_row);
            printf("\033[%d;%dH", filename_row, filename_start_col + 1);
            printf("\033[34m%s\033[0m", display_name); // Blue filename with reset
            g_free(display_name);
            g_free(safe_basename);
            g_free(basename);
        }
    }

    // Footer hints (single image view) centered on last line
    if (app->term_height > 0 && !app->ui_text_hidden) {
        const HelpSegment segments[] = {
            {"←/→", "Prev/Next"},
            {"Enter", "Preview"},
            {"TAB", "Toggle"},
            {"i", "Info"},
            {"?", "Help"},
            {"r", "Delete"},
            {"~", "Zen"},
            {"ESC", "Exit"}
        };
        printf("\033[%d;1H\033[2K", app->term_height);
        ui_print_centered_help_line(app->term_height, app->term_width, segments, G_N_ELEMENTS(segments));
    }

    APP_SINGLE_RENDER_CALL(ui_end_sync_update, ui_end_sync_update);
    gboolean output_success = terminal_output_flush();

    g_string_free(rendered, TRUE);

    return output_success ? ERROR_NONE : ERROR_OUTPUT_IO;
}

ErrorCode app_render_current_image(PixelTermApp *app) {
    ErrorCode result = app_render_current_image_frame(app);
    if (result == ERROR_OUTPUT_IO) {
        /* The next explicit render must repair a possibly partial frame. */
        app->needs_redraw = TRUE;
        app->needs_screen_clear = TRUE;
        app->suppress_full_clear = FALSE;
    }
    return result;
}
