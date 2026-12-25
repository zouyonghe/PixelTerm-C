#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "gif_player.h"
#include "input.h"
#include "render_profile_fixture.h"
#include "terminal_output.h"
#include "terminal_probe.h"
#include "ui_render_utils.h"

static const char payload[] = "\033[H\0\xffZ\033\\";

static void test_sink_memory(void) {
    TerminalSink invalid = terminal_sink_gstring(NULL);
    g_assert_false(terminal_sink_write(&invalid, payload, sizeof(payload) - 1));
    g_assert_false(terminal_sink_flush(&invalid));
    GString *buffer = g_string_new("prefix");
    TerminalSink sink = terminal_sink_gstring(buffer);
    g_assert_true(terminal_sink_write(&sink, NULL, 0));
    g_assert_false(terminal_sink_write(&sink, NULL, 1));
    g_assert_false(terminal_sink_write(&sink, payload, G_MAXSIZE));
    g_assert_true(terminal_sink_write(&sink, payload, sizeof(payload) - 1));
    g_assert_true(terminal_sink_flush(&sink));
    g_assert_cmpuint(buffer->len, ==, 6 + sizeof(payload) - 1);
    g_assert_cmpmem(buffer->str, 6, "prefix", 6);
    g_assert_cmpmem(buffer->str + 6, buffer->len - 6, payload, sizeof(payload) - 1);
    g_string_free(buffer, TRUE);
}

typedef struct {
    GString *bytes;
    const gssize *failure;
} ShortWriter;

static gssize short_write(gpointer data, const char *bytes, gsize length) {
    ShortWriter *writer = data;
    if (writer->bytes->len && writer->failure)
        return *writer->failure;
    gsize count = MIN(length, 3);
    g_string_append_len(writer->bytes, bytes, count);
    return (gssize)count;
}

static void test_sink_short_writes(void) {
    ShortWriter writer = {.bytes = g_string_new(NULL)};
    TerminalSink sink = {.data = &writer, .write = short_write};
    g_assert_true(terminal_sink_write(&sink, payload, sizeof(payload) - 1));
    g_assert_cmpmem(writer.bytes->str, writer.bytes->len, payload, sizeof(payload) - 1);
    const gssize invalid_counts[] = {0, -1, sizeof(payload)};
    for (guint i = 0; i < G_N_ELEMENTS(invalid_counts); i++) {
        writer.failure = &invalid_counts[i];
        g_string_truncate(writer.bytes, 0);
        g_assert_false(terminal_sink_write(&sink, payload, sizeof(payload) - 1));
        g_assert_cmpmem(writer.bytes->str, writer.bytes->len, payload, 3);
    }
    g_string_free(writer.bytes, TRUE);
}

static void test_frame_and_payload_bytes(void) {
    ShortWriter writer = {.bytes = g_string_new(NULL)};
    TerminalSink sink = {.data = &writer, .write = short_write};
    terminal_output_set_sink(&sink);
    ui_render_centered_row(3, 6, "AB", "\033[36m");
    terminal_output_printf("%c%s", 0, "tail");
    g_assert_true(terminal_output_append(payload, sizeof(payload) - 1));
    g_assert_cmpuint(writer.bytes->len, ==, 0);
    g_assert_true(terminal_output_write("END", 3));
    static const char expected[] =
        "\033[3;1H\033[2K  \033[36mAB\033[0m\0tail\033[H\0\xffZ\033\\END";
    g_assert_cmpmem(writer.bytes->str, writer.bytes->len, expected, sizeof(expected) - 1);
    g_string_truncate(writer.bytes, 0);
    char long_text[300];
    memset(long_text, 'x', sizeof(long_text));
    terminal_output_printf("%.*s%c!", (int)sizeof(long_text), long_text, 0);
    g_assert_true(terminal_output_flush());
    terminal_output_set_sink(NULL);
    g_assert_cmpuint(writer.bytes->len, ==, sizeof(long_text) + 2);
    g_assert_cmpmem(writer.bytes->str, sizeof(long_text), long_text, sizeof(long_text));
    g_assert_cmpmem(writer.bytes->str + sizeof(long_text), 2, "\0!", 2);
    g_string_free(writer.bytes, TRUE);
}

static void test_partial_frame_is_never_replayed(void) {
    const gssize failure = -1;
    ShortWriter writer = {.bytes = g_string_new(NULL), .failure = &failure};
    TerminalSink sink = {.data = &writer, .write = short_write};
    terminal_output_set_sink(&sink);
    terminal_output_printf("ABCDEF");
    g_assert_false(terminal_output_flush());
    writer.failure = NULL;
    g_assert_true(terminal_output_write("NEXT", 4));
    terminal_output_set_sink(NULL);
    g_assert_cmpmem(writer.bytes->str, writer.bytes->len, "ABC\033\\NEXT", 9);
    g_string_free(writer.bytes, TRUE);
}

typedef struct {
    GString *bytes;
    gboolean fail;
    gboolean fail_once;
    guint writes;
    GString *attempted;
} OutputSink;

static ssize_t sink_write(void *data, const char *bytes, size_t length) {
    OutputSink *sink = data;
    sink->writes++;
    if (sink->attempted) g_string_append_len(sink->attempted, bytes, length);
    if (sink->fail || sink->fail_once) { sink->fail_once = FALSE; errno = EIO; return -1; }
    g_string_append_len(sink->bytes, bytes, length);
    return (ssize_t)length;
}

static void test_sink_terminal_bytes(void) {
    OutputSink capture = {.bytes = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &capture, .write = sink_write});
    TerminalSink terminal = terminal_sink_stdout();
    GString *buffer = g_string_new(NULL);
    TerminalSink memory = terminal_sink_gstring(buffer);
    for (gsize offset = 0; offset < sizeof(payload) - 1; offset += 3) {
        gsize count = MIN(3, sizeof(payload) - 1 - offset);
        g_assert_true(terminal_sink_write(&terminal, payload + offset, count));
        g_assert_true(terminal_sink_write(&memory, payload + offset, count));
    }
    g_assert_true(terminal_sink_flush(&terminal));
    terminal_output_set_sink(NULL);
    g_assert_cmpmem(buffer->str, buffer->len, payload, sizeof(payload) - 1);
    g_assert_cmpmem(capture.bytes->str, capture.bytes->len, buffer->str, buffer->len);
    g_string_free(buffer, TRUE);
    g_string_free(capture.bytes, TRUE);
}

static void test_sink_terminal_errors(void) {
    OutputSink capture = {.bytes = g_string_new(NULL), .fail = TRUE};
    terminal_output_set_sink(&(TerminalSink){.data = &capture, .write = sink_write});
    TerminalSink terminal = terminal_sink_stdout();
    g_assert_false(terminal_sink_write(&terminal, payload, sizeof(payload) - 1));
    g_assert_false(terminal_sink_flush(&terminal));
    capture.fail = FALSE;
    g_assert_true(terminal_sink_flush(&terminal));
    terminal_output_set_sink(NULL);
    g_assert_cmpmem(capture.bytes->str, capture.bytes->len, "\033\\", 2);
    g_string_free(capture.bytes, TRUE);
}

static void test_pending_policy(gconstpointer data) {
    TerminalOutputPolicy policy = GPOINTER_TO_INT(data);
    OutputSink sink = {.bytes = g_string_new(NULL), .fail = TRUE, .attempted = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = sink_write});
    terminal_output_defer("CONTROL", policy);
    gint64 before_failure = g_get_monotonic_time();
    gboolean failed = terminal_output_ready(before_failure);
    gboolean waiting = terminal_output_ready(before_failure + 99999);
    guint before = sink.writes;
    gchar *initial_attempt = g_strdup(sink.attempted->str);
    g_string_truncate(sink.attempted, 0);
    sink.fail = FALSE;
    gboolean recovered = terminal_output_ready(g_get_monotonic_time() + 100000);
    terminal_output_set_sink(NULL);
    g_assert_false(failed);
    g_assert_false(waiting);
    g_assert_cmpuint(before, ==, 1);
    g_assert_cmpstr(initial_attempt, ==, "\033\\CONTROL");
    g_assert_true(recovered);
    g_assert_cmpstr(sink.bytes->str, ==, policy == TERMINAL_OUTPUT_ONCE ? "\033\x5c" : "\033\x5c" "CONTROL");
    g_assert_cmpstr(sink.attempted->str, ==, sink.bytes->str);
    g_free(initial_attempt);
    g_string_free(sink.attempted, TRUE);
    g_string_free(sink.bytes, TRUE);
}

static void test_checked_write_and_owned_controls(void) {
    OutputSink sink = {.bytes = g_string_new(NULL), .fail = TRUE};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = sink_write});
    gboolean first = terminal_output_write("FRAME", 5);
    for (guint i = 0; i < 32; i++) {
        terminal_output_defer("\033[?2026l", TERMINAL_OUTPUT_RESTORE);
    }
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    gboolean second = terminal_output_write("NEXT", 4);
    terminal_output_set_sink(NULL);
    g_assert_false(first);
    g_assert_true(recovered);
    g_assert_true(second);
    g_assert_cmpstr(sink.bytes->str, ==, "\033\x5c\033\x5c\033[?2026lNEXT");
    g_string_free(sink.bytes, TRUE);
}

static void test_sync_end_preserves_frame_failure(void) {
    OutputSink sink = {.bytes = g_string_new(NULL), .fail_once = TRUE};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = sink_write});
    gboolean written = terminal_output_append("FRAME", 5);
    ui_end_sync_update();
    gboolean submitted = terminal_output_flush();
    gboolean recovered = terminal_output_flush();
    terminal_output_set_sink(NULL);
    g_assert_true(written);
    g_assert_false(submitted);
    g_assert_true(recovered);
    g_assert_null(strstr(sink.bytes->str, "FRAME"));
    g_assert_nonnull(strstr(sink.bytes->str, "\033[?2026l"));
    g_string_free(sink.bytes, TRUE);
}

static void test_buffered_frame_order(gconstpointer data) {
    gint recovery = GPOINTER_TO_INT(data);
    OutputSink sink = {.bytes = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = sink_write});
    if (recovery == 1) terminal_output_defer_recovery();
    if (recovery == 2) {
        terminal_output_defer("RESTORE", TERMINAL_OUTPUT_RESTORE);
        sink.fail_once = TRUE;
        g_assert_false(terminal_output_flush());
    }
    g_assert_true(terminal_output_append("FRAME", 5));
    ui_end_sync_update();
    g_assert_true(terminal_output_flush());
    terminal_output_set_sink(NULL);
    g_assert_cmpstr(sink.bytes->str, ==, recovery == 2 ?
        "\033\\RESTORE\033\\\033[?2026l" : recovery == 1 ?
        "\033\\\033\\\033[?2026l" : "FRAME\033\\\033[?2026l");
    g_string_free(sink.bytes, TRUE);
}

static void test_direct_flush_sets_retry_deadline(void) {
    OutputSink sink = {.bytes = g_string_new(NULL), .fail = TRUE};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = sink_write});
    terminal_output_defer("CONTROL", TERMINAL_OUTPUT_RESTORE);
    gboolean flushed = terminal_output_flush();
    guint attempts = sink.writes;
    gboolean ready = terminal_output_ready(g_get_monotonic_time());
    guint after = sink.writes;
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    terminal_output_set_sink(NULL);
    g_assert_false(flushed);
    g_assert_false(ready);
    g_assert_cmpuint(after, ==, attempts);
    g_assert_true(recovered);
    g_string_free(sink.bytes, TRUE);
}

static void test_frame_failure_blocks_ready(gconstpointer data) {
    gboolean buffered = GPOINTER_TO_INT(data);
    OutputSink sink = {.bytes = g_string_new(NULL), .fail = TRUE};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = sink_write});
    gboolean written = terminal_output_append("LEGACY", 6);
    if (!buffered)
        terminal_output_flush_frame();
    gboolean ready = terminal_output_ready(g_get_monotonic_time());
    guint attempts = sink.writes;
    gboolean waiting = terminal_output_ready(g_get_monotonic_time());
    guint waiting_attempts = sink.writes;
    sink.fail = FALSE;
    gboolean recovered = terminal_output_ready(g_get_monotonic_time() + 100000);
    terminal_output_set_sink(NULL);
    (void)written;
    g_assert_false(ready);
    g_assert_false(waiting);
    g_assert_cmpuint(waiting_attempts, ==, attempts);
    g_assert_true(recovered);
    g_assert_cmpstr(sink.bytes->str, ==, "\033\\");
    g_string_free(sink.bytes, TRUE);
}

static void test_ui_controls_report_failed_submission(gconstpointer data) {
    gboolean clear = GPOINTER_TO_INT(data);
    OutputSink sink = {.bytes = g_string_new(NULL), .fail = TRUE, .attempted = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = sink_write});
    PixelTermApp app = {.render_profile = {.protocol = RENDER_PROTOCOL_KITTY}};
    gboolean submitted = clear ? ui_clear_kitty_images(&app) : ui_begin_sync_update();
    if (submitted)
        terminal_output_printf("UNSAFE");
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    terminal_output_set_sink(NULL);
    g_assert_false(submitted);
    g_assert_true(g_str_has_prefix(sink.attempted->str,
        clear ? "\033_Ga=d,q=2\033\\" : "\033[?2026h"));
    g_assert_true(recovered);
    g_assert_null(strstr(sink.bytes->str, "UNSAFE"));
    if (clear) g_assert_null(strstr(sink.bytes->str, "a=d"));
    else g_assert_nonnull(strstr(sink.bytes->str, "\033[?2026l"));
    g_string_free(sink.bytes, TRUE);
    g_string_free(sink.attempted, TRUE);
}

static void test_pending_controls_start_with_recovery_framing(void) {
    OutputSink sink = {.bytes = g_string_new(NULL)};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = sink_write});
    terminal_output_defer("RESTORE", TERMINAL_OUTPUT_RESTORE);
    terminal_output_defer("\033_Ga=d,d=I,i=42,q=2\033\\", TERMINAL_OUTPUT_ONCE);
    gboolean recovered = terminal_output_recover();
    terminal_output_set_sink(NULL);
    g_assert_true(recovered);
    g_assert_cmpstr(sink.bytes->str, ==,
        "\033\\RESTORE\033\\\033_Ga=d,d=I,i=42,q=2\033\\\033\\");
    g_string_free(sink.bytes, TRUE);
}

static ssize_t exit_output_write(void *data, const char *bytes, size_t length) {
    gboolean *fail_once = data;
    if (*fail_once) {
        *fail_once = FALSE;
        errno = EIO;
        return -1;
    }
    return write(STDOUT_FILENO, bytes, length);
}

static void test_exit_attempts_restoration_after_stream_error(gconstpointer data) {
    if (g_test_subprocess()) {
        gboolean fail_once = TRUE;
        terminal_output_flush_frame();
        terminal_output_set_sink(&(TerminalSink){.data = &fail_once, .write = exit_output_write});
        g_assert_true(terminal_output_append("LOST-FRAME", 10));
        if (!GPOINTER_TO_INT(data))
            g_assert_false(terminal_output_flush_frame());
        terminal_output_defer("RESTORE", TERMINAL_OUTPUT_RESTORE);
        exit(0); /* Exercise the real atexit callback while its sink remains alive. */
    }
    g_test_trap_subprocess(NULL, 3 * G_TIME_SPAN_SECOND, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*\033\\RESTORE\033\\*");
    g_test_trap_assert_stdout_unmatched("*LOST-FRAME*");
}

static int restore_mode(gint action, const struct termios *state, gpointer data) {
    (void)action; (void)state; (void)data;
    return 0;
}

static ssize_t selective_exit_write(void *data, const char *bytes, size_t length) {
    (void)data;
    if (g_strstr_len(bytes, length, "BLOCKED")) {
        errno = EIO;
        return -1;
    }
    return write(STDOUT_FILENO, bytes, length);
}

static void test_exit_attempts_later_restores(void) {
    if (g_test_subprocess()) {
        terminal_output_flush_frame();
        terminal_output_set_sink(&(TerminalSink){.data = NULL, .write = selective_exit_write});
        terminal_output_defer("BLOCKED", TERMINAL_OUTPUT_RESTORE);
        terminal_output_defer("LATER-RESTORE", TERMINAL_OUTPUT_RESTORE);
        exit(0);
    }
    g_test_trap_subprocess(NULL, 3 * G_TIME_SPAN_SECOND, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*\033\\LATER-RESTORE*");
    g_test_trap_assert_stdout_unmatched("*BLOCKED*");
}

static void test_cleanup_controls_outlive_handler(void) {
    OutputSink sink = {.bytes = g_string_new(NULL), .fail = TRUE};
    TerminalProbeTransportHooks transport = {.tcsetattr_fn = restore_mode};
    terminal_probe_set_transport_hooks_for_test(&transport, NULL);
    InputHandler *handler = input_handler_create();
    handler->raw_mode_enabled = handler->has_orig_termios = TRUE;
    handler->alt_screen_enabled = handler->mouse_enabled = TRUE;
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = sink_write});
    terminal_output_defer_recovery();
    ErrorCode mouse = input_disable_mouse(handler);
    ErrorCode mode = input_disable_raw_mode(handler);
    gboolean termios_done = !handler->raw_mode_enabled;
    input_handler_destroy(handler);
    ui_end_sync_update();
    sink.fail = FALSE;
    gboolean flushed = terminal_output_flush();
    terminal_output_set_sink(NULL);
    terminal_probe_reset_transport_hooks_for_test();
    g_assert_cmpint(mouse, ==, ERROR_OUTPUT_IO);
    g_assert_cmpint(mode, ==, ERROR_OUTPUT_IO);
    g_assert_true(termios_done);
    g_assert_true(flushed);
    g_assert_true(g_str_has_prefix(sink.bytes->str, "\033\x5c"));
    g_assert_nonnull(strstr(sink.bytes->str, "\033[?1002;1006l"));
    g_assert_nonnull(strstr(sink.bytes->str, "\033[?1049l"));
    g_assert_nonnull(strstr(sink.bytes->str, "\033[?25h"));
    g_assert_nonnull(strstr(sink.bytes->str, "\033[?2026l"));
    g_string_free(sink.bytes, TRUE);
}

static void test_unsent_gif_delete_outlives_player(void) {
    GifPlayer *player = fixture_gif_player_new(RENDER_PROTOCOL_TEXT, 4);
    g_assert_nonnull(player);
    player->kitty_animation_id = 42;
    player->kitty_animation_prepared = TRUE;
    OutputSink sink = {.bytes = g_string_new(NULL), .fail = TRUE};
    terminal_output_set_sink(&(TerminalSink){.data = &sink, .write = sink_write});
    terminal_output_defer_recovery();
    gboolean ready = terminal_output_ready(g_get_monotonic_time());
    gif_player_destroy(player);
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    terminal_output_set_sink(NULL);
    g_assert_false(ready);
    g_assert_true(recovered);
    g_assert_cmpstr(sink.bytes->str, ==, "\033\x5c\033\x5c\033_Ga=d,d=I,i=42,q=2\033\x5c");
    g_string_free(sink.bytes, TRUE);
}

static guint session_flag_reads;
static int count_session_flags(int fd, int op, int flags) {
    if (op == F_GETFL) session_flag_reads++;
    return fcntl(fd, op, flags);
}

static void test_session_frame_uses_one_flag_scope(void) {
    FILE *saved = stdout, *capture = tmpfile();
    g_assert_nonnull(capture);
    stdout = capture;
    int fd = fileno(capture);
    g_assert_true(terminal_output_begin_session());
    fputs("prefix", stdout);
    g_assert_true(terminal_output_flush());
    int flags = fcntl(fd, F_GETFL);
    g_assert_cmpint(flags & O_NONBLOCK, ==, 0);
    char frame[65537] = {0};
    session_flag_reads = 0;
    terminal_output_set_fcntl_for_test(count_session_flags);
    gboolean success = terminal_output_write(frame, sizeof(frame));
    terminal_output_set_fcntl_for_test(NULL);
    g_assert_cmpint(fcntl(fd, F_GETFL), ==, flags);
    g_assert_true(terminal_output_end_session());
    stdout = saved;
    g_assert_true(success);
    g_assert_cmpint(ftell(capture), ==, 6 + sizeof(frame));
    fclose(capture);
    g_assert_cmpuint(session_flag_reads, ==, 1);
}

void register_terminal_output_tests(void) {
    g_test_add_func("/terminal_output/session/frame_flags", test_session_frame_uses_one_flag_scope);
    g_test_add_func("/terminal_output/sink/memory", test_sink_memory);
    g_test_add_func("/terminal_output/sink/short_writes", test_sink_short_writes);
    g_test_add_func("/terminal_output/sink/frame_and_payload_bytes", test_frame_and_payload_bytes);
    g_test_add_func("/terminal_output/sink/partial_frame_no_replay",
                    test_partial_frame_is_never_replayed);
    g_test_add_func("/terminal_output/sink/terminal_bytes", test_sink_terminal_bytes);
    g_test_add_func("/terminal_output/sink/terminal_errors", test_sink_terminal_errors);
    g_test_add_func("/terminal_output/exit/attempts_later_restores", test_exit_attempts_later_restores);
    g_test_add_data_func("/terminal_output/policy/destructive_once", GINT_TO_POINTER(TERMINAL_OUTPUT_ONCE), test_pending_policy);
    g_test_add_data_func("/terminal_output/policy/idempotent_restore", GINT_TO_POINTER(TERMINAL_OUTPUT_RESTORE), test_pending_policy);
    g_test_add_func("/terminal_output/checked_write_and_owned_controls", test_checked_write_and_owned_controls);
    g_test_add_func("/terminal_output/sync_end_preserves_frame_failure", test_sync_end_preserves_frame_failure);
    g_test_add_data_func("/terminal_output/buffered_frame/normal_sync_end", NULL, test_buffered_frame_order);
    g_test_add_data_func("/terminal_output/buffered_frame/pending_recovery", GINT_TO_POINTER(1), test_buffered_frame_order);
    g_test_add_data_func("/terminal_output/buffered_frame/failed_command", GINT_TO_POINTER(2), test_buffered_frame_order);
    g_test_add_func("/terminal_output/direct_flush_sets_retry_deadline", test_direct_flush_sets_retry_deadline);
    g_test_add_data_func("/terminal_output/frame/flush_failure_blocks_ready", NULL,
                         test_frame_failure_blocks_ready);
    g_test_add_data_func("/terminal_output/frame/buffered_failure_blocks_ready", GINT_TO_POINTER(1),
                         test_frame_failure_blocks_ready);
    g_test_add_data_func("/terminal_output/ui/begin_failure", NULL, test_ui_controls_report_failed_submission);
    g_test_add_data_func("/terminal_output/ui/clear_failure", GINT_TO_POINTER(1), test_ui_controls_report_failed_submission);
    g_test_add_func("/terminal_output/session/controls_outlive_handler", test_cleanup_controls_outlive_handler);
    g_test_add_func("/terminal_output/session/pending_controls_start_with_ST", test_pending_controls_start_with_recovery_framing);
    g_test_add_data_func("/terminal_output/exit/restores_after_sticky_error", NULL, test_exit_attempts_restoration_after_stream_error);
    g_test_add_data_func("/terminal_output/exit/restores_after_buffered_failure", GINT_TO_POINTER(1), test_exit_attempts_restoration_after_stream_error);
    g_test_add_func("/terminal_output/session/unsent_gif_delete_outlives_player",
                    test_unsent_gif_delete_outlives_player);
}
