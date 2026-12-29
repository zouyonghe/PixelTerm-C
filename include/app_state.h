#ifndef APP_STATE_H
#define APP_STATE_H

#include "book.h"
#include "common.h"
#include "gif_player.h"
#include "kitty_transfer.h"
#include "preloader.h"
#include "render_profile.h"
#include "video_player.h"

#define APP_VIDEO_SCALE_MIN 0.3
#define APP_VIDEO_SCALE_MAX 1.5

typedef enum {
    RETURN_MODE_NONE = -1,
    RETURN_MODE_SINGLE = 0,
    RETURN_MODE_PREVIEW = 1,
    RETURN_MODE_PREVIEW_VIRTUAL = 2
} ReturnMode;

typedef enum {
    APP_MODE_SINGLE = 0,
    APP_MODE_PREVIEW,
    APP_MODE_FILE_MANAGER,
    APP_MODE_BOOK,
    APP_MODE_BOOK_PREVIEW
} AppMode;

typedef struct {
    gboolean preload_enabled;
    gboolean alt_screen_enabled;
    gboolean clear_workaround_enabled;
    RenderProfile render_profile;
} AppConfig;

typedef struct {
    gint selected;
    gint scroll;
    gint zoom;
} PreviewState;

typedef struct {
    gchar *directory;
    GPtrArray *entries;
    gint entries_count;
    GHashTable *directory_media_cache;  // Lazy summaries for this listing only
    gint selected_entry;
    gint scroll_offset;
    gint previous_selected_entry;
} FileManagerState;

typedef struct {
    BookDocument *doc;
    struct BookCache *cache;
    gchar *path;
    gint page;
    gint page_count;
    gint preview_selected;
    gint preview_scroll;
    gint preview_zoom;
    gboolean jump_active;
    gboolean jump_dirty;
    gint jump_len;
    char jump_buf[16];
    BookToc *toc;
    gint toc_selected;
    gint toc_scroll;
    gboolean toc_visible;
} BookState;

typedef struct {
    gboolean pending;
    gboolean reverse;
    gint64 pending_time;
    gint x;
    gint y;
} ClickTracker;

typedef struct {
    ClickTracker single_click;
    ClickTracker preview_click;
    ClickTracker file_manager_click;
    gint last_mouse_x;
    gint last_mouse_y;
} InputState;

typedef struct {
    gboolean render_request;
    gboolean image_pending;
    gboolean render_force_sync;
    gint image_index;
    gchar *image_path;
} AsyncState;

// Main application structure
typedef struct {
    // File management
    GPtrArray *image_files;
    gchar *current_directory;
    gint current_index;
    gint total_images;

    // Preloading
    ImagePreloader *preloader;
    gint event_wakeup_fd;  // Reactor write descriptor; 0 until the event loop starts.

    // Animation support
    GifPlayer *gif_player;
    VideoPlayer *video_player;
    gboolean video_progress_active;
    gint64 video_progress_seconds;
    gint video_progress_filled_cells;
    gboolean video_progress_drawn;
    gint video_progress_row, video_progress_first_col, video_progress_cells;
    gboolean video_progress_dirty;

    // Application state
    gboolean running;
    gboolean info_visible;  // Track if info is currently displayed
    gboolean help_visible;  // Track if help overlay is currently displayed
    gboolean ui_text_hidden; // Hide all UI text overlays (single/preview)
    gboolean show_fps; // Toggle FPS overlay in video view
    gdouble video_scale; // Scale factor for video render size
    gboolean video_was_playing_before_resize;
    gboolean preserve_media_pause_on_redraw;
    gboolean clear_workaround_enabled; // Enable double-clear workaround on full refresh
    gboolean preload_enabled;
    RenderProfile render_profile;
    gboolean needs_redraw;
    AppMode mode;  // Current UI mode (single/preview/file manager/book)
    gboolean show_hidden_files;  // Toggle visibility of dotfiles in file manager
    ReturnMode return_to_mode;   // Return mode after file manager
    gboolean suppress_full_clear; // Skip full clear on next single-image refresh
    gboolean delete_pending;     // Awaiting delete confirmation
    gint64 delete_deadline_us;
    gchar *delete_pending_filepath;
    gint delete_pending_fd;
    dev_t delete_pending_parent_device;
    ino_t delete_pending_parent_inode;
    gboolean delete_pending_identity_valid;
    GPtrArray *delete_recovery_paths;
    gint last_render_top_row;    // Single-view image top row for overlays
    gint last_render_height;     // Single-view image height for overlays
    gdouble image_zoom;          // Zoom factor for single image view
    gdouble image_pan_x;         // Pan offset in pixels for zoomed single image view
    gdouble image_pan_y;
    gint image_view_left_col;    // Single image render left column
    gint image_view_top_row;     // Single image render top row
    gint image_view_width;       // Single image render width in cells
    gint image_view_height;      // Single image render height in cells
    gint image_viewport_px_w;    // Single image viewport width in pixels
    gint image_viewport_px_h;    // Single image viewport height in pixels
    ImageRenderer *still_renderer;
    GdkPixbuf *image_source_cache;
    gchar *image_source_cache_path;
    PreloadFileSignature image_source_cache_signature;

    // Terminal info
    gint term_width;
    gint term_height;

    // Error handling
    ErrorCode last_error;

    // File manager state
    FileManagerState file_manager;

    // Preview grid state
    PreviewState preview;
    GPtrArray *preview_pending_files; /* Identity only; owned by image_files. */
    gint preview_pending_scroll, preview_pending_zoom;
    gint preview_pending_width, preview_pending_height;
    gint preview_pending_total;
    gboolean preview_pending_ui_hidden;
    gboolean needs_screen_clear; // Flag to indicate if screen needs full clear

    // Book state
    BookState book;

    // Input state
    InputState input;

    // Async rendering state
    AsyncState async;
} PixelTermApp;

static inline gboolean app_is_mode(const PixelTermApp *app, AppMode mode) {
    return app && app->mode == mode;
}

static inline gboolean app_is_single_mode(const PixelTermApp *app) {
    return app_is_mode(app, APP_MODE_SINGLE);
}

static inline gboolean app_is_preview_mode(const PixelTermApp *app) {
    return app_is_mode(app, APP_MODE_PREVIEW);
}

static inline gboolean app_is_file_manager_mode(const PixelTermApp *app) {
    return app_is_mode(app, APP_MODE_FILE_MANAGER);
}

static inline gboolean app_is_book_mode(const PixelTermApp *app) {
    return app_is_mode(app, APP_MODE_BOOK);
}

static inline gboolean app_is_book_preview_mode(const PixelTermApp *app) {
    return app_is_mode(app, APP_MODE_BOOK_PREVIEW);
}

#endif // APP_STATE_H
