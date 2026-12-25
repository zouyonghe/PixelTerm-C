#include <errno.h>
#include <unistd.h>

#include "media_utils.h"
#include "preloader_cache_internal.h"
#include "renderer.h"
#include "video_player.h"

static void preloader_notify(ImagePreloader *preloader) {
    g_mutex_lock(&preloader->mutex);
    gint fd = preloader->wakeup_fd;
    g_mutex_unlock(&preloader->mutex);
    if (fd < 0)
        return;
    const char byte = 1;
    while (write(fd, &byte, 1) < 0 && errno == EINTR) {
    }
}

static void preloader_clear_queue_locked(ImagePreloader *preloader) {
    while (!g_queue_is_empty(preloader->task_queue)) {
        PreloadTask *task = (PreloadTask*)g_queue_pop_head(preloader->task_queue);
        g_free(task->filepath);
        g_free(task);
    }
}

// Create a new preloader
ImagePreloader* preloader_create(void) {
    ImagePreloader *preloader = g_new0(ImagePreloader, 1);
    if (!preloader) {
        return NULL;
    }

    preloader->task_queue = g_queue_new();
    preloader_cache_init(preloader);

    g_mutex_init(&preloader->mutex);
    g_cond_init(&preloader->condition);

    preloader->status = PRELOADER_IDLE;
    preloader->wakeup_fd = -1;
    preloader->enabled = TRUE;
    preloader->max_queue_size = PRELOAD_QUEUE_SIZE;
    preloader->profile = render_profile_default();

    // Default terminal dimensions
    preloader->term_width = 80;
    preloader->term_height = 24;

    return preloader;
}

gboolean preloader_can_notify(ImagePreloader *p) {
    if (!p)
        return FALSE;
    g_mutex_lock(&p->mutex);
    gboolean ready = p->status == PRELOADER_ACTIVE && p->enabled && p->live_workers &&
                     p->max_queue_size && p->wakeup_fd >= 0;
    g_mutex_unlock(&p->mutex);
    return ready;
}

void preloader_set_wakeup_fd(ImagePreloader *preloader, gint fd) {
    if (!preloader)
        return;
    g_mutex_lock(&preloader->mutex);
    preloader->wakeup_fd = fd;
    g_mutex_unlock(&preloader->mutex);
}

// Destroy preloader and free resources
void preloader_destroy(ImagePreloader *preloader) {
    if (!preloader) {
        return;
    }

    // Stop the preloader
    preloader_stop(preloader);
    g_clear_pointer(&preloader->preview_pending, g_array_unref);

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

    preloader_cache_destroy(preloader);

    // Cleanup synchronization objects
    g_mutex_clear(&preloader->mutex);
    g_cond_clear(&preloader->condition);

    g_free(preloader);
}

// Initialize preloader
ErrorCode preloader_initialize(ImagePreloader *preloader, const RenderProfile *profile) {
    if (!preloader) {
        return ERROR_MEMORY_ALLOC;
    }
    if (!profile) {
        return ERROR_INVALID_ARGS;
    }
    g_mutex_lock(&preloader->mutex);
    preloader->profile = *profile;
    render_profile_clamp_work_factor(&preloader->profile);
    g_mutex_unlock(&preloader->mutex);

    return ERROR_NONE;
}

// Start preloader thread
ErrorCode preloader_start(ImagePreloader *preloader) {
    if (!preloader) {
        return ERROR_MEMORY_ALLOC;
    }

    g_mutex_lock(&preloader->mutex);
    if (preloader->status != PRELOADER_IDLE) {
        g_mutex_unlock(&preloader->mutex);
        return ERROR_NONE;
    }

    preloader->status = PRELOADER_ACTIVE;
    guint count = CLAMP(g_get_num_processors() / 2, 2u, PRELOAD_MAX_WORKERS);
    for (guint i = 0; i < count; i++) {
        GThread *worker = g_thread_try_new("preloader", preloader_worker_thread, preloader, NULL);
        if (!worker)
            break;
        preloader->threads[preloader->worker_count++] = worker;
    }
    preloader->live_workers = preloader->worker_count;
    if (!preloader->worker_count) {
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
    if (!preloader->worker_count && preloader->status == PRELOADER_STOPPING) {
        while (preloader->status == PRELOADER_STOPPING) {
            g_cond_wait(&preloader->condition, &preloader->mutex);
        }
        g_mutex_unlock(&preloader->mutex);
        return ERROR_NONE;
    }

    guint count = preloader->worker_count;
    preloader->worker_count = 0;
    if (count) {
        preloader->status = PRELOADER_STOPPING;
        g_cond_broadcast(&preloader->condition);
    } else {
        preloader->status = PRELOADER_IDLE;
        preloader_clear_queue_locked(preloader);
    }
    g_mutex_unlock(&preloader->mutex);

    if (count) {
        for (guint i = 0; i < count; i++) {
            g_thread_join(preloader->threads[i]);
            preloader->threads[i] = NULL;
        }

        g_mutex_lock(&preloader->mutex);
        preloader->status = PRELOADER_IDLE;
        preloader->live_workers = 0;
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

static gboolean active_locked(ImagePreloader *p, const char *path, gint width, gint height) {
    for (guint i = 0; i < PRELOAD_MAX_WORKERS; i++) {
        if (preload_task_matches(p->active_tasks[i], path, width, height))
            return TRUE;
    }
    return FALSE;
}

gboolean preloader_has_pending_task(ImagePreloader *preloader, const char *filepath,
                                    gint target_width, gint target_height) {
    if (!preloader || !filepath) {
        return FALSE;
    }

    g_mutex_lock(&preloader->mutex);
    preloader_normalize_dims(preloader, &target_width, &target_height);
    gboolean pending = active_locked(preloader, filepath, target_width, target_height);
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

    gboolean is_video = FALSE;
    if (!is_image_file(filepath)) {
        if (priority != PRELOAD_VISIBLE_PRIORITY || !media_is_video(media_classify(filepath))) {
            return ERROR_NONE;
        }
        is_video = TRUE;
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
    if (preloader_cache_contains_locked(preloader, filepath, task_width, task_height, signature)) {
        g_mutex_unlock(&preloader->mutex);
        return ERROR_NONE; // Already cached
    }

    // Avoid enqueueing duplicate work for the same target size
    if (active_locked(preloader, filepath, task_width, task_height)) {
        g_mutex_unlock(&preloader->mutex);
        return ERROR_NONE;
    }
    for (GList *node = preloader->task_queue->head; node; node = node->next) {
        if (preload_task_matches(node->data, filepath, task_width, task_height)) {
            PreloadTask *existing = node->data;
            if (priority < existing->priority && priority < 0) {
                existing->priority = priority;
                g_queue_unlink(preloader->task_queue, node);
                g_queue_push_head_link(preloader->task_queue, node);
            }
            g_mutex_unlock(&preloader->mutex);
            return ERROR_NONE;
        }
    }

    // Check if we're at capacity
    if (g_queue_get_length(preloader->task_queue) >= preloader->max_queue_size) {
        PreloadTask *last = g_queue_peek_tail(preloader->task_queue);
        if (!last || priority >= 0 || priority >= last->priority) {
            g_mutex_unlock(&preloader->mutex);
            return ERROR_MEMORY_ALLOC;
        }
        g_queue_pop_tail(preloader->task_queue);
        g_free(last->filepath);
        g_free(last);
    }

    // Create new task
    PreloadTask *task = g_new0(PreloadTask, 1);
    if (!task) {
        g_mutex_unlock(&preloader->mutex);
        return ERROR_MEMORY_ALLOC;
    }

    task->filepath = g_strdup(filepath);
    task->priority = priority;
    task->is_video = is_video;
    task->timestamp = g_get_real_time();
    task->target_width = task_width;
    task->target_height = task_height;

    // Insert task based on priority (higher priority = lower number)
    if (g_queue_is_empty(preloader->task_queue)) {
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
ErrorCode preloader_add_tasks_for_directory(ImagePreloader *preloader, GPtrArray *files,
                                            gint current_index, gint target_width,
                                            gint target_height) {
    if (!preloader || !files) {
        return ERROR_MEMORY_ALLOC;
    }

    gint task_width = target_width;
    gint task_height = target_height;
    g_mutex_lock(&preloader->mutex);
    preloader_normalize_dims(preloader, &task_width, &task_height);
    g_mutex_unlock(&preloader->mutex);

    if (current_index < 0 || (guint)current_index >= files->len) {
        return ERROR_NONE;
    }

    if (files->len == 1) {
        return ERROR_NONE;
    }
    for (gint offset = 1; offset <= 3 && (guint)(current_index + offset) < files->len; offset++) {
        const gchar *filepath = g_ptr_array_index(files, current_index + offset);
        if (is_image_file(filepath)) {
            preloader_add_task(preloader, filepath, offset, task_width, task_height);
        }
    }

    for (gint distance = 1; distance <= 2 && current_index - distance >= 0; distance++) {
        const gchar *filepath = g_ptr_array_index(files, current_index - distance);
        if (is_image_file(filepath)) {
            preloader_add_task(preloader, filepath, 10 + distance, task_width, task_height);
        }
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
    preloader_notify(preloader);

    return ERROR_NONE;
}

// Enable preloader
void preloader_enable(ImagePreloader *preloader) {
    if (preloader) {
        g_mutex_lock(&preloader->mutex);
        preloader->enabled = TRUE;
        g_cond_broadcast(&preloader->condition);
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
            g_cond_broadcast(&preloader->condition);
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
    if (--preloader->live_workers == 0) {
        preloader->status = PRELOADER_STOPPING;
        preloader_clear_queue_locked(preloader);
    }
    g_mutex_unlock(&preloader->mutex);
    preloader_notify(preloader);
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
    RenderProfile profile;
    g_mutex_lock(&preloader->mutex);
    term_width = preloader->term_width;
    term_height = preloader->term_height;
    profile = preloader->profile;
    g_mutex_unlock(&preloader->mutex);

    RendererConfig config = {.max_width = term_width,
                             .max_height = term_height,
                             .preserve_aspect_ratio = TRUE,
                             .profile = profile,
                             .color_space = CHAFA_COLOR_SPACE_RGB,
                             .color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE,
                             .optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES};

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

        GList *ready = NULL;
        while (TRUE) {
            if (preloader->status == PRELOADER_STOPPING) {
                break;
            }
            if (preloader->status == PRELOADER_ACTIVE && preloader->enabled) {
                // Limit full-resolution decoder memory while keeping image work runnable.
                guint videos = 0;
                for (guint i = 0; i < PRELOAD_MAX_WORKERS; i++) {
                    if (preloader->active_tasks[i] && preloader->active_tasks[i]->is_video)
                        videos++;
                }
                ready = preloader->task_queue->head;
                while (ready && videos >= 1 && ((PreloadTask *)ready->data)->is_video)
                    ready = ready->next;
                if (ready)
                    break;
            }
            g_cond_wait(&preloader->condition, &preloader->mutex);
        }

        if (preloader->status == PRELOADER_STOPPING) {
            g_mutex_unlock(&preloader->mutex);
            break;
        }

        // Get next task
        PreloadTask *task = NULL;
        guint slot = PRELOAD_MAX_WORKERS;
        if (ready) {
            task = ready->data;
            g_queue_delete_link(preloader->task_queue, ready);
            for (guint i = 0; i < PRELOAD_MAX_WORKERS; i++) {
                if (!preloader->active_tasks[i]) {
                    slot = i;
                    preloader->active_tasks[slot] = task;
                    break;
                }
            }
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
            }

            // Render the image
            PreloadFileSignature before = preload_file_signature(task->filepath);
            GString *rendered = task->is_video
                                    ? video_player_render_thumbnail(renderer, task->filepath)
                                    : renderer_render_image_file(renderer, task->filepath);

            if (rendered && before.valid) {
                // Get the actual rendered dimensions
                gint rendered_width, rendered_height;
                renderer_get_rendered_dimensions(renderer, &rendered_width, &rendered_height);

                preloader_cache_take(preloader,
                                    task->filepath,
                                    rendered,
                                    rendered_width,
                                    rendered_height,
                                    renderer_is_graphics_mode(renderer),
                                    task_width,
                                    task_height, before);
            } else if (rendered) {
                g_string_free(rendered, TRUE);
            } else if (task->is_video) {
                preloader_record_failed_render(preloader, task->filepath, task->target_width,
                                               task->target_height, before);
            }

            g_mutex_lock(&preloader->mutex);
            if (slot < PRELOAD_MAX_WORKERS) {
                preloader->active_tasks[slot] = NULL;
            }
            g_cond_broadcast(&preloader->condition);
            g_mutex_unlock(&preloader->mutex);
            preloader_notify(preloader);
            g_free(task->filepath);
            g_free(task);
        }
    }

    // Cleanup renderer
    renderer_destroy(renderer);

    return NULL;
}
