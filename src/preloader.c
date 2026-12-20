#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif

#include "preloader.h"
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

static void preloader_clear_queue_locked(ImagePreloader *preloader) {
    while (!g_queue_is_empty(preloader->task_queue)) {
        PreloadTask *task = (PreloadTask*)g_queue_pop_head(preloader->task_queue);
        g_free(task->filepath);
        g_free(task);
    }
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

static void preloader_normalize_dims(ImagePreloader *preloader, gint *width, gint *height) {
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

// Create a new preloader
ImagePreloader* preloader_create(void) {
    ImagePreloader *preloader = g_new0(ImagePreloader, 1);
    if (!preloader) {
        return NULL;
    }

    preloader->thread = NULL;
    preloader->task_queue = g_queue_new();
    preloader->preload_cache = g_hash_table_new_full(preload_cache_key_hash,
                                                    preload_cache_key_equal,
                                                    preload_cache_key_destroy,
                                                    (GDestroyNotify)cached_image_data_destroy);
    preloader->lru_queue = g_queue_new();

    g_mutex_init(&preloader->mutex);
    g_cond_init(&preloader->condition);

    preloader->status = PRELOADER_IDLE;
    preloader->enabled = TRUE;
    preloader->max_queue_size = PRELOAD_QUEUE_SIZE;
    preloader->max_cache_size = MAX_CACHE_SIZE;
    preloader->max_cache_bytes = 64u * 1024 * 1024;
    preloader->work_factor = 9;
    preloader->force_text = FALSE;
    preloader->force_sixel = FALSE;
    preloader->force_kitty = FALSE;
    preloader->force_iterm2 = FALSE;
    preloader->text_symbol_mode = TEXT_SYMBOL_MODE_AUTO;
    preloader->gamma = 1.0;

    // Default terminal dimensions
    preloader->term_width = 80;
    preloader->term_height = 24;

    return preloader;
}

// Destroy preloader and free resources
void preloader_destroy(ImagePreloader *preloader) {
    if (!preloader) {
        return;
    }

    // Stop the preloader
    preloader_stop(preloader);

    // Cleanup queue
    if (preloader->task_queue) {
        // Free any remaining tasks
        while (!g_queue_is_empty(preloader->task_queue)) {
            PreloadTask *task = (PreloadTask*)g_queue_pop_head(preloader->task_queue);
            g_free(task->filepath);
            g_free(task);
        }
        g_queue_free(preloader->task_queue);
    }

    // Cleanup cache
    if (preloader->preload_cache) {
        g_hash_table_destroy(preloader->preload_cache);
    }
    if (preloader->lru_queue) {
        g_queue_free(preloader->lru_queue);
    }

    // Cleanup synchronization objects
    g_mutex_clear(&preloader->mutex);
    g_cond_clear(&preloader->condition);

    g_free(preloader);
}

// Initialize preloader
ErrorCode preloader_initialize(ImagePreloader *preloader, gboolean dither_enabled, gint work_factor,
                               gboolean force_text, gboolean force_sixel, gboolean force_kitty, gboolean force_iterm2,
                               TextSymbolMode text_symbol_mode, gdouble gamma, ColorEnhanceMode color_enhance) {
    if (!preloader) {
        return ERROR_MEMORY_ALLOC;
    }
    if (work_factor < 1) {
        work_factor = 1;
    } else if (work_factor > 9) {
        work_factor = 9;
    }

    g_mutex_lock(&preloader->mutex);
    preloader->dither_enabled = dither_enabled;
    preloader->work_factor = work_factor;
    preloader->force_text = force_text;
    preloader->force_sixel = force_sixel;
    preloader->force_kitty = force_kitty;
    preloader->force_iterm2 = force_iterm2;
    preloader->text_symbol_mode = text_symbol_mode;
    preloader->gamma = gamma;
    preloader->color_enhance = color_enhance;
    g_mutex_unlock(&preloader->mutex);

    return ERROR_NONE;
}

// Start preloader thread
ErrorCode preloader_start(ImagePreloader *preloader) {
    if (!preloader) {
        return ERROR_MEMORY_ALLOC;
    }

    g_mutex_lock(&preloader->mutex);
    if (preloader->thread || preloader->status != PRELOADER_IDLE) {
        g_mutex_unlock(&preloader->mutex);
        return ERROR_NONE;
    }

    preloader->status = PRELOADER_ACTIVE;
    preloader->thread = g_thread_new("preloader", preloader_worker_thread, preloader);
    if (!preloader->thread) {
        preloader->status = PRELOADER_IDLE;
        g_mutex_unlock(&preloader->mutex);
        return ERROR_THREAD_CREATE;
    }
    g_mutex_unlock(&preloader->mutex);

    return ERROR_NONE;
}

// Stop preloader thread
ErrorCode preloader_stop(ImagePreloader *preloader) {
    if (!preloader) {
        return ERROR_MEMORY_ALLOC;
    }

    g_mutex_lock(&preloader->mutex);

    /*
     * Transfer the thread handle to exactly one stopping caller. Other callers
     * wait for that owner to finish joining and publishing the IDLE state.
     */
    if (!preloader->thread && preloader->status == PRELOADER_STOPPING) {
        while (preloader->status == PRELOADER_STOPPING) {
            g_cond_wait(&preloader->condition, &preloader->mutex);
        }
        g_mutex_unlock(&preloader->mutex);
        return ERROR_NONE;
    }

    GThread *thread = preloader->thread;
    preloader->thread = NULL;
    if (thread) {
        preloader->status = PRELOADER_STOPPING;
        g_cond_broadcast(&preloader->condition);
    } else {
        preloader->status = PRELOADER_IDLE;
        preloader_clear_queue_locked(preloader);
    }
    g_mutex_unlock(&preloader->mutex);

    if (thread) {
        g_thread_join(thread);

        g_mutex_lock(&preloader->mutex);
        preloader->status = PRELOADER_IDLE;
        preloader_clear_queue_locked(preloader);
        g_cond_broadcast(&preloader->condition);
        g_mutex_unlock(&preloader->mutex);
    }

    return ERROR_NONE;
}

// Add a preload task
static gboolean preload_task_matches(const PreloadTask *task, const char *filepath,
                                     gint width, gint height) {
    return task && task->target_width == width && task->target_height == height &&
           g_strcmp0(task->filepath, filepath) == 0;
}

gboolean preloader_has_pending_task(ImagePreloader *preloader, const char *filepath,
                                    gint target_width, gint target_height) {
    if (!preloader || !filepath) {
        return FALSE;
    }

    g_mutex_lock(&preloader->mutex);
    preloader_normalize_dims(preloader, &target_width, &target_height);
    gboolean pending = preload_task_matches(preloader->active_task, filepath,
                                            target_width, target_height);
    if (preloader->enabled && preloader->status == PRELOADER_ACTIVE) {
        for (GList *node = preloader->task_queue->head; node && !pending; node = node->next) {
            pending = preload_task_matches(node->data, filepath, target_width, target_height);
        }
    }
    g_mutex_unlock(&preloader->mutex);
    return pending;
}

ErrorCode preloader_add_task(ImagePreloader *preloader, const char *filepath, gint priority, gint target_width, gint target_height) {
    if (!preloader || !filepath) {
        return ERROR_MEMORY_ALLOC;
    }

    if (!is_image_file(filepath)) {
        return ERROR_NONE;
    }

    PreloadFileSignature signature = preload_file_signature(filepath);
    g_mutex_lock(&preloader->mutex);
    if (!preloader->enabled || preloader->status == PRELOADER_STOPPING) {
        g_mutex_unlock(&preloader->mutex);
        return ERROR_NONE;
    }

    gint task_width = target_width;
    gint task_height = target_height;
    preloader_normalize_dims(preloader, &task_width, &task_height);

    // Check if already in cache
    PreloadCacheKey lookup_key = {
        .filepath = (gchar*)filepath,
        .target_width = task_width,
        .target_height = task_height,
        .signature = signature,
    };
    if (g_hash_table_lookup(preloader->preload_cache, &lookup_key)) {
        g_mutex_unlock(&preloader->mutex);
        return ERROR_NONE; // Already cached
    }

    // Avoid enqueueing duplicate work for the same target size
    if (preload_task_matches(preloader->active_task, filepath, task_width, task_height)) {
        g_mutex_unlock(&preloader->mutex);
        return ERROR_NONE;
    }
    for (GList *node = preloader->task_queue->head; node; node = node->next) {
        if (preload_task_matches(node->data, filepath, task_width, task_height)) {
            g_mutex_unlock(&preloader->mutex);
            return ERROR_NONE;
        }
    }

    // Check if we're at capacity
    if (g_queue_get_length(preloader->task_queue) >= preloader->max_queue_size) {
        g_mutex_unlock(&preloader->mutex);
        return ERROR_MEMORY_ALLOC; // Queue is full
    }

    // Create new task
    PreloadTask *task = g_new0(PreloadTask, 1);
    if (!task) {
        g_mutex_unlock(&preloader->mutex);
        return ERROR_MEMORY_ALLOC;
    }

    task->filepath = g_strdup(filepath);
    task->priority = priority;
    task->timestamp = g_get_real_time();
    task->target_width = task_width;
    task->target_height = task_height;

    // Insert task based on priority (higher priority = lower number)
    if (priority <= 0 || g_queue_is_empty(preloader->task_queue)) {
        g_queue_push_head(preloader->task_queue, task);
    } else {
        // Find insertion point based on priority
        GList *current = preloader->task_queue->head;
        gint position = 0;

        while (current) {
            PreloadTask *current_task = (PreloadTask*)current->data;
            if (current_task->priority > priority) {
                break;
            }
            current = current->next;
            position++;
        }

        g_queue_push_nth(preloader->task_queue, task, position);
    }

    g_cond_signal(&preloader->condition);
    g_mutex_unlock(&preloader->mutex);

    return ERROR_NONE;
}

// Add tasks for adjacent images
ErrorCode preloader_add_tasks_for_directory(ImagePreloader *preloader, GList *files, gint current_index, gint target_width, gint target_height) {
    if (!preloader || !files) {
        return ERROR_MEMORY_ALLOC;
    }

    gint task_width = target_width;
    gint task_height = target_height;
    g_mutex_lock(&preloader->mutex);
    preloader_normalize_dims(preloader, &task_width, &task_height);
    g_mutex_unlock(&preloader->mutex);

    if (current_index < 0) {
        return ERROR_NONE;
    }

    GList *current = files;
    for (gint idx = 0; current && idx < current_index; idx++) {
        current = current->next;
    }
    if (!current) {
        return ERROR_NONE;
    }
    if (!current->prev && !current->next) {
        return ERROR_NONE;
    }
    GList *walker = current ? current->next : NULL;
    for (gint priority = 1; walker && priority <= 3; priority++) {
        if (is_image_file((gchar*)walker->data)) {
            preloader_add_task(preloader, (gchar*)walker->data, priority, task_width, task_height);
        }
        walker = walker->next;
    }

    walker = current ? current->prev : NULL;
    for (gint distance = 1; walker && distance <= 2; distance++) {
        if (is_image_file((gchar*)walker->data)) {
            preloader_add_task(preloader, (gchar*)walker->data, 10 + distance, task_width, task_height);
        }
        walker = walker->prev;
    }

    return ERROR_NONE;
}

// Clear all pending tasks
ErrorCode preloader_clear_queue(ImagePreloader *preloader) {
    if (!preloader) {
        return ERROR_MEMORY_ALLOC;
    }

    g_mutex_lock(&preloader->mutex);

    preloader_clear_queue_locked(preloader);

    g_mutex_unlock(&preloader->mutex);

    return ERROR_NONE;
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
    if (rendered->len >= preloader->max_cache_bytes) {
        g_mutex_unlock(&preloader->mutex);
        return;
    }
    PreloadFileSignature locked_signature = preload_file_signature(filepath);
    if (!preload_signature_equal(&signature, &locked_signature)) {
        g_mutex_unlock(&preloader->mutex);
        return;
    }
    gint key_width = target_width;
    gint key_height = target_height;
    preloader_normalize_dims(preloader, &key_width, &key_height);

    /* Keep other sizes for this version, but reclaim slots from older versions. */
    for (GList *link = preloader->lru_queue->head; link;) {
        GList *next = link->next;
        PreloadCacheKey *key = link->data;
        if (g_strcmp0(key->filepath, filepath) == 0 &&
            !preload_signature_equal(&key->signature, &signature)) {
            g_queue_delete_link(preloader->lru_queue, link);
            g_hash_table_remove(preloader->preload_cache, key);
        }
        link = next;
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

// Enable preloader
void preloader_enable(ImagePreloader *preloader) {
    if (preloader) {
        g_mutex_lock(&preloader->mutex);
        preloader->enabled = TRUE;
        g_cond_signal(&preloader->condition);
        g_mutex_unlock(&preloader->mutex);
    }
}

// Disable preloader
void preloader_disable(ImagePreloader *preloader) {
    if (preloader) {
        g_mutex_lock(&preloader->mutex);
        preloader->enabled = FALSE;
        g_mutex_unlock(&preloader->mutex);
    }
}

// Pause preloader
void preloader_pause(ImagePreloader *preloader) {
    if (preloader) {
        g_mutex_lock(&preloader->mutex);
        if (preloader->status == PRELOADER_ACTIVE) {
            preloader->status = PRELOADER_PAUSED;
        }
        g_mutex_unlock(&preloader->mutex);
    }
}

// Resume preloader
void preloader_resume(ImagePreloader *preloader) {
    if (preloader) {
        g_mutex_lock(&preloader->mutex);
        if (preloader->status == PRELOADER_PAUSED) {
            preloader->status = PRELOADER_ACTIVE;
            g_cond_signal(&preloader->condition);
        }
        g_mutex_unlock(&preloader->mutex);
    }
}

// Check if preloader is enabled
// Update terminal dimensions for rendering
void preloader_update_terminal_size(ImagePreloader *preloader, gint width, gint height) {
    if (preloader && width > 0 && height > 0) {
        g_mutex_lock(&preloader->mutex);
        preloader->term_width = width;
        preloader->term_height = height;
        g_mutex_unlock(&preloader->mutex);
    }
}

static void preloader_worker_start_failed(ImagePreloader *preloader) {
    g_mutex_lock(&preloader->mutex);
    /* Keep the thread joinable by preloader_stop(), but stop accepting work. */
    preloader->status = PRELOADER_STOPPING;
    preloader_clear_queue_locked(preloader);
    g_mutex_unlock(&preloader->mutex);
}

// Worker thread function
gpointer preloader_worker_thread(gpointer data) {
    ImagePreloader *preloader = (ImagePreloader*)data;

    if (!preloader) {
        return NULL;
    }

    // Create renderer for this thread
    ImageRenderer *renderer = renderer_create();
    if (!renderer) {
        preloader_worker_start_failed(preloader);
        return NULL;
    }

    // Snapshot mutable configuration before creating the worker-local renderer.
    gint term_width, term_height;
    gboolean dither_enabled;
    gint work_factor;
    gboolean force_text;
    gboolean force_sixel;
    gboolean force_kitty;
    gboolean force_iterm2;
    TextSymbolMode text_symbol_mode;
    gdouble gamma;
    ColorEnhanceMode color_enhance;
    g_mutex_lock(&preloader->mutex);
    term_width = preloader->term_width;
    term_height = preloader->term_height;
    dither_enabled = preloader->dither_enabled;
    work_factor = preloader->work_factor;
    force_text = preloader->force_text;
    force_sixel = preloader->force_sixel;
    force_kitty = preloader->force_kitty;
    force_iterm2 = preloader->force_iterm2;
    text_symbol_mode = preloader->text_symbol_mode;
    gamma = preloader->gamma;
    color_enhance = preloader->color_enhance;
    g_mutex_unlock(&preloader->mutex);

    RendererConfig config = {
        .max_width = term_width,
        .max_height = term_height,
        .preserve_aspect_ratio = TRUE,
        .dither = dither_enabled,
        .color_space = CHAFA_COLOR_SPACE_RGB,
        .work_factor = work_factor,
        .force_text = force_text,
        .force_sixel = force_sixel,
        .force_kitty = force_kitty,
        .force_iterm2 = force_iterm2,
        .text_symbol_mode = text_symbol_mode,
        .gamma = gamma,
        .color_enhance = color_enhance,
        .dither_mode = dither_enabled ? CHAFA_DITHER_MODE_ORDERED : CHAFA_DITHER_MODE_NONE,
        .color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE,
        .optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES
    };

    ErrorCode init_result = renderer_initialize(renderer, &config);
    if (init_result != ERROR_NONE) {
        preloader_worker_start_failed(preloader);
        renderer_destroy(renderer);
        return NULL;
    }
    gint current_max_width = config.max_width;
    gint current_max_height = config.max_height;

    while (TRUE) {
        g_mutex_lock(&preloader->mutex);

        // Wait when paused/disabled or when there is no work; wake on resume/enable/stop
        while (TRUE) {
            if (preloader->status == PRELOADER_STOPPING) {
                break;
            }
            if (preloader->status == PRELOADER_PAUSED ||
                !preloader->enabled ||
                g_queue_is_empty(preloader->task_queue)) {
                g_cond_wait(&preloader->condition, &preloader->mutex);
                continue;
            }
            break;
        }

        if (preloader->status == PRELOADER_STOPPING) {
            g_mutex_unlock(&preloader->mutex);
            break;
        }

        // Get next task
        PreloadTask *task = NULL;
        if (preloader->status == PRELOADER_ACTIVE &&
            preloader->enabled &&
            !g_queue_is_empty(preloader->task_queue)) {
            task = (PreloadTask*)g_queue_pop_head(preloader->task_queue);
            preloader->active_task = task;
        }

        g_mutex_unlock(&preloader->mutex);

        // Process task
        if (task) {
            gint task_width = task->target_width;
            gint task_height = task->target_height;

            // Reconfigure target size when tasks demand different geometry
            if (task_width != current_max_width || task_height != current_max_height) {
                current_max_width = task_width;
                current_max_height = task_height;
                renderer->config.max_width = current_max_width;
                renderer->config.max_height = current_max_height;
                renderer_cache_clear(renderer); // avoid serving mismatched cached renders
            }

            // Render the image
            PreloadFileSignature before = preload_file_signature(task->filepath);
            GString *rendered = renderer_render_image_file(renderer, task->filepath);

            if (rendered && before.valid) {
                // Get the actual rendered dimensions
                gint rendered_width, rendered_height;
                renderer_get_rendered_dimensions(renderer, &rendered_width, &rendered_height);

                // Add to cache with dimensions (makes its own copy)
                preloader_cache_add(preloader,
                                    task->filepath,
                                    rendered,
                                    rendered_width,
                                    rendered_height,
                                    renderer_is_graphics_mode(renderer),
                                    task_width,
                                    task_height, before);
            }
            if (rendered) g_string_free(rendered, TRUE);

            // The outer preloader cache owns bounded entries; do not retain a
            // second unbounded copy in the worker renderer.
            renderer_cache_clear(renderer);

            g_mutex_lock(&preloader->mutex);
            preloader->active_task = NULL;
            g_mutex_unlock(&preloader->mutex);
            g_free(task->filepath);
            g_free(task);
        }
    }

    // Cleanup renderer
    renderer_destroy(renderer);

    return NULL;
}
