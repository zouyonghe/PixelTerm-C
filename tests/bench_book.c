#include <fcntl.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "app.h"
#include "terminal_output.h"

static gssize discard_write(gpointer data, const char *bytes, gsize length) {
    (void)data;
    (void)bytes;
    return (gssize)length;
}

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
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    g_assert_cmpint(master, >=, 0);
    g_assert_cmpint(grantpt(master), ==, 0);
    g_assert_cmpint(unlockpt(master), ==, 0);
    const char *slave_name = ptsname(master);
    g_assert_nonnull(slave_name);
    int slave = open(slave_name, O_RDWR | O_NOCTTY);
    g_assert_cmpint(slave, >=, 0);
    struct winsize ws = {.ws_col = 80, .ws_row = 30};
    g_assert_cmpint(ioctl(slave, TIOCSWINSZ, &ws), ==, 0);
    g_assert_cmpint(dup2(slave, STDOUT_FILENO), ==, STDOUT_FILENO);
    close(slave);
    TerminalSink sink = {.write = discard_write};
    terminal_output_set_sink(&sink);

    gchar *path = fixture();
    const char *names[] = {
        "grid",        "reverse",      "single",    "spread",           "fast-single",
        "fast-spread", "fast-reverse", "fast-skip", "fast-skip-spread", "horizontal"};
    for (guint mode = 0; mode < G_N_ELEMENTS(names); ++mode) {
        gboolean spread = mode == 3 || mode == 5 || mode == 8 || mode == 9;
        PixelTermApp app = {.ui_text_hidden = TRUE, .render_profile = render_profile_default()};
        app.render_profile.protocol = RENDER_PROTOCOL_TEXT;
        g_assert_cmpint(app_open_book(&app, path), ==, ERROR_NONE);
        app.mode = mode ? APP_MODE_BOOK : APP_MODE_BOOK_PREVIEW;
        app.term_width = spread ? 160 : 80;
        app.term_height = 30;
        app.book.preview_zoom = 12;
        g_assert_cmpint(app_book_use_double_page(&app), ==, spread);
        gint64 total = 0;
        int turns = mode == 8 ? 7 : 15;
        for (int i = 0; i <= turns; ++i) {
            app.book.page = i * (spread ? 2 : 1) * (mode >= 7 ? 2 : 1);
            if (mode == 9)
                app.book.page = 30 - i;
            if (mode == 1 || mode == 6)
                app.book.page = 31 - i;
            if (!mode)
                app.book.page = 0;
            app.book.preview_selected = i % 2;
            if ((mode >= 1 && mode <= 3) || mode == 9)
                g_usleep(30000);
            gint64 start = g_get_monotonic_time();
            ErrorCode result = mode ? app_render_book_page(&app) : app_render_book_preview(&app);
            if (i)
                total += g_get_monotonic_time() - start;
            g_assert_cmpint(result, ==, ERROR_NONE);
            if (!mode) {
                g_assert_cmpint(app.term_width, ==, 80);
                g_assert_cmpint(app.term_height, ==, 30);
            }
        }
        g_printerr("%s %.3f ms/frame\n", names[mode], total / (turns * 1000.0));
        app_close_book(&app);
        g_free(app.current_directory);
    }
    terminal_output_set_sink(NULL);
    close(master);
    unlink(path);
    g_free(path);
    return 0;
}
