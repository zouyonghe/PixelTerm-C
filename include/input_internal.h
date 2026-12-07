#ifndef INPUT_INTERNAL_H
#define INPUT_INTERNAL_H

#include "input.h"

gboolean input_mouse_click_is_double(gint64 last_click_time_us,
                                     gint64 now_us,
                                     MouseButton last_click_button,
                                     MouseButton button,
                                     gint last_click_x,
                                     gint last_click_y,
                                     gint x,
                                     gint y);

#endif
