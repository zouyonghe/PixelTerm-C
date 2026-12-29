#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>

#include "video_player_decode_internal.h"
#include "video_player_seek_internal.h"

void video_player_queue_push(VideoPlayer *player, RenderedFrame *frame);

static VideoPlayerSeekPreviewHook video_player_seek_preview_hook = NULL;
/* Include interleaved audio packets while walking a long GOP. */
static const gint k_video_player_default_preview_decode_attempts = 2048;
static const gint64 k_preview_budget_us = 75 * G_TIME_SPAN_MILLISECOND;
static const gint k_video_player_max_preview_receive_invaliddata_attempts = 8;
static gint video_player_max_preview_decode_attempts = -1;

void video_player_set_seek_preview_hook_for_test(VideoPlayerSeekPreviewHook hook) {
    video_player_seek_preview_hook = hook;
}

void video_player_set_max_preview_decode_attempts_for_test(gint max_attempts) {
    video_player_max_preview_decode_attempts = max_attempts;
}

gint video_player_get_max_preview_decode_attempts_for_test(void) {
    if (video_player_max_preview_decode_attempts >= 0) {
        return video_player_max_preview_decode_attempts;
    }
    return k_video_player_default_preview_decode_attempts;
}

gint64 video_player_seek_target_ms(gint64 current_ms, gint64 delta_ms, gint64 duration_ms) {
    current_ms = MAX(current_ms, 0);
    gint64 target_ms = delta_ms > G_MAXINT64 - current_ms ? G_MAXINT64 : current_ms + delta_ms;
    if (target_ms < 0) {
        target_ms = 0;
    }
    if (duration_ms > 0 && target_ms > duration_ms) {
        target_ms = duration_ms;
    }
    return target_ms;
}

static gboolean convert_preview(VideoPlayer *player, struct SwsContext *context, gint width,
                                gint height) {
    AVFrame *dst = player->rgba_frame;
    if (!player->rgba_buffer || dst->width != width || dst->height != height) {
        av_freep(&player->rgba_buffer);
        dst->data[0] = NULL;
        dst->linesize[0] = 0;
        dst->width = 0;
        dst->height = 0;
        player->rgba_buffer_size = 0;
        gint size = video_player_alloc_rgba_buffer(dst, width, height, &player->rgba_buffer);
        if (size <= 0)
            return FALSE;
        player->rgba_buffer_size = size;
        dst->width = width;
        dst->height = height;
    }
    AVFrame *src = player->decode_frame;
    return video_player_set_frame_color_range(context, src, player->codec_context->color_range) &&
           sws_scale(context, (const guint8 *const *)src->data, src->linesize, 0, src->height,
                     dst->data, dst->linesize) == height;
}

static gboolean convert_scaled_preview(VideoPlayer *player, const RendererConfig *config) {
    const AVCodecContext *codec = player->codec_context;
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(player->source_pixel_format);
    if (!desc || (desc->flags & (AV_PIX_FMT_FLAG_ALPHA | AV_PIX_FMT_FLAG_PAL)) ||
        codec->width != player->video_width || codec->height != player->video_height ||
        codec->pix_fmt != player->source_pixel_format)
        return FALSE;

    gint cols = config->max_width, rows = config->max_height;
    gint width = player->video_width, height = player->video_height;
    gint cw, ch;
    gdouble ratio;
    get_terminal_cell_metrics(&cw, &ch, &ratio);
    if (config->preserve_aspect_ratio)
        chafa_calc_canvas_geometry(width, height, &cols, &rows, ratio, TRUE, FALSE);
    if (!video_player_fit_pixels(&width, &height, (gint64)cols * cw, (gint64)rows * ch))
        return FALSE;

    /* Chafa resamples text to its symbol grid regardless of physical cell size. */
    if (config->profile.protocol == RENDER_PROTOCOL_TEXT &&
        cols <= width / CHAFA_SYMBOL_WIDTH_PIXELS && rows <= height / CHAFA_SYMBOL_HEIGHT_PIXELS) {
        width = cols * CHAFA_SYMBOL_WIDTH_PIXELS;
        height = rows * CHAFA_SYMBOL_HEIGHT_PIXELS;
    }

    if (!player->preview_context || player->rgba_frame->width != width ||
        player->rgba_frame->height != height) {
        sws_freeContext(player->preview_context);
        player->preview_context = video_player_create_sws_context(codec, width, height);
    }
    return player->preview_context &&
           convert_preview(player, player->preview_context, width, height);
}

static VideoFrame *video_player_build_rendered_frame(VideoPlayer *player, ImageRenderer *renderer,
                                                     gint64 pts_ms, guint generation) {
    AVFrame *rgba = player->rgba_frame;
    GString *rendered = renderer_render_scaled_image_data(
        renderer, rgba->data[0], rgba->width, rgba->height, rgba->linesize[0], 4,
        player->video_width, player->video_height);
    if (!rendered) {
        return NULL;
    }

    gint rendered_w = 0;
    gint rendered_h = 0;
    ChafaPixelMode pixel_mode = CHAFA_PIXEL_MODE_SYMBOLS;
    renderer_get_rendered_dimensions(renderer, &rendered_w, &rendered_h);
    if (renderer->canvas_config) {
        pixel_mode = chafa_canvas_config_get_pixel_mode(renderer->canvas_config);
    }

    VideoFrame *frame = g_new0(VideoFrame, 1);
    if (!frame) {
        g_string_free(rendered, TRUE);
        return NULL;
    }
    frame->rendered = rendered;
    frame->rendered_width = rendered_w;
    frame->rendered_height = rendered_h;
    frame->pts_ms = pts_ms;
    frame->pixel_mode = pixel_mode;
    frame->generation = generation;
    return frame;
}

static gboolean video_player_seek_preview_read_and_send_packet(VideoPlayer *player) {
    if (!player) {
        return FALSE;
    }
    if (player->draining) {
        return TRUE;
    }

    int read_result = av_read_frame(player->format_context, player->packet);
    if (read_result == AVERROR_EXIT)
        return FALSE;
    if (read_result < 0) {
        player->draining = TRUE;
        return avcodec_send_packet(player->codec_context, NULL) >= 0;
    }

    if (player->packet->stream_index != player->video_stream_index) {
        av_packet_unref(player->packet);
        return FALSE;
    }

    int send_result = avcodec_send_packet(player->codec_context, player->packet);
    av_packet_unref(player->packet);
    return send_result >= 0;
}

static gboolean video_player_seek_preview_receive_frame(VideoPlayer *player,
                                                        gint64 *preview_pts_ms) {
    if (!player || !preview_pts_ms) {
        return FALSE;
    }

    gint invaliddata_attempts = 0;
    for (;;) {
        int receive_result = avcodec_receive_frame(player->codec_context, player->decode_frame);
        if (receive_result == 0) {
            if (!video_player_frame_layout_matches(player, player->decode_frame)) {
                return FALSE;
            }
            int64_t best_pts = player->decode_frame->best_effort_timestamp;
            gint64 decoded_pts_ms = video_player_rescale_pts_ms(player, best_pts);
            if (decoded_pts_ms != G_MININT64) {
                *preview_pts_ms = decoded_pts_ms;
            }
            return TRUE;
        }
        if (receive_result == AVERROR(EAGAIN)) {
            return FALSE;
        }
        if (receive_result == AVERROR_EOF) {
            return FALSE;
        }
        if (receive_result == AVERROR_INVALIDDATA && !player->draining) {
            invaliddata_attempts++;
            if (invaliddata_attempts >= k_video_player_max_preview_receive_invaliddata_attempts) {
                return FALSE;
            }
            continue;
        }
        return FALSE;
    }
}

static gboolean video_player_decode_seek_preview_frame(VideoPlayer *player,
                                                       gint64 target_ms,
                                                       gint64 *preview_pts_ms) {
    if (!player || !preview_pts_ms || !player->format_context || !player->codec_context || !player->packet ||
        !player->decode_frame || !player->rgba_frame || !player->sws_context) {
        return FALSE;
    }

    AVFrame *previous = av_frame_alloc();
    if (!previous)
        return FALSE;
    gboolean have_previous = FALSE;
    gint max_attempts = video_player_get_max_preview_decode_attempts_for_test();
    *preview_pts_ms = target_ms;
    for (gint attempts = 0; attempts < max_attempts; attempts++) {
        if (video_player_io_should_interrupt(player))
            break;
        if (!video_player_seek_preview_read_and_send_packet(player)) {
            if (!player->draining) {
                continue;
            }
            break;
        }

        gint64 pts_ms = target_ms;
        if (!video_player_seek_preview_receive_frame(player, &pts_ms)) {
            if (player->draining)
                break;
            continue;
        }
        if (pts_ms == target_ms || (pts_ms > target_ms && !have_previous)) {
            *preview_pts_ms = pts_ms;
            av_frame_free(&previous);
            return TRUE;
        }
        if (pts_ms > target_ms) {
            break;
        }
        /* Retain the frame covering the target, including gaps and the final frame. */
        AVFrame *swap = previous;
        previous = player->decode_frame;
        player->decode_frame = swap;
        *preview_pts_ms = pts_ms;
        have_previous = TRUE;
    }
    if (have_previous) {
        av_frame_free(&player->decode_frame);
        player->decode_frame = previous;
    } else {
        av_frame_free(&previous);
    }
    return have_previous;
}

VideoPreviewResult video_player_render_seek_preview(VideoPlayer *player, gint64 target_ms) {
    if (!player) {
        return PREVIEW_FAILED;
    }
    if (video_player_seek_preview_hook) {
        return video_player_seek_preview_hook(player, target_ms);
    }
    if (!player->renderer || !player->format_context || !player->codec_context || !player->packet ||
        !player->decode_frame || !player->rgba_frame || !player->sws_context) {
        return PREVIEW_FAILED;
    }

    gint64 preview_pts_ms = target_ms;
    /* Workers are joined during preview. Share the UI budget with blocking demux reads. */
    gint64 deadline = g_get_monotonic_time() + k_preview_budget_us;
    atomic_store_explicit(&player->preview_deadline_us, deadline, memory_order_release);
    gboolean decoded = video_player_decode_seek_preview_frame(player, target_ms, &preview_pts_ms);
    atomic_store_explicit(&player->preview_deadline_us, 0, memory_order_release);
    if (g_get_monotonic_time() >= deadline)
        return PREVIEW_TIMEOUT;
    if (!decoded || g_atomic_int_get(&player->worker_stop)) {
        return PREVIEW_FAILED;
    }

    VideoFrame *frame = NULL;
    RendererConfig fallback;
    gboolean text = video_player_preview_text_config(player, &fallback);
    g_mutex_lock(&player->render_mutex);
    ImageRenderer *renderer = text ? renderer_create() : player->renderer;
    ErrorCode status =
        text ? renderer_initialize(renderer, &fallback) : renderer_update_terminal_size(renderer);
    if (status == ERROR_NONE) {
        gboolean layout_valid = FALSE;
        gint max_width = 0;
        gint max_height = 0;
        g_mutex_lock(&player->state_mutex);
        layout_valid = player->render_layout_valid;
        max_width = player->render_max_width;
        max_height = player->render_max_height;
        g_mutex_unlock(&player->state_mutex);
        if (layout_valid) {
            renderer->config.max_width = text ? MIN(max_width, fallback.max_width) : max_width;
            renderer->config.max_height = max_height;
        }
        gboolean converted = layout_valid && convert_scaled_preview(player, &renderer->config);
        if (!converted) {
            sws_freeContext(player->preview_context);
            player->preview_context = NULL;
            converted = convert_preview(player, player->sws_context, player->video_width,
                                        player->video_height);
        }
        if (converted) {
            frame = video_player_build_rendered_frame(
                player, renderer, preview_pts_ms,
                (guint)g_atomic_int_get(&player->playback_generation));
        }
    }
    if (text && renderer)
        renderer_destroy(renderer);
    g_mutex_unlock(&player->render_mutex);

    if (!frame) {
        return PREVIEW_FAILED;
    }
    video_player_queue_push(player, frame);
    return PREVIEW_READY;
}
