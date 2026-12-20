#include "input_dispatch_test_support.h"

#include "input.h"
#include "input_dispatch_book_internal.h"
#include "terminal_output.h"

#include <string.h>

InputDispatchTestStubState g_input_dispatch_stub_state;

void input_dispatch_test_reset_stubs(void) {
    memset(&g_input_dispatch_stub_state, 0, sizeof(g_input_dispatch_stub_state));
    g_input_dispatch_stub_state.enter_at_position_mode = -1;
    g_input_dispatch_stub_state.video_seek_total_delta_ms = 0;
    g_input_dispatch_stub_state.delete_result = ERROR_NONE;
    g_input_dispatch_stub_state.open_book_result = ERROR_NONE;
    g_input_dispatch_stub_state.enter_file_manager_result = ERROR_NONE;
    g_input_dispatch_stub_state.exit_file_manager_result = ERROR_NONE;
    g_input_dispatch_stub_state.enter_preview_result = ERROR_NONE;
    g_input_dispatch_stub_state.enter_book_preview_result = ERROR_NONE;
    g_input_dispatch_stub_state.enter_book_page_result = ERROR_NONE;
    g_input_dispatch_stub_state.file_manager_enter_result = ERROR_NONE;
    g_input_dispatch_stub_state.file_manager_toggle_hidden_result = ERROR_NONE;
    g_input_dispatch_stub_state.load_directory_result = ERROR_NONE;
    g_input_dispatch_stub_state.enter_at_position_result = ERROR_NONE;
    g_input_dispatch_stub_state.video_seek_result = ERROR_NONE;
    g_input_dispatch_stub_state.next_image_result = ERROR_NONE;
    g_input_dispatch_stub_state.previous_image_result = ERROR_NONE;
}

gboolean input_dispatch_current_is_video(const PixelTermApp *app) {
    (void)app;
    return g_input_dispatch_stub_state.current_is_video;
}

gboolean input_dispatch_current_is_animated_image(const PixelTermApp *app) {
    (void)app;
    return FALSE;
}

ErrorCode input_dispatch_test_video_seek(VideoPlayer *player, gint64 delta_ms) {
    (void)player;
    g_input_dispatch_stub_state.video_seek_calls++;
    g_input_dispatch_stub_state.last_video_seek_delta_ms = delta_ms;
    g_input_dispatch_stub_state.video_seek_total_delta_ms += delta_ms;
    return g_input_dispatch_stub_state.video_seek_result;
}

gboolean app_book_use_double_page(const PixelTermApp *app) {
    (void)app;
    return FALSE;
}

ErrorCode input_dispatch_book_change_page(PixelTermApp *app, gint delta) {
    (void)app;
    (void)delta;
    g_input_dispatch_stub_state.book_change_page_calls++;
    if (g_input_dispatch_stub_state.book_change_page_result == ERROR_OUTPUT_IO)
        app->last_error = ERROR_OUTPUT_IO;
    return g_input_dispatch_stub_state.book_change_page_result;
}

ErrorCode app_next_image(PixelTermApp *app) {
    ErrorCode result = g_input_dispatch_stub_state.next_image_result;
    if (app) {
        app->needs_redraw = FALSE;
        if (result == ERROR_NONE && app->current_index + 1 < app->total_images) {
            app->current_index++;
            app->info_visible = FALSE;
            app->help_visible = FALSE;
        }
    }
    g_input_dispatch_stub_state.next_image_calls++;
    return result;
}

ErrorCode app_previous_image(PixelTermApp *app) {
    ErrorCode result = g_input_dispatch_stub_state.previous_image_result;
    if (app) {
        app->needs_redraw = FALSE;
        if (result == ERROR_NONE && app->current_index > 0) {
            app->current_index--;
            app->info_visible = FALSE;
            app->help_visible = FALSE;
        }
    }
    g_input_dispatch_stub_state.previous_image_calls++;
    return result;
}

ErrorCode app_refresh_display(PixelTermApp *app) {
    (void)app;
    g_input_dispatch_stub_state.refresh_display_calls++;
    return g_input_dispatch_stub_state.refresh_display_result;
}

ErrorCode app_display_image_info(PixelTermApp *app) {
    g_input_dispatch_stub_state.display_image_info_calls++;
    if (g_input_dispatch_stub_state.display_image_info_result != ERROR_NONE)
        return g_input_dispatch_stub_state.display_image_info_result;
    if (app) {
        app->info_visible = !app->info_visible;
    }
    return ERROR_NONE;
}

ErrorCode app_display_help(PixelTermApp *app) {
    g_input_dispatch_stub_state.display_help_calls++;
    if (g_input_dispatch_stub_state.display_help_result != ERROR_NONE)
        return g_input_dispatch_stub_state.display_help_result;
    if (app) {
        app->help_visible = !app->help_visible;
    }
    return ERROR_NONE;
}

ErrorCode app_handle_mouse_click_book_preview(PixelTermApp *app,
                                              gint mouse_x,
                                              gint mouse_y,
                                              gboolean *redraw_needed,
                                              gboolean *out_hit) {
    (void)app;
    (void)mouse_x;
    (void)mouse_y;
    if (redraw_needed) {
        *redraw_needed = FALSE;
    }
    if (out_hit) {
        *out_hit = TRUE;
    }
    g_input_dispatch_stub_state.book_preview_click_calls++;
    return ERROR_NONE;
}

ErrorCode app_handle_mouse_click_book_toc(PixelTermApp *app,
                                          gint mouse_x,
                                          gint mouse_y,
                                          gboolean *redraw_needed,
                                          gboolean *out_hit) {
    (void)app;
    (void)mouse_x;
    (void)mouse_y;
    if (redraw_needed) {
        *redraw_needed = FALSE;
    }
    if (out_hit) {
        *out_hit = TRUE;
    }
    return ERROR_NONE;
}

ErrorCode app_render_book_preview(PixelTermApp *app) {
    (void)app;
    g_input_dispatch_stub_state.book_preview_render_calls++;
    return g_input_dispatch_stub_state.book_preview_render_result;
}

ErrorCode app_enter_book_preview(PixelTermApp *app) {
    if (g_input_dispatch_stub_state.enter_book_preview_result == ERROR_NONE) {
        app->mode = APP_MODE_BOOK_PREVIEW;
    }
    g_input_dispatch_stub_state.enter_book_preview_calls++;
    return g_input_dispatch_stub_state.enter_book_preview_result;
}

ErrorCode app_render_book_preview_selection_change(PixelTermApp *app, gint old_index) {
    (void)app;
    (void)old_index;
    g_input_dispatch_stub_state.book_preview_selection_render_calls++;
    return ERROR_NONE;
}

ErrorCode app_book_preview_move_selection(PixelTermApp *app, gint delta_row, gint delta_col) {
    (void)app;
    (void)delta_row;
    (void)delta_col;
    return ERROR_NONE;
}

ErrorCode app_book_preview_page_move(PixelTermApp *app, gint direction) {
    (void)app;
    (void)direction;
    return ERROR_NONE;
}

ErrorCode app_book_preview_change_zoom(PixelTermApp *app, gint delta) {
    (void)app;
    (void)delta;
    return ERROR_NONE;
}

ErrorCode app_book_preview_jump_to_page(PixelTermApp *app, gint page_index) {
    if (app) {
        app->book.preview_selected = page_index;
    }
    return ERROR_NONE;
}

ErrorCode app_enter_book_page(PixelTermApp *app, gint page_index) {
    if (app) {
        app->book.page = page_index;
    }
    g_input_dispatch_stub_state.enter_book_page_calls++;
    return g_input_dispatch_stub_state.enter_book_page_result;
}

ErrorCode app_render_book_toc(PixelTermApp *app) {
    (void)app;
    g_input_dispatch_stub_state.book_toc_render_calls++;
    return ERROR_NONE;
}

ErrorCode app_book_toc_move_selection(PixelTermApp *app, gint delta) {
    if (app) {
        app->book.toc_selected += delta;
    }
    return ERROR_NONE;
}

ErrorCode app_book_toc_page_move(PixelTermApp *app, gint direction) {
    if (app) {
        app->book.toc_selected += direction;
    }
    return ERROR_NONE;
}

ErrorCode app_book_toc_sync_to_page(PixelTermApp *app, gint page_index) {
    if (app) {
        app->book.toc_selected = page_index;
    }
    return ERROR_NONE;
}

gint app_book_toc_get_selected_page(PixelTermApp *app) {
    return app ? app->book.toc_selected : -1;
}

ErrorCode app_book_jump_render_prompt(PixelTermApp *app) {
    (void)app;
    g_input_dispatch_stub_state.book_jump_prompt_render_calls++;
    return g_input_dispatch_stub_state.book_jump_prompt_result;
}

ErrorCode app_book_jump_clear_prompt(PixelTermApp *app) {
    (void)app;
    g_input_dispatch_stub_state.book_jump_prompt_clear_calls++;
    return g_input_dispatch_stub_state.book_jump_prompt_result;
}

void app_close_book(PixelTermApp *app) {
    app->book.doc = NULL;
    g_clear_pointer(&app->book.path, g_free);
    g_input_dispatch_stub_state.close_book_calls++;
}

ErrorCode app_file_manager_select_path(PixelTermApp *app, const char *path) {
    (void)app;
    (void)path;
    g_input_dispatch_stub_state.file_manager_select_path_calls++;
    return ERROR_NONE;
}

ErrorCode app_open_book(PixelTermApp *app, const char *filepath) {
    g_input_dispatch_stub_state.open_book_calls++;
    if (g_input_dispatch_stub_state.open_book_result == ERROR_NONE) {
        g_free(app->book.path);
        app->book = (BookState){.doc = (BookDocument *)0x2, .path = g_strdup(filepath)};
        g_free(app->current_directory);
        app->current_directory = g_path_get_dirname(filepath);
        app->mode = APP_MODE_SINGLE;
    }
    return g_input_dispatch_stub_state.open_book_result;
}

ErrorCode app_handle_mouse_click_preview(PixelTermApp *app,
                                         gint mouse_x,
                                         gint mouse_y,
                                         gboolean *redraw_needed,
                                         gboolean *out_hit) {
    (void)app;
    (void)mouse_x;
    (void)mouse_y;
    if (redraw_needed) {
        *redraw_needed = g_input_dispatch_stub_state.preview_click_changes_selection;
    }
    if (app && g_input_dispatch_stub_state.preview_click_changes_selection) app->preview.selected++;
    if (out_hit) {
        *out_hit = TRUE;
    }
    g_input_dispatch_stub_state.preview_click_calls++;
    return ERROR_NONE;
}

ErrorCode app_render_preview_grid(PixelTermApp *app) {
    g_input_dispatch_stub_state.preview_render_needs_screen_clear = app->needs_screen_clear;
    g_input_dispatch_stub_state.preview_render_suppress_full_clear = app->suppress_full_clear;
    g_input_dispatch_stub_state.preview_render_calls++;
    return g_input_dispatch_stub_state.preview_render_result;
}

ErrorCode app_render_preview_selection_change(PixelTermApp *app, gint old_index) {
    (void)app;
    (void)old_index;
    g_input_dispatch_stub_state.preview_selection_render_calls++;
    return g_input_dispatch_stub_state.preview_selection_render_result;
}

ErrorCode app_preview_page_move(PixelTermApp *app, gint direction) {
    app->preview.selected += direction;
    if (g_input_dispatch_stub_state.preview_move_scroll) app->preview.scroll++;
    return ERROR_NONE;
}

ErrorCode app_handle_mouse_file_manager(PixelTermApp *app, gint mouse_x, gint mouse_y) {
    (void)app;
    (void)mouse_x;
    (void)mouse_y;
    g_input_dispatch_stub_state.file_manager_click_calls++;
    return ERROR_NONE;
}

ErrorCode app_render_file_manager(PixelTermApp *app) {
    (void)app;
    g_input_dispatch_stub_state.file_manager_render_calls++;
    return g_input_dispatch_stub_state.file_manager_render_result;
}

void app_file_manager_clear_listing(PixelTermApp *app) {
    g_input_dispatch_stub_state.clear_listing_calls++;
    g_list_free_full(app->file_manager.entries, g_free);
    app->file_manager.entries = NULL;
    app->file_manager.entries_count = 0;
    app->file_manager.selected_link = NULL;
    app->file_manager.selected_link_index = -1;
    g_clear_pointer(&app->file_manager.directory, g_free);
}

ErrorCode app_exit_file_manager(PixelTermApp *app) {
    if (g_input_dispatch_stub_state.exit_file_manager_result == ERROR_NONE) {
        app->mode = APP_MODE_SINGLE;
    }
    g_input_dispatch_stub_state.exit_file_manager_calls++;
    return g_input_dispatch_stub_state.exit_file_manager_result;
}

ErrorCode app_file_manager_jump_to_letter(PixelTermApp *app, char letter) {
    (void)app;
    g_input_dispatch_stub_state.file_manager_jump_to_letter_calls++;
    g_input_dispatch_stub_state.last_file_manager_jump_letter = letter;
    return ERROR_NONE;
}

ErrorCode app_file_manager_left(PixelTermApp *app) {
    (void)app;
    return ERROR_NONE;
}

ErrorCode app_file_manager_right(PixelTermApp *app) {
    return app_file_manager_enter(app);
}

ErrorCode app_file_manager_up(PixelTermApp *app) {
    if (app && app->file_manager.selected_entry > 0) {
        app->file_manager.selected_entry--;
    }
    return ERROR_NONE;
}

ErrorCode app_file_manager_down(PixelTermApp *app) {
    if (app && app->file_manager.selected_entry + 1 < app->file_manager.entries_count) {
        app->file_manager.selected_entry++;
    }
    return ERROR_NONE;
}

gboolean app_file_manager_has_images(PixelTermApp *app) {
    (void)app;
    return g_input_dispatch_stub_state.file_manager_has_images;
}

ErrorCode app_load_directory(PixelTermApp *app, const char *directory) {
    (void)app;
    (void)directory;
    g_input_dispatch_stub_state.load_directory_calls++;
    if (g_input_dispatch_stub_state.require_isolated_directory_load) {
        g_assert_null(app->image_files);
        g_assert_null(app->current_directory);
        g_assert_null(app->preloader);
        g_assert_false(app->preload_enabled);
    }
    if (g_input_dispatch_stub_state.load_directory_replaces_media) {
        g_list_free_full(app->image_files, g_free);
        app->image_files = g_list_append(NULL, g_strdup("/candidate/image.jpg"));
        g_free(app->current_directory);
        app->current_directory = g_strdup(directory);
        app->total_images = 1;
        app->current_index = 0;
        app->preview.selected_link = app->image_files;
        app->preview.selected_link_index = 0;
    }
    return g_input_dispatch_stub_state.load_directory_result;
}

void app_preloader_reset(PixelTermApp *app) {
    g_input_dispatch_stub_state.preloader_reset_calls++;
    app->preloader = NULL;
}

ErrorCode app_preloader_enable(PixelTermApp *app, gboolean queue_tasks) {
    g_assert_true(app->preload_enabled);
    g_assert_true(queue_tasks);
    g_input_dispatch_stub_state.preloader_enable_calls++;
    return ERROR_NONE;
}

ErrorCode app_file_manager_enter(PixelTermApp *app) {
    g_input_dispatch_stub_state.file_manager_enter_calls++;
    if (g_input_dispatch_stub_state.file_manager_enter_renders_error) {
        ErrorCode rendered = app_render_file_manager(app);
        if (rendered != ERROR_NONE) return rendered;
    }
    return g_input_dispatch_stub_state.file_manager_enter_result;
}

ErrorCode app_file_manager_toggle_hidden(PixelTermApp *app) {
    (void)app;
    g_input_dispatch_stub_state.file_manager_toggle_hidden_calls++;
    return g_input_dispatch_stub_state.file_manager_toggle_hidden_result;
}

ErrorCode app_file_manager_enter_at_position(PixelTermApp *app, gint mouse_x, gint mouse_y) {
    g_input_dispatch_stub_state.enter_at_position_calls++;
    g_input_dispatch_stub_state.last_mouse_x = mouse_x;
    g_input_dispatch_stub_state.last_mouse_y = mouse_y;
    if (app && g_input_dispatch_stub_state.enter_at_position_mode >= 0) {
        app->mode = (AppMode)g_input_dispatch_stub_state.enter_at_position_mode;
    }
    return g_input_dispatch_stub_state.enter_at_position_result;
}

ErrorCode app_book_preview_scroll_pages(PixelTermApp *app, gint direction) {
    (void)app;
    (void)direction;
    return ERROR_NONE;
}

const gchar *app_preview_get_selected_filepath(PixelTermApp *app) {
    if (!app || app->preview.selected < 0 || app->preview.selected >= app->total_images) {
        return NULL;
    }
    return g_list_nth_data(app->image_files, app->preview.selected);
}

ErrorCode app_delete_current_image(PixelTermApp *app, gint *out_errno) {
    g_input_dispatch_stub_state.delete_calls++;
    if (out_errno) *out_errno = g_input_dispatch_stub_state.delete_errno;
    if (g_input_dispatch_stub_state.delete_result == ERROR_NONE && app && app->total_images > 0) {
        GList *link = g_list_nth(app->image_files, app->current_index);
        if (link) {
            g_free(link->data);
            app->image_files = g_list_delete_link(app->image_files, link);
        }
        app->preview.selected_link = NULL;
        app->preview.selected_link_index = -1;
        app->total_images--;
        if (app->total_images <= 0) {
            app->total_images = 0;
            app->image_files = NULL;
        }
        if (app->current_index >= app->total_images && app->current_index > 0) {
            app->current_index--;
        }
    }
    return g_input_dispatch_stub_state.delete_result;
}

gboolean app_has_images(const PixelTermApp *app) {
    return app && app->total_images > 0;
}

ErrorCode app_preview_move_selection(PixelTermApp *app, gint row, gint col) {
    app->preview.selected += row + col;
    if (g_input_dispatch_stub_state.preview_move_scroll) app->preview.scroll++;
    return ERROR_NONE;
}

ErrorCode app_preview_change_zoom(PixelTermApp *app, gint delta) {
    (void)app;
    g_input_dispatch_stub_state.preview_zoom_calls++;
    g_input_dispatch_stub_state.last_preview_zoom_delta = delta;
    return g_input_dispatch_stub_state.preview_zoom_result;
}

ErrorCode app_exit_preview(PixelTermApp *app, gboolean open_selected) {
    g_assert_true(app_is_preview_mode(app));
    if (g_input_dispatch_stub_state.exit_preview_result == ERROR_NONE) {
        app->mode = APP_MODE_SINGLE;
    }
    g_input_dispatch_stub_state.exit_preview_calls++;
    g_input_dispatch_stub_state.last_exit_preview_open_selected = open_selected;
    return g_input_dispatch_stub_state.exit_preview_result;
}

/* The preview handler is omitted from TEST_INPUT_LINK_OBJECTS. Exercise its
 * actual dispatch boundaries here instead of replacing them with a no-op. */
#include "../src/input_dispatch_key_modes.c"

ErrorCode app_render_by_mode(PixelTermApp *app) {
    g_input_dispatch_stub_state.render_by_mode_calls++;
    g_input_dispatch_stub_state.render_by_mode_preserved_pause = app && app->preserve_media_pause_on_redraw;
    const gchar *payload = g_input_dispatch_stub_state.render_by_mode_payload;
    if (payload && !terminal_output_write(payload, strlen(payload))) return ERROR_OUTPUT_IO;
    if (g_input_dispatch_stub_state.render_by_mode_outputs_help && app->help_visible &&
        !terminal_output_write("FIRST-OVERLAY", 13)) return ERROR_OUTPUT_IO;
    return g_input_dispatch_stub_state.render_by_mode_result;
}

ErrorCode app_enter_file_manager(PixelTermApp *app) {
    g_input_dispatch_stub_state.enter_file_manager_calls++;
    g_input_dispatch_stub_state.last_enter_file_manager_index = app->current_index;
    app->info_visible = FALSE;
    app->help_visible = FALSE;
    app->input.preview_click.pending = FALSE;
    if (g_input_dispatch_stub_state.enter_file_manager_renders_before_error) {
        app->mode = APP_MODE_FILE_MANAGER;
        ErrorCode rendered = app_render_file_manager(app);
        if (rendered != ERROR_NONE) return rendered;
    }
    if (g_input_dispatch_stub_state.enter_file_manager_result == ERROR_NONE) {
        app->mode = APP_MODE_FILE_MANAGER;
    }
    return g_input_dispatch_stub_state.enter_file_manager_result;
}

ErrorCode app_enter_preview(PixelTermApp *app) {
    if (g_input_dispatch_stub_state.enter_preview_result == ERROR_NONE) {
        app->mode = APP_MODE_PREVIEW;
    }
    g_input_dispatch_stub_state.enter_preview_calls++;
    return g_input_dispatch_stub_state.enter_preview_result;
}
