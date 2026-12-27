#include <stdio.h>
#include <string.h>

#include "app.h"
#include "text_utils.h"

enum { COUNT = 10000 };

int main(int argc, char **argv) {
    PixelTermApp app = {0};
    gint64 start;
    if (argc == 2) {
        start = g_get_monotonic_time();
        g_assert_cmpint(app_load_directory(&app, argv[1]), ==, ERROR_NONE);
    } else {
        app.image_files = g_ptr_array_new_with_free_func(g_free);
        for (int i = 0; i < COUNT; i++) {
            g_ptr_array_add(app.image_files,
                            g_strdup_printf("photos/Frame%d.png", i * 7919 % COUNT));
        }
        start = g_get_monotonic_time();
        g_ptr_array_sort(app.image_files, compare_path_basenames_aabb);
    }
    gint64 elapsed = g_get_monotonic_time() - start;
    g_assert_cmpuint(app.image_files->len, ==, COUNT);
    for (guint i = 1; i < COUNT; i++) {
        const char *a = strrchr(app.image_files->pdata[i - 1], '/');
        const char *b = strrchr(app.image_files->pdata[i], '/');
        g_assert_cmpstr(a, <, b);
    }
    printf("%" G_GINT64_FORMAT "\n", elapsed);
    g_ptr_array_unref(app.image_files);
    g_free(app.current_directory);
    return 0;
}
