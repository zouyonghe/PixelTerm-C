#ifndef APP_MODE_TRANSACTION_INTERNAL_H
#define APP_MODE_TRANSACTION_INTERNAL_H

#include "app.h"

typedef struct {
    AppMode mode;
    InputState input;
    gboolean info_visible, help_visible;
} ModeSnapshot;

static inline ModeSnapshot app_save_mode(const PixelTermApp *app) {
    return (ModeSnapshot){app->mode, app->input, app->info_visible, app->help_visible};
}

/* Restore only state changed by transition hooks. Playback stays stopped. */
static inline void app_restore_mode(PixelTermApp *app, ModeSnapshot saved) {
    app->mode = saved.mode;
    app->input = saved.input;
    app->info_visible = saved.info_visible;
    app->help_visible = saved.help_visible;
}

static inline ErrorCode app_try_enter_file_manager(PixelTermApp *app) {
    ModeSnapshot saved = app_save_mode(app);
    ErrorCode result = app_enter_file_manager(app);
    if (result != ERROR_NONE)
        app_restore_mode(app, saved);
    return result;
}

#endif
