#ifndef PRELOADER_CACHE_INTERNAL_H
#define PRELOADER_CACHE_INTERNAL_H

#include "preloader.h"

void preloader_cache_init(ImagePreloader *preloader);
void preloader_cache_destroy(ImagePreloader *preloader);
void preloader_normalize_dims(ImagePreloader *preloader, gint *width, gint *height);
/* Caller holds preloader->mutex; checking queued work must not change recency. */
gboolean preloader_cache_contains_locked(ImagePreloader *preloader, const gchar *path, gint width,
                                         gint height, PreloadFileSignature signature);
void preloader_record_failed_render(ImagePreloader *preloader, const char *filepath,
                                    gint target_width, gint target_height,
                                    PreloadFileSignature signature);

#endif
