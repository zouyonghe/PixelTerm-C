#include "browser.h"
#include "renderer.h"
#include "text_utils.h"

#include <dirent.h>
#include <errno.h>

static GList* browser_find_link_with_hint(const FileBrowser *browser, gint target_index) {
    if (!browser || !browser->image_files || target_index < 0 || target_index >= browser->total_files) {
        return NULL;
    }

    GList *cursor = browser->current;
    gint idx = browser->current_index;
    if (!cursor || idx < 0 || idx >= browser->total_files) {
        cursor = browser->image_files;
        idx = 0;
    }

    while (cursor && idx < target_index) {
        cursor = cursor->next;
        idx++;
    }
    while (cursor && idx > target_index) {
        cursor = cursor->prev;
        idx--;
    }
    if (cursor && idx == target_index) {
        return cursor;
    }

    cursor = browser->image_files;
    idx = 0;
    while (cursor && idx < target_index) {
        cursor = cursor->next;
        idx++;
    }
    return (cursor && idx == target_index) ? cursor : NULL;
}

// Create a new file browser
FileBrowser* browser_create(void) {
    FileBrowser *browser = g_new0(FileBrowser, 1);
    if (!browser) {
        return NULL;
    }

    browser->directory_path = NULL;
    browser->image_files = NULL;
    browser->current = NULL;
    browser->current_index = -1;
    browser->total_files = 0;

    return browser;
}

// Destroy file browser and free resources
void browser_destroy(FileBrowser *browser) {
    if (!browser) {
        return;
    }

    g_free(browser->directory_path);

    if (browser->image_files) {
        g_list_free_full(browser->image_files, (GDestroyNotify)g_free);
    }

    g_free(browser);
}

// Scan directory for image files
ErrorCode browser_scan_directory(FileBrowser *browser, const char *directory) {
    if (!browser || !directory) {
        return ERROR_FILE_NOT_FOUND;
    }

    DIR *dir = opendir(directory);
    if (!dir) {
        return ERROR_FILE_NOT_FOUND;
    }

    // Collect all files
    GList *all_files = NULL;
    gint media_count = 0;
    int read_error;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            read_error = errno;
            break;
        }
        if (g_str_equal(entry->d_name, ".") || g_str_equal(entry->d_name, "..")) continue;
#ifdef DT_UNKNOWN
        if (entry->d_type != DT_REG && entry->d_type != DT_LNK && entry->d_type != DT_UNKNOWN) continue;
#endif
        gchar *full_path = g_build_filename(directory, entry->d_name, NULL);

        // The validator follows symlinks and checks type and size with one stat.
        if (is_valid_media_file(full_path)) {
            all_files = g_list_prepend(all_files, full_path);
            media_count++;
        } else {
            g_free(full_path);
        }
    }

    closedir(dir);
    if (read_error) {
        g_list_free_full(all_files, g_free);
        return ERROR_FILE_NOT_FOUND;
    }

    // Sort files alphabetically
    all_files = g_list_sort(all_files, compare_path_basenames_aabb);

    /* The input path may be borrowed from the existing browser state. */
    gchar *new_directory = g_strdup(directory);
    g_free(browser->directory_path);
    g_list_free_full(browser->image_files, g_free);
    browser->directory_path = new_directory;
    browser->image_files = all_files;
    browser->current = browser->image_files;
    browser->current_index = browser->current ? 0 : -1;
    browser->total_files = media_count;

    return ERROR_NONE;
}

// Navigate to next file
ErrorCode browser_next_file(FileBrowser *browser) {
    if (!browser || !browser->current) {
        return ERROR_INVALID_IMAGE;
    }

    if (browser->current->next) {
        browser->current = browser->current->next;
        browser->current_index++;
        return ERROR_NONE;
    }

    return ERROR_INVALID_IMAGE;
}

// Navigate to previous file
ErrorCode browser_previous_file(FileBrowser *browser) {
    if (!browser || !browser->current) {
        return ERROR_INVALID_IMAGE;
    }

    if (browser->current->prev) {
        browser->current = browser->current->prev;
        browser->current_index--;
        return ERROR_NONE;
    }

    return ERROR_INVALID_IMAGE;
}

// Go to file by index
ErrorCode browser_goto_index(FileBrowser *browser, gint index) {
    if (!browser || !browser->image_files) {
        return ERROR_INVALID_IMAGE;
    }

    if (index < 0 || index >= browser->total_files) {
        return ERROR_INVALID_IMAGE;
    }

    GList *target = browser_find_link_with_hint(browser, index);
    if (!target) {
        return ERROR_INVALID_IMAGE;
    }

    browser->current = target;
    browser->current_index = index;
    return ERROR_NONE;
}

// Go to file by filename
ErrorCode browser_goto_filename(FileBrowser *browser, const char *filename) {
    if (!browser || !browser->image_files || !filename) {
        return ERROR_INVALID_IMAGE;
    }

    GList *current = browser->image_files;
    gchar *target_basename = g_path_get_basename(filename);

    gint idx = 0;
    while (current) {
        gchar *current_file = (gchar*)current->data;
        gchar *current_basename = g_path_get_basename(current_file);

        gboolean match = (g_strcmp0(current_basename, target_basename) == 0);
        g_free(current_basename);

        if (match) {
            browser->current = current;
            browser->current_index = idx;
            g_free(target_basename);
            return ERROR_NONE;
        }

        current = g_list_next(current);
        idx++;
    }

    g_free(target_basename);
    return ERROR_INVALID_IMAGE;
}

// Get current file path
const gchar* browser_get_current_file(const FileBrowser *browser) {
    if (!browser || !browser->current) {
        return NULL;
    }

    return (const gchar*)browser->current->data;
}

// Get directory path
const gchar* browser_get_directory(const FileBrowser *browser) {
    return browser ? browser->directory_path : NULL;
}

// Get current index
gint browser_get_current_index(const FileBrowser *browser) {
    if (!browser || !browser->image_files || !browser->current) {
        return -1;
    }

    return browser->current_index;
}

// Get total files count
gint browser_get_total_files(const FileBrowser *browser) {
    return browser ? browser->total_files : 0;
}

// Check if browser has files
gboolean browser_has_files(const FileBrowser *browser) {
    return browser && browser->image_files && browser->total_files > 0;
}

// Delete current file
ErrorCode browser_delete_current_file(FileBrowser *browser) {
    if (!browser || !browser->current) {
        return ERROR_INVALID_IMAGE;
    }

    const gchar *filepath = browser_get_current_file(browser);
    if (!filepath) {
        return ERROR_FILE_NOT_FOUND;
    }

    // Remove file from filesystem
    if (unlink(filepath) != 0) {
        return ERROR_FILE_NOT_FOUND;
    }

    // Remove from list
    GList *to_remove = browser->current;
    gchar *file_data = (gchar*)to_remove->data;

    // Update current pointer
    if (to_remove->prev) {
        browser->current = to_remove->prev;
        browser->current_index--;
    } else if (to_remove->next) {
        browser->current = to_remove->next;
        browser->current_index = 0;
    } else {
        browser->current = NULL;
        browser->current_index = -1;
    }

    // Remove from list and free memory
    browser->image_files = g_list_delete_link(browser->image_files, to_remove);
    browser->total_files--;
    if (browser->total_files <= 0) {
        browser->current = NULL;
        browser->current_index = -1;
        browser->total_files = 0;
    }
    g_free(file_data);

    return ERROR_NONE;
}

// Get all files
GList* browser_get_all_files(const FileBrowser *browser) {
    return browser ? browser->image_files : NULL;
}

// Check if at first file
gboolean browser_is_at_first(const FileBrowser *browser) {
    if (!browser || !browser->current) {
        return TRUE;
    }

    return browser->current->prev == NULL;
}

// Check if at last file
gboolean browser_is_at_last(const FileBrowser *browser) {
    if (!browser || !browser->current) {
        return TRUE;
    }

    return browser->current->next == NULL;
}

// Reset browser state
void browser_reset(FileBrowser *browser) {
    if (!browser) {
        return;
    }

    browser->current = browser->image_files;
    browser->current_index = browser->current ? 0 : -1;
}
