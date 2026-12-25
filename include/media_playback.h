#ifndef MEDIA_PLAYBACK_H
#define MEDIA_PLAYBACK_H

#include "common.h"
#include "gif_player.h"
#include "video_player.h"

/* Borrowed controls for the owning main context. GIF loops have no EOF state;
 * relative seeks and protocol cycling return ERROR_INVALID_ARGS for GIFs. */
typedef struct {
    ErrorCode (*play)(void *player);
    ErrorCode (*pause)(void *player);
    ErrorCode (*refresh_paused_frame)(void *player);
    ErrorCode (*stop)(void *player);
    gboolean (*is_playing)(const void *player);
    gboolean (*has_media)(const void *player);
    gboolean (*can_seek)(const void *player);
    ErrorCode (*seek)(void *player, gint64 delta_ms);
    gboolean (*has_ended)(void *player);
    ErrorCode (*cycle_protocol)(void *player, gboolean *needs_redraw);
    void (*destroy)(void *player);
} MediaPlaybackVTable;

typedef struct {
    void *player;
    const MediaPlaybackVTable *vtable;
} MediaPlayback;

MediaPlayback media_playback_for_gif(GifPlayer *player);
MediaPlayback media_playback_for_video(VideoPlayer *player);
/* Owner only: stop and release the player once (destroy stops internally). Invalidates all views.
 */
void media_playback_teardown(MediaPlayback playback);

#endif
