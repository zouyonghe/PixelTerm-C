#ifndef INPUT_DISPATCH_CORE_H
#define INPUT_DISPATCH_CORE_H

#include "app.h"
#include "input.h"

ErrorCode input_dispatch_core_handle_event(PixelTermApp *app, InputHandler *input_handler,
                                           const InputEvent *event);
ErrorCode input_dispatch_core_process_pending(PixelTermApp *app);
void input_dispatch_core_process_animations(PixelTermApp *app);
ErrorCode input_dispatch_core_pause_video_for_resize(PixelTermApp *app);
ErrorCode input_dispatch_core_render_mode(PixelTermApp *app);
ErrorCode input_dispatch_core_resize_mode(PixelTermApp *app);

#endif
