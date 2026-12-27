#include <glib.h>
#include <glib/gstdio.h>
#include <unistd.h>

#include "browser.h"

static void remove_dir_tree(gpointer data) {
    gchar *dir = data;
    if (!dir) {
        return;
    }

    GDir *handle = g_dir_open(dir, 0, NULL);
    if (handle) {
        const gchar *name = NULL;
        while ((name = g_dir_read_name(handle)) != NULL) {
            gchar *path = g_build_filename(dir, name, NULL);
            g_remove(path);
            g_free(path);
        }
        g_dir_close(handle);
    }

    g_rmdir(dir);
    g_free(dir);
}

static gchar *create_temp_dir(void) {
    gchar *template = g_build_filename(g_get_tmp_dir(), "pixelterm-browser-XXXXXX", NULL);
    gchar *dir = g_mkdtemp(template);
    if (!dir) {
        g_free(template);
        g_error("Failed to create temp directory");
    }
    g_test_queue_destroy(remove_dir_tree, dir);
    return dir;
}

static gchar *write_file_in_dir(const gchar *dir, const gchar *name, const guint8 *data, gsize len) {
    gchar *path = g_build_filename(dir, name, NULL);
    const gchar *contents = (len == 0 && data == NULL) ? "" : (const gchar *)data;
    GError *error = NULL;
    if (!g_file_set_contents(path, contents, (gssize)len, &error)) {
        g_error("Failed to write file: %s", error ? error->message : "unknown error");
    }
    if (error) {
        g_error_free(error);
    }
    return path;
}

static void test_browser_scan_directory_filters_and_sorts(void) {
    static const guint8 k_jpeg[] = {0xFF, 0xD8, 0xFF, 0x00};
    static const guint8 k_png[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    static const guint8 k_invalid[] = {0x00, 0x01, 0x02, 0x03};

    gchar *dir = create_temp_dir();
    gchar *a_jpg = write_file_in_dir(dir, "C.jpg", k_jpeg, sizeof(k_jpeg));
    gchar *b_png = write_file_in_dir(dir, "b.png", k_png, sizeof(k_png));
    gchar *noext = write_file_in_dir(dir, "noext", k_png, sizeof(k_png));
    gchar *c_png = write_file_in_dir(dir, "c.png", k_invalid, sizeof(k_invalid));
    gchar *note_txt = write_file_in_dir(dir, "note.txt", (const guint8 *)"text", 4);
    gchar *link_png = g_build_filename(dir, "link.png", NULL);
    gchar *link_dir = g_build_filename(dir, "directory.mp4", NULL);
    gchar *broken = g_build_filename(dir, "broken.mp4", NULL);
    g_assert_cmpint(symlink(".", link_dir), ==, 0);
    g_assert_cmpint(symlink("missing", broken), ==, 0);

    FileBrowser *browser = browser_create();
    g_assert_nonnull(browser);
    g_assert_cmpint(browser_scan_directory(browser, dir), ==, ERROR_NONE);
    g_assert_cmpint(browser_get_total_files(browser), ==, 3);

    GPtrArray *files = browser_get_all_files(browser);
    g_assert_nonnull(files);
    g_assert_cmpuint(files->len, ==, 3);

    gchar *first = g_path_get_basename(g_ptr_array_index(files, 0));
    gchar *second = g_path_get_basename(g_ptr_array_index(files, 1));
    gchar *third = g_path_get_basename(g_ptr_array_index(files, 2));

    g_assert_cmpstr(first, ==, "b.png");
    g_assert_cmpstr(second, ==, "C.jpg");
    g_assert_cmpstr(third, ==, "noext");

    g_free(first);
    g_free(second);
    g_free(third);

    g_assert_cmpstr(browser_get_directory(browser), ==, dir);
    g_assert_cmpstr(browser_get_current_file(browser), ==, b_png);
    g_assert_cmpint(symlink("b.png", link_png), ==, 0);
    g_assert_cmpint(browser_scan_directory(browser, dir), ==, ERROR_NONE);
    g_assert_cmpint(browser_get_total_files(browser), ==, 4);
    g_assert_cmpint(browser_goto_filename(browser, "link.png"), ==, ERROR_NONE);
    g_assert_false(is_valid_media_file(link_dir));

    browser_destroy(browser);
    g_free(a_jpg);
    g_free(b_png);
    g_free(noext);
    g_free(c_png);
    g_free(note_txt);
    g_free(link_png);
    g_free(link_dir);
    g_free(broken);
}

static void test_browser_navigation_and_delete(void) {
    static const guint8 k_jpeg[] = {0xFF, 0xD8, 0xFF, 0x00};

    gchar *dir = create_temp_dir();
    gchar *a_jpg = write_file_in_dir(dir, "a.jpg", k_jpeg, sizeof(k_jpeg));
    gchar *b_jpg = write_file_in_dir(dir, "b.jpg", k_jpeg, sizeof(k_jpeg));

    FileBrowser *browser = browser_create();
    g_assert_nonnull(browser);
    g_assert_cmpint(browser_scan_directory(browser, dir), ==, ERROR_NONE);
    g_assert_cmpint(browser_get_total_files(browser), ==, 2);

    g_assert_true(browser_is_at_first(browser));
    g_assert_cmpint(browser_next_file(browser), ==, ERROR_NONE);
    g_assert_true(browser_is_at_last(browser));
    g_assert_cmpint(browser_next_file(browser), ==, ERROR_INVALID_IMAGE);

    g_assert_cmpint(browser_previous_file(browser), ==, ERROR_NONE);
    g_assert_true(browser_is_at_first(browser));

    g_assert_cmpint(browser_goto_index(browser, 1), ==, ERROR_NONE);
    g_assert_true(browser_is_at_last(browser));
    g_assert_cmpint(browser_goto_index(browser, -1), ==, ERROR_INVALID_IMAGE);
    g_assert_cmpint(browser_goto_index(browser, 2), ==, ERROR_INVALID_IMAGE);

    g_assert_cmpint(browser_goto_filename(browser, "a.jpg"), ==, ERROR_NONE);
    g_assert_true(browser_is_at_first(browser));

    g_assert_cmpint(browser_goto_filename(browser, "b.jpg"), ==, ERROR_NONE);
    g_assert_cmpint(browser_delete_current_file(browser), ==, ERROR_NONE);
    g_assert_cmpint(browser_get_total_files(browser), ==, 1);
    g_assert_false(file_exists(b_jpg));
    g_assert_cmpstr(browser_get_current_file(browser), ==, a_jpg);

    browser_destroy(browser);
    g_free(a_jpg);
    g_free(b_jpg);
}

static void test_browser_delete_preserves_order(void) {
    static const guint8 jpeg[] = {0xff, 0xd8, 0xff, 0x00};
    gchar *dir = create_temp_dir();
    gchar *a = write_file_in_dir(dir, "a.jpg", jpeg, sizeof(jpeg));
    gchar *b = write_file_in_dir(dir, "b.jpg", jpeg, sizeof(jpeg));
    gchar *c = write_file_in_dir(dir, "c.jpg", jpeg, sizeof(jpeg));
    gchar *d = write_file_in_dir(dir, "d.jpg", jpeg, sizeof(jpeg));
    FileBrowser *browser = browser_create();
    g_assert_cmpint(browser_scan_directory(browser, dir), ==, ERROR_NONE);
    g_assert_cmpint(browser_goto_index(browser, 1), ==, ERROR_NONE);
    g_assert_cmpint(browser_delete_current_file(browser), ==, ERROR_NONE);
    g_assert_false(file_exists(b));
    g_assert_cmpstr(browser_get_current_file(browser), ==, a);
    g_assert_cmpint(browser_delete_current_file(browser), ==, ERROR_NONE);
    g_assert_cmpstr(browser_get_current_file(browser), ==, c);
    g_assert_cmpint(browser_next_file(browser), ==, ERROR_NONE);
    g_assert_cmpstr(browser_get_current_file(browser), ==, d);
    g_assert_cmpint(browser_delete_current_file(browser), ==, ERROR_NONE);
    g_assert_cmpstr(browser_get_current_file(browser), ==, c);
    g_assert_cmpint(browser_delete_current_file(browser), ==, ERROR_NONE);
    g_assert_cmpint(browser_get_total_files(browser), ==, 0);
    g_assert_cmpint(browser_get_current_index(browser), ==, -1);
    g_assert_null(browser_get_current_file(browser));
    browser_destroy(browser);
    g_free(a);
    g_free(b);
    g_free(c);
    g_free(d);
}

static void test_browser_reset(void) {
    static const guint8 k_png[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

    gchar *dir = create_temp_dir();
    gchar *a_png = write_file_in_dir(dir, "a.png", k_png, sizeof(k_png));
    gchar *b_png = write_file_in_dir(dir, "b.png", k_png, sizeof(k_png));

    FileBrowser *browser = browser_create();
    g_assert_nonnull(browser);
    g_assert_cmpint(browser_scan_directory(browser, dir), ==, ERROR_NONE);

    g_assert_cmpint(browser_goto_index(browser, 1), ==, ERROR_NONE);
    g_assert_cmpint(browser_get_current_index(browser), ==, 1);

    browser_reset(browser);
    g_assert_cmpint(browser_get_current_index(browser), ==, 0);

    browser_destroy(browser);
    g_free(a_png);
    g_free(b_png);
}

static void test_browser_rescan_current_directory(void) {
    static const guint8 jpeg[] = {0xFF, 0xD8, 0xFF, 0x00};
    gchar *dir = create_temp_dir();
    gchar *path = write_file_in_dir(dir, "a.jpg", jpeg, sizeof(jpeg));
    FileBrowser *browser = browser_create();
    g_assert_cmpint(browser_scan_directory(browser, dir), ==, ERROR_NONE);

    GPtrArray *first = g_ptr_array_ref(browser_get_all_files(browser));
    g_assert_cmpint(browser_scan_directory(browser, browser_get_directory(browser)), ==, ERROR_NONE);
    g_assert_cmpstr(browser_get_directory(browser), ==, dir);
    g_assert_cmpstr(browser_get_current_file(browser), ==, path);
    g_assert_cmpint(browser_get_total_files(browser), ==, 1);

    GPtrArray *second = g_ptr_array_ref(browser_get_all_files(browser));
    browser_destroy(browser);
    g_assert_cmpuint(first->len, ==, 1);
    g_assert_cmpuint(second->len, ==, 1);
    g_assert_cmpstr(first->pdata[0], ==, path);
    g_assert_cmpstr(second->pdata[0], ==, path);
    g_ptr_array_unref(first);
    g_ptr_array_unref(second);
    g_free(path);
}

static void test_browser_failed_scan_preserves_selection(void) {
    static const guint8 jpeg[] = {0xFF, 0xD8, 0xFF, 0x00};
    gchar *dir = create_temp_dir();
    gchar *restricted = create_temp_dir();
    gchar *first = write_file_in_dir(dir, "a.jpg", jpeg, sizeof(jpeg));
    gchar *second = write_file_in_dir(dir, "b.jpg", jpeg, sizeof(jpeg));
    FileBrowser *browser = browser_create();
    g_assert_cmpint(browser_scan_directory(browser, dir), ==, ERROR_NONE);
    g_assert_cmpint(browser_goto_index(browser, 1), ==, ERROR_NONE);

    g_assert_cmpint(g_chmod(restricted, 0000), ==, 0);
    GDir *probe = g_dir_open(restricted, 0, NULL);
    if (probe) {
        g_dir_close(probe);
        g_test_skip("Current user can open a directory without read permissions");
    } else {
        ErrorCode error = browser_scan_directory(browser, restricted);
        g_assert_cmpint(g_chmod(restricted, 0700), ==, 0);
        g_assert_cmpint(error, ==, ERROR_FILE_NOT_FOUND);
        g_assert_cmpstr(browser_get_directory(browser), ==, dir);
        g_assert_cmpstr(browser_get_current_file(browser), ==, second);
        g_assert_cmpint(browser_get_current_index(browser), ==, 1);
        g_assert_cmpint(browser_get_total_files(browser), ==, 2);
    }
    if (probe) g_assert_cmpint(g_chmod(restricted, 0700), ==, 0);

    browser_destroy(browser);
    g_free(first);
    g_free(second);
}

static void test_browser_scan_preserves_unknown_ext_video_and_skips_non_media(void) {
    static const guint8 k_mp4[] = {0x00, 0x00, 0x00, 0x00, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm'};

    gchar *dir = create_temp_dir();
    gchar *video_dat = write_file_in_dir(dir, "clip.dat", k_mp4, sizeof(k_mp4));
    gchar *note_txt = write_file_in_dir(dir, "note.txt", k_mp4, sizeof(k_mp4));
    gchar *book_pdf = write_file_in_dir(dir, "book.pdf", k_mp4, sizeof(k_mp4));
    gchar *audio_m4a = write_file_in_dir(dir, "track.m4a", k_mp4, sizeof(k_mp4));

    FileBrowser *browser = browser_create();
    g_assert_nonnull(browser);
    g_assert_cmpint(browser_scan_directory(browser, dir), ==, ERROR_NONE);
    g_assert_cmpint(browser_get_total_files(browser), ==, 1);
    g_assert_cmpstr(browser_get_current_file(browser), ==, video_dat);

    browser_destroy(browser);
    g_free(video_dat);
    g_free(note_txt);
    g_free(book_pdf);
    g_free(audio_m4a);
}

void register_browser_tests(void) {
    g_test_add_func("/browser/scan/filters_and_sorts", test_browser_scan_directory_filters_and_sorts);
    g_test_add_func("/browser/scan/unknown_ext_video_and_non_media",
                    test_browser_scan_preserves_unknown_ext_video_and_skips_non_media);
    g_test_add_func("/browser/scan/current_directory", test_browser_rescan_current_directory);
    g_test_add_func("/browser/scan/failure_preserves_selection", test_browser_failed_scan_preserves_selection);
    g_test_add_func("/browser/navigation_and_delete", test_browser_navigation_and_delete);
    g_test_add_func("/browser/delete_preserves_order", test_browser_delete_preserves_order);
    g_test_add_func("/browser/reset", test_browser_reset);
}
