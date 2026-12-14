#define _GNU_SOURCE
#define _DARWIN_C_SOURCE

#include "app.h"

#include "book.h"
#include "browser.h"
#include "preload_control.h"
#include "app_single_render_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static GList* app_get_current_image_link(const PixelTermApp *app) {
    if (!app || !app->image_files || app->current_index < 0) {
        return NULL;
    }
    if (app->total_images > 0 && app->current_index >= app->total_images) {
        return NULL;
    }

    GList *cursor = app->preview.selected_link;
    gint idx = app->preview.selected_link_index;
    if (!cursor || idx < 0) {
        cursor = app->image_files;
        idx = 0;
    }

    while (cursor && idx < app->current_index) {
        cursor = cursor->next;
        idx++;
    }
    while (cursor && idx > app->current_index) {
        cursor = cursor->prev;
        idx--;
    }
    if (cursor && idx == app->current_index) {
        return cursor;
    }

    cursor = app->image_files;
    idx = 0;
    while (cursor && idx < app->current_index) {
        cursor = cursor->next;
        idx++;
    }
    return (cursor && idx == app->current_index) ? cursor : NULL;
}

static gint app_find_file_index(GList *files, const char *filepath) {
    gchar *target_canonical = g_canonicalize_filename(filepath, NULL);
    gchar *target_basename = g_path_get_basename(filepath);
    gint found_index = -1;
    gint idx = 0;
    for (GList *cur = files; cur; cur = cur->next, idx++) {
        gchar *current_canonical = g_canonicalize_filename(cur->data, NULL);
        gboolean match = g_strcmp0(current_canonical, target_canonical) == 0;
        g_free(current_canonical);
        if (match) {
            found_index = idx;
            break;
        }
    }
    if (found_index < 0) {
        idx = 0;
        for (GList *cur = files; cur; cur = cur->next, idx++) {
            gchar *current_basename = g_path_get_basename(cur->data);
            gboolean match = g_strcmp0(current_basename, target_basename) == 0;
            g_free(current_basename);
            if (match) {
                found_index = idx;
                break;
            }
        }
    }
    g_free(target_canonical);
    g_free(target_basename);
    return found_index;
}

static gpointer app_copy_file_path(gconstpointer path, gpointer unused) {
    (void)unused;
    return g_strdup(path);
}

static ErrorCode app_load_directory_selected(PixelTermApp *app, const char *directory,
                                             const char *filepath) {
    if (!app || !directory) {
        return ERROR_FILE_NOT_FOUND;
    }

    // Scan directory for image files
    FileBrowser *browser = browser_create();
    if (!browser) {
        return ERROR_MEMORY_ALLOC;
    }

    ErrorCode error = browser_scan_directory(browser, directory);
    if (error != ERROR_NONE) {
        browser_destroy(browser);
        return error;
    }

    GList *file_list_from_browser = browser_get_all_files(browser);
    gint browser_total = browser_get_total_files(browser);
    gchar *normalized_dir = g_canonicalize_filename(directory, NULL);
    GList *image_files = g_list_copy_deep(file_list_from_browser, app_copy_file_path, NULL);
    browser_destroy(browser);

    gint selected_index = filepath ? app_find_file_index(image_files, filepath) : 0;
    if (selected_index < 0) {
        g_list_free_full(image_files, g_free);
        g_free(normalized_dir);
        return ERROR_FILE_NOT_FOUND;
    }

    /* Commit only after scanning and copying succeed; directory may alias current_directory. */
    app_preloader_reset(app);
    g_list_free_full(app->image_files, g_free);
    g_free(app->current_directory);
    app->current_directory = normalized_dir;
    app->image_files = image_files;
    app->total_images = browser_total;
    app->current_index = selected_index;
    app->preview.selected_link = app->image_files;
    app->preview.selected_link_index = app->image_files ? 0 : -1;

    // Note: We return ERROR_NONE even if no images are found
    // The caller should check app_has_images() to handle this case

    // Start preloading if enabled
    if (app->preload_enabled) {
        (void)app_preloader_enable(app, TRUE);
    }

    return ERROR_NONE;
}

ErrorCode app_load_directory(PixelTermApp *app, const char *directory) {
    return app_load_directory_selected(app, directory, NULL);
}

ErrorCode app_load_single_file(PixelTermApp *app, const char *filepath) {
    if (!app || !filepath) {
        return ERROR_FILE_NOT_FOUND;
    }

    if (!file_exists(filepath)) {
        return ERROR_FILE_NOT_FOUND;
    }

    // Check if the file is a valid image/video file
    if (!is_valid_media_file(filepath)) {
        return ERROR_INVALID_IMAGE;
    }

    // Get directory from file path
    gchar *directory = g_path_get_dirname(filepath);
    if (!directory) {
        return ERROR_FILE_NOT_FOUND;
    }

    // Load the directory
    ErrorCode error = app_load_directory_selected(app, directory, filepath);
    g_free(directory); // Free early to avoid memory leak

    if (error != ERROR_NONE) {
        return error;
    }

    app->needs_redraw = TRUE;
    app->info_visible = FALSE;
    app->return_to_mode = RETURN_MODE_SINGLE;
    app->image_zoom = 1.0;
    app->image_pan_x = 0.0;
    app->image_pan_y = 0.0;

    return ERROR_NONE;
}

ErrorCode app_open_book(PixelTermApp *app, const char *filepath) {
    if (!app || !filepath) {
        return ERROR_FILE_NOT_FOUND;
    }
    if (!is_valid_book_file(filepath)) {
        return ERROR_INVALID_IMAGE;
    }

    ErrorCode open_err = ERROR_NONE;
    BookDocument *doc = book_open(filepath, &open_err);
    if (!doc) {
        return open_err != ERROR_NONE ? open_err : ERROR_INVALID_IMAGE;
    }

    /* filepath may alias the current book's path or current_directory. */
    gchar *path = g_strdup(filepath);
    gchar *directory = g_path_get_dirname(filepath);
    app_close_book(app);
    app->book.doc = doc;
    app->book.path = path;
    app->book.page_count = book_get_page_count(doc);
    app->book.page = 0;
    app->book.preview_selected = 0;
    app->book.preview_scroll = 0;
    app->book.preview_zoom = 0;
    app->book.toc = book_load_toc(doc);
    app->book.toc_selected = 0;
    app->book.toc_scroll = 0;
    app->book.toc_visible = FALSE;

    g_free(app->current_directory);
    app->current_directory = directory;

    return ERROR_NONE;
}

void app_close_book(PixelTermApp *app) {
    if (!app) {
        return;
    }
    if (app->book.doc) {
        book_close(app->book.doc);
        app->book.doc = NULL;
    }
    g_clear_pointer(&app->book.path, g_free);
    app->book.page = 0;
    app->book.page_count = 0;
    app->book.preview_selected = 0;
    app->book.preview_scroll = 0;
    app->book.preview_zoom = 0;
    app->book.jump_active = FALSE;
    app->book.jump_dirty = FALSE;
    app->book.jump_len = 0;
    app->book.jump_buf[0] = '\0';
    if (app->book.toc) {
        book_toc_free(app->book.toc);
        app->book.toc = NULL;
    }
    app->book.toc_selected = 0;
    app->book.toc_scroll = 0;
    app->book.toc_visible = FALSE;
    (void)app_transition_mode(app, APP_MODE_SINGLE);
}

ErrorCode app_next_image(PixelTermApp *app) {
    if (!app || !app_has_images(app)) {
        return ERROR_INVALID_IMAGE;
    }

    // Store the old index to check if it actually changes
    gint old_index = app->current_index;

    if (app->current_index < app->total_images - 1) {
        app->current_index++;
    } else {
        // Wrap around to first image
        app->current_index = 0;
    }

    // Only redraw if the index actually changed
    if (old_index != app->current_index) {
        app->needs_redraw = TRUE;
        app->info_visible = FALSE;  // Reset info visibility when switching images
        app->help_visible = FALSE;  // Reset help overlay so rendering returns to the active protocol
        app->image_zoom = 1.0;
        app->image_pan_x = 0.0;
        app->image_pan_y = 0.0;

        // Update preload tasks for new position
        app_preloader_queue_directory(app);
    }

    return ERROR_NONE;
}

ErrorCode app_previous_image(PixelTermApp *app) {
    if (!app || !app_has_images(app)) {
        return ERROR_INVALID_IMAGE;
    }

    // Store the old index to check if it actually changes
    gint old_index = app->current_index;

    if (app->current_index > 0) {
        app->current_index--;
    } else {
        // Wrap around to last image
        app->current_index = app->total_images - 1;
    }

    // Only redraw if the index actually changed
    if (old_index != app->current_index) {
        app->needs_redraw = TRUE;
        app->info_visible = FALSE;  // Reset info visibility when switching images
        app->help_visible = FALSE;  // Reset help overlay so rendering returns to the active protocol
        app->image_zoom = 1.0;
        app->image_pan_x = 0.0;
        app->image_pan_y = 0.0;

        // Update preload tasks for new position
        app_preloader_queue_directory(app);
    }

    return ERROR_NONE;
}

ErrorCode app_goto_image(PixelTermApp *app, gint index) {
    if (!app || !app_has_images(app)) {
        return ERROR_INVALID_IMAGE;
    }

    if (index >= 0 && index < app->total_images) {
        // Only redraw if the index actually changes
        if (app->current_index != index) {
            app->current_index = index;
            app->needs_redraw = TRUE;
            app->info_visible = FALSE;  // Reset info visibility when switching images
            app->help_visible = FALSE;  // Reset help overlay so rendering returns to the active protocol
            app->image_zoom = 1.0;
            app->image_pan_x = 0.0;
            app->image_pan_y = 0.0;

            // Update preload tasks for new position
            app_preloader_queue_directory(app);
        }

        return ERROR_NONE;
    }

    return ERROR_INVALID_IMAGE;
}

static int app_restore_staged_entry(int staging, int dir, const char *name) {
#if defined(__linux__) && defined(RENAME_NOREPLACE)
    if (renameat2(staging, name, dir, name, RENAME_NOREPLACE) == 0) return 0;
    if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP) return -1;
#elif defined(__APPLE__) && defined(RENAME_EXCL)
    if (renameatx_np(staging, name, dir, name, RENAME_EXCL) == 0) return 0;
    if (errno != ENOTSUP && errno != EINVAL) return -1;
#endif
    /* Without exclusive rename or hard links, the caller retains the staged entry
     * and reports its recovery path. Plain rename could overwrite a new file. */
    if (linkat(staging, name, dir, name, 0) != 0) return -1;
    return unlinkat(staging, name, 0);
}

static int app_remove_confirmed_file(PixelTermApp *app, const char *parent, const char *name) {
#if defined(O_SEARCH)
    int dir = open(parent, O_SEARCH | O_DIRECTORY | O_CLOEXEC);
#elif defined(O_PATH)
    int dir = open(parent, O_PATH | O_DIRECTORY | O_CLOEXEC);
#elif defined(O_EXEC)
    int dir = open(parent, O_EXEC | O_DIRECTORY | O_CLOEXEC);
#else
    int dir = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
#endif
    if (dir < 0) return errno;

    int error = 0;
    struct stat st, parent_st, confirmed;
    if (fstat(app->delete_pending_fd, &confirmed) != 0 || fstat(dir, &parent_st) != 0 ||
        fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        error = errno;
    } else if (st.st_dev != confirmed.st_dev || st.st_ino != confirmed.st_ino ||
               parent_st.st_dev != app->delete_pending_parent_device ||
               parent_st.st_ino != app->delete_pending_parent_inode) {
        error = ESTALE;
    } else if (!S_ISREG(st.st_mode)) {
        error = S_ISLNK(st.st_mode) ? ELOOP : EPERM;
    }
    if (error) {
        close(dir);
        return error;
    }

    gchar *uuid = g_uuid_string_random();
    gchar *holding = g_strconcat(".pixelterm-delete-", uuid, NULL);
    g_free(uuid);
    if (mkdirat(dir, holding, 0700) != 0) {
        error = errno;
        goto done;
    }
    int staging = openat(dir, holding, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    gboolean retained = FALSE;
    struct stat staging_st;
    if (staging < 0) {
        error = errno;
    } else if (fstat(staging, &staging_st) != 0) {
        error = errno;
    } else if (staging_st.st_uid != geteuid() || (staging_st.st_mode & 077) != 0) {
        error = EPERM;
        retained = TRUE;
    } else if (renameat(dir, name, staging, name) != 0) {
        error = errno;
    } else {
        /* Validate the entry we actually moved, inside a private directory. */
        struct stat moved;
        if (fstatat(staging, name, &moved, AT_SYMLINK_NOFOLLOW) != 0) {
            error = errno;
        } else if (moved.st_dev != st.st_dev || moved.st_ino != st.st_ino) {
            error = ESTALE;
        } else if (unlinkat(staging, name, 0) != 0) {
            error = errno;
        }
        if (error) {
            /* Restore without overwriting anything created at the original name. */
            retained = app_restore_staged_entry(staging, dir, name) != 0;
            if (retained) {
                if (!app->delete_recovery_paths) {
                    app->delete_recovery_paths = g_ptr_array_new_with_free_func(g_free);
                }
                g_ptr_array_add(app->delete_recovery_paths,
                                g_build_filename(parent, holding, name, NULL));
            }
        }
    }
    if (staging >= 0) close(staging);
    if (!retained) (void)unlinkat(dir, holding, AT_REMOVEDIR);

done:
    close(dir);
    g_free(holding);
    return error;
}

ErrorCode app_delete_current_image(PixelTermApp *app, gint *out_errno) {
    if (!out_errno) return ERROR_INVALID_ARGS;
    *out_errno = 0;
    if (!app) {
        return ERROR_INVALID_IMAGE;
    }
    if (!app_has_images(app)) {
        return ERROR_INVALID_IMAGE;
    }

    GList *current_link = app_get_current_image_link(app);
    const gchar *filepath = current_link ? (const gchar*)current_link->data : NULL;
    if (!filepath) {
        return ERROR_FILE_NOT_FOUND;
    }

    if (!app->delete_pending || !app->delete_pending_identity_valid ||
        g_strcmp0(app->delete_pending_filepath, filepath) != 0) {
        *out_errno = ESTALE;
        return ERROR_INVALID_IMAGE;
    }
    gchar *parent = g_path_get_dirname(filepath);
    gchar *canonical_parent = g_canonicalize_filename(parent, NULL);
    gchar *canonical_dir = app->current_directory ? g_canonicalize_filename(app->current_directory, NULL)
                                                  : g_get_current_dir();
    gboolean allowed = g_strcmp0(canonical_parent, canonical_dir) == 0;
    g_free(canonical_parent);
    g_free(canonical_dir);
    if (!allowed) {
        g_free(parent);
        *out_errno = EPERM;
        return ERROR_INVALID_IMAGE;
    }

    gchar *name = g_path_get_basename(filepath);
    gint fs_error = app_remove_confirmed_file(app, parent, name);
    g_free(name);
    g_free(parent);
    if (fs_error) {
        *out_errno = fs_error;
        return fs_error == ESTALE || fs_error == ELOOP
            ? ERROR_INVALID_IMAGE : ERROR_FILE_NOT_FOUND;
    }
    app_clear_async_render_state(app);
    app->async.render_request = FALSE;
    app->async.render_force_sync = FALSE;
    // Remove from file list
    if (current_link) {
        // Remove from preload cache
        if (app->preloader && app->preload_enabled) {
            preloader_cache_remove(app->preloader, (const char*)current_link->data);
        }

        g_free(current_link->data);
        app->image_files = g_list_delete_link(app->image_files, current_link);
        app->total_images--;
        app->preview.selected_link = NULL;
        app->preview.selected_link_index = -1;

        // Adjust index if necessary
        if (app->current_index >= app->total_images && app->current_index > 0) {
            app->current_index--;
        }

        // Update preload tasks after deletion
        app_preloader_queue_directory(app);
    }

    app->needs_redraw = TRUE;
    return ERROR_NONE;
}

gint app_get_current_index(const PixelTermApp *app) {
    return app ? app->current_index : -1;
}

gint app_get_total_images(const PixelTermApp *app) {
    return app ? app->total_images : 0;
}

const gchar* app_get_current_filepath(const PixelTermApp *app) {
    GList *current_link = app_get_current_image_link(app);
    return current_link ? (const gchar*)current_link->data : NULL;
}

gboolean app_has_images(const PixelTermApp *app) {
    return app && app->image_files && app->total_images > 0;
}
