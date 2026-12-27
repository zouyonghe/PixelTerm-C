#include "app.h"
#include "app_book_cache_internal.h"
#include "terminal_output.h"
#include "text_utils.h"
#include "ui_render_utils.h"

static const gint k_book_spread_gutter_cols = 2;
static const HelpSegment k_book_page_help_segments[] = {
    {"←/→", "Prev/Next"},
    {"PgUp/PgDn", "Page"},
    {"P", "Page"},
    {"T", "TOC"},
    {"Enter", "Preview"},
    {"TAB", "Files"},
    {"?", "Help"},
    {"~", "Zen"},
    {"ESC", "Exit"}
};

static gint app_count_rendered_lines(const GString *rendered) {
    gint lines = 1;
    for (gsize i = 0; i < rendered->len; i++) {
        if (rendered->str[i] == '\n') {
            lines++;
        }
    }
    return lines;
}

static void app_print_rendered_at(const GString *rendered, gint top_row, gint left_col) {
    if (!rendered || top_row < 1 || left_col < 1) {
        return;
    }
    const gchar *line_ptr = rendered->str;
    gint row = top_row;
    while (line_ptr && *line_ptr) {
        const gchar *newline = strchr(line_ptr, '\n');
        gint line_len = newline ? (gint)(newline - line_ptr) : (gint)strlen(line_ptr);
        terminal_output_printf("\033[%d;%dH", row, left_col);
        if (line_len > 0) {
            terminal_output_append(line_ptr, line_len);
        }
        if (!newline) {
            break;
        }
        line_ptr = newline + 1;
        row++;
    }
}

static void app_book_render_header(const PixelTermApp *app) {
    if (!app || app->ui_text_hidden || app->term_height <= 0) {
        return;
    }

    const char *title = "Book Reader";
    gchar *display_name = NULL;
    if (app->book.path) {
        gchar *basename = g_path_get_basename(app->book.path);
        if (basename) {
            char *dot = strrchr(basename, '.');
            if (dot && dot != basename) {
                *dot = '\0';
            }
        }
        gchar *safe_basename = sanitize_for_terminal(basename);
        gint max_width = ui_filename_max_width(app);
        if (max_width <= 0) {
            max_width = app->term_width;
        }
        display_name = truncate_utf8_middle_keep_suffix(safe_basename, max_width);
        g_free(safe_basename);
        g_free(basename);
    }

    gint title_len = (gint)strlen(title);
    gint title_pad = (app->term_width > title_len) ? (app->term_width - title_len) / 2 : 0;
    terminal_output_printf("\033[1;1H\033[2K");
    for (gint i = 0; i < title_pad; i++)
        terminal_output_putc(' ');
    terminal_output_printf("%s", title);

    terminal_output_printf("\033[2;1H\033[2K");
    terminal_output_printf("\033[3;1H\033[2K");
    if (display_name) {
        gint name_len = utf8_display_width(display_name);
        gint name_pad = (app->term_width > name_len) ? (app->term_width - name_len) / 2 : 0;
        for (gint i = 0; i < name_pad; i++)
            terminal_output_putc(' ');
        terminal_output_printf("%s", display_name);
        g_free(display_name);
    }
}

static gint app_book_begin_frame(PixelTermApp *app, gint target_height) {
    gint image_area_top_row = 4;
    if (!ui_begin_sync_update()) return 0;
    if (!ui_clear_kitty_images(app)) {
        /* Keep sync-end queued for owner recovery; do not retry uncertain output here. */
        ui_end_sync_update();
        return 0;
    }
    if (app->suppress_full_clear && !app->needs_screen_clear) {
        app->suppress_full_clear = FALSE;
        if (app->ui_text_hidden) {
            ui_clear_single_view_lines(app);
        }
        ui_clear_area(app, image_area_top_row, target_height);
    } else {
        app->suppress_full_clear = FALSE;
        ui_clear_screen_for_refresh(app);
        app->needs_screen_clear = FALSE;
    }
    app_book_render_header(app);
    return image_area_top_row;
}

static void app_book_render_help_line(const PixelTermApp *app) {
    if (!app || app->term_height <= 0) {
        return;
    }
    ui_print_centered_help_line(app->term_height,
                                app->term_width,
                                k_book_page_help_segments,
                                G_N_ELEMENTS(k_book_page_help_segments));
}

static ErrorCode app_render_book_page_frame(PixelTermApp *app) {
    if (!app) {
        return ERROR_MEMORY_ALLOC;
    }
    if (!app_is_book_mode(app)) {
        return ERROR_INVALID_ARGS;
    }
    if (!app->book.doc) {
        return ERROR_INVALID_IMAGE;
    }
    if (app->book.page_count <= 0) {
        return ERROR_INVALID_IMAGE;
    }

    gint target_width = 0;
    gint target_height = 0;
    app_get_image_target_dimensions(app, &target_width, &target_height);

    gint gutter_cols = k_book_spread_gutter_cols;
    gint per_page_cols = (target_width - gutter_cols) / 2;
    gboolean double_page = app_book_use_double_page(app) && per_page_cols > 0;
    ErrorCode error =
        app_book_cache_prepare(app, double_page ? per_page_cols : target_width, target_height);
    if (error != ERROR_NONE)
        return error;
    BookFrame left;
    error = app_book_frame(app->book.cache, app->book.page, &left);
    if (error != ERROR_NONE)
        return error;
    GString left_view = book_frame_view(&left);
    if (double_page) {
        GString *left_rendered = &left_view;
        gint left_width = left.width > 0 ? left.width : per_page_cols;
        gint left_height = left.height > 0 ? left.height : app_count_rendered_lines(left_rendered);
        BookFrame right = {0};
        GString right_view;
        GString *right_rendered = NULL;
        gint right_width = 0, right_height = 0;
        gboolean has_right =
            app->book.page + 1 < app->book.page_count &&
            app_book_frame(app->book.cache, app->book.page + 1, &right) == ERROR_NONE;
        if (has_right) {
            right_view = book_frame_view(&right);
            right_rendered = &right_view;
            right_width = right.width > 0 ? right.width : per_page_cols;
            right_height =
                right.height > 0 ? right.height : app_count_rendered_lines(right_rendered);
        }

        gint image_area_top_row = app_book_begin_frame(app, target_height);
        if (!image_area_top_row) {
            g_bytes_unref(left.bytes);
            if (right_rendered)
                g_bytes_unref(right.bytes);
            return ERROR_OUTPUT_IO;
        }

        gint spread_cols = per_page_cols * 2 + gutter_cols;
        gint spread_left_col = 1;
        if (spread_cols > 0 && app->term_width > spread_cols) {
            spread_left_col = (app->term_width - spread_cols) / 2 + 1;
        }
        gint left_half_start = spread_left_col;
        gint right_half_start = spread_left_col + per_page_cols + gutter_cols;

        gint left_col = left_half_start;
        if (left_width > 0 && left_width < per_page_cols) {
            left_col += (per_page_cols - left_width) / 2;
        }
        gint left_top_row = image_area_top_row;
        if (target_height > 0 && left_height > 0 && left_height < target_height) {
            gint vpad = (target_height - left_height) / 2;
            if (vpad < 0)
                vpad = 0;
            left_top_row = image_area_top_row + vpad;
        }

        gint right_col = right_half_start;
        gint right_top_row = image_area_top_row;
        if (right_rendered) {
            if (right_width > 0 && right_width < per_page_cols) {
                right_col += (per_page_cols - right_width) / 2;
            }
            if (target_height > 0 && right_height > 0 && right_height < target_height) {
                gint vpad = (target_height - right_height) / 2;
                if (vpad < 0) vpad = 0;
                right_top_row = image_area_top_row + vpad;
            }
        }

        app_print_rendered_at(left_rendered, left_top_row, left_col);
        if (right_rendered) {
            app_print_rendered_at(right_rendered, right_top_row, right_col);
        }

        gint top_row = left_top_row;
        gint bottom_row = left_top_row + left_height - 1;
        if (right_rendered && right_height > 0) {
            top_row = MIN(top_row, right_top_row);
            bottom_row = MAX(bottom_row, right_top_row + right_height - 1);
        }
        if (bottom_row < top_row) {
            top_row = image_area_top_row;
            bottom_row = image_area_top_row + (target_height > 0 ? target_height : 1) - 1;
        }

        app->last_render_top_row = top_row;
        app->last_render_height = bottom_row - top_row + 1;

        if (app->term_height > 0 && !app->ui_text_hidden) {
            gint current = app->book.page + 1;
            gint total = app->book.page_count;
            if (current < 1)
                current = 1;
            if (total < 1)
                total = 1;

            char left_text[32];
            g_snprintf(left_text, sizeof(left_text), "%d/%d", current, total);
            gint left_len = (gint)strlen(left_text);

            char right_text[32];
            gboolean has_right_page = (current + 1 <= total);
            gint right_len = 0;
            if (has_right_page) {
                g_snprintf(right_text, sizeof(right_text), "%d/%d", current + 1, total);
                right_len = (gint)strlen(right_text);
            }

            gint idx_row = (app->term_height >= 2) ? (app->term_height - 2) : 1;
            terminal_output_printf("\033[%d;1H\033[2K", idx_row);

            gint left_idx_col = left_half_start;
            if (left_len > 0 && left_len < per_page_cols) {
                left_idx_col += (per_page_cols - left_len) / 2;
            }
            terminal_output_printf("\033[%d;%dH", idx_row, left_idx_col);
            terminal_output_printf("%s", left_text);

            if (has_right_page) {
                gint right_idx_col = right_half_start;
                if (right_len > 0 && right_len < per_page_cols) {
                    right_idx_col += (per_page_cols - right_len) / 2;
                }
                terminal_output_printf("\033[%d;%dH", idx_row, right_idx_col);
                terminal_output_printf("%s", right_text);
            }

            app_book_render_help_line(app);
        }

        ErrorCode prompt_error =
            app->book.jump_active ? app_book_jump_render_prompt(app) : ERROR_NONE;

        ui_end_sync_update();
        /* A failed prompt leaves recovery to the owner, including queued sync-end. */
        gboolean output_success = prompt_error == ERROR_NONE && terminal_output_flush();
        g_bytes_unref(left.bytes);
        if (right_rendered) {
            g_bytes_unref(right.bytes);
        }
        if (output_success)
            app_book_prefetch(&app->book, 2);
        return output_success ? ERROR_NONE : ERROR_OUTPUT_IO;
    }

    GString *rendered = &left_view;
    gint image_area_top_row = app_book_begin_frame(app, target_height);
    if (!image_area_top_row) {
        g_bytes_unref(left.bytes);
        return ERROR_OUTPUT_IO;
    }

    gint image_width = left.width;
    gint image_height = left.height > 0 ? left.height : app_count_rendered_lines(rendered);
    gint effective_width = image_width > 0 ? image_width : target_width;
    if (effective_width > app->term_width) {
        effective_width = app->term_width;
    }
    if (effective_width < 0) {
        effective_width = 0;
    }
    gint left_pad = (app->term_width > effective_width) ? (app->term_width - effective_width) / 2 : 0;
    if (left_pad < 0) left_pad = 0;

    gint image_top_row = image_area_top_row;
    if (target_height > 0 && image_height > 0 && image_height < target_height) {
        gint vpad = (target_height - image_height) / 2;
        if (vpad < 0) vpad = 0;
        image_top_row = image_area_top_row + vpad;
    }
    app->last_render_top_row = image_top_row;
    app->last_render_height = image_height > 0 ? image_height : (target_height > 0 ? target_height : 1);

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
        terminal_output_printf("\033[%d;1H", row);
        if (left_pad > 0) {
            terminal_output_append(pad_buffer, left_pad);
        }
        if (line_len > 0) {
            terminal_output_append(line_ptr, line_len);
        }
        if (!newline) {
            break;
        }
        line_ptr = newline + 1;
        row++;
    }
    g_free(pad_buffer);

    if (app->term_height > 0 && !app->ui_text_hidden) {
        gint current = app->book.page + 1;
        gint total = app->book.page_count;
        if (current < 1) current = 1;
        if (total < 1) total = 1;
        char idx_text[32];
        if (double_page) {
            gint right_page = MIN(total, current + 1);
            g_snprintf(idx_text, sizeof(idx_text), "%d-%d/%d", current, right_page, total);
        } else {
            g_snprintf(idx_text, sizeof(idx_text), "%d/%d", current, total);
        }
        gint idx_len = (gint)strlen(idx_text);
        gint idx_pad = (app->term_width > idx_len) ? (app->term_width - idx_len) / 2 : 0;
        gint idx_row = (app->term_height >= 2) ? (app->term_height - 2) : 1;
        terminal_output_printf("\033[%d;1H\033[2K", idx_row);
        for (gint i = 0; i < idx_pad; i++)
            terminal_output_putc(' ');
        terminal_output_printf("%s", idx_text);

        app_book_render_help_line(app);
    }

    ErrorCode prompt_error = app->book.jump_active ? app_book_jump_render_prompt(app) : ERROR_NONE;

    ui_end_sync_update();
    /* A failed prompt leaves recovery to the owner, including queued sync-end. */
    gboolean output_success = prompt_error == ERROR_NONE && terminal_output_flush();
    g_bytes_unref(left.bytes);
    if (output_success)
        app_book_prefetch(&app->book, 1);
    return output_success ? ERROR_NONE : ERROR_OUTPUT_IO;
}

ErrorCode app_render_book_page(PixelTermApp *app) {
    ErrorCode result = app_render_book_page_frame(app);
    if (result == ERROR_OUTPUT_IO) {
        /* Repair on the next explicit render; the I/O owner handles recovery. */
        app->needs_redraw = TRUE;
        app->needs_screen_clear = TRUE;
        app->suppress_full_clear = FALSE;
    }
    return result;
}
