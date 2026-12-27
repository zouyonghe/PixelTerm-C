#ifndef COMMON_H
#define COMMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <glib.h>
#include <chafa.h>
#include <gdk-pixbuf/gdk-pixbuf.h>

#include <stdbool.h>

#ifdef PIXELTERM_TSAN
/* Distribution GLib is not built with ThreadSanitizer instrumentation, so its
 * futex-backed GMutex operations do not establish happens-before edges for
 * project code. Add annotations only in TSan builds; normal builds continue to
 * call GLib directly with no wrapper overhead. */
void __tsan_acquire(void *addr);
void __tsan_release(void *addr);

static inline void pixelterm_tsan_mutex_lock(GMutex *mutex) {
    g_mutex_lock(mutex);
    __tsan_acquire(mutex);
}

static inline void pixelterm_tsan_mutex_unlock(GMutex *mutex) {
    __tsan_release(mutex);
    g_mutex_unlock(mutex);
}

static inline void pixelterm_tsan_cond_wait(GCond *cond, GMutex *mutex) {
    __tsan_release(mutex);
    g_cond_wait(cond, mutex);
    __tsan_acquire(mutex);
}

static inline gboolean pixelterm_tsan_cond_wait_until(GCond *cond,
                                                       GMutex *mutex,
                                                       gint64 end_time) {
    __tsan_release(mutex);
    gboolean signaled = g_cond_wait_until(cond, mutex, end_time);
    __tsan_acquire(mutex);
    return signaled;
}

#define g_mutex_lock(mutex) pixelterm_tsan_mutex_lock(mutex)
#define g_mutex_unlock(mutex) pixelterm_tsan_mutex_unlock(mutex)
#define g_cond_wait(cond, mutex) pixelterm_tsan_cond_wait(cond, mutex)
#define g_cond_wait_until(cond, mutex, end_time) \
    pixelterm_tsan_cond_wait_until(cond, mutex, end_time)
#endif

// Application constants
#define APP_NAME "PixelTerm-C"
#ifndef APP_VERSION
#define APP_VERSION "unknown"
#endif
#define MAX_PATH_LEN 4096
#define MAX_CACHE_SIZE 50
#define PRELOAD_QUEUE_SIZE 10
/* Shared single-buffer cap for decoded media from untrusted files. */
#define PIXELTERM_MAX_DECODED_BUFFER_BYTES ((gsize)512 * 1024 * 1024)
/* Shared decoded geometry cap to avoid expensive hostile media dimensions. */
#define PIXELTERM_MAX_DECODED_PIXELS (4096 * 4096)

// Supported image formats
extern const char* const SUPPORTED_EXTENSIONS[];

// Supported video formats
extern const char* const SUPPORTED_VIDEO_EXTENSIONS[];

// Supported book formats
extern const char* const SUPPORTED_BOOK_EXTENSIONS[];

// Key codes are defined in input.h as KeyCode enum

// Error codes
typedef enum {
    ERROR_NONE = 0,
    ERROR_FILE_NOT_FOUND,
    ERROR_INVALID_IMAGE,
    ERROR_MEMORY_ALLOC,
    ERROR_CHAFA_INIT,
    ERROR_THREAD_CREATE,
    ERROR_TERMINAL_SIZE,
    ERROR_INPUT_EOF,
    ERROR_HELP_EXIT,
    ERROR_VERSION_EXIT,
    ERROR_INVALID_ARGS,
    ERROR_OUTPUT_IO
} ErrorCode;

typedef enum {
    TEXT_SYMBOL_MODE_AUTO = 0,
    TEXT_SYMBOL_MODE_HALF,
    TEXT_SYMBOL_MODE_QUARTER
} TextSymbolMode;

typedef enum {
    COLOR_ENHANCE_OFF = 0,
    COLOR_ENHANCE_VIVID
} ColorEnhanceMode;

// Function declarations
/**
 * @brief Checks if a file is an image based on its file extension.
 * 
 * Compares the file's extension against a list of supported image extensions.
 * If no extension is found, it falls back to `is_image_by_content` to check
 * the file's magic numbers.
 * 
 * @param filename The path to the file.
 * @return `TRUE` if the file is identified as an image, `FALSE` otherwise.
 */
gboolean is_image_file(const char *filename);

/**
 * @brief Checks if a file is a video based on its file extension.
 *
 * @param filename The path to the file.
 * @return `TRUE` if the file is identified as a video, `FALSE` otherwise.
 */
gboolean is_video_file(const char *filename);

/**
 * @brief Checks if a file is an image or video based on its file extension.
 *
 * @param filename The path to the file.
 * @return `TRUE` if the file is identified as an image or video, `FALSE` otherwise.
 */
gboolean is_media_file(const char *filename);

/**
 * @brief Checks if a file has an extension known to be non-media (text, code, build, archive,
 * book).
 *
 * @param filename The path to the file.
 * @return `TRUE` if the extension is clearly unrelated to image/video media, `FALSE` otherwise.
 */
gboolean is_known_non_media_file(const char *filename);

/**
 * @brief Checks if a file is a valid video file (exists, non-zero size).
 *
 * @param filepath The path to the file.
 * @return `TRUE` if the file is deemed a valid video, `FALSE` otherwise.
 */
gboolean is_valid_video_file(const char *filepath);

/**
 * @brief Checks if a file is a valid image or video file.
 *
 * @param filepath The path to the file.
 * @return `TRUE` if the file is deemed a valid image or video, `FALSE` otherwise.
 */
gboolean is_valid_media_file(const char *filepath);

gboolean is_book_file(const char *filename);
gboolean is_valid_book_file(const char *filepath);

/**
 * @brief Checks if a file is an image by reading its magic numbers.
 * 
 * This function attempts to identify common image formats (JPEG, PNG, GIF,
 * WebP, BMP, TIFF) by inspecting the initial bytes (magic numbers) of the file.
 * This is useful for files without a recognizable extension.
 * 
 * @param filepath The path to the file.
 * @return `TRUE` if the file's content suggests it's a supported image format, `FALSE` otherwise.
 */
gboolean is_image_by_content(const char *filepath);

/**
 * @brief Performs a comprehensive check to determine if a file is a valid image.
 * 
 * This function verifies if the file exists, has a non-zero size, and
 * its content (magic numbers) indicates it's a supported image format.
 * It combines checks from `file_exists`, `get_file_size`, and `is_image_by_content`.
 * 
 * @param filepath The path to the file.
 * @return `TRUE` if the file is deemed a valid and supported image, `FALSE` otherwise.
 */
gboolean is_valid_image_file(const char *filepath);
/**
 * @brief Checks if a file is a likely animated image (e.g., GIF, WebP, APNG, multi-page TIFF).
 *
 * Uses lightweight header checks where possible to avoid unnecessary full decoding.
 *
 * @param filepath The path to the file.
 * @return `TRUE` if the file is a candidate for animation playback, `FALSE` otherwise.
 */
gboolean is_animated_image_candidate(const char *filepath);
/**
 * @brief Retrieves the file extension from a given filename.
 * 
 * The function returns a pointer to the start of the extension (including the '.')
 * within the provided filename string. It handles cases where there is no extension
 * or the filename starts with a dot.
 * 
 * @param filename The full path or name of the file.
 * @return A const pointer to the file extension (e.g., ".png"), or NULL if no
 *         extension is found or the filename is invalid. The returned pointer
 *         points into the original string and should not be freed.
 */
const char* get_file_extension(const char *filename);
/**
 * @brief Checks if a file or directory exists at the specified path.
 * 
 * This function uses `stat` to determine the existence of a file system entry.
 * 
 * @param path The path to the file or directory.
 * @return `TRUE` if the file or directory exists, `FALSE` otherwise.
 */
gboolean file_exists(const char *path);
/**
 * @brief Retrieves the size of a file in bytes.
 * 
 * @param path The path to the file.
 * @return The size of the file in bytes on success, or -1 if the file
 *         does not exist or its size cannot be determined.
 */
gint64 get_file_size(const char *path);
/**
 * @brief Retrieves the last modification time of a file.
 * 
 * @param path The path to the file.
 * @return The modification time as a `gint64` (seconds since epoch) on success,
 *         or -1 if the file does not exist or its modification time cannot be determined.
 */
gint64 get_file_mtime(const char *path);
/**
 * @brief Frees a dynamically allocated string and sets its pointer to NULL.
 * 
 * This is a utility function often used with `g_auto_free` or similar
 * cleanup mechanisms to safely free `gchar*` allocated strings.
 * 
 * @param str A pointer to the `gchar*` variable to be freed and nulled.
 */
void cleanup_string(gchar **str);
/**
 * @brief Frees a GString and sets its pointer to NULL.
 * 
 * This is a utility function often used with `g_auto_free` or similar
 * cleanup mechanisms to safely free `GString` instances.
 * 
 * @param str A pointer to the `GString*` variable to be freed and nulled.
 */
void cleanup_gstring(GString **str);

// Terminal utilities
/**
 * @brief Retrieves the current dimensions of the terminal in characters.
 * 
 * Uses `ioctl` with `TIOCGWINSZ` to get the terminal's width and height.
 * Provides fallback default values if `ioctl` fails.
 * 
 * @param width A pointer to an integer where the terminal width will be stored.
 * @param height A pointer to an integer where the terminal height will be stored.
 */
void get_terminal_size(gint *width, gint *height);
/**
 * @brief Retrieves the current dimensions of the terminal in characters and pixels.
 * 
 * Reuses a snapshot for up to 100 ms. A successful `get_terminal_size()`
 * refreshes it immediately, including pixel-only changes.
 * It also tries to get pixel dimensions, with sanity checks.
 * 
 * @param width A pointer to an integer where the terminal width (in characters) will be stored.
 * @param height A pointer to an integer where the terminal height (in characters) will be stored.
 * @param pixel_width A pointer to an integer where the terminal width (in pixels) will be stored, or -1 if unavailable.
 * @param pixel_height A pointer to an integer where the terminal height (in pixels) will be stored, or -1 if unavailable.
 */
void get_terminal_size_pixels(gint *width, gint *height, gint *pixel_width, gint *pixel_height);
/**
 * @brief Derives the dimensions of a single terminal character cell in pixels.
 * 
 * Attempts to calculate cell dimensions using `get_terminal_size_pixels`.
 * Falls back to default values (e.g., 10x20 pixels) if pixel metrics are unavailable
 * or invalid.
 * 
 * @param cell_width A pointer to an integer where the cell width (in pixels) will be stored.
 * @param cell_height A pointer to an integer where the cell height (in pixels) will be stored.
 */
void get_terminal_cell_geometry(gint *cell_width, gint *cell_height);
/**
 * @brief Retrieves terminal cell dimensions and aspect ratio from one cached size query.
 *
 * Any output pointer may be NULL. Falls back to default metrics when pixel dimensions
 * are unavailable or invalid.
 *
 * @param cell_width A pointer to receive the cell width in pixels, or NULL.
 * @param cell_height A pointer to receive the cell height in pixels, or NULL.
 * @param aspect_ratio A pointer to receive the cell width/height ratio, or NULL.
 */
void get_terminal_cell_metrics(gint *cell_width, gint *cell_height, gdouble *aspect_ratio);
/**
 * @brief Calculates the aspect ratio of a single terminal character cell.
 * 
 * Determines the ratio of `cell_width / cell_height` using pixel dimensions
 * obtained from `get_terminal_size_pixels`. Provides a reasonable fallback
 * value if pixel metrics are not available or are nonsensical.
 * 
 * @return The aspect ratio (width / height) of a terminal character cell.
 */
gdouble get_terminal_cell_aspect_ratio(void);
// Error handling utilities
/**
 * @brief Converts an `ErrorCode` enum value to a human-readable string.
 * 
 * @param error The `ErrorCode` value to convert.
 * @return A constant string describing the error, or "Unknown error" if
 *         the code is not recognized. The returned string should not be freed.
 */
const gchar* error_code_to_string(ErrorCode error);

#endif // COMMON_H
