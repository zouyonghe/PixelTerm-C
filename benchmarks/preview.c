#include <gio/gio.h>
#include <glib/gstdio.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "app_preview.h"
#include "app_preview_render_internal.h"
#include "app_preview_shared_internal.h"
#include "preloader.h"
#include "terminal_output.h"

static gboolean copy_clips(GPtrArray *files, const char *directory, const char *sample,
                           gint count) {
    g_autoptr(GFile) source = g_file_new_for_path(sample);
    for (gint i = 0; i < count; i++) {
        gchar *path = g_strdup_printf("%s/clip%d.mp4", directory, i);
        g_ptr_array_add(files, path);
        g_autoptr(GFile) dest = g_file_new_for_path(path);
        g_autoptr(GError) error = NULL;
        if (!g_file_copy(source, dest, G_FILE_COPY_NONE, NULL, NULL, NULL, &error)) {
            g_printerr("preview: %s\n", error->message);
            return FALSE;
        }
    }
    return TRUE;
}
static void remove_clips(GPtrArray *files, const char *directory) {
    for (guint i = 0; i < files->len; i++)
        g_remove(g_ptr_array_index(files, i));
    g_rmdir(directory);
}

static gboolean draw_page(PixelTermApp *app, GridRenderContext *grid, GString *output,
                          guint cells) {
    g_string_truncate(output, 0);
    ImageRenderer *renderer =
        app_create_grid_renderer(app, grid->content_width, grid->content_height, NULL);
    if (!renderer)
        return FALSE;
    app_preview_render_cells(grid, app, renderer, grid->layout->start_row * grid->layout->cols);
    renderer_destroy(renderer);
    return terminal_output_flush_frame() && app->preloader->preview_pending &&
           app->preloader->preview_pending->len == cells && strstr(output->str, "...");
}

static gboolean run_preview(PixelTermApp *app, gint fd, gboolean flip, GString *output) {
    ImagePreloader *p = app->preloader;
    PreviewLayout layout = preview_layout_new(app->term_width, app->term_height, 0, 0,
                                              app->preview.zoom, app->total_images);
    GridRenderContext grid = {&layout, layout.cell_width - 2, layout.cell_height - 2, 0};
    guint cells = flip ? app->total_images / 2 : app->total_images;
    guint stale_queued = 0;
    if (flip) {
        if (!draw_page(app, &grid, output, cells))
            return FALSE;
        g_mutex_lock(&p->mutex);
        stale_queued = g_queue_get_length(p->task_queue);
        g_mutex_unlock(&p->mutex);
        if (!stale_queued)
            return FALSE;
        // Leave the old work in place for the real page-change path to handle.
        app->preview.scroll = layout.visible_rows;
        preview_layout_scroll_to(&layout, app->preview.scroll);
        app->preview.selected = grid.selected_index = layout.start_row * layout.cols;
    }

    gint64 start = g_get_monotonic_time();
    if (!draw_page(app, &grid, output, cells))
        return FALSE;
    gint64 first = g_get_monotonic_time() - start;
    gint64 first_render = 0;
    guint redraws = 0;
    while (p->preview_pending->len) {
        struct pollfd wake = {.fd = fd, .events = POLLIN};
        char bytes[64];
        if (poll(&wake, 1, 5000) != 1 || read(fd, bytes, sizeof(bytes)) <= 0) {
            g_printerr("preview: wakeup failed or timed out (%u pending)\n",
                       p->preview_pending->len);
            return FALSE;
        }
        guint before = p->preview_pending->len;
        g_string_truncate(output, 0);
        app_process_preview_completions(app);
        if (!terminal_output_flush_frame())
            return FALSE;
        if (app->needs_redraw || strstr(output->str, "VIDEO") || strstr(output->str, "..."))
            return FALSE;
        if (p->preview_pending->len < before) {
            if (!output->len)
                return FALSE;
            if (!redraws++)
                first_render = g_get_monotonic_time() - start;
        }
    }
    gint64 total = g_get_monotonic_time() - start;

    // A drained pending list alone can also mean that the layout was discarded.
    guint stale_done = 0;
    for (guint i = 0; i < app->image_files->len; i++) {
        const char *path = g_ptr_array_index(app->image_files, i);
        g_autoptr(GBytes) data = preloader_ref_cached_image(p, path, grid.content_width,
                                                            grid.content_height, NULL, NULL, NULL);
        if (flip && i < cells)
            stale_done += data != NULL;
        else if (!data || !g_bytes_get_size(data)) {
            g_printerr("preview: missing thumbnail for %s\n", path);
            return FALSE;
        }
    }
    printf("ms=%.3f first_ms=%.3f first_render_ms=%.3f cells=%u redraws=%u "
           "stale_queued=%u stale_done=%u\n",
           total / 1000.0, first / 1000.0, first_render / 1000.0, cells, redraws, stale_queued,
           stale_done);
    return TRUE;
}

int main(int argc, char **argv) {
    if (argc != 3 || (strcmp(argv[1], "grid") && strcmp(argv[1], "flip")) ||
        !g_path_is_absolute(argv[2])) {
        g_printerr("usage: preview grid|flip /absolute/path/to/sample.mp4\n");
        return 2;
    }
    alarm(30);  // Also bound synchronous decoding and worker shutdown.
    gboolean flip = !strcmp(argv[1], "flip");
    g_autoptr(GError) error = NULL;
    g_autofree gchar *directory = g_dir_make_tmp("pixelterm-preview-XXXXXX", &error);
    if (!directory) {
        g_printerr("preview: %s\n", error->message);
        return 1;
    }
    g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
    if (!copy_clips(files, directory, argv[2], flip ? 40 : 16)) {
        remove_clips(files, directory);
        return 1;
    }
    gint fds[2];
    if (pipe(fds) != 0) {
        perror("preview: pipe");
        remove_clips(files, directory);
        return 1;
    }
    PixelTermApp app = {.mode = APP_MODE_PREVIEW,
                        .render_profile = render_profile_default(),
                        .preloader = preloader_create(),
                        .preload_enabled = TRUE,
                        .image_files = files,
                        .total_images = files->len,
                        .term_width = 120,
                        .term_height = 80,
                        .ui_text_hidden = TRUE};
    app.preview.zoom = 30;
    g_autoptr(GString) output = g_string_new(NULL);
    TerminalSink sink = terminal_sink_gstring(output);
    terminal_output_set_sink(&sink);
    preloader_set_wakeup_fd(app.preloader, fds[1]);
    gboolean ok =
        preloader_start(app.preloader) == ERROR_NONE && run_preview(&app, fds[0], flip, output);
    preloader_destroy(app.preloader);
    terminal_output_set_sink(NULL);
    close(fds[0]);
    close(fds[1]);
    if (!ok)
        g_printerr("preview: %s rendering failed\n", argv[1]);
    remove_clips(files, directory);
    return ok ? 0 : 1;
}
