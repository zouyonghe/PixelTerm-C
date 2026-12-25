#ifndef APP_PREVIEW_TRANSACTION_INTERNAL_H
#define APP_PREVIEW_TRANSACTION_INTERNAL_H

#include "app.h"

/* Filtering owns its input list; retain the original until the first render succeeds. */
static inline ErrorCode app_enter_preview_and_render(PixelTermApp *app) {
    if (!app) return ERROR_MEMORY_ALLOC;
    PixelTermApp staged = *app;
    staged.image_files = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; app->image_files && i < app->image_files->len; i++)
        g_ptr_array_add(staged.image_files, g_strdup(g_ptr_array_index(app->image_files, i)));
    /* Keep the live preload queue untouched until output succeeds. */
    staged.preloader = NULL;
    staged.preload_enabled = FALSE;
    if (staged.return_to_mode == RETURN_MODE_PREVIEW_VIRTUAL)
        staged.return_to_mode = RETURN_MODE_PREVIEW;
    ErrorCode error = app_enter_preview(&staged);
    if (error == ERROR_NONE) error = app_render_preview_grid(&staged);
    if (error != ERROR_NONE) {
        g_ptr_array_free(staged.image_files, TRUE);
        app->needs_redraw = TRUE;
        app->needs_screen_clear = TRUE;
        return error;
    }
    staged.preloader = app->preloader;
    staged.preload_enabled = app->preload_enabled;
    if (app->preloader && app->preload_enabled) preloader_clear_queue(app->preloader);
    g_clear_pointer(&app->image_files, g_ptr_array_unref);
    *app = staged;
    return ERROR_NONE;
}

#endif
