#include "pixbuf_utils.h"

#include <gio/gio.h>

GdkPixbuf* pixbuf_utils_load_from_stream(const char *filepath, GError **error) {
    if (!filepath) {
        return NULL;
    }

    GFile *file = g_file_new_for_path(filepath);
    if (!file) {
        return NULL;
    }

    GFileInputStream *stream = g_file_read(file, NULL, error);
    g_object_unref(file);
    if (!stream) {
        return NULL;
    }

    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_stream(G_INPUT_STREAM(stream), NULL, error);
    g_object_unref(stream);
    return pixbuf;
}

GdkPixbuf* pixbuf_utils_load_from_stream_at_scale(const char *filepath,
                                                  gint width,
                                                  gint height,
                                                  GError **error) {
    if (!filepath || width <= 0 || height <= 0) {
        return NULL;
    }

    GFile *file = g_file_new_for_path(filepath);
    GFileInputStream *stream = g_file_read(file, NULL, error);
    g_object_unref(file);
    if (!stream) {
        return NULL;
    }

    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_stream_at_scale(
        G_INPUT_STREAM(stream), width, height, TRUE, NULL, error);
    g_object_unref(stream);
    return pixbuf;
}

GdkPixbuf* pixbuf_utils_scale_view(GdkPixbuf *source,
                                   gint scaled_width,
                                   gint scaled_height,
                                   gint crop_x,
                                   gint crop_y,
                                   gint crop_width,
                                   gint crop_height) {
    if (!source || scaled_width <= 0 || scaled_height <= 0 ||
        crop_x < 0 || crop_y < 0 || crop_width <= 0 || crop_height <= 0 ||
        crop_x >= scaled_width || crop_y >= scaled_height) {
        return NULL;
    }
    crop_width = MIN(crop_width, scaled_width - crop_x);
    crop_height = MIN(crop_height, scaled_height - crop_y);
    GdkPixbuf *view = gdk_pixbuf_new(gdk_pixbuf_get_colorspace(source),
                                     gdk_pixbuf_get_has_alpha(source),
                                     gdk_pixbuf_get_bits_per_sample(source),
                                     crop_width, crop_height);
    if (!view) return NULL;
    gdk_pixbuf_scale(source, view, 0, 0, crop_width, crop_height,
                     -crop_x, -crop_y,
                     (gdouble)scaled_width / gdk_pixbuf_get_width(source),
                     (gdouble)scaled_height / gdk_pixbuf_get_height(source),
                     GDK_INTERP_BILINEAR);
    return view;
}
