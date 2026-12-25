#include <glib.h>
#include <glib/gstdio.h>
#include <errno.h>

#include <string.h>

#include "app.h"
#include "input_dispatch_test_support.h"
#include "input_dispatch_delete_internal.h"
#include "input_dispatch_core.h"
#include "terminal_output.h"
#include "test_output_stream.h"

static InputEvent make_key_event(KeyCode key_code) {
    InputEvent event = {0};
    event.type = INPUT_KEY_PRESS;
    event.key_code = key_code;
    return event;
}

static gchar *create_delete_test_gallery(PixelTermApp *app, gint count) {
    GError *error = NULL;
    gchar *directory = g_dir_make_tmp("pixelterm-delete-dispatch-XXXXXX", &error);
    g_assert_no_error(error);
    g_assert_nonnull(directory);
    app->current_directory = g_strdup(directory);
    app->total_images = count;
    app->image_files = g_ptr_array_new_with_free_func(g_free);
    for (gint index = 0; index < count; index++) {
        gchar *name = g_strdup_printf("image-%d.png", index);
        gchar *path = g_build_filename(directory, name, NULL);
        g_assert_true(g_file_set_contents(path, "regular-image", -1, &error));
        g_assert_no_error(error);
        g_ptr_array_add(app->image_files, path);
        g_free(name);
    }
    return directory;
}

static void remove_delete_test_gallery(PixelTermApp *app, gchar *directory) {
    GDir *dir = g_dir_open(directory, 0, NULL);
    g_assert_nonnull(dir);
    const gchar *name;
    while ((name = g_dir_read_name(dir))) {
        gchar *path = g_build_filename(directory, name, NULL);
        if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
            GDir *staging = g_dir_open(path, 0, NULL);
            if (staging) {
                const gchar *entry;
                while ((entry = g_dir_read_name(staging))) {
                    gchar *nested = g_build_filename(path, entry, NULL);
                    g_remove(nested);
                    g_free(nested);
                }
                g_dir_close(staging);
            }
            g_rmdir(path);
        } else {
            g_remove(path);
        }
        g_free(path);
    }
    g_dir_close(dir);
    g_rmdir(directory);
    g_clear_pointer(&app->image_files, g_ptr_array_unref);
    g_free(app->current_directory);
    g_free(directory);
}

static void test_delete_request_arms_in_supported_single_mode(void) {
    PixelTermApp app = {0};
    gchar *directory = create_delete_test_gallery(&app, 1);
    InputEvent event = make_key_event((KeyCode)'r');

    input_dispatch_test_reset_stubs();
    app.mode = APP_MODE_SINGLE;

    g_assert_true(input_dispatch_handle_delete_request(&app, &event));
    g_assert_true(app.delete_pending);
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 0);
    g_assert_cmpint(input_dispatch_cancel_delete_request(&app), ==, ERROR_NONE);
    remove_delete_test_gallery(&app, directory);
}

static void test_delete_request_ignored_in_unsupported_modes(void) {
    InputEvent event = make_key_event((KeyCode)'r');
    AppMode blocked_modes[] = {APP_MODE_FILE_MANAGER, APP_MODE_BOOK, APP_MODE_BOOK_PREVIEW};

    for (guint i = 0; i < G_N_ELEMENTS(blocked_modes); i++) {
        PixelTermApp app = {0};
        input_dispatch_test_reset_stubs();
        app.mode = blocked_modes[i];

        g_assert_false(input_dispatch_handle_delete_request(&app, &event));
        g_assert_false(app.delete_pending);
        g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 0);
    }
}

static void test_delete_request_cancels_pending_on_other_key(void) {
    PixelTermApp app = {0};
    gchar *directory = create_delete_test_gallery(&app, 1);
    InputEvent arm = make_key_event((KeyCode)'r');
    InputEvent cancel = make_key_event(KEY_ESCAPE);

    input_dispatch_test_reset_stubs();
    app.mode = APP_MODE_SINGLE;

    g_assert_true(input_dispatch_handle_delete_request(&app, &arm));
    g_assert_true(app.delete_pending);

    g_assert_true(input_dispatch_handle_delete_request(&app, &cancel));
    g_assert_false(app.delete_pending);
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 0);
    remove_delete_test_gallery(&app, directory);
}

static void test_delete_request_repeat_does_not_confirm(void) {
    PixelTermApp app = {.mode = APP_MODE_SINGLE, .total_images = 3};
    gchar *directory = create_delete_test_gallery(&app, 3);
    InputEvent repeat = make_key_event((KeyCode)'r');

    input_dispatch_test_reset_stubs();

    g_assert_true(input_dispatch_handle_delete_request(&app, &repeat));
    g_assert_true(app.delete_pending);
    g_assert_false(input_dispatch_handle_delete_request(&app, &repeat));

    g_assert_false(app.delete_pending);
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 0);
    remove_delete_test_gallery(&app, directory);
}

static void test_preview_delete_confirmation_captures_selected_image(void) {
    gchar *selected = NULL;
    int fixture = g_file_open_tmp("pixelterm-selected-XXXXXX", &selected, NULL);
    g_assert_cmpint(fixture, >=, 0);
    g_assert_cmpint(close(fixture), ==, 0);
    PixelTermApp app = {
        .mode = APP_MODE_PREVIEW,
        .image_files = g_ptr_array_new_with_free_func(g_free),
        .current_directory = g_strdup("."),
        .current_index = 1,
        .total_images = 3,
    };
    g_ptr_array_add(app.image_files, g_strdup("first.png"));
    g_ptr_array_add(app.image_files, g_strdup("current.png"));
    g_ptr_array_add(app.image_files, selected);
    app.preview.selected = 2;
    InputEvent arm = make_key_event((KeyCode)'r');
    InputEvent cancel = make_key_event(KEY_ESCAPE);

    input_dispatch_test_reset_stubs();
    g_assert_true(input_dispatch_handle_delete_request(&app, &arm));
    g_assert_cmpstr(app.delete_pending_filepath, ==, selected);
    g_assert_true(app.delete_pending_identity_valid);
    int pinned = app.delete_pending_fd;
    g_assert_cmpint(unlink(selected), ==, 0);
    struct stat st;
    g_assert_cmpint(fstat(pinned, &st), ==, 0);
    g_assert_cmpuint(st.st_nlink, ==, 0);
    g_assert_true(input_dispatch_handle_delete_request(&app, &cancel));
    g_assert_cmpint(fstat(pinned, &st), ==, -1);
    g_assert_cmpint(errno, ==, EBADF);

    g_ptr_array_unref(app.image_files);
    g_free(app.current_directory);
}

static void test_delete_request_executes_single_mode_delete_after_confirmation(void) {
    PixelTermApp app = {0};
    gchar *directory = create_delete_test_gallery(&app, 3);
    InputEvent arm = make_key_event((KeyCode)'r');
    InputEvent confirm = make_key_event((KeyCode)'y');

    input_dispatch_test_reset_stubs();
    app.mode = APP_MODE_SINGLE;
    app.total_images = 3;
    app.current_index = 1;

    g_assert_true(input_dispatch_handle_delete_request(&app, &arm));
    g_assert_true(input_dispatch_handle_delete_request(&app, &confirm));

    g_assert_false(app.delete_pending);
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 1);
    g_assert_cmpint(g_input_dispatch_stub_state.render_by_mode_calls, ==, 1);
    remove_delete_test_gallery(&app, directory);
}

static void test_delete_request_expires(void) {
    PixelTermApp app = {.mode = APP_MODE_SINGLE, .total_images = 1};
    gchar *directory = create_delete_test_gallery(&app, 1);
    InputEvent arm = make_key_event((KeyCode)'r');
    InputEvent confirm = make_key_event((KeyCode)'y');
    input_dispatch_test_reset_stubs();

    g_assert_true(input_dispatch_handle_delete_request(&app, &arm));
    app.delete_deadline_us = g_get_monotonic_time() - 1;
    g_assert_true(input_dispatch_handle_delete_request(&app, &confirm));
    g_assert_false(app.delete_pending);
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 0);
    remove_delete_test_gallery(&app, directory);
}

static void test_resize_cancels_delete_confirmation(void) {
    PixelTermApp app = {.mode = APP_MODE_SINGLE, .total_images = 1};
    gchar *directory = create_delete_test_gallery(&app, 1);
    InputEvent arm = make_key_event((KeyCode)'r');
    InputEvent confirm = make_key_event((KeyCode)'y');
    input_dispatch_test_reset_stubs();
    g_assert_true(input_dispatch_handle_delete_request(&app, &arm));

    input_dispatch_core_pause_video_for_resize(&app);

    g_assert_false(app.delete_pending);
    g_assert_false(input_dispatch_handle_delete_request(&app, &confirm));
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 0);
    remove_delete_test_gallery(&app, directory);
}

static void test_mouse_navigation_cancels_delete_confirmation(void) {
    PixelTermApp app = {.mode = APP_MODE_SINGLE, .total_images = 2};
    gchar *directory = create_delete_test_gallery(&app, 2);
    InputHandler input = {0};
    InputEvent arm = make_key_event((KeyCode)'r');
    InputEvent confirm = make_key_event((KeyCode)'y');
    InputEvent click = {.type = INPUT_MOUSE_PRESS, .mouse_button = MOUSE_BUTTON_LEFT};
    input_dispatch_test_reset_stubs();

    input_dispatch_core_handle_event(&app, &input, &arm);
    g_assert_true(app.delete_pending);
    input_dispatch_core_handle_event(&app, &input, &click);
    g_assert_false(app.delete_pending);
    app.input.single_click.pending_time = g_get_monotonic_time() - G_TIME_SPAN_SECOND;
    input_dispatch_core_process_pending(&app);
    g_assert_cmpint(app.current_index, ==, 1);
    input_dispatch_core_handle_event(&app, &input, &confirm);

    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 0);
    remove_delete_test_gallery(&app, directory);
}

static void test_delete_request_executes_preview_delete_after_confirmation(void) {
    PixelTermApp app = {0};
    gchar *directory = create_delete_test_gallery(&app, 4);
    InputEvent arm = make_key_event((KeyCode)'r');
    InputEvent confirm = make_key_event((KeyCode)'y');

    input_dispatch_test_reset_stubs();
    app.mode = APP_MODE_PREVIEW;
    app.total_images = 4;
    app.current_index = 0;
    app.preview.selected = 2;
    g_assert_true(input_dispatch_handle_delete_request(&app, &arm));
    g_assert_true(input_dispatch_handle_delete_request(&app, &confirm));

    g_assert_false(app.delete_pending);
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 1);
    g_assert_cmpint(app.current_index, ==, 2);
    g_assert_cmpint(app.preview.selected, ==, 2);
    g_assert_cmpint(g_input_dispatch_stub_state.preview_render_calls, ==, 1);
    g_assert_true(input_dispatch_handle_delete_request(&app, &arm));
    gchar *expected_path = g_build_filename(directory, "image-3.png", NULL);
    g_assert_cmpstr(app.delete_pending_filepath, ==, expected_path);
    g_free(expected_path);
    g_assert_true(input_dispatch_handle_delete_request(&app, &confirm));
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 2);
    g_assert_cmpuint(app.image_files->len, ==, 2);
    remove_delete_test_gallery(&app, directory);
}

static void test_delete_request_deletes_last_preview_image_and_enters_file_manager(void) {
    PixelTermApp app = {0};
    gchar *directory = create_delete_test_gallery(&app, 1);
    InputEvent arm = make_key_event((KeyCode)'r');
    InputEvent confirm = make_key_event((KeyCode)'y');

    input_dispatch_test_reset_stubs();
    app.mode = APP_MODE_PREVIEW;
    app.total_images = 1;
    app.current_index = 0;
    app.preview.selected = 0;

    g_assert_true(input_dispatch_handle_delete_request(&app, &arm));
    g_assert_true(input_dispatch_handle_delete_request(&app, &confirm));

    g_assert_false(app.delete_pending);
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 1);
    g_assert_false(app_has_images(&app));
    g_assert_cmpint(app.total_images, ==, 0);
    g_assert_cmpint(g_input_dispatch_stub_state.enter_file_manager_calls, ==, 1);
    g_assert_cmpint(g_input_dispatch_stub_state.file_manager_render_calls, ==, 1);
    remove_delete_test_gallery(&app, directory);
}

static void test_delete_request_clears_pending_when_mode_becomes_unsupported(void) {
    PixelTermApp app = {0};
    gchar *directory = create_delete_test_gallery(&app, 1);
    InputEvent arm = make_key_event((KeyCode)'r');
    InputEvent followup = make_key_event(KEY_ESCAPE);

    input_dispatch_test_reset_stubs();
    app.mode = APP_MODE_SINGLE;

    g_assert_true(input_dispatch_handle_delete_request(&app, &arm));
    g_assert_true(app.delete_pending);

    app.mode = APP_MODE_FILE_MANAGER;
    g_assert_false(input_dispatch_handle_delete_request(&app, &followup));
    g_assert_false(app.delete_pending);
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 0);
    remove_delete_test_gallery(&app, directory);
}

static void test_delete_output_errors(gconstpointer data) {
    gint path = GPOINTER_TO_INT(data);
    PixelTermApp app = {.mode = path < 2 ? APP_MODE_PREVIEW : APP_MODE_SINGLE,
                        .total_images = path == 0 || path == 2 ? 2 : 1,
                        .delete_pending = TRUE};
    InputEvent event = make_key_event((KeyCode)'y');
    input_dispatch_test_reset_stubs();
    if (path == 0) g_input_dispatch_stub_state.preview_render_result = ERROR_OUTPUT_IO;
    if (path == 1 || path == 3) g_input_dispatch_stub_state.enter_file_manager_result = ERROR_OUTPUT_IO;
    if (path == 2) g_input_dispatch_stub_state.render_by_mode_result = ERROR_OUTPUT_IO;
    if (path == 4) g_input_dispatch_stub_state.file_manager_render_result = ERROR_OUTPUT_IO;
    if (path == 5) g_input_dispatch_stub_state.delete_result = ERROR_OUTPUT_IO;
    g_assert_true(input_dispatch_handle_delete_request(&app, &event));
    g_assert_cmpint(app.last_error, ==, ERROR_OUTPUT_IO);
    g_assert_cmpint(g_input_dispatch_stub_state.refresh_display_calls, ==, 0);
    if (path == 1 || path == 3 || path == 5)
        g_assert_cmpint(g_input_dispatch_stub_state.file_manager_render_calls, ==, 0);
    if (path == 5) g_assert_cmpint(g_input_dispatch_stub_state.render_by_mode_calls, ==, 0);
}

static void test_delete_validation_error_remains_nonfatal(gconstpointer data) {
    gboolean preview = GPOINTER_TO_INT(data);
    PixelTermApp app = {.mode = preview ? APP_MODE_PREVIEW : APP_MODE_SINGLE,
                        .total_images = 2, .delete_pending = TRUE};
    InputEvent event = make_key_event((KeyCode)'y');
    input_dispatch_test_reset_stubs();
    g_input_dispatch_stub_state.delete_result = ERROR_INVALID_IMAGE;
    g_assert_true(input_dispatch_handle_delete_request(&app, &event));
    g_assert_cmpint(app.last_error, ==, ERROR_NONE);
    g_assert_cmpint(g_input_dispatch_stub_state.preview_render_calls, ==, preview);
    g_assert_cmpint(g_input_dispatch_stub_state.render_by_mode_calls, ==, !preview);
}

static void test_delete_entry_validation_falls_back(void) {
    PixelTermApp app = {.mode = APP_MODE_SINGLE, .total_images = 1, .delete_pending = TRUE};
    InputEvent event = make_key_event((KeyCode)'y');
    input_dispatch_test_reset_stubs();
    g_input_dispatch_stub_state.enter_file_manager_result = ERROR_INVALID_IMAGE;
    g_assert_true(input_dispatch_handle_delete_request(&app, &event));
    g_assert_cmpint(app.last_error, ==, ERROR_NONE);
    g_assert_cmpint(g_input_dispatch_stub_state.refresh_display_calls, ==, 1);
}

#if defined(__GLIBC__) || defined(__APPLE__)
typedef struct {
    GString *bytes;
    gboolean fail;
} PromptSink;

static ssize_t prompt_sink_write(void *data, const char *bytes, size_t length) {
    PromptSink *sink = data;
    if (sink->fail) { errno = EIO; return -1; }
    g_string_append_len(sink->bytes, bytes, length);
    return (ssize_t)length;
}

static void test_delete_request_rejects_unpinnable_target(void) {
    PixelTermApp app = {.mode = APP_MODE_SINGLE};
    gchar *directory = create_delete_test_gallery(&app, 0);
    gchar *folder = g_build_filename(directory, "folder.png", NULL);
    g_assert_cmpint(g_mkdir(folder, 0700), ==, 0);
    g_ptr_array_add(app.image_files, folder);
    app.total_images = 1;
    InputEvent arm = make_key_event((KeyCode)'r');
    InputEvent confirm = make_key_event((KeyCode)'y');
    PromptSink sink = {.bytes = g_string_new(NULL)};
    FILE *stream = test_output_stream(&sink, prompt_sink_write);
    g_assert_nonnull(stream);
    input_dispatch_test_reset_stubs();
    FILE *saved = stdout;
    fflush(saved);
    stdout = stream;

    g_assert_true(input_dispatch_handle_delete_request(&app, &arm));
    g_assert_false(app.delete_pending);
    g_assert_false(app.delete_pending_identity_valid);
    g_assert_false(input_dispatch_handle_delete_request(&app, &confirm));
    g_assert_true(terminal_output_flush());

    fclose(stream);
    stdout = saved;
    g_assert_nonnull(strstr(sink.bytes->str, "Cannot safely confirm deletion"));
    g_assert_null(strstr(sink.bytes->str, "Press y to delete"));
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 0);
    g_string_free(sink.bytes, TRUE);

    PixelTermApp missing = {
        .mode = APP_MODE_SINGLE,
        .current_directory = g_strdup(directory),
        .image_files = g_ptr_array_new_with_free_func(g_free),
        .total_images = 1,
    };
    g_ptr_array_add(missing.image_files, g_build_filename(directory, "missing.png", NULL));
    sink.bytes = g_string_new(NULL);
    stream = test_output_stream(&sink, prompt_sink_write);
    g_assert_nonnull(stream);
    saved = stdout;
    fflush(saved);
    stdout = stream;
    g_assert_true(input_dispatch_handle_delete_request(&missing, &arm));
    g_assert_false(missing.delete_pending);
    g_assert_nonnull(strstr(sink.bytes->str, "Cannot safely confirm deletion"));
    g_assert_null(strstr(sink.bytes->str, "Press y to delete"));
    fclose(stream);
    stdout = saved;
    g_string_free(sink.bytes, TRUE);
    g_ptr_array_unref(missing.image_files);
    g_free(missing.current_directory);
    remove_delete_test_gallery(&app, directory);
}

static void test_delete_error_is_shown_after_redraw(gconstpointer data) {
    gint fs_error = GPOINTER_TO_INT(data);
    PixelTermApp app = {
        .mode = APP_MODE_SINGLE,
        .total_images = 2,
        .delete_pending = TRUE,
        .term_width = 80,
        .term_height = 24,
    };
    InputEvent confirm = make_key_event((KeyCode)'y');
    PromptSink sink = {.bytes = g_string_new(NULL)};
    FILE *stream = test_output_stream(&sink, prompt_sink_write);
    g_assert_nonnull(stream);
    input_dispatch_test_reset_stubs();
    g_input_dispatch_stub_state.delete_result = ERROR_FILE_NOT_FOUND;
    g_input_dispatch_stub_state.delete_errno = fs_error;
    g_input_dispatch_stub_state.render_by_mode_payload = "[redraw complete]";
    FILE *saved = stdout;
    fflush(saved);
    stdout = stream;

    g_assert_true(input_dispatch_handle_delete_request(&app, &confirm));
    g_assert_true(terminal_output_flush());

    fclose(stream);
    stdout = saved;
    gchar *expected = g_strdup_printf("Delete failed: %s", g_strerror(fs_error));
    const gchar *redraw = strstr(sink.bytes->str, "[redraw complete]");
    g_assert_nonnull(redraw);
    g_assert_nonnull(strstr(redraw, expected));
    g_free(expected);
    g_assert_cmpint(g_input_dispatch_stub_state.render_by_mode_calls, ==, 1);
    g_string_free(sink.bytes, TRUE);
}

static void test_delete_prompt_failed_output(gconstpointer data) {
    gboolean buffered = GPOINTER_TO_INT(data);
    PixelTermApp app = {.mode = APP_MODE_SINGLE};
    gchar *directory = create_delete_test_gallery(&app, 2);
    InputEvent event = make_key_event((KeyCode)'r');
    PromptSink sink = {.bytes = g_string_new(NULL), .fail = TRUE};
    FILE *stream = test_output_stream(&sink, prompt_sink_write);
    g_assert_nonnull(stream);
    char buffer[256];
    g_assert_cmpint(setvbuf(stream, buffer, buffered ? _IOFBF : _IONBF, sizeof(buffer)), ==, 0);
    input_dispatch_test_reset_stubs();
    FILE *saved = stdout;
    fflush(saved);
    stdout = stream;
    gboolean handled = input_dispatch_handle_delete_request(&app, &event);
    gboolean armed_after_failure = app.delete_pending;
    input_dispatch_handle_delete_request(&app, &event);
    gboolean armed_after_retry = app.delete_pending;
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    fclose(stream);
    stdout = saved;
    g_assert_true(handled);
    g_assert_false(armed_after_failure);
    g_assert_false(armed_after_retry);
    g_assert_cmpint(app.last_error, ==, ERROR_OUTPUT_IO);
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 0);
    g_assert_cmpint(app.total_images, ==, 2);
    g_assert_true(recovered);
    g_assert_cmpstr(sink.bytes->str, ==, "\033\\");
    g_string_free(sink.bytes, TRUE);
    remove_delete_test_gallery(&app, directory);
}

static void test_delete_prompt_cancel_failure_stops_dispatch(gconstpointer data) {
    AppMode mode = GPOINTER_TO_INT(data);
    PixelTermApp app = {.mode = mode, .delete_pending = TRUE, .total_images = 2, .running = TRUE};
    InputEvent event = make_key_event(KEY_ESCAPE);
    InputHandler input = {0};
    PromptSink sink = {.bytes = g_string_new(NULL), .fail = TRUE};
    FILE *stream = test_output_stream(&sink, prompt_sink_write);
    g_assert_nonnull(stream);
    input_dispatch_test_reset_stubs();
    FILE *saved = stdout;
    fflush(saved);
    stdout = stream;
    input_dispatch_core_handle_event(&app, &input, &event);
    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    fclose(stream);
    stdout = saved;
    g_assert_false(app.delete_pending);
    g_assert_true(app.running);
    g_assert_false(input.should_exit);
    g_assert_cmpint(app.last_error, ==, ERROR_OUTPUT_IO);
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 0);
    g_assert_true(recovered);
    g_assert_cmpstr(sink.bytes->str, ==, "\033\\");
    g_string_free(sink.bytes, TRUE);
}

static void test_expired_delete_confirmation_latches_output_failure(void) {
    PixelTermApp app = {
        .mode = APP_MODE_SINGLE,
        .delete_pending = TRUE,
        .delete_deadline_us = g_get_monotonic_time() - 1,
        .total_images = 2,
        .running = TRUE,
    };
    InputEvent event = make_key_event((KeyCode)'y');
    InputHandler input = {0};
    PromptSink sink = {.bytes = g_string_new(NULL), .fail = TRUE};
    FILE *stream = test_output_stream(&sink, prompt_sink_write);
    g_assert_nonnull(stream);
    input_dispatch_test_reset_stubs();
    FILE *saved = stdout;
    fflush(saved);
    stdout = stream;

    input_dispatch_core_handle_event(&app, &input, &event);

    sink.fail = FALSE;
    gboolean recovered = terminal_output_flush();
    fclose(stream);
    stdout = saved;
    g_assert_false(app.delete_pending);
    g_assert_cmpint(app.last_error, ==, ERROR_OUTPUT_IO);
    g_assert_cmpint(g_input_dispatch_stub_state.delete_calls, ==, 0);
    g_assert_true(recovered);
    g_string_free(sink.bytes, TRUE);
}
#endif

void register_input_dispatch_delete_tests(void) {
    g_test_add_func("/input_dispatch_delete/request/mouse_navigation_cancels_confirmation",
                    test_mouse_navigation_cancels_delete_confirmation);
#if defined(__GLIBC__) || defined(__APPLE__)
    g_test_add_data_func("/input_dispatch_delete/prompt_failure/buffered", GINT_TO_POINTER(TRUE), test_delete_prompt_failed_output);
    g_test_add_data_func("/input_dispatch_delete/prompt_failure/unbuffered", GINT_TO_POINTER(FALSE), test_delete_prompt_failed_output);
    g_test_add_data_func("/input_dispatch_delete/cancel_failure/single", GINT_TO_POINTER(APP_MODE_SINGLE), test_delete_prompt_cancel_failure_stops_dispatch);
    g_test_add_data_func("/input_dispatch_delete/cancel_failure/unsupported", GINT_TO_POINTER(APP_MODE_FILE_MANAGER), test_delete_prompt_cancel_failure_stops_dispatch);
    g_test_add_data_func("/input_dispatch_delete/errors/shows_permission_denied",
                         GINT_TO_POINTER(EACCES), test_delete_error_is_shown_after_redraw);
    g_test_add_data_func("/input_dispatch_delete/errors/shows_read_only_filesystem",
                         GINT_TO_POINTER(EROFS), test_delete_error_is_shown_after_redraw);
    g_test_add_func("/input_dispatch_delete/request/expired_prompt_output_failure",
                    test_expired_delete_confirmation_latches_output_failure);
#endif
    g_test_add_data_func("/input_dispatch_delete/errors/preview_render", GINT_TO_POINTER(0), test_delete_output_errors);
    g_test_add_data_func("/input_dispatch_delete/errors/preview_entry", GINT_TO_POINTER(1), test_delete_output_errors);
    g_test_add_data_func("/input_dispatch_delete/errors/single_render", GINT_TO_POINTER(2), test_delete_output_errors);
    g_test_add_data_func("/input_dispatch_delete/errors/single_entry", GINT_TO_POINTER(3), test_delete_output_errors);
    g_test_add_data_func("/input_dispatch_delete/errors/file_manager_render", GINT_TO_POINTER(4), test_delete_output_errors);
    g_test_add_data_func("/input_dispatch_delete/errors/delete", GINT_TO_POINTER(5), test_delete_output_errors);
    g_test_add_data_func("/input_dispatch_delete/errors/preview_validation", GINT_TO_POINTER(TRUE), test_delete_validation_error_remains_nonfatal);
    g_test_add_data_func("/input_dispatch_delete/errors/single_validation", GINT_TO_POINTER(FALSE), test_delete_validation_error_remains_nonfatal);
    g_test_add_func("/input_dispatch_delete/errors/entry_validation_falls_back", test_delete_entry_validation_falls_back);
    g_test_add_func("/input_dispatch_delete/request/arms_in_supported_single_mode",
                    test_delete_request_arms_in_supported_single_mode);
    g_test_add_func("/input_dispatch_delete/request/rejects_unpinnable_target",
                    test_delete_request_rejects_unpinnable_target);
    g_test_add_func("/input_dispatch_delete/request/ignored_in_unsupported_modes",
                    test_delete_request_ignored_in_unsupported_modes);
    g_test_add_func("/input_dispatch_delete/request/cancels_pending_on_other_key",
                    test_delete_request_cancels_pending_on_other_key);
    g_test_add_func("/input_dispatch_delete/request/repeat_does_not_confirm",
                    test_delete_request_repeat_does_not_confirm);
    g_test_add_func("/input_dispatch_delete/request/captures_preview_selection",
                    test_preview_delete_confirmation_captures_selected_image);
    g_test_add_func("/input_dispatch_delete/request/expires", test_delete_request_expires);
    g_test_add_func("/input_dispatch_delete/request/resize_cancels",
                    test_resize_cancels_delete_confirmation);
    g_test_add_func("/input_dispatch_delete/request/executes_single_mode_delete_after_confirmation",
                    test_delete_request_executes_single_mode_delete_after_confirmation);
    g_test_add_func("/input_dispatch_delete/request/executes_preview_delete_after_confirmation",
                    test_delete_request_executes_preview_delete_after_confirmation);
    g_test_add_func("/input_dispatch_delete/request/deletes_last_preview_image_and_enters_file_manager",
                    test_delete_request_deletes_last_preview_image_and_enters_file_manager);
    g_test_add_func("/input_dispatch_delete/request/clears_pending_when_mode_becomes_unsupported",
                    test_delete_request_clears_pending_when_mode_becomes_unsupported);
}
