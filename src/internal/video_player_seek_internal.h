#ifndef VIDEO_PLAYER_SEEK_INTERNAL_H
#define VIDEO_PLAYER_SEEK_INTERNAL_H

#include "video_player.h"

typedef enum { PREVIEW_FAILED, PREVIEW_READY, PREVIEW_TIMEOUT } VideoPreviewResult;
typedef VideoPreviewResult (*VideoPlayerSeekPreviewHook)(VideoPlayer *player, gint64 target_ms);

gint64 video_player_seek_target_ms(gint64 current_ms, gint64 delta_ms, gint64 duration_ms);
gboolean video_player_preview_text_config(VideoPlayer *player, RendererConfig *config);
VideoPreviewResult video_player_render_seek_preview(VideoPlayer *player, gint64 target_ms);
void video_player_set_seek_preview_hook_for_test(VideoPlayerSeekPreviewHook hook);
void video_player_set_max_preview_decode_attempts_for_test(gint max_attempts);
gint video_player_get_max_preview_decode_attempts_for_test(void);

#endif
