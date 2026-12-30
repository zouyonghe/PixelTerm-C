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

enum { RENDER_PROFILE_MAX_VIDEO_FPS = 240 };

typedef struct {
    RenderProtocol protocol;
    gboolean dither_enabled;
    gint work_factor;
    gdouble gamma;
    gboolean gamma_set;
    TextSymbolMode text_symbol_mode;
    ColorEnhanceMode color_enhance;
    KittyTransferMode kitty_transfer;
    gint video_fps;
} RenderProfile;

static inline RenderProfile render_profile_default(void) {
    return (RenderProfile){
        .protocol = RENDER_PROTOCOL_AUTO,
        .dither_enabled = FALSE,
        .work_factor = 9,
        .gamma = 1.0,
        .gamma_set = FALSE,
        .text_symbol_mode = TEXT_SYMBOL_MODE_AUTO,
        .color_enhance = COLOR_ENHANCE_OFF,
        .kitty_transfer = KITTY_TRANSFER_AUTO,
        .video_fps = 0,
    };
}

static inline void render_profile_clamp_work_factor(RenderProfile *profile) {
    if (profile) {
        profile->work_factor = CLAMP(profile->work_factor, 1, 9);
    }
}

static inline void render_profile_clamp_video_fps(RenderProfile *profile) {
    if (profile) {
        profile->video_fps = CLAMP(profile->video_fps, 0, RENDER_PROFILE_MAX_VIDEO_FPS);
    }
}

RenderProtocol render_protocol_from_terminal(TerminalResolvedProtocol protocol);

#endif
