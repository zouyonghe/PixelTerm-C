#include <libavutil/frame.h>

#include "kitty_graphics.h"
#include "video_player_debug_internal.h"
#include "video_player_playback_internal.h"
#include "video_player_queue_internal.h"

void decoded_frame_destroy(DecodedFrame *frame) {
    if (!frame) {
        return;
    }
    av_frame_free(&frame->source);
    g_free(frame->pixels);
    g_free(frame);
}

void video_frame_destroy(VideoFrame *frame) {
    if (!frame) {
        return;
    }
    if (frame->rendered) {
        g_string_free(frame->rendered, TRUE);
    }
    if (frame->kitty_shm_name) {
        kitty_graphics_shm_unlink(frame->kitty_shm_name);
        g_free(frame->kitty_shm_name);
    }
    g_free(frame);
}

static gboolean video_player_should_reject_rendered_frame_locked(VideoPlayer *player,
                                                                 VideoFrame *frame,
                                                                 gboolean check_stale_pts);

void video_player_queue_clear(VideoPlayer *player) {
    if (!player || !player->frame_queue) {
        return;
    }
    g_mutex_lock(&player->queue_mutex);
    while (!g_queue_is_empty(player->frame_queue)) {
        VideoFrame *frame = (VideoFrame *)g_queue_pop_head(player->frame_queue);
        video_frame_destroy(frame);
    }
    g_cond_broadcast(&player->frame_queue_has_space);
    g_mutex_unlock(&player->queue_mutex);
}

void video_player_decode_queue_clear(VideoPlayer *player) {
    if (!player || !player->decode_queue) {
        return;
    }
    g_mutex_lock(&player->queue_mutex);
    while (!g_queue_is_empty(player->decode_queue)) {
        DecodedFrame *frame = (DecodedFrame *)g_queue_pop_head(player->decode_queue);
        decoded_frame_destroy(frame);
    }
    g_cond_broadcast(&player->decode_queue_has_space);
    g_cond_broadcast(&player->decode_queue_has_items);
    g_mutex_unlock(&player->queue_mutex);
}

static void video_player_queue_prune_locked(VideoPlayer *player) {
    guint generation = video_player_generation_get(player);
    gboolean removed = FALSE;
    for (GList *link = player->frame_queue->head; link;) {
        GList *next = link->next;
        VideoFrame *frame = link->data;
        if (frame->generation != generation) {
            g_queue_delete_link(player->frame_queue, link);
            video_frame_destroy(frame);
            removed = TRUE;
        }
        link = next;
    }
    if (removed) g_cond_broadcast(&player->frame_queue_has_space);
}

struct VideoQueueWaiter {
    gint64 pts_ms;
    guint generation;
    struct VideoQueueWaiter *next;
};

static void video_player_waiter_add_locked(VideoPlayer *player, struct VideoQueueWaiter *waiter) {
    waiter->next = player->frame_queue_waiters;
    player->frame_queue_waiters = waiter;
}

static void video_player_waiter_remove_locked(VideoPlayer *player,
                                              struct VideoQueueWaiter *waiter) {
    struct VideoQueueWaiter **link = &player->frame_queue_waiters;
    while (*link) {
        if (*link == waiter) {
            *link = waiter->next;
            waiter->next = NULL;
            return;
        }
        link = &(*link)->next;
    }
}

static gboolean video_player_has_earlier_waiter_locked(const VideoPlayer *player,
                                                       const struct VideoQueueWaiter *self) {
    for (const struct VideoQueueWaiter *w = player->frame_queue_waiters; w; w = w->next) {
        if (w != self && w->generation == self->generation && w->pts_ms < self->pts_ms) {
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean video_player_queue_admit_locked(VideoPlayer *player, VideoFrame *frame, gboolean check_stale_pts) {
    gboolean logged_full = FALSE;
    struct VideoQueueWaiter waiter = {
        .pts_ms = frame->pts_ms,
        .generation = frame->generation,
        .next = NULL,
    };
    if (check_stale_pts) {
        video_player_waiter_add_locked(player, &waiter);
    }

    while (!g_atomic_int_get(&player->worker_stop)) {
        gboolean queue_full =
            player->max_queue_size > 0 &&
            g_queue_get_length(player->frame_queue) >= (guint)player->max_queue_size;
        if (queue_full) {
            video_player_queue_prune_locked(player);
            queue_full = g_queue_get_length(player->frame_queue) >= (guint)player->max_queue_size;
        }
        gboolean earlier_waiter =
            check_stale_pts && video_player_has_earlier_waiter_locked(player, &waiter);
        if (!queue_full && !earlier_waiter) {
            break;
        }
        if (queue_full && !logged_full) {
            gint64 pts_ms = frame->pts_ms;
            g_mutex_unlock(&player->queue_mutex);
            video_player_debug_log(player, "worker-skip-full", pts_ms, 0, 0, 0);
            g_mutex_lock(&player->queue_mutex);
            logged_full = TRUE;
            continue;
        }
        if (queue_full) {
            video_player_notify_queue_wait_hook(player, VIDEO_PLAYER_TEST_QUEUE_RENDER);
        } else {
            /* Yield the open slot to an older same-generation waiter before sleeping. */
            g_cond_broadcast(&player->frame_queue_has_space);
        }
        g_cond_wait(&player->frame_queue_has_space, &player->queue_mutex);
    }

    if (check_stale_pts) {
        video_player_waiter_remove_locked(player, &waiter);
    }

    gboolean admitted =
        !g_atomic_int_get(&player->worker_stop) &&
        !video_player_should_reject_rendered_frame_locked(player, frame, check_stale_pts);
    if (!admitted && player->frame_queue_waiters) {
        g_cond_broadcast(&player->frame_queue_has_space);
    }
    return admitted;
}

guint video_player_queue_length(VideoPlayer *player) {
    if (!player || !player->frame_queue) return 0;
    g_mutex_lock(&player->queue_mutex);
    guint generation = video_player_generation_get(player);
    guint length = 0;
    for (GList *link = player->frame_queue->head; link; link = link->next) {
        const VideoFrame *frame = link->data;
        if (frame->generation == generation) length++;
    }
    g_mutex_unlock(&player->queue_mutex);
    return length;
}

void video_player_queue_push(VideoPlayer *player, VideoFrame *frame) {
    if (!player || !player->frame_queue || !frame) {
        video_frame_destroy(frame);
        return;
    }
    g_mutex_lock(&player->queue_mutex);
    if (!video_player_queue_admit_locked(player, frame, FALSE)) {
        g_mutex_unlock(&player->queue_mutex);
        video_frame_destroy(frame);
        return;
    }

    g_queue_push_tail(player->frame_queue, frame);
    if (g_queue_peek_head(player->frame_queue) == frame) video_player_wake_tick_locked(player);
    g_mutex_unlock(&player->queue_mutex);
}

static VideoFrame *video_player_queue_peek_current_locked(VideoPlayer *player) {
    guint generation = video_player_generation_get(player);
    gboolean removed = FALSE;
    VideoFrame *head;
    while ((head = g_queue_peek_head(player->frame_queue)) && head->generation != generation) {
        video_frame_destroy(g_queue_pop_head(player->frame_queue));
        removed = TRUE;
    }
    if (removed) g_cond_broadcast(&player->frame_queue_has_space);
    return head;
}

gboolean video_player_queue_peek_pts_ms(VideoPlayer *player, gint64 *pts_ms) {
    if (!player || !player->frame_queue || !pts_ms) return FALSE;
    g_mutex_lock(&player->queue_mutex);
    VideoFrame *head = video_player_queue_peek_current_locked(player);
    if (head) *pts_ms = head->pts_ms;
    gboolean found = head != NULL;
    g_mutex_unlock(&player->queue_mutex);
    return found;
}

RenderedFrame *video_player_queue_take_first(VideoPlayer *player) {
    if (!player || !player->frame_queue) {
        return NULL;
    }
    g_mutex_lock(&player->queue_mutex);
    if (!video_player_queue_peek_current_locked(player)) {
        g_mutex_unlock(&player->queue_mutex);
        return NULL;
    }
    VideoFrame *frame = (VideoFrame *)g_queue_pop_head(player->frame_queue);
    g_cond_broadcast(&player->frame_queue_has_space);
    g_mutex_unlock(&player->queue_mutex);
    return frame;
}

static gboolean video_player_should_reject_rendered_frame_locked(VideoPlayer *player,
                                                                 VideoFrame *frame,
                                                                 gboolean check_stale_pts) {
    if (!player || !frame) {
        return TRUE;
    }

    if (frame->generation != video_player_generation_get(player)) {
        return TRUE;
    }

    if (!check_stale_pts) {
        return FALSE;
    }

    gint64 last_presented_pts_ms = G_MININT64;
    g_mutex_lock(&player->state_mutex);
    last_presented_pts_ms = player->last_presented_pts_ms;
    g_mutex_unlock(&player->state_mutex);
    if (last_presented_pts_ms != G_MININT64 && frame->pts_ms <= last_presented_pts_ms) {
        guint render_queue_len = g_queue_get_length(player->frame_queue);
        guint decode_queue_len = player->decode_queue ? g_queue_get_length(player->decode_queue) : 0;
        video_player_debug_log_snapshot(player,
                                        "worker-drop-stale",
                                        frame->pts_ms,
                                        last_presented_pts_ms,
                                        render_queue_len,
                                        decode_queue_len,
                                        render_queue_len);
        return TRUE;
    }

    return FALSE;
}

gboolean video_player_queue_insert_sorted(VideoPlayer *player, VideoFrame *frame) {
    if (!player || !player->frame_queue || !frame) {
        video_frame_destroy(frame);
        return FALSE;
    }

    g_mutex_lock(&player->queue_mutex);
    if (!video_player_queue_admit_locked(player, frame, TRUE)) {
        g_mutex_unlock(&player->queue_mutex);
        video_frame_destroy(frame);
        return FALSE;
    }

    GList *insert_before = player->frame_queue->head;
    while (insert_before) {
        VideoFrame *existing = (VideoFrame *)insert_before->data;
        if (existing && existing->pts_ms > frame->pts_ms) {
            break;
        }
        insert_before = insert_before->next;
    }
    if (insert_before) {
        g_queue_insert_before(player->frame_queue, insert_before, frame);
    } else {
        g_queue_push_tail(player->frame_queue, frame);
    }
    if (g_queue_peek_head(player->frame_queue) == frame) video_player_wake_tick_locked(player);
    if (player->frame_queue_waiters &&
        (player->max_queue_size <= 0 ||
         g_queue_get_length(player->frame_queue) < (guint)player->max_queue_size)) {
        g_cond_broadcast(&player->frame_queue_has_space);
    }
    g_mutex_unlock(&player->queue_mutex);
    return TRUE;
}

static VideoFrame *video_player_queue_take_for_time(VideoPlayer *player,
                                                    gint64 target_pts_ms,
                                                    gint64 max_late_ms) {
    if (!player || !player->frame_queue) {
        return NULL;
    }
    g_mutex_lock(&player->queue_mutex);
    if (max_late_ms < 0) {
        max_late_ms = 0;
    }
    VideoFrame *fallback = NULL;
    gboolean removed_frames = FALSE;
    VideoFrame *peek;
    while ((peek = video_player_queue_peek_current_locked(player))) {
        if (peek->pts_ms > target_pts_ms) {
            break;
        }
        if (video_player_frame_lateness_ms(target_pts_ms, peek->pts_ms) <= max_late_ms) {
            VideoFrame *frame = (VideoFrame *)g_queue_pop_head(player->frame_queue);
            if (fallback) {
                video_frame_destroy(fallback);
            }
            g_cond_broadcast(&player->frame_queue_has_space);
            g_mutex_unlock(&player->queue_mutex);
            return frame;
        }
        VideoFrame *old = (VideoFrame *)g_queue_pop_head(player->frame_queue);
        removed_frames = TRUE;
        if (fallback) {
            video_frame_destroy(fallback);
        }
        fallback = old;
    }
    if (removed_frames) {
        g_cond_broadcast(&player->frame_queue_has_space);
    }
    g_mutex_unlock(&player->queue_mutex);
    return fallback;
}

RenderedFrame *video_player_queue_take_for_playback(VideoPlayer *player,
                                                    gint64 target_pts_ms,
                                                    gint64 max_late_ms) {
    return video_player_queue_take_for_time(player, target_pts_ms, max_late_ms);
}

void video_player_decode_queue_push(VideoPlayer *player, DecodedFrame *frame) {
    if (!player || !player->decode_queue || !frame) {
        decoded_frame_destroy(frame);
        return;
    }


    g_mutex_lock(&player->queue_mutex);
    while (!g_atomic_int_get(&player->worker_stop) &&
           g_queue_get_length(player->decode_queue) >= (frame->source ? 1u : 4u)) {
        video_player_notify_queue_wait_hook(player, VIDEO_PLAYER_TEST_QUEUE_DECODE);
        g_cond_wait(&player->decode_queue_has_space, &player->queue_mutex);
    }
    if (g_atomic_int_get(&player->worker_stop)) {
        g_mutex_unlock(&player->queue_mutex);
        decoded_frame_destroy(frame);
        return;
    }

    g_queue_push_tail(player->decode_queue, frame);
    g_cond_signal(&player->decode_queue_has_items);
    g_mutex_unlock(&player->queue_mutex);
}

DecodedFrame *video_player_decode_queue_take(VideoPlayer *player) {
    if (!player || !player->decode_queue) {
        return NULL;
    }

    g_mutex_lock(&player->queue_mutex);
    if (g_queue_is_empty(player->decode_queue)) {
        g_mutex_unlock(&player->queue_mutex);
        return NULL;
    }
    DecodedFrame *frame = (DecodedFrame *)g_queue_pop_head(player->decode_queue);
    g_cond_broadcast(&player->decode_queue_has_space);
    g_mutex_unlock(&player->queue_mutex);
    return frame;
}

DecodedFrame *video_player_decode_queue_wait_and_take(VideoPlayer *player) {
    if (!player || !player->decode_queue) {
        return NULL;
    }

    g_mutex_lock(&player->queue_mutex);
    while (!g_atomic_int_get(&player->worker_stop) &&
           g_queue_is_empty(player->decode_queue)) {
        g_cond_wait(&player->decode_queue_has_items, &player->queue_mutex);
    }
    if (g_atomic_int_get(&player->worker_stop)) {
        g_mutex_unlock(&player->queue_mutex);
        return NULL;
    }

    DecodedFrame *frame = (DecodedFrame *)g_queue_pop_head(player->decode_queue);
    player->render_in_flight++;
    g_cond_broadcast(&player->decode_queue_has_space);
    g_mutex_unlock(&player->queue_mutex);
    return frame;
}
