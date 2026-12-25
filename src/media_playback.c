#include "media_playback.h"

#include "video_player_playback_internal.h"

static ErrorCode gif_play(void *player) {
    return gif_player_play(player);
}
static ErrorCode gif_pause(void *player) {
    return gif_player_pause(player);
}
static ErrorCode gif_refresh(void *player) {
    return gif_player_refresh_paused_frame(player);
}
static ErrorCode gif_stop(void *player) {
    return gif_player_stop(player);
}
static gboolean gif_is_playing(const void *player) {
    return gif_player_is_playing(player);
}
static gboolean gif_has_media(const void *player) {
    return gif_player_is_animated(player);
}
static gboolean gif_cannot_seek(const void *player) {
    (void)player;
    return FALSE;
}
static ErrorCode gif_seek(void *player, gint64 delta_ms) {
    (void)player;
    (void)delta_ms;
    return ERROR_INVALID_ARGS;
}
static gboolean gif_has_not_ended(void *player) {
    (void)player;
    return FALSE;
}
static ErrorCode gif_cycle_protocol(void *player, gboolean *needs_redraw) {
    (void)player;
    if (needs_redraw)
        *needs_redraw = FALSE;
    return ERROR_INVALID_ARGS;
}
static void gif_destroy(void *player) {
    gif_player_destroy(player);
}

static ErrorCode video_play(void *player) {
    return video_player_play(player);
}
static ErrorCode video_pause(void *player) {
    return video_player_pause(player);
}
static ErrorCode video_refresh(void *player) {
    return video_player_refresh_paused_frame(player);
}
static ErrorCode video_stop(void *player) {
    return video_player_stop(player);
}
static gboolean video_is_playing(const void *player) {
    return video_player_is_playing(player);
}
static gboolean video_has_media(const void *player) {
    return video_player_has_video(player);
}
static ErrorCode video_seek(void *player, gint64 delta_ms) {
    return video_player_seek_relative_ms(player, delta_ms);
}
static gboolean video_has_ended(void *player) {
    return video_player_is_eof_ended(player);
}
static ErrorCode video_cycle_protocol(void *player, gboolean *needs_redraw) {
    return video_player_cycle_protocol_checked(player, needs_redraw);
}
static void video_destroy(void *player) {
    video_player_destroy(player);
}

static const MediaPlaybackVTable gif_vtable = {.refresh_paused_frame = gif_refresh,
                                               .play = gif_play,
                                               .pause = gif_pause,
                                               .stop = gif_stop,
                                               .is_playing = gif_is_playing,
                                               .has_media = gif_has_media,
                                               .can_seek = gif_cannot_seek,
                                               .seek = gif_seek,
                                               .has_ended = gif_has_not_ended,
                                               .cycle_protocol = gif_cycle_protocol,
                                               .destroy = gif_destroy};
static const MediaPlaybackVTable video_vtable = {.refresh_paused_frame = video_refresh,
                                                 .play = video_play,
                                                 .pause = video_pause,
                                                 .stop = video_stop,
                                                 .is_playing = video_is_playing,
                                                 .has_media = video_has_media,
                                                 .can_seek = video_has_media,
                                                 .seek = video_seek,
                                                 .has_ended = video_has_ended,
                                                 .cycle_protocol = video_cycle_protocol,
                                                 .destroy = video_destroy};

MediaPlayback media_playback_for_gif(GifPlayer *player) {
    return (MediaPlayback){player, &gif_vtable};
}

MediaPlayback media_playback_for_video(VideoPlayer *player) {
    return (MediaPlayback){player, &video_vtable};
}

void media_playback_teardown(MediaPlayback playback) {
    if (!playback.player || !playback.vtable || !playback.vtable->destroy) {
        return;
    }
    playback.vtable->destroy(playback.player);
}
