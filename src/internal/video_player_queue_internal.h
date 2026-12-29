#ifndef VIDEO_PLAYER_QUEUE_INTERNAL_H
#define VIDEO_PLAYER_QUEUE_INTERNAL_H

#include "video_player.h"

void video_player_queue_clear(VideoPlayer *player);
void video_player_decode_queue_clear(VideoPlayer *player);
void decoded_frame_destroy(DecodedFrame *frame);
void video_frame_destroy(VideoFrame *frame);
void video_player_decode_queue_push(VideoPlayer *player, DecodedFrame *frame);
DecodedFrame *video_player_decode_queue_take(VideoPlayer *player);
DecodedFrame *video_player_decode_queue_wait_and_take(VideoPlayer *player);
void video_player_queue_push(VideoPlayer *player, VideoFrame *frame);
gboolean video_player_queue_insert_sorted(VideoPlayer *player, VideoFrame *frame);
RenderedFrame *video_player_queue_take_first(VideoPlayer *player);
RenderedFrame *video_player_queue_take_for_playback(VideoPlayer *player, gint64 target_pts_ms,
                                                    gint64 max_late_ms);
guint video_player_queue_length(VideoPlayer *player);
gboolean video_player_queue_peek_pts_ms(VideoPlayer *player, gint64 *pts_ms);

#endif
