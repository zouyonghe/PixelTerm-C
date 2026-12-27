#include <errno.h>
#include <glib.h>
#include <inttypes.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>

enum { OUTPUT_WIDTH = 120, OUTPUT_HEIGHT = 68 };

typedef struct {
    struct SwsContext *decode_scale;
    struct SwsContext *render_scale;
    AVFrame *intermediate;
    AVFrame *output;
    gboolean two_stage;
    guint frames;
    guint64 hash;
    int source_width;
    int source_height;
    enum AVPixelFormat source_format;
} Conversion;

static int hash_decoded_frame(Conversion *conversion, const AVFrame *source) {
    if (source->width != conversion->source_width || source->height != conversion->source_height ||
        source->format != conversion->source_format)
        return 1;
    AVFrame *intermediate = conversion->two_stage ? conversion->intermediate : conversion->output;
    int rows =
        sws_scale(conversion->decode_scale, (const uint8_t *const *)source->data, source->linesize,
                  0, source->height, intermediate->data, intermediate->linesize);
    int expected_rows = conversion->two_stage ? intermediate->height : conversion->output->height;
    if (rows != expected_rows)
        return 1;
    if (conversion->two_stage &&
        sws_scale(conversion->render_scale, (const uint8_t *const *)intermediate->data,
                  intermediate->linesize, 0, intermediate->height, conversion->output->data,
                  conversion->output->linesize) != OUTPUT_HEIGHT)
        return 1;

    for (int y = 0; y < OUTPUT_HEIGHT; y++) {
        const guint8 *row = conversion->output->data[0] + y * conversion->output->linesize[0];
        for (int x = 0; x < OUTPUT_WIDTH * 4; x++) {
            conversion->hash ^= row[x];
            conversion->hash *= G_GUINT64_CONSTANT(1099511628211);
        }
    }
    conversion->frames++;
    return 0;
}

static int receive_frames(AVCodecContext *decoder, Conversion *conversion) {
    AVFrame *frame = av_frame_alloc();
    if (!frame)
        return 1;
    int status = 0;
    for (;;) {
        int result = avcodec_receive_frame(decoder, frame);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
            break;
        if (result < 0 || hash_decoded_frame(conversion, frame)) {
            status = 1;
            break;
        }
        av_frame_unref(frame);
    }
    av_frame_free(&frame);
    return status;
}

static int benchmark(const char *path, gboolean two_stage) {
    AVFormatContext *format = NULL;
    AVCodecContext *decoder = NULL;
    AVPacket *packet = NULL;
    Conversion conversion = {.two_stage = two_stage,
                             .hash = G_GUINT64_CONSTANT(14695981039346656037)};
    int status = 1;
    int stream_index = -1;
    if (avformat_open_input(&format, path, NULL, NULL) < 0 ||
        avformat_find_stream_info(format, NULL) < 0)
        goto cleanup;
    for (unsigned i = 0; i < format->nb_streams; i++) {
        if (format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            stream_index = (int)i;
            break;
        }
    }
    if (stream_index < 0)
        goto cleanup;

    AVCodecParameters *parameters = format->streams[stream_index]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(parameters->codec_id);
    decoder = codec ? avcodec_alloc_context3(codec) : NULL;
    if (!decoder || avcodec_parameters_to_context(decoder, parameters) < 0 ||
        avcodec_open2(decoder, codec, NULL) < 0)
        goto cleanup;

    if (decoder->width <= 0 || decoder->height <= 0 || !sws_isSupportedInput(decoder->pix_fmt))
        goto cleanup;

    conversion.source_width = decoder->width;
    conversion.source_height = decoder->height;
    conversion.source_format = decoder->pix_fmt;

    conversion.decode_scale = sws_getContext(decoder->width, decoder->height, decoder->pix_fmt,
                                             two_stage ? decoder->width : OUTPUT_WIDTH,
                                             two_stage ? decoder->height : OUTPUT_HEIGHT,
                                             AV_PIX_FMT_RGBA, SWS_BILINEAR, NULL, NULL, NULL);
    if (!conversion.decode_scale)
        goto cleanup;
    conversion.output = av_frame_alloc();
    if (!conversion.output)
        goto cleanup;
    conversion.output->format = AV_PIX_FMT_RGBA;
    conversion.output->width = OUTPUT_WIDTH;
    conversion.output->height = OUTPUT_HEIGHT;
    if (av_frame_get_buffer(conversion.output, 32) < 0)
        goto cleanup;
    if (two_stage) {
        conversion.intermediate = av_frame_alloc();
        if (!conversion.intermediate)
            goto cleanup;
        conversion.intermediate->format = AV_PIX_FMT_RGBA;
        conversion.intermediate->width = decoder->width;
        conversion.intermediate->height = decoder->height;
        if (av_frame_get_buffer(conversion.intermediate, 32) < 0)
            goto cleanup;
        conversion.render_scale =
            sws_getContext(decoder->width, decoder->height, AV_PIX_FMT_RGBA, OUTPUT_WIDTH,
                           OUTPUT_HEIGHT, AV_PIX_FMT_RGBA, SWS_BILINEAR, NULL, NULL, NULL);
        if (!conversion.render_scale)
            goto cleanup;
    }
    packet = av_packet_alloc();
    if (!packet)
        goto cleanup;

    gint64 start = g_get_monotonic_time();
    int read_result;
    while ((read_result = av_read_frame(format, packet)) >= 0) {
        if (packet->stream_index == stream_index) {
            int result = avcodec_send_packet(decoder, packet);
            if (result == AVERROR(EAGAIN)) {
                if (receive_frames(decoder, &conversion)) {
                    av_packet_unref(packet);
                    goto cleanup;
                }
                result = avcodec_send_packet(decoder, packet);
            }
            if (result < 0 || receive_frames(decoder, &conversion)) {
                av_packet_unref(packet);
                goto cleanup;
            }
        }
        av_packet_unref(packet);
    }
    if (read_result != AVERROR_EOF)
        goto cleanup;
    if (avcodec_send_packet(decoder, NULL) < 0 || receive_frames(decoder, &conversion) ||
        conversion.frames == 0)
        goto cleanup;
    gint64 elapsed = g_get_monotonic_time() - start;
    struct rusage usage;
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        goto cleanup;
    printf("ms=%.3f frames=%u output=%dx%d path=%s hash=%016" PRIx64 " rss=%ld\n", elapsed / 1000.0,
           conversion.frames, OUTPUT_WIDTH, OUTPUT_HEIGHT, two_stage ? "two-stage" : "direct",
           (uint64_t)conversion.hash, usage.ru_maxrss);
    status = 0;

cleanup:
    av_packet_free(&packet);
    avcodec_free_context(&decoder);
    avformat_close_input(&format);
    sws_freeContext(conversion.decode_scale);
    sws_freeContext(conversion.render_scale);
    av_frame_free(&conversion.intermediate);
    av_frame_free(&conversion.output);
    return status;
}

int main(int argc, char **argv) {
    if (argc != 3 || (strcmp(argv[1], "direct") && strcmp(argv[1], "two-stage"))) {
        fprintf(stderr, "usage: sws direct|two-stage /path/to/video\n");
        return 2;
    }
    return benchmark(argv[2], !strcmp(argv[1], "two-stage"));
}
