// Counts direct calls from gif_player.c only. See tests/bench_gif.mk.
#include <gio/gio.h>

#include "render_profile_fixture.h"
static unsigned probes, allocations, reads;
#define renderer_update_terminal_size(...) (probes++, renderer_update_terminal_size(__VA_ARGS__))
#define g_malloc(...) (allocations++, g_malloc(__VA_ARGS__))
#define g_malloc0(...) (allocations++, g_malloc0(__VA_ARGS__))
#define g_realloc(...) (allocations++, g_realloc(__VA_ARGS__))
#undef g_strdup
#define g_strdup(...) (allocations++, (g_strdup)(__VA_ARGS__))
#define g_strdup_printf(...) (allocations++, g_strdup_printf(__VA_ARGS__))
#define g_string_new(...) (allocations++, g_string_new(__VA_ARGS__))
#define g_string_new_len(...) (allocations++, g_string_new_len(__VA_ARGS__))
#define g_string_sized_new(...) (allocations++, g_string_sized_new(__VA_ARGS__))
#define g_ptr_array_new(...) (allocations++, g_ptr_array_new(__VA_ARGS__))
#define g_ptr_array_new_with_free_func(...)                                                        \
    (allocations++, g_ptr_array_new_with_free_func(__VA_ARGS__))
#define g_file_read(...) (reads++, g_file_read(__VA_ARGS__))
#define g_file_get_contents(...) (reads++, g_file_get_contents(__VA_ARGS__))
#include "../src/gif_player.c"

int main(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_TEXT, 4);
    gchar *path = NULL;
    int fd = g_file_open_tmp("gif-bench-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    gsize len;
    guchar *gif = g_base64_decode("R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw==", &len);
    g_assert_true(g_file_set_contents(path, (gchar *)gif, len, NULL));
    g_assert_cmpint(gif_player_load(player, path), ==, ERROR_NONE);
    gint64 start = g_get_monotonic_time();
    for (int i = 0; i < 2000; i++)
        g_assert_cmpint(gif_player_load(player, path), ==, ERROR_NONE);
    g_printerr("tiny %.3f us\n", (g_get_monotonic_time() - start) / 2000.);
    GString *data = g_string_new_len((gchar *)gif, len - 1);
    g_free(gif);
    g_string_append(data, "\x21\xfe"); /* GIF comment, 4 MiB of sub-blocks */
    gchar block[256] = {0};
    block[0] = (gchar)255;
    for (int i = 0; i < 16384; i++)
        g_string_append_len(data, block, sizeof block);
    g_string_append_len(data, "\0;", 2);
    g_assert_true(g_file_set_contents(path, data->str, data->len, NULL));
    g_string_free(data, TRUE);
    g_assert_cmpint(gif_player_load(player, path), ==, ERROR_NONE);
    gif_player_set_render_area(player, 2, 2, 1, 2, 2, 2);
    g_assert_cmpint(gif_player_refresh_paused_frame(player), ==, ERROR_NONE);
    probes = 0;
    start = g_get_monotonic_time();
    for (int i = 0; i < 2000; i++)
        g_assert_cmpint(gif_player_refresh_paused_frame(player), ==, ERROR_NONE);
    g_printerr("refresh %.3f us probes=%u\n", (g_get_monotonic_time() - start) / 2000., probes);

    gif_player_set_render_area(player, 120, 40, 1, 40, 120, 40);
    GString *rows = g_string_new(NULL);
    for (int i = 0; i < 40; i++)
        g_string_append_printf(rows, "%0100d\n", i);
    gif_player_present_rendered_frame_for_test(player, rows, 100, 40, FALSE);
    allocations = 0;
    start = g_get_monotonic_time();
    for (int i = 0; i < 50000; i++)
        gif_player_present_rendered_frame_for_test(player, rows, 100, 40, FALSE);
    g_printerr("diff %.3f us allocs=%u\n", (g_get_monotonic_time() - start) / 50000., allocations);
    start = g_get_monotonic_time();
    for (int i = 0; i < 20000; i++) {
        rows->str[2020] ^= 1;
        gif_player_present_rendered_frame_for_test(player, rows, 100, 40, FALSE);
    }
    g_printerr("one-row %.3f us allocs=%u\n", (g_get_monotonic_time() - start) / 20000.,
               allocations);
    unsigned present_allocations = allocations;
    g_string_free(rows, TRUE);

    reads = 0;
    start = g_get_monotonic_time();
    for (int i = 0; i < 30; i++) {
        g_assert_cmpint(gif_player_load(player, path), ==, ERROR_NONE);
        g_assert_cmpint(player->total_frames, ==, 1);
    }
    g_printerr("load %.3f us reads=%u\n", (g_get_monotonic_time() - start) / 30., reads);
    g_assert_cmpint(truncate(path, 64 * 1024 * 1024 + 1), ==, 0);
    g_assert_cmpint(gif_player_load(player, path), ==, ERROR_NONE);
    g_assert_cmpint(player->total_frames, ==, 0);
    gif_player_destroy(player);
    g_unlink(path);
    g_free(path);
    return probes || present_allocations || reads != 31;
}
