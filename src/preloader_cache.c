#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif

#include "preloader_cache_internal.h"
#include "renderer.h"

typedef struct {
    gchar *filepath;
    gint target_width;
    gint target_height;
    PreloadFileSignature signature;
} PreloadCacheKey;

PreloadFileSignature preload_file_signature(const char *filepath) {
    PreloadFileSignature signature = {0};
    struct stat st;
    if (filepath && stat(filepath, &st) == 0) {
        signature.valid = TRUE;
#if defined(__APPLE__)
        signature.modified_nsec = (guint32)st.st_mtimespec.tv_nsec;
        signature.changed_nsec = (guint32)st.st_ctimespec.tv_nsec;
#else
        signature.modified_nsec = (guint32)st.st_mtim.tv_nsec;
        signature.changed_nsec = (guint32)st.st_ctim.tv_nsec;
#endif
        signature.size = (guint64)st.st_size;
        signature.modified = (guint64)st.st_mtime;
        signature.changed = (guint64)st.st_ctime;
        signature.device = (guint64)st.st_dev;
        signature.inode = (guint64)st.st_ino;
    }
    return signature;
}

static guint preload_signature_hash(guint hash, guint64 value) {
    return hash * 31 + (guint)value + (guint)(value >> 32);
}

static gboolean preload_signature_equal(const PreloadFileSignature *a,
                                        const PreloadFileSignature *b) {
    return a->valid == b->valid && a->size == b->size && a->modified == b->modified &&
           a->modified_nsec == b->modified_nsec && a->device == b->device &&
           a->inode == b->inode && a->changed == b->changed && a->changed_nsec == b->changed_nsec;
}

static guint preload_cache_key_hash(gconstpointer data) {
    const PreloadCacheKey *key = (const PreloadCacheKey*)data;
    guint hash = g_str_hash(key->filepath);
    hash = hash * 31 + (guint)key->target_width;
    hash = hash * 31 + (guint)key->target_height;
    hash = hash * 31 + key->signature.valid;
    hash = preload_signature_hash(hash, key->signature.size);
    hash = preload_signature_hash(hash, key->signature.modified);
    hash = hash * 31 + key->signature.modified_nsec;
    hash = preload_signature_hash(hash, key->signature.device);
    hash = preload_signature_hash(hash, key->signature.inode);
    return hash;
}

static gboolean preload_cache_key_equal(gconstpointer a, gconstpointer b) {
    const PreloadCacheKey *ka = (const PreloadCacheKey*)a;
    const PreloadCacheKey *kb = (const PreloadCacheKey*)b;
    return ka->target_width == kb->target_width &&
           ka->target_height == kb->target_height &&
           g_strcmp0(ka->filepath, kb->filepath) == 0 &&
           preload_signature_equal(&ka->signature, &kb->signature);
}

static void preload_cache_key_destroy(gpointer data) {
    PreloadCacheKey *key = (PreloadCacheKey*)data;
    if (key) {
        g_free(key->filepath);
        g_free(key);
    }
}

static PreloadCacheKey* preload_cache_key_new(const char *filepath,
                                              gint width,
                                              gint height,
                                              PreloadFileSignature signature) {
    PreloadCacheKey *key = g_new0(PreloadCacheKey, 1);
    if (!key) {
        return NULL;
    }
    key->filepath = g_strdup(filepath);
    key->target_width = width;
    key->target_height = height;
    key->signature = signature;
    return key;
}

static void preloader_cache_cleanup_locked(ImagePreloader *preloader) {
    // The queue is short; compute the retained MRU prefix without a second ledger.
    gsize remaining = preloader->max_cache_bytes;
    gint keep = 0;
    for (GList *link = preloader->lru_queue->head; link; link = link->next) {
        CachedImageData *data = g_hash_table_lookup(preloader->preload_cache, link->data);
        if (keep >= preloader->max_cache_size || data->rendered->allocated_len > remaining) break;
        remaining -= data->rendered->allocated_len;
        keep++;
    }
    while (preloader->lru_queue->length > (guint)keep) {
        g_hash_table_remove(preloader->preload_cache, g_queue_pop_tail(preloader->lru_queue));
    }
}

void preloader_normalize_dims(ImagePreloader *preloader, gint *width, gint *height) {
    if (!preloader || !width || !height) {
        return;
    }
    if (*width <= 0) *width = preloader->term_width > 0 ? preloader->term_width : 80;
    if (*height <= 0) *height = preloader->term_height > 0 ? preloader->term_height : 24;
    if (*width < 1) *width = 1;
    if (*height < 1) *height = 1;
}

static gint cached_render_width(const ImagePreloader *preloader,
                                gint rendered_width,
                                gboolean graphics_mode,
                                gint fallback_width) {
    if (rendered_width > 0) {
        return rendered_width;
    }
    if (graphics_mode && fallback_width > 0) {
        return fallback_width;
    }
    if (preloader && preloader->term_width > 0) {
        return preloader->term_width;
    }
    return 1;
}

static gint cached_text_render_height(const GString *rendered) {
    if (!rendered || rendered->len == 0) {
        return 0;
    }

    gint height = 1;
    for (gsize i = 0; i < rendered->len; i++) {
        if (rendered->str[i] == '\n') {
            height++;
        }
    }
    return height;
}

static gint cached_render_height(gint rendered_height,
                                 gboolean graphics_mode,
                                 gint fallback_height,
                                 const GString *rendered) {
    if (rendered_height > 0) {
        return rendered_height;
    }
    if (graphics_mode) {
        return fallback_height > 0 ? fallback_height : 1;
    }
    return cached_text_render_height(rendered);
}

static void cached_image_data_set(CachedImageData *data,
                                  ImagePreloader *preloader,
                                  const GString *rendered,
                                  gint rendered_width,
                                  gint rendered_height,
                                  gboolean graphics_mode,
                                  gint fallback_width,
                                  gint fallback_height) {
    if (!data || !preloader || !rendered) {
        return;
    }

    if (data->rendered) {
        g_string_free(data->rendered, TRUE);
    }
    data->rendered = g_string_new_len(rendered->str, rendered->len);

    /*
     * Cached render metadata prefers renderer-reported size first.
     * If graphics output does not report a size, keep using the preview cell size
     * that the payload was rendered for so block protocols stay centered correctly.
     * Text output falls back to terminal width plus newline-counted height because
     * it is replayed line-by-line rather than as a single graphics block.
     */
    data->width = cached_render_width(preloader,
                                      rendered_width,
                                      graphics_mode,
                                      fallback_width);
    data->height = cached_render_height(rendered_height,
                                        graphics_mode,
                                        fallback_height,
                                        rendered);

    data->graphics_mode = graphics_mode;
}

// Destroy cached image data
void cached_image_data_destroy(CachedImageData *data) {
    if (data) {
        if (data->rendered) {
            g_string_free(data->rendered, TRUE);
        }
        g_free(data);
    }
}

void preloader_cache_init(ImagePreloader *preloader) {
    preloader->preload_cache = g_hash_table_new_full(preload_cache_key_hash,
                                                    preload_cache_key_equal,
                                                    preload_cache_key_destroy,
                                                    (GDestroyNotify)cached_image_data_destroy);
    preloader->lru_queue = g_queue_new();
    preloader->max_cache_size = MAX_CACHE_SIZE;
    preloader->max_cache_bytes = 64u * 1024 * 1024;
}

void preloader_cache_destroy(ImagePreloader *preloader) {
    // Cleanup cache
    if (preloader->preload_cache) {
        g_hash_table_destroy(preloader->preload_cache);
    }
    if (preloader->lru_queue) {
        g_queue_free(preloader->lru_queue);
    }
}

gboolean preloader_cache_contains_locked(ImagePreloader *preloader, const gchar *path,
                                         gint width, gint height, PreloadFileSignature signature) {
    PreloadCacheKey key = {(gchar *)path, width, height, signature};
    return g_hash_table_contains(preloader->preload_cache, &key);
}

static gboolean preloader_cache_lookup(ImagePreloader *preloader, const char *filepath,
                                       gint target_width, gint target_height,
                                       GString **rendered, gint *width, gint *height,
                                       gboolean *graphics_mode) {
    if (rendered) *rendered = NULL;
    if (width) *width = 0;
    if (height) *height = 0;
    if (graphics_mode) *graphics_mode = FALSE;
    if (!preloader || !filepath) return FALSE;

    PreloadFileSignature signature = preload_file_signature(filepath);
    gboolean found = FALSE;
    g_mutex_lock(&preloader->mutex);
    gint lookup_width = target_width;
    gint lookup_height = target_height;
    preloader_normalize_dims(preloader, &lookup_width, &lookup_height);
    gpointer stored_key = NULL;
    gpointer stored_value = NULL;
    CachedImageData *cached_data = NULL;
    PreloadCacheKey lookup = {
        .filepath = (gchar*)filepath,
        .target_width = lookup_width,
        .target_height = lookup_height,
        .signature = signature,
    };
    if (g_hash_table_lookup_extended(preloader->preload_cache, &lookup, &stored_key, &stored_value)) {
        cached_data = (CachedImageData*)stored_value;
        // Move to front of LRU
        if (stored_key) {
            g_queue_remove(preloader->lru_queue, stored_key);
            g_queue_push_head(preloader->lru_queue, stored_key);
        }
    }
    if (cached_data) {
        found = TRUE;
        if (rendered && cached_data->rendered) {
            *rendered = g_string_new_len(cached_data->rendered->str, cached_data->rendered->len);
        }
        if (width) *width = cached_data->width;
        if (height) *height = cached_data->height;
        if (graphics_mode) *graphics_mode = cached_data->graphics_mode;
    }
    g_mutex_unlock(&preloader->mutex);

    if (!found) return FALSE;
    PreloadFileSignature current_signature = preload_file_signature(filepath);
    if (!preload_signature_equal(&signature, &current_signature)) {
        if (rendered && *rendered) {
            g_string_free(*rendered, TRUE);
            *rendered = NULL;
        }
        if (width) *width = 0;
        if (height) *height = 0;
        if (graphics_mode) *graphics_mode = FALSE;
        return FALSE;
    }
    return TRUE;
}

GString* preloader_get_cached_image(ImagePreloader *preloader, const char *filepath,
                                    gint target_width, gint target_height) {
    GString *rendered = NULL;
    if (!preloader_cache_lookup(preloader, filepath, target_width, target_height,
                                &rendered, NULL, NULL, NULL)) return NULL;
    return rendered;
}

gboolean preloader_get_cached_image_details(ImagePreloader *preloader, const char *filepath,
                                            gint target_width, gint target_height,
                                            CachedImageData *image) {
    if (!image) return FALSE;
    image->rendered = NULL;
    image->width = 0;
    image->height = 0;
    image->graphics_mode = FALSE;
    return preloader_cache_lookup(preloader, filepath, target_width, target_height,
                                  &image->rendered, &image->width, &image->height,
                                  &image->graphics_mode);
}

// Get cached image dimensions
gboolean preloader_get_cached_image_dimensions(ImagePreloader *preloader, const char *filepath, gint target_width, gint target_height, gint *width, gint *height) {
    return preloader_get_cached_render_info(preloader,
                                            filepath,
                                            target_width,
                                            target_height,
                                            width,
                                            height,
                                            NULL);
}

gboolean preloader_get_cached_render_info(ImagePreloader *preloader,
                                          const char *filepath,
                                          gint target_width,
                                          gint target_height,
                                          gint *width,
                                          gint *height,
                                          gboolean *graphics_mode) {
    if (!preloader || !filepath || !width || !height) {
        return FALSE;
    }
    *width = 0;
    *height = 0;
    if (graphics_mode) {
        *graphics_mode = FALSE;
    }

    return preloader_cache_lookup(preloader, filepath, target_width, target_height,
                                  NULL, width, height, graphics_mode);
}

// Add rendered image to cache
void preloader_cache_add(ImagePreloader *preloader,
                         const char *filepath,
                         GString *rendered,
                         gint rendered_width,
                         gint rendered_height,
                         gboolean graphics_mode,
                         gint target_width,
                         gint target_height,
                         PreloadFileSignature before) {
    if (!preloader || !filepath || !rendered) {
        return;
    }

    PreloadFileSignature signature = preload_file_signature(filepath);
    if (!preload_signature_equal(&before, &signature)) return;
    g_mutex_lock(&preloader->mutex);
    /* Another render may have replaced this path while this writer waited. */
    PreloadFileSignature locked_signature = preload_file_signature(filepath);
    if (!preload_signature_equal(&signature, &locked_signature)) {
        g_mutex_unlock(&preloader->mutex);
        return;
    }
    gint key_width = target_width;
    gint key_height = target_height;
    preloader_normalize_dims(preloader, &key_width, &key_height);

    /* An uncacheable replacement still invalidates the previous render at this size. */
    gboolean oversized = rendered->len >= preloader->max_cache_bytes;
    for (GList *link = preloader->lru_queue->head; link;) {
        GList *next = link->next;
        PreloadCacheKey *key = link->data;
        if (g_strcmp0(key->filepath, filepath) == 0 &&
            (!preload_signature_equal(&key->signature, &signature) ||
             (oversized && key->target_width == key_width && key->target_height == key_height))) {
            g_queue_delete_link(preloader->lru_queue, link);
            g_hash_table_remove(preloader->preload_cache, key);
        }
        link = next;
    }

    if (oversized) {
        g_mutex_unlock(&preloader->mutex);
        return;
    }

    // If already cached, replace content and move to front
    gpointer stored_key = NULL;
    gpointer stored_value = NULL;
    PreloadCacheKey lookup = {
        .filepath = (gchar*)filepath,
        .target_width = key_width,
        .target_height = key_height,
        .signature = signature,
    };
    if (g_hash_table_lookup_extended(preloader->preload_cache, &lookup, &stored_key, &stored_value)) {
        CachedImageData *existing = (CachedImageData*)stored_value;
        cached_image_data_set(existing,
                              preloader,
                              rendered,
                              rendered_width,
                              rendered_height,
                              graphics_mode,
                              key_width,
                              key_height);
        if (stored_key) {
            g_queue_remove(preloader->lru_queue, stored_key);
            g_queue_push_head(preloader->lru_queue, stored_key);
        }
        preloader_cache_cleanup_locked(preloader);
        g_mutex_unlock(&preloader->mutex);
        return;
    }

    // Add to cache with dimensions
    PreloadCacheKey *key = preload_cache_key_new(filepath, key_width, key_height, signature);
    CachedImageData *value = g_new0(CachedImageData, 1);
    if (value) {
        cached_image_data_set(value,
                              preloader,
                              rendered,
                              rendered_width,
                              rendered_height,
                              graphics_mode,
                              key_width,
                              key_height);
    }
    if (!key || !value) {
        preload_cache_key_destroy(key);
        if (value && value->rendered) {
            g_string_free(value->rendered, TRUE);
        }
        g_free(value);
        g_mutex_unlock(&preloader->mutex);
        return;
    }
    g_hash_table_insert(preloader->preload_cache, key, value);
    g_queue_remove(preloader->lru_queue, key);
    g_queue_push_head(preloader->lru_queue, key);
    preloader_cache_cleanup_locked(preloader);

    g_mutex_unlock(&preloader->mutex);
}

// Remove specific image from cache
void preloader_cache_remove(ImagePreloader *preloader, const char *filepath) {
    if (!preloader || !filepath) {
        return;
    }

    g_mutex_lock(&preloader->mutex);
    for (GList *link = preloader->lru_queue->head; link != NULL; ) {
        GList *next = link->next;
        PreloadCacheKey *key = (PreloadCacheKey*)link->data;
        if (key && g_strcmp0(key->filepath, filepath) == 0) {
            g_queue_delete_link(preloader->lru_queue, link);
            g_hash_table_remove(preloader->preload_cache, key);
        }
        link = next;
    }
    g_mutex_unlock(&preloader->mutex);
}

// Clear all cached images
void preloader_cache_clear(ImagePreloader *preloader) {
    if (!preloader) {
        return;
    }

    g_mutex_lock(&preloader->mutex);
    while (!g_queue_is_empty(preloader->lru_queue)) {
        gpointer key = g_queue_pop_head(preloader->lru_queue);
        g_hash_table_remove(preloader->preload_cache, key);
    }
    g_mutex_unlock(&preloader->mutex);
}

// Cleanup old cache entries
void preloader_cache_cleanup(ImagePreloader *preloader) {
    if (!preloader) {
        return;
    }

    g_mutex_lock(&preloader->mutex);
    preloader_cache_cleanup_locked(preloader);
    g_mutex_unlock(&preloader->mutex);
}
