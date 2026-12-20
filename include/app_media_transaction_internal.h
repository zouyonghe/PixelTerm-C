#ifndef APP_MEDIA_TRANSACTION_INTERNAL_H
#define APP_MEDIA_TRANSACTION_INTERNAL_H

#include "app.h"
#include "preload_control.h"

/* Retain the old navigation and its worker until the first render succeeds. */
typedef struct {
    GList *files;
    gchar *directory;
    gint count, index;
    PreviewState preview;
    ReturnMode return_mode;
    AppMode mode;
    InputState input;
    gboolean info, help;
    ImagePreloader *preloader;
    gboolean enabled;
} MediaTransaction;

static inline MediaTransaction app_begin_media_change(PixelTermApp *app) {
    MediaTransaction old = {
        app->image_files, app->current_directory, app->total_images, app->current_index,
        app->preview, app->return_to_mode, app->mode, app->input, app->info_visible,
        app->help_visible, app->preloader, app->preload_enabled
    };
    app->image_files = NULL;
    app->current_directory = NULL;
    app->total_images = app->current_index = 0;
    app->preview.selected_link = NULL;
    app->preview.selected_link_index = -1;
    app->preloader = NULL;
    app->preload_enabled = FALSE;
    return old;
}

static inline void app_finish_media_change(PixelTermApp *app, MediaTransaction old, ErrorCode result) {
    app->preloader = old.preloader;
    app->preload_enabled = old.enabled;
    if (result == ERROR_NONE) {
        app_preloader_reset(app);
        g_list_free_full(old.files, g_free);
        g_free(old.directory);
        if (app->preload_enabled) (void)app_preloader_enable(app, TRUE);
        return;
    }
    g_list_free_full(app->image_files, g_free);
    g_free(app->current_directory);
    app->image_files = old.files;
    app->current_directory = old.directory;
    app->total_images = old.count;
    app->current_index = old.index;
    app->preview = old.preview;
    app->return_to_mode = old.return_mode;
    app_set_mode(app, old.mode);
    app->input = old.input;
    app->info_visible = old.info;
    app->help_visible = old.help;
}

#endif
