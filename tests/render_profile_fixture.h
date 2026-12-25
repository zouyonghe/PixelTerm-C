#ifndef RENDER_PROFILE_FIXTURE_H
#define RENDER_PROFILE_FIXTURE_H

#include "gif_player.h"
#include "video_player.h"

static inline RenderProfile fixture_render_profile(RenderProtocol protocol, gint work_factor) {
    RenderProfile profile = render_profile_default();
    profile.protocol = protocol;
    profile.work_factor = work_factor;
    return profile;
}

static inline GifPlayer *fixture_gif_player_new(RenderProtocol protocol, gint work_factor) {
    RenderProfile profile = fixture_render_profile(protocol, work_factor);
    return gif_player_new(&profile);
}

static inline VideoPlayer *fixture_video_player_new(RenderProtocol protocol, gint work_factor,
                                                    KittyTransferMode transfer) {
    RenderProfile profile = fixture_render_profile(protocol, work_factor);
    profile.kitty_transfer = transfer;
    return video_player_new(&profile);
}

#endif
