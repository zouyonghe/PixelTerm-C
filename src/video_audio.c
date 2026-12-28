#include "video_audio.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
#include <string.h>

#include "process_env.h"
#include "terminal_output.h"
#include "terminal_probe.h"
#include "video_player_clock_internal.h"
#include "video_player_debug_internal.h"
#ifdef HAVE_SDL3_AUDIO
#include <SDL3/SDL_init.h>
#endif

enum { RATE = 48000, FRAME_BYTES = 4, LEAD_MS = 60 };

typedef struct VideoAudio {
    AVFormatContext *input;
    AVCodecContext *decoder;
    AVFrame *frame, *pcm;
    AVPacket *packet;
    SwrContext *swr;
    int stream;
    guint timer;
    gboolean started, draining;
    gboolean bel2;
    guint32 sequence;
    gint64 next_ms;
#ifdef HAVE_SDL3_AUDIO
    SDL_AudioStream *output;
    gint gain_percent;
#endif
} VideoAudio;

static gboolean probe_complete(const char *replies) {
    const char *da = strstr(replies, "\033[?");
    return da && strchr(da, 'c');
}

static gboolean parse_bel2_ok_fields(const char *start, gsize length) {
    g_autofree char *body = g_strndup(start, length);
    g_auto(GStrv) fields = g_strsplit(body, ",", -1);
    gboolean play = FALSE, pcm = FALSE, rate = FALSE, direct = FALSE, stereo = FALSE;
    for (int i = 0; fields[i]; i++) {
        const char *field = fields[i];
        if (!field[0] || field[1] != '=')
            continue;
        g_auto(GStrv) values = g_strsplit(field + 2, "+", -1);
        const char *const *list = (const char *const *)values;
        switch (field[0]) {
        case 'd':
            play = g_strv_contains(list, "play");
            break;
        case 'f':
            pcm = g_strv_contains(list, "s16le");
            break;
        case 'r':
            rate = g_strv_contains(list, "48000");
            break;
        case 't':
            direct = g_strv_contains(list, "d");
            break;
        case 'c':
            stereo = g_ascii_string_to_unsigned(field + 2, 10, 2, 255, NULL, NULL);
            break;
        }
    }
    return play && pcm && rate && direct && stereo &&
           g_strv_contains((const char *const *)fields, "i=1") &&
           g_strv_contains((const char *const *)fields, "v=1");
}

static gint probe_bel2_support(void) {
    if (!terminal_output_flush() || !terminal_output_flush_frame())
        return 0;
    char replies[1024] = {0};
    if (terminal_probe_query_until("\033_Aa=q,i=1\033\\\033[c", TERMINAL_PROBE_SSH_TIMEOUT_MS,
                                   TERMINAL_PROBE_POLL_TIMEOUT_MS, probe_complete, replies,
                                   sizeof replies) <= 0)
        return 0;
    const char *cursor = replies;
    while ((cursor = strstr(cursor, "\033_A")) != NULL) {
        const char *start = cursor + 3;
        const char *st = strstr(start, "\033\\");
        if (!st)
            break;
        const char *end = memchr(start, ';', (gsize)(st - start));
        if (end && st - end == 3 && memcmp(end, ";OK", 3) == 0 &&
            parse_bel2_ok_fields(start, (gsize)(end - start)))
            return 1;
        cursor = st + 2;
    }
    /* Cache negative results only when the terminal completed the DA1 probe. */
    return probe_complete(replies) ? -1 : 0;
}

static gboolean open_output(VideoPlayer *player, VideoAudio *audio) {
    if (pixelterm_is_ssh()) {
        if (pixelterm_getenv("TMUX") || pixelterm_getenv("STY"))
            return FALSE;
        if (player->bel2_support == 0)
            player->bel2_support = probe_bel2_support();
        video_player_debug_log(player, "bel2-probe", player->bel2_support, 0, 0, 0);
        if (player->bel2_support <= 0)
            return FALSE;
        static const char open[] = "\033_Aa=o,i=10,d=out,f=s16le,r=48000,c=2,t=d,q=2\033\\";
        /* Keep ownership once open is attempted so cleanup closes any partially delivered stream.
         */
        audio->bel2 = TRUE;
        if (!terminal_output_write(open, sizeof open - 1)) {
            terminal_output_defer("\033\\", TERMINAL_OUTPUT_RESTORE);
            return FALSE;
        }
        return TRUE;
    }
#ifdef HAVE_SDL3_AUDIO
    SDL_AudioSpec spec = {.freq = RATE, .format = SDL_AUDIO_S16, .channels = 2};
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        return FALSE;
    audio->output = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!audio->output) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return FALSE;
    }
    audio->gain_percent = 100;
    return SDL_ResumeAudioStreamDevice(audio->output);
#else
    return FALSE;
#endif
}

void video_audio_stop(VideoPlayer *player) {
    VideoAudio *audio = g_steal_pointer(&player->audio);
    if (!audio)
        return;
    if (audio->timer)
        g_source_remove(audio->timer);
    if (audio->bel2) {
        static const char close[] = "\033_Aa=x,i=10,q=2\033\\\033_Aa=c,i=10,q=2\033\\";
        if (!terminal_output_write(close, sizeof close - 1)) {
            terminal_output_defer("\033\\\033_Aa=x,i=10,q=2\033\\\033_Aa=c,i=10,q=2\033\\",
                                  TERMINAL_OUTPUT_RESTORE);
        }
    }
#ifdef HAVE_SDL3_AUDIO
    if (audio->output) {
        SDL_DestroyAudioStream(audio->output);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
#endif
    swr_free(&audio->swr);
    av_packet_free(&audio->packet);
    av_frame_free(&audio->frame);
    av_frame_free(&audio->pcm);
    avcodec_free_context(&audio->decoder);
    avformat_close_input(&audio->input);
    g_free(audio);
}

#ifdef HAVE_SDL3_AUDIO
gboolean video_audio_queue_pcm(SDL_AudioStream *stream, const guint8 *pcm, guint bytes) {
    /* Drop stale audio if the device falls behind. Keep a single large decoder frame intact. */
    const guint limit = RATE * FRAME_BYTES / 5; /* 200 ms */
    int queued = SDL_GetAudioStreamQueued(stream);
    if (queued < 0 || bytes > G_MAXINT)
        return FALSE;
    if ((guint)queued > limit - MIN(bytes, limit) && !SDL_ClearAudioStream(stream))
        return FALSE;
    return SDL_PutAudioStreamData(stream, pcm, (int)bytes);
}
#endif

static gboolean send_pcm(VideoAudio *audio, guint8 *pcm, guint bytes) {
    if (audio->bel2) {
#if G_BYTE_ORDER == G_BIG_ENDIAN
        for (guint i = 0; i < bytes / 2; i++)
            ((guint16 *)pcm)[i] = GUINT16_TO_LE(((guint16 *)pcm)[i]);
#endif
        /* Each APC carries at most 4096 base64 characters. */
        while (bytes) {
            guint size = MIN(bytes, 3072u);
            g_autofree char *payload = g_base64_encode(pcm, size);
            g_autofree char *apc =
                g_strdup_printf("\033_Aa=w,i=10,n=%u,q=2;%s\033\\", audio->sequence++, payload);
            if (!terminal_output_write(apc, strlen(apc))) {
                terminal_output_defer("\033\\", TERMINAL_OUTPUT_RESTORE);
                return FALSE;
            }
            pcm += size;
            bytes -= size;
        }
        return TRUE;
    }
#ifdef HAVE_SDL3_AUDIO
    return video_audio_queue_pcm(audio->output, pcm, bytes);
#else
    return FALSE;
#endif
}

static gboolean convert_frame(VideoAudio *audio, gint64 now, gint volume_percent) {
    AVFrame *frame = audio->frame;
    AVFrame *pcm = audio->pcm;
    av_frame_unref(pcm);
    pcm->ch_layout = (AVChannelLayout)AV_CHANNEL_LAYOUT_STEREO;
    pcm->format = AV_SAMPLE_FMT_S16;
    pcm->sample_rate = RATE;
    if (frame->sample_rate <= 0 || frame->nb_samples > 2LL * frame->sample_rate ||
        swr_convert_frame(audio->swr, pcm, frame) < 0)
        return FALSE;
    av_frame_unref(frame);
    int count = pcm->nb_samples;
    if (audio->bel2 && volume_percent < 100) {
        gint16 *samples = (gint16 *)pcm->data[0];
        for (int i = 0; i < count * 2; i++)
            samples[i] = samples[i] * volume_percent / 100;
    }
    gint64 pts = audio->next_ms;
    audio->next_ms = av_sat_add64(pts, av_rescale(count, 1000, RATE));
    if (audio->next_ms <= now)
        return TRUE;
    int skip = CLAMP(av_sat_sub64(now, pts), 0, 2000) * (RATE / 1000);
    return skip >= count ||
           send_pcm(audio, pcm->data[0] + skip * FRAME_BYTES, (count - skip) * FRAME_BYTES);
}

/* A separate demux cursor keeps video read-ahead and dropped frames out of audio timing. */
static gboolean audio_tick(gpointer data) {
    VideoPlayer *player = data;
    VideoAudio *audio = player->audio;
    gint64 now;
    if (!video_player_is_playing(player))
        goto stop;
    if (!video_player_get_target_pts_ms(player, &now))
        return G_SOURCE_CONTINUE;
    gint volume = player->muted ? 0 : player->volume_percent;
#ifdef HAVE_SDL3_AUDIO
    if (audio->output && audio->gain_percent != volume) {
        if (!SDL_SetAudioStreamGain(audio->output, volume / 100.0f))
            goto stop;
        audio->gain_percent = volume;
    }
#endif
    if (!audio->started) {
        audio->started = TRUE;
        audio->next_ms = now;
        if (now > LEAD_MS &&
            av_seek_frame(audio->input, -1, av_rescale(now, 1000, 1), AVSEEK_FLAG_BACKWARD) < 0)
            goto stop;
    }
    /* Bound work per turn so sparse tracks cannot monopolize keyboard input. */
    for (int i = 0; i < 48 && audio->next_ms < av_sat_add64(now, LEAD_MS); i++) {
        /* Keep a future frame across ticks for delayed tracks and timestamp gaps. */
        int result =
            audio->frame->nb_samples ? 0 : avcodec_receive_frame(audio->decoder, audio->frame);
        if (result == 0) {
            if (audio->frame->best_effort_timestamp != AV_NOPTS_VALUE) {
                audio->next_ms = av_rescale_q(audio->frame->best_effort_timestamp,
                                              audio->input->streams[audio->stream]->time_base,
                                              (AVRational){1, 1000});
                if (audio->next_ms >= av_sat_add64(now, LEAD_MS))
                    break;
            }
            if (!convert_frame(audio, now, volume))
                goto stop;
            continue;
        }
        if (result == AVERROR_EOF && audio->next_ms > now)
            return G_SOURCE_CONTINUE;
        if (result != AVERROR(EAGAIN) || audio->draining)
            goto stop;
        result = av_read_frame(audio->input, audio->packet);
        if (result == AVERROR_EOF) {
            audio->draining = TRUE;
            if (avcodec_send_packet(audio->decoder, NULL) < 0)
                goto stop;
        } else if (result < 0)
            goto stop;
        else {
            if (audio->packet->stream_index == audio->stream &&
                avcodec_send_packet(audio->decoder, audio->packet) < 0)
                goto stop;
            av_packet_unref(audio->packet);
        }
    }
    return G_SOURCE_CONTINUE;
stop:
    audio->timer = 0;
    video_audio_stop(player);
    return G_SOURCE_REMOVE;
}

void video_audio_start(VideoPlayer *player) {
    if (!player->has_audio || !player->filepath || player->audio)
        return;
    VideoAudio *audio = player->audio = g_new0(VideoAudio, 1);
    const AVCodec *codec = NULL;
    if (avformat_open_input(&audio->input, player->filepath, NULL, NULL) < 0 ||
        avformat_find_stream_info(audio->input, NULL) < 0)
        goto fail;
    audio->stream = av_find_best_stream(audio->input, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (audio->stream < 0)
        goto fail;
    for (unsigned i = 0; i < audio->input->nb_streams; i++) {
        if ((int)i != audio->stream)
            audio->input->streams[i]->discard = AVDISCARD_ALL;
    }
    audio->decoder = avcodec_alloc_context3(codec);
    audio->frame = av_frame_alloc();
    audio->pcm = av_frame_alloc();
    audio->swr = swr_alloc();
    audio->packet = av_packet_alloc();
    if (!audio->decoder || !audio->frame || !audio->pcm || !audio->swr || !audio->packet ||
        avcodec_parameters_to_context(audio->decoder,
                                      audio->input->streams[audio->stream]->codecpar) < 0 ||
        avcodec_open2(audio->decoder, codec, NULL) < 0 || !open_output(player, audio))
        goto fail;
    audio->timer = g_timeout_add(10, audio_tick, player);
    return;
fail:
    video_audio_stop(player);
}
