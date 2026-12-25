#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "preloader.h"

enum { SMALL_FILES = 24, SMALL_BYTES = 8192, LARGE_BYTES = 2 * 1024 * 1024 };
static const char fixture[] = "stable-preview-fixture";

static gboolean hit(ImagePreloader *cache, const char *path, gboolean copy, int index, gsize size) {
    if (copy) {
        GString *value = preloader_get_cached_image(cache, path, 80, 24);
        if (!value)
            return FALSE;
        gboolean ok = value->len == size && value->str[0] == 'A' + index;
        g_string_free(value, TRUE);
        return ok;
    }

    GBytes *value = preloader_ref_cached_image(cache, path, 80, 24, NULL, NULL, NULL);
    if (!value)
        return FALSE;
    gsize len;
    const char *data = g_bytes_get_data(value, &len);
    gboolean ok = len == size && data[0] == 'A' + index;
    g_bytes_unref(value);
    return ok;
}

int main(int argc, char **argv) {
    const char *name = argc == 2 ? argv[1] : "";
    gboolean stat_only = strcmp(name, "stat") == 0;
    gboolean large = strcmp(name, "large-ref") == 0 || strcmp(name, "large-copy") == 0;
    if (!stat_only && !large && strcmp(name, "small-ref") && strcmp(name, "small-copy")) {
        fprintf(stderr, "usage: cache stat|small-ref|small-copy|large-ref|large-copy\n");
        return 2;
    }

    gboolean copy = g_str_has_suffix(name, "-copy");
    int files = large ? 1 : SMALL_FILES;
    int calls = large ? 500 : 40000;
    gsize size = large ? LARGE_BYTES : SMALL_BYTES;
    char paths[SMALL_FILES][sizeof "cache-XXXXXX"];
    ImagePreloader *cache = preloader_create();
    int created = 0;
    int status = 1;
    gint64 elapsed = 0;
    if (!cache)
        return 1;

    for (int i = 0; i < files; i++) {
        strcpy(paths[i], "cache-XXXXXX");
        int fd = g_mkstemp(paths[i]);
        if (fd < 0)
            goto cleanup;
        created++;
        ssize_t written = write(fd, fixture, sizeof fixture - 1);
        if (close(fd) != 0 || written != sizeof fixture - 1)
            goto cleanup;
        PreloadFileSignature sig = preload_file_signature(paths[i]);
        if (!sig.valid || sig.size != sizeof fixture - 1)
            goto cleanup;
        if (stat_only)
            continue;

        GString *payload = g_string_sized_new(size);
        g_string_set_size(payload, size);
        memset(payload->str, 'A' + i, size);
        preloader_cache_take(cache, paths[i], payload, 80, 24, FALSE, 80, 24, sig);
        if (!hit(cache, paths[i], copy, i, size))
            goto cleanup;
    }

    gint64 start = g_get_monotonic_time();
    for (int i = 0; i < calls; i++) {
        int n = i % files;
        if (stat_only) {
            PreloadFileSignature sig = preload_file_signature(paths[n]);
            if (!sig.valid || sig.size != sizeof fixture - 1)
                goto cleanup;
        } else if (!hit(cache, paths[n], copy, n, size)) {
            goto cleanup;
        }
    }
    elapsed = g_get_monotonic_time() - start;
    status = elapsed <= 0;

cleanup:
    preloader_destroy(cache);
    for (int i = 0; i < created; i++) {
        if (remove(paths[i]) != 0)
            status = 1;
    }
    if (status) {
        fprintf(stderr, "cache %s: fixture, lookup or cleanup failed\n", name);
        return 1;
    }
    printf("ms=%.3f calls=%d files=%d payload_bytes=%zu\n", elapsed / 1000.0, calls, files,
           stat_only ? 0 : size);
    return 0;
}
