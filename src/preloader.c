#include <errno.h>
#include <unistd.h>

#include "preloader_cache_internal.h"
#include "renderer.h"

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

    preloader->thread = NULL;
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
    if (preloader_cache_contains_locked(preloader, filepath, task_width, task_height, signature)) {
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
    preloader_notify(preloader);

    return ERROR_NONE;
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

            g_mutex_lock(&preloader->mutex);
            preloader->active_task = NULL;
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
