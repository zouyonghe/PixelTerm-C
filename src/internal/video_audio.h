#pragma once

#include "video_player.h"

void video_audio_start(VideoPlayer *player);
void video_audio_stop(VideoPlayer *player);
#ifdef HAVE_SDL3_AUDIO
#include <SDL3/SDL_audio.h>
gboolean video_audio_queue_pcm(SDL_AudioStream *stream, const guint8 *pcm, guint bytes);
#endif
