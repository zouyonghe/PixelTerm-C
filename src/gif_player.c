#include "gif_player.h"

#include <chafa.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "common.h"
#include "gif_decoder.h"
#include "gif_player_test_internal.h"
#include "kitty_graphics.h"
#include "process_env.h"
#include "terminal_output.h"

static gboolean render_next_frame(gpointer user_data);
static ErrorCode render_current_frame_internal(GifPlayer *player);
static gboolean gif_player_start_native_playback(GifPlayer *player);

static void gif_player_snapshot_native(GifPlayer *player) {
    if (!player->animation || (!player->synthetic_timeline &&
        !player->kitty_animation_iter)) return;
    if (player->kitty_animation_play_started_us) {
        player->kitty_animation_play_position_us +=
            g_get_monotonic_time() - player->kitty_animation_play_started_us;
        player->kitty_animation_play_started_us = 0;
    }
    GifCursor *snapshot = gif_cursor_new(player->animation, TRUE);
    if (snapshot) {
        gif_cursor_advance(snapshot, player->kitty_animation_play_position_us);
        if (!gif_cursor_frame(snapshot)) {
            gif_cursor_free(snapshot);
            return;
        }
        g_clear_pointer(&player->iter, gif_cursor_free);
        player->iter = snapshot;
        player->synthetic_timeline = TRUE;
        player->resume_from_current_frame = TRUE;
    }
}
static GifPlayerAdvanceHook gif_player_advance_hook = NULL;
#define KITTY_ANIMATION_MAX_UNCHANGED_TICKS 8

void gif_player_set_advance_hook_for_test(GifPlayerAdvanceHook hook) {
    gif_player_advance_hook = hook;
}

static gboolean gif_player_advance_iter(GifCursor *iter, gint64 current_time) {
    if (gif_player_advance_hook) {
        return gif_player_advance_hook(iter, &current_time);
    }
    return gif_cursor_advance(iter, current_time);
}

static void gif_player_clear_line_cache(GifPlayer *player) {
    if (player && player->last_frame_text)
        g_string_truncate(player->last_frame_text, 0);
}

static ErrorCode gif_player_prepare_renderer(GifPlayer *player) {
    if (!player->terminal_valid ||
        player->terminal_protocol != player->renderer->config.profile.protocol) {
        ErrorCode error = gif_player_update_terminal_size(player);
        if (error != ERROR_NONE)
            return error;
    }
    if (player->render_layout_valid) {
        player->renderer->config.max_width = player->render_max_width;
        player->renderer->config.max_height = player->render_max_height;
    }
    return ERROR_NONE;
}

static gboolean gif_player_write_kitty_command(GString *command) {
    if (!command) {
        return FALSE;
    }
    if (!terminal_output_ready(g_get_monotonic_time())) {
        g_string_free(command, TRUE);
        return FALSE;
    }
    gboolean success = terminal_output_write(command->str, command->len);
    g_string_free(command, TRUE);
    return success;
}

static void gif_player_release_kitty_shm_name(gpointer data) {
    gchar *shm_name = data;
    kitty_graphics_shm_unlink(shm_name);
    g_free(shm_name);
}

static gboolean gif_player_reset_kitty_animation(GifPlayer *player, gboolean delete_image) {
    if (!player) {
        return TRUE;
    }
    gboolean success = TRUE;
    terminal_output_take_chunk_error();
    if (player->kitty_animation_upload) {
        g_string_free(player->kitty_animation_upload, TRUE);
        player->kitty_animation_upload = NULL;
        player->kitty_animation_upload_offset = 0;
    }
    if (delete_image && player->kitty_animation_prepared && player->kitty_animation_id != 0) {
        /* Not yet sent: transfer ownership behind framing recovery, do not drop it. */
        kitty_graphics_defer_image_delete(player->kitty_animation_id);
        success = terminal_output_ready(g_get_monotonic_time());
    }
    g_clear_pointer(&player->kitty_animation_iter, gif_cursor_free);
    g_clear_pointer(&player->kitty_animation_delays, g_array_unref);
    player->kitty_animation_hidden = FALSE;
    player->kitty_animation_resume_frame = 0;
    player->kitty_animation_id = 0;
    player->kitty_animation_prepared = FALSE;
    player->kitty_animation_complete = FALSE;
    player->kitty_animation_frame_count = 0;
    player->kitty_animation_elapsed_ms = 0;
    player->kitty_animation_current_delay_ms = 0;
    player->kitty_animation_source_width = 0;
    player->kitty_animation_source_height = 0;
    player->kitty_animation_display_width = 0;
    player->kitty_animation_display_height = 0;
    player->kitty_animation_unchanged_ticks = 0;
    if (player->kitty_animation_shm_names) {
        g_ptr_array_set_size(player->kitty_animation_shm_names, 0);
    }
    return success;
}

static ErrorCode gif_player_output_failure(GifPlayer *player) {
    player->is_playing = FALSE;
    if (player->timer_id != 0) {
        g_source_remove(player->timer_id);
        player->timer_id = 0;
    }
    gif_player_reset_kitty_animation(player, TRUE);
    fprintf(stderr, "GIF playback failed: %s\n", error_code_to_string(ERROR_OUTPUT_IO));
    return ERROR_OUTPUT_IO;
}

static guint32 gif_player_read_le32(const guint8 *data) {
    return (guint32)data[0] |
           ((guint32)data[1] << 8) |
           ((guint32)data[2] << 16) |
           ((guint32)data[3] << 24);
}

static guint gif_player_count_webp_frames(const guint8 *data, gsize length) {
    if (!data || length < 20 || memcmp(data, "RIFF", 4) != 0 ||
        memcmp(data + 8, "WEBP", 4) != 0) {
        return 0;
    }

    guint64 riff_end = 8U + (guint64)gif_player_read_le32(data + 4);
    if (riff_end > length || riff_end < 12U) {
        return 0;
    }

    gsize offset = 12;
    gboolean has_animation = FALSE;
    guint frame_count = 0;
    while ((guint64)offset + 8U <= riff_end) {
        const guint8 *chunk = data + offset;
        guint32 chunk_size = gif_player_read_le32(chunk + 4);
        guint64 padded_size = (guint64)chunk_size + (guint64)(chunk_size & 1U);
        if (padded_size > riff_end - offset - 8U) {
            return 0;
        }

        if (memcmp(chunk, "ANIM", 4) == 0) {
            if (chunk_size < 6) {
                return 0;
            }
            has_animation = TRUE;
        } else if (memcmp(chunk, "ANMF", 4) == 0) {
            if (chunk_size < 16) {
                return 0;
            }
            frame_count++;
        }
        offset += 8U + (gsize)padded_size;
    }

    if ((guint64)offset != riff_end) {
        return 0;
    }
    return has_animation ? frame_count : 0;
}

guint gif_player_count_gif_frames_for_test(const guint8 *data, gsize length) {
    return gif_index(data, length, NULL);
}

guint gif_player_count_webp_frames_for_test(const guint8 *data, gsize length) {
    return gif_player_count_webp_frames(data, length);
}

static void append_text_row(GString *output, gint row, gint padding, gboolean clear) {
    gchar cursor[32];
    gint len = g_snprintf(cursor, sizeof cursor, "\033[%d;1H%s", row, clear ? "\033[2K" : "");
    g_string_append_len(output, cursor, len);
    if (padding > 0) {
        gsize offset = output->len;
        g_string_set_size(output, offset + padding);
        memset(output->str + offset, ' ', padding);
    }
}

static gboolean gif_player_present_rendered_frame(GifPlayer *player,
                                              const GString *result,
                                              gint rendered_w,
                                              gint rendered_h,
                                              gboolean graphics_mode) {
    if (!player || !result) {
        return FALSE;
    }
    if (!terminal_output_ready(g_get_monotonic_time())) return FALSE;

    if (!player->frame_output)
        player->frame_output = g_string_sized_new(result->len);
    GString *output = g_string_truncate(player->frame_output, 0);

    if (player->render_layout_valid && player->render_area_top_row > 0 && player->render_area_height > 0) {
        gint term_w = player->render_term_width > 0 ? player->render_term_width : player->render_max_width;
        gint term_h = player->render_term_height;
        gint area_top = player->render_area_top_row;
        gint area_bottom = area_top + player->render_area_height - 1;
        if (term_h > 0 && area_bottom > term_h) {
            area_bottom = term_h;
        }

        gint effective_w = rendered_w > 0 ? rendered_w : player->render_max_width;
        if (term_w > 0 && effective_w > term_w) {
            effective_w = term_w;
        }
        gint left_pad = (term_w > effective_w) ? (term_w - effective_w) / 2 : 0;
        if (left_pad < 0) {
            left_pad = 0;
        }

        gint image_top_row = area_top;
        if (player->fixed_frame_valid) {
            image_top_row = player->fixed_frame_top_row;
        } else if (player->render_area_height > 0 && rendered_h > 0 && rendered_h < player->render_area_height) {
            gint vpad = (player->render_area_height - rendered_h) / 2;
            if (vpad > 0) {
                image_top_row = area_top + vpad;
            }
            player->fixed_frame_top_row = image_top_row;
            player->fixed_frame_valid = TRUE;
        } else {
            player->fixed_frame_top_row = image_top_row;
            player->fixed_frame_valid = TRUE;
        }

        gint row = image_top_row;
        gint lines_printed = 0;
        gboolean has_newline = !graphics_mode && memchr(result->str, '\n', result->len) != NULL;

        if (graphics_mode) {
            gif_player_clear_line_cache(player);
            gint col = 1 + left_pad;
            if (col < 1) {
                col = 1;
            }
            g_string_append_printf(output, "\033[%d;%dH", row, col);
            if (result->len > 0) {
                g_string_append_len(output, result->str, result->len);
            }
            lines_printed = rendered_h > 0 ? rendered_h : 1;
        } else if (!has_newline) {
            gif_player_clear_line_cache(player);
            append_text_row(output, row, left_pad, FALSE);
            if (result->len > 0) {
                g_string_append_len(output, result->str, result->len);
            }
            lines_printed = rendered_h > 0 ? rendered_h : 1;
        } else if (player->last_frame_text && player->last_frame_padding == left_pad &&
                   player->last_frame_text->len == result->len &&
                   !memcmp(player->last_frame_text->str, result->str, result->len)) {
            lines_printed = player->last_frame_height;
        } else {
            if (!player->last_frame_text)
                player->last_frame_text = g_string_sized_new(result->len);
            GString *cache = player->last_frame_text;
            const gchar *prev = cache->str;
            const gchar *prev_end = prev + cache->len;
            if (player->last_frame_padding != left_pad)
                prev = prev_end;
            const gchar *line_ptr = result->str;
            const gchar *end = result->str + result->len;

            while (line_ptr < end && row <= area_bottom) {
                const gchar *newline = memchr(line_ptr, '\n', end - line_ptr);
                gsize line_len = (newline ? newline : end) - line_ptr;
                const gchar *prev_newline = memchr(prev, '\n', prev_end - prev);
                gsize prev_len = (prev_newline ? prev_newline : prev_end) - prev;
                if (prev == prev_end || prev_len != line_len || memcmp(prev, line_ptr, line_len)) {
                    append_text_row(output, row, left_pad, TRUE);
                    g_string_append_len(output, line_ptr, line_len);
                }
                prev = prev_newline ? prev_newline + 1 : prev_end;
                lines_printed++;
                line_ptr = newline ? newline + 1 : end;
                row++;
            }

            g_string_truncate(cache, 0);
            g_string_append_len(cache, result->str, line_ptr - result->str);
            player->last_frame_padding = left_pad;
        }

        if (player->last_frame_height > 0) {
            gint prev_top = player->last_frame_top_row;
            gint prev_bottom = prev_top + player->last_frame_height - 1;
            gint new_top = image_top_row;
            gint new_bottom = image_top_row + (lines_printed > 0 ? (lines_printed - 1) : -1);
            if (prev_top < area_top) {
                prev_top = area_top;
            }
            if (prev_bottom > area_bottom) {
                prev_bottom = area_bottom;
            }
            for (gint r = prev_top; r <= prev_bottom; r++) {
                if (r < new_top || r > new_bottom) {
                    append_text_row(output, r, 0, TRUE);
                }
            }
        }

        player->last_frame_top_row = image_top_row;
        player->last_frame_height = lines_printed > 0 ? lines_printed : 0;
    } else {
        gif_player_clear_line_cache(player);
        g_string_append_printf(output, "\033[H");
        if (result->len > 0) {
            g_string_append_len(output, result->str, result->len);
        }
        g_string_append_printf(output, "\033[J");
        player->last_frame_top_row = 0;
        player->last_frame_height = 0;
    }

    if (graphics_mode && result->len > 4096 &&
        (pixelterm_getenv("SSH_CONNECTION") || pixelterm_getenv("SSH_CLIENT")) &&
        player->kitty_animation_prepared) {
        player->kitty_animation_upload = output;
        player->frame_output = NULL;
        player->kitty_animation_upload_offset = 0;
        return TRUE;
    }
    gboolean success = terminal_output_write(output->str, output->len);
    if (!success) gif_player_clear_line_cache(player);
    return success;
}

static gboolean gif_player_kitty_uses_direct_transfer(void) {
    return pixelterm_getenv("SSH_CONNECTION") || pixelterm_getenv("SSH_CLIENT");
}

static gboolean gif_player_is_direct_kitty(const GifPlayer *player) {
    if (!player || !player->renderer ||
        player->renderer->config.profile.protocol != RENDER_PROTOCOL_KITTY ||
        player->kitty_animation_disabled || player->renderer->config.profile.gamma != 1.0 ||
        player->renderer->config.profile.color_enhance != COLOR_ENHANCE_OFF ||
        player->total_frames < 2 || player->total_frames > 512 ||
        (!kitty_graphics_shm_auto_enabled() && !gif_player_kitty_uses_direct_transfer()) ||
        pixelterm_getenv("TMUX") || pixelterm_getenv("STY")) {
        return FALSE;
    }

    const gchar *term = pixelterm_getenv("TERM");
    const gchar *term_program = pixelterm_getenv("TERM_PROGRAM");
    return pixelterm_getenv("KITTY_WINDOW_ID") != NULL ||
           (term && g_strcmp0(term, "xterm-kitty") == 0) ||
           (term_program && g_ascii_strcasecmp(term_program, "kitty") == 0);
}

static GdkPixbuf *gif_player_ensure_rgba(GdkPixbuf *pixbuf) {
    if (!pixbuf) {
        return NULL;
    }
    if (gdk_pixbuf_get_has_alpha(pixbuf) && gdk_pixbuf_get_n_channels(pixbuf) == 4) {
        return g_object_ref(pixbuf);
    }
    return gdk_pixbuf_add_alpha(pixbuf, FALSE, 0, 0, 0);
}

static gboolean gif_player_start_native_playback(GifPlayer *player) {
    if (player->kitty_animation_play_started_us) {
        player->kitty_animation_play_position_us +=
            g_get_monotonic_time() - player->kitty_animation_play_started_us;
        player->kitty_animation_play_started_us = 0;
    }
    gint remaining_ms = 0;
    if (player->kitty_animation_resume_frame) {
        guint frame = player->kitty_animation_resume_frame;
        if (!gif_player_write_kitty_command(kitty_graphics_build_animation_frame_delay_command(
                player->kitty_animation_id, frame,
                g_array_index(player->kitty_animation_delays, gint, frame - 1)))) return FALSE;
        player->kitty_animation_resume_frame = 0;
    }
    if (player->kitty_animation_delays && player->kitty_animation_delays->len) {
        gint64 cycle_ms = 0;
        for (guint i = 0; i < player->kitty_animation_delays->len; i++)
            cycle_ms += g_array_index(player->kitty_animation_delays, gint, i);
        gint64 position_ms = player->kitty_animation_play_position_us / 1000;
        if (cycle_ms) position_ms %= cycle_ms;
        guint frame = 0;
        while (frame + 1 < player->kitty_animation_delays->len &&
               position_ms >= g_array_index(player->kitty_animation_delays, gint, frame)) {
            position_ms -= g_array_index(player->kitty_animation_delays, gint, frame);
            frame++;
        }
        if (player->kitty_animation_play_position_us / 1000 > 0) {
            GString *select = g_string_new(NULL);
            g_string_printf(select, "\033_Ga=a,i=%u,c=%u,q=2\033\\", player->kitty_animation_id, frame + 1);
            if (!gif_player_write_kitty_command(select)) return FALSE;
            remaining_ms = MAX(1, g_array_index(player->kitty_animation_delays, gint, frame) - position_ms);
            if (!gif_player_write_kitty_command(kitty_graphics_build_animation_frame_delay_command(
                    player->kitty_animation_id, frame + 1, remaining_ms))) return FALSE;
            player->kitty_animation_resume_frame = frame + 1;
        }
    }
    if (player->kitty_animation_hidden) {
        gint width = player->kitty_animation_display_width;
        gint height = player->kitty_animation_display_height;
        gint row = player->render_layout_valid ? player->render_area_top_row : 1;
        if (player->render_layout_valid && player->render_area_height > height)
            row += (player->render_area_height - height) / 2;
        gint col = player->render_layout_valid ? MAX(1, (player->render_term_width - width) / 2 + 1) : 1;
        GString *place = g_string_new(NULL);
        g_string_printf(place, "\033_Ga=d,q=2\033\\\033[%d;%dH\033_Ga=p,i=%u,c=%d,r=%d,C=1,q=2\033\\",
                        row, col, player->kitty_animation_id, width, height);
        if (!gif_player_write_kitty_command(place)) return FALSE;
        player->kitty_animation_hidden = FALSE;
    }
    if (!gif_player_write_kitty_command(
            kitty_graphics_build_animation_play_command(player->kitty_animation_id))) return FALSE;
    player->kitty_animation_play_started_us = g_get_monotonic_time();
    if (remaining_ms) {
        if (player->timer_id) g_source_remove(player->timer_id);
        player->timer_id = g_timeout_add(remaining_ms, render_next_frame, player);
    }
    return TRUE;
}

static gboolean gif_player_drain_upload(GifPlayer *player) {
    GString *upload = player->kitty_animation_upload;
    if (!upload) return TRUE;
    gsize offset = player->kitty_animation_upload_offset;
    gsize batch_start = offset;
    gint64 deadline = g_get_monotonic_time() + 2000;
    while (offset < upload->len && offset - batch_start < 64 * 1024 &&
           g_get_monotonic_time() < deadline) {
        const gchar *end = g_strstr_len(upload->str + offset, upload->len - offset, "\033\\");
        /* Cursor/erase suffixes after the final ST are ordinary bounded output. */
        gsize length = end ? (gsize)(end - (upload->str + offset)) + 2 :
                            MIN((gsize)8192, upload->len - offset);
        if (!terminal_output_write_chunk(upload->str + offset, length)) return TRUE;
        offset += length;
        player->kitty_animation_upload_offset = offset;
    }
    if (offset < upload->len || !terminal_output_ready(g_get_monotonic_time())) return TRUE;
    g_string_free(upload, TRUE);
    player->kitty_animation_upload = NULL;
    player->kitty_animation_upload_offset = 0;
    if (player->kitty_animation_frame_count >= (guint)player->total_frames) {
        if (!gif_player_start_native_playback(player)) return FALSE;
        player->kitty_animation_complete = TRUE;
    }
    return TRUE;
}

static gboolean gif_player_submit_kitty_frame(GifPlayer *player,
                                              KittyGraphicsFrame *frame,
                                              gboolean display_root) {
    if (!player || !frame || !frame->command) {
        kitty_graphics_frame_free(frame);
        return FALSE;
    }
    if (!terminal_output_ready(g_get_monotonic_time())) {
        kitty_graphics_frame_free(frame);
        return FALSE;
    }

    gboolean success = FALSE;
    if (gif_player_kitty_uses_direct_transfer() && frame->command->len > 4096) {
        if (display_root) {
            success = gif_player_present_rendered_frame(player, frame->command,
                frame->display_width_cells, frame->display_height_cells, TRUE);
        } else {
            success = TRUE;
            player->kitty_animation_upload = frame->command;
            player->kitty_animation_upload_offset = 0;
            frame->command = NULL;
        }
        kitty_graphics_frame_free(frame);
        return success;
    }
    if (display_root) {
        success = gif_player_present_rendered_frame(player,
                                          frame->command,
                                          frame->display_width_cells,
                                          frame->display_height_cells,
                                          TRUE);
    } else {
        success = terminal_output_write(frame->command->str, frame->command->len);
    }

    if (success && frame->shm_name) {
        g_ptr_array_add(player->kitty_animation_shm_names, frame->shm_name);
        frame->shm_name = NULL;
    }
    kitty_graphics_frame_free(frame);
    return success;
}

gboolean gif_player_submit_kitty_frame_for_test(GifPlayer *player, KittyGraphicsFrame *frame, gboolean root) {
    return gif_player_submit_kitty_frame(player, frame, root);
}

static gboolean gif_player_native_frame_fits_budget(const GifPlayer *player,
                                                    GdkPixbuf *pixbuf) {
    gsize frame_bytes = 0;
    gsize animation_bytes = 0;
    return player && pixbuf &&
           g_size_checked_mul(&frame_bytes,
                              (gsize)(gif_player_kitty_uses_direct_transfer() ? player->kitty_animation_transfer_width : gdk_pixbuf_get_width(pixbuf)),
                              (gsize)(gif_player_kitty_uses_direct_transfer() ? player->kitty_animation_transfer_height : gdk_pixbuf_get_height(pixbuf))) &&
           g_size_checked_mul(&frame_bytes, frame_bytes, (gsize)4) &&
           (!gif_player_kitty_uses_direct_transfer() || frame_bytes <= KITTY_GRAPHICS_DIRECT_MAX_BYTES) &&
           g_size_checked_mul(&animation_bytes, frame_bytes, (gsize)player->total_frames) &&
           animation_bytes <= (gsize)256 * 1024 * 1024;
}

static gint gif_player_iter_delay_ms(GifCursor *iter) {
    gint delay = gif_cursor_delay(iter);
    return delay < 10 ? 10 : delay;
}

static gint gif_player_current_delay_ms(GifPlayer *player) {
    return gif_player_iter_delay_ms(player->kitty_animation_iter ?
                                    player->kitty_animation_iter : player->iter);
}

static gboolean gif_player_native_geometry_matches(const GifPlayer *player,
                                                   gint width,
                                                   gint height) {
    return player && width > 0 && height > 0 &&
           width == player->kitty_animation_source_width &&
           height == player->kitty_animation_source_height;
}

gboolean gif_player_native_geometry_matches_for_test(const GifPlayer *player,
                                                     gint width,
                                                     gint height) {
    return gif_player_native_geometry_matches(player, width, height);
}

static guint gif_player_next_tick_ms(GifPlayer *player) {
    /* Upload bounded batches, not one frame per animation interval. */
    if (player->kitty_animation_prepared && !player->kitty_animation_complete &&
        gif_player_kitty_uses_direct_transfer()) return 1;
    return gif_player_current_delay_ms(player);
}

static GdkPixbuf *gif_player_transfer_rgba(GifPlayer *player, GdkPixbuf *pixbuf) {
    GdkPixbuf *rgba = gif_player_ensure_rgba(pixbuf);
    if (rgba && gif_player_kitty_uses_direct_transfer() &&
        player->kitty_animation_transfer_width > 0 && player->kitty_animation_transfer_height > 0 &&
        (gdk_pixbuf_get_width(rgba) != player->kitty_animation_transfer_width ||
         gdk_pixbuf_get_height(rgba) != player->kitty_animation_transfer_height)) {
        GdkPixbuf *scaled = gdk_pixbuf_scale_simple(rgba,
            player->kitty_animation_transfer_width, player->kitty_animation_transfer_height,
            GDK_INTERP_BILINEAR);
        g_object_unref(rgba);
        rgba = scaled;
    }
    return rgba;
}

static gboolean gif_player_prepare_kitty_animation(GifPlayer *player, ErrorCode *output_error) {
    if (!terminal_output_ready(g_get_monotonic_time())) {
        *output_error = ERROR_OUTPUT_IO;
        return FALSE;
    }
    if (!gif_player_is_direct_kitty(player) || !player->iter) {
        return FALSE;
    }

    gboolean resume = player->resume_from_current_frame;
    if (resume) {
        *output_error = render_current_frame_internal(player);
        if (*output_error != ERROR_NONE) return FALSE;
    }
    /* Upload the original full cycle; a partial first frame would shorten every loop. */
    GifCursor *native_iter = gif_cursor_new(player->animation, TRUE);
    if (!native_iter) {
        player->kitty_animation_disabled = TRUE;
        return FALSE;
    }

    GdkPixbuf *pixbuf = gif_cursor_frame(native_iter);
    if (gif_player_prepare_renderer(player) != ERROR_NONE) {
        player->kitty_animation_disabled = TRUE;
        gif_cursor_free(native_iter);
        return FALSE;
    }
    if (renderer_setup_canvas(player->renderer,
                              gdk_pixbuf_get_width(pixbuf),
                              gdk_pixbuf_get_height(pixbuf)) != ERROR_NONE) {
        player->kitty_animation_disabled = TRUE;
        gif_cursor_free(native_iter);
        return FALSE;
    }

    gint rendered_w = 0;
    gint rendered_h = 0;
    renderer_get_rendered_dimensions(player->renderer, &rendered_w, &rendered_h);
    gint cell_width = 0, cell_height = 0;
    get_terminal_cell_geometry(&cell_width, &cell_height);
    gint width = gdk_pixbuf_get_width(pixbuf), height = gdk_pixbuf_get_height(pixbuf);
    gdouble scale = MIN(1.0, MIN((gdouble)rendered_w * cell_width / width,
                               (gdouble)rendered_h * cell_height / height));
    player->kitty_animation_transfer_width = MAX(1, (gint)(width * scale));
    player->kitty_animation_transfer_height = MAX(1, (gint)(height * scale));
    if (!gif_player_native_frame_fits_budget(player, pixbuf)) {
        player->kitty_animation_disabled = TRUE;
        gif_cursor_free(native_iter);
        return FALSE;
    }
    GdkPixbuf *rgba = gif_player_transfer_rgba(player, pixbuf);
    if (!rgba) {
        player->kitty_animation_disabled = TRUE;
        gif_cursor_free(native_iter);
        return FALSE;
    }

    guint32 image_id = g_random_int();
    if (image_id == 0) {
        image_id = 1;
    }
    KittyGraphicsFrame *root = gif_player_kitty_uses_direct_transfer() ?
        kitty_graphics_animation_new_direct_rgba(
            gdk_pixbuf_get_pixels(rgba),
            gdk_pixbuf_get_width(rgba),
            gdk_pixbuf_get_height(rgba),
            gdk_pixbuf_get_rowstride(rgba),
            rendered_w, rendered_h, image_id, 0) :
        kitty_graphics_animation_root_new_shm_rgba(
        gdk_pixbuf_get_pixels(rgba),
        gdk_pixbuf_get_width(rgba),
        gdk_pixbuf_get_height(rgba),
        gdk_pixbuf_get_rowstride(rgba),
        rendered_w,
        rendered_h,
        image_id);
    g_object_unref(rgba);
    if (!root) {
        player->kitty_animation_disabled = TRUE;
        gif_cursor_free(native_iter);
        return FALSE;
    }
    if (resume) {
        /* Keep the paused snapshot visible until replacement frames arrive. */
        gchar *action = strstr(root->command->str, "a=T");
        if (action) action[2] = 't';
    }
    player->kitty_animation_hidden = resume;
    /* Own the image before submission: a failed write may still deliver it. */
    player->kitty_animation_id = image_id;
    player->kitty_animation_prepared = TRUE;
    if (!gif_player_submit_kitty_frame(player, root, TRUE)) {
        *output_error = ERROR_OUTPUT_IO;
        player->kitty_animation_disabled = TRUE;
        gif_cursor_free(native_iter);
        return FALSE;
    }

    player->kitty_animation_complete = FALSE;
    player->kitty_animation_frame_count = 1;
    player->kitty_animation_source_width = gdk_pixbuf_get_width(pixbuf);
    player->kitty_animation_source_height = gdk_pixbuf_get_height(pixbuf);
    player->kitty_animation_display_width = rendered_w;
    player->kitty_animation_display_height = rendered_h;
    player->kitty_animation_unchanged_ticks = 0;

    gint delay = gif_player_iter_delay_ms(native_iter);
    if (player->kitty_animation_upload) {
        GString *delay_command = kitty_graphics_build_animation_frame_delay_command(image_id, 1, delay);
        GString *stop_command = kitty_graphics_build_animation_stop_command(image_id);
        g_string_append_len(player->kitty_animation_upload, delay_command->str, delay_command->len);
        g_string_append_len(player->kitty_animation_upload, stop_command->str, stop_command->len);
        g_string_free(delay_command, TRUE);
        g_string_free(stop_command, TRUE);
    } else if (!gif_player_write_kitty_command(
            kitty_graphics_build_animation_frame_delay_command(image_id, 1, delay)) ||
        !gif_player_write_kitty_command(
            ((gif_player_kitty_uses_direct_transfer() || resume) ?
                kitty_graphics_build_animation_stop_command(image_id) :
                kitty_graphics_build_animation_loading_command(image_id)))) {
        *output_error = ERROR_OUTPUT_IO;
        gif_player_reset_kitty_animation(player, TRUE);
        player->kitty_animation_disabled = TRUE;
        gif_cursor_free(native_iter);
        return FALSE;
    }

    g_clear_pointer(&player->kitty_animation_iter, gif_cursor_free);
    player->kitty_animation_iter = native_iter;
    player->kitty_animation_elapsed_ms = 0;
    player->kitty_animation_delays = g_array_new(FALSE, FALSE, sizeof(gint));
    g_array_append_val(player->kitty_animation_delays, delay);
    if (!resume) player->kitty_animation_play_position_us = 0;
    player->kitty_animation_play_started_us =
        (!gif_player_kitty_uses_direct_transfer() && !resume) ? g_get_monotonic_time() : 0;
    player->kitty_animation_current_delay_ms = delay;
    player->resume_from_current_frame = FALSE;
    return TRUE;
}

static gboolean gif_player_append_kitty_animation_frame(GifPlayer *player, ErrorCode *output_error) {
    if (!player || !player->kitty_animation_prepared || !player->iter) {
        return FALSE;
    }

    GdkPixbuf *pixbuf = gif_cursor_frame(player->kitty_animation_iter);
    if (!pixbuf) {
        return FALSE;
    }
    if (!gif_player_native_geometry_matches(player,
                                            gdk_pixbuf_get_width(pixbuf),
                                            gdk_pixbuf_get_height(pixbuf))) {
        return FALSE;
    }
    GdkPixbuf *rgba = gif_player_transfer_rgba(player, pixbuf);
    if (!rgba) {
        return FALSE;
    }
    KittyGraphicsFrame *frame = gif_player_kitty_uses_direct_transfer() ?
        kitty_graphics_animation_new_direct_rgba(
            gdk_pixbuf_get_pixels(rgba),
            gdk_pixbuf_get_width(rgba),
            gdk_pixbuf_get_height(rgba),
            gdk_pixbuf_get_rowstride(rgba),
            player->kitty_animation_display_width, player->kitty_animation_display_height,
            player->kitty_animation_id, gif_player_current_delay_ms(player)) :
        kitty_graphics_animation_frame_new_shm_rgba(
        gdk_pixbuf_get_pixels(rgba),
        gdk_pixbuf_get_width(rgba),
        gdk_pixbuf_get_height(rgba),
        gdk_pixbuf_get_rowstride(rgba),
        player->kitty_animation_display_width,
        player->kitty_animation_display_height,
        player->kitty_animation_id,
        gif_player_current_delay_ms(player));
    g_object_unref(rgba);
    if (!frame) return FALSE;
    if (!gif_player_submit_kitty_frame(player, frame, FALSE)) {
        *output_error = ERROR_OUTPUT_IO;
        return FALSE;
    }

    player->kitty_animation_frame_count++;
    player->kitty_animation_current_delay_ms = gif_player_current_delay_ms(player);
    gint delay = player->kitty_animation_current_delay_ms;
    g_array_append_val(player->kitty_animation_delays, delay);
    if (!player->kitty_animation_upload &&
        player->kitty_animation_frame_count >= (guint)player->total_frames) {
        if (!gif_player_start_native_playback(player)) {
            *output_error = ERROR_OUTPUT_IO;
            return FALSE;
        }
        player->kitty_animation_complete = TRUE;
    }
    return TRUE;
}

// Create a new GIF player instance
GifPlayer *gif_player_new(const RenderProfile *profile) {
    if (!profile) {
        return NULL;
    }
    GifPlayer *player = g_new0(GifPlayer, 1);
    if (!player) {
        return NULL;
    }

    player->is_playing = FALSE;
    player->is_animated = FALSE;
    player->current_frame = 0;
    player->total_frames = 0;
    player->frame_delay = 100;
    player->loop_count = 0;
    player->current_loop = 0;
    player->timer_id = 0;
    player->canvas = NULL;
    player->filepath = NULL;
    player->animation = NULL;
    player->iter = NULL;
    player->resume_from_current_frame = FALSE;
    player->kitty_animation_id = 0;
    player->kitty_animation_prepared = FALSE;
    player->kitty_animation_complete = FALSE;
    player->kitty_animation_disabled = FALSE;
    player->kitty_animation_frame_count = 0;
    player->kitty_animation_elapsed_ms = 0;
    player->kitty_animation_current_delay_ms = 0;
    player->kitty_animation_source_width = 0;
    player->kitty_animation_source_height = 0;
    player->kitty_animation_display_width = 0;
    player->kitty_animation_display_height = 0;
    player->kitty_animation_unchanged_ticks = 0;
    player->kitty_animation_shm_names = g_ptr_array_new_with_free_func(
        gif_player_release_kitty_shm_name);
    player->render_area_top_row = 0;
    player->render_area_height = 0;
    player->render_max_width = 0;
    player->render_max_height = 0;
    player->render_term_width = 0;
    player->render_term_height = 0;
    player->render_layout_valid = FALSE;
    player->last_frame_top_row = 0;
    player->last_frame_height = 0;
    player->fixed_frame_top_row = 0;
    player->fixed_frame_valid = FALSE;
    player->owns_renderer = FALSE;
    
    // Initialize internal renderer
    player->renderer = renderer_create();
    if (player->renderer) {
        RendererConfig config = {.max_width = 80,  // Will be updated on play
                                 .max_height = 24,
                                 .preserve_aspect_ratio = TRUE,
                                 .color_space = CHAFA_COLOR_SPACE_RGB,
                                 .profile = *profile,
                                 .color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE,
                                 .optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES};
        if (renderer_initialize(player->renderer, &config) == ERROR_NONE) {
            player->owns_renderer = TRUE;
        } else {
            renderer_destroy(player->renderer);
            player->renderer = NULL;
        }
    }

    return player;
}

// Set the renderer (optional; allows sharing/overriding)
void gif_player_set_renderer(GifPlayer *player, ImageRenderer *renderer) {
    if (player) {
        // If we had an internal renderer and we're replacing it, we should arguably destroy the old one
        // IF we knew we owned it. For simplicity, let's assume this is called right after new() if at all.
        if (player->renderer && player->renderer != renderer && player->owns_renderer) {
            renderer_destroy(player->renderer);
        }
        player->renderer = renderer;
        player->terminal_valid = FALSE;
        player->owns_renderer = FALSE;
    }
}

// Set the render area to avoid overwriting UI
ErrorCode gif_player_set_render_area(GifPlayer *player,
                                gint term_width,
                                gint term_height,
                                gint area_top_row,
                                gint area_height,
                                gint max_width,
                                gint max_height) {
    if (!player) {
        return ERROR_NONE;
    }

    gboolean layout_changed = (player->render_term_width != term_width ||
                               player->render_term_height != term_height ||
                               player->render_area_top_row != area_top_row ||
                               player->render_area_height != area_height ||
                               player->render_max_width != max_width ||
                               player->render_max_height != max_height);

    player->render_term_width = term_width;
    player->render_term_height = term_height;
    player->render_area_top_row = area_top_row;
    player->render_area_height = area_height;
    player->render_max_width = max_width;
    player->render_max_height = max_height;
    player->render_layout_valid = (area_top_row > 0 && area_height > 0 && max_width > 0 && max_height > 0);
    if (layout_changed) {
        player->terminal_valid = FALSE;
        gboolean restart_native = player->kitty_animation_prepared && player->is_playing;
        gif_player_snapshot_native(player);
        gboolean preserve_native_timeline = player->resume_from_current_frame;
        gint64 animation_elapsed_ms = player->kitty_animation_elapsed_ms;
        gint animation_delay_ms = player->kitty_animation_current_delay_ms;
        gboolean cleanup_ok = gif_player_reset_kitty_animation(player, TRUE);
        if (preserve_native_timeline) {
            player->kitty_animation_elapsed_ms = animation_elapsed_ms;
            player->kitty_animation_current_delay_ms = animation_delay_ms;
        }
        player->fixed_frame_valid = FALSE;
        player->last_frame_top_row = 0;
        player->last_frame_height = 0;
        gif_player_clear_line_cache(player);
        if (!cleanup_ok) {
            return gif_player_output_failure(player);
        }
        if (restart_native) {
            ErrorCode output_error = ERROR_NONE;
            if (!gif_player_prepare_kitty_animation(player, &output_error) &&
                output_error == ERROR_NONE) {
                output_error = render_current_frame_internal(player);
            }
            if (output_error != ERROR_NONE) {
                gif_player_output_failure(player);
                return output_error;
            }
            if (player->timer_id != 0) {
                g_source_remove(player->timer_id);
            }
            player->timer_id = g_timeout_add(gif_player_next_tick_ms(player),
                                             render_next_frame,
                                             player);
        }
    }
    return ERROR_NONE;
}

// Destroy GIF player
void gif_player_destroy(GifPlayer *player) {
    if (!player) {
        return;
    }

    if (gif_player_stop(player) != ERROR_NONE) {
        gif_player_output_failure(player);
    }
    
    g_free(player->filepath);
    if (player->canvas) {
        chafa_canvas_unref(player->canvas);
    }
    
    if (player->iter) {
        gif_cursor_free(player->iter);
    }
    
    if (player->animation) {
        gif_animation_free(player->animation);
    }
    
    if (player->renderer && player->owns_renderer) {
        renderer_destroy(player->renderer);
    }

    if (player->frame_output)
        g_string_free(player->frame_output, TRUE);
    if (player->last_frame_text)
        g_string_free(player->last_frame_text, TRUE);
    g_ptr_array_free(player->kitty_animation_shm_names, TRUE);

    g_free(player);
}

// Load a GIF file and analyze animation info
ErrorCode gif_player_load(GifPlayer *player, const gchar *filepath) {
    if (!player || !filepath) {
        return ERROR_INVALID_IMAGE;
    }
    
    // Stop any previous playback
    ErrorCode stop_result = gif_player_stop(player);
    if (stop_result != ERROR_NONE) return stop_result;
    
    // Clean up previous resources
    if (player->iter) {
        gif_cursor_free(player->iter);
        player->iter = NULL;
    }
    player->resume_from_current_frame = FALSE;
    if (player->animation) {
        gif_animation_free(player->animation);
        player->animation = NULL;
    }
    g_free(player->filepath);
    player->filepath = NULL;
    player->total_frames = 0;

    GStatBuf file_stat;
    if (g_stat(filepath, &file_stat) != 0) {
        return ERROR_FILE_NOT_FOUND;
    }

    // Share one bounded input between the decoder and frame counter.
    GError *error = NULL;
    gchar *contents = NULL;
    gsize contents_length = 0;
    GInputStream *stream;
    if (S_ISREG(file_stat.st_mode) && file_stat.st_size > 0 &&
        file_stat.st_size <= 64 * 1024 * 1024) {
        if (!g_file_get_contents(filepath, &contents, &contents_length, NULL))
            return ERROR_FILE_NOT_FOUND;
        stream = g_memory_input_stream_new_from_data(contents, contents_length, g_free);
    } else {
        GFile *file = g_file_new_for_path(filepath);
        stream = G_INPUT_STREAM(g_file_read(file, NULL, &error));
        g_object_unref(file);
    }

    if (!stream) {
        if (error) g_error_free(error);
        return ERROR_FILE_NOT_FOUND;
    }

    player->animation = gif_animation_load(stream, (const guint8 *)contents, contents_length);
    if (player->animation) {
        player->total_frames = gif_animation_frames(player->animation);
        if (!player->total_frames && contents)
            player->total_frames =
                gif_player_count_webp_frames((const guint8 *)contents, contents_length);
        player->iter = gif_animation_start(player->animation);
        player->is_animated = gif_animation_is_animated(player->animation);
    }
    g_object_unref(stream);
    if (!player->iter) {
        g_clear_pointer(&player->animation, gif_animation_free);
        player->is_animated = FALSE;
        return ERROR_INVALID_IMAGE;
    }
    player->filepath = g_strdup(filepath);
    player->fixed_frame_valid = FALSE;
    player->last_frame_top_row = 0;
    player->last_frame_height = 0;
    gif_player_clear_line_cache(player);
    return ERROR_NONE;
}

// Helper to render the current frame
static ErrorCode render_current_frame_internal(GifPlayer *player) {
    if (!player || !player->iter || !player->renderer) {
        return ERROR_NONE;
    }
    if (!terminal_output_ready(g_get_monotonic_time())) return ERROR_OUTPUT_IO;

    ErrorCode error = gif_player_prepare_renderer(player);
    if (error != ERROR_NONE)
        return error;

    GdkPixbuf *frame = gif_cursor_frame(player->iter);
    if (!frame) return ERROR_NONE;

    // Get image properties
    gint width = gdk_pixbuf_get_width(frame);
    gint height = gdk_pixbuf_get_height(frame);
    gint rowstride = gdk_pixbuf_get_rowstride(frame);
    gint n_channels = gdk_pixbuf_get_n_channels(frame);
    guchar *pixels = gdk_pixbuf_get_pixels(frame);

    // Render image data with the shared renderer
    GString *result = renderer_render_image_data(player->renderer, pixels, width, height, rowstride, n_channels);

    if (result) {
        gint rendered_w = 0;
        gint rendered_h = 0;
        renderer_get_rendered_dimensions(player->renderer, &rendered_w, &rendered_h);
        gboolean submitted = gif_player_present_rendered_frame(player,
                                          result,
                                          rendered_w,
                                          rendered_h,
                                          renderer_is_graphics_mode(player->renderer));
        g_string_free(result, TRUE);
        if (!submitted) return ERROR_OUTPUT_IO;
    }
    return ERROR_NONE;
}

void gif_player_present_rendered_frame_for_test(GifPlayer *player,
                                                const GString *rendered,
                                                gint rendered_width,
                                                gint rendered_height,
                                                gboolean graphics_mode) {
    gif_player_present_rendered_frame(player,
                                      rendered,
                                      rendered_width,
                                      rendered_height,
                                      graphics_mode);
}

// Timer callback
static gboolean render_next_frame(gpointer user_data) {
    GifPlayer *player = (GifPlayer *)user_data;
    
    if (!player) {
        return G_SOURCE_REMOVE;
    }

    if (!player->is_playing || !player->iter) {
        player->timer_id = 0;
        return G_SOURCE_REMOVE;
    }
    if (!terminal_output_ready(g_get_monotonic_time())) return G_SOURCE_CONTINUE;
    ErrorCode output_error = ERROR_NONE;
    if (terminal_output_take_chunk_error()) goto output_failed;
    if (player->kitty_animation_complete && player->kitty_animation_resume_frame) {
        guint frame = player->kitty_animation_resume_frame;
        if (!gif_player_write_kitty_command(kitty_graphics_build_animation_frame_delay_command(
                player->kitty_animation_id, frame,
                g_array_index(player->kitty_animation_delays, gint, frame - 1)))) goto output_failed;
        player->kitty_animation_resume_frame = 0;
        player->timer_id = 0;
        return G_SOURCE_REMOVE;
    }
    if (player->kitty_animation_upload) {
        if (!gif_player_drain_upload(player)) goto output_failed;
        if (player->kitty_animation_complete) {
            if (!player->kitty_animation_resume_frame) player->timer_id = 0;
            return G_SOURCE_REMOVE;
        }
        player->timer_id = g_timeout_add(1, render_next_frame, player);
        return G_SOURCE_REMOVE;
    }
    
    if (player->kitty_animation_prepared && !player->kitty_animation_complete) {
        player->kitty_animation_elapsed_ms += player->kitty_animation_current_delay_ms;
        gint64 frame_time = player->kitty_animation_elapsed_ms * 1000 + 1;
        gboolean advanced = gif_player_advance_iter(player->kitty_animation_iter, frame_time);
        if (!advanced) {
            player->kitty_animation_unchanged_ticks++;
        } else {
            player->kitty_animation_unchanged_ticks = 0;
        }
        if ((advanced && !gif_player_append_kitty_animation_frame(player, &output_error)) ||
            player->kitty_animation_unchanged_ticks > KITTY_ANIMATION_MAX_UNCHANGED_TICKS) {
            if (!gif_player_reset_kitty_animation(player, TRUE))
                output_error = ERROR_OUTPUT_IO;
            if (output_error != ERROR_NONE) goto output_failed;
            player->kitty_animation_disabled = TRUE;
            if (!player->synthetic_timeline) {
                gif_cursor_free(player->iter);
                player->iter = gif_cursor_new(player->animation, FALSE);
                if (!player->iter) {
                    player->is_playing = FALSE;
                    player->timer_id = 0;
                    return G_SOURCE_REMOVE;
                }
            } else player->kitty_animation_play_started_us = g_get_monotonic_time();
            output_error = render_current_frame_internal(player);
        } else if (player->kitty_animation_complete) {
            if (!player->kitty_animation_resume_frame) player->timer_id = 0;
            return G_SOURCE_REMOVE;
        }
    } else if (!player->kitty_animation_prepared) {
        if (player->synthetic_timeline) {
            gint64 position = player->kitty_animation_play_position_us;
            if (player->kitty_animation_play_started_us)
                position += g_get_monotonic_time() - player->kitty_animation_play_started_us;
            gif_cursor_advance(player->iter, position);
        } else
            gif_cursor_advance(player->iter, -1);
        if (!gif_cursor_frame(player->iter)) {
            player->timer_id = 0;
            gif_player_stop(player);
            return G_SOURCE_REMOVE;
        }
        if (!gif_player_prepare_kitty_animation(player, &output_error) &&
            output_error == ERROR_NONE) {
            output_error = render_current_frame_internal(player);
        }
    }
    if (output_error != ERROR_NONE) goto output_failed;
    
    // Get delay for next frame
    int delay = gif_player_next_tick_ms(player);
    
    // Reschedule timer
    player->timer_id = g_timeout_add(delay, render_next_frame, player);
    
    // Return G_SOURCE_REMOVE because we rescheduled the timer
    return G_SOURCE_REMOVE;

output_failed:
    /* This source is removed by the callback return, not g_source_remove(). */
    player->timer_id = 0;
    gif_player_output_failure(player);
    return G_SOURCE_REMOVE;
}

gboolean gif_player_render_next_frame_for_test(GifPlayer *player) {
    return render_next_frame(player);
}

// Play GIF
ErrorCode gif_player_play(GifPlayer *player) {
    if (!player || !player->is_animated || !player->animation) {
        return ERROR_INVALID_IMAGE;
    }
    
    if (player->is_playing) {
        return ERROR_NONE;
    }
    if (!terminal_output_ready(g_get_monotonic_time()))
        return gif_player_output_failure(player);

    if (!player->kitty_animation_prepared) {
        player->kitty_animation_disabled = FALSE;
    }
    
    // Ensure iterator exists
    if (!player->iter) {
        player->iter = gif_cursor_new(player->animation, FALSE);
        if (!player->iter)
            return ERROR_INVALID_IMAGE;
    }
    
    player->is_playing = TRUE;
    player->fixed_frame_valid = FALSE;
    player->last_frame_top_row = 0;
    player->last_frame_height = 0;
    gif_player_clear_line_cache(player);

    if (player->kitty_animation_prepared && player->kitty_animation_complete) {
        if (gif_player_start_native_playback(player)) {
            return ERROR_NONE;
        }
        return gif_player_output_failure(player);
    }

    if (player->kitty_animation_prepared && !player->kitty_animation_upload) {
        if (!gif_player_write_kitty_command(
                ((gif_player_kitty_uses_direct_transfer() || player->kitty_animation_hidden) ?
                kitty_graphics_build_animation_stop_command(player->kitty_animation_id) :
                kitty_graphics_build_animation_loading_command(player->kitty_animation_id)))) {
            return gif_player_output_failure(player);
        }
    }

    ErrorCode output_error = ERROR_NONE;
    if (!player->kitty_animation_prepared &&
        !gif_player_prepare_kitty_animation(player, &output_error) &&
        output_error == ERROR_NONE) {
        output_error = render_current_frame_internal(player);
    }
    if (output_error != ERROR_NONE) return gif_player_output_failure(player);
    if (!player->kitty_animation_prepared && player->synthetic_timeline)
        player->kitty_animation_play_started_us = g_get_monotonic_time();
    
    // Schedule the next frame
    int delay = gif_player_next_tick_ms(player);
    
    if (player->timer_id != 0) {
        g_source_remove(player->timer_id);
    }
    player->timer_id = g_timeout_add(delay, render_next_frame, player);
    
    return ERROR_NONE;
}

ErrorCode gif_player_refresh_paused_frame(GifPlayer *player) {
    if (!player || !player->iter || player->is_playing) return ERROR_INVALID_ARGS;
    /* No playback source exists while paused: never leave this frame deferred. */
    gint64 elapsed = player->kitty_animation_elapsed_ms;
    gint delay = player->kitty_animation_current_delay_ms;
    if (!gif_player_reset_kitty_animation(player, TRUE)) return gif_player_output_failure(player);
    player->kitty_animation_elapsed_ms = elapsed;
    player->kitty_animation_current_delay_ms = delay;
    return render_current_frame_internal(player);
}

ErrorCode gif_player_prepare_for_redraw(GifPlayer *player) {
    if (!player || !player->is_playing) {
        return ERROR_NONE;
    }

    gif_player_snapshot_native(player);
    gint64 animation_elapsed_ms = player->kitty_animation_elapsed_ms;
    gint animation_delay_ms = player->kitty_animation_current_delay_ms;
    gboolean had_native_animation = player->kitty_animation_prepared;

    player->is_playing = FALSE;
    if (player->timer_id != 0) {
        g_source_remove(player->timer_id);
        player->timer_id = 0;
    }
    gboolean cleanup_ok = gif_player_reset_kitty_animation(player, TRUE);
    if (had_native_animation) {
        player->kitty_animation_elapsed_ms = animation_elapsed_ms;
        player->kitty_animation_current_delay_ms = animation_delay_ms;
    }
    player->resume_from_current_frame = player->iter != NULL;
    gif_player_clear_line_cache(player);
    if (!cleanup_ok) return gif_player_output_failure(player);
    return ERROR_NONE;
}

// Pause playback
ErrorCode gif_player_pause(GifPlayer *player) {
    if (!player) {
        return ERROR_INVALID_IMAGE;
    }
    
    gif_player_snapshot_native(player);
    player->is_playing = FALSE;
    
    if (player->timer_id != 0) {
        g_source_remove(player->timer_id);
        player->timer_id = 0;
    }

    if (player->kitty_animation_prepared && !player->kitty_animation_upload) {
        GString *command = kitty_graphics_build_animation_stop_command(player->kitty_animation_id);
        if (!command) return ERROR_OUTPUT_IO;
        /* Locally paused even on failure; the idempotent native STOP must survive recovery. */
        terminal_output_defer(command->str, TERMINAL_OUTPUT_RESTORE);
        g_string_free(command, TRUE);
        if (!terminal_output_ready(g_get_monotonic_time()))
            return ERROR_OUTPUT_IO;
    }
    
    return ERROR_NONE;
}

// Stop playback
ErrorCode gif_player_stop(GifPlayer *player) {
    if (!player) {
        return ERROR_INVALID_IMAGE;
    }
    
    player->is_playing = FALSE;
    player->kitty_animation_play_started_us = 0;
    player->kitty_animation_play_position_us = 0;
    player->synthetic_timeline = FALSE;
    player->resume_from_current_frame = FALSE;
    
    if (player->timer_id != 0) {
        g_source_remove(player->timer_id);
        player->timer_id = 0;
    }

    if (player->iter) {
        gif_cursor_free(player->iter);
        player->iter = NULL;
    }

    gboolean cleanup_ok = gif_player_reset_kitty_animation(player, TRUE);
    player->kitty_animation_disabled = FALSE;

    gif_player_clear_line_cache(player);
    
    // Reset iterator if needed to return to start
    // Next play or load will handle iterator reset
    
    return cleanup_ok ? ERROR_NONE : ERROR_OUTPUT_IO;
}

// Check if playing
gboolean gif_player_is_playing(const GifPlayer *player) {
    return player && player->is_playing;
}

// Check if animated GIF
gboolean gif_player_is_animated(const GifPlayer *player) {
    return player && player->is_animated;
}

gboolean gif_player_is_loaded_file(const GifPlayer *player, const gchar *filepath) {
    return player && filepath && player->filepath &&
           g_strcmp0(player->filepath, filepath) == 0;
}

void gif_player_set_color_enhance(GifPlayer *player, ColorEnhanceMode color_enhance) {
    if (!player || !player->renderer) {
        return;
    }
    player->renderer->config.profile.color_enhance = color_enhance;
}

// Update terminal size for the internal renderer
ErrorCode gif_player_update_terminal_size(GifPlayer *player) {
    if (!player || !player->renderer) {
        return ERROR_INVALID_IMAGE;
    }
    ErrorCode error = renderer_update_terminal_size(player->renderer);
    player->terminal_valid = error == ERROR_NONE;
    player->terminal_protocol = player->renderer->config.profile.protocol;
    gif_player_clear_line_cache(player);
    return error;
}
