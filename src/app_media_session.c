#include "app_media_session.h"

#include "media_playback.h"

static gboolean app_media_kind_is_valid(MediaKind active_kind) {
    return active_kind >= MEDIA_KIND_UNKNOWN && active_kind < MEDIA_KIND_COUNT;
}

ErrorCode app_media_stop_inactive_players(PixelTermApp *app, MediaKind active_kind) {
    if (!app) {
        return ERROR_MEMORY_ALLOC;
    }
    if (!app_media_kind_is_valid(active_kind)) {
        g_warning("%s: active_kind=%d is invalid", G_STRFUNC, (gint)active_kind);
        return ERROR_INVALID_ARGS;
    }

    gboolean keep_gif = media_is_animated_image(active_kind);
    gboolean keep_video = media_is_video(active_kind);
    if (!keep_video) {
        app->video_progress_active = FALSE;
        app->video_progress_drawn = app->video_progress_dirty = FALSE;
    }

    ErrorCode result = ERROR_NONE;
    MediaPlayback gif = media_playback_for_gif(app->gif_player);
    MediaPlayback video = media_playback_for_video(app->video_player);
    if (gif.player && !keep_gif) {
        result = gif.vtable->stop(gif.player);
    }
    if (video.player && !keep_video) {
        ErrorCode stopped = video.vtable->stop(video.player);
        if (result == ERROR_NONE) result = stopped;
    }
    return result;
}
