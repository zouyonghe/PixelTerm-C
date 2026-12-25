#ifndef INPUT_DISPATCH_H
#define INPUT_DISPATCH_H

#include "app.h"
#include "input.h"

ErrorCode input_dispatch_handle_event(PixelTermApp *app, InputHandler *input_handler,
                                      const InputEvent *event);
ErrorCode input_dispatch_process_pending(PixelTermApp *app);
void input_dispatch_process_animations(PixelTermApp *app);
ErrorCode input_dispatch_pause_video_for_resize(PixelTermApp *app);

#endif
