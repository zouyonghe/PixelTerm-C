#ifndef INPUT_DISPATCH_HELPERS_H
#define INPUT_DISPATCH_HELPERS_H

#include "app.h"
#include "input.h"

extern const KeyCode input_dispatch_nav_keys_lr[8];
extern const KeyCode input_dispatch_nav_keys_ud[10];
extern const KeyCode input_dispatch_nav_keys_page[7];

ErrorCode input_dispatch_record_output_error(PixelTermApp *app, ErrorCode result);
void input_dispatch_skip_queued_navigation(InputHandler *input_handler,
                                           const KeyCode *keys,
                                           size_t key_count);

#endif
