#ifndef RENDER_PROFILE_H
#define RENDER_PROFILE_H

#include "common.h"
#include "kitty_transfer.h"
#include "terminal_protocol_resolver.h"

typedef enum {
    RENDER_PROTOCOL_AUTO = 0,
    RENDER_PROTOCOL_TEXT,
    RENDER_PROTOCOL_SIXEL,
    RENDER_PROTOCOL_KITTY,
    RENDER_PROTOCOL_ITERM2,
} RenderProtocol;

typedef struct {
    RenderProtocol protocol;
    gboolean dither_enabled;
    gint work_factor;
    gdouble gamma;
    gboolean gamma_set;
    TextSymbolMode text_symbol_mode;
    ColorEnhanceMode color_enhance;
    KittyTransferMode kitty_transfer;
} RenderProfile;

RenderProtocol render_protocol_from_terminal(TerminalResolvedProtocol protocol);

#ifdef PIXELTERM_TESTS
static inline RenderProfile render_profile_from_legacy(gint work_factor,
                                                        gboolean force_text,
                                                        gboolean force_sixel,
                                                        gboolean force_kitty,
                                                        gboolean force_iterm2,
                                                        TextSymbolMode text_symbol_mode,
                                                        gdouble gamma,
                                                        KittyTransferMode kitty_transfer) {
    RenderProfile profile = {
        .protocol = force_text ? RENDER_PROTOCOL_TEXT :
                    force_kitty ? RENDER_PROTOCOL_KITTY :
                    force_iterm2 ? RENDER_PROTOCOL_ITERM2 :
                    force_sixel ? RENDER_PROTOCOL_SIXEL : RENDER_PROTOCOL_AUTO,
        .work_factor = work_factor,
        .gamma = gamma,
        .text_symbol_mode = text_symbol_mode,
        .kitty_transfer = kitty_transfer,
    };
    return profile;
}

#define gif_player_new(arg_work_factor, arg_force_text, arg_force_sixel, arg_force_kitty, arg_force_iterm2, arg_text_symbol_mode, arg_gamma) \
    (gif_player_new)(&(RenderProfile){ \
        .protocol = (arg_force_text) ? RENDER_PROTOCOL_TEXT : (arg_force_kitty) ? RENDER_PROTOCOL_KITTY : \
                    (arg_force_iterm2) ? RENDER_PROTOCOL_ITERM2 : (arg_force_sixel) ? RENDER_PROTOCOL_SIXEL : RENDER_PROTOCOL_AUTO, \
        .work_factor = (arg_work_factor), .text_symbol_mode = (arg_text_symbol_mode), .gamma = (arg_gamma), \
        .kitty_transfer = KITTY_TRANSFER_AUTO })
#define video_player_new(arg_work_factor, arg_force_text, arg_force_sixel, arg_force_kitty, arg_force_iterm2, arg_text_symbol_mode, arg_gamma, arg_kitty_transfer) \
    (video_player_new)(&(RenderProfile){ \
        .protocol = (arg_force_text) ? RENDER_PROTOCOL_TEXT : (arg_force_kitty) ? RENDER_PROTOCOL_KITTY : \
                    (arg_force_iterm2) ? RENDER_PROTOCOL_ITERM2 : (arg_force_sixel) ? RENDER_PROTOCOL_SIXEL : RENDER_PROTOCOL_AUTO, \
        .work_factor = (arg_work_factor), .text_symbol_mode = (arg_text_symbol_mode), .gamma = (arg_gamma), \
        .kitty_transfer = (arg_kitty_transfer) })
#define preloader_initialize(arg_preloader, arg_dither_enabled, arg_work_factor, arg_force_text, arg_force_sixel, arg_force_kitty, arg_force_iterm2, arg_text_symbol_mode, arg_gamma, arg_color_enhance) \
    (preloader_initialize)((arg_preloader), &(RenderProfile){ \
        .protocol = (arg_force_text) ? RENDER_PROTOCOL_TEXT : (arg_force_kitty) ? RENDER_PROTOCOL_KITTY : \
                    (arg_force_iterm2) ? RENDER_PROTOCOL_ITERM2 : (arg_force_sixel) ? RENDER_PROTOCOL_SIXEL : RENDER_PROTOCOL_AUTO, \
        .dither_enabled = (arg_dither_enabled), .work_factor = (arg_work_factor), .text_symbol_mode = (arg_text_symbol_mode), \
        .gamma = (arg_gamma), .color_enhance = (arg_color_enhance), .kitty_transfer = KITTY_TRANSFER_AUTO })
#endif

#endif
