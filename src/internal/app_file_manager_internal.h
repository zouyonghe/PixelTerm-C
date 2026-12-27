#ifndef APP_FILE_MANAGER_INTERNAL_H
#define APP_FILE_MANAGER_INTERNAL_H

#include "app.h"
#include <glib.h>

const gchar *app_file_manager_get_selected_path(PixelTermApp *app);
typedef enum {
    FM_FILE,
    FM_DIR,
    FM_UNCHECKED,
    FM_IMAGE,
    FM_VIDEO,
    FM_BOOK,
    FM_INVALID
} FileManagerKind;

typedef struct {
    gint64 size;
    FileManagerKind kind;
    gboolean scanned;
    gboolean has_media;
} FileManagerMetadata;
void app_file_manager_layout(const PixelTermApp *app,
                             gint total_entries,
                             gint *cols,
                             gint *visible_rows,
                             gint *total_rows);
void app_file_manager_adjust_scroll(PixelTermApp *app,
                                    gint total_entries,
                                    gint cols,
                                    gint visible_rows);

#endif
