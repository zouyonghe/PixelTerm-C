#include <glib.h>

#include "input_dispatch_mouse_modes_internal.h"
#include "input_dispatch_test_support.h"

static InputEvent make_double_click_event(gint mouse_x, gint mouse_y) {
    InputEvent event = {0};
    event.type = INPUT_MOUSE_PRESS;
    event.mouse_x = mouse_x;
    event.mouse_y = mouse_y;
    event.mouse_button = MOUSE_BUTTON_LEFT;
    return event;
}

static void test_file_manager_double_click_rerenders_when_mode_stays_file_manager(void) {
    PixelTermApp app = {0};
    InputEvent event = make_double_click_event(12, 7);

    app.mode = APP_MODE_FILE_MANAGER;
    app.input.file_manager_click.pending = TRUE;

    input_dispatch_test_reset_stubs();

    input_dispatch_handle_mouse_double_click_file_manager(&app, &event);

    g_assert_false(app.input.file_manager_click.pending);
    g_assert_cmpint(g_input_dispatch_stub_state.enter_at_position_calls, ==, 1);
    g_assert_cmpint(g_input_dispatch_stub_state.last_mouse_x, ==, 12);
    g_assert_cmpint(g_input_dispatch_stub_state.last_mouse_y, ==, 7);
    g_assert_cmpint(g_input_dispatch_stub_state.file_manager_render_calls, ==, 1);
}

static void test_file_manager_double_click_skips_rerender_after_mode_change(void) {
    PixelTermApp app = {0};
    InputEvent event = make_double_click_event(3, 9);

    app.mode = APP_MODE_FILE_MANAGER;
    app.input.file_manager_click.pending = TRUE;

    input_dispatch_test_reset_stubs();
    g_input_dispatch_stub_state.enter_at_position_mode = APP_MODE_BOOK_PREVIEW;

    input_dispatch_handle_mouse_double_click_file_manager(&app, &event);

    g_assert_false(app.input.file_manager_click.pending);
    g_assert_cmpint(g_input_dispatch_stub_state.enter_at_position_calls, ==, 1);
    g_assert_cmpint(g_input_dispatch_stub_state.file_manager_render_calls, ==, 0);
    g_assert_cmpint(app.mode, ==, APP_MODE_BOOK_PREVIEW);
}

static void test_preview_render_failure_preserves_navigation(void) {
    PixelTermApp app = {0};
    InputEvent event = make_double_click_event(1, 1);
    app.mode = APP_MODE_SINGLE;
    app.return_to_mode = RETURN_MODE_PREVIEW_VIRTUAL;
    input_dispatch_test_reset_stubs();
    g_input_dispatch_stub_state.preview_render_result = ERROR_OUTPUT_IO;
    g_assert_cmpint(input_dispatch_handle_mouse_double_click_single(&app, &event), ==,
                    ERROR_OUTPUT_IO);
    g_assert_cmpint(app.mode, ==, APP_MODE_SINGLE);
    g_assert_cmpint(app.return_to_mode, ==, RETURN_MODE_PREVIEW_VIRTUAL);
    g_assert_cmpint(g_input_dispatch_stub_state.preview_render_calls, ==, 1);
}

static void test_single_right_click_records_reverse_navigation(void) {
    PixelTermApp app = {.mode = APP_MODE_SINGLE};
    InputEvent event = make_double_click_event(1, 1);
    event.mouse_button = MOUSE_BUTTON_RIGHT;

    g_assert_cmpint(input_dispatch_handle_mouse_press_single(&app, &event), ==, ERROR_NONE);
    g_assert_true(app.input.single_click.pending);
    g_assert_true(app.input.single_click.reverse);
}

static void test_book_right_click_records_reverse_navigation(void) {
    PixelTermApp app = {.mode = APP_MODE_BOOK};
    InputEvent event = make_double_click_event(1, 1);
    event.mouse_button = MOUSE_BUTTON_RIGHT;

    g_assert_cmpint(input_dispatch_handle_mouse_press_book(&app, &event), ==, ERROR_NONE);
    g_assert_true(app.input.single_click.pending);
    g_assert_true(app.input.single_click.reverse);

    event.mouse_button = MOUSE_BUTTON_LEFT;
    g_assert_cmpint(input_dispatch_handle_mouse_press_book(&app, &event), ==, ERROR_NONE);
    g_assert_true(app.input.single_click.pending);
    g_assert_false(app.input.single_click.reverse);
}

static void test_middle_click_ignored_in_single_and_book_modes(void) {
    PixelTermApp app = {.mode = APP_MODE_SINGLE};
    InputEvent event = make_double_click_event(1, 1);
    event.mouse_button = MOUSE_BUTTON_MIDDLE;

    g_assert_cmpint(input_dispatch_handle_mouse_press_single(&app, &event), ==, ERROR_NONE);
    g_assert_false(app.input.single_click.pending);

    app.mode = APP_MODE_BOOK;
    g_assert_cmpint(input_dispatch_handle_mouse_press_book(&app, &event), ==, ERROR_NONE);
    g_assert_false(app.input.single_click.pending);
}

static void test_right_double_click_does_not_enter_preview(void) {
    PixelTermApp app = {.mode = APP_MODE_SINGLE};
    InputEvent event = make_double_click_event(1, 1);
    event.type = INPUT_MOUSE_DOUBLE_CLICK;
    event.mouse_button = MOUSE_BUTTON_RIGHT;
    app.input.single_click.pending = TRUE;
    app.input.single_click.reverse = TRUE;

    input_dispatch_test_reset_stubs();
    g_assert_cmpint(input_dispatch_handle_mouse_double_click_single(&app, &event), ==, ERROR_NONE);
    g_assert_cmpint(g_input_dispatch_stub_state.enter_preview_calls, ==, 0);
    g_assert_true(app.input.single_click.pending);
    g_assert_true(app.input.single_click.reverse);

    app.mode = APP_MODE_BOOK;
    g_assert_cmpint(input_dispatch_handle_mouse_double_click_book(&app, &event), ==, ERROR_NONE);
    g_assert_cmpint(g_input_dispatch_stub_state.enter_book_preview_calls, ==, 0);
    g_assert_true(app.input.single_click.pending);
    g_assert_true(app.input.single_click.reverse);
}

void register_input_dispatch_mouse_modes_tests(void) {
    g_test_add_func("/input_dispatch_mouse_modes/preview_render_failure_preserves_navigation",
                    test_preview_render_failure_preserves_navigation);
    g_test_add_func("/input_dispatch_mouse_modes/single_right_click_records_reverse_navigation",
                    test_single_right_click_records_reverse_navigation);
    g_test_add_func("/input_dispatch_mouse_modes/book_right_click_records_reverse_navigation",
                    test_book_right_click_records_reverse_navigation);
    g_test_add_func("/input_dispatch_mouse_modes/middle_click_ignored_in_single_and_book_modes",
                    test_middle_click_ignored_in_single_and_book_modes);
    g_test_add_func("/input_dispatch_mouse_modes/right_double_click_does_not_enter_preview",
                    test_right_double_click_does_not_enter_preview);
    g_test_add_func("/input_dispatch_mouse_modes/file_manager_double_click/rerenders_when_mode_stays_file_manager",
                    test_file_manager_double_click_rerenders_when_mode_stays_file_manager);
    g_test_add_func("/input_dispatch_mouse_modes/file_manager_double_click/skips_rerender_after_mode_change",
                    test_file_manager_double_click_skips_rerender_after_mode_change);
}
