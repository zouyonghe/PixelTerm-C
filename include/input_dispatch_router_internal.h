#ifndef INPUT_DISPATCH_ROUTER_INTERNAL_H
#define INPUT_DISPATCH_ROUTER_INTERNAL_H

#include "app.h"
#include "input.h"

typedef ErrorCode (*ModeKeyPressHandler)(PixelTermApp *app, InputHandler *input_handler,
                                         const InputEvent *event);
typedef ErrorCode (*ModeMouseHandler)(PixelTermApp *app, const InputEvent *event);
typedef ErrorCode (*ModeRenderHandler)(PixelTermApp *app);
typedef struct {
    ModeKeyPressHandler key_press;
    ModeMouseHandler mouse_press;
    ModeMouseHandler mouse_double_click;
    ModeMouseHandler mouse_scroll;
    ModeRenderHandler render;
    ModeRenderHandler resize;
} AppModeVTable;

#endif
