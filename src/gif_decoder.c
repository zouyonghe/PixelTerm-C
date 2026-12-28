#include "gif_decoder.h"

#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>

/* Playback, Kitty preload and a pause snapshot can each hold decoded and RGBA buffers. */
#define GIF_MAX_PIXELS (10u * 1024 * 1024)

typedef struct {
    guint end, delay_ms;
    gint64 end_ms;
} GifBlock;

static gboolean gif_player_skip_gif_sub_blocks(const guint8 *data, gsize length, gsize *offset) {
    while (*offset < length) {
        guint8 block_size = data[(*offset)++];
        if (block_size == 0) {
            return TRUE;
        }
        if ((gsize)block_size > length - *offset) {
            return FALSE;
        }
        *offset += block_size;
    }
    return FALSE;
}

guint gif_index(const guint8 *data, gsize length, GArray *frames) {
    if (!data || length < 13 ||
        (memcmp(data, "GIF87a", 6) != 0 && memcmp(data, "GIF89a", 6) != 0)) {
        return 0;
    }

    gsize offset = 13;
    guint8 screen_flags = data[10];
    if ((screen_flags & 0x80) != 0) {
        gsize color_table_size = (gsize)3 << ((screen_flags & 0x07) + 1);
        if (color_table_size > length - offset) {
            return 0;
        }
        offset += color_table_size;
    }

    guint frame_count = 0, delay = 100;
    gint64 end_ms = 0;
    while (offset < length) {
        guint8 marker = data[offset++];
        if (marker == 0x3B) {
            return frame_count;
        }
        if (marker == 0x21) {
            if (offset >= length) {
                return 0;
            }
            if (data[offset] == 0xf9 && length - offset >= 7 && data[offset + 1] == 4) {
                guint cs = data[offset + 3] | (data[offset + 4] << 8);
                delay = MAX(cs, 1u) * 10;
            }
            offset++;
            if (!gif_player_skip_gif_sub_blocks(data, length, &offset)) {
                return 0;
            }
            continue;
        }
        if (marker != 0x2C || length - offset < 9) {
            return 0;
        }

        guint8 image_flags = data[offset + 8];
        offset += 9;
        if ((image_flags & 0x80) != 0) {
            gsize color_table_size = (gsize)3 << ((image_flags & 0x07) + 1);
            if (color_table_size > length - offset) {
                return 0;
            }
            offset += color_table_size;
        }
        if (offset >= length) {
            return 0;
        }
        offset++;
        if (!gif_player_skip_gif_sub_blocks(data, length, &offset)) {
            return 0;
        }
        if (frames) {
            if (frame_count >= 1000000)
                return 0;
            end_ms += delay;
            GifBlock block = {offset, delay, end_ms};
            g_array_append_val(frames, block);
            delay = 100;
        }
        frame_count++;
    }
    return 0;
}

/* Keep the stream alive: it owns the compressed bytes shared by both cursors. */
struct GifAnimation {
    GInputStream *stream;
    const guint8 *data;
    GArray *frames;
    guint count;
    GdkPixbufAnimation *legacy;
};

struct GifCursor {
    GifAnimation *animation;
    AVCodecContext *codec;
    AVFrame *frame;
    AVPacket *packet;
    struct SwsContext *scale;
    GdkPixbuf *pixels;
    guint next, delay_ms;
    gint64 origin;
    GdkPixbufAnimationIter *legacy;
};

static GifBlock block_at(GifAnimation *animation, guint index) {
    return g_array_index(animation->frames, GifBlock, index);
}

/* WebP, static images and inputs outside the in-memory budget still need the loader. */
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
GifAnimation *gif_animation_wrap(GdkPixbufAnimation *legacy) {
    if (!legacy)
        return NULL;
    GifAnimation *animation = g_new0(GifAnimation, 1);
    animation->legacy = legacy;
    return animation;
}

GifAnimation *gif_animation_load(GInputStream *stream, const guint8 *data, gsize length) {
    GArray *frames = g_array_new(FALSE, FALSE, sizeof(GifBlock));
    guint count = gif_index(data, length, frames);
    if (count > 1) {
        guint width = data[6] | (data[7] << 8);
        guint height = data[8] | (data[9] << 8);
        if (!width || !height || width > GIF_MAX_PIXELS / height) {
            g_array_unref(frames);
            return NULL;
        }
    }
    if (count > 1 && length <= 64 * 1024 * 1024 && avcodec_find_decoder(AV_CODEC_ID_GIF)) {
        GifAnimation *animation = g_new0(GifAnimation, 1);
        animation->stream = g_object_ref(stream);
        animation->data = data;
        animation->frames = frames;
        animation->count = count;
        return animation;
    }
    g_array_unref(frames);
    GifAnimation *animation =
        gif_animation_wrap(gdk_pixbuf_animation_new_from_stream(stream, NULL, NULL));
    if (animation)
        animation->count = count;
    return animation;
}

gboolean gif_animation_is_animated(GifAnimation *animation) {
    return !animation->legacy || !gdk_pixbuf_animation_is_static_image(animation->legacy);
}

guint gif_animation_frames(GifAnimation *animation) {
    return animation->count;
}

void gif_animation_free(GifAnimation *animation) {
    g_clear_object(&animation->legacy);
    g_clear_object(&animation->stream);
    g_clear_pointer(&animation->frames, g_array_unref);
    g_free(animation);
}

void gif_cursor_free(GifCursor *cursor) {
    g_clear_object(&cursor->legacy);
    g_clear_object(&cursor->pixels);
    sws_freeContext(cursor->scale);
    av_frame_free(&cursor->frame);
    av_packet_free(&cursor->packet);
    avcodec_free_context(&cursor->codec);
    g_free(cursor);
}

static gboolean decode_to(GifCursor *cursor, guint target) {
    GifAnimation *animation = cursor->animation;
    AVFrame *frame = cursor->frame;
    if (target + 1 < cursor->next) {
        avcodec_flush_buffers(cursor->codec);
        cursor->next = 0;
    }
    /* Partial frames depend on the disposal state of every preceding image. */
    while (cursor->next <= target) {
        guint start = cursor->next ? block_at(animation, cursor->next - 1).end : 0;
        guint size = block_at(animation, cursor->next).end - start;
        if (av_new_packet(cursor->packet, size) < 0)
            return FALSE;
        memcpy(cursor->packet->data, animation->data + start, size);
        int result = avcodec_send_packet(cursor->codec, cursor->packet);
        av_packet_unref(cursor->packet);
        if (result < 0 || avcodec_receive_frame(cursor->codec, frame) < 0)
            return FALSE;
        cursor->next++;
    }
    if (!cursor->pixels) {
        cursor->pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, frame->width, frame->height);
        cursor->scale = sws_getContext(frame->width, frame->height, frame->format, frame->width,
                                       frame->height, AV_PIX_FMT_RGBA, SWS_POINT, NULL, NULL, NULL);
    }
    if (!cursor->scale || !cursor->pixels || frame->width != gdk_pixbuf_get_width(cursor->pixels) ||
        frame->height != gdk_pixbuf_get_height(cursor->pixels))
        return FALSE;
    guint8 *dst[4] = {gdk_pixbuf_get_pixels(cursor->pixels)};
    int stride[4] = {gdk_pixbuf_get_rowstride(cursor->pixels)};
    int rows = sws_scale(cursor->scale, (const guint8 *const *)frame->data, frame->linesize, 0,
                         frame->height, dst, stride);
    av_frame_unref(frame);
    if (rows != gdk_pixbuf_get_height(cursor->pixels))
        return FALSE;
    cursor->delay_ms = block_at(animation, target).delay_ms;
    return TRUE;
}

GifCursor *gif_cursor_new(GifAnimation *animation, gboolean synthetic) {
    if (!animation)
        return NULL;
    GifCursor *cursor = g_new0(GifCursor, 1);
    cursor->animation = animation;
    if (animation->legacy) {
        GTimeVal origin = {0, 0};
        cursor->legacy =
            gdk_pixbuf_animation_get_iter(animation->legacy, synthetic ? &origin : NULL);
        if (cursor->legacy)
            return cursor;
    } else {
        const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_GIF);
        cursor->codec = avcodec_alloc_context3(codec);
        cursor->frame = av_frame_alloc();
        cursor->packet = av_packet_alloc();
        if (cursor->codec && cursor->frame && cursor->packet) {
            cursor->codec->max_pixels = GIF_MAX_PIXELS;
            if (avcodec_open2(cursor->codec, codec, NULL) >= 0 && decode_to(cursor, 0)) {
                cursor->origin = g_get_monotonic_time();
                return cursor;
            }
        }
    }
    gif_cursor_free(cursor);
    return NULL;
}

GifCursor *gif_animation_start(GifAnimation *animation) {
    GifCursor *cursor = gif_cursor_new(animation, FALSE);
    if (cursor || !animation->stream)
        return cursor;
    /* FFmpeg reads the indexed bytes, so the original stream is still at offset zero. */
    animation->legacy = gdk_pixbuf_animation_new_from_stream(animation->stream, NULL, NULL);
    return animation->legacy ? gif_cursor_new(animation, FALSE) : NULL;
}

gboolean gif_cursor_advance(GifCursor *cursor, gint64 position_us) {
    if (cursor->legacy) {
        GTimeVal time = {position_us / G_USEC_PER_SEC, position_us % G_USEC_PER_SEC};
        return gdk_pixbuf_animation_iter_advance(cursor->legacy, position_us < 0 ? NULL : &time);
    }
    if (position_us < 0)
        position_us = g_get_monotonic_time() - cursor->origin;
    GifAnimation *animation = cursor->animation;
    guint lo = 0, hi = animation->frames->len;
    gint64 ms = position_us / 1000 % block_at(animation, hi - 1).end_ms;
    while (lo < hi) {
        guint mid = lo + (hi - lo) / 2;
        if (ms < block_at(animation, mid).end_ms)
            hi = mid;
        else
            lo = mid + 1;
    }
    if (cursor->next == lo + 1 || !cursor->pixels)
        return FALSE;
    if (decode_to(cursor, lo))
        return TRUE;
    g_clear_object(&cursor->pixels);
    return FALSE;
}

GdkPixbuf *gif_cursor_frame(GifCursor *cursor) {
    return cursor->legacy ? gdk_pixbuf_animation_iter_get_pixbuf(cursor->legacy) : cursor->pixels;
}

gint gif_cursor_delay(GifCursor *cursor) {
    if (cursor->legacy)
        return gdk_pixbuf_animation_iter_get_delay_time(cursor->legacy);
    return cursor->delay_ms;
}
G_GNUC_END_IGNORE_DEPRECATIONS
