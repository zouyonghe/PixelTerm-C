#include <errno.h>
#include <string.h>

#include "render_profile_fixture.h"
#include "terminal_output.h"
#include "video_player.h"

static ssize_t failed_area_write(void *data, const char *bytes, size_t length) {
    if (data) g_string_append_len(data, bytes, length);
    errno = EIO;
    return -1;
}

static void test_failed_area_clear_invalidates_cache(gconstpointer delivered) {
    VideoPlayer *player = fixture_video_player_new(RENDER_PROTOCOL_TEXT, 1, KITTY_TRANSFER_DIRECT);
    g_assert_nonnull(player);
    player->last_frame_top_row = 4;
    player->last_frame_height = 1;
    player->last_frame_lines = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(player->last_frame_lines, g_strdup("cached row"));
    GString *attempted = g_string_new(NULL);
    terminal_output_set_sink(
        &(TerminalSink){.data = delivered ? attempted : NULL, .write = failed_area_write});
    ErrorCode result = video_player_clear_render_area(player);
    gchar *cached = video_player_dup_cached_line_at_row(player, 4);
    GString *recovery = g_string_new(NULL);
    TerminalSink target = terminal_sink_gstring(recovery);
    terminal_output_set_sink(&target);
    gboolean recovered = terminal_output_flush();
    terminal_output_set_sink(NULL);
    video_player_destroy(player);
    g_assert_null(cached);
    g_assert_cmpint(result, ==, ERROR_OUTPUT_IO);
    g_assert_true(recovered);
    g_assert_cmpmem(recovery->str, recovery->len, "\033\\", 2);
    g_assert_cmpstr(attempted->str, ==, delivered ? "\033[4;1H\033[2K\033\\" : "");
    g_string_free(attempted, TRUE);
    g_string_free(recovery, TRUE);
}

void register_video_output_tests(void) {
    g_test_add_data_func("/video_player/output/failed_clear_invalidates_cache", NULL, test_failed_area_clear_invalidates_cache);
    g_test_add_data_func("/video_player/output/delivered_clear_failure_invalidates_cache", GINT_TO_POINTER(1), test_failed_area_clear_invalidates_cache);
}
