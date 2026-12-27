#include "renderer.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <sys/ioctl.h>
#include <math.h>

#include "video_player.h"
#include "media_buffer.h"
#include "pixbuf_utils.h"

#if defined(CHAFA_MAJOR_VERSION) && defined(CHAFA_MINOR_VERSION)
#define PIXELTERM_CHAFA_AT_LEAST(major, minor) \
    ((CHAFA_MAJOR_VERSION > (major)) || \
     (CHAFA_MAJOR_VERSION == (major) && CHAFA_MINOR_VERSION >= (minor)))
#else
#define PIXELTERM_CHAFA_AT_LEAST(major, minor) 0
#endif

static ChafaCanvasMode renderer_get_best_canvas_mode(ChafaTermInfo *term_info) {
#if PIXELTERM_CHAFA_AT_LEAST(1, 16)
    return chafa_term_info_get_best_canvas_mode(term_info);
#else
    (void)term_info;
    return CHAFA_CANVAS_MODE_TRUECOLOR;
#endif
}

static ChafaPixelMode renderer_get_best_pixel_mode(ChafaTermInfo *term_info) {
#if PIXELTERM_CHAFA_AT_LEAST(1, 16)
    return chafa_term_info_get_best_pixel_mode(term_info);
#else
    (void)term_info;
    return CHAFA_PIXEL_MODE_SYMBOLS;
#endif
}

static ChafaSymbolTags renderer_get_safe_symbol_tags(ChafaTermInfo *term_info) {
#if PIXELTERM_CHAFA_AT_LEAST(1, 16)
    return chafa_term_info_get_safe_symbol_tags(term_info);
#else
    (void)term_info;
    return CHAFA_SYMBOL_TAG_ALL;
#endif
}

static ChafaDitherMode renderer_get_sixel_default_dither_mode(void) {
#ifdef CHAFA_DITHER_MODE_NOISE
    return CHAFA_DITHER_MODE_NOISE;
#else
    return CHAFA_DITHER_MODE_NONE;
#endif
}

static ChafaDitherMode renderer_dither_mode(const RendererConfig *config,
                                            ChafaPixelMode pixel_mode) {
    if (config->profile.dither_enabled) {
        return config->dither_mode == CHAFA_DITHER_MODE_NONE ? CHAFA_DITHER_MODE_ORDERED
                                                             : config->dither_mode;
    }
    return pixel_mode == CHAFA_PIXEL_MODE_SIXELS ? renderer_get_sixel_default_dither_mode()
                                                 : CHAFA_DITHER_MODE_NONE;
}

static void renderer_apply_protocol_modes(RenderProtocol protocol, ChafaTermInfo *term_info,
                                          ChafaCanvasMode *mode, ChafaPixelMode *pixel_mode) {
    *mode = CHAFA_CANVAS_MODE_TRUECOLOR;
    switch (protocol) {
    case RENDER_PROTOCOL_TEXT:
        *pixel_mode = CHAFA_PIXEL_MODE_SYMBOLS;
        break;
    case RENDER_PROTOCOL_KITTY:
        *pixel_mode = CHAFA_PIXEL_MODE_KITTY;
        break;
    case RENDER_PROTOCOL_ITERM2:
        *pixel_mode = CHAFA_PIXEL_MODE_ITERM2;
        break;
    case RENDER_PROTOCOL_SIXEL:
        *pixel_mode = CHAFA_PIXEL_MODE_SIXELS;
        break;
    case RENDER_PROTOCOL_AUTO:
    default:
        *pixel_mode = renderer_get_best_pixel_mode(term_info);
        if (*pixel_mode == CHAFA_PIXEL_MODE_SYMBOLS) {
            *mode = renderer_get_best_canvas_mode(term_info);
        }
        break;
    }
}

static ChafaSymbolTags renderer_get_text_symbol_tags(const ImageRenderer *renderer,
                                                     ChafaTermInfo *term_info) {
    ChafaSymbolTags safe_tags = renderer_get_safe_symbol_tags(term_info);

    if (!renderer) {
        return safe_tags != CHAFA_SYMBOL_TAG_NONE ? safe_tags : CHAFA_SYMBOL_TAG_ALL;
    }

    /*
     * Chafa's symbol map API is allow-list based: it can include or exclude
     * symbol classes, but it does not expose weighted "prefer quad while still
     * keeping everything else" controls. The explicit half/quarter modes are
     * therefore strong manual overrides over auto's terminal-safe selection.
     */
    switch (renderer->config.profile.text_symbol_mode) {
    case TEXT_SYMBOL_MODE_HALF:
        return CHAFA_SYMBOL_TAG_SPACE | CHAFA_SYMBOL_TAG_SOLID | CHAFA_SYMBOL_TAG_HALF |
               CHAFA_SYMBOL_TAG_INVERTED;
    case TEXT_SYMBOL_MODE_QUARTER:
        return CHAFA_SYMBOL_TAG_SPACE | CHAFA_SYMBOL_TAG_SOLID | CHAFA_SYMBOL_TAG_QUAD |
               CHAFA_SYMBOL_TAG_INVERTED;
    case TEXT_SYMBOL_MODE_AUTO:
    default:
        return safe_tags != CHAFA_SYMBOL_TAG_NONE ? safe_tags : CHAFA_SYMBOL_TAG_ALL;
    }
}

static RenderProtocol renderer_get_protocol(const ImageRenderer *renderer) {
    if (!renderer) {
        return RENDER_PROTOCOL_TEXT;
    }
    return renderer->config.profile.protocol;
}

static gboolean renderer_validate_pixel_data(gint width,
                                             gint height,
                                             gint rowstride,
                                             gint n_channels,
                                             gsize *buffer_size_out) {
    if (buffer_size_out) {
        *buffer_size_out = 0;
    }
    if (width <= 0 || height <= 0 || rowstride <= 0) {
        return FALSE;
    }
    /* Chafa rendering paths operate on RGB/RGBA-like pixel data; grayscale
     * sources are expected to be expanded by the decoder before this point.
     */
    if (n_channels < 3) {
        return FALSE;
    }

    return media_buffer_validate_layout(width, height, rowstride, n_channels, 1, buffer_size_out);
}

static guint8 renderer_apply_vivid_channel(guint8 channel, gint32 luma) {
    gint32 value = luma * 256 + ((gint32)channel - luma) * 302 + 128;
    value /= 256;
    if (value < 0) {
        return 0;
    }
    if (value > 255) {
        return 255;
    }
    return (guint8)value;
}

static inline void vivid_pixel(guint8 *dst, guint8 r, guint8 g, guint8 b) {
    gint32 luma = (77 * r + 150 * g + 29 * b + 128) / 256;
    dst[0] = renderer_apply_vivid_channel(r, luma);
    dst[1] = renderer_apply_vivid_channel(g, luma);
    dst[2] = renderer_apply_vivid_channel(b, luma);
}

/* Fixed strides let the compiler vectorize the no-LUT path. */
static inline void vivid_row(const guint8 *src, guint8 *dst, gint width, gint channels) {
    for (gint x = 0; x < width; x++) {
        gint i = x * channels;
        vivid_pixel(dst + i, src[i], src[i + 1], src[i + 2]);
        if (channels == 4)
            dst[i + 3] = src[i + 3];
    }
}

static guint8 *renderer_apply_adjustments(ImageRenderer *renderer, const guint8 *pixel_data,
                                          gint width, gint height, gint rowstride, gint n_channels,
                                          gdouble gamma, ColorEnhanceMode mode, guint8 *adjusted) {
    if (!pixel_data || width <= 0 || height <= 0 || rowstride <= 0 || n_channels < 3) {
        return NULL;
    }
    gboolean apply_gamma = gamma > 0.0 && gamma != 1.0;
    gboolean apply_vivid = mode == COLOR_ENHANCE_VIVID;
    if (!apply_gamma && !apply_vivid) return NULL;

    gsize buffer_size = 0;
    if (!renderer_validate_pixel_data(width, height, rowstride, n_channels, &buffer_size)) {
        return NULL;
    }
    if (!adjusted) {
        if (buffer_size > renderer->adjust_capacity) {
            renderer->adjust_buffer = g_realloc(renderer->adjust_buffer, buffer_size);
            renderer->adjust_capacity = buffer_size;
        }
        adjusted = renderer->adjust_buffer;
    }

    guint8 *lut = renderer->gamma_lut;
    if (apply_gamma && gamma != renderer->cached_gamma) {
        for (int i = 0; i < 256; i++) {
            double normalized = (double)i / 255.0;
            int value = (int)(pow(normalized, gamma) * 255.0 + 0.5);
            lut[i] = (guint8)CLAMP(value, 0, 255);
        }
        renderer->cached_gamma = gamma;
    }

    gsize row_bytes = (gsize)width * (gsize)n_channels;
    gsize trailing_pad = (gsize)rowstride - row_bytes;
    for (gint y = 0; y < height; y++) {
        const guint8 *src_row = pixel_data + ((gsize)y * (gsize)rowstride);
        guint8 *dst_row = adjusted + ((gsize)y * (gsize)rowstride);
        if (trailing_pad > 0 && adjusted != pixel_data)
            memset(dst_row + row_bytes, 0, trailing_pad);
        if (!apply_gamma && n_channels == 3) {
            vivid_row(src_row, dst_row, width, 3);
            continue;
        }
        if (!apply_gamma && n_channels == 4) {
            vivid_row(src_row, dst_row, width, 4);
            continue;
        }
        for (gint x = 0; x < width; x++) {
            const guint8 *src_px = src_row + (gsize)x * (gsize)n_channels;
            guint8 *dst_px = dst_row + (gsize)x * (gsize)n_channels;
            guint8 r8 = apply_gamma ? lut[src_px[0]] : src_px[0];
            guint8 g8 = apply_gamma ? lut[src_px[1]] : src_px[1];
            guint8 b8 = apply_gamma ? lut[src_px[2]] : src_px[2];
            if (apply_vivid) {
                vivid_pixel(dst_px, r8, g8, b8);
            } else {
                dst_px[0] = r8;
                dst_px[1] = g8;
                dst_px[2] = b8;
            }
            if (n_channels == 4) {
                dst_px[3] = src_px[3];
            } else if (n_channels > 4 && adjusted != pixel_data) {
                memcpy(dst_px + 3, src_px + 3, (gsize)(n_channels - 3));
            }
        }
    }

    return adjusted;
}

guint8 *renderer_color_enhance_copy_for_test(const guint8 *pixel_data,
                                             gint width,
                                             gint height,
                                             gint rowstride,
                                             gint n_channels,
                                             ColorEnhanceMode mode) {
    ImageRenderer scratch = {0};
    return renderer_apply_adjustments(&scratch, pixel_data, width, height, rowstride, n_channels,
                                      1.0, mode, NULL);
}

guint8 *renderer_adjustments_copy_for_test(const guint8 *pixel_data,
                                           gint width,
                                           gint height,
                                           gint rowstride,
                                           gint n_channels,
                                           gdouble gamma,
                                           ColorEnhanceMode mode) {
    ImageRenderer scratch = {0};
    return renderer_apply_adjustments(&scratch, pixel_data, width, height, rowstride, n_channels,
                                      gamma, mode, NULL);
}

gboolean renderer_validate_pixel_data_for_test(gint width,
                                               gint height,
                                               gint rowstride,
                                               gint n_channels,
                                               gsize *buffer_size) {
    return renderer_validate_pixel_data(width, height, rowstride, n_channels, buffer_size);
}

// Create a new renderer
ImageRenderer* renderer_create(void) {
    ImageRenderer *renderer = g_new0(ImageRenderer, 1);
    if (!renderer) {
        return NULL;
    }

    renderer->canvas = NULL;
    renderer->canvas_config = NULL;
    renderer->term_info = NULL;
    g_mutex_init(&renderer->state_mutex);

    // Set default configuration
    renderer->config.max_width = 80;
    renderer->config.max_height = 24;
    renderer->config.preserve_aspect_ratio = TRUE;
    renderer->config.color_space = CHAFA_COLOR_SPACE_RGB;
    renderer->config.profile = render_profile_default();

    // Maximize quality settings
    renderer->config.dither_mode = CHAFA_DITHER_MODE_NONE;
    renderer->config.color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE;
    renderer->config.optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES;

    return renderer;
}

// Destroy renderer and free resources
void renderer_destroy(ImageRenderer *renderer) {
    if (!renderer) {
        return;
    }

    if (renderer->canvas) {
        chafa_canvas_unref(renderer->canvas);
    }

    if (renderer->canvas_config) {
        chafa_canvas_config_unref((ChafaCanvasConfig *)renderer->canvas_config);
    }

    if (renderer->term_info) {
        chafa_term_info_unref(renderer->term_info);
    }

    g_mutex_clear(&renderer->state_mutex);
    g_free(renderer->adjust_buffer);
    g_free(renderer);
}

static ChafaTermInfo *renderer_detect_terminal(RenderProtocol protocol) {
    ChafaTermDb *term_db = chafa_term_db_get_default();
    if (!term_db) {
        return NULL;
    }

    gchar **envp = g_get_environ();
    // Force TrueColor support detection by injecting/overriding environment variables
    envp = g_environ_setenv(envp, "COLORTERM", "truecolor", TRUE);
    // Ensure we have a capable TERM if not already set to something good
    const gchar *term_env = g_environ_getenv(envp, "TERM");
    if (!term_env || g_strcmp0(term_env, "dumb") == 0) {
        envp = g_environ_setenv(envp, "TERM", "xterm-256color", TRUE);
    }
    ChafaTermInfo *term_info = chafa_term_db_detect(term_db, envp);
    g_strfreev(envp);

    if (!term_info) {
        return NULL;
    }

    if (protocol == RENDER_PROTOCOL_SIXEL || protocol == RENDER_PROTOCOL_KITTY ||
        protocol == RENDER_PROTOCOL_ITERM2) {
        ChafaTermInfo *fallback = chafa_term_db_get_fallback_info(term_db);
        if (fallback) {
            chafa_term_info_supplement(term_info, fallback);
            chafa_term_info_unref(fallback);
        }
    }

    return term_info;
}

ErrorCode renderer_initialize(ImageRenderer *renderer, const RendererConfig *config) {
    if (!renderer) {
        return ERROR_MEMORY_ALLOC;
    }
    if (config) {
        renderer->config = *config;
    }
    render_profile_clamp_work_factor(&renderer->config.profile);
    RenderProtocol protocol = renderer_get_protocol(renderer);
    ChafaTermInfo *term_info = renderer_detect_terminal(protocol);
    if (!term_info) {
        return ERROR_CHAFA_INIT;
    }

    // Create canvas configuration
    ChafaCanvasConfig *canvas_config = chafa_canvas_config_new();
    if (!canvas_config) {
        chafa_term_info_unref(term_info);
        return ERROR_CHAFA_INIT;
    }

    // Configure canvas with terminal-adaptive settings
    ChafaCanvasMode mode;
    ChafaPixelMode pixel_mode;
    renderer_apply_protocol_modes(protocol, term_info, &mode, &pixel_mode);

    chafa_canvas_config_set_canvas_mode(canvas_config, mode);
    chafa_canvas_config_set_pixel_mode(canvas_config, pixel_mode);
    chafa_canvas_config_set_geometry(canvas_config,
                                    renderer->config.max_width,
                                    renderer->config.max_height);
    chafa_canvas_config_set_color_space(canvas_config, renderer->config.color_space);

    // Set symbol map with safe symbols for the terminal
    ChafaSymbolMap *symbol_map = chafa_symbol_map_new();
    ChafaSymbolTags tags = renderer_get_text_symbol_tags(renderer, term_info);
    chafa_symbol_map_add_by_tags(symbol_map, tags);
    chafa_canvas_config_set_symbol_map(canvas_config, symbol_map);
    chafa_symbol_map_unref(symbol_map);

    // Apply quality settings
    chafa_canvas_config_set_dither_mode(canvas_config,
                                        renderer_dither_mode(&renderer->config, pixel_mode));
    if (pixel_mode != CHAFA_PIXEL_MODE_SYMBOLS) {
        chafa_canvas_config_set_dither_grain_size(canvas_config, 1, 1);
    }
    chafa_canvas_config_set_color_extractor(canvas_config, renderer->config.color_extractor);
    gint work_factor = renderer->config.profile.work_factor;
    // Normalize 1-9 input to chafa's 0.0-1.0 scale.
    chafa_canvas_config_set_work_factor(canvas_config, (float)(work_factor - 1) / 8.0f);
    chafa_canvas_config_set_optimizations(canvas_config, renderer->config.optimizations);

    // Create canvas from the configured settings
    ChafaCanvas *canvas = chafa_canvas_new(canvas_config);
    if (!canvas) {
        chafa_canvas_config_unref(canvas_config);
        chafa_term_info_unref(term_info);
        return ERROR_CHAFA_INIT;
    }
    if (renderer->canvas) chafa_canvas_unref(renderer->canvas);
    if (renderer->canvas_config) chafa_canvas_config_unref((ChafaCanvasConfig *)renderer->canvas_config);
    if (renderer->term_info) chafa_term_info_unref(renderer->term_info);
    renderer->canvas = canvas;
    renderer->canvas_config = canvas_config;
    renderer->term_info = term_info;
    renderer->canvas_symbol_tags = tags;
    renderer->canvas_config_dirty = FALSE;
    renderer->canvas_config_override = FALSE;

    return ERROR_NONE;
}

G_GNUC_INTERNAL void renderer_set_canvas_config_for_test(ImageRenderer *renderer, const ChafaCanvasConfig *config) {
    if (!renderer || !config) return;
    g_mutex_lock(&renderer->state_mutex);
    ChafaCanvasConfig *copy = chafa_canvas_config_copy(config);
    if (renderer->canvas_config) {
        chafa_canvas_config_unref((ChafaCanvasConfig *)renderer->canvas_config);
    }
    renderer->canvas_config = copy;
    renderer->canvas_config_dirty = TRUE;
    renderer->canvas_config_override = TRUE;
    g_mutex_unlock(&renderer->state_mutex);
}

// Render an image file
GString* renderer_render_image_file(ImageRenderer *renderer, const char *filepath) {
    if (!renderer || !filepath) {
        return NULL;
    }

    // Probe dimensions before decoding so oversized images can be sampled at display size.
    GError *error = NULL;
    gint source_width = 0;
    gint source_height = 0;
    GdkPixbufFormat *format = gdk_pixbuf_get_file_info(filepath, &source_width, &source_height);
    gint cell_width = 0;
    gint cell_height = 0;
    get_terminal_cell_geometry(&cell_width, &cell_height);
    gint64 target_width = (gint64)renderer->config.max_width * cell_width * 2;
    gint64 target_height = (gint64)renderer->config.max_height * cell_height * 2;
    GdkPixbuf *pixbuf = NULL;
    // JPEG subsamples during decode. For other formats amortize scaling over adjustments.
    gchar *format_name = format ? gdk_pixbuf_format_get_name(format) : NULL;
    gboolean jpeg = g_strcmp0(format_name, "jpeg") == 0;
    g_free(format_name);
    const RenderProfile *profile = &renderer->config.profile;
    gboolean adjust = (profile->gamma > 0.0 && profile->gamma != 1.0) ||
                      profile->color_enhance == COLOR_ENHANCE_VIVID;
    gint threshold = jpeg ? 1 : 4;
    gboolean valid_source = source_width > 0 && source_height > 0;
    gint64 source_pixels = (gint64)source_width * source_height;
    gboolean oversized = valid_source && source_pixels > PIXELTERM_MAX_DECODED_PIXELS;
    if (oversized) {
        // Bound the decode even when the terminal's 2x sampling target exceeds the pixel cap.
        gdouble scale = sqrt((gdouble)PIXELTERM_MAX_DECODED_PIXELS / source_pixels);
        gint max_width = CLAMP((gint)(source_width * scale), 1, PIXELTERM_MAX_DECODED_PIXELS);
        gint max_height = CLAMP((gint)(source_height * scale), 1, PIXELTERM_MAX_DECODED_PIXELS);
        target_width = target_width > 0 ? MIN(target_width, max_width) : max_width;
        target_height = target_height > 0 ? MIN(target_height, max_height) : max_height;
    }
    gboolean sample = (jpeg || adjust) && valid_source && target_width > 0 && target_height > 0 &&
                      target_width <= G_MAXINT && target_height <= G_MAXINT &&
                      (source_width > threshold * target_width || source_height > threshold * target_height);
    if (oversized || sample) {
        pixbuf = pixbuf_utils_load_from_stream_at_scale(filepath,
                                                        (gint)target_width,
                                                        (gint)target_height,
                                                        &error);
    } else {
        // Keep stream loading as fallback for long paths and formats without probe support.
        pixbuf = pixbuf_utils_load_from_stream(filepath, &error);
    }
    if (!pixbuf) {
        if (error) {
            g_error_free(error);
        }
        return NULL;
    }

    // Get image properties
    gint width = gdk_pixbuf_get_width(pixbuf);
    gint height = gdk_pixbuf_get_height(pixbuf);
    gint rowstride = gdk_pixbuf_get_rowstride(pixbuf);
    gint n_channels = gdk_pixbuf_get_n_channels(pixbuf);
    guchar *pixels = gdk_pixbuf_get_pixels(pixbuf);

    GString *result = renderer_render_image_data(renderer, pixels, width, height, rowstride, n_channels);

    g_object_unref(pixbuf);

    return result;
}

// Render image data directly
GString* renderer_render_image_data(ImageRenderer *renderer,
                                   const guint8 *pixel_data,
                                   gint width,
                                   gint height,
                                   gint rowstride,
                                   gint n_channels) {
    return renderer_render_scaled_image_data(renderer, pixel_data, width, height, rowstride,
                                             n_channels, width, height);
}

static GString *renderer_render_pixels(ImageRenderer *renderer, const guint8 *pixel_data,
                                       gint width, gint height, gint rowstride, gint n_channels,
                                       gint source_width, gint source_height, guint8 *adjust_dst) {
    if (!renderer || !pixel_data ||
        !renderer_validate_pixel_data(width, height, rowstride, n_channels, NULL)) {
        return NULL;
    }

    // Setup canvas for this image
    ErrorCode error = renderer_setup_canvas(renderer, source_width, source_height);
    if (error != ERROR_NONE) {
        return NULL;
    }

    ChafaPixelType pixel_type;
    if (n_channels == 4) {
        pixel_type = CHAFA_PIXEL_RGBA8_UNASSOCIATED;
    } else if (n_channels == 3) {
        pixel_type = CHAFA_PIXEL_RGB8;
    } else {
        // Unsupported format
        return NULL;
    }

    guint8 *adjusted = renderer_apply_adjustments(
        renderer, pixel_data, width, height, rowstride, n_channels, renderer->config.profile.gamma,
        renderer->config.profile.color_enhance, adjust_dst);
    const guint8 *pixels_to_draw = adjusted ? adjusted : pixel_data;

    // Draw pixels to canvas
    chafa_canvas_draw_all_pixels(renderer->canvas, pixel_type, pixels_to_draw, width, height,
                                 rowstride);

    // Generate output using detected terminal capabilities.
    GString *output = chafa_canvas_print(renderer->canvas, renderer->term_info);
    return output;
}

GString *renderer_render_scaled_image_data(ImageRenderer *renderer, const guint8 *pixel_data,
                                           gint width, gint height, gint rowstride, gint n_channels,
                                           gint source_width, gint source_height) {
    return renderer_render_pixels(renderer, pixel_data, width, height, rowstride, n_channels,
                                  source_width, source_height, NULL);
}

GString *renderer_render_video_frame(ImageRenderer *renderer, guint8 *pixels, gint width,
                                     gint height, gint rowstride, gint n_channels,
                                     gint source_width, gint source_height) {
    return renderer_render_pixels(renderer, pixels, width, height, rowstride, n_channels,
                                  source_width, source_height, pixels);
}

// Setup canvas for this image
ErrorCode renderer_setup_canvas(ImageRenderer *renderer, gint width, gint height) {
    if (!renderer) {
        return ERROR_MEMORY_ALLOC;
    }

    // Calculate output dimensions preserving aspect ratio if requested
    gint output_width = renderer->config.max_width;
    gint output_height = renderer->config.max_height;

    gint cell_w, cell_h;
    gdouble font_ratio = 0.5;
    get_terminal_cell_metrics(&cell_w, &cell_h, &font_ratio);
    if (renderer->config.preserve_aspect_ratio) {
        // Calculate font aspect ratio dynamically based on terminal pixel dimensions
        // Calculate geometry that fits within bounds
        chafa_calc_canvas_geometry(width, height, &output_width, &output_height,
                                   font_ratio, TRUE, FALSE);
    }

    if (!renderer->canvas_config || output_width <= 0 || output_height <= 0) {
        return ERROR_CHAFA_INIT;
    }

    if (renderer->canvas && !renderer->canvas_config_dirty) {
        const ChafaCanvasConfig *active = chafa_canvas_peek_config(renderer->canvas);
        gint active_width, active_height, active_cell_w, active_cell_h;
        chafa_canvas_config_get_geometry(active, &active_width, &active_height);
        chafa_canvas_config_get_cell_geometry(active, &active_cell_w, &active_cell_h);
        if (output_width == active_width && output_height == active_height &&
            cell_w == active_cell_w && cell_h == active_cell_h) {
            return ERROR_NONE;
        }
    }

    ChafaCanvasConfig *config = chafa_canvas_config_copy(renderer->canvas_config);
    chafa_canvas_config_set_geometry(config, output_width, output_height);
    if (cell_w > 0 && cell_h > 0) chafa_canvas_config_set_cell_geometry(config, cell_w, cell_h);
    ChafaCanvas *replacement = chafa_canvas_new(config);
    if (!replacement) {
        chafa_canvas_config_unref(config);
        return ERROR_CHAFA_INIT;
    }
    chafa_canvas_config_unref((ChafaCanvasConfig *)renderer->canvas_config);
    renderer->canvas_config = config;
    if (renderer->canvas) {
        chafa_canvas_unref(renderer->canvas);
    }
    renderer->canvas = replacement;
    renderer->canvas_config_dirty = FALSE;

    return ERROR_NONE;
}

// Update terminal size information
ErrorCode renderer_update_terminal_size(ImageRenderer *renderer) {
    if (!renderer) {
        return ERROR_MEMORY_ALLOC;
    }

    RenderProtocol protocol = renderer_get_protocol(renderer);
    ChafaTermInfo *term_info = renderer_detect_terminal(protocol);
    if (!term_info) {
        return ERROR_CHAFA_INIT;
    }

    g_mutex_lock(&renderer->state_mutex);
    ChafaTermInfo *previous_term = renderer->term_info;
    renderer->term_info = term_info;

    // Apply best modes from the new terminal info
    if (renderer->canvas_config && !renderer->canvas_config_override) {
        ChafaCanvasMode mode;
        ChafaPixelMode pixel_mode;
        renderer_apply_protocol_modes(protocol, renderer->term_info, &mode, &pixel_mode);

        ChafaDitherMode dither_mode = renderer_dither_mode(&renderer->config, pixel_mode);
        ChafaSymbolTags tags = renderer_get_text_symbol_tags(renderer, renderer->term_info);
        ChafaCanvasConfig *config = (ChafaCanvasConfig *)renderer->canvas_config;
        gint grain_w, grain_h;
        chafa_canvas_config_get_dither_grain_size(config, &grain_w, &grain_h);
        if (mode != chafa_canvas_config_get_canvas_mode(config) ||
            pixel_mode != chafa_canvas_config_get_pixel_mode(config) ||
            renderer->config.color_space != chafa_canvas_config_get_color_space(config) ||
            dither_mode != chafa_canvas_config_get_dither_mode(config) ||
            tags != renderer->canvas_symbol_tags ||
            (pixel_mode != CHAFA_PIXEL_MODE_SYMBOLS && (grain_w != 1 || grain_h != 1))) {
            renderer->canvas_config_dirty = TRUE;
            chafa_canvas_config_set_canvas_mode(config, mode);
            chafa_canvas_config_set_pixel_mode(config, pixel_mode);
            chafa_canvas_config_set_color_space(config, renderer->config.color_space);
            chafa_canvas_config_set_dither_mode(config, dither_mode);
            if (pixel_mode != CHAFA_PIXEL_MODE_SYMBOLS) {
                chafa_canvas_config_set_dither_grain_size(config, 1, 1);
            }
            if (tags != renderer->canvas_symbol_tags) {
                ChafaSymbolMap *symbol_map = chafa_symbol_map_new();
                chafa_symbol_map_add_by_tags(symbol_map, tags);
                chafa_canvas_config_set_symbol_map(config, symbol_map);
                chafa_symbol_map_unref(symbol_map);
                renderer->canvas_symbol_tags = tags;
            }
        }
    }

    // Update canvas configuration with new terminal size
    gint width, height;
    get_terminal_size(&width, &height);
    if (previous_term) chafa_term_info_unref(previous_term);
    renderer->config.max_width = width;
    renderer->config.max_height = height - 3; // Leave space for UI
    g_mutex_unlock(&renderer->state_mutex);

    return ERROR_NONE;
}

// Check if image file is supported
gboolean renderer_is_image_supported(const char *filepath) {
    return is_media_file(filepath);
}

// Get image dimensions
ErrorCode renderer_get_image_dimensions(const char *filepath, gint *width, gint *height) {
    if (!filepath || !width || !height) {
        return ERROR_INVALID_IMAGE;
    }

    if (!gdk_pixbuf_get_file_info(filepath, width, height)) {
        GError *error = NULL;
        GdkPixbuf *pixbuf = pixbuf_utils_load_from_stream(filepath, &error);
        if (!pixbuf) {
            if (error) g_error_free(error);
            return ERROR_INVALID_IMAGE;
        }
        *width = gdk_pixbuf_get_width(pixbuf);
        *height = gdk_pixbuf_get_height(pixbuf);
        g_object_unref(pixbuf);
    }
    if (*width <= 0 || *height <= 0) {
        return ERROR_INVALID_IMAGE;
    }
    return ERROR_NONE;
}

ErrorCode renderer_get_media_dimensions(const char *filepath, gint *width, gint *height) {
    if (!filepath || !width || !height) {
        return ERROR_INVALID_IMAGE;
    }

    if (is_video_file(filepath)) {
        return video_player_get_dimensions(filepath, width, height);
    }

    ErrorCode image_error = renderer_get_image_dimensions(filepath, width, height);
    if (image_error == ERROR_NONE) {
        return ERROR_NONE;
    }

    if (is_valid_video_file(filepath)) {
        return video_player_get_dimensions(filepath, width, height);
    }

    return image_error;
}

// Get rendered image dimensions
void renderer_get_rendered_dimensions(ImageRenderer *renderer, gint *width, gint *height) {
    if (!renderer || !width || !height) {
        return;
    }

    if (renderer->canvas) {
        chafa_canvas_config_get_geometry(chafa_canvas_peek_config(renderer->canvas), width, height);
    } else {
        *width = renderer->config.max_width;
        *height = renderer->config.max_height;
    }
}

gboolean renderer_is_graphics_mode(const ImageRenderer *renderer) {
    if (!renderer) {
        return FALSE;
    }
    if (renderer_get_protocol(renderer) == RENDER_PROTOCOL_TEXT) {
        return FALSE;
    }
    if (!renderer->canvas_config) {
        RenderProtocol protocol = renderer_get_protocol(renderer);
        return protocol == RENDER_PROTOCOL_KITTY || protocol == RENDER_PROTOCOL_ITERM2 ||
               protocol == RENDER_PROTOCOL_SIXEL;
    }

    return chafa_canvas_config_get_pixel_mode(renderer->canvas_config) != CHAFA_PIXEL_MODE_SYMBOLS;
}
