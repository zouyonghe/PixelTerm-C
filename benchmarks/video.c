#include <libavformat/avformat.h>
#include <libavutil/mem.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>

#include "kitty_graphics.h"
#include "renderer.h"
#include "terminal_output.h"
#include "video_player.h"
#include "video_player_queue_internal.h"

typedef struct {
    GString *initial_output;
    gboolean capturing;
} PlaybackCapture;

static gssize capture_write(gpointer data, const char *bytes, gsize length) {
    PlaybackCapture *capture = data;
    if (capture && capture->capturing && capture->initial_output && length > 0)
        g_string_append_len(capture->initial_output, bytes, length);
    return (gssize)length;
}

static gboolean discard_flush(gpointer data) {
    (void)data;
    return TRUE;
}

static void playback_capture_reset(PlaybackCapture *capture) {
    capture->capturing = FALSE;
    if (capture->initial_output) {
        g_string_free(capture->initial_output, TRUE);
        capture->initial_output = NULL;
    }
}

static gboolean has_valid_kitty_size(const char *payload, gint max_width, gint max_height) {
    gint pixel_width = 0, pixel_height = 0;
    const char *kitty_size = payload ? strstr(payload, "s=") : NULL;
    return kitty_size && sscanf(kitty_size, "s=%d,v=%d", &pixel_width, &pixel_height) == 2 &&
           pixel_width > 0 && pixel_height > 0 && pixel_width <= max_width &&
           pixel_height <= max_height;
}

static gboolean is_generated_fixture(const char *path) {
    AVFormatContext *format = NULL;
    gboolean valid = FALSE;
    if (avformat_open_input(&format, path, NULL, NULL) < 0 ||
        avformat_find_stream_info(format, NULL) < 0)
        goto cleanup;
    for (unsigned i = 0; i < format->nb_streams; i++) {
        AVStream *stream = format->streams[i];
        if (stream->codecpar->codec_type != AVMEDIA_TYPE_VIDEO)
            continue;
        valid = stream->nb_frames == 24 && stream->avg_frame_rate.num == 24 &&
                stream->avg_frame_rate.den == 1;
        break;
    }
cleanup:
    avformat_close_input(&format);
    return valid;
}

static void print_rss(void) {
    struct rusage usage;
    if (getrusage(RUSAGE_SELF, &usage) == 0)
        printf("rss=%ld ", usage.ru_maxrss);
}

static int benchmark_playback(const char *mode, const char *path) {
    gboolean vivid = !strcmp(mode, "play-vivid");
    gboolean gamma = !strcmp(mode, "play-gamma");
    if (!is_generated_fixture(path)) {
        g_printerr("video: input must be generated 24-frame 24fps fixture: %s\n", path);
        return 1;
    }
    PlaybackCapture capture = {.initial_output = g_string_new(NULL), .capturing = TRUE};
    TerminalSink sink = {.write = capture_write, .flush = discard_flush, .data = &capture};
    terminal_output_set_sink(&sink);
    RenderProfile profile = {.protocol = RENDER_PROTOCOL_KITTY,
                             .kitty_transfer = KITTY_TRANSFER_DIRECT,
                             .gamma = gamma ? 1.5 : 1,
                             .work_factor = 9,
                             .color_enhance = vivid ? COLOR_ENHANCE_VIVID : COLOR_ENHANCE_OFF};
    VideoPlayer *player = video_player_new(&profile);
    if (!player || !player->renderer) {
        playback_capture_reset(&capture);
        video_player_destroy(player);
        terminal_output_set_sink(NULL);
        return 1;
    }

    player->renderer->config.max_width = 128;
    player->renderer->config.max_height = 36;
    if (video_player_load(player, path) != ERROR_NONE) {
        playback_capture_reset(&capture);
        video_player_destroy(player);
        terminal_output_set_sink(NULL);
        return 1;
    }
    video_player_set_render_area(player, 128, 36, 1, 36, 128, 36);
    if (!vivid && !gamma)
        player->kitty_direct_image_id = 42;

    gint cell_width = 0, cell_height = 0;
    gdouble cell_ratio = 0.5;
    get_terminal_cell_metrics(&cell_width, &cell_height, &cell_ratio);
    gint expected_cols = 128, expected_rows = 36;
    chafa_calc_canvas_geometry(player->video_width, player->video_height, &expected_cols,
                               &expected_rows, cell_ratio, TRUE, FALSE);

    gint64 start = g_get_monotonic_time();
    if (video_player_play(player) != ERROR_NONE) {
        playback_capture_reset(&capture);
        video_player_destroy(player);
        terminal_output_set_sink(NULL);
        return 1;
    }
    capture.capturing = FALSE;

    guint32 checksums[24] = {0};
    gboolean seen[24] = {FALSE};
    guint frames = 0;
    gint width = 0, height = 0;
    g_mutex_lock(&player->state_mutex);
    gboolean presented_first = player->clock_started;
    gint64 presented_pts_ms = player->clock_start_pts_ms;
    gint presented_width = player->visible_frame_width;
    gint presented_height = player->visible_frame_height;
    g_mutex_unlock(&player->state_mutex);
    if (presented_first) {
        gint index = (presented_pts_ms * 24 + 500) / 1000;
        const char *kitty = strstr(capture.initial_output->str, "\033_G");
        gboolean valid =
            index >= 0 && index < 24 && kitty && presented_width == expected_cols &&
            presented_height == expected_rows &&
            has_valid_kitty_size(kitty, expected_cols * cell_width, expected_rows * cell_height);
        if (!valid) {
            playback_capture_reset(&capture);
            video_player_destroy(player);
            terminal_output_set_sink(NULL);
            return 1;
        }
        width = presented_width;
        height = presented_height;
        checksums[index] = (guint32)g_str_hash(kitty);
        seen[index] = TRUE;
        frames++;
    }
    playback_capture_reset(&capture);

    for (;;) {
        RenderedFrame *frame = video_player_queue_take_first(player);
        g_mutex_lock(&player->queue_mutex);
        g_mutex_lock(&player->state_mutex);
        gboolean done = player->eof_pending && !player->render_in_flight &&
                        g_queue_is_empty(player->decode_queue) &&
                        g_queue_is_empty(player->frame_queue);
        g_mutex_unlock(&player->state_mutex);
        g_mutex_unlock(&player->queue_mutex);
        if (done && !frame)
            break;
        if (!frame) {
            if (g_get_monotonic_time() - start > 30000000) {
                video_player_destroy(player);
                terminal_output_set_sink(NULL);
                return 1;
            }
            g_usleep(100);
            continue;
        }

        gint index = (frame->pts_ms * 24 + 500) / 1000;
        gboolean valid = index >= 0 && index < 24 && !seen[index] && frame->rendered &&
                         frame->rendered->len && frame->pixel_mode == CHAFA_PIXEL_MODE_KITTY &&
                         frame->rendered_width == expected_cols &&
                         frame->rendered_height == expected_rows &&
                         has_valid_kitty_size(frame->rendered->str, expected_cols * cell_width,
                                              expected_rows * cell_height) &&
                         (!!frame->kitty_direct_image_id == !(vivid || gamma));
        if (!valid) {
            video_frame_destroy(frame);
            video_player_destroy(player);
            terminal_output_set_sink(NULL);
            return 1;
        }
        width = frame->rendered_width;
        height = frame->rendered_height;
        checksums[index] = (guint32)g_str_hash(frame->rendered->str);
        seen[index] = TRUE;
        frames++;
        video_frame_destroy(frame);
    }

    gint64 elapsed = g_get_monotonic_time() - start;
    gboolean valid = frames == G_N_ELEMENTS(checksums);
    for (guint i = 0; i < G_N_ELEMENTS(checksums); i++)
        valid = valid && seen[i];
    video_player_destroy(player);
    terminal_output_set_sink(NULL);
    if (!valid)
        return 1;

    guint32 hash = 2166136261u;
    for (guint i = 0; i < G_N_ELEMENTS(checksums); i++)
        hash = (hash ^ checksums[i]) * 16777619u;
    printf("ms=%.3f frames=%u cells=%dx%d mode=%s hash=%u ", elapsed / 1000.0, frames, width,
           height, mode + strlen("play-"), hash);
    print_rss();
    printf("\n");
    return 0;
}

static int benchmark_thumbnail(const char *mode, const char *path) {
    gboolean scaled = !strcmp(mode, "thumbnail-scaled");
    RendererConfig config = {.max_width = 16,
                             .max_height = 8,
                             .preserve_aspect_ratio = TRUE,
                             .color_space = CHAFA_COLOR_SPACE_RGB,
                             .profile = {.protocol = RENDER_PROTOCOL_TEXT,
                                         .work_factor = 6,
                                         .text_symbol_mode = TEXT_SYMBOL_MODE_AUTO,
                                         .gamma = 1.0},
                             .dither_mode = CHAFA_DITHER_MODE_NONE,
                             .color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE,
                             .optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES};
    ImageRenderer *renderer = renderer_create();
    if (!renderer || renderer_initialize(renderer, &config) != ERROR_NONE ||
        renderer_is_graphics_mode(renderer)) {
        renderer_destroy(renderer);
        return 1;
    }

    gint64 start = g_get_monotonic_time();
    gint width = 0, height = 0, stride = 0, rendered_width = 0, rendered_height = 0;
    guint8 *pixels = NULL;
    gsize output_bytes = 0;
    for (guint i = 0; i < 16; i++) {
        ErrorCode error =
            scaled ? video_player_get_first_frame_at_scale(path, 320, 320, &pixels, &width, &height,
                                                           &stride)
                   : video_player_get_first_frame(path, &pixels, &width, &height, &stride);
        if (error != ERROR_NONE || !pixels || width <= 0 || height <= 0 || stride < width * 4) {
            av_free(pixels);
            renderer_destroy(renderer);
            return 1;
        }
        GString *text = renderer_render_image_data(renderer, pixels, width, height, stride, 4);
        if (!text || !text->len || !g_utf8_validate(text->str, text->len, NULL)) {
            if (text)
                g_string_free(text, TRUE);
            av_free(pixels);
            renderer_destroy(renderer);
            return 1;
        }
        renderer_get_rendered_dimensions(renderer, &rendered_width, &rendered_height);
        if (rendered_width <= 0 || rendered_width > config.max_width || rendered_height <= 0 ||
            rendered_height > config.max_height) {
            g_string_free(text, TRUE);
            av_free(pixels);
            renderer_destroy(renderer);
            return 1;
        }
        output_bytes += text->len;
        g_string_free(text, TRUE);
        av_free(pixels);
        pixels = NULL;
    }
    gint64 elapsed = g_get_monotonic_time() - start;
    renderer_destroy(renderer);
    printf("ms=%.3f frames=16 rgba=%dx%d rgba_bytes=%zu cells=%dx%d mode=%s ", elapsed / 1000.0,
           width, height, (gsize)stride * height, rendered_width, rendered_height,
           scaled ? "scaled" : "full");
    print_rss();
    printf(" output_bytes=%zu\n", output_bytes);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 3 || (strcmp(argv[1], "play-off") && strcmp(argv[1], "play-vivid") &&
                      strcmp(argv[1], "play-gamma") && strcmp(argv[1], "thumbnail-full") &&
                      strcmp(argv[1], "thumbnail-scaled"))) {
        fprintf(stderr,
                "usage: video play-off|play-vivid|play-gamma|thumbnail-full|thumbnail-scaled "
                "/path/to/video\n");
        return 2;
    }
    if (!strncmp(argv[1], "play-", 5))
        return benchmark_playback(argv[1], argv[2]);
    return benchmark_thumbnail(argv[1], argv[2]);
}
