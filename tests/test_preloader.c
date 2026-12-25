#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <poll.h>
#include <unistd.h>
#include <utime.h>

#include "preloader.h"

static void test_preloader_get_cached_image_returns_caller_owned_copy(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);

    GString *rendered = g_string_new("cached-image");
    preloader_cache_add(preloader, "image.png", rendered, 7, 3, FALSE, 10, 5, (PreloadFileSignature){0});
    g_string_free(rendered, TRUE);

    GString *first = preloader_get_cached_image(preloader, "image.png", 10, 5);
    g_assert_nonnull(first);
    g_assert_cmpstr(first->str, ==, "cached-image");

    GString *second = preloader_get_cached_image(preloader, "image.png", 10, 5);
    g_assert_nonnull(second);
    g_assert_true(first != second);
    g_assert_cmpstr(first->str, ==, second->str);

    g_string_assign(first, "caller-mutation");
    g_assert_cmpstr(second->str, ==, "cached-image");
    g_string_free(first, TRUE);
    g_string_free(second, TRUE);

    preloader_destroy(preloader);
}

static void test_preloader_get_cached_image_miss_returns_null(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);

    g_assert_null(preloader_get_cached_image(preloader, "missing.png", 10, 5));

    preloader_destroy(preloader);
}

static void test_preloader_get_cached_image_invalidates_after_file_change(void) {
    GError *error = NULL;
    gchar *directory = g_dir_make_tmp("pixelterm-preloader-cache-XXXXXX", &error);
    g_assert_no_error(error);
    g_assert_nonnull(directory);
    gchar *filepath = g_build_filename(directory, "image.png", NULL);
    g_assert_true(g_file_set_contents(filepath, "old", 3, &error));
    g_assert_no_error(error);
    struct utimbuf initial_times = {.actime = 1000000000, .modtime = 1000000000};
    g_assert_cmpint(utime(filepath, &initial_times), ==, 0);
    PreloadFileSignature before = preload_file_signature(filepath);

    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    GString *rendered = g_string_new("old-render");
    preloader_cache_add(preloader, filepath, rendered, 7, 3, FALSE, 10, 5, before);
    g_string_free(rendered, TRUE);

    GString *cached = preloader_get_cached_image(preloader, filepath, 10, 5);
    g_assert_nonnull(cached);
    g_string_free(cached, TRUE);
    CachedImageData cached_details = {0};
    g_assert_true(preloader_get_cached_image_details(preloader, filepath, 10, 5,
                                                     &cached_details));
    g_assert_cmpstr(cached_details.rendered->str, ==, "old-render");
    g_assert_cmpint(cached_details.width, ==, 7);
    g_assert_cmpint(cached_details.height, ==, 3);
    g_assert_false(cached_details.graphics_mode);
    g_string_free(cached_details.rendered, TRUE);

    gint fd = g_open(filepath, O_WRONLY | O_TRUNC, 0);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(write(fd, "new", 3), ==, 3);
    g_assert_cmpint(close(fd), ==, 0);
    struct utimbuf changed_times = {.actime = 1000000100, .modtime = 1000000100};
    g_assert_cmpint(utime(filepath, &changed_times), ==, 0);

    g_assert_null(preloader_get_cached_image(preloader, filepath, 10, 5));
    g_assert_false(preloader_get_cached_render_info(preloader, filepath, 10, 5,
                                                    &(gint){0}, &(gint){0}, NULL));
    g_assert_false(preloader_get_cached_image_details(preloader, filepath, 10, 5,
                                                      &cached_details));
    g_assert_null(cached_details.rendered);
    g_assert_cmpint(cached_details.width, ==, 0);
    g_assert_cmpint(cached_details.height, ==, 0);
    g_assert_false(cached_details.graphics_mode);
    rendered = g_string_new("rendered-before-rewrite");
    preloader_cache_add(preloader, filepath, rendered, 7, 3, FALSE, 10, 5, before);
    g_assert_null(preloader_get_cached_image(preloader, filepath, 10, 5));
    PreloadFileSignature current = preload_file_signature(filepath);
    g_string_assign(rendered, "new-render");
    preloader_cache_add(preloader, filepath, rendered, 7, 3, FALSE, 10, 5, current);
    cached = preloader_get_cached_image(preloader, filepath, 10, 5);
    g_assert_nonnull(cached);
    g_string_free(cached, TRUE);
    GString *stale = g_string_new("stale-render");
    preloader_cache_add(preloader, filepath, stale, 7, 3, FALSE, 10, 5, before);
    g_string_free(stale, TRUE);
    cached = preloader_get_cached_image(preloader, filepath, 10, 5);
    g_assert_nonnull(cached);
    g_assert_cmpstr(cached->str, ==, "new-render");
    g_string_free(cached, TRUE);
    g_string_free(rendered, TRUE);

    rendered = g_string_new("new-render");
    current = preload_file_signature(filepath);
    preloader_cache_add(preloader, filepath, rendered, 7, 3, FALSE, 10, 5, current);
    preloader_cache_add(preloader, filepath, rendered, 7, 3, FALSE, 20, 10, current);
    g_string_free(rendered, TRUE);
    g_assert_cmpuint(g_hash_table_size(preloader->preload_cache), ==, 2);
    g_assert_cmpuint(g_queue_get_length(preloader->lru_queue), ==, 2);

    preloader_destroy(preloader);
    g_remove(filepath);
    g_rmdir(directory);
    g_free(filepath);
    g_free(directory);
}

static void test_preloader_get_cached_render_info_returns_dimensions_and_graphics_mode(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);

    GString *rendered = g_string_new("\033_Gf=100;payload\033\\");
    preloader_cache_add(preloader, "image.png", rendered, 8, 3, TRUE, 10, 5, (PreloadFileSignature){0});
    g_string_free(rendered, TRUE);

    gint width = 0;
    gint height = 0;
    gboolean graphics_mode = FALSE;
    g_assert_true(preloader_get_cached_render_info(preloader,
                                                   "image.png",
                                                   10,
                                                   5,
                                                   &width,
                                                   &height,
                                                   &graphics_mode));
    g_assert_cmpint(width, ==, 8);
    g_assert_cmpint(height, ==, 3);
    g_assert_true(graphics_mode);

    preloader_destroy(preloader);
}

static void test_preloader_get_cached_render_info_uses_terminal_width_for_text_without_reported_size(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    preloader->term_width = 42;

    GString *rendered = g_string_new("one\ntwo");
    preloader_cache_add(preloader, "text.txt", rendered, 0, 0, FALSE, 10, 5, (PreloadFileSignature){0});
    g_string_free(rendered, TRUE);

    gint width = 0;
    gint height = 0;
    gboolean graphics_mode = TRUE;
    g_assert_true(preloader_get_cached_render_info(preloader,
                                                   "text.txt",
                                                   10,
                                                   5,
                                                   &width,
                                                   &height,
                                                   &graphics_mode));
    g_assert_cmpint(width, ==, 42);
    g_assert_cmpint(height, ==, 2);
    g_assert_false(graphics_mode);

    preloader_destroy(preloader);
}

static void test_preloader_get_cached_render_info_uses_fallback_size_for_graphics_without_reported_size(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    preloader->term_width = 99;

    GString *rendered = g_string_new("\033_Gpayload\033\\");
    preloader_cache_add(preloader, "graphic.bin", rendered, 0, 0, TRUE, 10, 5, (PreloadFileSignature){0});
    g_string_free(rendered, TRUE);

    gint width = 0;
    gint height = 0;
    gboolean graphics_mode = FALSE;
    g_assert_true(preloader_get_cached_render_info(preloader,
                                                   "graphic.bin",
                                                   10,
                                                   5,
                                                   &width,
                                                   &height,
                                                   &graphics_mode));
    g_assert_cmpint(width, ==, 10);
    g_assert_cmpint(height, ==, 5);
    g_assert_true(graphics_mode);

    preloader_destroy(preloader);
}

static void test_preloader_get_cached_render_info_empty_text_has_zero_height(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);

    GString *rendered = g_string_new("");
    preloader_cache_add(preloader, "empty.txt", rendered, 0, 0, FALSE, 10, 5, (PreloadFileSignature){0});
    g_string_free(rendered, TRUE);

    gint width = 0;
    gint height = -1;
    gboolean graphics_mode = TRUE;
    g_assert_true(preloader_get_cached_render_info(preloader,
                                                   "empty.txt",
                                                   10,
                                                   5,
                                                   &width,
                                                   &height,
                                                   &graphics_mode));
    g_assert_cmpint(width, ==, 80);
    g_assert_cmpint(height, ==, 0);
    g_assert_false(graphics_mode);

    preloader_destroy(preloader);
}

static void test_preloader_get_cached_render_info_miss_resets_graphics_mode(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);

    gint width = 123;
    gint height = 456;
    gboolean graphics_mode = TRUE;
    g_assert_false(preloader_get_cached_render_info(preloader,
                                                    "missing.bin",
                                                    10,
                                                    5,
                                                    &width,
                                                    &height,
                                                    &graphics_mode));
    g_assert_false(graphics_mode);

    preloader_destroy(preloader);
}

static void test_preloader_get_cached_render_info_miss_resets_dimensions(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);

    gint width = 123;
    gint height = 456;
    gboolean graphics_mode = TRUE;
    g_assert_false(preloader_get_cached_render_info(preloader,
                                                    "missing-dimensions.bin",
                                                    10,
                                                    5,
                                                    &width,
                                                    &height,
                                                    &graphics_mode));
    g_assert_cmpint(width, ==, 0);
    g_assert_cmpint(height, ==, 0);
    g_assert_false(graphics_mode);

    preloader_destroy(preloader);
}

static void test_preloader_stop_clears_pending_tasks(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);

    g_assert_cmpint(preloader_add_task(preloader, "one.png", 1, 10, 5), ==, ERROR_NONE);
    g_assert_cmpint(preloader_add_task(preloader, "two.png", 2, 10, 5), ==, ERROR_NONE);
    g_assert_cmpuint(g_queue_get_length(preloader->task_queue), ==, 2);

    preloader->max_queue_size = 2;
    g_assert_cmpint(preloader_add_task(preloader, "visible.png", -1, 20, 10), ==, ERROR_NONE);
    PreloadTask *visible = g_queue_peek_head(preloader->task_queue);
    g_assert_cmpstr(visible->filepath, ==, "visible.png");
    g_assert_cmpuint(g_queue_get_length(preloader->task_queue), ==, 2);

    g_assert_cmpint(preloader_stop(preloader), ==, ERROR_NONE);
    g_assert_cmpuint(g_queue_get_length(preloader->task_queue), ==, 0);

    preloader_destroy(preloader);
}

typedef struct {
    ImagePreloader *preloader;
    ErrorCode result;
} PreloaderStopCall;

static gpointer stop_preloader_thread(gpointer data) {
    PreloaderStopCall *call = data;
    call->result = preloader_stop(call->preloader);
    return NULL;
}

static void test_preloader_stop_is_safe_for_concurrent_callers(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    g_assert_cmpint(preloader_start(preloader), ==, ERROR_NONE);

    PreloaderStopCall first = {.preloader = preloader, .result = ERROR_THREAD_CREATE};
    PreloaderStopCall second = {.preloader = preloader, .result = ERROR_THREAD_CREATE};
    GThread *first_thread = g_thread_new("preloader-stop-first", stop_preloader_thread, &first);
    GThread *second_thread = g_thread_new("preloader-stop-second", stop_preloader_thread, &second);
    g_assert_nonnull(first_thread);
    g_assert_nonnull(second_thread);

    g_thread_join(first_thread);
    g_thread_join(second_thread);

    g_assert_cmpint(first.result, ==, ERROR_NONE);
    g_assert_cmpint(second.result, ==, ERROR_NONE);
    g_mutex_lock(&preloader->mutex);
    g_assert_cmpuint(preloader->worker_count, ==, 0);
    g_assert_cmpint(preloader->status, ==, PRELOADER_IDLE);
    g_mutex_unlock(&preloader->mutex);

    preloader_destroy(preloader);
}

static void test_preloader_stop_wakes_a_paused_worker(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    g_assert_cmpint(preloader_start(preloader), ==, ERROR_NONE);
    preloader_pause(preloader);

    g_assert_cmpint(preloader_stop(preloader), ==, ERROR_NONE);
    g_mutex_lock(&preloader->mutex);
    g_assert_cmpuint(preloader->worker_count, ==, 0);
    g_assert_cmpint(preloader->status, ==, PRELOADER_IDLE);
    g_mutex_unlock(&preloader->mutex);

    preloader_destroy(preloader);
}

static void test_preloader_start_stop_cycles_publish_consistent_state(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);

    for (gint i = 0; i < 20; i++) {
        g_assert_cmpint(preloader_start(preloader), ==, ERROR_NONE);
        g_assert_cmpint(preloader_start(preloader), ==, ERROR_NONE);
        g_assert_cmpint(preloader_stop(preloader), ==, ERROR_NONE);

        g_mutex_lock(&preloader->mutex);
        g_assert_cmpuint(preloader->worker_count, ==, 0);
        g_assert_cmpint(preloader->status, ==, PRELOADER_IDLE);
        g_mutex_unlock(&preloader->mutex);
    }

    preloader_destroy(preloader);
}

static void test_preloader_add_task_rejects_work_while_stopping(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);

    g_mutex_lock(&preloader->mutex);
    preloader->status = PRELOADER_STOPPING;
    g_mutex_unlock(&preloader->mutex);

    g_assert_cmpint(preloader_add_task(preloader, "late.png", 1, 10, 5), ==, ERROR_NONE);
    g_mutex_lock(&preloader->mutex);
    g_assert_cmpuint(g_queue_get_length(preloader->task_queue), ==, 0);
    preloader->status = PRELOADER_IDLE;
    g_mutex_unlock(&preloader->mutex);

    preloader_destroy(preloader);
}

static void test_preloader_add_task_rejects_duplicate_target(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);

    g_assert_cmpint(preloader_add_task(preloader, "duplicate.png", 1, 20, 10), ==, ERROR_NONE);
    g_assert_cmpint(preloader_add_task(preloader, "duplicate.png", 2, 20, 10), ==, ERROR_NONE);
    g_assert_cmpuint(g_queue_get_length(preloader->task_queue), ==, 1);

    /* Model the worker taking the queued task without racing a real render. */
    PreloadTask *active = g_queue_pop_head(preloader->task_queue);
    preloader->active_tasks[1] = active;
    g_assert_cmpint(preloader_add_task(preloader, "duplicate.png", 0, 20, 10), ==, ERROR_NONE);
    g_assert_true(g_queue_is_empty(preloader->task_queue));
    g_assert_cmpint(preloader_add_task(preloader, "duplicate.png", 0, 30, 10), ==, ERROR_NONE);
    g_assert_cmpuint(g_queue_get_length(preloader->task_queue), ==, 1);
    preloader->active_tasks[1] = NULL;
    g_free(active->filepath);
    g_free(active);

    preloader_destroy(preloader);
}

static void test_preloader_add_task_reports_queue_capacity(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    preloader->max_queue_size = 2;

    g_assert_cmpint(preloader_add_task(preloader, "first.png", 1, 20, 10), ==, ERROR_NONE);
    g_assert_cmpint(preloader_add_task(preloader, "second.png", 2, 20, 10), ==, ERROR_NONE);
    g_assert_cmpint(preloader_add_task(preloader, "third.png", 3, 20, 10), ==, ERROR_MEMORY_ALLOC);
    g_assert_cmpuint(g_queue_get_length(preloader->task_queue), ==, 2);

    preloader_destroy(preloader);
}

static void test_preloader_pause_resume_and_enable_disable_publish_state(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    g_assert_cmpint(preloader_start(preloader), ==, ERROR_NONE);

    preloader_pause(preloader);
    g_mutex_lock(&preloader->mutex);
    g_assert_cmpint(preloader->status, ==, PRELOADER_PAUSED);
    g_mutex_unlock(&preloader->mutex);

    preloader_resume(preloader);
    g_mutex_lock(&preloader->mutex);
    g_assert_cmpint(preloader->status, ==, PRELOADER_ACTIVE);
    g_mutex_unlock(&preloader->mutex);

    preloader_disable(preloader);
    g_mutex_lock(&preloader->mutex);
    g_assert_false(preloader->enabled);
    g_mutex_unlock(&preloader->mutex);

    preloader_enable(preloader);
    g_mutex_lock(&preloader->mutex);
    g_assert_true(preloader->enabled);
    g_mutex_unlock(&preloader->mutex);

    g_assert_cmpint(preloader_stop(preloader), ==, ERROR_NONE);
    preloader_destroy(preloader);
}

static void test_preloader_terminal_size_normalizes_task_dimensions(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    preloader_update_terminal_size(preloader, 132, 43);

    g_assert_cmpint(preloader_add_task(preloader, "sized.png", 1, 0, 0), ==, ERROR_NONE);
    PreloadTask *task = g_queue_peek_head(preloader->task_queue);
    g_assert_nonnull(task);
    g_assert_cmpint(task->target_width, ==, 132);
    g_assert_cmpint(task->target_height, ==, 43);

    preloader_destroy(preloader);
}

static void test_preloader_cache_cleanup_public_wrapper_enforces_limit(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    preloader->max_cache_size = 2;

    GString *first = g_string_new("first");
    GString *second = g_string_new("second");
    preloader_cache_add(preloader, "first.png", first, 7, 3, FALSE, 10, 5, (PreloadFileSignature){0});
    preloader_cache_add(preloader, "second.png", second, 7, 3, FALSE, 10, 5, (PreloadFileSignature){0});
    g_string_free(first, TRUE);
    g_string_free(second, TRUE);

    preloader->max_cache_size = 1;
    g_assert_cmpuint(g_hash_table_size(preloader->preload_cache), ==, 2);

    preloader_cache_cleanup(preloader);
    g_assert_cmpuint(g_hash_table_size(preloader->preload_cache), ==, 1);

    preloader_destroy(preloader);
}

static void test_preloader_cache_add_enforces_limit_after_insert(void) {
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    preloader->max_cache_size = 1;

    GString *first = g_string_new("first");
    GString *second = g_string_new("second");
    preloader_cache_add(preloader, "first.png", first, 7, 3, FALSE, 10, 5, (PreloadFileSignature){0});
    preloader_cache_add(preloader, "second.png", second, 7, 3, FALSE, 10, 5, (PreloadFileSignature){0});
    g_string_free(first, TRUE);
    g_string_free(second, TRUE);

    g_assert_cmpuint(g_hash_table_size(preloader->preload_cache), ==, 1);
    g_assert_null(preloader_get_cached_image(preloader, "first.png", 10, 5));

    GString *cached = preloader_get_cached_image(preloader, "second.png", 10, 5);
    g_assert_nonnull(cached);
    g_assert_cmpstr(cached->str, ==, "second");
    g_string_free(cached, TRUE);

    preloader_destroy(preloader);
}

static void test_preloader_has_pending_task_rejects_null_inputs(void) {
    g_assert_false(preloader_has_pending_task(NULL, "image.png", 10, 5));

    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    g_assert_false(preloader_has_pending_task(preloader, NULL, 10, 5));
    preloader_destroy(preloader);
}

static void test_preloader_queue_clear_wakes_waiter(void) {
    gint descriptors[2];
    g_assert_cmpint(pipe(descriptors), ==, 0);
    gint flags = fcntl(descriptors[0], F_GETFL);
    g_assert_cmpint(fcntl(descriptors[0], F_SETFL, flags | O_NONBLOCK), ==, 0);
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    preloader_set_wakeup_fd(preloader, descriptors[1]);
    g_assert_cmpint(preloader_add_task(preloader, "queued.png", 0, 10, 5), ==, ERROR_NONE);
    g_assert_cmpint(preloader_clear_queue(preloader), ==, ERROR_NONE);
    char byte;
    g_assert_cmpint(read(descriptors[0], &byte, 1), ==, 1);
    g_mutex_lock(&preloader->mutex);
    g_assert_cmpuint(g_queue_get_length(preloader->task_queue), ==, 0);
    g_mutex_unlock(&preloader->mutex);
    g_assert_false(preloader_has_pending_task(preloader, "queued.png", 10, 5));
    preloader_destroy(preloader);
    close(descriptors[0]);
    close(descriptors[1]);
}

static void test_preloader_completion_wakes_waiter(void) {
    gint descriptors[2];
    g_assert_cmpint(pipe(descriptors), ==, 0);
    gint flags = fcntl(descriptors[0], F_GETFL);
    g_assert_cmpint(fcntl(descriptors[0], F_SETFL, flags | O_NONBLOCK), ==, 0);
    ImagePreloader *preloader = preloader_create();
    g_assert_nonnull(preloader);
    preloader_set_wakeup_fd(preloader, descriptors[1]);
    g_assert_cmpint(preloader_add_task(preloader, "tests/fixtures/terminal-startup.png", 0, 10, 5),
                    ==, ERROR_NONE);
    g_assert_cmpint(preloader_start(preloader), ==, ERROR_NONE);
    struct pollfd wakeup = {.fd = descriptors[0], .events = POLLIN};
    g_assert_cmpint(poll(&wakeup, 1, 5000), ==, 1);
    g_assert_true(wakeup.revents & POLLIN);
    g_assert_false(
        preloader_has_pending_task(preloader, "tests/fixtures/terminal-startup.png", 10, 5));
    preloader_destroy(preloader);
    close(descriptors[0]);
    close(descriptors[1]);
}

static void test_cache_byte_budget(void) {
    ImagePreloader *p = preloader_create();
    GString *text = g_string_new("small");
    p->max_cache_bytes = 1024;
    PreloadFileSignature sig = {0};
    preloader_cache_add(p, "a", text, 1, 1, FALSE, 10, 5, sig);
    preloader_cache_add(p, "b", text, 1, 1, FALSE, 10, 5, sig);
    g_assert_cmpuint(g_hash_table_size(p->preload_cache), ==, 2);
    g_string_set_size(text, 950);
    memset(text->str, 'x', text->len);
    preloader_cache_add(p, "a", text, 1, 1, FALSE, 10, 5, sig);
    g_assert_null(preloader_get_cached_image(p, "b", 10, 5));
    g_string_set_size(text, 2048);
    preloader_cache_add(p, "large", text, 1, 1, FALSE, 10, 5, sig);
    g_assert_null(preloader_get_cached_image(p, "large", 10, 5));
    GString *cached = preloader_get_cached_image(p, "a", 10, 5);
    g_assert_nonnull(cached);
    g_assert_cmpuint(cached->len, ==, 950);
    g_string_free(cached, TRUE);
    g_string_free(text, TRUE);
    preloader_destroy(p);
}

static void test_cache_oversized_replacement(gconstpointer data) {
    ImagePreloader *p = preloader_create();
    p->max_cache_bytes = GPOINTER_TO_UINT(data);
    GString *text = g_string_new("small");
    PreloadFileSignature sig = {0};
    preloader_cache_add(p, "a", text, 1, 1, FALSE, 10, 5, sig);
    preloader_cache_add(p, "a", text, 1, 1, FALSE, 20, 10, sig);
    g_string_set_size(text, 750);
    memset(text->str, 'x', text->len);
    preloader_cache_add(p, "a", text, 1, 1, FALSE, 10, 5, sig);
    g_assert_null(preloader_get_cached_image(p, "a", 10, 5));
    g_assert_cmpuint(g_queue_get_length(p->lru_queue), ==, 1);
    GString *cached = preloader_get_cached_image(p, "a", 20, 10);
    g_assert_nonnull(cached);
    g_assert_cmpstr(cached->str, ==, "small");
    g_string_free(cached, TRUE);
    /* The caller can reuse a large buffer for a small render. */
    g_string_set_size(text, 5);
    preloader_cache_add(p, "a", text, 1, 1, FALSE, 10, 5, sig);
    cached = preloader_get_cached_image(p, "a", 10, 5);
    g_assert_nonnull(cached);
    g_assert_cmpstr(cached->str, ==, "xxxxx");
    g_string_free(cached, TRUE);
    g_string_free(text, TRUE);
    preloader_destroy(p);
}

static void test_cache_ref_survives_eviction(void) {
    ImagePreloader *p = preloader_create();
    p->max_cache_size = 2;
    PreloadFileSignature sig = {0};
    GString *text = g_string_new_len("a\0b", 3);
    const char *original = text->str;
    preloader_cache_take(p, "a", text, 7, 3, TRUE, 10, 5, sig);
    preloader_cache_take(p, "b", g_string_new("b"), 1, 1, FALSE, 10, 5, sig);
    gint width, height;
    gboolean graphics;
    GBytes *ref = preloader_ref_cached_image(p, "a", 10, 5, &width, &height, &graphics);
    g_assert_nonnull(ref);
    g_assert_true(original == g_bytes_get_data(ref, NULL));
    g_assert_cmpint(width, ==, 7);
    g_assert_cmpint(height, ==, 3);
    g_assert_true(graphics);
    preloader_cache_take(p, "c", g_string_new("c"), 1, 1, FALSE, 10, 5, sig);
    g_assert_null(preloader_get_cached_image(p, "b", 10, 5));
    preloader_cache_take(p, "d", g_string_new("d"), 1, 1, FALSE, 10, 5, sig);
    g_assert_null(preloader_get_cached_image(p, "a", 10, 5));
    g_assert_cmpmem(g_bytes_get_data(ref, NULL), g_bytes_get_size(ref), "a\0b", 3);
    preloader_cache_take(p, "a", g_string_new("replacement"), 1, 1, FALSE, 10, 5, sig);
    preloader_cache_clear(p);
    preloader_destroy(p);
    g_assert_cmpmem(g_bytes_get_data(ref, NULL), g_bytes_get_size(ref), "a\0b", 3);
    g_bytes_unref(ref);
}

void register_preloader_tests(void) {
    g_test_add_func("/preloader/cache/ref_survives_eviction", test_cache_ref_survives_eviction);
    g_test_add_data_func("/preloader/cache/oversized_replacement", GUINT_TO_POINTER(750), test_cache_oversized_replacement);
    g_test_add_data_func("/preloader/cache/oversized_allocation", GUINT_TO_POINTER(800), test_cache_oversized_replacement);
    g_test_add_func("/preloader/cache/byte_budget", test_cache_byte_budget);
    g_test_add_func("/preloader/has_pending_task/rejects_null_inputs",
                    test_preloader_has_pending_task_rejects_null_inputs);
    g_test_add_func("/preloader/queue_clear/wakes_waiter", test_preloader_queue_clear_wakes_waiter);
    g_test_add_func("/preloader/completion/wakes_waiter", test_preloader_completion_wakes_waiter);
    g_test_add_func("/preloader/get_cached_image/caller_owned_copy",
                    test_preloader_get_cached_image_returns_caller_owned_copy);
    g_test_add_func("/preloader/get_cached_image/miss_returns_null",
                    test_preloader_get_cached_image_miss_returns_null);
    g_test_add_func("/preloader/get_cached_image/invalidates_after_file_change",
                    test_preloader_get_cached_image_invalidates_after_file_change);
    g_test_add_func("/preloader/get_cached_render_info/returns_dimensions_and_graphics_mode",
                    test_preloader_get_cached_render_info_returns_dimensions_and_graphics_mode);
    g_test_add_func("/preloader/get_cached_render_info/text_without_reported_size_uses_terminal_width",
                    test_preloader_get_cached_render_info_uses_terminal_width_for_text_without_reported_size);
    g_test_add_func("/preloader/get_cached_render_info/graphics_without_reported_size_uses_fallback_size",
                    test_preloader_get_cached_render_info_uses_fallback_size_for_graphics_without_reported_size);
    g_test_add_func("/preloader/get_cached_render_info/empty_text_has_zero_height",
                    test_preloader_get_cached_render_info_empty_text_has_zero_height);
    g_test_add_func("/preloader/get_cached_render_info/miss_resets_graphics_mode",
                    test_preloader_get_cached_render_info_miss_resets_graphics_mode);
    g_test_add_func("/preloader/get_cached_render_info/miss_resets_dimensions",
                    test_preloader_get_cached_render_info_miss_resets_dimensions);
    g_test_add_func("/preloader/stop/clears_pending_tasks",
                    test_preloader_stop_clears_pending_tasks);
    g_test_add_func("/preloader/stop/concurrent_callers",
                    test_preloader_stop_is_safe_for_concurrent_callers);
    g_test_add_func("/preloader/stop/wakes_paused_worker",
                    test_preloader_stop_wakes_a_paused_worker);
    g_test_add_func("/preloader/start_stop/repeated_cycles",
                    test_preloader_start_stop_cycles_publish_consistent_state);
    g_test_add_func("/preloader/add_task/rejects_while_stopping",
                    test_preloader_add_task_rejects_work_while_stopping);
    g_test_add_func("/preloader/add_task/rejects_duplicate_target",
                    test_preloader_add_task_rejects_duplicate_target);
    g_test_add_func("/preloader/add_task/reports_queue_capacity",
                    test_preloader_add_task_reports_queue_capacity);
    g_test_add_func("/preloader/control/pause_resume_enable_disable",
                    test_preloader_pause_resume_and_enable_disable_publish_state);
    g_test_add_func("/preloader/terminal_size/normalizes_task_dimensions",
                    test_preloader_terminal_size_normalizes_task_dimensions);
    g_test_add_func("/preloader/cache_cleanup/public_wrapper_enforces_limit",
                    test_preloader_cache_cleanup_public_wrapper_enforces_limit);
    g_test_add_func("/preloader/cache_add/enforces_limit_after_insert",
                    test_preloader_cache_add_enforces_limit_after_insert);
}
