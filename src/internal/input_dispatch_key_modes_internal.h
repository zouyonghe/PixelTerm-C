#ifndef INPUT_DISPATCH_KEY_MODES_INTERNAL_H
#define INPUT_DISPATCH_KEY_MODES_INTERNAL_H

#include <glib.h>

#include "app.h"
#include "input.h"

ErrorCode input_dispatch_key_modes_handle_book_jump_input(PixelTermApp *app,
                                                          const InputEvent *event);

typedef ErrorCode (*InputDispatchVideoSeekFunc)(VideoPlayer *player, gint64 delta_ms);

ErrorCode input_dispatch_key_modes_toggle_video_playback(PixelTermApp *app);
ErrorCode input_dispatch_scroll_video_seek(PixelTermApp *app, gint direction);
ErrorCode input_dispatch_key_modes_toggle_video_fps(PixelTermApp *app);
void input_dispatch_key_single_set_video_seek_for_test(InputDispatchVideoSeekFunc func);
gint64 input_dispatch_key_single_get_video_seek_step_ms_for_test(void);

ErrorCode input_dispatch_handle_key_press_single(PixelTermApp *app, InputHandler *input_handler,
                                                 const InputEvent *event);
ErrorCode input_dispatch_handle_key_press_preview(PixelTermApp *app, InputHandler *input_handler,
                                                  const InputEvent *event);
ErrorCode input_dispatch_handle_key_press_book_preview(PixelTermApp *app,
                                                       InputHandler *input_handler,
                                                       const InputEvent *event);
ErrorCode input_dispatch_handle_key_press_book(PixelTermApp *app, InputHandler *input_handler,
                                               const InputEvent *event);
ErrorCode input_dispatch_handle_key_press_file_manager(PixelTermApp *app,
                                                       InputHandler *input_handler,
                                                       const InputEvent *event);

#endif
