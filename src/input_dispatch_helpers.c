#include "input_dispatch_helpers.h"

const KeyCode input_dispatch_nav_keys_lr[] = {KEY_LEFT,  (KeyCode)'h', KEY_UP,      KEY_DOWN,
                                              KEY_RIGHT, (KeyCode)'l', KEY_PAGE_UP, KEY_PAGE_DOWN};
const KeyCode input_dispatch_nav_keys_ud[] = {KEY_UP,      (KeyCode)'k', KEY_LEFT, (KeyCode)'h',
                                              KEY_RIGHT,   (KeyCode)'l', KEY_DOWN, (KeyCode)'j',
                                              KEY_PAGE_UP, KEY_PAGE_DOWN};
const KeyCode input_dispatch_nav_keys_page[] = {KEY_PAGE_DOWN, KEY_PAGE_UP, KEY_UP,      KEY_DOWN,
                                                KEY_LEFT,      KEY_RIGHT,   (KeyCode)'a'};

ErrorCode input_dispatch_record_output_error(PixelTermApp *app, ErrorCode result) {
    if (app && result == ERROR_OUTPUT_IO) {
        app->last_error = result;
    }
    return result;
}

static gboolean key_in_list(KeyCode key, const KeyCode *keys, size_t key_count) {
    for (size_t i = 0; i < key_count; i++) {
        if (keys[i] == key) {
            return TRUE;
        }
    }
    return FALSE;
}

void input_dispatch_skip_queued_navigation(InputHandler *input_handler, const KeyCode *keys,
                                           size_t key_count) {
    if (!input_handler || !keys || key_count == 0) {
        return;
    }
    InputEvent skip_event;
    while (input_has_pending_input(input_handler)) {
        ErrorCode skip_error = input_get_event(input_handler, &skip_event);
        if (skip_error != ERROR_NONE) {
            break;
        }
        if (skip_event.type != INPUT_KEY_PRESS ||
            !key_in_list(skip_event.key_code, keys, key_count)) {
            input_unget_event(input_handler, &skip_event);
            break;
        }
    }
}
