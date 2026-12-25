#include "input_dispatch_book_internal.h"
#include "input_dispatch_helpers.h"

ErrorCode input_dispatch_book_change_page(PixelTermApp *app, gint delta) {
    if (!app_is_book_mode(app)) {
        return ERROR_NONE;
    }
    gint new_page = app->book.page + delta;
    if (new_page < 0) new_page = 0;
    if (new_page >= app->book.page_count) {
        new_page = app->book.page_count - 1;
    }
    if (new_page < 0) new_page = 0;
    if (new_page == app->book.page) {
        return ERROR_NONE;
    }
    app->suppress_full_clear = TRUE;
    return input_dispatch_record_output_error(
        app, input_dispatch_book_enter_and_render_page(app, new_page));
}
