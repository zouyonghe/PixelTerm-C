#include <errno.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <unistd.h>

#include "gif_decoder.h"
#include "gif_player.h"
#include "kitty_graphics.h"
#include "media_playback.h"
#include "process_env.h"
#include "render_profile_fixture.h"
#include "test_output.h"

#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include "gif_player_test_internal.h"

typedef struct {
    GifPlayer *player;
    const GString *rendered;
    gint rendered_width;
    gint rendered_height;
    gboolean graphics_mode;
} GifPlayerPresentCall;

typedef struct {
    GifPlayer *player;
    gint width;
    gint height;
} GifPlayerLayoutCall;

static void present_frame_capture(gpointer user_data) {
    GifPlayerPresentCall *call = (GifPlayerPresentCall *)user_data;
    g_assert_nonnull(call);
    gif_player_present_rendered_frame_for_test(call->player,
                                               call->rendered,
                                               call->rendered_width,
                                               call->rendered_height,
                                               call->graphics_mode);
}

static void pause_capture(gpointer user_data) {
    gif_player_pause((GifPlayer *)user_data);
}

static void stop_capture(gpointer user_data) {
    gif_player_stop((GifPlayer *)user_data);
}

static void play_capture(gpointer user_data) {
    gif_player_play((GifPlayer *)user_data);
}

static gboolean native_kitty_shm_available_for_test(void) {
    const guint8 pixel[4] = {255, 0, 0, 255};
    KittyGraphicsFrame *frame = kitty_graphics_animation_root_new_shm_rgba(
        pixel, 1, 1, 4, 1, 1, 1);
    if (!frame) {
        return FALSE;
    }
    kitty_graphics_frame_free(frame);
    return TRUE;
}

static void next_frame_capture(gpointer user_data) {
    gif_player_render_next_frame_for_test((GifPlayer *)user_data);
}

static gboolean unchanged_frame_advance(GifCursor *iter, gconstpointer current_time) {
    (void)iter;
    (void)current_time;
    return FALSE;
}

static gboolean changed_frame_advance(GifCursor *iter, gconstpointer current_time) {
    (void)iter;
    (void)current_time;
    return TRUE;
}

static void layout_capture(gpointer user_data) {
    GifPlayerLayoutCall *call = user_data;
    g_assert_cmpint(gif_player_set_render_area(call->player,
                               call->width,
                               call->height,
                               2,
                               call->height - 1,
                               call->width,
                                call->height - 1), ==, ERROR_NONE);
}

#if defined(__GLIBC__) || defined(__APPLE__)
typedef struct {
    GString *bytes;
    gboolean fail;
    gboolean fail_once;
    guint writes;
    const gchar *deliver_then_fail;
} GifOutputSink;

static ssize_t gif_output_write(void *data, const char *bytes, size_t length) {
    GifOutputSink *sink = data;
    sink->writes++;
    if (sink->fail || sink->fail_once) {
        sink->fail_once = FALSE;
        errno = EIO;
        return -1;
    }
    g_string_append_len(sink->bytes, bytes, length);
    if (sink->deliver_then_fail &&
        g_strstr_len(bytes, length, sink->deliver_then_fail)) {
        errno = EIO;
        return -1;
    }
    return (ssize_t)length;
}

static GifPlayer *software_test_player(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_TEXT, 4);
    g_assert_nonnull(player->renderer);
    GdkPixbuf *frame = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1, 1);
    gdk_pixbuf_fill(frame, 0xff0000ff);
    GdkPixbufSimpleAnim *animation = gdk_pixbuf_simple_anim_new(1, 1, 10.0);
    gdk_pixbuf_simple_anim_set_loop(animation, TRUE);
    gdk_pixbuf_simple_anim_add_frame(animation, frame);
    gdk_pixbuf_simple_anim_add_frame(animation, frame);
    g_object_unref(frame);
    player->animation = gif_animation_wrap(GDK_PIXBUF_ANIMATION(animation));
    player->iter = gif_cursor_new(player->animation, FALSE);
    player->is_animated = TRUE;
    return player;
}

static void test_gif_native_root_output_failure(void) {
    pixelterm_env_set_for_test("TERM", "xterm-kitty");
    pixelterm_env_set_for_test("KITTY_WINDOW_ID", "1");
    pixelterm_env_unset_for_test("SSH_CONNECTION");
    pixelterm_env_unset_for_test("SSH_CLIENT");
    pixelterm_env_unset_for_test("TMUX");
    pixelterm_env_unset_for_test("STY");
    if (!native_kitty_shm_available_for_test()) {
        g_test_skip("native Kitty SHM unavailable");
        pixelterm_env_reset_for_test();
        return;
    }

    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_KITTY, 4);
    GdkPixbuf *frame = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
    gdk_pixbuf_fill(frame, 0xff0000ff);
    GdkPixbufSimpleAnim *animation = gdk_pixbuf_simple_anim_new(1, 1, 10.0);
    gdk_pixbuf_simple_anim_set_loop(animation, TRUE);
    gdk_pixbuf_simple_anim_add_frame(animation, frame);
    gdk_pixbuf_simple_anim_add_frame(animation, frame);
    g_object_unref(frame);
    player->animation = gif_animation_wrap(GDK_PIXBUF_ANIMATION(animation));
    player->iter = gif_cursor_new(player->animation, FALSE);
    player->is_animated = TRUE;
    player->total_frames = 2;

    GifOutputSink sink = {.bytes = g_string_new(NULL),
                          .deliver_then_fail = "\033_Ga="};
    char *errors = NULL;
    size_t errors_len = 0;
    FILE *error_stream = open_memstream(&errors, &errors_len);
    g_assert_nonnull(error_stream);
    FILE *saved_errors = stderr;
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = gif_output_write});
    stderr = error_stream;

    ErrorCode result = gif_player_play(player);
    fflush(error_stream);
    stderr = saved_errors;
    g_assert_cmpint(result, ==, ERROR_OUTPUT_IO);
    g_assert_false(player->is_playing);
    g_assert_cmpuint(player->timer_id, ==, 0);
    g_assert_cmpuint(player->kitty_animation_id, ==, 0);
    g_assert_false(player->kitty_animation_prepared);
    g_assert_false(player->kitty_animation_complete);
    g_assert_cmpuint(player->kitty_animation_frame_count, ==, 0);
    g_assert_cmpuint(player->kitty_animation_shm_names->len, ==, 0);
    g_assert_nonnull(strstr(errors, "GIF playback failed:"));

    const gchar *root = strstr(sink.bytes->str, "\033_Ga=T");
    g_assert_nonnull(root);
    g_assert_nonnull(strstr(root, ",t=s,"));
    const gchar *id_field = strstr(root, ",i=");
    g_assert_nonnull(id_field);
    gchar *id_end = NULL;
    guint64 image_id = g_ascii_strtoull(id_field + 3, &id_end, 10);
    g_assert_cmpuint(image_id, >, 0);
    g_assert_cmpuint(image_id, <=, G_MAXUINT32);
    g_assert_cmpint(*id_end, ==, ',');
    gchar *expected_release = g_strdup_printf("\033_Ga=d,d=I,i=%u,q=2\033\\",
                                              (guint32)image_id);
    /* Keep failing Kitty writes until cleanup has attempted its queued release. */
    terminal_output_flush();
    g_assert_nonnull(strstr(sink.bytes->str, expected_release));
    sink.deliver_then_fail = NULL;
    g_assert_true(terminal_output_flush());
    g_assert_cmpint(gif_player_stop(player), ==, ERROR_NONE);
    gif_player_destroy(player);
    g_assert_true(terminal_output_flush());
    const gchar *release = strstr(sink.bytes->str, expected_release);
    g_assert_nonnull(release);
    g_assert_null(strstr(release + 1, "\033_Ga=d"));
    g_assert_true(strstr(sink.bytes->str, "\033_Ga=d") == release);
    g_assert_null(strstr(sink.bytes->str, "\033_Ga=a"));
    root = strstr(sink.bytes->str, "\033_Ga=T");
    g_assert_null(strstr(root + 1, "\033_Ga=T"));

    terminal_output_set_sink(NULL);
    fclose(error_stream);
    stderr = saved_errors;
    g_free(expected_release);
    g_string_free(sink.bytes, TRUE);
    g_free(errors);
    pixelterm_env_reset_for_test();
}

static gboolean pause_timer_must_not_run(gpointer data) {
    (void)data;
    g_assert_not_reached();
    return G_SOURCE_REMOVE;
}

static void test_gif_pause_stop_recovery(gconstpointer data) {
    guint scenario = GPOINTER_TO_UINT(data);
    gboolean delivered = (scenario & 1) != 0;
    gboolean stop_before_recovery = (scenario & 2) != 0;
    const gchar *stop = "\033_Ga=a,i=4242,s=1,q=2\033\\";
    const gchar *release = "\033_Ga=d,d=I,i=4242,q=2\033\\";
    GifPlayer *player = software_test_player();
    player->kitty_animation_id = 4242;
    player->kitty_animation_prepared = TRUE;
    player->kitty_animation_complete = TRUE;
    player->is_playing = TRUE;
    player->timer_id = g_timeout_add(60000, pause_timer_must_not_run, player);
    guint timer_id = player->timer_id;
    GifOutputSink sink = {.bytes = g_string_new(NULL), .fail = !delivered,
                          .deliver_then_fail = delivered ? stop : NULL};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = gif_output_write});

    g_assert_cmpint(gif_player_pause(player), ==, ERROR_OUTPUT_IO);
    /* Pause is locally complete; terminal STOP remains owned by the output queue. */
    g_assert_false(gif_player_is_playing(player));
    g_assert_cmpuint(player->timer_id, ==, 0);
    g_assert_null(g_main_context_find_source_by_id(NULL, timer_id));
    g_assert_cmpuint(player->kitty_animation_id, ==, 4242);
    g_assert_true(player->kitty_animation_prepared);
    if (stop_before_recovery) {
        g_assert_cmpint(gif_player_stop(player), ==, ERROR_OUTPUT_IO);
        g_assert_cmpuint(player->kitty_animation_id, ==, 0);
    }

    gsize failed_length = sink.bytes->len;
    sink.fail = FALSE;
    sink.deliver_then_fail = NULL;
    g_assert_true(terminal_output_flush());
    const gchar *retry = strstr(sink.bytes->str + failed_length, stop);
    g_assert_nonnull(retry);
    g_assert_cmpint(retry - sink.bytes->str, >=, 2);
    g_assert_cmpmem(retry - 2, 2, "\033\\", 2);
    g_assert_null(strstr(retry + 1, stop));
    if (delivered) {
        g_assert_true(strstr(sink.bytes->str, stop) < retry);
    } else {
        g_assert_true(strstr(sink.bytes->str, stop) == retry);
    }
    g_assert_false(gif_player_is_playing(player));
    g_assert_cmpuint(player->timer_id, ==, 0);
    g_assert_cmpint(gif_player_stop(player), ==, ERROR_NONE);
    gif_player_destroy(player);
    g_assert_true(terminal_output_flush());
    const gchar *deleted = strstr(sink.bytes->str, release);
    g_assert_nonnull(deleted);
    retry = strstr(sink.bytes->str + failed_length, stop);
    g_assert_true(retry < deleted);
    g_assert_null(strstr(deleted + 1, "\033_Ga=d"));
    g_assert_null(strstr(sink.bytes->str, "\033_Ga=T"));
    terminal_output_set_sink(NULL);
    g_string_free(sink.bytes, TRUE);
}

static void test_gif_output_failure(gconstpointer data) {
    const gchar *operation = data;
    if (g_strcmp0(operation, "native_timer") == 0 &&
        !native_kitty_shm_available_for_test()) {
        g_test_skip("native Kitty SHM unavailable");
        return;
    }
    GifPlayer *player = software_test_player();
    gboolean native = !g_str_has_prefix(operation, "software") &&
                      g_strcmp0(operation, "backoff") != 0;
    if (native) {
        /* Skip deletion in this case so layout restart reaches presentation. */
        player->kitty_animation_id = g_strcmp0(operation, "layout_presentation") == 0 ? 0 : 4242;
        player->kitty_animation_prepared = TRUE;
        player->kitty_animation_complete = TRUE;
        player->kitty_animation_iter = gif_cursor_new(player->animation, TRUE);
        player->kitty_animation_delays = g_array_new(FALSE, FALSE, sizeof(gint));
        if (g_strcmp0(operation, "native_loading") == 0)
            player->kitty_animation_complete = FALSE;
    }
    gboolean transient = g_strcmp0(operation, "software_play_recovered") == 0;
    GifOutputSink sink = {.bytes = g_string_new(NULL), .fail = !transient,
                          .fail_once = transient};
    char *errors = NULL;
    size_t errors_len = 0;
    FILE *error_stream = open_memstream(&errors, &errors_len);
    g_assert_nonnull(error_stream);
    FILE *saved_errors = stderr;
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = gif_output_write});
    stderr = error_stream;
    ErrorCode result = ERROR_NONE;
    gboolean continued = FALSE;
    gboolean cleanup_deferred = g_str_has_suffix(operation, "_backoff");
    if (cleanup_deferred) g_assert_false(terminal_output_write("FAIL", 4));
    guint writes_before_reset = sink.writes;
    if (g_strcmp0(operation, "stop") == 0) {
        result = gif_player_stop(player);
    } else if (g_strcmp0(operation, "load") == 0) {
        result = gif_player_load(player, "/missing.gif");
    } else if (g_strcmp0(operation, "pause") == 0) {
        result = gif_player_pause(player);
    } else if (g_str_has_prefix(operation, "redraw")) {
        player->is_playing = TRUE;
        result = gif_player_prepare_for_redraw(player);
    } else if (g_str_has_prefix(operation, "layout")) {
        player->is_playing = TRUE;
        result = gif_player_set_render_area(player, 80, 24, 2, 20, 80, 20);
    } else if (g_strcmp0(operation, "software_timer") == 0 ||
               g_strcmp0(operation, "native_fallback") == 0 ||
               g_strcmp0(operation, "native_timer") == 0) {
        player->is_playing = TRUE;
        if (native) {
            player->kitty_animation_complete = FALSE;
            player->kitty_animation_unchanged_ticks = 8;
            gif_player_set_advance_hook_for_test(unchanged_frame_advance);
            if (g_strcmp0(operation, "native_timer") == 0) {
                player->total_frames = 2;
                player->kitty_animation_frame_count = 1;
                player->kitty_animation_source_width = 1;
                player->kitty_animation_source_height = 1;
                player->kitty_animation_display_width = 1;
                player->kitty_animation_display_height = 1;
                gif_player_set_advance_hook_for_test(changed_frame_advance);
            }
        }
        continued = gif_player_render_next_frame_for_test(player);
        gif_player_set_advance_hook_for_test(NULL);
    } else if (g_strcmp0(operation, "backoff") == 0) {
        g_assert_false(terminal_output_write("FAIL", 4));
        guint attempts = sink.writes;
        player->is_playing = TRUE;
        continued = gif_player_render_next_frame_for_test(player);
        g_assert_cmpuint(sink.writes, ==, attempts);
    } else {
        result = gif_player_play(player);
    }
    gboolean playing = player->is_playing;
    guint timer = player->timer_id;
    guint32 image_id = player->kitty_animation_id;
    if (cleanup_deferred) g_assert_cmpuint(sink.writes, ==, writes_before_reset);
    sink.fail = FALSE;
    g_assert_true(terminal_output_flush());
    /* A second stop must not submit an ambiguously delivered delete again. */
    g_assert_cmpint(gif_player_stop(player), ==, ERROR_NONE);
    terminal_output_set_sink(NULL);
    fclose(error_stream);
    stderr = saved_errors;
    if (g_strcmp0(operation, "backoff") == 0) {
        g_assert_true(continued);
        g_assert_true(playing);
    } else {
        g_assert_false(playing);
        g_assert_cmpuint(timer, ==, 0);
        g_assert_false(continued);
        if (g_str_has_prefix(operation, "redraw") ||
            g_str_has_prefix(operation, "layout") ||
            g_strcmp0(operation, "software_timer") == 0 ||
            g_strcmp0(operation, "native_timer") == 0 ||
            g_strcmp0(operation, "native_fallback") == 0)
            g_assert_nonnull(strstr(errors, "GIF playback failed:"));
        if (g_strcmp0(operation, "software_timer") != 0 &&
            g_strcmp0(operation, "native_timer") != 0 &&
            g_strcmp0(operation, "native_fallback") != 0)
            g_assert_cmpint(result, ==, ERROR_OUTPUT_IO);
    }
    if (native && g_strcmp0(operation, "pause") != 0) {
        g_assert_cmpuint(image_id, ==, 0);
        if (g_strcmp0(operation, "native_play") != 0 &&
            g_strcmp0(operation, "native_loading") != 0 &&
            g_strcmp0(operation, "native_timer") != 0 && !cleanup_deferred)
            g_assert_null(strstr(sink.bytes->str, "a=d,d=I,i=4242"));
        const gchar *release = strstr(sink.bytes->str, "a=d,d=I,i=4242");
        if (cleanup_deferred) g_assert_nonnull(release);
        if (release) g_assert_null(strstr(release + 1, "a=d,d=I,i=4242"));
    }
    g_string_free(sink.bytes, TRUE);
    g_free(errors);
    gif_player_destroy(player);
}
#endif

static void test_gif_player_profile(void) {
    RenderProfile profile = {
        .protocol = RENDER_PROTOCOL_TEXT, .work_factor = 0, .gamma = 1.0, .dither_enabled = TRUE};
    GifPlayer *player = gif_player_new(&profile);
    g_assert_nonnull(player);
    g_assert_nonnull(player->renderer);
    g_assert_cmpint(player->renderer->config.profile.work_factor, ==, 1);
    g_assert_cmpint(profile.work_factor, ==, 0);
    g_assert_cmpint(chafa_canvas_config_get_dither_mode(player->renderer->canvas_config), ==,
                    CHAFA_DITHER_MODE_ORDERED);
    gif_player_destroy(player);
}

static void test_gif_player_new_renderer_state(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_AUTO, 9);
    g_assert_nonnull(player);

    if (player->renderer) {
        g_assert_true(player->owns_renderer);
    } else {
        g_assert_false(player->owns_renderer);
    }

    gif_player_destroy(player);
}

static void test_gif_player_set_renderer_ownership(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_AUTO, 9);
    g_assert_nonnull(player);

    ImageRenderer *renderer = renderer_create();
    g_assert_nonnull(renderer);

    gif_player_set_renderer(player, renderer);
    g_assert_true(player->renderer == renderer);
    g_assert_false(player->owns_renderer);

    gif_player_destroy(player);
    renderer_destroy(renderer);
}

static void test_gif_player_default_state(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_AUTO, 9);
    g_assert_nonnull(player);

    g_assert_false(gif_player_is_playing(player));
    g_assert_false(gif_player_is_animated(player));
    g_assert_cmpint(player->current_frame, ==, 0);
    g_assert_cmpint(player->total_frames, ==, 0);
    g_assert_cmpuint(player->kitty_animation_id, ==, 0);
    g_assert_false(player->kitty_animation_prepared);
    g_assert_false(player->kitty_animation_complete);
    g_assert_false(player->kitty_animation_disabled);
    g_assert_cmpuint(player->kitty_animation_frame_count, ==, 0);

    gif_player_destroy(player);
}

static void test_gif_player_native_animation_pause_and_stop(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_KITTY, 4);
    g_assert_nonnull(player);

    player->is_playing = TRUE;
    player->kitty_animation_id = 42;
    player->kitty_animation_prepared = TRUE;
    gchar *pause_output = capture_output(pause_capture, player);

    g_assert_nonnull(strstr(pause_output, "\033_Ga=a,i=42,s=1,q=2\033\\"));
    g_assert_true(player->kitty_animation_prepared);
    g_assert_false(player->is_playing);

    gchar *stop_output = capture_output(stop_capture, player);
    g_assert_nonnull(strstr(stop_output, "\033_Ga=d,d=I,i=42,q=2\033\\"));
    g_assert_cmpuint(player->kitty_animation_id, ==, 0);
    g_assert_false(player->kitty_animation_prepared);
    g_assert_false(player->kitty_animation_complete);
    g_assert_cmpuint(player->kitty_animation_frame_count, ==, 0);

    g_free(pause_output);
    g_free(stop_output);
    gif_player_destroy(player);
}

static void test_gif_player_counts_gif_image_blocks(void) {
    static const guint8 gif[] = {
        'G', 'I', 'F', '8', '9', 'a',
        1, 0, 1, 0, 0, 0, 0,
        0x21, 0xF9, 4, 0, 10, 0, 0, 0,
        0x2C, 0, 0, 0, 0, 1, 0, 1, 0, 0, 2, 1, 0, 0,
        0x2C, 0, 0, 0, 0, 1, 0, 1, 0, 0, 2, 1, 0, 0,
        0x3B
    };
    static const guint8 truncated[] = {'G', 'I', 'F', '8', '9', 'a', 1};

    g_assert_cmpuint(gif_player_count_gif_frames_for_test(gif, sizeof(gif)), ==, 2);
    g_assert_cmpuint(gif_player_count_gif_frames_for_test(truncated, sizeof(truncated)), ==, 0);
    g_assert_cmpuint(gif_player_count_gif_frames_for_test(NULL, 0), ==, 0);
}

static void test_gif_player_counts_webp_animation_frames(void) {
    static const guint8 webp[92] = {
        [0] = 'R', [1] = 'I', [2] = 'F', [3] = 'F', [4] = 0x54,
        [8] = 'W', [9] = 'E', [10] = 'B', [11] = 'P',
        [12] = 'V', [13] = 'P', [14] = '8', [15] = 'X', [16] = 10,
        [20] = 2,
        [30] = 'A', [31] = 'N', [32] = 'I', [33] = 'M', [34] = 6,
        [44] = 'A', [45] = 'N', [46] = 'M', [47] = 'F', [48] = 16,
        [68] = 'A', [69] = 'N', [70] = 'M', [71] = 'F', [72] = 16
    };
    static const guint8 truncated[] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'E', 'B', 'P'};
    static const guint8 trailing[93] = {
        [0] = 'R', [1] = 'I', [2] = 'F', [3] = 'F', [4] = 0x55,
        [8] = 'W', [9] = 'E', [10] = 'B', [11] = 'P',
        [12] = 'V', [13] = 'P', [14] = '8', [15] = 'X', [16] = 10,
        [20] = 2,
        [30] = 'A', [31] = 'N', [32] = 'I', [33] = 'M', [34] = 6,
        [44] = 'A', [45] = 'N', [46] = 'M', [47] = 'F', [48] = 16,
        [68] = 'A', [69] = 'N', [70] = 'M', [71] = 'F', [72] = 16
    };

    g_assert_cmpuint(gif_player_count_webp_frames_for_test(webp, sizeof(webp)), ==, 2);
    g_assert_cmpuint(gif_player_count_webp_frames_for_test(truncated, sizeof(truncated)), ==, 0);
    g_assert_cmpuint(gif_player_count_webp_frames_for_test(trailing, sizeof(trailing)), ==, 0);
    g_assert_cmpuint(gif_player_count_webp_frames_for_test(NULL, 0), ==, 0);
}

static void test_gif_player_native_animation_starts_with_root_frame(void) {
#ifdef __ANDROID__
    g_test_skip("POSIX shared memory unavailable on Android");
#else
    pixelterm_env_set_for_test("TERM", "xterm-kitty");
    pixelterm_env_set_for_test("KITTY_WINDOW_ID", "1");
    pixelterm_env_unset_for_test("SSH_CONNECTION");
    pixelterm_env_unset_for_test("SSH_CLIENT");
    pixelterm_env_unset_for_test("TMUX");
    pixelterm_env_unset_for_test("STY");
    if (!native_kitty_shm_available_for_test()) {
        g_test_skip("native Kitty SHM unavailable");
        pixelterm_env_reset_for_test();
        return;
    }

    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_KITTY, 4);
    g_assert_nonnull(player);

    GdkPixbuf *red = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
    GdkPixbuf *blue = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
    gdk_pixbuf_fill(red, 0xff0000ff);
    gdk_pixbuf_fill(blue, 0x0000ffff);
    GdkPixbufSimpleAnim *animation = gdk_pixbuf_simple_anim_new(1, 1, 10.0);
    gdk_pixbuf_simple_anim_set_loop(animation, TRUE);
    gdk_pixbuf_simple_anim_add_frame(animation, red);
    gdk_pixbuf_simple_anim_add_frame(animation, blue);
    g_object_unref(red);
    g_object_unref(blue);

    player->animation = gif_animation_wrap(GDK_PIXBUF_ANIMATION(animation));
    player->iter = gif_cursor_new(player->animation, FALSE);
    player->is_animated = TRUE;
    player->total_frames = 2;

    gchar *output = capture_output(play_capture, player);

    g_assert_nonnull(strstr(output, "\033_Ga=T"));
    g_assert_nonnull(strstr(output, ",i="));
    g_assert_nonnull(strstr(output, "\033_Ga=a,i="));
    g_assert_nonnull(strstr(output, ",r=1,z=100,q=2\033\\"));
    g_assert_nonnull(strstr(output, ",s=2,q=2\033\\"));
    g_assert_true(player->kitty_animation_prepared);
    g_assert_false(player->kitty_animation_complete);
    g_assert_cmpuint(player->kitty_animation_frame_count, ==, 1);
    g_assert_cmpint(player->kitty_animation_source_width, ==, 1);
    g_assert_cmpint(player->kitty_animation_source_height, ==, 1);
    g_assert_cmpint(player->kitty_animation_display_width, >, 0);
    g_assert_cmpint(player->kitty_animation_display_height, >, 0);
    g_assert_cmpuint(player->timer_id, !=, 0);

    g_free(capture_output(pause_capture, player));
    g_free(capture_output(stop_capture, player));
    gif_player_destroy(player);
    g_free(output);
    pixelterm_env_reset_for_test();
#endif
}

static void test_gif_player_ssh_animation_preloads_before_play(gconstpointer data) {
    pixelterm_env_set_for_test("TERM", "xterm-kitty");
    pixelterm_env_unset_for_test("SSH_CONNECTION");
    pixelterm_env_unset_for_test("SSH_CLIENT");
    pixelterm_env_set_for_test((const gchar *)data, "host 1 host 2");
    pixelterm_env_unset_for_test("PIXELTERM_KITTY_SHM");
    pixelterm_env_unset_for_test("TMUX");
    pixelterm_env_unset_for_test("STY");
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_KITTY, 4);
    g_assert_nonnull(player);
    GdkPixbuf *red = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
    GdkPixbuf *blue = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
    gdk_pixbuf_fill(red, 0xff0000ff);
    gdk_pixbuf_fill(blue, 0x0000ffff);
    GdkPixbufSimpleAnim *animation = gdk_pixbuf_simple_anim_new(1, 1, 10.0);
    gdk_pixbuf_simple_anim_set_loop(animation, TRUE);
    gdk_pixbuf_simple_anim_add_frame(animation, red);
    gdk_pixbuf_simple_anim_add_frame(animation, blue);
    g_object_unref(red);
    g_object_unref(blue);
    player->animation = gif_animation_wrap(GDK_PIXBUF_ANIMATION(animation));
    player->iter = gif_cursor_new(player->animation, FALSE);
    player->is_animated = TRUE;
    player->total_frames = 2;

    gchar *output = capture_output(play_capture, player);
    g_assert_true(player->kitty_animation_prepared);
    g_assert_false(player->kitty_animation_complete);
    g_assert_cmpuint(player->kitty_animation_frame_count, ==, 1);
    g_assert_cmpuint(player->kitty_animation_shm_names->len, ==, 0);
    g_assert_nonnull(strstr(output, "\033_Ga=T,f=32"));
    g_assert_nonnull(strstr(output, ";/wAA/w==\033\\"));
    g_assert_nonnull(strstr(output, ",s=1,q=2\033\\"));
    g_assert_null(strstr(output, "t=s"));
    g_assert_null(strstr(output, ",s=2,"));
    g_assert_null(strstr(output, ",s=3,"));
    g_free(output);

    GSource *source = g_main_context_find_source_by_id(NULL, player->timer_id);
    g_assert_nonnull(source);
    /* Upload scheduling must not wait for the GIF's 100 ms frame interval. */
    g_assert_cmpint(g_source_get_ready_time(source) - g_get_monotonic_time(), <=, 20000);
    g_free(capture_output(pause_capture, player));
    output = capture_output(play_capture, player);
    g_assert_null(strstr(output, "a=T"));
    g_assert_null(strstr(output, ",s=2,"));
    g_assert_null(strstr(output, ",s=3,"));
    g_free(output);

    g_source_remove(player->timer_id);
    player->timer_id = 0;
    output = capture_output(next_frame_capture, player);
    const gchar *frame = strstr(output, "\033_Ga=f,f=32");
    const gchar *play = strstr(output, ",s=3,v=1,q=2\033\\");
    g_assert_nonnull(frame);
    g_assert_nonnull(strstr(output, ";AAD//w==\033\\"));
    g_assert_nonnull(strstr(output, ",z=100,"));
    g_assert_nonnull(play);
    g_assert_true(frame < play);
    g_assert_null(strstr(output, "t=s"));
    g_assert_true(player->kitty_animation_complete);
    g_assert_cmpuint(player->kitty_animation_frame_count, ==, 2);
    g_assert_cmpint(player->timer_id != 0, ==, player->kitty_animation_resume_frame != 0);
    g_free(output);

    g_free(capture_output(pause_capture, player));
    output = capture_output(play_capture, player);
    g_assert_null(strstr(output, "a=T"));
    g_assert_null(strstr(output, "a=f"));
    g_assert_nonnull(strstr(output, ",s=3,v=1,q=2\033\\"));
    g_assert_cmpint(player->timer_id != 0, ==, player->kitty_animation_resume_frame != 0);
    g_free(output);
    g_free(capture_output(stop_capture, player));
    gif_player_destroy(player);
    pixelterm_env_reset_for_test();
}

static void test_gif_player_ssh_upload_yields(gconstpointer data) {
    pixelterm_env_set_for_test("TERM", "xterm-kitty");
    pixelterm_env_set_for_test("SSH_CONNECTION", "host 1 host 2");
    pixelterm_env_unset_for_test("TMUX");
    pixelterm_env_unset_for_test("STY");
    gboolean scaled = GPOINTER_TO_INT(data);
    gint size = scaled ? 1500 : 512;
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_KITTY, 4);
    GdkPixbuf *pixel = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, size, size);
    gdk_pixbuf_fill(pixel, 0xff0000ff);
    GdkPixbufSimpleAnim *animation = gdk_pixbuf_simple_anim_new(size, size, 10.0);
    gdk_pixbuf_simple_anim_set_loop(animation, TRUE);
    gdk_pixbuf_simple_anim_add_frame(animation, pixel);
    gdk_pixbuf_simple_anim_add_frame(animation, pixel);
    g_object_unref(pixel);
    player->animation = gif_animation_wrap(GDK_PIXBUF_ANIMATION(animation));
    player->iter = gif_cursor_new(player->animation, FALSE);
    player->is_animated = TRUE;
    player->total_frames = 2;
    g_assert_cmpint(gif_player_set_render_area(player, 80, 40, 2, 36, 40, 20), ==, ERROR_NONE);
    gchar *output = capture_output(play_capture, player);
    g_assert_true(player->kitty_animation_prepared);
    g_assert_cmpuint(strlen(output), <=, 73728);
    g_free(output);
    if (player->timer_id) { g_source_remove(player->timer_id); player->timer_id = 0; }
    output = capture_output(next_frame_capture, player);
    g_assert_cmpuint(strlen(output), <=, 73728);
    g_assert_cmpuint(player->kitty_animation_frame_count, ==, 1);
    /* A preempted 2 ms batch may make no progress; the loop below must finish. */
    g_assert_false(player->kitty_animation_complete);
    g_free(output);
    GString *all = g_string_new(NULL);
    for (guint i = 0; i < 2000 && !player->kitty_animation_complete; i++) {
        if (player->timer_id) { g_source_remove(player->timer_id); player->timer_id = 0; }
        output = capture_output(next_frame_capture, player);
        g_assert_cmpuint(strlen(output), <=, 73728);
        g_string_append(all, output); g_free(output);
    }
    g_assert_true(player->kitty_animation_complete);
    g_assert_cmpuint(player->timer_id, ==, 0);
    g_assert_cmpint(player->kitty_animation_transfer_width, <=, 400);
    g_assert_cmpint(player->kitty_animation_transfer_height, <=, 400);
    g_assert_nonnull(strstr(all->str, ",s=3,v=1,q=2"));
    g_string_free(all, TRUE);
    g_free(capture_output(stop_capture, player));
    gif_player_destroy(player);
    pixelterm_env_reset_for_test();
}

static void test_gif_player_native_animation_rejects_geometry_changes(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_KITTY, 4);
    g_assert_nonnull(player);
    player->kitty_animation_source_width = 320;
    player->kitty_animation_source_height = 240;

    g_assert_true(gif_player_native_geometry_matches_for_test(player, 320, 240));
    g_assert_false(gif_player_native_geometry_matches_for_test(player, 319, 240));
    g_assert_false(gif_player_native_geometry_matches_for_test(player, 320, 239));
    g_assert_false(gif_player_native_geometry_matches_for_test(NULL, 320, 240));

    gif_player_destroy(player);
}

static void test_gif_player_native_animation_hands_complete_loop_to_kitty(void) {
#ifdef __ANDROID__
    g_test_skip("POSIX shared memory unavailable on Android");
#else
    pixelterm_env_set_for_test("TERM", "xterm-kitty");
    pixelterm_env_set_for_test("KITTY_WINDOW_ID", "1");
    pixelterm_env_unset_for_test("SSH_CONNECTION");
    pixelterm_env_unset_for_test("SSH_CLIENT");
    pixelterm_env_unset_for_test("TMUX");
    pixelterm_env_unset_for_test("STY");
    if (!native_kitty_shm_available_for_test()) {
        g_test_skip("native Kitty SHM unavailable");
        pixelterm_env_reset_for_test();
        return;
    }

    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_KITTY, 4);
    g_assert_nonnull(player);

    GdkPixbuf *red = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
    GdkPixbuf *blue = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
    gdk_pixbuf_fill(red, 0xff0000ff);
    gdk_pixbuf_fill(blue, 0x0000ffff);
    GdkPixbufSimpleAnim *animation = gdk_pixbuf_simple_anim_new(1, 1, 10.0);
    gdk_pixbuf_simple_anim_set_loop(animation, TRUE);
    gdk_pixbuf_simple_anim_add_frame(animation, red);
    gdk_pixbuf_simple_anim_add_frame(animation, blue);
    g_object_unref(red);
    g_object_unref(blue);

    player->animation = gif_animation_wrap(GDK_PIXBUF_ANIMATION(animation));
    player->iter = gif_cursor_new(player->animation, FALSE);
    player->is_animated = TRUE;
    player->total_frames = 2;
    g_free(capture_output(play_capture, player));

    /* Exercise handoff at the start of the loop, independent of test latency. */
    player->kitty_animation_play_started_us = 0;
    g_source_remove(player->timer_id);
    player->timer_id = 0;
    gchar *output = capture_output(next_frame_capture, player);

    g_assert_nonnull(strstr(output, "\033_Ga=f"));
    g_assert_nonnull(strstr(output, ",z="));
    g_assert_nonnull(strstr(output, ",s=3,v=1,q=2\033\\"));
    g_assert_true(player->kitty_animation_complete);
    g_assert_cmpuint(player->kitty_animation_frame_count, ==, 2);
    g_assert_cmpint(player->kitty_animation_elapsed_ms, ==, 100);
    g_assert_cmpuint(player->timer_id, ==, 0);

    GifPlayerLayoutCall layout_call = {player, 40, 20};
    gchar *layout_output = capture_output(layout_capture, &layout_call);
    g_assert_nonnull(strstr(layout_output, "\033_Ga=d,d=I"));
    g_assert_nonnull(strstr(layout_output, "\033_Ga=T"));
    g_assert_true(player->kitty_animation_prepared);
    g_assert_false(player->kitty_animation_complete);
    g_assert_cmpuint(player->kitty_animation_frame_count, ==, 1);
    g_assert_cmpuint(player->timer_id, !=, 0);

    g_free(capture_output(stop_capture, player));
    gif_player_destroy(player);
    g_free(output);
    g_free(layout_output);
    pixelterm_env_reset_for_test();
#endif
}

static void test_gif_player_native_animation_waits_when_frame_is_unchanged(void) {
#ifdef __ANDROID__
    g_test_skip("POSIX shared memory unavailable on Android");
#else
    pixelterm_env_set_for_test("TERM", "xterm-kitty");
    pixelterm_env_set_for_test("KITTY_WINDOW_ID", "1");
    pixelterm_env_unset_for_test("SSH_CONNECTION");
    pixelterm_env_unset_for_test("SSH_CLIENT");
    pixelterm_env_unset_for_test("TMUX");
    pixelterm_env_unset_for_test("STY");
    if (!native_kitty_shm_available_for_test()) {
        g_test_skip("native Kitty SHM unavailable");
        pixelterm_env_reset_for_test();
        return;
    }

    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_KITTY, 4);
    g_assert_nonnull(player);
    GdkPixbuf *first = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
    GdkPixbuf *second = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
    GdkPixbufSimpleAnim *animation = gdk_pixbuf_simple_anim_new(1, 1, 10.0);
    gdk_pixbuf_simple_anim_set_loop(animation, TRUE);
    gdk_pixbuf_simple_anim_add_frame(animation, first);
    gdk_pixbuf_simple_anim_add_frame(animation, second);
    g_object_unref(first);
    g_object_unref(second);
    player->animation = gif_animation_wrap(GDK_PIXBUF_ANIMATION(animation));
    player->iter = gif_cursor_new(player->animation, FALSE);
    player->is_animated = TRUE;
    player->total_frames = 2;

    g_free(capture_output(play_capture, player));
    g_source_remove(player->timer_id);
    player->timer_id = 0;
    player->kitty_animation_current_delay_ms = 130;
    player->kitty_animation_elapsed_ms = 0;
    gif_player_set_advance_hook_for_test(unchanged_frame_advance);
    gchar *output = capture_output(next_frame_capture, player);

    g_assert_cmpstr(output, ==, "");
    g_assert_true(player->kitty_animation_prepared);
    g_assert_false(player->kitty_animation_disabled);
    g_assert_cmpuint(player->kitty_animation_frame_count, ==, 1);
    g_assert_cmpuint(player->kitty_animation_unchanged_ticks, ==, 1);

    for (guint i = 0; i < 8; i++) {
        if (player->timer_id != 0) {
            g_source_remove(player->timer_id);
            player->timer_id = 0;
        }
        g_free(capture_output(next_frame_capture, player));
    }
    gif_player_set_advance_hook_for_test(NULL);
    g_assert_false(player->kitty_animation_prepared);
    g_assert_true(player->kitty_animation_disabled);

    g_free(output);
    g_free(capture_output(stop_capture, player));
    gif_player_destroy(player);
    pixelterm_env_reset_for_test();
#endif
}

static void test_gif_player_public_accessors(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_TEXT, 4);
    if (!player) {
        g_test_skip("gif player unavailable");
        return;
    }

    if (!player->renderer) {
        g_test_skip("gif player renderer unavailable");
        gif_player_destroy(player);
        return;
    }

    g_assert_false(gif_player_is_loaded_file(player, "image.gif"));
    gif_player_set_color_enhance(player, COLOR_ENHANCE_VIVID);
    g_assert_cmpint(player->renderer->config.profile.color_enhance, ==, COLOR_ENHANCE_VIVID);
    player->filepath = g_strdup("image.gif");
    g_assert_true(gif_player_is_loaded_file(player, "image.gif"));
    g_assert_false(gif_player_is_loaded_file(player, "other.gif"));
    g_assert_false(gif_player_is_loaded_file(NULL, "image.gif"));
    g_assert_false(gif_player_is_loaded_file(player, NULL));

    gif_player_destroy(player);
}

static void test_gif_player_play_without_load(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_AUTO, 9);
    g_assert_nonnull(player);

    g_assert_cmpint(gif_player_play(player), ==, ERROR_INVALID_IMAGE);

    gif_player_destroy(player);
}

static void test_gif_player_pause_stop_without_play(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_AUTO, 9);
    g_assert_nonnull(player);

    g_assert_cmpint(gif_player_pause(player), ==, ERROR_NONE);
    g_assert_cmpint(gif_player_stop(player), ==, ERROR_NONE);
    g_assert_false(gif_player_is_playing(player));

    gif_player_destroy(player);
}

static void test_gif_player_stop_resets_iterator_for_replay(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_TEXT, 4);
    g_assert_nonnull(player);

    GdkPixbuf *first = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1, 1);
    GdkPixbuf *second = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1, 1);
    gdk_pixbuf_fill(first, 0xff0000ff);
    gdk_pixbuf_fill(second, 0x0000ffff);
    GdkPixbufSimpleAnim *animation = gdk_pixbuf_simple_anim_new(1, 1, 10.0);
    gdk_pixbuf_simple_anim_set_loop(animation, TRUE);
    gdk_pixbuf_simple_anim_add_frame(animation, first);
    gdk_pixbuf_simple_anim_add_frame(animation, second);
    g_object_unref(first);
    g_object_unref(second);

    player->animation = gif_animation_wrap(GDK_PIXBUF_ANIMATION(animation));
    player->iter = gif_cursor_new(player->animation, FALSE);
    player->is_animated = TRUE;
    gif_cursor_advance(player->iter, -1);
    g_assert_true(gif_cursor_frame(player->iter) != NULL);

    g_assert_cmpint(gif_player_stop(player), ==, ERROR_NONE);
    g_assert_null(player->iter);
    g_assert_cmpint(gif_player_play(player), ==, ERROR_NONE);
    g_assert_nonnull(player->iter);

    gif_player_stop(player);
    gif_player_destroy(player);
}

static void test_gif_player_prepare_for_redraw_preserves_iterator(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_TEXT, 4);
    g_assert_nonnull(player);
    GdkPixbuf *first = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1, 1);
    GdkPixbufSimpleAnim *animation = gdk_pixbuf_simple_anim_new(1, 1, 10.0);
    gdk_pixbuf_simple_anim_set_loop(animation, TRUE);
    gdk_pixbuf_simple_anim_add_frame(animation, first);
    g_object_unref(first);
    player->animation = gif_animation_wrap(GDK_PIXBUF_ANIMATION(animation));
    player->iter = gif_cursor_new(player->animation, FALSE);
    player->is_animated = TRUE;
    player->is_playing = TRUE;
    player->kitty_animation_prepared = TRUE;
    player->kitty_animation_elapsed_ms = 900;
    player->kitty_animation_current_delay_ms = 100;
    GifCursor *iter = player->iter;

    g_assert_cmpint(gif_player_prepare_for_redraw(player), ==, ERROR_NONE);

    g_assert_false(player->is_playing);
    g_assert_true(player->iter == iter);
    g_assert_true(player->resume_from_current_frame);
    g_assert_cmpint(player->kitty_animation_elapsed_ms, ==, 900);
    g_assert_cmpint(player->kitty_animation_current_delay_ms, ==, 100);

    g_assert_cmpint(gif_player_set_render_area(player, 80, 24, 2, 20, 80, 20), ==, ERROR_NONE);
    g_assert_cmpint(player->kitty_animation_elapsed_ms, ==, 900);
    g_assert_cmpint(player->kitty_animation_current_delay_ms, ==, 100);

    gif_player_destroy(player);
}

static void refresh_paused_capture(gpointer data) {
    g_assert_cmpint(gif_player_refresh_paused_frame(data), ==, ERROR_NONE);
}

static void test_paused_refresh_keeps_iterator_and_timer_stopped(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_TEXT, 4);
    GdkPixbuf *pixel = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
    gdk_pixbuf_fill(pixel, 0xff0000ff);
    GdkPixbufSimpleAnim *animation = gdk_pixbuf_simple_anim_new(1, 1, 10.0);
    gdk_pixbuf_simple_anim_add_frame(animation, pixel);
    gdk_pixbuf_simple_anim_add_frame(animation, pixel);
    g_object_unref(pixel);
    player->animation = gif_animation_wrap(GDK_PIXBUF_ANIMATION(animation));
    player->iter = gif_cursor_new(player->animation, FALSE);
    GifCursor *iter = player->iter;
    gchar *output = capture_output(refresh_paused_capture, player);
    g_assert_cmpuint(strlen(output), >, 0);
    g_assert_false(player->is_playing);
    g_assert_cmpuint(player->timer_id, ==, 0);
    g_assert_true(player->iter == iter);
    g_assert_cmpint(gif_player_refresh_paused_frame(NULL), ==, ERROR_INVALID_ARGS);
    ChafaTermInfo *term = player->renderer->term_info;
    g_free(capture_output(refresh_paused_capture, player));
    g_assert_true(player->renderer->term_info == term);
    gif_player_set_render_area(player, 10, 10, 1, 8, 8, 8);
    g_free(capture_output(refresh_paused_capture, player));
    g_assert_true(player->renderer->term_info != term);
    term = player->renderer->term_info;
    player->renderer->config.profile.protocol = RENDER_PROTOCOL_AUTO;
    g_free(capture_output(refresh_paused_capture, player));
    g_assert_true(player->renderer->term_info != term);
    g_free(output);
    gif_player_destroy(player);
}

static void test_gif_player_redraw_and_layout_noops(void) {
    g_assert_cmpint(gif_player_prepare_for_redraw(NULL), ==, ERROR_NONE);
    g_assert_cmpint(gif_player_set_render_area(NULL, 80, 24, 2, 20, 80, 20), ==, ERROR_NONE);
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_TEXT, 4);
    g_assert_cmpint(gif_player_set_render_area(player, 80, 24, 2, 20, 80, 20), ==, ERROR_NONE);
    player->kitty_animation_prepared = TRUE;
    player->kitty_animation_id = 4242;

    g_assert_cmpint(gif_player_prepare_for_redraw(player), ==, ERROR_NONE);
    g_assert_cmpint(gif_player_set_render_area(player, 80, 24, 2, 20, 80, 20), ==, ERROR_NONE);
    g_assert_true(player->kitty_animation_prepared);
    g_assert_cmpuint(player->kitty_animation_id, ==, 4242);

    player->kitty_animation_prepared = FALSE;
    player->kitty_animation_id = 0;
    gif_player_destroy(player);
}

static void test_gif_player_load_invalid_path(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_AUTO, 9);
    g_assert_nonnull(player);

    g_assert_cmpint(gif_player_load(player, "/path/does/not/exist.gif"), ==, ERROR_FILE_NOT_FOUND);

    gif_player_destroy(player);
}

static void test_gif_player_present_text_frame_skips_identical_lines(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_TEXT, 4);
    if (!player) {
        g_test_skip("gif player unavailable");
        return;
    }

    g_assert_cmpint(gif_player_set_render_area(player, 4, 10, 2, 2, 4, 2), ==, ERROR_NONE);

    GString *rendered = g_string_new("AB\nCD\n");
    GifPlayerPresentCall call = {
        .player = player,
        .rendered = rendered,
        .rendered_width = 2,
        .rendered_height = 2,
        .graphics_mode = FALSE,
    };

    gchar *first = capture_output(present_frame_capture, &call);
    gchar *second = capture_output(present_frame_capture, &call);

    g_assert_nonnull(g_strstr_len(first, -1, "\033[2;1H"));
    g_assert_cmpstr(second, ==, "");

    rendered->str[0] = '\0';
    g_free(capture_output(present_frame_capture, &call));
    rendered->str[1] = 'X';
    gchar *changed = capture_output(present_frame_capture, &call);
    g_assert_nonnull(strstr(changed, "\033[2;1H"));
    g_free(changed);
    call.rendered_width = 4;
    changed = capture_output(present_frame_capture, &call);
    g_assert_nonnull(strstr(changed, "\033[2;1H"));
    g_free(changed);

    g_free(first);
    g_free(second);
    g_string_free(rendered, TRUE);
    gif_player_destroy(player);
}

static void test_gif_player_layout_change_repaints_cached_text_frame(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_TEXT, 4);
    if (!player) {
        g_test_skip("gif player unavailable");
        return;
    }

    GString *rendered = g_string_new("AB\nCD\n");
    GifPlayerPresentCall call = {
        .player = player,
        .rendered = rendered,
        .rendered_width = 2,
        .rendered_height = 2,
        .graphics_mode = FALSE,
    };

    g_assert_cmpint(gif_player_set_render_area(player, 4, 10, 2, 2, 4, 2), ==, ERROR_NONE);
    g_free(capture_output(present_frame_capture, &call));

    g_assert_cmpint(gif_player_set_render_area(player, 4, 10, 4, 2, 4, 2), ==, ERROR_NONE);
    gchar *output = capture_output(present_frame_capture, &call);

    g_assert_nonnull(g_strstr_len(output, -1, "\033[4;1H"));

    g_free(output);
    g_string_free(rendered, TRUE);
    gif_player_destroy(player);
}

static void test_gif_short_delay_and_disposal(gconstpointer data) {
    /* Two pixels. Red on the left, restore transparency, then blue on the right. */
    guint8 gif[] = {'G',  'I', 'F', '8',  '9',  'a', 2,   0,  1,    0, 0x81, 0,    0, 0, 0,
                    0,    255, 0,   0,    0,    0,   255, 0,  0,    0, 0x21, 0xf9, 4, 9, 1,
                    0,    0,   0,   0x2c, 0,    0,   0,   0,  1,    0, 1,    0,    0, 2, 2,
                    0x4c, 1,   0,   0x21, 0xf9, 4,   1,   20, 0,    0, 0,    0x2c, 1, 0, 0,
                    0,    1,   0,   1,    0,    0,   2,   2,  0x54, 1, 0,    0x3b};
    if (GPOINTER_TO_INT(data) == 2) {
        gif[7] = gif[9] = 32; /* Canvas over 8192 x 8192, no decoder allocation. */
        GInputStream *stream = g_memory_input_stream_new_from_data(gif, sizeof gif, NULL);
        g_assert_null(gif_animation_load(stream, gif, sizeof gif));
        g_object_unref(stream);
        return;
    }
    gboolean broken = GPOINTER_TO_INT(data) == 3;
    gif[29] = broken ? 1 : GPOINTER_TO_INT(data);
    if (broken)
        gif[57] = 4; /* Second image starts outside the canvas. */
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_TEXT, 4);
    gchar *path = NULL;
    gint fd = g_file_open_tmp("pixelterm-disposal-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const gchar *)gif, sizeof gif, NULL));
    g_assert_cmpint(gif_player_load(player, path), ==, ERROR_NONE);
    g_unlink(path);
    g_free(path);
    g_assert_cmpint(gif_cursor_delay(player->iter), ==, 10);
    g_assert_cmpint(player->total_frames, ==, 2);
    if (broken) {
        player->is_playing = TRUE;
        player->synthetic_timeline = TRUE;
        player->kitty_animation_play_position_us = 10000;
        g_free(capture_output(next_frame_capture, player));
        g_assert_false(player->is_playing);
        g_assert_cmpuint(player->timer_id, ==, 0);
        gif_player_destroy(player);
        return;
    }
    const guint8 *pixels = gdk_pixbuf_get_pixels(gif_cursor_frame(player->iter));
    g_assert_cmpint(pixels[0], ==, 255);
    g_assert_cmpint(pixels[7], ==, 0);
    g_assert_false(gif_cursor_advance(player->iter, 9999));
    g_assert_true(gif_cursor_advance(player->iter, 10000));
    g_assert_cmpint(gif_cursor_delay(player->iter), ==, 200);
    g_assert_cmpint(pixels[3], ==, 0);
    g_assert_cmpint(pixels[6], ==, 255);
    g_assert_true(gif_cursor_advance(player->iter, 210000));
    g_assert_cmpint(pixels[0], ==, 255);
    g_assert_cmpint(pixels[7], ==, 0);
    gif_player_destroy(player);
}

static GifPlayer *real_ssh_gif_for_test(void) {
    pixelterm_env_set_for_test("TERM", "xterm-kitty");
    pixelterm_env_set_for_test("SSH_CONNECTION", "host 1 host 2");
    pixelterm_env_unset_for_test("TMUX");
    pixelterm_env_unset_for_test("STY");
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_KITTY, 4);
    gsize length;
    /* Real GIF: red 100 ms, blue 200 ms, green 300 ms, looping. */
    guchar *bytes = g_base64_decode("R0lGODlhQABAAIEAAP8AAAAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQACgAAACwAAAAAQABAAAAIaQABCBxIsKDBgwgTKlzIsKHDhxAjSpxIsaLFixgzatzIsaPHjyBDihxJsqTJkyhTqlzJsqXLlzBjypxJs6bNmzhz6tzJs6fPn0CDCh1KtKjRo0iTKl3KtKnTp1CjSp1KtarVq1izagUQEAAh+QQBFAABACwAAAAAQABAAIEAAP8AAAAAAAAAAAAIaQABCBxIsKDBgwgTKlzIsKHDhxAjSpxIsaLFixgzatzIsaPHjyBDihxJsqTJkyhTqlzJsqXLlzBjypxJs6bNmzhz6tzJs6fPn0CDCh1KtKjRo0iTKl3KtKnTp1CjSp1KtarVq1izagUQEAAh+QQBHgABACwAAAAAQABAAIEA/wAAAAAAAAAAAAAIaQABCBxIsKDBgwgTKlzIsKHDhxAjSpxIsaLFixgzatzIsaPHjyBDihxJsqTJkyhTqlzJsqXLlzBjypxJs6bNmzhz6tzJs6fPn0CDCh1KtKjRo0iTKl3KtKnTp1CjSp1KtarVq1izagUQEAA7", &length);
    gchar *path = NULL;
    gint fd = g_file_open_tmp("pixelterm-real-gif-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (gchar *)bytes, length, NULL));
    g_assert_cmpint(gif_player_load(player, path), ==, ERROR_NONE);
    g_unlink(path);
    g_free(path);
    g_free(bytes);
    return player;
}

static void drain_real_ssh_gif(GifPlayer *player) {
    for (guint i = 0; i < 100 && !player->kitty_animation_complete; i++) {
        if (player->timer_id) { g_source_remove(player->timer_id); player->timer_id = 0; }
        g_free(capture_output(next_frame_capture, player));
    }
    g_assert_true(player->kitty_animation_complete);
    g_assert_true(player->is_playing);
}

static void assert_gif_rgb(GifPlayer *player, guint32 rgb) {
    GdkPixbuf *frame = gif_cursor_frame(player->iter);
    const guchar *pixels = gdk_pixbuf_get_pixels(frame);
    g_assert_cmphex(((guint32)pixels[0] << 16) | ((guint32)pixels[1] << 8) | pixels[2], ==, rgb);
}

static void test_real_gif_paused_refresh_submits(void) {
    GifPlayer *player = real_ssh_gif_for_test();
    g_free(capture_output(play_capture, player));
    drain_real_ssh_gif(player);
    g_free(capture_output(pause_capture, player));
    gchar *output = capture_output(refresh_paused_capture, player);
    g_assert_nonnull(strstr(output, "a=T"));
    g_assert_null(player->kitty_animation_upload);
    g_assert_false(player->is_playing);
    g_assert_cmpuint(player->timer_id, ==, 0);
    g_free(output);
    g_free(capture_output(stop_capture, player));
    gif_player_destroy(player);
    pixelterm_env_reset_for_test();
}

static void test_real_gif_native_pause_snapshot(gconstpointer data) {
    GifPlayer *player = real_ssh_gif_for_test();
    g_free(capture_output(play_capture, player));
    drain_real_ssh_gif(player);
    if (GPOINTER_TO_INT(data)) {
        g_assert_cmpint(gif_player_prepare_for_redraw(player), ==, ERROR_NONE);
    } else g_free(capture_output(pause_capture, player));
    assert_gif_rgb(player, 0xff0000);
    g_free(capture_output(stop_capture, player));
    gif_player_destroy(player);
    pixelterm_env_reset_for_test();
}

static void test_real_gif_resize_resumes_snapshot(void) {
    GifPlayer *player = real_ssh_gif_for_test();
    g_free(capture_output(play_capture, player));
    drain_real_ssh_gif(player);
    player->kitty_animation_play_started_us = g_get_monotonic_time() - 130000;
    g_free(capture_output(pause_capture, player));
    for (gint width = 80; width < 82; width++) {
        g_assert_cmpint(gif_player_set_render_area(player, width, 40, 5, 30, 40, 20), ==, ERROR_NONE);
        g_free(capture_output(refresh_paused_capture, player));
        assert_gif_rgb(player, 0x0000ff);
    }
    g_usleep(250000);
    g_free(capture_output(play_capture, player));
    assert_gif_rgb(player, 0x0000ff);
    drain_real_ssh_gif(player);
    g_assert_cmpuint(player->kitty_animation_resume_frame, ==, 2);
    g_assert_cmpint(g_array_index(player->kitty_animation_delays, gint, 1), ==, 200);
    if (player->timer_id) { g_source_remove(player->timer_id); player->timer_id = 0; }
    gchar *restore = capture_output(next_frame_capture, player);
    g_assert_nonnull(strstr(restore, ",r=2,z=200,"));
    g_assert_cmpuint(player->kitty_animation_resume_frame, ==, 0);
    g_free(restore);
    g_free(capture_output(pause_capture, player));
    assert_gif_rgb(player, 0x0000ff);
    g_free(capture_output(stop_capture, player));
    gif_player_destroy(player);
    pixelterm_env_reset_for_test();
}

static void test_real_gif_pause_during_preload(void) {
    GifPlayer *player = real_ssh_gif_for_test();
    g_free(capture_output(play_capture, player));
    for (guint i = 0; i < 100 && player->kitty_animation_frame_count < 2; i++) {
        if (player->timer_id) { g_source_remove(player->timer_id); player->timer_id = 0; }
        g_free(capture_output(next_frame_capture, player));
    }
    g_assert_false(player->kitty_animation_complete);
    g_free(capture_output(pause_capture, player));
    assert_gif_rgb(player, 0xff0000);
    g_assert_cmpint(player->kitty_animation_play_position_us, ==, 0);
    g_free(capture_output(refresh_paused_capture, player));
    g_assert_null(player->kitty_animation_upload);
    g_free(capture_output(play_capture, player));
    drain_real_ssh_gif(player);
    g_free(capture_output(pause_capture, player));
    assert_gif_rgb(player, 0xff0000);
    g_free(capture_output(stop_capture, player));
    gif_player_destroy(player);
    pixelterm_env_reset_for_test();
}

static void test_real_gif_resume_software_clock(void) {
    GifPlayer *player = real_ssh_gif_for_test();
    g_free(capture_output(play_capture, player));
    drain_real_ssh_gif(player);
    player->kitty_animation_play_started_us = g_get_monotonic_time() - 130000;
    g_free(capture_output(pause_capture, player));
    g_free(capture_output(refresh_paused_capture, player));
    player->renderer->config.profile.protocol = RENDER_PROTOCOL_TEXT;
    g_free(capture_output(play_capture, player));
    g_assert_cmpint(player->kitty_animation_play_started_us, >, 0);
    player->kitty_animation_play_started_us -= 200000;
    if (player->timer_id) { g_source_remove(player->timer_id); player->timer_id = 0; }
    g_free(capture_output(next_frame_capture, player));
    assert_gif_rgb(player, 0x00ff00);
    g_free(capture_output(pause_capture, player));
    g_free(capture_output(stop_capture, player));
    gif_player_destroy(player);
    pixelterm_env_reset_for_test();
}

static void test_real_gif_upload_trailing_control(void) {
    GifPlayer *player = real_ssh_gif_for_test();
    g_free(capture_output(play_capture, player));
    g_assert_false(player->render_layout_valid);
    g_assert_nonnull(player->kitty_animation_upload);
    /* No-layout presentation already ends in ESC[J, before delay/stop controls. */
    g_string_append(player->kitty_animation_upload, "\033[J");
    drain_real_ssh_gif(player);
    g_free(capture_output(stop_capture, player));
    gif_player_destroy(player);
    pixelterm_env_reset_for_test();
}

static void exercise_gif_playback(gpointer data) {
    MediaPlayback gif = media_playback_for_gif(data);
    g_assert_true(gif.vtable->has_media(gif.player));
    g_assert_cmpint(gif.vtable->play(gif.player), ==, ERROR_NONE);
    g_assert_true(gif.vtable->is_playing(gif.player));
    g_assert_cmpint(gif.vtable->pause(gif.player), ==, ERROR_NONE);
    g_assert_false(gif.vtable->is_playing(gif.player));
    g_assert_false(gif.vtable->has_ended(gif.player));
    g_assert_cmpint(gif.vtable->play(gif.player), ==, ERROR_NONE);
    g_assert_true(gif.vtable->is_playing(gif.player));
    media_playback_teardown(gif);
}

static void test_gif_playback_controls(void) {
    g_free(capture_output(exercise_gif_playback, software_test_player()));
}

void register_gif_player_tests(void) {
    g_test_add_func("/gif_player/playback/controls", test_gif_playback_controls);
    g_test_add_func("/gif_player/profile", test_gif_player_profile);
    g_test_add_func("/gif_player/regression/preload_pause_snapshot", test_real_gif_pause_during_preload);
    g_test_add_func("/gif_player/regression/software_resume_clock", test_real_gif_resume_software_clock);
    g_test_add_func("/gif_player/regression/real_paused_refresh", test_real_gif_paused_refresh_submits);
    g_test_add_data_func("/gif_player/regression/real_pause_snapshot", NULL, test_real_gif_native_pause_snapshot);
    g_test_add_data_func("/gif_player/regression/real_redraw_snapshot", GINT_TO_POINTER(1), test_real_gif_native_pause_snapshot);
    g_test_add_func("/gif_player/regression/real_resize_resume", test_real_gif_resize_resumes_snapshot);
    g_test_add_func("/gif_player/regression/trailing_control", test_real_gif_upload_trailing_control);
    g_test_add_func("/gif_player/paused_refresh_preserves_state", test_paused_refresh_keeps_iterator_and_timer_stopped);
    g_test_add_data_func("/gif_player/native_animation/ssh_large_upload_yields", NULL, test_gif_player_ssh_upload_yields);
    g_test_add_data_func("/gif_player/native_animation/ssh_scales_before_budget", GINT_TO_POINTER(1), test_gif_player_ssh_upload_yields);
#if defined(__GLIBC__) || defined(__APPLE__)
    const gchar *operations[] = {"stop", "load", "pause", "redraw", "layout", "layout_presentation",
                                 "redraw_backoff", "layout_backoff",
                                 "native_play", "native_loading", "software_play",
                                 "software_play_recovered", "software_timer", "native_timer",
                                 "native_fallback", "backoff"};
    g_test_add_func("/gif_player/output_failure/native_root", test_gif_native_root_output_failure);
    g_test_add_data_func("/gif_player/output_failure/pause_retry/undelivered",
                         GUINT_TO_POINTER(0), test_gif_pause_stop_recovery);
    g_test_add_data_func("/gif_player/output_failure/pause_retry/delivered",
                         GUINT_TO_POINTER(1), test_gif_pause_stop_recovery);
    g_test_add_data_func("/gif_player/output_failure/pause_retry/undelivered_then_stop",
                         GUINT_TO_POINTER(2), test_gif_pause_stop_recovery);
    g_test_add_data_func("/gif_player/output_failure/pause_retry/delivered_then_stop",
                         GUINT_TO_POINTER(3), test_gif_pause_stop_recovery);
    for (guint i = 0; i < G_N_ELEMENTS(operations); i++) {
        gchar *path = g_strdup_printf("/gif_player/output_failure/%s", operations[i]);
        g_test_add_data_func(path, operations[i], test_gif_output_failure);
        g_free(path);
    }
#endif
    g_test_add_func("/gif_player/new_renderer_state", test_gif_player_new_renderer_state);
    g_test_add_func("/gif_player/set_renderer_ownership", test_gif_player_set_renderer_ownership);
    g_test_add_func("/gif_player/default_state", test_gif_player_default_state);
    g_test_add_func("/gif_player/native_animation/pause_and_stop", test_gif_player_native_animation_pause_and_stop);
    g_test_add_func("/gif_player/native_animation/count_gif_frames", test_gif_player_counts_gif_image_blocks);
    g_test_add_func("/gif_player/native_animation/count_webp_frames", test_gif_player_counts_webp_animation_frames);
    g_test_add_func("/gif_player/native_animation/starts_with_root_frame", test_gif_player_native_animation_starts_with_root_frame);
    g_test_add_data_func("/gif_player/native_animation/ssh_connection_preloads", "SSH_CONNECTION", test_gif_player_ssh_animation_preloads_before_play);
    g_test_add_data_func("/gif_player/native_animation/ssh_client_preloads", "SSH_CLIENT", test_gif_player_ssh_animation_preloads_before_play);
    g_test_add_func("/gif_player/native_animation/rejects_geometry_changes", test_gif_player_native_animation_rejects_geometry_changes);
    g_test_add_func("/gif_player/native_animation/hands_complete_loop_to_kitty", test_gif_player_native_animation_hands_complete_loop_to_kitty);
    g_test_add_func("/gif_player/native_animation/waits_when_frame_is_unchanged", test_gif_player_native_animation_waits_when_frame_is_unchanged);
    g_test_add_func("/gif_player/public_api/accessors", test_gif_player_public_accessors);
    g_test_add_func("/gif_player/play_without_load", test_gif_player_play_without_load);
    g_test_add_func("/gif_player/pause_stop_without_play", test_gif_player_pause_stop_without_play);
    g_test_add_func("/gif_player/stop_resets_iterator_for_replay", test_gif_player_stop_resets_iterator_for_replay);
    g_test_add_func("/gif_player/prepare_for_redraw_preserves_iterator", test_gif_player_prepare_for_redraw_preserves_iterator);
    g_test_add_func("/gif_player/redraw_and_layout_noops", test_gif_player_redraw_and_layout_noops);
    g_test_add_func("/gif_player/load_invalid_path", test_gif_player_load_invalid_path);
    g_test_add_data_func("/gif_player/short_delay_and_disposal", GINT_TO_POINTER(1),
                         test_gif_short_delay_and_disposal);
    g_test_add_data_func("/gif_player/zero_delay", NULL, test_gif_short_delay_and_disposal);
    g_test_add_data_func("/gif_player/oversized_canvas", GINT_TO_POINTER(2),
                         test_gif_short_delay_and_disposal);
    g_test_add_data_func("/gif_player/broken_frame", GINT_TO_POINTER(3),
                         test_gif_short_delay_and_disposal);
    g_test_add_func("/gif_player/present_text_frame/skips_identical_lines",
                    test_gif_player_present_text_frame_skips_identical_lines);
    g_test_add_func("/gif_player/present_text_frame/repaints_after_layout_change",
                    test_gif_player_layout_change_repaints_cached_text_frame);
}
