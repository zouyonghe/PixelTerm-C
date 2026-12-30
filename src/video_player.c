#include "video_player.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/log.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
#include <libavutil/time.h>
#include <libswscale/swscale.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "kitty_graphics.h"
#include "media_buffer.h"
#include "process_env.h"
#include "terminal_output.h"
#include "video_audio.h"
#include "video_player_clock_internal.h"
#include "video_player_debug_internal.h"
#include "video_player_decode_internal.h"
#include "video_player_layout_internal.h"
#include "video_player_playback_internal.h"
#include "video_player_queue_internal.h"
#include "video_player_seek_internal.h"

static gboolean video_player_render_frame(VideoPlayer *player, ErrorCode *output_error);
static gint video_player_live_instances = 0;
static RendererConfig video_player_render_worker_config(VideoPlayer *player);

static ErrorCode video_player_report_output_failure(void) {
    fprintf(stderr, "Video playback failed: %s\n", error_code_to_string(ERROR_OUTPUT_IO));
    return ERROR_OUTPUT_IO;
}

static gboolean video_player_clear_direct_kitty_image(VideoPlayer *player, gboolean release) {
    if (!player->kitty_direct_image_id || (!release && !player->kitty_direct_image_present)) {
        return TRUE;
    }
    if (release) {
        /* Separate ONCE entries: an ambiguous write retires only that ID. The queue
         * retains unattempted releases even if the player is destroyed. */
        kitty_graphics_defer_image_delete(player->kitty_back_image_id);
        kitty_graphics_defer_image_delete(player->kitty_direct_image_id);
        gboolean deleted = terminal_output_flush();
        if (!deleted) {
            terminal_output_flush();
            video_player_report_output_failure();
        }
        player->kitty_back_image_id = 0;
        player->kitty_back_visible = FALSE;
        player->ssh_video_pixels = 0;
        player->kitty_direct_image_id = 0;
        player->kitty_direct_image_present = FALSE;
        return deleted;
    }
    /* Keep the allocated IDs reserved while workers can still refer to them. */
    GString *command = g_string_new("\033\\");
    g_string_append_printf(command, "\033_Ga=d,d=i,i=%u,q=2\033\\", player->kitty_direct_image_id);
    if (player->kitty_back_image_id)
        g_string_append_printf(command, "\033_Ga=d,d=i,i=%u,q=2\033\\",
                               player->kitty_back_image_id);
    gboolean deleted = terminal_output_write(command->str, command->len);
    g_string_free(command, TRUE);
    if (deleted)
        player->kitty_direct_image_present = FALSE;
    return deleted;
}

static gboolean video_player_unadjusted_kitty(const RendererConfig *config) {
    return config->profile.protocol == RENDER_PROTOCOL_KITTY && config->profile.gamma == 1.0 &&
           config->profile.color_enhance == COLOR_ENHANCE_OFF;
}

static gboolean video_player_can_use_direct_kitty(const RendererConfig *config) {
    return video_player_unadjusted_kitty(config) && config->preserve_aspect_ratio &&
           !pixelterm_getenv("TMUX") && !pixelterm_getenv("STY");
}

static gboolean video_player_prepare_direct_kitty_image(VideoPlayer *player) {
    if (!terminal_output_flush()) return FALSE;
    if (player->kitty_direct_image_id)
        return TRUE;
    RendererConfig config = video_player_render_worker_config(player);
    if (player->kitty_shm_enabled ? video_player_unadjusted_kitty(&config)
                                  : player->kitty_transfer != KITTY_TRANSFER_SHM &&
                                        video_player_can_use_direct_kitty(&config)) {
        clearerr(stdout);
        if (!player->kitty_shm_enabled && pixelterm_is_ssh()) {
            gboolean io_error;
            for (int attempt = 0; attempt < 2 && !player->kitty_direct_image_id; attempt++) {
                player->kitty_direct_image_id = kitty_graphics_allocate_image_id_checked(&io_error);
                if (io_error || ferror(stdout))
                    return FALSE;
            }
            if (!player->kitty_direct_image_id)
                return TRUE;
            player->ssh_video_pixels = 96 * 54;
            player->ssh_fast_writes = 0;
            guint32 back = kitty_graphics_allocate_image_id_checked(&io_error);
            if (io_error)
                return FALSE;
            if (back != player->kitty_direct_image_id)
                player->kitty_back_image_id = back;
        } else {
            player->kitty_direct_image_id = kitty_graphics_allocate_image_id();
        }
    }
    return !ferror(stdout);
}

static int video_player_interrupt_callback(void *opaque) {
    return video_player_io_should_interrupt((VideoPlayer *)opaque) ? 1 : 0;
}

static gboolean video_player_has_renderer(VideoPlayer *player);
static ErrorCode video_player_seek_to_ms(VideoPlayer *player, gint64 target_ms);
static gboolean video_player_has_tail_work_locked(VideoPlayer *player);
static gboolean video_player_finalize_pending_eof_if_drained(VideoPlayer *player);
static void video_player_render_work_finished(VideoPlayer *player, DecodedFrame *decoded);
static void video_player_handle_terminal_eof(VideoPlayer *player);
static void video_player_handle_worker_eof(VideoPlayer *player);
static void video_player_stop_worker(VideoPlayer *player);
static void video_player_stop_worker_internal(VideoPlayer *player, gboolean clear_queues);
static ErrorCode video_player_resume_playback_loop(VideoPlayer *player);
static gboolean video_player_tick(gpointer user_data);
static void video_player_start_worker(VideoPlayer *player);
gint64 video_player_current_position_ms_for_test(VideoPlayer *player) {
    return video_player_current_position_ms(player);
}

gint64 video_player_seek_target_ms_for_test(VideoPlayer *player, gint64 delta_ms, gint64 duration_ms) {
    return video_player_seek_target_ms(video_player_current_position_ms(player), delta_ms, duration_ms);
}

static gboolean video_player_has_tail_work_locked(VideoPlayer *player) {
    if (!player) {
        return FALSE;
    }

    return (player->frame_queue && !g_queue_is_empty(player->frame_queue)) ||
           (player->decode_queue && !g_queue_is_empty(player->decode_queue)) ||
           player->render_in_flight > 0;
}

/* Main-context only: dequeued frames remain live until terminal submission returns. */
static gboolean video_player_finalize_pending_eof_if_drained(VideoPlayer *player) {
    if (!player) {
        return FALSE;
    }

    gboolean should_finalize = FALSE;
    g_mutex_lock(&player->queue_mutex);
    gboolean has_tail_work = video_player_has_tail_work_locked(player);
    g_mutex_lock(&player->state_mutex);
    should_finalize = player->eof_pending && !player->eof_ended && !has_tail_work;
    gint64 end_ms = player->media_end_ms == G_MININT64 ? G_MAXINT64 : player->media_end_ms;
    g_mutex_unlock(&player->state_mutex);
    g_mutex_unlock(&player->queue_mutex);

    if (!should_finalize) {
        return FALSE;
    }

    /* The last frame's PTS marks its start. Let the audio timer drain until the media ends. */
    gint64 now_ms;
    if (player->audio && video_player_get_target_pts_ms(player, &now_ms) && now_ms < end_ms)
        return FALSE;

    video_player_handle_terminal_eof(player);
    return TRUE;
}

static void video_player_render_work_finished(VideoPlayer *player, DecodedFrame *decoded) {
    if (!player) {
        return;
    }

    if (decoded && decoded->source)
        av_frame_free(&decoded->source);
    g_mutex_lock(&player->queue_mutex);
    for (guint i = 0; decoded && i < G_N_ELEMENTS(player->spare_frames); i++) {
        if (!player->spare_frames[i]) {
            player->spare_frames[i] = decoded;
            decoded = NULL;
        }
    }
    if (player->render_in_flight > 0) {
        player->render_in_flight--;
    }
    g_mutex_unlock(&player->queue_mutex);
    decoded_frame_destroy(decoded);
}

static gboolean video_player_tick_dispatch(GSource *source, GSourceFunc callback, gpointer data) {
    (void)source;
    return callback(data);
}

static GSourceFuncs video_player_tick_source_funcs = {.dispatch = video_player_tick_dispatch};

static GSource *video_player_tick_source_locked(VideoPlayer *player) {
    GSource *source = player->timer_id ? g_main_context_find_source_by_id(NULL, player->timer_id) : NULL;
    return source && g_strcmp0(g_source_get_name(source), "pixelterm-video-tick") == 0 ? source : NULL;
}

/* state_mutex held; keep deadlines on the original monotonic PTS clock. */
static gint64 video_player_tick_deadline_locked(VideoPlayer *player, const VideoFrame *head, gint64 now) {
    if (!player->clock_started) return now + 5000;
    if (!head) {
        gint delay = player->last_present_us > 0 ? 5 :
            player->frame_delay_ms <= 0 ? 10 : MAX(player->frame_delay_ms, 5);
        return now + (gint64)delay * 1000;
    }
    if (head->pts_ms <= player->clock_start_pts_ms) return now + 1000;
    guint64 delta = (guint64)head->pts_ms - (guint64)player->clock_start_pts_ms;
    gint64 origin = MAX(player->clock_start_us, 0);
    gint64 deadline = delta > (guint64)(G_MAXINT64 - origin) / 1000 ? G_MAXINT64 :
        origin + (gint64)delta * 1000;
    return MAX(deadline, now + 1000);
}

/* queue_mutex held; producers only pull an existing deadline forward. */
void video_player_wake_tick_locked(VideoPlayer *player) {
    g_mutex_lock(&player->state_mutex);
    GSource *source = video_player_tick_source_locked(player);
    if (source && player->is_playing && !player->eof_ended) {
        gint64 deadline = video_player_tick_deadline_locked(player, g_queue_peek_head(player->frame_queue),
                                                            g_get_monotonic_time());
        if (deadline < g_source_get_ready_time(source)) g_source_set_ready_time(source, deadline);
    }
    g_mutex_unlock(&player->state_mutex);
}

static gboolean video_player_schedule_tick(VideoPlayer *player) {
    if (!player) {
        return FALSE;
    }

    g_mutex_lock(&player->state_mutex);
    gboolean is_playing = player->is_playing;
    g_mutex_unlock(&player->state_mutex);
    /* video_player_has_renderer() takes render_mutex; keep renderer reads
     * centralized so detach cannot race with tick scheduling. */
    if (!is_playing || !video_player_has_renderer(player)) {
        return FALSE;
    }

    g_mutex_lock(&player->queue_mutex);
    g_mutex_lock(&player->state_mutex);
    if (!player->is_playing || player->eof_ended) {
        g_mutex_unlock(&player->state_mutex);
        g_mutex_unlock(&player->queue_mutex);
        return FALSE;
    }
    gint64 now = g_get_monotonic_time();
    gint64 deadline = video_player_tick_deadline_locked(player, g_queue_peek_head(player->frame_queue), now);
    GSource *source = video_player_tick_source_locked(player);
    guint old_timer_id = 0;
    if (source) {
        g_source_set_ready_time(source, deadline);
    } else {
        old_timer_id = player->timer_id;
        source = g_source_new(&video_player_tick_source_funcs, sizeof(GSource));
        g_source_set_name(source, "pixelterm-video-tick");
        g_source_set_callback(source, video_player_tick, player, NULL);
        g_source_set_ready_time(source, deadline);
        player->timer_id = g_source_attach(source, NULL);
        g_source_unref(source);
    }
    g_mutex_unlock(&player->state_mutex);
    g_mutex_unlock(&player->queue_mutex);
    if (old_timer_id) g_source_remove(old_timer_id);
    video_player_debug_log(player, "tick-reschedule", (deadline - now) / 1000, 0, 0, 0);
    return TRUE;
}

G_GNUC_INTERNAL void video_player_schedule_tick_for_test(VideoPlayer *player) {
    video_player_schedule_tick(player);
}

G_GNUC_INTERNAL void video_player_start_worker_for_test(VideoPlayer *player) {
    video_player_start_worker(player);
}

static void video_frame_mark_kitty_shm_submitted(VideoFrame *frame) {
    if (frame && frame->kitty_shm_name) {
        /* Kitty t=s transfers hand unlink ownership to the terminal after the
         * escape sequence is fully written and flushed. Unlinking here can
         * race the terminal's shm_open(); unsubmitted frames are still cleaned
         * up in video_frame_destroy(). */
        g_clear_pointer(&frame->kitty_shm_name, g_free);
    }
}

static void video_player_handle_terminal_eof(VideoPlayer *player) {
    if (!player) {
        return;
    }

    video_player_generation_bump(player);
    video_player_queue_clear(player);

    video_player_decode_queue_clear(player);

    g_mutex_lock(&player->queue_mutex);
    player->render_in_flight = 0;
    g_mutex_unlock(&player->queue_mutex);

    guint timer_id = 0;
    g_mutex_lock(&player->state_mutex);
    player->is_playing = FALSE;
    timer_id = player->timer_id;
    player->timer_id = 0;
    if (player->last_presented_pts_ms != G_MININT64) {
        player->fallback_pts_ms = player->last_presented_pts_ms;
    }
    player->smooth_last_pts_ms = 0;
    player->smooth_pts_ms = 0;
    player->smooth_valid = FALSE;
    player->rewind_needs_resync = FALSE;
    player->eof_pending = FALSE;
    player->eof_ended = TRUE;
    player->draining = FALSE;
    g_mutex_unlock(&player->state_mutex);

    if (timer_id != 0) {
        g_source_remove(timer_id);
    }
    video_audio_stop(player);
    video_player_debug_log(player, "worker-eof-stop", 0, 0, 0, 0);
}

static void video_player_handle_worker_eof(VideoPlayer *player) {
    if (!player) {
        return;
    }

    g_mutex_lock(&player->state_mutex);
    player->eof_pending = TRUE;
    player->draining = FALSE;
    g_mutex_unlock(&player->state_mutex);
}

void video_player_handle_eof_for_test(VideoPlayer *player) {
    video_player_handle_worker_eof(player);
}

gboolean video_player_finalize_pending_eof_for_test(VideoPlayer *player) {
    return video_player_finalize_pending_eof_if_drained(player);
}

void video_player_handle_terminal_eof_for_test(VideoPlayer *player) {
    video_player_handle_terminal_eof(player);
}

gboolean video_player_render_frame_for_test(VideoPlayer *player) {
    return video_player_render_frame(player, NULL);
}

void video_player_render_work_finished_for_test(VideoPlayer *player) {
    video_player_render_work_finished(player, NULL);
}

static gboolean video_player_should_stop(VideoPlayer *player) {
    if (!player) {
        return TRUE;
    }
    return g_atomic_int_get(&player->worker_stop);
}

static void video_player_clear_text_cache(VideoPlayer *player) {
    video_player_clear_line_cache(player);
    if (player->last_frame_text) g_string_free(player->last_frame_text, TRUE);
    player->last_frame_text = NULL;
    player->last_frame_pad = 0;
}

/* Reset all decode + layout + timing state at once.
 * - Clears the line cache (layout module)
 * - Releases all FFmpeg decode resources (decode module)
 * - Resets the playback timing/state. */
static void video_player_reset_media_state(VideoPlayer *player) {
    if (!player) {
        return;
    }
    video_player_clear_text_cache(player);
    video_player_clear_decode(player);
    video_player_reset_timing_state(player);
    g_mutex_lock(&player->state_mutex);
    player->has_audio = FALSE;
    player->at_media_origin = TRUE;
    player->paused_pts_ms = G_MININT64;
    player->preroll_until_ms = G_MININT64;
    player->media_end_ms = G_MININT64;
    g_mutex_unlock(&player->state_mutex);
}

VideoPlayer *video_player_new(const RenderProfile *profile) {
    if (!profile) {
        return NULL;
    }
    VideoPlayer *player = g_new0(VideoPlayer, 1);
    if (!player) {
        return NULL;
    }

    atomic_init(&player->preview_deadline_us, 0);
    player->is_playing = FALSE;
    player->has_video = FALSE;
    player->at_media_origin = TRUE;
    player->paused_pts_ms = G_MININT64;
    player->preroll_until_ms = G_MININT64;
    player->media_end_ms = G_MININT64;
    player->volume_percent = 100;
    player->draining = FALSE;
    player->eof_ended = FALSE;
    player->frame_delay_ms = 33;
    player->time_base_num = 0;
    player->time_base_den = 0;
    player->clock_start_us = 0;
    player->clock_start_pts_ms = 0;
    player->fallback_pts_ms = 0;
    player->clock_started = FALSE;
    player->rewind_needs_resync = FALSE;
    player->smooth_last_pts_ms = 0;
    player->smooth_pts_ms = 0;
    player->smooth_valid = FALSE;
    player->timer_id = 0;
    player->filepath = NULL;
    player->max_queue_size = VIDEO_PLAYER_QUEUE_DEPTH_SMALL_SIZE;
    player->playback_generation = 1;
    player->render_layout_generation = 1;
    player->renderer = renderer_create();
    player->owns_renderer = FALSE;
    g_mutex_init(&player->render_mutex);
    g_mutex_init(&player->state_mutex);
    g_mutex_init(&player->queue_mutex);
    g_cond_init(&player->frame_queue_has_space);
    g_cond_init(&player->decode_idle_stop);
    g_cond_init(&player->decode_queue_has_space);
    g_cond_init(&player->decode_queue_has_items);
    player->frame_queue = g_queue_new();
    player->decode_queue = g_queue_new();
    player->render_in_flight = 0;
    player->worker_thread = NULL;
    player->render_workers[0] = NULL;
    player->render_workers[1] = NULL;
    g_atomic_int_set(&player->worker_stop, FALSE);
    player->render_workers_started = FALSE;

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
    player->last_frame_lines = NULL;
    player->io_avg_ms = 0.0;
    player->io_avg_valid = FALSE;
    player->last_present_us = 0;
    player->last_presented_pts_ms = G_MININT64;
    player->present_fps = 0.0;
    player->present_fps_valid = FALSE;
    player->show_stats = FALSE;
    player->video_fps = CLAMP(profile->video_fps, 0, RENDER_PROFILE_MAX_VIDEO_FPS);
    player->color_enhance = profile->color_enhance;
    player->kitty_transfer = profile->kitty_transfer;
    player->kitty_shm_enabled = kitty_graphics_should_use_shm(profile->kitty_transfer);

    if (player->renderer) {
        RendererConfig config = {.max_width = 80,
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

    g_atomic_int_inc(&video_player_live_instances);

    return player;
}

ErrorCode video_player_set_renderer(VideoPlayer *player, ImageRenderer *renderer) {
    if (!player) {
        return ERROR_INVALID_IMAGE;
    }

    g_mutex_lock(&player->render_mutex);
    gboolean replacing_renderer = (player->renderer && player->renderer != renderer) ||
        player->worker_thread || player->render_workers_started;
    gboolean same_renderer = player->renderer == renderer && renderer != NULL;
    g_mutex_unlock(&player->render_mutex);
    /* Replacing with NULL detaches the renderer, so playback must stop now;
     * a later reattach is inert until callers explicitly start playback again.
     * Replacing with a renderer pauses workers during the swap and resumes. */
    gboolean was_playing = replacing_renderer && video_player_is_playing(player);
    guint timer_id = 0;
    if (replacing_renderer) {
        if (!renderer && was_playing) {
            video_player_generation_bump(player);
            g_mutex_lock(&player->state_mutex);
            player->is_playing = FALSE;
            timer_id = player->timer_id;
            player->timer_id = 0;
            g_mutex_unlock(&player->state_mutex);
        }
        video_player_stop_worker(player);
    }
    /* Clear any existing timer before restarting playback to avoid duplicate ticks. */
    if (was_playing) {
        g_mutex_lock(&player->state_mutex);
        if (player->timer_id != 0 && timer_id == 0) {
            timer_id = player->timer_id;
            player->timer_id = 0;
        }
        g_mutex_unlock(&player->state_mutex);
    }
    if (timer_id != 0) {
        g_source_remove(timer_id);
    }

    gboolean next_is_kitty =
        renderer &&
        (renderer->config.profile.protocol == RENDER_PROTOCOL_KITTY ||
         (renderer->config.profile.protocol == RENDER_PROTOCOL_AUTO && renderer->canvas_config &&
          chafa_canvas_config_get_pixel_mode(renderer->canvas_config) == CHAFA_PIXEL_MODE_KITTY));
    if (!next_is_kitty && !video_player_clear_direct_kitty_image(player, TRUE)) {
        video_player_pause(player);
        return ERROR_OUTPUT_IO;
    }
    g_mutex_lock(&player->render_mutex);
    /* Same-renderer replacement while workers are active: preserve owns_renderer to avoid leak. */
    if (player->renderer && player->renderer != renderer && player->owns_renderer) {
        renderer_destroy(player->renderer);
    }
    player->renderer = renderer;
    if (!same_renderer) {
        player->owns_renderer = FALSE;
    }
    g_mutex_unlock(&player->render_mutex);

    if (renderer && was_playing) {
        return video_player_resume_playback_loop(player);
    }
    return ERROR_NONE;
}

void video_player_set_render_area(VideoPlayer *player,
                                  gint term_width,
                                  gint term_height,
                                  gint area_top_row,
                                  gint area_height,
                                  gint max_width,
                                  gint max_height) {
    if (!player) {
        return;
    }

    g_mutex_lock(&player->state_mutex);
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
        player->fixed_frame_valid = FALSE;
        player->visible_frame_width = 0;
        /* Layout describes future output; retain delivered/uncertain coverage until clear. */
        video_player_generation_bump(player);
        player->render_layout_generation++;
        video_player_clear_text_cache(player);
    }
    g_mutex_unlock(&player->state_mutex);
    if (layout_changed) {
        /* A full queue can become obsolete without a consumer taking a frame. */
        g_mutex_lock(&player->queue_mutex);
        g_cond_broadcast(&player->frame_queue_has_space);
        g_mutex_unlock(&player->queue_mutex);
    }
}

void video_player_set_show_stats(VideoPlayer *player, gboolean show_stats) {
    if (!player) {
        return;
    }

    g_mutex_lock(&player->state_mutex);
    player->show_stats = show_stats;
    g_mutex_unlock(&player->state_mutex);
}

void video_player_set_color_enhance(VideoPlayer *player, ColorEnhanceMode color_enhance) {
    if (!player) {
        return;
    }

    g_mutex_lock(&player->render_mutex);
    if (player->color_enhance == color_enhance &&
        (!player->renderer || player->renderer->config.profile.color_enhance == color_enhance)) {
        g_mutex_unlock(&player->render_mutex);
        return;
    }
    player->color_enhance = color_enhance;
    if (player->renderer) {
        player->renderer->config.profile.color_enhance = color_enhance;
    }
    /* Notify render workers to refresh their private renderer configuration. */
    g_mutex_lock(&player->state_mutex);
    video_player_generation_bump(player);
    player->render_layout_generation++;
    g_mutex_unlock(&player->state_mutex);
    g_mutex_unlock(&player->render_mutex);

    g_mutex_lock(&player->queue_mutex);
    g_cond_broadcast(&player->frame_queue_has_space);
    g_mutex_unlock(&player->queue_mutex);
}

static gboolean protocol_cycle_needs_redraw(const ImageRenderer *renderer) {
    if (!renderer) return FALSE;
    const RendererConfig *config = &renderer->config;
    gboolean was_text =
        config->profile.protocol == RENDER_PROTOCOL_TEXT || !renderer->canvas_config ||
        chafa_canvas_config_get_pixel_mode(renderer->canvas_config) == CHAFA_PIXEL_MODE_SYMBOLS;
    return was_text || config->profile.protocol == RENDER_PROTOCOL_KITTY;
}

static RenderProtocol video_player_next_protocol(RenderProtocol protocol) {
    switch (protocol) {
    case RENDER_PROTOCOL_TEXT:
        return RENDER_PROTOCOL_SIXEL;
    case RENDER_PROTOCOL_SIXEL:
        return RENDER_PROTOCOL_ITERM2;
    case RENDER_PROTOCOL_ITERM2:
        return RENDER_PROTOCOL_KITTY;
    case RENDER_PROTOCOL_KITTY:
        return RENDER_PROTOCOL_TEXT;
    case RENDER_PROTOCOL_AUTO:
    default:
        return RENDER_PROTOCOL_SIXEL;
    }
}

gboolean video_player_protocol_cycle_needs_redraw(VideoPlayer *player) {
    if (!player) return FALSE;
    g_mutex_lock(&player->render_mutex);
    gboolean redraw = protocol_cycle_needs_redraw(player->renderer);
    g_mutex_unlock(&player->render_mutex);
    return redraw;
}

ErrorCode video_player_cycle_protocol_checked(VideoPlayer *player, gboolean *needs_redraw) {
    if (needs_redraw) *needs_redraw = FALSE;
    if (!player) {
        return ERROR_INVALID_IMAGE;
    }

    gboolean was_playing = video_player_is_playing(player);
    /* Join old workers before changing configuration; queued old-protocol frames are discarded. */
    guint timer_id = 0;
    if (was_playing) {
        g_mutex_lock(&player->state_mutex);
        timer_id = player->timer_id;
        player->timer_id = 0;
        g_mutex_unlock(&player->state_mutex);
    }
    video_player_stop_worker(player);
    if (timer_id != 0) {
        g_source_remove(timer_id);
    }
    g_mutex_lock(&player->render_mutex);
    ImageRenderer *renderer = player->renderer;
    if (!renderer) {
        g_mutex_unlock(&player->render_mutex);
        return ERROR_NONE;
    }

    RenderProtocol protocol = renderer->config.profile.protocol;
    gboolean redraw = protocol_cycle_needs_redraw(renderer);
    gboolean next_kitty = protocol == RENDER_PROTOCOL_ITERM2;
    if (!next_kitty && !video_player_clear_direct_kitty_image(player, TRUE)) {
        g_mutex_unlock(&player->render_mutex);
        video_player_pause(player);
        return ERROR_OUTPUT_IO;
    }

    renderer->config.profile.protocol = video_player_next_protocol(protocol);

    renderer_update_terminal_size(renderer);
    g_mutex_lock(&player->state_mutex);
    player->render_layout_generation++;
    video_player_generation_bump(player);
    g_mutex_unlock(&player->state_mutex);
    g_mutex_unlock(&player->render_mutex);

    /* Re-render when entering graphics mode or when leaving it so stale
     * graphics placements do not remain behind the next text frame. */
    if (needs_redraw) *needs_redraw = redraw;

    if (was_playing) {
        ErrorCode error = video_player_resume_playback_loop(player);
        if (error != ERROR_NONE) return error;
    }

    return ERROR_NONE;
}

gboolean video_player_cycle_protocol(VideoPlayer *player) {
    gboolean redraw = FALSE;
    return video_player_cycle_protocol_checked(player, &redraw) == ERROR_NONE && redraw;
}

gboolean video_player_get_last_frame_bounds(VideoPlayer *player,
                                             gint *top_row,
                                             gint *height) {
    if (top_row) {
        *top_row = 0;
    }
    if (height) {
        *height = 0;
    }
    if (!player) {
        return FALSE;
    }

    g_mutex_lock(&player->state_mutex);
    gint snapshot_top = player->last_frame_top_row;
    gint snapshot_height = player->last_frame_height;
    g_mutex_unlock(&player->state_mutex);

    if (snapshot_top <= 0 || snapshot_height <= 0) {
        return FALSE;
    }
    if (top_row) {
        *top_row = snapshot_top;
    }
    if (height) {
        *height = snapshot_height;
    }
    return TRUE;
}

gchar *video_player_dup_cached_line_at_row(VideoPlayer *player, gint terminal_row) {
    if (!player || terminal_row < 1) {
        return NULL;
    }

    gchar *line_copy = NULL;
    g_mutex_lock(&player->state_mutex);
    gint line_index = terminal_row - player->last_frame_top_row;
    if (player->last_frame_lines && line_index >= 0 &&
        line_index < (gint)player->last_frame_lines->len) {
        const gchar *line = g_ptr_array_index(player->last_frame_lines, line_index);
        line_copy = g_strdup_printf("%*s%s", player->last_frame_pad, "", line);
    }
    g_mutex_unlock(&player->state_mutex);
    return line_copy;
}

ErrorCode video_player_clear_render_area(VideoPlayer *player) {
    if (!player) {
        return ERROR_INVALID_IMAGE;
    }

    gint area_top = 0;
    gint area_height = 0;
    gint term_h = 0;
    gint last_top = 0;
    gint last_height = 0;
    gboolean layout_valid = FALSE;

    g_mutex_lock(&player->state_mutex);
    area_top = player->render_area_top_row;
    area_height = player->render_area_height;
    term_h = player->render_term_height;
    last_top = player->last_frame_top_row;
    last_height = player->last_frame_height;
    layout_valid = player->render_layout_valid;
    g_mutex_unlock(&player->state_mutex);

    gint clear_top = 0;
    gint clear_height = 0;
    if (layout_valid && area_top > 0 && area_height > 0) {
        clear_top = area_top;
        clear_height = area_height;
    }
    if (last_top > 0 && last_height > 0) {
        /* The app owns one contiguous media canvas, including gaps between frames. */
        gint bottom = MAX(clear_top + clear_height, last_top + last_height);
        clear_top = clear_top > 0 ? MIN(clear_top, last_top) : last_top;
        clear_height = bottom - clear_top;
    }

    if (clear_top <= 0 || clear_height <= 0) {
        return ERROR_NONE;
    }

    gint bottom = clear_top + clear_height - 1;
    if (term_h > 0 && bottom > term_h) {
        bottom = term_h;
    }

    GString *clear = g_string_new(NULL);
    for (gint row = clear_top; row <= bottom; row++) {
        g_string_append_printf(clear, "\033[%d;1H\033[2K", row);
    }
    gboolean cleared = terminal_output_write(clear->str, clear->len);
    g_string_free(clear, TRUE);
    /* A failed submission may already have erased some or all cached rows. */
    g_mutex_lock(&player->state_mutex);
    video_player_clear_text_cache(player);
    if (cleared) {
        player->last_frame_top_row = 0;
        player->last_frame_height = 0;
    }
    player->visible_frame_width = 0;
    g_mutex_unlock(&player->state_mutex);
    return cleared ? ERROR_NONE : ERROR_OUTPUT_IO;
}

static gboolean video_player_render_frame(VideoPlayer *player, ErrorCode *output_error);
static gpointer video_player_worker_thread(gpointer user_data);
static gpointer video_player_render_worker_thread(gpointer user_data);
/* ───── Renderer presence (core concern) ───── */

static gboolean video_player_has_renderer(VideoPlayer *player) {
    if (!player) {
        return FALSE;
    }
    g_mutex_lock(&player->render_mutex);
    gboolean has_renderer = player->renderer != NULL;
    g_mutex_unlock(&player->render_mutex);
    return has_renderer;
}

static void video_player_start_worker(VideoPlayer *player) {
    if (!player || !video_player_has_renderer(player)) {
        return;
    }

    if (player->worker_thread || player->render_workers_started) {
        if (!g_atomic_int_get(&player->worker_stop)) {
            return;
        }
        video_player_stop_worker_internal(player, TRUE);
    }

    g_atomic_int_set(&player->worker_stop, FALSE);
    video_player_set_draining(player, FALSE);
    player->worker_thread = g_thread_new("video-decode", video_player_worker_thread, player);
    if (!player->render_workers_started) {
        player->render_workers[0] = g_thread_new("video-render-0", video_player_render_worker_thread, player);
        player->render_workers[1] = g_thread_new("video-render-1", video_player_render_worker_thread, player);
        player->render_workers_started = TRUE;
    }
}

typedef struct {
    guint generation;
    gboolean valid;
    gint cols, rows;
} VideoRenderLayout;

static RendererConfig video_player_render_worker_config_snapshot(VideoPlayer *player,
                                                                 VideoRenderLayout *layout) {
    RendererConfig config = {.max_width = 80,
                             .max_height = 24,
                             .preserve_aspect_ratio = TRUE,
                             .color_space = CHAFA_COLOR_SPACE_RGB,
                             .profile =
                                 {
                                     .protocol = RENDER_PROTOCOL_TEXT,
                                     .work_factor = 4,
                                     .text_symbol_mode = TEXT_SYMBOL_MODE_AUTO,
                                     .gamma = 1.0,
                                     .color_enhance = COLOR_ENHANCE_OFF,
                                 },
                             .dither_mode = CHAFA_DITHER_MODE_NONE,
                             .color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE,
                             .optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES};

    if (!player) {
        return config;
    }

    g_mutex_lock(&player->render_mutex);
    if (player->renderer) {
        config = player->renderer->config;
        if (config.profile.protocol == RENDER_PROTOCOL_AUTO && player->renderer->canvas_config &&
            chafa_canvas_config_get_pixel_mode(player->renderer->canvas_config) ==
                CHAFA_PIXEL_MODE_KITTY) {
            config.profile.protocol = RENDER_PROTOCOL_KITTY;
        }
    } else {
        config.profile.color_enhance = player->color_enhance;
    }
    if (layout) {
        g_mutex_lock(&player->state_mutex);
        layout->generation = player->render_layout_generation;
        layout->valid = player->render_layout_valid;
        layout->cols = player->render_max_width;
        layout->rows = player->render_max_height;
        g_mutex_unlock(&player->state_mutex);
    }
    g_mutex_unlock(&player->render_mutex);
    return config;
}

static RendererConfig video_player_render_worker_config(VideoPlayer *player) {
    return video_player_render_worker_config_snapshot(player, NULL);
}

static KittyGraphicsFrame *video_player_render_direct_kitty_frame(
    ImageRenderer *renderer, gint max_pixels, const DecodedFrame *decoded, guint32 image_id,
    struct SwsContext **sws_context, guint8 **rgb_buffer, gsize *rgb_buffer_capacity,
    gint *rendered_width, gint *rendered_height) {
    if (!renderer || !decoded || !sws_context || !rgb_buffer ||
        !rgb_buffer_capacity || !rendered_width || !rendered_height) {
        return NULL;
    }
    if (!renderer->config.preserve_aspect_ratio || renderer->config.profile.gamma != 1.0 ||
        renderer->config.profile.color_enhance != COLOR_ENHANCE_OFF || pixelterm_getenv("TMUX") ||
        pixelterm_getenv("STY") || !decoded->pixels ||
        !video_player_rgba_layout_within_limits(decoded->width, decoded->height, decoded->rowstride,
                                                NULL)) {
        return NULL;
    }
    /* RGB cannot represent alpha; keep the established renderer for such frames. */
    for (gint y = 0; !decoded->known_opaque && y < decoded->height; y++) {
        const guint8 *row = decoded->pixels + (gsize)y * decoded->rowstride;
        for (gint x = 0; x < decoded->width; x++) {
            if (row[(gsize)x * 4 + 3] != 255) return NULL;
        }
    }

    gint cell_width = 0;
    gint cell_height = 0;
    get_terminal_cell_geometry(&cell_width, &cell_height);
    *rendered_width = renderer->config.max_width;
    *rendered_height = renderer->config.max_height;
    chafa_calc_canvas_geometry(decoded->width, decoded->height,
                               rendered_width, rendered_height,
                               get_terminal_cell_aspect_ratio(), TRUE, FALSE);
    if (*rendered_width <= 0 || *rendered_height <= 0) {
        return NULL;
    }

    gint pixel_width = 0, pixel_height = 0;
    kitty_graphics_get_direct_size(decoded->width, decoded->height,
                                    (gint64)*rendered_width * cell_width,
                                    (gint64)*rendered_height * cell_height,
                                    &pixel_width, &pixel_height);
    kitty_graphics_limit_pixels(&pixel_width, &pixel_height, max_pixels);
    if (pixel_width <= 0 || pixel_height <= 0 || pixel_width > G_MAXINT / 3) {
        return NULL;
    }

    gsize required_size = 0;
    if (!g_size_checked_mul(&required_size,
                            (gsize)pixel_width * 3,
                            (gsize)pixel_height)) {
        return NULL;
    }
    if (!g_size_checked_add(&required_size, required_size, AV_INPUT_BUFFER_PADDING_SIZE)) {
        return NULL;
    }
    if (required_size > *rgb_buffer_capacity) {
        guint8 *resized = g_try_realloc(*rgb_buffer, required_size);
        if (!resized) {
            return NULL;
        }
        *rgb_buffer = resized;
        *rgb_buffer_capacity = required_size;
    }

    *sws_context = sws_getCachedContext(*sws_context,
                                        decoded->width,
                                        decoded->height,
                                        AV_PIX_FMT_RGBA,
                                        pixel_width,
                                        pixel_height,
                                        AV_PIX_FMT_RGB24,
                                        SWS_BILINEAR,
                                        NULL,
                                        NULL,
                                        NULL);
    if (!*sws_context) {
        return NULL;
    }

    const uint8_t *source_data[4] = {decoded->pixels, NULL, NULL, NULL};
    gint source_stride[4] = {decoded->rowstride, 0, 0, 0};
    uint8_t *destination_data[4] = {*rgb_buffer, NULL, NULL, NULL};
    gint destination_stride[4] = {pixel_width * 3, 0, 0, 0};
    if (sws_scale(*sws_context,
                  source_data,
                  source_stride,
                  0,
                  decoded->height,
                  destination_data,
                  destination_stride) != pixel_height) {
        return NULL;
    }

    return kitty_graphics_frame_new_direct_rgb(*rgb_buffer,
                                               pixel_width,
                                               pixel_height,
                                               pixel_width * 3,
                                               *rendered_width,
                                               *rendered_height, image_id);
}

RendererConfig video_player_render_worker_config_for_test(VideoPlayer *player) {
    return video_player_render_worker_config(player);
}

GString *video_player_render_direct_kitty_for_test(ImageRenderer *renderer,
                                                  const DecodedFrame *decoded) {
    struct SwsContext *context = NULL;
    guint8 *buffer = NULL;
    gsize capacity = 0;
    gint width = 0, height = 0;
    KittyGraphicsFrame *frame = video_player_render_direct_kitty_frame(
        renderer, 0, decoded, 42, &context, &buffer, &capacity, &width, &height);
    sws_freeContext(context);
    g_free(buffer);
    if (!frame) return NULL;
    GString *command = frame->command;
    frame->command = NULL;
    kitty_graphics_frame_free(frame);
    return command;
}

gboolean video_player_frame_buffer_size_for_test(gint height, gint rowstride, gsize *buffer_size) {
    return video_player_frame_buffer_size(height, rowstride, buffer_size);
}

gboolean video_player_dimensions_within_limits_for_test(gint width, gint height) {
    return video_player_dimensions_within_limits(width, height);
}

gboolean video_player_rgba_layout_within_limits_for_test(gint width,
                                                         gint height,
                                                         gint rowstride,
                                                         gsize *buffer_size) {
    return video_player_rgba_layout_within_limits(width, height, rowstride, buffer_size);
}

static gboolean apply_ssh_text_fallback(VideoPlayer *player, RendererConfig *config) {
    /* A lost reservation reply must not trigger full-size Chafa uploads over SSH. */
    if (!player->kitty_direct_image_id && video_player_can_use_direct_kitty(config) &&
        pixelterm_is_ssh() && player->kitty_transfer != KITTY_TRANSFER_SHM) {
        config->profile.protocol = RENDER_PROTOCOL_TEXT;
        config->max_width = MIN(config->max_width, 48);
        return TRUE;
    }
    return FALSE;
}

gboolean video_player_preview_text_config(VideoPlayer *player, RendererConfig *config) {
    *config = video_player_render_worker_config(player);
    return apply_ssh_text_fallback(player, config);
}

static RendererConfig video_player_output_config(VideoPlayer *player, VideoRenderLayout *layout) {
    RendererConfig config = video_player_render_worker_config_snapshot(player, layout);
    if (apply_ssh_text_fallback(player, &config) && layout)
        layout->cols = MIN(layout->cols, config.max_width);
    return config;
}

static void video_player_render_worker_refresh_layout(VideoPlayer *player,
                                                      ImageRenderer *renderer,
                                                      guint *layout_generation_inout) {
    if (!player || !renderer || !layout_generation_inout) {
        return;
    }

    VideoRenderLayout layout;
    RendererConfig config = video_player_output_config(player, &layout);

    if (*layout_generation_inout == layout.generation) {
        return;
    }

    renderer->config = config;
    if (renderer_update_terminal_size(renderer) != ERROR_NONE) return;

    renderer->config.max_width = layout.valid ? layout.cols : config.max_width;
    renderer->config.max_height = layout.valid ? layout.rows : config.max_height;

    *layout_generation_inout = layout.generation;
}

static void video_player_request_worker_stop(VideoPlayer *player) {
    g_mutex_lock(&player->queue_mutex);
    g_atomic_int_set(&player->worker_stop, TRUE);
    g_cond_broadcast(&player->decode_idle_stop);
    g_cond_broadcast(&player->frame_queue_has_space);
    g_cond_broadcast(&player->decode_queue_has_space);
    g_cond_broadcast(&player->decode_queue_has_items);
    g_mutex_unlock(&player->queue_mutex);
}

static void video_player_stop_worker_internal(VideoPlayer *player, gboolean clear_queues) {
    if (!player) {
        return;
    }
    video_audio_stop(player);
    video_player_request_worker_stop(player);
    if (player->worker_thread) {
        g_thread_join(player->worker_thread);
        player->worker_thread = NULL;
    }
    if (player->render_workers_started) {
        if (player->render_workers[0]) {
            g_thread_join(player->render_workers[0]);
            player->render_workers[0] = NULL;
        }
        if (player->render_workers[1]) {
            g_thread_join(player->render_workers[1]);
            player->render_workers[1] = NULL;
        }
        player->render_workers_started = FALSE;
    }
    for (guint i = 0; i < G_N_ELEMENTS(player->spare_frames); i++) {
        g_clear_pointer(&player->spare_frames[i], decoded_frame_destroy);
    }
    g_atomic_int_set(&player->worker_stop, FALSE);
    if (clear_queues) {
        video_player_queue_clear(player);
        video_player_decode_queue_clear(player);
    }
}

static void video_player_stop_worker(VideoPlayer *player) {
    video_player_stop_worker_internal(player, TRUE);
}

static ErrorCode video_player_resume_at(VideoPlayer *player, gint64 start_ms) {
    if (!video_player_is_playing(player)) {
        return ERROR_NONE;
    }

    if (!video_player_prepare_direct_kitty_image(player)) {
        video_player_pause(player);
        return video_player_report_output_failure();
    }
    video_audio_start(player);
    /* Publish the resume clock after output negotiation and before decoding preroll. */
    g_mutex_lock(&player->state_mutex);
    if (start_ms != G_MININT64 && (player->audio || !player->at_media_origin)) {
        player->clock_start_pts_ms = start_ms;
        player->clock_start_us = g_get_monotonic_time();
        player->clock_started = TRUE;
        player->rewind_needs_resync = FALSE;
    }
    player->preroll_until_ms = player->at_media_origin ? G_MININT64 : start_ms;
    player->at_media_origin = FALSE;
    player->paused_pts_ms = G_MININT64;
    g_mutex_unlock(&player->state_mutex);
    video_player_start_worker(player);
    ErrorCode output_error = ERROR_NONE;
    video_player_render_frame(player, &output_error);
    if (output_error != ERROR_NONE) {
        video_player_pause(player);
        return output_error;
    }
    video_player_schedule_tick(player);
    return ERROR_NONE;
}

static ErrorCode video_player_resume_playback_loop(VideoPlayer *player) {
    return video_player_resume_at(player, G_MININT64);
}

G_GNUC_INTERNAL ErrorCode video_player_resume_playback_loop_for_test(VideoPlayer *player) {
    return video_player_resume_playback_loop(player);
}

static int video_player_seek_frame(VideoPlayer *player, int64_t target_ts, int flags) {
    return video_player_seek_frame_with_test_hook(player, target_ts, flags);
}

static ErrorCode video_player_seek_to_ms(VideoPlayer *player, gint64 target_ms) {
    if (!player || !player->format_context || !player->codec_context || player->video_stream_index < 0 ||
        !player->format_context->streams || !player->format_context->streams[player->video_stream_index]) {
        return ERROR_INVALID_ARGS;
    }

    AVStream *stream = player->format_context->streams[player->video_stream_index];
    /* Even a forward jump needs the keyframe preceding the target. */
    int64_t target_ts = av_rescale_q(target_ms, (AVRational){1, 1000}, stream->time_base);
    if (video_player_seek_frame(player, target_ts, AVSEEK_FLAG_BACKWARD) < 0) {
        return ERROR_INVALID_IMAGE;
    }

    video_player_queue_clear(player);
    video_player_decode_queue_clear(player);
    if (player->packet) {
        av_packet_unref(player->packet);
    }
    if (avcodec_is_open(player->codec_context)) {
        avcodec_flush_buffers(player->codec_context);
    }

    return ERROR_NONE;
}

static gboolean video_player_tick(gpointer user_data) {
    VideoPlayer *player = (VideoPlayer *)user_data;
    if (!player) {
        return G_SOURCE_REMOVE;
    }

    g_mutex_lock(&player->state_mutex);
    gboolean is_playing = player->is_playing;
    g_mutex_unlock(&player->state_mutex);
    if (!is_playing) {
        g_mutex_lock(&player->state_mutex);
        player->timer_id = 0;
        g_mutex_unlock(&player->state_mutex);
        return G_SOURCE_REMOVE;
    }

    if (!video_player_render_frame(player, NULL)) {
        video_player_debug_log(player, "tick-stop", 0, 0, 0, 0);
        g_mutex_lock(&player->state_mutex);
        player->timer_id = 0;
        player->is_playing = FALSE;
        g_mutex_unlock(&player->state_mutex);
        return G_SOURCE_REMOVE;
    }

    if (video_player_schedule_tick(player)) return G_SOURCE_CONTINUE;
    g_mutex_lock(&player->state_mutex);
    player->timer_id = 0;
    g_mutex_unlock(&player->state_mutex);
    return G_SOURCE_REMOVE;
}

gboolean video_player_fit_pixels(gint *width, gint *height, gint64 max_width, gint64 max_height) {
    if (max_width <= 0 || max_height <= 0 || (*width <= max_width && *height <= max_height))
        return FALSE;
    double scale = MIN((double)max_width / *width, (double)max_height / *height);
    *width = MAX(1, (gint)(*width * scale + 0.5));
    *height = MAX(1, (gint)(*height * scale + 0.5));
    return TRUE;
}

static gboolean video_player_target_size(VideoPlayer *player, gint *width, gint *height,
                                         gboolean *direct_rgb, gboolean *defer) {
    VideoRenderLayout layout;
    RendererConfig config = video_player_render_worker_config_snapshot(player, &layout);
    /* Keep compressed decode and Kitty scaling on separate workers. */
    gboolean shm = player->kitty_shm_enabled && video_player_unadjusted_kitty(&config);
    gboolean raw = player->codec_context->codec_id == AV_CODEC_ID_RAWVIDEO;
    gboolean parallel = !raw && (player->source_pixel_format == AV_PIX_FMT_YUV420P ||
                                 player->source_pixel_format == AV_PIX_FMT_YUVJ420P);
    if (!layout.valid || (shm && !parallel))
        return FALSE;

    gint cw, ch;
    gdouble ratio;
    get_terminal_cell_metrics(&cw, &ch, &ratio);
    gint cols = layout.cols, rows = layout.rows;
    if (config.preserve_aspect_ratio)
        chafa_calc_canvas_geometry(*width, *height, &cols, &rows, ratio, TRUE, FALSE);
    if (cols <= 0 || rows <= 0 || cw <= 0 || ch <= 0)
        return FALSE;
    gint64 max_width = (gint64)cols * cw, max_height = (gint64)rows * ch;
    if (shm) {
        *defer = TRUE;
        kitty_graphics_get_shm_size(*width, *height, max_width, max_height, width, height);
        return TRUE;
    }
    if (player->kitty_direct_image_id && player->kitty_transfer != KITTY_TRANSFER_SHM &&
        video_player_can_use_direct_kitty(&config)) {
        *defer = parallel;
        if (!parallel && !raw)
            return FALSE;
        kitty_graphics_get_direct_size(*width, *height, max_width, max_height, width, height);
        kitty_graphics_limit_pixels(width, height, g_atomic_int_get(&player->ssh_video_pixels));
        *direct_rgb = TRUE;
        return TRUE;
    }
    gboolean scaled = video_player_fit_pixels(width, height, max_width, max_height);
    *defer = scaled && parallel && !player->kitty_shm_enabled &&
             config.profile.protocol == RENDER_PROTOCOL_KITTY &&
             (config.profile.color_enhance == COLOR_ENHANCE_VIVID ||
              (config.profile.gamma > 0.0 && config.profile.gamma != 1.0));
    return scaled;
}

G_GNUC_INTERNAL gboolean video_player_defers_conversion_for_test(VideoPlayer *player, gint width,
                                                                 gint height) {
    gboolean rgb = FALSE, defer = FALSE;
    return video_player_target_size(player, &width, &height, &rgb, &defer) && defer;
}

/* Carry fractional intervals across frames. Allow 1 ms for rounded source PTS. */
static gboolean video_frame_due(gint fps, gint64 pts_ms, gint64 *previous_ms, guint *phase) {
    guint64 elapsed = (guint64)pts_ms - (guint64)*previous_ms;
    *previous_ms = pts_ms;
    if (*phase == 1000 || elapsed >= 1000) {
        *phase = fps;
        return TRUE;
    }
    *phase += (guint)elapsed * fps;
    if (*phase < 1000)
        return FALSE;
    *phase -= 1000;
    if (*phase >= 1000)
        *phase = fps;
    return TRUE;
}

G_GNUC_INTERNAL gboolean video_player_frame_due_for_test(gint fps, gint64 pts_ms,
                                                         gint64 *previous_ms, guint *phase) {
    return video_frame_due(fps, pts_ms, previous_ms, phase);
}

static gpointer video_player_worker_thread(gpointer user_data) {
    VideoPlayer *player = (VideoPlayer *)user_data;
    if (!player) {
        return NULL;
    }

    g_mutex_lock(&player->state_mutex);
    gint64 start_ms = player->preroll_until_ms;
    g_mutex_unlock(&player->state_mutex);
    gint64 previous_ms = 0, tail_ms = 0;
    guint phase = 1000;
    AVFrame *tail = player->video_fps > 0 ? av_frame_alloc() : NULL;
    gboolean have_tail = FALSE;
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(player->source_pixel_format);
    gboolean known_opaque = desc && !(desc->flags & (AV_PIX_FMT_FLAG_ALPHA | AV_PIX_FMT_FLAG_PAL));
    struct SwsContext *output_context = NULL;
    gint cached_width = 0, cached_height = 0;
    gboolean cached_rgb = FALSE;

    for (;;) {
        if (video_player_should_stop(player)) {
            break;
        }

        if (video_player_is_eof_pending(player) || video_player_is_eof_ended(player) ||
            !player->format_context || !player->codec_context ||
            !video_player_has_renderer(player)) {
            /* Load, renderer changes and replay/seek join this worker before resuming decode. */
            g_mutex_lock(&player->queue_mutex);
            while (!video_player_should_stop(player)) {
                g_atomic_int_inc(&player->decode_idle_waits);
                g_cond_wait(&player->decode_idle_stop, &player->queue_mutex);
            }
            g_mutex_unlock(&player->queue_mutex);
            break;
        }

        gboolean frame_ready = FALSE;
        gboolean eof = FALSE;
        gint64 decode_start_us = g_get_monotonic_time();
        while (!frame_ready && !video_player_should_stop(player)) {
            gboolean draining = video_player_get_draining(player);
            if (!draining) {
                int read_result = av_read_frame(player->format_context, player->packet);
                if (read_result < 0) {
                    video_player_set_draining(player, TRUE);
                    draining = TRUE;
                    avcodec_send_packet(player->codec_context, NULL);
                } else if (player->packet->stream_index == player->video_stream_index) {
                    avcodec_send_packet(player->codec_context, player->packet);
                    av_packet_unref(player->packet);
                } else {
                    av_packet_unref(player->packet);
                }
            }

            int receive_result = avcodec_receive_frame(player->codec_context, player->decode_frame);
            if (receive_result == 0) {
                if (!video_player_frame_layout_matches(player, player->decode_frame)) {
                    video_player_debug_log(player,
                                           "worker-drop-dynamic-layout",
                                           player->decode_frame->width,
                                           player->decode_frame->height,
                                           player->decode_frame->format,
                                           player->source_pixel_format);
                    video_player_request_worker_stop(player);
                    g_mutex_lock(&player->state_mutex);
                    player->is_playing = FALSE;
                    g_mutex_unlock(&player->state_mutex);
                    break;
                }
                frame_ready = TRUE;
                break;
            }

            if (receive_result == AVERROR_EOF) {
                eof = TRUE;
                break;
            }

            if (receive_result == AVERROR(EAGAIN)) {
                if (video_player_get_draining(player)) {
                    break;
                }
                continue;
            }

            if (receive_result == AVERROR_INVALIDDATA && !video_player_get_draining(player)) {
                continue;
            }

            break;
        }

        if (video_player_should_stop(player))
            break;
        gint64 pts_ms;
        guint generation;
        if (eof) {
            if (!have_tail) {
                video_player_handle_worker_eof(player);
                continue;
            }
            av_frame_unref(player->decode_frame);
            av_frame_move_ref(player->decode_frame, tail);
            have_tail = FALSE;
            pts_ms = tail_ms;
            goto convert_frame;
        }
        if (!frame_ready) {
            continue;
        }
        gint64 decode_elapsed_us = g_get_monotonic_time() - decode_start_us;

        gint frame_delay = player->frame_delay_ms;
        if (frame_delay < 1) {
            frame_delay = 1;
        }
        int64_t best_pts = player->decode_frame->best_effort_timestamp;
        gint64 raw_pts_ms = video_player_rescale_pts_ms(player, best_pts);
        gint64 next_fallback_pts_ms = 0;
        raw_pts_ms = video_player_resolve_and_advance_fallback_pts_ms(player,
                                                                      raw_pts_ms,
                                                                      frame_delay,
                                                                      &next_fallback_pts_ms);

        pts_ms = video_player_smooth_pts_ms(player, raw_pts_ms, frame_delay);
        video_player_debug_log(player, "worker-frame-ready", raw_pts_ms, pts_ms, next_fallback_pts_ms, 0);
        video_player_debug_log(player, "worker-decode-time", pts_ms, decode_elapsed_us, 1, 0);
        /* Decode keyframe dependencies without replacing the paused image with older frames. */
        if (pts_ms < start_ms || video_player_should_drop_late_frame(player, pts_ms)) {
            gint64 target_pts_ms = 0;
            (void)video_player_get_target_pts_ms(player, &target_pts_ms);
            video_player_debug_log(player,
                                   "worker-drop-late",
                                   pts_ms,
                                   target_pts_ms,
                                   video_player_frame_lateness_ms(target_pts_ms, pts_ms),
                                   video_player_calc_late_window_ms(player, 1, 10));
            continue;
        }

        if (player->video_fps > 0 &&
            !video_frame_due(player->video_fps, pts_ms, &previous_ms, &phase)) {
            /* Keep the last skipped frame until we know whether it ends the stream. */
            if (tail) {
                av_frame_unref(tail);
                av_frame_move_ref(tail, player->decode_frame);
                have_tail = TRUE;
                tail_ms = pts_ms;
            }
            continue;
        }

        if (have_tail) {
            av_frame_unref(tail);
            have_tail = FALSE;
        }

    convert_frame:
        /* A resize or color change during conversion invalidates this frame. */
        generation = video_player_generation_get(player);
        gint output_width = player->video_width;
        gint output_height = player->video_height;
        gboolean direct_rgb = FALSE, defer = FALSE;
        gboolean use_target =
            known_opaque &&
            video_player_target_size(player, &output_width, &output_height, &direct_rgb, &defer);
        struct SwsContext *conversion_context = player->sws_context;
        if (use_target && !defer &&
            (!output_context || cached_width != output_width || cached_height != output_height ||
             cached_rgb != direct_rgb)) {
            const AVCodecContext *codec = player->codec_context;
            sws_freeContext(output_context);
            output_context = NULL;
            if (codec->width == player->video_width && codec->height == player->video_height &&
                codec->pix_fmt == player->source_pixel_format) {
                output_context = video_player_create_output_context(codec, output_width,
                                                                    output_height, direct_rgb);
            }
            cached_width = output_width;
            cached_height = output_height;
            cached_rgb = direct_rgb;
        }
        if (use_target && !defer && output_context) {
            conversion_context = output_context;
        } else if (!defer) {
            output_width = player->video_width;
            output_height = player->video_height;
            use_target = direct_rgb = FALSE;
        }

        gint channels = direct_rgb ? 3 : 4;
        gint output_rowstride =
            use_target ? output_width * channels : FFALIGN(output_width * 4, 32);
        gsize buffer_size = 0;
        if (!media_buffer_validate_layout(output_width, output_height, output_rowstride, channels,
                                          1, &buffer_size)) {
            video_player_debug_log(player, "worker-drop-bad-layout", pts_ms, output_width,
                                   output_height, output_rowstride);
            continue;
        }
        /* Spares stay local to this stream; oversized buffers can serve smaller layouts. */
        DecodedFrame *decoded = NULL;
        g_mutex_lock(&player->queue_mutex);
        for (guint i = 0; !decoded && i < G_N_ELEMENTS(player->spare_frames); i++) {
            DecodedFrame *spare = g_steal_pointer(&player->spare_frames[i]);
            if (spare && spare->pixels && spare->buffer_size >= buffer_size) {
                decoded = spare;
            } else {
                decoded_frame_destroy(spare);
            }
        }
        g_mutex_unlock(&player->queue_mutex);
        if (!decoded) {
            decoded = g_new0(DecodedFrame, 1);
            gsize padded_size;
            if (!g_size_checked_add(&padded_size, buffer_size, AV_INPUT_BUFFER_PADDING_SIZE) ||
                !(decoded->pixels = g_try_malloc(padded_size))) {
                decoded_frame_destroy(decoded);
                continue;
            }
            decoded->buffer_size = buffer_size;
        }
        decoded->known_opaque = known_opaque;
        decoded->direct_rgb = direct_rgb;
        decoded->width = output_width;
        decoded->height = output_height;
        decoded->rowstride = output_rowstride;
        decoded->pts_ms = pts_ms;
        decoded->generation = generation;
        if (defer) {
            decoded->source = av_frame_clone(player->decode_frame);
            if (!decoded->source) {
                decoded_frame_destroy(decoded);
                continue;
            }
            video_player_decode_queue_push(player, decoded);
            /* Avoid pinning another full-resolution frame while this one waits. */
            if (!direct_rgb && !player->kitty_shm_enabled) {
                g_mutex_lock(&player->queue_mutex);
                while (!video_player_should_stop(player) && !g_queue_is_empty(player->decode_queue))
                    g_cond_wait(&player->decode_queue_has_space, &player->queue_mutex);
                g_mutex_unlock(&player->queue_mutex);
            }
            continue;
        }
        /* Keep the seek-preview AVFrame independent of the queue-owned destination. */
        guint8 *dst[4] = {decoded->pixels};
        gint dst_stride[4] = {output_rowstride};
        AVFrame *src = player->decode_frame;
        gint64 convert_start_us = g_get_monotonic_time();
        gint rows = video_player_set_frame_color_range(conversion_context, src,
                                                       player->codec_context->color_range)
                        ? sws_scale(conversion_context, (const guint8 *const *)src->data,
                                    src->linesize, 0, src->height, dst, dst_stride)
                        : -1;
        video_player_debug_log(player, "worker-convert-time", pts_ms,
                               g_get_monotonic_time() - convert_start_us, 0, 0);
        if (rows != output_height) {
            decoded_frame_destroy(decoded);
            continue;
        }
        video_player_decode_queue_push(player, decoded);
    }

    av_frame_free(&tail);
    sws_freeContext(output_context);
    return NULL;
}

void video_player_start_decode_worker_for_test(VideoPlayer *player) {
    player->worker_thread = g_thread_new("video-decode-test", video_player_worker_thread, player);
}

static gboolean video_player_convert_kitty_source(DecodedFrame *frame, gboolean shm,
                                                  struct SwsContext **context,
                                                  enum AVColorRange fallback_range) {
    AVFrame *src = frame->source;
    *context =
        sws_getCachedContext(*context, src->width, src->height, src->format, frame->width,
                             frame->height, frame->direct_rgb ? AV_PIX_FMT_RGB24 : AV_PIX_FMT_RGBA,
                             shm ? SWS_POINT : SWS_BILINEAR, NULL, NULL, NULL);
    if (!*context)
        return FALSE;
    if (!video_player_set_frame_color_range(*context, src, fallback_range))
        return FALSE;
    guint8 *dst[4] = {frame->pixels};
    gint stride[4] = {frame->rowstride};
    gint rows = sws_scale(*context, (const guint8 *const *)src->data, src->linesize, 0, src->height,
                          dst, stride);
    av_frame_free(&frame->source);
    return rows == frame->height;
}

static gpointer video_player_render_worker_thread(gpointer user_data) {
    VideoPlayer *player = (VideoPlayer *)user_data;
    if (!player) {
        return NULL;
    }

    ImageRenderer *renderer = renderer_create();
    if (!renderer) {
        return NULL;
    }

    RendererConfig config = video_player_output_config(player, NULL);
    if (renderer_initialize(renderer, &config) != ERROR_NONE) {
        renderer_destroy(renderer);
        return NULL;
    }
    guint layout_generation = 0;
    struct SwsContext *direct_sws_context = NULL;
    guint8 *direct_rgb_buffer = NULL;
    gsize direct_rgb_buffer_capacity = 0;

    while (!video_player_should_stop(player)) {
        DecodedFrame *decoded = video_player_decode_queue_wait_and_take(player);
        if (!decoded) {
            continue;
        }
        if (decoded->generation != video_player_generation_get(player)) {
            video_player_render_work_finished(player, decoded);
            continue;
        }

        gint64 render_start_us = g_get_monotonic_time();
        video_player_render_worker_refresh_layout(player, renderer, &layout_generation);
        gboolean try_kitty_shm = player->kitty_shm_enabled && !decoded->direct_rgb &&
                                 video_player_unadjusted_kitty(&renderer->config);
        gint budget = g_atomic_int_get(&player->ssh_video_pixels);
        if (decoded->direct_rgb && budget > 0) {
            if (decoded->source) {
                /* Downscale from YUV into the existing, possibly larger, buffer. */
                kitty_graphics_limit_pixels(&decoded->width, &decoded->height, budget);
            } else if ((gint64)decoded->width * decoded->height > budget) {
                /* Packed RGB was already converted under the previous budget. */
                video_player_render_work_finished(player, decoded);
                continue;
            }
        }
        if (decoded->source &&
            !video_player_convert_kitty_source(decoded, try_kitty_shm, &direct_sws_context,
                                               player->codec_context->color_range)) {
            video_player_render_work_finished(player, decoded);
            continue;
        }

        gint rendered_w = 0;
        gint rendered_h = 0;
        ChafaPixelMode pixel_mode = CHAFA_PIXEL_MODE_SYMBOLS;
        GString *rendered = NULL;
        gchar *kitty_shm_name = NULL;
        guint32 kitty_direct_image_id = 0;
        gint direct_pixels = 0;
        if (try_kitty_shm && renderer_setup_canvas(renderer, player->video_width,
                                                   player->video_height) == ERROR_NONE) {
            renderer_get_rendered_dimensions(renderer, &rendered_w, &rendered_h);
            KittyGraphicsFrame *kitty_frame = kitty_graphics_frame_new_shm_rgba(
                decoded->pixels, decoded->width, decoded->height, decoded->rowstride, rendered_w,
                rendered_h, player->kitty_direct_image_id);
            if (kitty_frame) {
                kitty_direct_image_id = player->kitty_direct_image_id;
                rendered = kitty_frame->command;
                kitty_shm_name = kitty_frame->shm_name;
                kitty_frame->command = NULL;
                kitty_frame->shm_name = NULL;
                pixel_mode = CHAFA_PIXEL_MODE_KITTY;
                kitty_graphics_frame_free(kitty_frame);
            }
        }
        if (!rendered && player->kitty_direct_image_id &&
            player->kitty_transfer != KITTY_TRANSFER_SHM &&
            video_player_can_use_direct_kitty(&renderer->config)) {
            KittyGraphicsFrame *kitty_frame = NULL;
            if (decoded->direct_rgb) {
                rendered_w = renderer->config.max_width;
                rendered_h = renderer->config.max_height;
                chafa_calc_canvas_geometry(player->video_width, player->video_height, &rendered_w,
                                           &rendered_h, get_terminal_cell_aspect_ratio(), TRUE,
                                           FALSE);
                kitty_frame = kitty_graphics_frame_new_direct_rgb(
                    decoded->pixels, decoded->width, decoded->height, decoded->rowstride,
                    rendered_w, rendered_h, player->kitty_direct_image_id);
            } else {
                kitty_frame = video_player_render_direct_kitty_frame(
                    renderer, budget, decoded, player->kitty_direct_image_id, &direct_sws_context,
                    &direct_rgb_buffer, &direct_rgb_buffer_capacity, &rendered_w, &rendered_h);
            }
            if (kitty_frame) {
                rendered = kitty_frame->command;
                kitty_frame->command = NULL;
                kitty_direct_image_id = player->kitty_direct_image_id;
                direct_pixels = kitty_frame->direct_pixels;
                pixel_mode = CHAFA_PIXEL_MODE_KITTY;
                kitty_graphics_frame_free(kitty_frame);
            }
        }
        if (!rendered) {
            g_clear_pointer(&kitty_shm_name, g_free);
            rendered = renderer_render_video_frame(
                renderer, decoded->pixels, decoded->width, decoded->height, decoded->rowstride,
                decoded->direct_rgb ? 3 : 4, player->video_width, player->video_height);
            if (rendered) {
                renderer_get_rendered_dimensions(renderer, &rendered_w, &rendered_h);
                if (renderer->canvas_config) {
                    pixel_mode = chafa_canvas_config_get_pixel_mode(renderer->canvas_config);
                }
            }
        }
        gint64 render_elapsed_us = g_get_monotonic_time() - render_start_us;
        video_player_debug_log(player, "worker-render-time", decoded->pts_ms, render_elapsed_us, rendered_w, rendered_h);

        if (!rendered) {
            video_player_debug_log(player, "worker-render-null", decoded->pts_ms, renderer->config.max_width, renderer->config.max_height, 0);
            video_player_render_work_finished(player, decoded);
            continue;
        }

        VideoFrame *frame = g_new0(VideoFrame, 1);
        if (!frame) {
            g_string_free(rendered, TRUE);
            if (kitty_shm_name) {
                kitty_graphics_shm_unlink(kitty_shm_name);
                g_free(kitty_shm_name);
            }
            video_player_render_work_finished(player, decoded);
            continue;
        }
        frame->rendered = rendered;
        frame->kitty_shm_name = kitty_shm_name;
        frame->kitty_direct_image_id = kitty_direct_image_id;
        frame->kitty_direct_pixels = direct_pixels;
        frame->rendered_width = rendered_w;
        frame->rendered_height = rendered_h;
        frame->pts_ms = decoded->pts_ms;
        frame->pixel_mode = pixel_mode;
        frame->generation = decoded->generation;
        video_player_update_queue_depth(player, rendered_w, rendered_h);
        if (video_player_queue_insert_sorted(player, frame)) {
            video_player_debug_log(player, "worker-push", decoded->pts_ms, rendered_w, rendered_h,
                                   pixel_mode);
        }
        video_player_render_work_finished(player, decoded);
    }

    renderer_destroy(renderer);
    sws_freeContext(direct_sws_context);
    g_free(direct_rgb_buffer);
    return NULL;
}

typedef struct {
    gboolean kitty_shm_written;
    gint top_row;
    gint height;
    gint col;
    gint width;
} VideoFramePresentation;

static void video_player_append_frame_stats(const VideoPlayer *player, const VideoFrame *frame,
                                            GString *output, gint term_w, gint term_h) {
    gint stats_row = VIDEO_PLAYER_STATS_ROW;
    if (!player->show_stats || stats_row < 1 || (term_h > 0 && stats_row > term_h))
        return;

    char proto_line[24];
    char fps_line[24];
    const char *proto = video_player_pixel_mode_label(frame->pixel_mode);
    g_snprintf(proto_line, sizeof(proto_line), "%s", proto);
    if (player->present_fps_valid) {
        g_snprintf(fps_line, sizeof(fps_line), "%5.1f", player->present_fps);
    } else {
        g_snprintf(fps_line, sizeof(fps_line), " --.-");
    }
    gint proto_len = (gint)strlen(proto_line);
    gint fps_len = (gint)strlen(fps_line);
    gint fps_col = 1;
    if (term_w > 0) {
        fps_col = term_w - fps_len + 1;
    }
    if (fps_col < 1) {
        fps_col = 1;
    }
    gboolean show_proto = TRUE;
    if (term_w > 0 && fps_col <= proto_len + 1) {
        show_proto = FALSE;
    }
    if (show_proto) {
        g_string_append_printf(output, "\033[%d;1H%s", stats_row, proto_line);
        for (gint pad = proto_len; pad < 12; pad++) {
            g_string_append_c(output, ' ');
        }
    }
    g_string_append_printf(output, "\033[%d;%dH%s", stats_row, fps_col, fps_line);
}

/* Caller holds state_mutex while layout and retained text state are updated. */
static VideoFramePresentation
video_player_append_frame_content(VideoPlayer *player, VideoFrame *frame, GString *output) {
    VideoFramePresentation presentation = {
        .col = 1,
        .width = frame->rendered_width,
    };
    GString *result = frame->rendered;
    gint rendered_w = frame->rendered_width;
    gint rendered_h = frame->rendered_height;
    gboolean graphics_mode = (frame->pixel_mode != CHAFA_PIXEL_MODE_SYMBOLS);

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
        if (left_pad < 0) left_pad = 0;
        presentation.col = left_pad + 1;
        presentation.width = effective_w;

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
            video_player_clear_text_cache(player);
            gint col = 1 + left_pad;
            if (col < 1) {
                col = 1;
            }
            g_string_append_printf(output, "\033[%d;%dH", row, col);
            g_string_append_len(output, result->str, result->len);
            presentation.kitty_shm_written = frame->kitty_shm_name != NULL;
            lines_printed = rendered_h > 0 ? rendered_h : 1;
        } else if (!has_newline) {
            video_player_clear_text_cache(player);
            g_string_append_printf(output, "\033[%d;%dH", row, presentation.col);
            if (left_pad) g_string_append(output, "\033[2K");
            g_string_append_len(output, result->str, result->len);
            lines_printed = rendered_h > 0 ? rendered_h : 1;
        } else {
            /* Reuse the line index; only the previous frame owns its strings. */
            if (!player->last_frame_text) {
                video_player_clear_text_cache(player);
                player->last_frame_lines = g_ptr_array_new();
            }
            GPtrArray *lines = player->last_frame_lines;
            gboolean same_position = player->last_frame_top_row == row && player->last_frame_pad == left_pad;
            gchar *line = result->str;
            const gchar *end = result->str + result->len;
            while (line < end && row <= area_bottom) {
                gchar *newline = memchr(line, '\n', end - line);
                if (newline) *newline = '\0';
                guint index = lines_printed++;
                const gchar *prev = index < lines->len ? g_ptr_array_index(lines, index) : NULL;
                if (!same_position || !prev || strcmp(prev, line) != 0) {
                    g_string_append_printf(output, "\033[%d;%dH\033[2K", row, presentation.col);
                    g_string_append_len(output, line, (newline ? newline : end) - line);
                }
                if (index < lines->len) g_ptr_array_index(lines, index) = line;
                else g_ptr_array_add(lines, line);
                if (!newline) break;
                line = newline + 1;
                row++;
            }
            g_ptr_array_set_size(lines, lines_printed);
            if (player->last_frame_text) g_string_free(player->last_frame_text, TRUE);
            player->last_frame_text = g_steal_pointer(&frame->rendered);
            player->last_frame_pad = left_pad;
        }

        if (player->last_frame_top_row > 0 && player->last_frame_height > 0) {
            gint prev_top = player->last_frame_top_row;
            gint prev_bottom = prev_top + player->last_frame_height - 1;
            gint new_top = image_top_row;
            gint new_bottom = image_top_row + (lines_printed > 0 ? (lines_printed - 1) : -1);
            /* Retained coverage may lie outside the replacement layout. */
            if (term_h > 0 && prev_bottom > term_h) prev_bottom = term_h;
            for (gint r = prev_top; r <= prev_bottom; r++) {
                if (r < new_top || r > new_bottom) {
                    g_string_append_printf(output, "\033[%d;1H\033[2K", r);
                }
            }
        }

        presentation.top_row = image_top_row;
        presentation.height = lines_printed > 0 ? lines_printed : 0;

        video_player_append_frame_stats(player, frame, output, term_w, term_h);
    } else {
        video_player_clear_text_cache(player);
        presentation.top_row = 1;
        presentation.height = rendered_h > 0 ? rendered_h : 1;
        g_string_append_printf(output, "\033[H");
        g_string_append_len(output, result->str, result->len);
        presentation.kitty_shm_written = frame->kitty_shm_name != NULL;
        g_string_append_printf(output, "\033[J");
    }

    return presentation;
}

static gboolean video_player_render_frame(VideoPlayer *player, ErrorCode *output_error) {
    if (output_error)
        *output_error = ERROR_NONE;
    if (!player || !video_player_has_renderer(player) || !player->format_context ||
        !player->codec_context) {
        return FALSE;
    }

    /* Background ticks retain frames during recovery; checked actions report I/O errors. */
    if (!output_error && !terminal_output_ready(g_get_monotonic_time()))
        return !video_player_finalize_pending_eof_if_drained(player);

    gint64 target_pts_ms = 0;
    gboolean clock_started = video_player_get_target_pts_ms(player, &target_pts_ms);
    VideoFrame *frame = NULL;
    if (!clock_started) {
        frame = video_player_queue_take_first(player);
        video_player_debug_log(player, "render-first", frame ? frame->pts_ms : -1, 0, 0, 0);
        if (!frame && video_player_finalize_pending_eof_if_drained(player)) {
            return FALSE;
        }
    } else {
        gint slow_level = video_player_get_slow_level(player);
        gint64 max_late_ms = video_player_calc_late_window_ms(player, 2, 20);
        frame = video_player_queue_take_for_playback(player, target_pts_ms, max_late_ms);
        video_player_debug_log(player, "render-time", target_pts_ms, frame ? frame->pts_ms : -1,
                               max_late_ms, slow_level);
        if (!frame) {
            gint64 next_pts_ms = 0;
            gboolean have_next = video_player_queue_peek_pts_ms(player, &next_pts_ms);
            video_player_debug_log(player, "render-wait", target_pts_ms,
                                   have_next ? next_pts_ms : -1, video_player_calc_delay_ms(player),
                                   0);
            if (video_player_finalize_pending_eof_if_drained(player)) {
                return FALSE;
            }
            return TRUE;
        }
    }
    /* Frames already encoded before a slow write can exceed the new limit. */
    gint budget = g_atomic_int_get(&player->ssh_video_pixels);
    if (!frame || !frame->rendered || (budget > 0 && frame->kitty_direct_pixels > budget)) {
        video_frame_destroy(frame);
        if (video_player_finalize_pending_eof_if_drained(player)) {
            return FALSE;
        }
        return TRUE;
    }

    if (!clock_started) {
        gint64 now_us = g_get_monotonic_time();
        g_mutex_lock(&player->state_mutex);
        player->clock_start_us = now_us;
        player->clock_start_pts_ms = frame->pts_ms;
        player->clock_started = TRUE;
        player->rewind_needs_resync = FALSE;
        player->last_presented_pts_ms = G_MININT64;
        g_mutex_unlock(&player->state_mutex);
    }

    GString *result = frame->rendered;
    gint rendered_w = frame->rendered_width;
    gint rendered_h = frame->rendered_height;
    gboolean graphics_mode = (frame->pixel_mode != CHAFA_PIXEL_MODE_SYMBOLS);
    VideoFramePresentation presentation = {0};
    video_player_debug_log(player, "render-frame", frame->pts_ms, rendered_w, rendered_h,
                           graphics_mode ? 1 : 0);

    gint64 io_start_us = g_get_monotonic_time();
    gboolean output_success = output_error ? terminal_output_flush() : TRUE;
    if (!player->render_output) {
        player->render_output = g_string_sized_new(result->len + 512);
    } else {
        g_string_truncate(player->render_output, 0);
    }
    GString *output = player->render_output;
    /* Kitty releases the old placement on the first chunk of a replacement. */
    gboolean sync = frame->kitty_direct_image_id && !frame->kitty_shm_name;
    gboolean swap = sync && player->kitty_back_image_id;
    g_string_append(output, "\033\\");
    if (swap && !player->kitty_back_visible) {
        /* Choose after late frames have been dropped, so uploads never replace the visible ID. */
        gchar *field = strstr(result->str, ",i=");
        gchar *end = field ? strchr(field + 3, ',') : NULL;
        if (!end) {
            output_success = FALSE;
            goto output_finished;
        }
        gssize offset = field + 3 - result->str;
        gchar number[16];
        g_snprintf(number, sizeof number, "%u", player->kitty_back_image_id);
        g_string_erase(result, offset, end - field - 3);
        g_string_insert(result, offset, number);
    }
    if (sync && !swap)
        g_string_append(output, "\033[?2026h");
    if (!frame->kitty_direct_image_id) {
        output_success = video_player_clear_direct_kitty_image(player, FALSE) && output_success;
    } else {
        /* Keep ownership even if a later write is partial, so stop can clean up. */
        player->kitty_direct_image_present = TRUE;
    }
    if (!output_success)
        goto output_finished;
    g_mutex_lock(&player->state_mutex);
    presentation = video_player_append_frame_content(player, frame, output);
    g_mutex_unlock(&player->state_mutex);

output_finished:;
    if (output_success) {
        if (swap)
            g_string_append_printf(output, "\033_Ga=d,d=i,i=%u,q=2\033\\",
                                   player->kitty_back_visible ? player->kitty_back_image_id
                                                              : player->kitty_direct_image_id);
        else if (sync)
            g_string_append(output, "\033[?2026l");
        output_success = terminal_output_write(output->str, output->len);
        if (output_success && swap)
            player->kitty_back_visible = !player->kitty_back_visible;
        if (!output_success && sync && !swap)
            terminal_output_defer("\033\\\033[?2026l", TERMINAL_OUTPUT_RESTORE);
    }
    g_mutex_lock(&player->state_mutex);
    if (output_success) {
        player->last_frame_top_row = presentation.top_row;
        player->last_frame_height = presentation.height;
        player->visible_frame_row = presentation.top_row;
        player->visible_frame_height = presentation.height;
        player->visible_frame_col = presentation.col;
        player->visible_frame_width = presentation.width;
    } else if (presentation.top_row > 0 && presentation.height > 0) {
        /* Partial output can leave both the previous and attempted frame visible. */
        gboolean old_valid = player->last_frame_top_row > 0 && player->last_frame_height > 0;
        gint bottom = presentation.top_row + presentation.height;
        if (old_valid) bottom = MAX(bottom, player->last_frame_top_row + player->last_frame_height);
        player->last_frame_top_row = old_valid
                                         ? MIN(player->last_frame_top_row, presentation.top_row)
                                         : presentation.top_row;
        player->last_frame_height = bottom - player->last_frame_top_row;
    }
    if (!output_success) player->visible_frame_width = 0;
    g_mutex_unlock(&player->state_mutex);
    if (output_success && presentation.kitty_shm_written) {
        video_frame_mark_kitty_shm_submitted(frame);
    }
    gint64 io_end_us = g_get_monotonic_time();
    if (output_success && sync && budget > 0) {
        /* A fast write may only fill SSH's buffer. Grow slowly after sustained headroom. */
        gint64 elapsed = io_end_us - io_start_us;
        player->ssh_fast_writes = elapsed < 20000 ? player->ssh_fast_writes + 1 : 0;
        if (elapsed > 65000) {
            /* Four base64 bytes per pixel, targeting 40 ms per write. */
            gint pixels = (gint)((gint64)result->len * 10000 / elapsed);
            g_atomic_int_set(&player->ssh_video_pixels, CLAMP(pixels, 64 * 36, budget));
        } else if (player->ssh_fast_writes >= 24) {
            g_atomic_int_set(&player->ssh_video_pixels, MIN(budget * 3 / 2, 320 * 180));
            player->ssh_fast_writes = 0;
        }
    }
    if (!output_success) {
        ErrorCode failure = video_player_report_output_failure();
        if (output_error) *output_error = failure;
        g_mutex_lock(&player->state_mutex);
        video_player_clear_text_cache(player);
        player->is_playing = FALSE;
        g_mutex_unlock(&player->state_mutex);
        video_player_stop_worker(player);
        video_player_debug_log(player, "render-output-error", frame->pts_ms, io_end_us, 0, 0);
        video_frame_destroy(frame);
        return FALSE;
    }
    g_mutex_lock(&player->state_mutex);
    player->last_presented_pts_ms = frame->pts_ms;
    g_mutex_unlock(&player->state_mutex);
    video_player_debug_log(player, "render-draw-time", frame->pts_ms, io_end_us - io_start_us, rendered_w, rendered_h);
    video_player_debug_log(player, "render-submit", frame->pts_ms, io_end_us, 0, 0);
    video_player_update_present_fps(player, io_end_us);
    video_player_update_io_avg(player, (io_end_us - io_start_us) / 1000);

    video_frame_destroy(frame);
    return TRUE;
}

ErrorCode video_player_load(VideoPlayer *player, const gchar *filepath) {
    if (!player || !filepath) {
        return ERROR_INVALID_IMAGE;
    }

    video_player_ffmpeg_init_once();
    ErrorCode stop_error = video_player_stop(player);
    if (stop_error != ERROR_NONE) return stop_error;
    video_player_reset_media_state(player);

    g_mutex_lock(&player->state_mutex);
    player->visible_frame_width = 0;
    g_clear_pointer(&player->filepath, g_free);
    g_mutex_unlock(&player->state_mutex);

    if (!file_exists(filepath)) {
        return ERROR_FILE_NOT_FOUND;
    }

    AVFormatContext *format_context = avformat_alloc_context();
    if (!format_context) {
        return ERROR_MEMORY_ALLOC;
    }
    format_context->interrupt_callback.callback = video_player_interrupt_callback;
    format_context->interrupt_callback.opaque = player;
    if (avformat_open_input(&format_context, filepath, NULL, NULL) != 0) {
        return ERROR_INVALID_IMAGE;
    }

    if (avformat_find_stream_info(format_context, NULL) < 0) {
        avformat_close_input(&format_context);
        return ERROR_INVALID_IMAGE;
    }

    int video_stream_index = -1;
    const AVCodec *decoder = NULL;
    for (unsigned int i = 0; i < format_context->nb_streams; i++) {
        AVCodecParameters *params = format_context->streams[i]->codecpar;
        if (params->codec_type == AVMEDIA_TYPE_VIDEO) {
            decoder = avcodec_find_decoder(params->codec_id);
            if (decoder) {
                video_stream_index = (int)i;
                break;
            }
        }
    }

    if (video_stream_index < 0 || !decoder) {
        avformat_close_input(&format_context);
        return ERROR_INVALID_IMAGE;
    }

    AVCodecContext *codec_context = avcodec_alloc_context3(decoder);
    if (!codec_context) {
        avformat_close_input(&format_context);
        return ERROR_MEMORY_ALLOC;
    }

    if (avcodec_parameters_to_context(codec_context, format_context->streams[video_stream_index]->codecpar) < 0) {
        avcodec_free_context(&codec_context);
        avformat_close_input(&format_context);
        return ERROR_INVALID_IMAGE;
    }

    if (avcodec_open2(codec_context, decoder, NULL) < 0) {
        avcodec_free_context(&codec_context);
        avformat_close_input(&format_context);
        return ERROR_INVALID_IMAGE;
    }

    AVFrame *decode_frame = av_frame_alloc();
    AVFrame *rgba_frame = av_frame_alloc();
    AVPacket *packet = av_packet_alloc();
    if (!decode_frame || !rgba_frame || !packet) {
        if (decode_frame) av_frame_free(&decode_frame);
        if (rgba_frame) av_frame_free(&rgba_frame);
        if (packet) av_packet_free(&packet);
        avcodec_free_context(&codec_context);
        avformat_close_input(&format_context);
        return ERROR_MEMORY_ALLOC;
    }

    int width = codec_context->width;
    int height = codec_context->height;
    if (!video_player_dimensions_within_limits(width, height) ||
        !video_player_rgba_layout_within_limits(width, height, FFALIGN(width * 4, 32), NULL)) {
        av_frame_free(&decode_frame);
        av_frame_free(&rgba_frame);
        av_packet_free(&packet);
        avcodec_free_context(&codec_context);
        avformat_close_input(&format_context);
        return ERROR_INVALID_IMAGE;
    }

    struct SwsContext *sws_context = video_player_create_sws_context(codec_context, width, height);
    if (!sws_context) {
        av_frame_free(&decode_frame);
        av_frame_free(&rgba_frame);
        av_packet_free(&packet);
        avcodec_free_context(&codec_context);
        avformat_close_input(&format_context);
        return ERROR_INVALID_IMAGE;
    }

    AVStream *video_stream = format_context->streams[video_stream_index];
    AVRational rate = av_guess_frame_rate(format_context, video_stream, NULL);
    gint frame_delay = video_player_frame_delay_from_rate(rate.num, rate.den);

    player->format_context = format_context;
    player->codec_context = codec_context;
    player->sws_context = sws_context;
    player->decode_frame = decode_frame;
    player->rgba_frame = rgba_frame;
    player->packet = packet;
    player->video_stream_index = video_stream_index;
    player->video_width = width;
    player->video_height = height;
    player->source_pixel_format = codec_context->pix_fmt;
    player->frame_delay_ms = frame_delay;
    player->time_base_num = video_stream->time_base.num;
    player->time_base_den = video_stream->time_base.den;
    if (player->time_base_num <= 0 || player->time_base_den <= 0) {
        player->time_base_num = 1;
        player->time_base_den = 1000;
    }
    video_player_set_fallback_pts_ms(player, 0);
    gchar *loaded_filepath = g_strdup(filepath);
    g_mutex_lock(&player->state_mutex);
    player->filepath = loaded_filepath;
    player->has_audio =
        av_find_best_stream(format_context, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0) >= 0;
    gint64 start_us = format_context->start_time;
    player->media_end_ms = start_us != AV_NOPTS_VALUE && format_context->duration > 0
                               ? av_sat_add64(start_us, format_context->duration) / 1000
                               : G_MININT64;
    player->has_video = TRUE;
    player->draining = FALSE;
    g_mutex_unlock(&player->state_mutex);

    return ERROR_NONE;
}

static ErrorCode video_player_present_endpoint_preview(VideoPlayer *player, gint64 target_ms,
                                                       gboolean finalize_eof) {
    ErrorCode output_error = ERROR_NONE;
    gboolean ready = video_player_render_seek_preview(player, target_ms) == PREVIEW_READY;
    if (ready)
        video_player_render_frame(player, &output_error);
    /* A render tick can succeed with an empty queue. Only presentation updates the PTS. */
    g_mutex_lock(&player->state_mutex);
    gboolean shown = player->last_presented_pts_ms != G_MININT64;
    if (!shown) {
        player->is_playing = FALSE;
        player->paused_pts_ms = target_ms;
        player->endpoint_preview_pending = TRUE;
        player->endpoint_preview_eof = finalize_eof;
    }
    g_mutex_unlock(&player->state_mutex);
    if (shown) {
        if (finalize_eof)
            video_player_handle_terminal_eof(player);
        else
            video_player_restore_paused_seek_target(player, target_ms);
    }
    return output_error;
}

ErrorCode video_player_play(VideoPlayer *player) {
    if (!player || !video_player_has_video(player)) {
        return ERROR_INVALID_IMAGE;
    }

    if (video_player_is_playing(player)) {
        return ERROR_NONE;
    }

    /* Error paths may leave stopped thread handles; join before resetting state or reserving IDs. */
    video_player_stop_worker_internal(player, FALSE);
    gint64 origin_ms =
        player->format_context && player->format_context->start_time != AV_NOPTS_VALUE
            ? player->format_context->start_time / 1000
            : G_MININT64;
    gboolean replay = video_player_is_eof_ended(player);
    g_mutex_lock(&player->state_mutex);
    gint64 paused_ms = player->paused_pts_ms;
    gboolean pending_endpoint = !replay && player->endpoint_preview_pending;
    g_mutex_unlock(&player->state_mutex);
    if (replay || paused_ms != G_MININT64) {
        if (replay) {
            g_mutex_lock(&player->state_mutex);
            guint timer_id = player->timer_id;
            player->timer_id = 0;
            g_mutex_unlock(&player->state_mutex);
            if (timer_id != 0) {
                g_source_remove(timer_id);
            }
        }
        /* Decode from the preceding keyframe; read-ahead may already have reached EOF. */
        gint64 seek_ms = replay ? (origin_ms != G_MININT64 ? origin_ms : 0) : paused_ms;
        ErrorCode seek_result = video_player_seek_to_ms(player, seek_ms);
        if (seek_result != ERROR_NONE) {
            return seek_result == ERROR_INVALID_ARGS ? ERROR_INVALID_IMAGE : seek_result;
        }
        if (replay) {
            g_mutex_lock(&player->state_mutex);
            player->at_media_origin = TRUE;
            g_mutex_unlock(&player->state_mutex);
        }
    }

    if (pending_endpoint && paused_ms != G_MININT64) {
        video_player_generation_bump(player);
        video_player_reset_timing_state(player);
        g_mutex_lock(&player->state_mutex);
        player->at_media_origin = FALSE;
        player->paused_pts_ms = G_MININT64;
        player->fallback_pts_ms = paused_ms;
        player->rewind_needs_resync = TRUE;
        player->fixed_frame_valid = FALSE;
        video_player_clear_text_cache(player);
        g_mutex_unlock(&player->state_mutex);
        return video_player_present_endpoint_preview(player, paused_ms, TRUE);
    }

    video_player_generation_bump(player);
    g_mutex_lock(&player->state_mutex);
    gint64 start_ms = paused_ms;
    if (player->at_media_origin && player->has_audio && origin_ms != G_MININT64)
        start_ms = origin_ms;
    player->is_playing = TRUE;
    player->fixed_frame_valid = FALSE;
    video_player_clear_text_cache(player);
    g_mutex_unlock(&player->state_mutex);
    video_player_reset_timing_state(player);

    video_player_queue_clear(player);
    video_player_decode_queue_clear(player);
    video_player_debug_log(player, "play-start", start_ms, player->video_width,
                           player->video_height, player->frame_delay_ms);
    return video_player_resume_at(player, start_ms);
}

ErrorCode video_player_pause(VideoPlayer *player) {
    if (!player) {
        return ERROR_INVALID_IMAGE;
    }

    gint64 target_ms;
    gboolean save_position =
        video_player_is_playing(player) && video_player_get_target_pts_ms(player, &target_ms);

    video_player_generation_bump(player);
    g_mutex_lock(&player->state_mutex);
    if (save_position)
        player->paused_pts_ms = target_ms;
    player->is_playing = FALSE;
    guint timer_id = player->timer_id;
    player->timer_id = 0;
    g_mutex_unlock(&player->state_mutex);
    if (timer_id != 0) {
        g_source_remove(timer_id);
    }
    video_player_stop_worker(player);

    return ERROR_NONE;
}

ErrorCode video_player_stop(VideoPlayer *player) {
    if (!player) {
        return ERROR_INVALID_IMAGE;
    }

    video_player_generation_bump(player);
    g_mutex_lock(&player->state_mutex);
    player->is_playing = FALSE;
    guint timer_id = player->timer_id;
    player->timer_id = 0;
    g_mutex_unlock(&player->state_mutex);
    if (timer_id != 0) {
        g_source_remove(timer_id);
    }
    video_player_stop_worker(player);
    return video_player_clear_direct_kitty_image(player, TRUE) ? ERROR_NONE : ERROR_OUTPUT_IO;
}

ErrorCode video_player_refresh_paused_frame(VideoPlayer *player) {
    if (!player || !video_player_has_video(player) || video_player_is_playing(player))
        return ERROR_INVALID_ARGS;
    if (!terminal_output_flush()) return ERROR_OUTPUT_IO;
    gint64 target_ms = video_player_current_position_ms(player);
    g_mutex_lock(&player->state_mutex);
    gboolean pending_endpoint = player->endpoint_preview_pending;
    gboolean pending_eof = player->endpoint_preview_eof;
    g_mutex_unlock(&player->state_mutex);
    video_player_stop_worker_internal(player, FALSE);
    ErrorCode result = video_player_seek_to_ms(player, target_ms);
    if (result != ERROR_NONE) return result;
    video_player_reset_timing_state(player);
    VideoPreviewResult preview = video_player_render_seek_preview(player, target_ms);
    if (preview != PREVIEW_READY) {
        video_player_restore_paused_seek_target(player, target_ms);
        if (pending_endpoint) {
            g_mutex_lock(&player->state_mutex);
            player->endpoint_preview_pending = TRUE;
            player->endpoint_preview_eof = pending_eof;
            g_mutex_unlock(&player->state_mutex);
        }
        return preview == PREVIEW_TIMEOUT ? ERROR_NONE : ERROR_INVALID_IMAGE;
    }
    ErrorCode output_error = ERROR_NONE;
    video_player_render_frame(player, &output_error);
    g_mutex_lock(&player->state_mutex);
    gboolean shown = player->last_presented_pts_ms != G_MININT64;
    if (!shown && pending_endpoint) {
        player->endpoint_preview_pending = TRUE;
        player->endpoint_preview_eof = pending_eof;
    } else if (shown && pending_endpoint && pending_eof) {
        player->paused_pts_ms = G_MININT64;
    }
    g_mutex_unlock(&player->state_mutex);
    if (shown && pending_endpoint && pending_eof)
        video_player_handle_terminal_eof(player);
    else
        video_player_restore_paused_seek_target(player, target_ms);
    return output_error;
}

static ErrorCode video_player_seek_ms(VideoPlayer *player, gint64 value_ms, gboolean relative) {
    if (!player || !video_player_has_video(player)) {
        return ERROR_INVALID_ARGS;
    }

    if (relative && value_ms == 0) {
        return ERROR_NONE;
    }

    gboolean was_playing = video_player_is_playing(player);
    gboolean restart_from_eof = !was_playing && video_player_is_eof_ended(player);

    if (was_playing || restart_from_eof) {
        g_mutex_lock(&player->state_mutex);
        guint timer_id = player->timer_id;
        player->timer_id = 0;
        g_mutex_unlock(&player->state_mutex);
        if (timer_id != 0) {
            g_source_remove(timer_id);
        }
        video_player_stop_worker_internal(player, FALSE);
    }

    if (!player->format_context || !player->codec_context || player->video_stream_index < 0 ||
        !player->format_context->streams || !player->format_context->streams[player->video_stream_index]) {
        if (was_playing) {
            video_player_resume_playback_loop(player);
        }
        return ERROR_INVALID_ARGS;
    }

    gint64 current_ms, duration_ms;
    video_player_get_progress(player, &current_ms, &duration_ms);
    if (relative && restart_from_eof)
        current_ms = video_player_current_position_ms(player);
    gint64 target_ms =
        video_player_seek_target_ms(relative ? current_ms : 0, value_ms, duration_ms);
    g_mutex_lock(&player->state_mutex);
    gboolean retry_endpoint = !relative && duration_ms > 0 && target_ms == duration_ms &&
                              player->endpoint_preview_pending;
    gboolean retry_eof = retry_endpoint && player->endpoint_preview_eof;
    g_mutex_unlock(&player->state_mutex);
    if (target_ms == current_ms && !retry_endpoint) {
        if (was_playing) {
            return video_player_resume_playback_loop(player);
        }
        return ERROR_NONE;
    }

    ErrorCode seek_result = video_player_seek_to_ms(player, target_ms);
    if (seek_result != ERROR_NONE) {
        if (was_playing) {
            ErrorCode resume_result = video_player_resume_playback_loop(player);
            /* Resume errors (e.g. terminal output failure) take precedence over seek errors. */
            if (resume_result != ERROR_NONE) {
                return resume_result;
            }
        }
        return seek_result == ERROR_INVALID_ARGS ? ERROR_INVALID_IMAGE : seek_result;
    }

    video_player_reset_timing_state(player);
    g_mutex_lock(&player->state_mutex);
    player->at_media_origin = FALSE;
    player->paused_pts_ms = was_playing || retry_eof ? G_MININT64 : target_ms;
    player->fallback_pts_ms = target_ms;
    player->rewind_needs_resync = TRUE;
    player->fixed_frame_valid = FALSE;
    video_player_clear_text_cache(player);
    g_mutex_unlock(&player->state_mutex);

    /* Preroll at the exact end would discard every frame, including the last one. */
    if (was_playing && (relative || duration_ms <= 0 || target_ms < duration_ms)) {
        return video_player_resume_at(player, target_ms);
    }
    if (!relative && duration_ms > 0 && target_ms == duration_ms) {
        return video_player_present_endpoint_preview(player, target_ms, was_playing || retry_eof);
    }
    ErrorCode output_error = ERROR_NONE;
    gboolean ready = video_player_render_seek_preview(player, target_ms) == PREVIEW_READY;
    if (ready) {
        video_player_render_frame(player, &output_error);
        video_player_restore_paused_seek_target(player, target_ms);
    }
    return output_error;
}

ErrorCode video_player_seek_relative_ms(VideoPlayer *player, gint64 delta_ms) {
    return video_player_seek_ms(player, delta_ms, TRUE);
}

ErrorCode video_player_seek_absolute_ms(VideoPlayer *player, gint64 position_ms) {
    return video_player_seek_ms(player, position_ms, FALSE);
}

gboolean video_player_is_playing(const VideoPlayer *player) {
    if (!player) {
        return FALSE;
    }

    /* Cast away const only to acquire the internal mutex for a stable read. */
    VideoPlayer *mutable_player = (VideoPlayer*)player;
    g_mutex_lock(&mutable_player->state_mutex);
    gboolean is_playing = mutable_player->is_playing;
    g_mutex_unlock(&mutable_player->state_mutex);
    return is_playing;
}

gboolean video_player_has_video(const VideoPlayer *player) {
    if (!player) {
        return FALSE;
    }

    /* Cast away const only to acquire the internal mutex for a stable read. */
    VideoPlayer *mutable_player = (VideoPlayer*)player;
    g_mutex_lock(&mutable_player->state_mutex);
    gboolean has_video = mutable_player->has_video;
    g_mutex_unlock(&mutable_player->state_mutex);
    return has_video;
}

void video_player_get_progress(VideoPlayer *player, gint64 *position_ms, gint64 *duration_ms) {
    gint64 duration = 0;
    if (player && player->format_context && player->format_context->duration > 0) {
        duration =
            av_rescale_q(player->format_context->duration, AV_TIME_BASE_Q, (AVRational){1, 1000});
    }

    if (position_ms) {
        gint64 position = video_player_current_position_ms(player);
        if (duration > 0 && video_player_is_eof_ended(player))
            position = duration;
        *position_ms = position;
    }
    if (duration_ms)
        *duration_ms = duration;
}

gboolean video_player_contains_frame_cell(VideoPlayer *player, gint col, gint row) {
    if (!player || col <= 0 || row <= 0) return FALSE;
    g_mutex_lock(&player->state_mutex);
    gboolean inside = col >= player->visible_frame_col && row >= player->visible_frame_row &&
        col - player->visible_frame_col < player->visible_frame_width &&
        row - player->visible_frame_row < player->visible_frame_height;
    g_mutex_unlock(&player->state_mutex);
    return inside;
}

gboolean video_player_is_loaded_file(const VideoPlayer *player,
                                     const gchar *filepath) {
    if (!player || !filepath) {
        return FALSE;
    }

    VideoPlayer *mutable_player = (VideoPlayer*)player;
    g_mutex_lock(&mutable_player->state_mutex);
    gboolean matches = mutable_player->filepath &&
                       g_strcmp0(mutable_player->filepath, filepath) == 0;
    g_mutex_unlock(&mutable_player->state_mutex);
    return matches;
}

ErrorCode video_player_update_terminal_size(VideoPlayer *player) {
    if (!player) {
        return ERROR_INVALID_IMAGE;
    }

    g_mutex_lock(&player->render_mutex);
    if (!player->renderer) {
        g_mutex_unlock(&player->render_mutex);
        return ERROR_INVALID_IMAGE;
    }
    ErrorCode result = renderer_update_terminal_size(player->renderer);
    g_mutex_unlock(&player->render_mutex);
    return result;
}

ErrorCode video_player_get_dimensions(const gchar *filepath, gint *width, gint *height) {
    if (!filepath || !width || !height) {
        return ERROR_INVALID_IMAGE;
    }

    video_player_ffmpeg_init_once();
    AVFormatContext *format_context = NULL;
    if (avformat_open_input(&format_context, filepath, NULL, NULL) != 0) {
        return ERROR_INVALID_IMAGE;
    }

    if (avformat_find_stream_info(format_context, NULL) < 0) {
        avformat_close_input(&format_context);
        return ERROR_INVALID_IMAGE;
    }

    gint found_w = 0;
    gint found_h = 0;
    for (unsigned int i = 0; i < format_context->nb_streams; i++) {
        AVCodecParameters *params = format_context->streams[i]->codecpar;
        if (params->codec_type == AVMEDIA_TYPE_VIDEO) {
            found_w = params->width;
            found_h = params->height;
            break;
        }
    }

    avformat_close_input(&format_context);

    if (found_w <= 0 || found_h <= 0) {
        return ERROR_INVALID_IMAGE;
    }

    *width = found_w;
    *height = found_h;
    return ERROR_NONE;
}

GString *video_player_render_thumbnail(ImageRenderer *renderer, const char *filepath) {
    if (!renderer || !filepath)
        return NULL;
    gint cell_w = 0, cell_h = 0, width = 0, height = 0, stride = 0;
    get_terminal_cell_geometry(&cell_w, &cell_h);
    gint64 max_w = (gint64)renderer->config.max_width * cell_w * 2;
    gint64 max_h = (gint64)renderer->config.max_height * cell_h * 2;
    guint8 *pixels = NULL;
    GString *result = NULL;
    if (video_player_get_first_frame_at_scale(filepath, CLAMP(max_w, 0, G_MAXINT),
                                              CLAMP(max_h, 0, G_MAXINT), &pixels, &width, &height,
                                              &stride) == ERROR_NONE) {
        result = renderer_render_image_data(renderer, pixels, width, height, stride, 4);
    }
    av_free(pixels);
    return result;
}

ErrorCode video_player_get_first_frame(const gchar *filepath,
                                       guint8 **pixels,
                                       gint *width,
                                       gint *height,
                                       gint *rowstride) {
    return video_player_get_first_frame_at_scale(filepath, 0, 0, pixels, width, height, rowstride);
}

ErrorCode video_player_get_first_frame_at_scale(const gchar *filepath, gint max_width,
                                                gint max_height, guint8 **pixels, gint *width,
                                                gint *height, gint *rowstride) {
    if (!filepath || !pixels || !width || !height || !rowstride) {
        return ERROR_INVALID_IMAGE;
    }

    *pixels = NULL;
    *width = 0;
    *height = 0;
    *rowstride = 0;

    video_player_ffmpeg_init_once();

    ErrorCode error = ERROR_INVALID_IMAGE;
    AVFormatContext *format_context = NULL;
    AVCodecContext *codec_context = NULL;
    AVFrame *decode_frame = NULL;
    AVFrame *rgba_frame = NULL;
    AVPacket *packet = NULL;
    struct SwsContext *sws_context = NULL;
    guint8 *rgba_buffer = NULL;
    gint video_w = 0;
    gint video_h = 0;
    gboolean frame_ready = FALSE;

    if (avformat_open_input(&format_context, filepath, NULL, NULL) != 0) {
        return ERROR_INVALID_IMAGE;
    }

    if (avformat_find_stream_info(format_context, NULL) < 0) {
        goto cleanup;
    }

    int video_stream_index = -1;
    const AVCodec *decoder = NULL;
    for (unsigned int i = 0; i < format_context->nb_streams; i++) {
        AVCodecParameters *params = format_context->streams[i]->codecpar;
        if (params->codec_type == AVMEDIA_TYPE_VIDEO) {
            decoder = avcodec_find_decoder(params->codec_id);
            if (decoder) {
                video_stream_index = (int)i;
                break;
            }
        }
    }

    if (video_stream_index < 0 || !decoder) {
        goto cleanup;
    }

    codec_context = avcodec_alloc_context3(decoder);
    if (!codec_context) {
        error = ERROR_MEMORY_ALLOC;
        goto cleanup;
    }

    if (avcodec_parameters_to_context(codec_context,
                                      format_context->streams[video_stream_index]->codecpar) < 0) {
        goto cleanup;
    }

    if (avcodec_open2(codec_context, decoder, NULL) < 0) {
        goto cleanup;
    }

    video_w = codec_context->width;
    video_h = codec_context->height;
    if (!video_player_dimensions_within_limits(video_w, video_h)) {
        goto cleanup;
    }

    gint out_w = video_w, out_h = video_h;
    video_player_fit_pixels(&out_w, &out_h, max_width, max_height);

    decode_frame = av_frame_alloc();
    rgba_frame = av_frame_alloc();
    packet = av_packet_alloc();
    if (!decode_frame || !rgba_frame || !packet) {
        error = ERROR_MEMORY_ALLOC;
        goto cleanup;
    }

    int buffer_size = video_player_alloc_rgba_buffer(rgba_frame, out_w, out_h, &rgba_buffer);
    if (buffer_size <= 0) {
        goto cleanup;
    }

#if LIBSWSCALE_VERSION_MAJOR >= 9
    sws_context = sws_alloc_context();
    if (sws_context)
        sws_context->flags = SWS_BILINEAR;
    rgba_frame->width = out_w;
    rgba_frame->height = out_h;
    rgba_frame->format = AV_PIX_FMT_RGBA;
    rgba_frame->color_range = AVCOL_RANGE_JPEG;
    if (!sws_context) {
        goto cleanup;
    }
#endif

    while (!frame_ready) {
        int read_result = av_read_frame(format_context, packet);
        if (read_result < 0) {
            avcodec_send_packet(codec_context, NULL);
        } else if (packet->stream_index == video_stream_index) {
            avcodec_send_packet(codec_context, packet);
            av_packet_unref(packet);
        } else {
            av_packet_unref(packet);
        }

        for (;;) {
            int receive_result = avcodec_receive_frame(codec_context, decode_frame);
            if (receive_result == 0) {
                if (decode_frame->width != video_w ||
                    decode_frame->height != video_h ||
                    decode_frame->format != codec_context->pix_fmt) {
                    break;
                }
#if LIBSWSCALE_VERSION_MAJOR >= 9
                if (sws_scale_frame(sws_context, rgba_frame, decode_frame) < 0)
                    goto cleanup;
#else
                /* The first decoded frame may specify a range absent from the stream header. */
                const AVCodecContext source = {
                    .width = decode_frame->width,
                    .height = decode_frame->height,
                    .pix_fmt = decode_frame->format,
                    .color_range = decode_frame->color_range == AVCOL_RANGE_UNSPECIFIED
                                       ? codec_context->color_range
                                       : decode_frame->color_range,
                };
                sws_context = video_player_create_sws_context(&source, out_w, out_h);
                if (!sws_context)
                    goto cleanup;
                int rows = sws_scale(sws_context, (const uint8_t *const *)decode_frame->data,
                                     decode_frame->linesize, 0, codec_context->height,
                                     rgba_frame->data, rgba_frame->linesize);
                if (rows != out_h)
                    goto cleanup;
#endif
                frame_ready = TRUE;
                break;
            }
            if (receive_result == AVERROR(EAGAIN)) {
                break;
            }
            if (receive_result == AVERROR_EOF) {
                break;
            }
            if (receive_result == AVERROR_INVALIDDATA) {
                break;
            }
            break;
        }

        if (read_result < 0) {
            break;
        }
    }

    if (frame_ready) {
        *pixels = rgba_buffer;
        *width = out_w;
        *height = out_h;
        *rowstride = rgba_frame->linesize[0];
        rgba_buffer = NULL;
        error = ERROR_NONE;
    }

cleanup:
    if (sws_context) {
        sws_freeContext(sws_context);
    }
    if (packet) {
        av_packet_free(&packet);
    }
    if (rgba_frame) {
        av_frame_free(&rgba_frame);
    }
    if (decode_frame) {
        av_frame_free(&decode_frame);
    }
    if (codec_context) {
        avcodec_free_context(&codec_context);
    }
    if (format_context) {
        avformat_close_input(&format_context);
    }
    if (rgba_buffer) {
        av_freep(&rgba_buffer);
    }

    return error;
}

void video_player_destroy(VideoPlayer *player) {
    if (!player) {
        return;
    }

    video_player_stop(player);
    video_player_clear_text_cache(player);
    video_player_clear_decode(player);
    if (player->render_output) {
        g_string_free(player->render_output, TRUE);
        player->render_output = NULL;
    }

    g_free(player->filepath);

    if (player->renderer && player->owns_renderer) {
        renderer_destroy(player->renderer);
    }

    if (player->frame_queue) {
        video_player_queue_clear(player);
        g_queue_free(player->frame_queue);
    }
    if (player->decode_queue) {
        video_player_decode_queue_clear(player);
        g_queue_free(player->decode_queue);
    }
    g_cond_clear(&player->decode_queue_has_items);
    g_cond_clear(&player->decode_queue_has_space);
    g_cond_clear(&player->frame_queue_has_space);
    g_cond_clear(&player->decode_idle_stop);
    g_mutex_clear(&player->queue_mutex);
    g_mutex_clear(&player->state_mutex);
    g_mutex_clear(&player->render_mutex);

    if (g_atomic_int_dec_and_test(&video_player_live_instances)) {
        video_player_debug_close_stream();
    }

    g_free(player);
}
