#include <unistd.h>

#include "app.h"

/* 32 pages of vector art, shared stream, no external fonts or files. */
static gchar *fixture(void) {
    GString *pdf = g_string_new("%PDF-1.4\n");
    GString *art = g_string_new(NULL);
    for (int i = 0; i < 2400; ++i)
        g_string_append_printf(art, "0.%d g %d %d 8 5 re f\n", i % 9, i * 73 % 600, i * 19 % 790);
    gsize offsets[36];
    offsets[1] = pdf->len;
    g_string_append(pdf, "1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n");
    offsets[2] = pdf->len;
    g_string_append(pdf, "2 0 obj << /Type /Pages /Count 32 /Kids [");
    for (int i = 4; i <= 35; ++i)
        g_string_append_printf(pdf, "%d 0 R ", i);
    g_string_append(pdf, "] >> endobj\n");
    offsets[3] = pdf->len;
    g_string_append_printf(pdf, "3 0 obj << /Length %zu >> stream\n%sendstream\nendobj\n", art->len,
                           art->str);
    g_string_free(art, TRUE);
    for (int i = 4; i <= 35; ++i) {
        offsets[i] = pdf->len;
        g_string_append_printf(pdf,
                               "%d 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
                               "/Resources << >> /Contents 3 0 R >> endobj\n",
                               i);
    }
    gsize xref = pdf->len;
    g_string_append(pdf, "xref\n0 36\n0000000000 65535 f \n");
    for (int i = 1; i <= 35; ++i)
        g_string_append_printf(pdf, "%010zu 00000 n \n", offsets[i]);
    g_string_append_printf(pdf, "trailer << /Root 1 0 R /Size 36 >>\nstartxref\n%zu\n%%%%EOF\n",
                           xref);
    gchar *path = NULL;
    int fd = g_file_open_tmp("book-XXXXXX.pdf", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, pdf->str, pdf->len, NULL));
    g_string_free(pdf, TRUE);
    return path;
}

int main(void) {
    gchar *path = fixture();
    for (int mode = 0; mode < 4; ++mode) {
        PixelTermApp app = {.ui_text_hidden = TRUE, .render_profile = render_profile_default()};
        app.render_profile.protocol = RENDER_PROTOCOL_TEXT;
        g_assert_cmpint(app_open_book(&app, path), ==, ERROR_NONE);
        app.mode = mode ? APP_MODE_BOOK : APP_MODE_BOOK_PREVIEW;
        app.term_width = mode == 3 ? 160 : 80;
        app.term_height = 30;
        app.book.preview_zoom = 12;
        g_assert_cmpint(app_book_use_double_page(&app), ==, mode == 3);
        gint64 total = 0;
        for (int i = 0; i <= 15; ++i) {
            app.book.page = mode == 3 ? 2 * i : mode == 2 ? i : mode == 1 ? 31 - i : 0;
            app.book.preview_selected = i % 2;
            if (mode >= 1)
                g_usleep(30000);
            gint64 start = g_get_monotonic_time();
            ErrorCode result = mode ? app_render_book_page(&app) : app_render_book_preview(&app);
            if (i)
                total += g_get_monotonic_time() - start;
            g_assert_cmpint(result, ==, ERROR_NONE);
        }
        g_printerr("%s %.3f ms/frame\n",
                   ((const char *[]){"grid", "reverse", "single", "spread"})[mode],
                   total / 15000.0);
        app_close_book(&app);
        g_free(app.current_directory);
    }
    unlink(path);
    g_free(path);
    return 0;
}
