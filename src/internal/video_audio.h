#pragma once

#include "video_player.h"

void video_audio_start(VideoPlayer *player);
void video_audio_stop(VideoPlayer *player);
#ifdef HAVE_SDL2_AUDIO
gboolean video_audio_queue_pcm(guint32 device, const guint8 *pcm, guint bytes);
#endif
