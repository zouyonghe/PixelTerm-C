#ifndef INPUT_DISPATCH_DELETE_INTERNAL_H
#define INPUT_DISPATCH_DELETE_INTERNAL_H

#include <glib.h>

#include "app.h"

ErrorCode input_dispatch_cancel_delete_request(PixelTermApp *app);
#include "input.h"

ErrorCode input_dispatch_handle_delete_request(PixelTermApp *app, const InputEvent *event,
                                               gboolean *handled);

#endif
