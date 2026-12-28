#pragma once
#include <gio/gio.h>

#include "gif_player.h"

guint gif_index(const guint8 *data, gsize length, GArray *frames);
GifAnimation *gif_animation_load(GInputStream *stream, const guint8 *data, gsize length);
GifAnimation *gif_animation_wrap(GdkPixbufAnimation *legacy);
void gif_animation_free(GifAnimation *animation);
gboolean gif_animation_is_animated(GifAnimation *animation);
guint gif_animation_frames(GifAnimation *animation);
GifCursor *gif_cursor_new(GifAnimation *animation, gboolean synthetic);
void gif_cursor_free(GifCursor *cursor);
gboolean gif_cursor_advance(GifCursor *cursor, gint64 position_us);
GdkPixbuf *gif_cursor_frame(GifCursor *cursor);
gint gif_cursor_delay(GifCursor *cursor);
GifCursor *gif_animation_start(GifAnimation *animation);
