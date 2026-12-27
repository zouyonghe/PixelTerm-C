#include <errno.h>
#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "app.h"
#include "app_single_render_internal.h"
#include "app_single_render_test_internal.h"
#include "input_dispatch_test_support.h"
#include "pixbuf_utils.h"
#include "render_profile_fixture.h"
#include "test_output.h"
#include "ui_render_utils.h"

/* Exercise runtime control flow with the real renderer and existing test hooks. */
#define app_display_image_info runtime_display_image_info
#define app_display_help runtime_display_help
#define app_refresh_display runtime_refresh_display
#define app_process_async_render runtime_process_async_render
#include "../src/app_single_render_runtime.c"
#undef app_display_image_info
#undef app_display_help
#undef app_refresh_display
#undef app_process_async_render

typedef struct {
    gint gif_load_calls;
    gint gif_play_calls;
    ErrorCode gif_play_result;
    gint video_load_calls;
    gint video_play_calls;
    ErrorCode video_play_result;
    gint renderer_render_file_calls;
    gint renderer_render_data_calls;
    gint sync_end_calls;
    gint renderer_destroy_calls;
    gint renderer_init_calls;
    gboolean fail_decode;
    ErrorCode video_load_result;
    gboolean last_force_text;
    gboolean last_force_kitty;
    gboolean last_force_iterm2;
    gboolean last_force_sixel;
    gint clear_screen_calls;
    gint clear_area_calls;
    gint output_failure_stage;
} AppSingleRenderStubState;

static AppSingleRenderStubState g_app_single_render_stub_state;

static void render_current_image_capture(gpointer user_data) {
    PixelTermApp *app = (PixelTermApp *)user_data;
    g_assert_cmpint(app_render_current_image(app), ==, ERROR_NONE);
}

static MediaKind test_media_classify(const char *path);
static void test_get_terminal_cell_geometry(gint *cell_width, gint *cell_height);
static ErrorCode test_gif_player_load(GifPlayer *player, const gchar *filepath);
static gboolean test_gif_player_is_animated(const GifPlayer *player);
static ErrorCode test_gif_player_play(GifPlayer *player);
static ErrorCode test_video_player_load(VideoPlayer *player, const gchar *filepath);
static ErrorCode test_video_player_play(VideoPlayer *player);
static void test_renderer_destroy(ImageRenderer *renderer);
static ErrorCode test_renderer_initialize(ImageRenderer *renderer, const RendererConfig *config);
static GString *test_renderer_render_image_file(ImageRenderer *renderer, const char *filepath);
static GString *test_renderer_render_image_data(ImageRenderer *renderer, const guint8 *pixel_data,
                                                gint width, gint height, gint rowstride,
                                                gint n_channels);
static void test_renderer_get_rendered_dimensions(ImageRenderer *renderer, gint *width, gint *height);
static gboolean test_ui_begin_sync_update(void);
static void test_ui_end_sync_update(void);
static void test_ui_clear_screen_for_refresh(const PixelTermApp *app);
static gboolean test_ui_clear_kitty_images(const PixelTermApp *app);
static void test_ui_clear_single_view_lines(const PixelTermApp *app);
static void test_ui_clear_area(const PixelTermApp *app, gint top_row, gint height);

static ErrorCode test_video_refresh_paused(VideoPlayer *player) {
    g_assert_false(player->is_playing);
    return ERROR_NONE;
}
static ErrorCode test_gif_refresh_paused(GifPlayer *player) {
    g_assert_false(player->is_playing);
    return ERROR_NONE;
}

static const AppSingleRenderTestHooks k_app_single_render_test_hooks = {
    .video_player_refresh_paused_frame = test_video_refresh_paused,
    .gif_player_refresh_paused_frame = test_gif_refresh_paused,
    .media_classify = test_media_classify,
    .get_terminal_cell_geometry = test_get_terminal_cell_geometry,
    .gif_player_load = test_gif_player_load,
    .gif_player_is_animated = test_gif_player_is_animated,
    .gif_player_play = test_gif_player_play,
    .video_player_load = test_video_player_load,
    .video_player_play = test_video_player_play,
    .renderer_destroy = test_renderer_destroy,
    .renderer_initialize = test_renderer_initialize,
    .renderer_render_image_file = test_renderer_render_image_file,
    .renderer_render_image_data = test_renderer_render_image_data,
    .renderer_get_rendered_dimensions = test_renderer_get_rendered_dimensions,
    .ui_begin_sync_update = test_ui_begin_sync_update,
    .ui_end_sync_update = test_ui_end_sync_update,
    .ui_clear_screen_for_refresh = test_ui_clear_screen_for_refresh,
    .ui_clear_kitty_images = test_ui_clear_kitty_images,
    .ui_clear_single_view_lines = test_ui_clear_single_view_lines,
    .ui_clear_area = test_ui_clear_area,
};

static void app_single_render_reset_stubs(void) {
    memset(&g_app_single_render_stub_state, 0, sizeof(g_app_single_render_stub_state));
    g_app_single_render_stub_state.video_load_result = ERROR_NONE;
    g_app_single_render_stub_state.gif_play_result = ERROR_NONE;
}

static void destroy_render_test_app(PixelTermApp *app) {
    app_single_render_reset_test_hooks();

    if (!app) {
        return;
    }

    app_reset_image_view(app);
    g_clear_pointer(&app->still_renderer, renderer_destroy);
    g_clear_pointer(&app->image_files, g_ptr_array_unref);
    app->image_files = NULL;
    app->total_images = 0;
    app->current_index = 0;

    if (app->gif_player) {
        gif_player_destroy(app->gif_player);
        app->gif_player = NULL;
    }
    if (app->video_player) {
        video_player_destroy(app->video_player);
        app->video_player = NULL;
    }
    if (app->preloader) {
        preloader_destroy(app->preloader);
        app->preloader = NULL;
    }
}

static gboolean init_render_test_app(PixelTermApp *app) {
    if (!app) {
        return FALSE;
    }

    app->gif_player = fixture_gif_player_new(RENDER_PROTOCOL_TEXT, 1);
    app->video_player = fixture_video_player_new(RENDER_PROTOCOL_TEXT, 1, KITTY_TRANSFER_AUTO);
    if (!app->gif_player || !app->video_player) {
        destroy_render_test_app(app);
        return FALSE;
    }

    app->image_files = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(app->image_files, g_strdup("clip.mp4"));
    g_ptr_array_add(app->image_files, g_strdup("anim.gif"));
    g_ptr_array_add(app->image_files, g_strdup("still.png"));
    app->total_images = app->image_files->len;
    app->current_index = 0;
    app->mode = APP_MODE_SINGLE;
    app->term_width = 120;
    app->term_height = 40;
    app->video_scale = 1.0;
    app->image_zoom = 1.0;
    app->ui_text_hidden = TRUE;

    app_single_render_set_test_hooks(&k_app_single_render_test_hooks);
    return TRUE;
}

static void test_file_size_display_clamps_missing_values(void) {
    g_assert_cmpfloat(app_single_render_file_size_mb_for_display(-1), ==, 0.0);
    g_assert_cmpfloat(app_single_render_file_size_mb_for_display(0), ==, 0.0);
    g_assert_cmpfloat(app_single_render_file_size_mb_for_display(1024 * 1024), ==, 1.0);
}

static void test_single_view_render_switches_media_players(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();

    app.current_index = 0;
    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_true(app.video_player->is_playing);
    g_assert_false(app.gif_player->is_playing);
    g_assert_cmpint(g_app_single_render_stub_state.video_play_calls, ==, 1);
    g_assert_cmpint(g_app_single_render_stub_state.gif_play_calls, ==, 0);

    app.current_index = 1;
    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_true(app.gif_player->is_playing);
    g_assert_false(app.video_player->is_playing);
    g_assert_cmpint(g_app_single_render_stub_state.gif_play_calls, ==, 1);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 0);

    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_true(app.gif_player->is_playing);
    g_assert_cmpint(g_app_single_render_stub_state.gif_play_calls, ==, 2);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 0);

    app.current_index = 0;
    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_true(app.video_player->is_playing);
    g_assert_false(app.gif_player->is_playing);
    g_assert_cmpint(g_app_single_render_stub_state.video_play_calls, ==, 2);

    app.current_index = 2;
    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_false(app.video_player->is_playing);
    g_assert_false(app.gif_player->is_playing);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 1);

    destroy_render_test_app(&app);
}

static void test_single_view_video_load_failure_does_not_fallback_to_image_render(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    g_app_single_render_stub_state.video_load_result = ERROR_INVALID_IMAGE;
    app.current_index = 0;

    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_INVALID_IMAGE);
    g_assert_cmpint(g_app_single_render_stub_state.video_load_calls, ==, 1);
    g_assert_cmpint(g_app_single_render_stub_state.video_play_calls, ==, 0);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 0);

    destroy_render_test_app(&app);
}

static void test_single_view_video_play_failure_is_propagated(void) {
    PixelTermApp app = {0};
    g_assert_true(init_render_test_app(&app));
    app_single_render_reset_stubs();
    g_app_single_render_stub_state.video_play_result = ERROR_OUTPUT_IO;
    app.current_index = 0;
    app.needs_redraw = FALSE;
    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_OUTPUT_IO);
    g_assert_true(app.needs_redraw);
    g_assert_false(app.video_player->is_playing);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 0);
    destroy_render_test_app(&app);
}

static void test_single_view_gif_play_failure_falls_back_to_image_render(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    g_app_single_render_stub_state.gif_play_result = ERROR_INVALID_IMAGE;
    app.current_index = 1;

    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_cmpint(g_app_single_render_stub_state.gif_load_calls, ==, 1);
    g_assert_cmpint(g_app_single_render_stub_state.gif_play_calls, ==, 1);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 1);
    g_assert_false(app.gif_player->is_playing);

    destroy_render_test_app(&app);
}

static void test_single_view_render_preserves_info_visibility(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 2;
    app.info_visible = TRUE;

    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_true(app.info_visible);

    destroy_render_test_app(&app);
}

static void test_single_view_visible_shell_preserves_current_layout_contract(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 2;
    app.ui_text_hidden = FALSE;

    gchar *output = capture_output(render_current_image_capture, &app);

    g_assert_nonnull(g_strstr_len(output, -1, "\033[1;1H\033[2K"));
    g_assert_nonnull(g_strstr_len(output, -1, "Image View"));
    g_assert_nonnull(g_strstr_len(output, -1, "\033[3;1H\033[2K"));
    g_assert_nonnull(g_strstr_len(output, -1, "3/3"));
    g_assert_nonnull(g_strstr_len(output, -1, "\033[38;1H\033[2K"));
    g_assert_nonnull(g_strstr_len(output, -1, "\033[34mstill.png\033[0m"));
    g_assert_nonnull(g_strstr_len(output, -1, "\033[40;1H\033[2K"));
    g_assert_nonnull(g_strstr_len(output, -1, "Enter"));
    g_assert_nonnull(g_strstr_len(output, -1, "Preview"));

    g_free(output);
    destroy_render_test_app(&app);
}

static void test_info_overlay_renders_even_when_ui_text_is_hidden(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 2;
    app.info_visible = TRUE;
    app.render_profile.protocol = RENDER_PROTOCOL_KITTY;

    gchar *output = capture_output(render_current_image_capture, &app);
    g_assert_nonnull(g_strstr_len(output, -1, "File Info"));
    g_free(output);

    destroy_render_test_app(&app);
}

static void test_info_overlay_forces_text_rendering_over_graphics_modes(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 2;
    app.info_visible = TRUE;
    app.render_profile.protocol = RENDER_PROTOCOL_KITTY;

    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_true(g_app_single_render_stub_state.last_force_text);
    g_assert_false(g_app_single_render_stub_state.last_force_kitty);
    g_assert_false(g_app_single_render_stub_state.last_force_iterm2);
    g_assert_false(g_app_single_render_stub_state.last_force_sixel);

    destroy_render_test_app(&app);
}

static void test_help_overlay_forces_text_rendering_over_graphics_modes(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 2;
    app.help_visible = TRUE;
    app.render_profile.protocol = RENDER_PROTOCOL_KITTY;

    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_true(g_app_single_render_stub_state.last_force_text);
    g_assert_false(g_app_single_render_stub_state.last_force_kitty);
    g_assert_false(g_app_single_render_stub_state.last_force_iterm2);
    g_assert_false(g_app_single_render_stub_state.last_force_sixel);

    destroy_render_test_app(&app);
}

static void test_help_overlay_rerenders_during_single_view_redraw(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 2;
    app.help_visible = TRUE;

    gchar *output = capture_output(render_current_image_capture, &app);

    g_assert_nonnull(g_strstr_len(output, -1, "Image View Help"));
    g_assert_true(app.help_visible);

    g_free(output);
    destroy_render_test_app(&app);
}

static void test_help_overlay_clears_when_terminal_too_small_to_render(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 2;
    app.help_visible = TRUE;
    app.render_profile.protocol = RENDER_PROTOCOL_KITTY;
    app.term_width = 20;
    app.term_height = 6;

    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_false(app.help_visible);
    g_assert_false(g_app_single_render_stub_state.last_force_text);
    g_assert_true(g_app_single_render_stub_state.last_force_kitty);

    destroy_render_test_app(&app);
}

static void test_help_overlay_uses_full_clear_even_when_suppressed(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 2;
    app.help_visible = TRUE;
    app.suppress_full_clear = TRUE;

    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_cmpint(g_app_single_render_stub_state.clear_screen_calls, ==, 1);
    g_assert_cmpint(g_app_single_render_stub_state.clear_area_calls, ==, 0);

    destroy_render_test_app(&app);
}

static void test_help_overlay_pauses_video_and_skips_playback(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 0;
    app.help_visible = TRUE;
    app.video_player->is_playing = TRUE;
    app.video_player->has_video = TRUE;

    gchar *output = capture_output(render_current_image_capture, &app);

    g_assert_false(app.video_player->is_playing);
    g_assert_cmpint(g_app_single_render_stub_state.video_play_calls, ==, 0);
    g_assert_nonnull(g_strstr_len(output, -1, "Image View Help"));

    g_free(output);
    destroy_render_test_app(&app);
}

static void test_info_overlay_pauses_video_and_renders_panel(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 0;
    app.info_visible = TRUE;
    app.video_player->is_playing = TRUE;
    app.video_player->has_video = TRUE;

    gchar *output = capture_output(render_current_image_capture, &app);

    g_assert_false(app.video_player->is_playing);
    g_assert_cmpint(g_app_single_render_stub_state.video_play_calls, ==, 0);
    g_assert_nonnull(g_strstr_len(output, -1, "File Info"));

    g_free(output);
    destroy_render_test_app(&app);
}

static void test_info_overlay_does_not_render_when_terminal_too_short(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 2;
    app.info_visible = TRUE;
    app.term_width = 80;
    app.term_height = 9;

    gchar *output = capture_output(render_current_image_capture, &app);

    g_assert_null(g_strstr_len(output, -1, "File Info"));

    g_free(output);
    destroy_render_test_app(&app);
}

static void test_info_overlay_uses_full_terminal_height_for_fit(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 2;
    app.info_visible = TRUE;
    app.term_width = 80;
    app.term_height = 12;

    gchar *output = capture_output(render_current_image_capture, &app);

    g_assert_nonnull(g_strstr_len(output, -1, "File Info"));

    g_free(output);
    destroy_render_test_app(&app);
}

static void test_info_overlay_pauses_animated_gif_updates(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app_single_render_reset_stubs();
    app.current_index = 1;
    app.info_visible = TRUE;
    app.gif_player->is_playing = TRUE;

    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_false(app.gif_player->is_playing);
    g_assert_cmpint(g_app_single_render_stub_state.gif_play_calls, ==, 0);

    destroy_render_test_app(&app);
}

static void test_still_renderer_reuse(void) {
    PixelTermApp app = {0};
    app_single_render_reset_stubs();
    g_assert_true(init_render_test_app(&app));
    app.current_index = 2;
    app.render_profile = fixture_render_profile(RENDER_PROTOCOL_KITTY, 1);
    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_init_calls, ==, 1);
    app.term_width++;
    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_init_calls, ==, 2);
    app.info_visible = TRUE;
    g_free(capture_output(render_current_image_capture, &app));
    g_assert_true(g_app_single_render_stub_state.last_force_text);
    app.info_visible = FALSE;
    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_true(g_app_single_render_stub_state.last_force_kitty);
    destroy_render_test_app(&app);
}

static void test_decode_failure_ends_frame(gconstpointer data) {
    PixelTermApp app = {0};
    app_single_render_reset_stubs();
    g_assert_true(init_render_test_app(&app));
    gboolean zoom = GPOINTER_TO_INT(data);
    if (zoom) {
        g_ptr_array_add(app.image_files, g_strdup("tests/fixtures/terminal-startup.png"));
        app.current_index = app.total_images;
        app.total_images++;
    } else {
        app.current_index = 2;
    }
    app.image_zoom = zoom ? 2.0 : 1.0;
    g_app_single_render_stub_state.fail_decode = TRUE;
    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_INVALID_IMAGE);
    g_assert_cmpint(g_app_single_render_stub_state.sync_end_calls, ==, 1);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, zoom ? 0 : 1);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_data_calls, ==, zoom ? 1 : 0);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_destroy_calls, ==, 1);
    destroy_render_test_app(&app);
}

static void test_still_frame_output_across_cache_zoom_and_help(void) {
    PixelTermApp app = {0};
    app_single_render_reset_stubs();
    g_assert_true(init_render_test_app(&app));
    g_ptr_array_add(app.image_files, g_strdup("tests/fixtures/terminal-startup.png"));
    app.current_index = app.total_images;
    app.total_images++;
    app.term_width = 48;
    app.term_height = 18;
    app.render_profile = fixture_render_profile(RENDER_PROTOCOL_TEXT, 1);
    app.preloader = preloader_create();
    g_assert_nonnull(app.preloader);
    app.preload_enabled = TRUE;
    AppSingleRenderTestHooks hooks = {.get_terminal_cell_geometry = test_get_terminal_cell_geometry,
                                      .ui_begin_sync_update = test_ui_begin_sync_update,
                                      .ui_end_sync_update = test_ui_end_sync_update,
                                      .ui_clear_screen_for_refresh =
                                          test_ui_clear_screen_for_refresh};
    app_single_render_set_test_hooks(&hooks);

    /* Keep the one-time GIO debug message out of the captured frame. */
    g_vfs_get_default();
    gchar *plain = capture_output(render_current_image_capture, &app);
    g_assert_cmpstr(plain, !=, "");
    hooks.renderer_render_image_file = test_renderer_render_image_file;
    app.async.render_request = TRUE;
    gchar *cached = capture_output(render_current_image_capture, &app);
    g_assert_cmpstr(cached, ==, plain);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 0);

    app.image_zoom = 2.0;
    app.image_pan_x = 10000;
    gchar *zoom = capture_output(render_current_image_capture, &app);
    g_assert_cmpstr(zoom, !=, "");
    g_assert_cmpstr(zoom, !=, plain);
    g_assert_cmpfloat(app.image_pan_x, <, 10000);
    app.help_visible = TRUE;
    gchar *help = capture_output(render_current_image_capture, &app);
    g_assert_true(g_str_has_prefix(help, zoom));
    g_assert_nonnull(strstr(help, "Image View Help"));
    app.help_visible = FALSE;
    app.image_zoom = 1.0;
    gchar *restored = capture_output(render_current_image_capture, &app);
    g_assert_cmpstr(restored, ==, plain);
    g_assert_cmpfloat(app.image_pan_x, ==, 0.0);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 0);
    g_assert_cmpint(g_app_single_render_stub_state.sync_end_calls, ==, 5);
    g_free(restored);
    g_free(help);
    g_free(zoom);
    g_free(cached);
    g_free(plain);
    destroy_render_test_app(&app);
}

static void test_info_overlay_bypasses_preloader_cache(void) {
    PixelTermApp app = {0};
    if (!init_render_test_app(&app)) {
        g_test_skip("media players unavailable");
        return;
    }

    app.preloader = preloader_create();
    g_assert_nonnull(app.preloader);
    app.preload_enabled = TRUE;

    gint target_width = 0;
    gint target_height = 0;
    app_get_image_target_dimensions(&app, &target_width, &target_height);

    GString *cached_graphics = g_string_new("\033_Gf=100;cached\033\\");
    preloader_cache_add(app.preloader,
                        "still.png",
                        cached_graphics,
                        target_width,
                        target_height,
                        TRUE,
                        target_width,
                        target_height,
                        (PreloadFileSignature){0});
    g_string_free(cached_graphics, TRUE);

    app_single_render_reset_stubs();
    app.current_index = 2;
    app.info_visible = TRUE;
    app.render_profile.protocol = RENDER_PROTOCOL_KITTY;

    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 1);
    g_assert_true(g_app_single_render_stub_state.last_force_text);

    destroy_render_test_app(&app);
}

typedef struct {
    gboolean fail;
    GString *bytes;
    gint writes;
    gint allowed_writes;
} StillOutput;

static ssize_t still_output_write(void *data, const char *bytes, size_t length) {
    StillOutput *sink = data;
    if (++sink->writes > sink->allowed_writes && sink->fail) { errno = EIO; return -1; }
    g_string_append_len(sink->bytes, bytes, length);
    return (ssize_t)length;
}

static void test_still_output_failure(gconstpointer data) {
    gint stage = GPOINTER_TO_INT(data);
    PixelTermApp app = {0};
    app_single_render_reset_stubs();
    g_assert_true(init_render_test_app(&app));
    app.current_index = 2;
    app.ui_text_hidden = FALSE;
    g_app_single_render_stub_state.output_failure_stage = stage;
    StillOutput sink = {.fail = stage == 3, .bytes = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = still_output_write});
    ErrorCode result = app_render_current_image(&app);
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    terminal_output_set_sink(NULL);
    g_assert_cmpint(result, ==, ERROR_OUTPUT_IO);
    g_assert_cmpint(g_app_single_render_stub_state.sync_end_calls, ==, stage == 1 ? 0 : 1);
    g_assert_cmpint(app.still_renderer != NULL, ==, stage == 3);
    g_assert_true(app.needs_redraw);
    g_assert_true(app.needs_screen_clear);
    g_assert_false(app.suppress_full_clear);
    g_assert_true(recovered);
    if (stage < 3) {
        g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 0);
        g_assert_cmpuint(sink.bytes->len, ==, 0);
    } else {
        g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 1);
        g_assert_cmpstr(sink.bytes->str, ==, "\033\\");
    }
    g_string_free(sink.bytes, TRUE);
    destroy_render_test_app(&app);
}

static void test_failed_help_clear_keeps_previous_state(void) {
    PixelTermApp app = {.render_profile = {.protocol = RENDER_PROTOCOL_KITTY},
                        .suppress_full_clear = TRUE};
    StillOutput sink = {.fail = TRUE, .bytes = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = still_output_write});
    ErrorCode result = runtime_display_help(&app);
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    terminal_output_set_sink(NULL);
    g_assert_cmpint(result, ==, ERROR_OUTPUT_IO);
    g_assert_false(app.help_visible);
    g_assert_true(app.needs_redraw);
    g_assert_true(app.needs_screen_clear);
    g_assert_false(app.suppress_full_clear);
    g_assert_true(recovered);
    g_string_free(sink.bytes, TRUE);
}

static void test_single_frame_retains_sync_end(gconstpointer data) {
    gboolean clear_failure = GPOINTER_TO_INT(data);
    PixelTermApp app = {0};
    app_single_render_reset_stubs();
    g_assert_true(init_render_test_app(&app));
    app.current_index = 2;
    app.render_profile.protocol = clear_failure ? RENDER_PROTOCOL_KITTY : RENDER_PROTOCOL_AUTO;
    AppSingleRenderTestHooks hooks = k_app_single_render_test_hooks;
    hooks.ui_begin_sync_update = NULL;
    hooks.ui_end_sync_update = NULL;
    hooks.ui_clear_kitty_images = NULL;
    app_single_render_set_test_hooks(&hooks);
    StillOutput sink = {.fail = TRUE, .bytes = g_string_new(NULL),
                        .allowed_writes = clear_failure ? 1 : 0};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = still_output_write});
    ErrorCode result = app_render_current_image(&app);
    gint writes_at_return = sink.writes;
    gchar *delivered_at_return = g_strdup(sink.bytes->str);
    g_string_truncate(sink.bytes, 0);
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    terminal_output_set_sink(NULL);
    g_assert_cmpint(result, ==, ERROR_OUTPUT_IO);
    g_assert_true(app.needs_screen_clear);
    g_assert_cmpint(writes_at_return, ==, clear_failure ? 3 : 2);
    g_assert_cmpstr(delivered_at_return, ==, clear_failure ? "\033[?2026h" : "");
    g_assert_true(recovered);
    g_assert_cmpstr(sink.bytes->str, ==, "\033\\\033\\\033[?2026l");
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 0);
    app_single_render_set_test_hooks(&k_app_single_render_test_hooks);
    g_free(delivered_at_return);
    g_string_free(sink.bytes, TRUE);
    destroy_render_test_app(&app);
}

static const gchar help_redraw_payload[] = "HELP-REDRAW";

typedef struct {
    GString *attempted;
    GString *accepted;
    gint redraw_failures;
} HelpRedrawOutput;

static ssize_t help_redraw_output_write(void *data, const char *bytes, size_t length) {
    HelpRedrawOutput *sink = data;
    g_string_append_len(sink->attempted, bytes, length);
    if (length == sizeof(help_redraw_payload) - 1 &&
        memcmp(bytes, help_redraw_payload, length) == 0) {
        sink->redraw_failures++;
        errno = EIO;
        return -1;
    }
    g_string_append_len(sink->accepted, bytes, length);
    return (ssize_t)length;
}

static void test_failed_help_redraw_restores_visibility(gconstpointer data) {
    gboolean was_visible = GPOINTER_TO_INT(data);
    PixelTermApp app = {.mode = APP_MODE_SINGLE,
                        .help_visible = was_visible,
                        .info_visible = TRUE,
                        .render_profile = {.protocol = RENDER_PROTOCOL_KITTY},
                        .suppress_full_clear = TRUE};
    input_dispatch_test_reset_stubs();
    g_input_dispatch_stub_state.render_by_mode_payload = help_redraw_payload;
    HelpRedrawOutput sink = {.attempted = g_string_new(NULL), .accepted = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = help_redraw_output_write});
    ErrorCode result = runtime_display_help(&app);
    gboolean recovered = terminal_output_flush();
    terminal_output_set_sink(NULL);
    g_assert_cmpint(result, ==, ERROR_OUTPUT_IO);
    g_assert_cmpint(app.help_visible, ==, was_visible);
    g_assert_true(app.info_visible);
    g_assert_true(app.needs_redraw);
    g_assert_true(app.needs_screen_clear);
    g_assert_false(app.suppress_full_clear);
    g_assert_cmpint(g_input_dispatch_stub_state.render_by_mode_calls, ==, 1);
    g_assert_cmpint(g_input_dispatch_stub_state.render_by_mode_result, ==, ERROR_NONE);
    g_assert_true(recovered);
    g_assert_cmpint(sink.redraw_failures, ==, 1);
    g_assert_nonnull(strstr(sink.attempted->str, help_redraw_payload));
    g_assert_null(strstr(sink.accepted->str, help_redraw_payload));
    g_assert_cmpstr(sink.accepted->str, ==, was_visible ? "\033\\" : "\033_Ga=d,q=2\033\\\033\\");
    g_string_free(sink.attempted, TRUE);
    g_string_free(sink.accepted, TRUE);
    input_dispatch_test_reset_stubs();
}

static void test_help_overlay_output_failure_rolls_back(gconstpointer data) {
    PixelTermApp app = {.mode = GPOINTER_TO_INT(data), .term_width = 80, .term_height = 24};
    input_dispatch_test_reset_stubs();
    StillOutput sink = {.fail = TRUE, .bytes = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = still_output_write});
    ErrorCode result = runtime_display_help(&app);
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    terminal_output_set_sink(NULL);
    g_assert_cmpint(result, ==, ERROR_OUTPUT_IO);
    g_assert_false(app.help_visible);
    g_assert_true(app.needs_redraw);
    g_assert_true(app.needs_screen_clear);
    g_assert_false(app.suppress_full_clear);
    g_assert_true(recovered);
    g_assert_cmpstr(sink.bytes->str, ==, "\033\\");
    g_string_free(sink.bytes, TRUE);
}

static void test_gif_cleanup_failure_aborts_redraw(gconstpointer data) {
    PixelTermApp app = {0};
    app_single_render_reset_stubs();
    g_assert_true(init_render_test_app(&app));
    app.current_index = 1;
    app.gif_player->filepath = g_strdup("anim.gif");
    app.gif_player->is_animated = TRUE;
    app.gif_player->is_playing = GPOINTER_TO_INT(data);
    app.gif_player->kitty_animation_prepared = TRUE;
    app.gif_player->kitty_animation_id = 42;
    StillOutput sink = {.fail = TRUE, .bytes = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = still_output_write});
    ErrorCode result = app_render_current_image(&app);
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    terminal_output_set_sink(NULL);
    g_assert_cmpint(result, ==, ERROR_OUTPUT_IO);
    g_assert_cmpint(g_app_single_render_stub_state.gif_play_calls, ==, 0);
    g_assert_true(recovered);
    g_assert_cmpstr(sink.bytes->str, ==, "\033\\");
    g_string_free(sink.bytes, TRUE);
    destroy_render_test_app(&app);
}

static void test_async_render_discards_stale_request(void) {
    PixelTermApp app = {0};
    app_single_render_reset_stubs();
    g_assert_true(init_render_test_app(&app));
    app.current_index = 2;
    app.preload_enabled = TRUE;
    app.preloader = preloader_create();
    app.async.image_pending = TRUE;
    app.async.image_index = app.current_index;
    app.async.image_path = g_strdup("removed.png");
    app.async.render_force_sync = TRUE;

    runtime_process_async_render(&app);

    g_assert_false(app.async.image_pending);
    g_assert_null(app.async.image_path);
    g_assert_false(app.async.render_force_sync);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 0);
    destroy_render_test_app(&app);
}

static void test_async_render_falls_back_when_preload_finishes_without_cache(void) {
    PixelTermApp app = {0};
    app_single_render_reset_stubs();
    g_assert_true(init_render_test_app(&app));
    app.current_index = 2;
    app.preload_enabled = TRUE;
    app.preloader = preloader_create();
    gint width, height;
    app_get_image_target_dimensions(&app, &width, &height);
    PreloadTask active = {.filepath = "still.png", .target_width = width, .target_height = height};
    app.preloader->active_tasks[1] = &active;
    app.async.image_pending = TRUE;
    app.async.image_index = app.current_index;
    app.async.image_path = g_strdup(active.filepath);

    runtime_process_async_render(&app);
    g_assert_true(app.async.image_pending);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 0);

    app.preloader->active_tasks[1] = NULL;
    runtime_process_async_render(&app);
    g_assert_false(app.async.image_pending);
    g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 1);
    destroy_render_test_app(&app);
}

static void test_failed_async_frame_retries_after_recovery(gconstpointer data) {
    gboolean evict = GPOINTER_TO_INT(data);
    PixelTermApp app = {0};
    app_single_render_reset_stubs();
    g_assert_true(init_render_test_app(&app));
    app.current_index = 2;
    app.preload_enabled = TRUE;
    app.preloader = preloader_create();
    g_assert_nonnull(app.preloader);
    gint width, height;
    app_get_image_target_dimensions(&app, &width, &height);
    GString *cached = g_string_new("CACHED-ASYNC");
    preloader_cache_add(app.preloader, "still.png", cached, 12, 1, FALSE, width, height,
                        (PreloadFileSignature){0});
    g_string_free(cached, TRUE);
    app.async.image_pending = TRUE;
    app.async.image_index = 2;
    app.async.image_path = g_strdup("still.png");
    StillOutput sink = {.fail = TRUE, .bytes = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = still_output_write});
    runtime_process_async_render(&app);
    gboolean pending_after_failure = app.async.image_pending;
    gboolean redraw_after_failure = app.needs_redraw;
    gboolean clear_after_failure = app.needs_screen_clear;
    gboolean suppress_after_failure = app.suppress_full_clear;
    gchar *pending_path = g_strdup(app.async.image_path);
    if (evict) preloader_cache_remove(app.preloader, "still.png");
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    runtime_process_async_render(&app);
    terminal_output_set_sink(NULL);
    g_assert_true(pending_after_failure);
    g_assert_cmpint(g_app_single_render_stub_state.sync_end_calls, ==, 2);
    g_assert_cmpint(app.still_renderer != NULL, ==, evict);
    g_assert_true(redraw_after_failure);
    g_assert_true(clear_after_failure);
    g_assert_false(suppress_after_failure);
    g_assert_cmpint(g_app_single_render_stub_state.clear_screen_calls, ==, 1);
    g_assert_cmpint(g_app_single_render_stub_state.clear_area_calls, ==, 1);
    g_assert_false(app.needs_screen_clear);
    g_assert_cmpstr(pending_path, ==, "still.png");
    g_assert_true(recovered);
    g_assert_false(app.async.image_pending);
    g_assert_null(app.async.image_path);
    if (evict) g_assert_cmpint(g_app_single_render_stub_state.renderer_render_file_calls, ==, 1);
    else g_assert_nonnull(strstr(sink.bytes->str, "CACHED-ASYNC"));
    g_free(pending_path);
    g_string_free(sink.bytes, TRUE);
    destroy_render_test_app(&app);
}

static void test_info_render_failure_restores_visibility(gconstpointer data) {
    gboolean was_visible = (GPOINTER_TO_INT(data) & 1) != 0;
    gboolean help_was_visible = (GPOINTER_TO_INT(data) & 2) != 0;
    PixelTermApp app = {0};
    app_single_render_reset_stubs();
    g_assert_true(init_render_test_app(&app));
    app.current_index = 2;
    app.info_visible = was_visible;
    app.help_visible = help_was_visible;
    if (help_was_visible) {
        app.term_width = 20;
        app.term_height = 6;
    }
    g_app_single_render_stub_state.output_failure_stage = 1;
    g_assert_cmpint(runtime_display_image_info(&app), ==, ERROR_OUTPUT_IO);
    g_assert_cmpint(app.info_visible, ==, was_visible);
    g_assert_cmpint(app.help_visible, ==, help_was_visible);
    g_assert_true(app.needs_redraw);
    g_assert_true(app.needs_screen_clear);
    g_assert_false(app.suppress_full_clear);
    destroy_render_test_app(&app);
}

typedef struct { gint writes; } HelpSubmissionSink;
static ssize_t help_submission_write(void *data, const char *bytes, size_t length) {
    HelpSubmissionSink *sink = data;
    (void)bytes;
    if (++sink->writes == 2) { errno = EIO; return -1; }
    return (ssize_t)length;
}

static void test_single_help_has_one_submission(void) {
    PixelTermApp app = {.mode = APP_MODE_SINGLE, .term_width = 80, .term_height = 24};
    input_dispatch_test_reset_stubs();
    g_input_dispatch_stub_state.render_by_mode_outputs_help = TRUE;
    HelpSubmissionSink sink = {0};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = help_submission_write});
    ErrorCode result = runtime_display_help(&app);
    /* Recover only if the regression submitted a second overlay. */
    if (result != ERROR_NONE) g_assert_true(terminal_output_flush());
    terminal_output_set_sink(NULL);
    g_assert_cmpint(result, ==, ERROR_NONE);
    g_assert_true(app.help_visible);
    g_assert_cmpint(sink.writes, ==, 1);
    g_assert_cmpint(g_input_dispatch_stub_state.render_by_mode_calls, ==, 1);
    input_dispatch_test_reset_stubs();
}

static void test_resize_preserves_paused_media(gconstpointer data) {
    PixelTermApp app = {0};
    g_assert_true(init_render_test_app(&app));
    app_single_render_reset_stubs();
    app.current_index = GPOINTER_TO_INT(data);
    g_free(capture_output(render_current_image_capture, &app));
    if (app.current_index == 0) video_player_pause(app.video_player);
    else g_assert_cmpint(gif_player_pause(app.gif_player), ==, ERROR_NONE);
    app.preserve_media_pause_on_redraw = TRUE;
    app.term_width = 80;
    app.term_height = 24;
    g_free(capture_output(render_current_image_capture, &app));
    g_assert_cmpint(g_app_single_render_stub_state.video_play_calls, ==, app.current_index == 0 ? 1 : 0);
    g_assert_cmpint(g_app_single_render_stub_state.gif_play_calls, ==, app.current_index == 1 ? 1 : 0);
    g_assert_false(app.video_player->is_playing);
    g_assert_false(app.gif_player->is_playing);
    destroy_render_test_app(&app);
}

static void test_resize_resumes_playing_media(gconstpointer data) {
    PixelTermApp app = {0};
    g_assert_true(init_render_test_app(&app));
    app_single_render_reset_stubs();
    app.current_index = GPOINTER_TO_INT(data);
    g_free(capture_output(render_current_image_capture, &app));
    g_assert_cmpint(app.video_player->is_playing, ==, app.current_index == 0);
    g_assert_cmpint(app.gif_player->is_playing, ==, app.current_index == 1);

    /* Resize pauses active media before redrawing with its original play intent. */
    if (app.current_index == 0) video_player_pause(app.video_player);
    else g_assert_cmpint(gif_player_pause(app.gif_player), ==, ERROR_NONE);
    g_assert_false(app.video_player->is_playing);
    g_assert_false(app.gif_player->is_playing);
    app.preserve_media_pause_on_redraw = FALSE;
    app.term_width = 80;
    app.term_height = 24;
    g_free(capture_output(render_current_image_capture, &app));
    g_assert_cmpint(g_app_single_render_stub_state.video_play_calls, ==, app.current_index == 0 ? 2 : 0);
    g_assert_cmpint(g_app_single_render_stub_state.gif_play_calls, ==, app.current_index == 1 ? 2 : 0);
    g_assert_cmpint(app.video_player->is_playing, ==, app.current_index == 0);
    g_assert_cmpint(app.gif_player->is_playing, ==, app.current_index == 1);
    destroy_render_test_app(&app);
}

static void test_video_scale_and_timeline_transition(void) {
    PixelTermApp app = {0};
    g_assert_true(init_render_test_app(&app));
    app_single_render_reset_stubs();
    app.video_scale = 1.5;
    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    gint timeline_row = app.term_height - ui_single_view_bottom_reserved_lines(&app) - 1;
    g_assert_cmpint(app.video_player->render_area_top_row + app.video_player->render_area_height, <=, timeline_row);

    app_single_render_reset_stubs();
    app.current_index = 2;
    app.suppress_full_clear = TRUE;
    app.video_progress_drawn = TRUE;
    g_assert_cmpint(app_render_current_image(&app), ==, ERROR_NONE);
    g_assert_cmpint(g_app_single_render_stub_state.clear_screen_calls, ==, 1);
    g_assert_false(app.video_progress_drawn);
    destroy_render_test_app(&app);
}

static void test_zoom_source_oversized(gconstpointer format) {
    PixelTermApp app = {0};
    gchar *path = NULL;
    gint fd = g_file_open_tmp("pixelterm-zoom-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    gboolean landscape = g_str_equal(format, "jpeg");
    GdkPixbuf *src = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, landscape ? 6000 : 4000,
                                    landscape ? 4000 : 6000);
    gdk_pixbuf_fill(src, 0x804020ff);
    g_assert_true(gdk_pixbuf_save(src, path, format, NULL, NULL));
    g_object_unref(src);

    GdkPixbuf *cached = app_get_zoom_source(&app, path);
    g_assert_nonnull(cached);
    gint width = gdk_pixbuf_get_width(cached);
    gint height = gdk_pixbuf_get_height(cached);
    g_assert_cmpint(landscape ? width : height, ==, 4096);
    g_assert_cmpint(ABS(3 * MIN(width, height) - 2 * 4096), <=, 2);
    g_assert_true(cached == app_get_zoom_source(&app, path));
    app_reset_image_view(&app);
    g_remove(path);
    g_free(path);
}

static void test_zoom_source_refresh_and_viewport(void) {
    PixelTermApp app = {0};
    gchar *path = NULL;
    gint fd = g_file_open_tmp("pixelterm-zoom-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    GdkPixbuf *src = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 7, 5);
    for (int i = 0; i < 7 * 5 * 4; i++) gdk_pixbuf_get_pixels(src)[i] = (i * 23) % 256;
    g_assert_true(gdk_pixbuf_save(src, path, "png", NULL, NULL));
    GdkPixbuf *first = g_object_ref(app_get_zoom_source(&app, path));
    g_assert_true(first == app_get_zoom_source(&app, path));

    // The suite stubs stream decoding with a 1x1 pixel; scale the real patterned fixture.
    GdkPixbuf *full = gdk_pixbuf_scale_simple(src, 19, 13, GDK_INTERP_BILINEAR);
    GdkPixbuf *view = pixbuf_utils_scale_view(src, 19, 13, 11, 7, 8, 6);
    g_assert_nonnull(view);
    for (int row = 0; row < 6; row++) {
        g_assert_cmpmem(gdk_pixbuf_get_pixels(view) + row * gdk_pixbuf_get_rowstride(view), 8 * 4,
                        gdk_pixbuf_get_pixels(full) + (row + 7) * gdk_pixbuf_get_rowstride(full) + 11 * 4, 8 * 4);
    }
    g_object_unref(view);
    g_object_unref(full);
    gdk_pixbuf_fill(src, 0xff1122ff);
    g_assert_true(gdk_pixbuf_save(src, path, "png", NULL, NULL));
    GdkPixbuf *changed = app_get_zoom_source(&app, path);
    g_assert_nonnull(changed);
    g_assert_true(first != changed);
    g_assert_true(changed == app_get_zoom_source(&app, path));
    app_reset_image_view(&app);
    g_assert_null(app.image_source_cache);
    g_object_unref(first);
    g_object_unref(src);
    g_remove(path);
    g_free(path);
}

void register_app_single_render_integration_tests(void) {
    g_test_add_data_func("/single/zoom_oversized/jpeg", "jpeg", test_zoom_source_oversized);
    g_test_add_data_func("/single/zoom_oversized/png", "png", test_zoom_source_oversized);
    g_test_add_func("/single/renderer_reuse", test_still_renderer_reuse);
    g_test_add_func("/single/zoom_source_refresh_and_viewport", test_zoom_source_refresh_and_viewport);
    g_test_add_func("/app_single_render/video/scale_and_timeline_transition", test_video_scale_and_timeline_transition);
    g_test_add_data_func("/app_single_render/resize/playing_video", GINT_TO_POINTER(0), test_resize_resumes_playing_media);
    g_test_add_data_func("/app_single_render/resize/playing_gif", GINT_TO_POINTER(1), test_resize_resumes_playing_media);
    g_test_add_data_func("/app_single_render/resize/paused_video", GINT_TO_POINTER(0), test_resize_preserves_paused_media);
    g_test_add_data_func("/app_single_render/resize/paused_gif", GINT_TO_POINTER(1), test_resize_preserves_paused_media);
    g_test_add_data_func("/app_single_render/output/real_begin_retains_sync_end", NULL, test_single_frame_retains_sync_end);
    g_test_add_data_func("/app_single_render/output/real_clear_retains_sync_end", GINT_TO_POINTER(TRUE), test_single_frame_retains_sync_end);
    g_test_add_func("/app_single_render/runtime/single_help_one_submission", test_single_help_has_one_submission);
    g_test_add_data_func("/app_single_render/runtime/info_open_failure", GINT_TO_POINTER(FALSE), test_info_render_failure_restores_visibility);
    g_test_add_data_func("/app_single_render/runtime/info_close_failure", GINT_TO_POINTER(TRUE), test_info_render_failure_restores_visibility);
    g_test_add_data_func("/app_single_render/runtime/info_open_small_terminal_failure", GINT_TO_POINTER(2), test_info_render_failure_restores_visibility);
    g_test_add_data_func("/app_single_render/runtime/info_close_small_terminal_failure", GINT_TO_POINTER(3), test_info_render_failure_restores_visibility);
    g_test_add_data_func("/app_single_render/runtime/preview_help_overlay_output_failure", GINT_TO_POINTER(APP_MODE_PREVIEW), test_help_overlay_output_failure_rolls_back);
    g_test_add_data_func("/app_single_render/runtime/book_help_overlay_output_failure", GINT_TO_POINTER(APP_MODE_BOOK), test_help_overlay_output_failure_rolls_back);
    g_test_add_data_func("/app_single_render/runtime/file_manager_help_overlay_output_failure", GINT_TO_POINTER(APP_MODE_FILE_MANAGER), test_help_overlay_output_failure_rolls_back);
    g_test_add_data_func("/app_single_render/output/gif_layout_cleanup_failure", NULL, test_gif_cleanup_failure_aborts_redraw);
    g_test_add_data_func("/app_single_render/output/gif_redraw_cleanup_failure", GINT_TO_POINTER(TRUE), test_gif_cleanup_failure_aborts_redraw);
    g_test_add_data_func("/app_single_render/runtime/help_open_redraw_failure", GINT_TO_POINTER(FALSE), test_failed_help_redraw_restores_visibility);
    g_test_add_data_func("/app_single_render/runtime/help_close_redraw_failure", GINT_TO_POINTER(TRUE), test_failed_help_redraw_restores_visibility);
    g_test_add_func("/app_single_render/runtime/help_clear_failure", test_failed_help_clear_keeps_previous_state);
    g_test_add_data_func("/app_single_render/runtime/async_failure_retries", NULL, test_failed_async_frame_retries_after_recovery);
    g_test_add_func("/app_single_render/runtime/async_falls_back_on_completed_cache_miss",
                    test_async_render_falls_back_when_preload_finishes_without_cache);
    g_test_add_func("/app_single_render/runtime/async_discards_stale_request",
                    test_async_render_discards_stale_request);
    g_test_add_data_func("/app_single_render/runtime/async_retry_after_cache_eviction", GINT_TO_POINTER(TRUE), test_failed_async_frame_retries_after_recovery);
    g_test_add_data_func("/app_single_render/output/begin_failure", GINT_TO_POINTER(1), test_still_output_failure);
    g_test_add_data_func("/app_single_render/output/clear_failure", GINT_TO_POINTER(2), test_still_output_failure);
    g_test_add_data_func("/app_single_render/output/still_frame_failure", GINT_TO_POINTER(3), test_still_output_failure);
    g_test_add_func("/app_single_render/file_size_display/clamps_missing_values",
                    test_file_size_display_clamps_missing_values);
    g_test_add_func("/app_single_render/single_view/switches_media_players",
                    test_single_view_render_switches_media_players);
    g_test_add_func("/app_single_render/single_view/video_load_failure_does_not_fallback_to_image_render",
                    test_single_view_video_load_failure_does_not_fallback_to_image_render);
    g_test_add_func("/app_single_render/single_view/video_play_failure_is_propagated",
                    test_single_view_video_play_failure_is_propagated);
    g_test_add_func("/app_single_render/single_view/gif_play_failure_falls_back_to_image_render",
                    test_single_view_gif_play_failure_falls_back_to_image_render);
    g_test_add_func("/app_single_render/single_view/visible_shell_preserves_current_layout_contract",
                    test_single_view_visible_shell_preserves_current_layout_contract);
    g_test_add_func("/app_single_render/info_overlay/preserves_visibility_on_redraw",
                    test_single_view_render_preserves_info_visibility);
    g_test_add_func("/app_single_render/info_overlay/renders_even_when_ui_text_is_hidden",
                    test_info_overlay_renders_even_when_ui_text_is_hidden);
    g_test_add_func("/app_single_render/info_overlay/forces_text_rendering_over_graphics_modes",
                    test_info_overlay_forces_text_rendering_over_graphics_modes);
    g_test_add_func("/app_single_render/help_overlay/forces_text_rendering_over_graphics_modes",
                    test_help_overlay_forces_text_rendering_over_graphics_modes);
    g_test_add_func("/app_single_render/help_overlay/rerenders_during_single_view_redraw",
                    test_help_overlay_rerenders_during_single_view_redraw);
    g_test_add_func("/app_single_render/help_overlay/clears_when_terminal_too_small_to_render",
                    test_help_overlay_clears_when_terminal_too_small_to_render);
    g_test_add_func("/app_single_render/help_overlay/uses_full_clear_even_when_suppressed",
                    test_help_overlay_uses_full_clear_even_when_suppressed);
    g_test_add_func("/app_single_render/help_overlay/pauses_video_and_skips_playback",
                    test_help_overlay_pauses_video_and_skips_playback);
    g_test_add_func("/app_single_render/info_overlay/pauses_video_and_renders_panel",
                    test_info_overlay_pauses_video_and_renders_panel);
    g_test_add_func("/app_single_render/info_overlay/does_not_render_when_terminal_too_short",
                    test_info_overlay_does_not_render_when_terminal_too_short);
    g_test_add_func("/app_single_render/info_overlay/uses_full_terminal_height_for_fit",
                    test_info_overlay_uses_full_terminal_height_for_fit);
    g_test_add_func("/app_single_render/info_overlay/pauses_animated_gif_updates",
                    test_info_overlay_pauses_animated_gif_updates);
    g_test_add_data_func("/app_single_render/output/zoom_decode_failure", GINT_TO_POINTER(TRUE),
                         test_decode_failure_ends_frame);
    g_test_add_data_func("/app_single_render/output/file_decode_failure", NULL,
                         test_decode_failure_ends_frame);
    g_test_add_func("/app_single_render/output/cache_zoom_help",
                    test_still_frame_output_across_cache_zoom_and_help);
    g_test_add_func("/app_single_render/info_overlay/bypasses_preloader_cache",
                    test_info_overlay_bypasses_preloader_cache);
}

const gchar *app_get_current_filepath(const PixelTermApp *app) {
    if (!app || !app->image_files || (guint)app->current_index >= app->image_files->len) {
        return NULL;
    }
    return g_ptr_array_index(app->image_files, app->current_index);
}

gint app_get_current_index(const PixelTermApp *app) {
    return app ? app->current_index : -1;
}

gint app_get_total_images(const PixelTermApp *app) {
    return app ? app->total_images : 0;
}

void app_get_image_target_dimensions(const PixelTermApp *app, gint *max_width, gint *max_height) {
    if (!max_width || !max_height) {
        return;
    }

    gint width = (app && app->term_width > 0) ? app->term_width : 80;
    gint height = (app && app->term_height > 0) ? app->term_height : 24;
    height -= 6;
    if (height < 1) {
        height = 1;
    }
    if (width < 1) {
        width = 1;
    }

    *max_width = width;
    *max_height = height;
}

void app_preloader_update_terminal(PixelTermApp *app) {
    (void)app;
}

ErrorCode app_render_book_page(PixelTermApp *app) {
    (void)app;
    g_input_dispatch_stub_state.book_page_render_calls++;
    return g_input_dispatch_stub_state.book_page_render_result;
}

static MediaKind test_media_classify(const char *path) {
    if (g_strcmp0(path, "clip.mp4") == 0) {
        return MEDIA_KIND_VIDEO;
    }
    if (g_strcmp0(path, "anim.gif") == 0) {
        return MEDIA_KIND_ANIMATED_IMAGE;
    }
    if (g_strcmp0(path, "still.png") == 0 ||
        g_strcmp0(path, "tests/fixtures/terminal-startup.png") == 0) {
        return MEDIA_KIND_IMAGE;
    }
    return MEDIA_KIND_UNKNOWN;
}

static void test_get_terminal_cell_geometry(gint *cell_width, gint *cell_height) {
    if (cell_width) {
        *cell_width = 10;
    }
    if (cell_height) {
        *cell_height = 20;
    }
}

static ErrorCode test_gif_player_load(GifPlayer *player, const gchar *filepath) {
    if (!player || !filepath) {
        return ERROR_INVALID_IMAGE;
    }

    g_free(player->filepath);
    player->filepath = g_strdup(filepath);
    player->is_animated = TRUE;
    g_app_single_render_stub_state.gif_load_calls++;
    return ERROR_NONE;
}

static gboolean test_gif_player_is_animated(const GifPlayer *player) {
    return player && player->is_animated;
}

static ErrorCode test_gif_player_play(GifPlayer *player) {
    if (!player || !player->filepath || !player->is_animated) {
        return ERROR_INVALID_IMAGE;
    }

    g_app_single_render_stub_state.gif_play_calls++;
    if (g_app_single_render_stub_state.gif_play_result != ERROR_NONE) {
        return g_app_single_render_stub_state.gif_play_result;
    }
    player->is_playing = TRUE;
    return ERROR_NONE;
}

static ErrorCode test_video_player_load(VideoPlayer *player, const gchar *filepath) {
    if (!player || !filepath) {
        return ERROR_INVALID_IMAGE;
    }

    g_free(player->filepath);
    player->filepath = g_strdup(filepath);
    player->has_video = TRUE;
    g_app_single_render_stub_state.video_load_calls++;
    return g_app_single_render_stub_state.video_load_result;
}

static ErrorCode test_video_player_play(VideoPlayer *player) {
    if (!player || !player->filepath) {
        return ERROR_INVALID_IMAGE;
    }

    g_app_single_render_stub_state.video_play_calls++;
    player->is_playing = g_app_single_render_stub_state.video_play_result == ERROR_NONE;
    return g_app_single_render_stub_state.video_play_result;
}

static void test_renderer_destroy(ImageRenderer *renderer) {
    g_app_single_render_stub_state.renderer_destroy_calls++;
    renderer_destroy(renderer);
}

static ErrorCode test_renderer_initialize(ImageRenderer *renderer, const RendererConfig *config) {
    g_app_single_render_stub_state.renderer_init_calls++;
    if (!renderer || !config) {
        return ERROR_MEMORY_ALLOC;
    }

    renderer->config = *config;
    g_app_single_render_stub_state.last_force_text =
        (config->profile.protocol == RENDER_PROTOCOL_TEXT);
    g_app_single_render_stub_state.last_force_kitty =
        (config->profile.protocol == RENDER_PROTOCOL_KITTY);
    g_app_single_render_stub_state.last_force_iterm2 =
        (config->profile.protocol == RENDER_PROTOCOL_ITERM2);
    g_app_single_render_stub_state.last_force_sixel =
        (config->profile.protocol == RENDER_PROTOCOL_SIXEL);
    return ERROR_NONE;
}

static GString *test_renderer_render_image_file(ImageRenderer *renderer, const char *filepath) {
    (void)renderer;
    (void)filepath;
    g_app_single_render_stub_state.renderer_render_file_calls++;
    if (g_app_single_render_stub_state.fail_decode)
        return NULL;
    return g_string_new("");
}

static GString *test_renderer_render_image_data(ImageRenderer *renderer, const guint8 *pixel_data,
                                                gint width, gint height, gint rowstride,
                                                gint n_channels) {
    (void)renderer;
    (void)pixel_data;
    (void)width;
    (void)height;
    (void)rowstride;
    (void)n_channels;
    g_app_single_render_stub_state.renderer_render_data_calls++;
    if (g_app_single_render_stub_state.fail_decode)
        return NULL;
    return g_string_new("");
}

static void test_renderer_get_rendered_dimensions(ImageRenderer *renderer, gint *width, gint *height) {
    if (width) {
        *width = renderer ? renderer->config.max_width : 0;
    }
    if (height) {
        *height = 1;
    }
}

static gboolean test_ui_begin_sync_update(void) {
    return g_app_single_render_stub_state.output_failure_stage != 1;
}

static void test_ui_end_sync_update(void) {
    g_app_single_render_stub_state.sync_end_calls++;
}

static void test_ui_clear_screen_for_refresh(const PixelTermApp *app) {
    (void)app;
    g_app_single_render_stub_state.clear_screen_calls++;
}

static gboolean test_ui_clear_kitty_images(const PixelTermApp *app) {
    (void)app;
    return g_app_single_render_stub_state.output_failure_stage != 2;
}

static void test_ui_clear_single_view_lines(const PixelTermApp *app) {
    (void)app;
}

static void test_ui_clear_area(const PixelTermApp *app, gint top_row, gint height) {
    (void)app;
    (void)top_row;
    (void)height;
    g_app_single_render_stub_state.clear_area_calls++;
}
