#ifndef APP_BOOK_CACHE_INTERNAL_H
#define APP_BOOK_CACHE_INTERNAL_H

#include "app.h"

typedef struct {
    GBytes *bytes;
    gint width, height;
    gboolean graphics;
} BookFrame;

/* A borrowed, read-only view. The bytes include a trailing NUL for text output. */
static inline GString book_frame_view(const BookFrame *frame) {
    gsize size;
    const void *data = g_bytes_get_data(frame->bytes, &size);
    return (GString){.str = (gchar *)data, .len = size - 1};
}

void app_book_cache_free(struct BookCache *cache);
ErrorCode app_book_cache_prepare(PixelTermApp *app, gint cols, gint rows);
ErrorCode app_book_frame(struct BookCache *cache, gint page, BookFrame *frame);
void app_book_prefetch(BookState *book, gint step);

#endif
