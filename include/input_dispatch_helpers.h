#ifndef INPUT_DISPATCH_HELPERS_H
#define INPUT_DISPATCH_HELPERS_H

#include "app.h"
#include "input.h"

extern const KeyCode input_dispatch_nav_keys_lr[8];
extern const KeyCode input_dispatch_nav_keys_ud[10];
extern const KeyCode input_dispatch_nav_keys_page[7];

void input_dispatch_skip_queued_navigation(InputHandler *input_handler, const KeyCode *keys,
                                           size_t key_count);

#endif
