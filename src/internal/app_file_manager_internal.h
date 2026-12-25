#ifndef APP_FILE_MANAGER_INTERNAL_H
#define APP_FILE_MANAGER_INTERNAL_H

#include "app.h"
#include <glib.h>

const gchar *app_file_manager_get_selected_path(PixelTermApp *app);
gchar* app_file_manager_display_name(const PixelTermApp *app, const gchar *entry, gboolean *is_directory);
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
