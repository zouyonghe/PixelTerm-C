#ifndef PIXBUF_UTILS_H
#define PIXBUF_UTILS_H

#include <gdk-pixbuf/gdk-pixbuf.h>

GdkPixbuf* pixbuf_utils_load_from_stream(const char *filepath, GError **error);
GdkPixbuf* pixbuf_utils_load_from_stream_at_scale(const char *filepath,
                                                  gint width,
                                                  gint height,
                                                  GError **error);
GdkPixbuf* pixbuf_utils_scale_view(GdkPixbuf *source,
                                   gint scaled_width,
                                   gint scaled_height,
                                   gint crop_x,
                                   gint crop_y,
                                   gint crop_width,
                                   gint crop_height);

#endif
