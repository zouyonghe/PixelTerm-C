#ifndef PRELOADER_H
#define PRELOADER_H

#include "common.h"
#include "render_profile.h"

typedef struct {
    gboolean valid;
    guint64 size, modified, changed, device, inode;
    guint32 modified_nsec, changed_nsec;
} PreloadFileSignature;

PreloadFileSignature preload_file_signature(const char *filepath);

gboolean preload_signature_equal(const PreloadFileSignature *a, const PreloadFileSignature *b);

// Preload task structure
typedef struct {
    gchar *filepath;
    gint priority;
    gint64 timestamp;
    gint target_width;
    gint target_height;
    gboolean is_video;
} PreloadTask;

// Cached image data with dimensions
typedef struct {
    GString *rendered;
    gint width;
    gint height;
    gboolean graphics_mode;
} CachedImageData;

// Preloader status
typedef enum {
    PRELOADER_IDLE,
    PRELOADER_ACTIVE,
    PRELOADER_PAUSED,
    PRELOADER_STOPPING
} PreloaderStatus;

#define PRELOAD_MAX_WORKERS 4
#define PRELOAD_VISIBLE_PRIORITY (-1)
typedef struct {
    GThread *threads[PRELOAD_MAX_WORKERS];
    guint worker_count;
    guint live_workers;
    GArray *preview_pending; /* Main thread only, one entry per placeholder. */
    GMutex mutex;
    GCond condition;
    GQueue *task_queue;
    GHashTable *preload_cache;
    GHashTable *failed_renders; /* Bounded recent failed-render keys; protected by mutex. */
    GQueue *lru_queue;
    PreloaderStatus status;
    gboolean enabled;
    guint max_queue_size;
    gint max_cache_size;
    gsize max_cache_bytes;
    PreloadTask *active_tasks[PRELOAD_MAX_WORKERS]; /* Protected by mutex. */
    gint wakeup_fd;           /* Nonblocking event-loop pipe; -1 when notifications are unused. */

    // Terminal dimensions for rendering
    gint term_width;
    gint term_height;
    
    // Dithering setting
    RenderProfile profile;
} ImagePreloader;

// Preloader lifecycle functions
/**
 * @brief Creates a new `ImagePreloader` instance.
 * 
 * Allocates memory for a new `ImagePreloader` structure and initializes its
 * members to default values, including mutexes, conditions, and queues.
 * 
 * @return A pointer to the newly created `ImagePreloader` instance on success,
 *         or NULL if memory allocation or initialization fails.
 */
ImagePreloader* preloader_create(void);
/**
 * @brief Destroys an `ImagePreloader` instance and frees all associated resources.
 * 
 * This function stops the preloader thread if it's running, clears the task
 * queue and cache, and then frees all allocated memory, including mutexes and
 * condition variables.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance to destroy.
 */
void preloader_destroy(ImagePreloader *preloader);
/**
 * @brief Initializes the preloader's internal state and configuration.
 *
 * Copies the rendering profile for worker tasks, clamping the work factor to 1–9.
 * This should be called after `preloader_create` but before `preloader_start`.
 *
 * @param preloader A pointer to the `ImagePreloader` instance.
 * @param profile Non-NULL protocol, quality, dithering, and color settings.
 * @return `ERROR_NONE` on success, `ERROR_INVALID_ARGS` for a NULL profile,
 *         or `ERROR_MEMORY_ALLOC` for a NULL preloader.
 */
ErrorCode preloader_initialize(ImagePreloader *preloader, const RenderProfile *profile);
/**
 * @brief Starts the preloader's worker thread.
 *
 * This function starts a bounded pool of joinable workers to process
 * preload tasks from the queue. The preloader transitions to `PRELOADER_ACTIVE` status.
 *
 * @param preloader A pointer to the `ImagePreloader` instance.
 * @return `ERROR_NONE` on success, or `ERROR_THREAD_CREATE` if the
 *         worker thread cannot be started.
 */
ErrorCode preloader_start(ImagePreloader *preloader);
void preloader_set_wakeup_fd(ImagePreloader *preloader, gint fd);
gboolean preloader_can_notify(ImagePreloader *preloader);
gboolean preloader_has_failed_render(ImagePreloader *preloader, const char *filepath,
                                     gint target_width, gint target_height);
void preloader_clear_failed_render(ImagePreloader *preloader, const char *filepath,
                                   gint target_width, gint target_height);
/**
 * @brief Stops the preloader's worker thread and clears its task queue.
 * 
 * This function signals the worker thread to terminate gracefully, waits
 * for its completion, and then clears any remaining tasks in the queue.
 * The preloader transitions to `PRELOADER_IDLE` status.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 * @return `ERROR_NONE` on success.
 */
ErrorCode preloader_stop(ImagePreloader *preloader);

// Configuration
/**
 * @brief Updates the terminal dimensions used by the preloader for rendering.
 * 
 * This function should be called when the terminal size changes to ensure that
 * preloaded images are rendered correctly for the new dimensions.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 * @param width The new terminal width in characters.
 * @param height The new terminal height in characters.
 */
void preloader_update_terminal_size(ImagePreloader *preloader, gint width, gint height);

// Task management
/**
 * @brief Adds a new image preload task to the queue.
 * 
 * The task specifies an image file to be preloaded, its priority, and the
 * target dimensions for rendering. The preloader will process tasks from
 * the queue in order of priority.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 * @param filepath The path to the image file to preload.
 * @param priority An integer representing the task's priority (lower value means higher priority).
 * @param target_width The target width (in characters) for rendering the image.
 * @param target_height The target height (in characters) for rendering the image.
 * @return `ERROR_NONE` on success, or `ERROR_MEMORY_ALLOC` if memory allocation fails.
 */
ErrorCode preloader_add_task(ImagePreloader *preloader, const char *filepath, gint priority, gint target_width, gint target_height);
gboolean preloader_has_pending_task(ImagePreloader *preloader, const char *filepath,
                                    gint target_width, gint target_height);
/**
 * @brief Adds preload tasks for multiple files, typically from a directory listing.
 *
 * This function is designed to efficiently add multiple preload tasks. It
 * prioritizes files around the `current_index` to optimize for user experience.
 *
 * @param preloader A pointer to the `ImagePreloader` instance.
 * @param files A borrowed `GPtrArray` of `gchar*` filepaths to add as tasks.
 * @param current_index The index of the currently displayed file, used for prioritizing tasks.
 * @param target_width The target width (in characters) for rendering the images.
 * @param target_height The target height (in characters) for rendering the images.
 * @return `ERROR_NONE` on success, or an appropriate `ErrorCode` if task creation fails.
 */
ErrorCode preloader_add_tasks_for_directory(ImagePreloader *preloader, GPtrArray *files,
                                            gint current_index, gint target_width,
                                            gint target_height);
/**
 * @brief Clears all pending preload tasks from the queue.
 * 
 * This function removes any tasks that have not yet been processed by the
 * preloader's worker thread.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 * @return `ERROR_NONE` on success.
 */
ErrorCode preloader_clear_queue(ImagePreloader *preloader);
// Cache management
/**
 * @brief Retrieves a rendered image from the cache.
 * 
 * If a matching rendered image (based on filepath and target dimensions)
 * is found in the cache, it is returned. The image's position in the
 * Least Recently Used (LRU) queue is updated.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 * @param filepath The path of the image file.
 * @param target_width The target width (in characters) the image was rendered for.
 * @param target_height The target height (in characters) the image was rendered for.
 * @return A newly allocated `GString` copy of the cached ANSI-rendered image on cache hit,
 *         or NULL on cache miss. The caller owns the returned `GString` and must free it.
 */
GString* preloader_get_cached_image(ImagePreloader *preloader, const char *filepath, gint target_width, gint target_height);
/* Copies payload and metadata from one cache entry. Caller frees image->rendered. */
gboolean preloader_get_cached_image_details(ImagePreloader *preloader, const char *filepath,
                                            gint target_width, gint target_height,
                                            CachedImageData *image);
/**
 * @brief Retrieves the original dimensions of a rendered image from the cache.
 * 
 * This function looks up a cached image by its filepath and target dimensions
 * and, if found, returns its original pixel width and height.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 * @param filepath The path of the image file.
 * @param target_width The target width (in characters) the image was rendered for.
 * @param target_height The target height (in characters) the image was rendered for.
 * @param width A pointer to an integer where the original pixel width will be stored.
 * @param height A pointer to an integer where the original pixel height will be stored.
 * @return `TRUE` if the dimensions were successfully retrieved from cache, `FALSE` otherwise.
 */
gboolean preloader_get_cached_image_dimensions(ImagePreloader *preloader, const char *filepath, gint target_width, gint target_height, gint *width, gint *height);
gboolean preloader_get_cached_render_info(ImagePreloader *preloader,
                                          const char *filepath,
                                          gint target_width,
                                          gint target_height,
                                          gint *width,
                                          gint *height,
                                          gboolean *graphics_mode);
/**
 * @brief Adds a rendered image to the preloader's cache.
 * 
 * Stores the `GString` containing the ANSI-rendered image along with its
 * original and target dimensions. This function also manages the Least
 * Recently Used (LRU) queue to ensure the cache stays within its maximum size.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 * @param filepath The path of the image file.
 * @param rendered A `GString` containing the ANSI-rendered image. The preloader
 *                 copies the contents into its cache; the caller retains ownership
 *                 of the provided `GString`.
 * @param rendered_width The original pixel width of the image.
 * @param rendered_height The original pixel height of the image.
 * @param graphics_mode Whether the render uses a graphics protocol.
 * @param target_width The target width (in characters) the image was rendered for.
 * @param target_height The target height (in characters) the image was rendered for.
 * @param before File signature captured before rendering. Changed files are not cached.
 */

void preloader_cache_add(ImagePreloader *preloader,
                         const char *filepath,
                         GString *rendered,
                         gint rendered_width,
                         gint rendered_height,
                         gboolean graphics_mode,
                         gint target_width,
                         gint target_height,
                         PreloadFileSignature before);
/* Consumes rendered even when the entry cannot be stored. */
void preloader_cache_take(ImagePreloader *preloader, const char *filepath, GString *rendered,
                          gint rendered_width, gint rendered_height, gboolean graphics_mode,
                          gint target_width, gint target_height, PreloadFileSignature before);
/* Caller owns one reference. The buffer retains its trailing NUL outside the byte count. */
GBytes *preloader_ref_cached_image(ImagePreloader *preloader, const char *filepath,
                                   gint target_width, gint target_height,
                                   gint *width, gint *height, gboolean *graphics_mode);
/**
 * @brief Removes a specific rendered image from the preloader's cache.
 * 
 * This function deletes the specified image from both the cache hash table
 * and the LRU queue.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 * @param filepath The path of the image file to remove from cache.
 */
void preloader_cache_remove(ImagePreloader *preloader, const char *filepath);
/**
 * @brief Clears all entries from the preloader's cache.
 * 
 * This effectively empties the entire image cache.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 */
void preloader_cache_clear(ImagePreloader *preloader);
/**
 * @brief Performs cleanup on the preloader's cache, enforcing size limits.
 * 
 * This function is typically called internally by the preloader to remove
 * least recently used (LRU) items when the cache exceeds its configured
 * maximum size.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 */
void preloader_cache_cleanup(ImagePreloader *preloader);

// Status and control
/**
 * @brief Enables the preloader.
 * 
 * Sets the `enabled` flag to TRUE, allowing preload tasks to be processed.
 * This does not start the thread if it's stopped, but allows it to resume
 * if it was paused.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 */
void preloader_enable(ImagePreloader *preloader);
/**
 * @brief Disables the preloader.
 * 
 * Sets the `enabled` flag to FALSE, preventing any new preload tasks from
 * being processed until re-enabled. The worker thread might continue to
 * finish its current task before pausing.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 */
void preloader_disable(ImagePreloader *preloader);
/**
 * @brief Pauses the preloader's worker thread.
 * 
 * Sets the preloader's status to `PRELOADER_PAUSED`, causing the worker
 * thread to temporarily stop processing tasks until `preloader_resume` is called.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 */
void preloader_pause(ImagePreloader *preloader);
/**
 * @brief Resumes the preloader's worker thread if it was paused.
 * 
 * Sets the preloader's status back to `PRELOADER_ACTIVE` and signals the
 * worker thread to continue processing tasks.
 * 
 * @param preloader A pointer to the `ImagePreloader` instance.
 */
void preloader_resume(ImagePreloader *preloader);
// Worker thread function
/**
 * @brief The entry point function for the preloader's worker thread.
 * 
 * This function continuously dequeues preload tasks, processes them (renders
 * the image), and stores the result in the cache. It respects pause/stop
 * signals and manages thread synchronization.
 * 
 * @param data A `gpointer` to the `ImagePreloader` instance that this
 *             thread will manage.
 * @return A `gpointer` (always NULL upon thread exit).
 */
gpointer preloader_worker_thread(gpointer data);

#endif // PRELOADER_H
