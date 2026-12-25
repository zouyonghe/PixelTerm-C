#include "renderer.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <sys/ioctl.h>
#include <math.h>

#include "video_player.h"
#include "media_buffer.h"
#include "pixbuf_utils.h"

static void renderer_cache_add_unlocked(ImageRenderer *renderer,
                                        const char *filepath,
                                        GString *rendered);
static GString *renderer_cache_get_unlocked(ImageRenderer *renderer, const char *filepath);
static void renderer_cache_clear_unlocked(ImageRenderer *renderer);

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
            return CHAFA_SYMBOL_TAG_SPACE |
                   CHAFA_SYMBOL_TAG_SOLID |
                   CHAFA_SYMBOL_TAG_HALF |
                   CHAFA_SYMBOL_TAG_INVERTED;
        case TEXT_SYMBOL_MODE_QUARTER:
            return CHAFA_SYMBOL_TAG_SPACE |
                   CHAFA_SYMBOL_TAG_SOLID |
                   CHAFA_SYMBOL_TAG_QUAD |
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

static gboolean renderer_should_apply_gamma(const ImageRenderer *renderer) {
    if (!renderer) {
        return FALSE;
    }
    if (renderer->config.profile.gamma <= 0.0 || renderer->config.profile.gamma == 1.0) {
        return FALSE;
    }
    return TRUE;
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

static guint8 *renderer_apply_gamma_copy(const guint8 *pixel_data, gint width, gint height,
                                          gint rowstride, gint n_channels, gdouble gamma) {
    if (!pixel_data || width <= 0 || height <= 0 || rowstride <= 0 || n_channels < 3) {
        return NULL;
    }

    gsize buffer_size = 0;
    if (!renderer_validate_pixel_data(width, height, rowstride, n_channels, &buffer_size)) {
        return NULL;
    }
    guint8 *adjusted = g_malloc(buffer_size);
    if (!adjusted) {
        return NULL;
    }
    memcpy(adjusted, pixel_data, buffer_size);

    guint8 lut[256];
    for (int i = 0; i < 256; i++) {
        double normalized = (double)i / 255.0;
        double corrected = pow(normalized, gamma);
        int value = (int)(corrected * 255.0 + 0.5);
        if (value < 0) value = 0;
        if (value > 255) value = 255;
        lut[i] = (guint8)value;
    }

    for (gint y = 0; y < height; y++) {
        guint8 *row = adjusted + ((gsize)y * (gsize)rowstride);
        for (gint x = 0; x < width; x++) {
            guint8 *px = row + (gsize)x * (gsize)n_channels;
            px[0] = lut[px[0]];
            px[1] = lut[px[1]];
            px[2] = lut[px[2]];
        }
    }

    return adjusted;
}

static guint8 renderer_clamp_channel(double value) {
    if (value < 0.0) {
        return 0;
    }
    if (value > 255.0) {
        return 255;
    }
    return (guint8)(value + 0.5);
}

static guint8 *renderer_apply_color_enhance_copy(const guint8 *pixel_data,
                                                 gint width,
                                                 gint height,
                                                 gint rowstride,
                                                 gint n_channels,
                                                 ColorEnhanceMode mode) {
    if (!pixel_data || width <= 0 || height <= 0 || rowstride <= 0 || n_channels < 3) {
        return NULL;
    }
    if (mode == COLOR_ENHANCE_OFF) {
        return NULL;
    }

    gsize buffer_size = 0;
    if (!renderer_validate_pixel_data(width, height, rowstride, n_channels, &buffer_size)) {
        return NULL;
    }
    guint8 *adjusted = g_malloc(buffer_size);
    if (!adjusted) {
        return NULL;
    }
    memcpy(adjusted, pixel_data, buffer_size);

    for (gint y = 0; y < height; y++) {
        guint8 *row = adjusted + ((gsize)y * (gsize)rowstride);
        for (gint x = 0; x < width; x++) {
            guint8 *px = row + (gsize)x * (gsize)n_channels;
            double r = px[0];
            double g = px[1];
            double b = px[2];
            double luma = 0.299 * r + 0.587 * g + 0.114 * b;

            px[0] = renderer_clamp_channel(luma + (r - luma) * 1.18);
            px[1] = renderer_clamp_channel(luma + (g - luma) * 1.18);
            px[2] = renderer_clamp_channel(luma + (b - luma) * 1.18);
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
    return renderer_apply_color_enhance_copy(pixel_data, width, height, rowstride, n_channels, mode);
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
    renderer->cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                           (GDestroyNotify)gstring_destroy);

    g_mutex_init(&renderer->cache_mutex);

    // Set default configuration
    renderer->config.max_width = 80;
    renderer->config.max_height = 24;
    renderer->config.preserve_aspect_ratio = TRUE;
    renderer->config.dither = FALSE;
    renderer->config.color_space = CHAFA_COLOR_SPACE_RGB;
    renderer->config.profile.protocol = RENDER_PROTOCOL_AUTO;
    renderer->config.profile.dither_enabled = FALSE;
    renderer->config.profile.work_factor = 9;
    renderer->config.profile.gamma = 1.0;
    renderer->config.profile.text_symbol_mode = TEXT_SYMBOL_MODE_AUTO;
    renderer->config.profile.color_enhance = COLOR_ENHANCE_OFF;
    renderer->config.profile.kitty_transfer = KITTY_TRANSFER_AUTO;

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

    if (renderer->cache) {
        g_hash_table_destroy(renderer->cache);
    }

    g_mutex_clear(&renderer->cache_mutex);
    g_free(renderer);
}

// Initialize renderer with configuration
ErrorCode renderer_initialize(ImageRenderer *renderer, const RendererConfig *config) {
    if (!renderer) {
        return ERROR_MEMORY_ALLOC;
    }

    // Update configuration if provided
    if (config) {
        renderer->config = *config;
    }

    // Get terminal information and detect capabilities
    ChafaTermDb *term_db = chafa_term_db_get_default();
    if (!term_db) {
        return ERROR_CHAFA_INIT;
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
        return ERROR_CHAFA_INIT;
    }

    RenderProtocol protocol = renderer_get_protocol(renderer);
    renderer->config.profile.protocol = protocol;
    gboolean force_text_mode = protocol == RENDER_PROTOCOL_TEXT;
    gboolean force_kitty_mode = protocol == RENDER_PROTOCOL_KITTY;
    gboolean force_iterm2_mode = protocol == RENDER_PROTOCOL_ITERM2;
    gboolean force_sixel_mode = protocol == RENDER_PROTOCOL_SIXEL;
    if (force_sixel_mode || force_kitty_mode || force_iterm2_mode) {
        ChafaTermInfo *fallback = chafa_term_db_get_fallback_info(term_db);
        if (fallback) {
            chafa_term_info_supplement(term_info, fallback);
            chafa_term_info_unref(fallback);
        }
    }

    // Create canvas configuration
    ChafaCanvasConfig *canvas_config = chafa_canvas_config_new();
    if (!canvas_config) {
        chafa_term_info_unref(term_info);
        return ERROR_CHAFA_INIT;
    }

    // Configure canvas with terminal-adaptive settings
    ChafaCanvasMode mode = renderer_get_best_canvas_mode(term_info);
    ChafaPixelMode pixel_mode = renderer_get_best_pixel_mode(term_info);
    if (force_text_mode) {
        pixel_mode = CHAFA_PIXEL_MODE_SYMBOLS;
        mode = CHAFA_CANVAS_MODE_TRUECOLOR;
    } else if (force_kitty_mode) {
        pixel_mode = CHAFA_PIXEL_MODE_KITTY;
        mode = CHAFA_CANVAS_MODE_TRUECOLOR;
    } else if (force_iterm2_mode) {
        pixel_mode = CHAFA_PIXEL_MODE_ITERM2;
        mode = CHAFA_CANVAS_MODE_TRUECOLOR;
    } else if (force_sixel_mode) {
        pixel_mode = CHAFA_PIXEL_MODE_SIXELS;
        mode = CHAFA_CANVAS_MODE_TRUECOLOR;
    } else if (pixel_mode != CHAFA_PIXEL_MODE_SYMBOLS) {
        mode = CHAFA_CANVAS_MODE_TRUECOLOR;
    }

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
    ChafaDitherMode dither_mode = CHAFA_DITHER_MODE_NONE;
    if (renderer->config.dither) {
        dither_mode = renderer->config.dither_mode;
    } else if (pixel_mode == CHAFA_PIXEL_MODE_SIXELS) {
        dither_mode = renderer_get_sixel_default_dither_mode();
    }
    chafa_canvas_config_set_dither_mode(canvas_config, dither_mode);
    if (pixel_mode != CHAFA_PIXEL_MODE_SYMBOLS) {
        chafa_canvas_config_set_dither_grain_size(canvas_config, 1, 1);
    }
    chafa_canvas_config_set_color_extractor(canvas_config, renderer->config.color_extractor);
    gint work_factor = renderer->config.profile.work_factor;
    if (work_factor < 1) {
        work_factor = 1;
    } else if (work_factor > 9) {
        work_factor = 9;
    }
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
    renderer_cache_clear(renderer);

    return ERROR_NONE;
}

G_GNUC_INTERNAL void renderer_set_canvas_config_for_test(ImageRenderer *renderer, const ChafaCanvasConfig *config) {
    if (!renderer || !config) return;
    g_mutex_lock(&renderer->cache_mutex);
    ChafaCanvasConfig *copy = chafa_canvas_config_copy(config);
    if (renderer->canvas_config) {
        chafa_canvas_config_unref((ChafaCanvasConfig *)renderer->canvas_config);
    }
    renderer->canvas_config = copy;
    renderer->canvas_config_dirty = TRUE;
    renderer->canvas_config_override = TRUE;
    renderer_cache_clear_unlocked(renderer);
    g_mutex_unlock(&renderer->cache_mutex);
}

// Render an image file
GString* renderer_render_image_file(ImageRenderer *renderer, const char *filepath) {
    if (!renderer || !filepath) {
        return NULL;
    }

    // Check cache first
    g_mutex_lock(&renderer->cache_mutex);
    GString *cached = renderer_cache_get_unlocked(renderer, filepath);
    g_mutex_unlock(&renderer->cache_mutex);

    if (cached) {
        // Return a copy so callers can own/free it without affecting cache
        return cached;
    }

    // Load image using stream-based loader to support very long paths
    GError *error = NULL;
    GdkPixbuf *pixbuf = pixbuf_utils_load_from_stream(filepath, &error);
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

    // Render the image. Cache locking is limited to cache access; rendering owns
    // the renderer canvas and must not hold the cache mutex while it runs.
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
    if (!renderer || !pixel_data ||
        !renderer_validate_pixel_data(width, height, rowstride, n_channels, NULL)) {
        return NULL;
    }

    // Setup canvas for this image
    ErrorCode error = renderer_setup_canvas(renderer, width, height);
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

    const guint8 *pixels_to_draw = pixel_data;
    guint8 *adjusted = NULL;
    guint8 *enhanced = NULL;
    if (renderer_should_apply_gamma(renderer)) {
        adjusted = renderer_apply_gamma_copy(pixel_data, width, height, rowstride, n_channels,
                                             renderer->config.profile.gamma);
        if (adjusted) {
            pixels_to_draw = adjusted;
        }
    }
    enhanced = renderer_apply_color_enhance_copy(pixels_to_draw, width, height, rowstride,
                                                 n_channels, renderer->config.profile.color_enhance);
    if (enhanced) {
        pixels_to_draw = enhanced;
    }

    // Draw pixels to canvas
    chafa_canvas_draw_all_pixels(renderer->canvas, pixel_type,
                                pixels_to_draw, width, height, rowstride);
    g_free(enhanced);
    g_free(adjusted);

    // Generate output using detected terminal capabilities.
    GString *output = chafa_canvas_print(renderer->canvas, renderer->term_info);
    return output;
}

// Setup canvas for this image
ErrorCode renderer_setup_canvas(ImageRenderer *renderer, gint width, gint height) {
    if (!renderer) {
        return ERROR_MEMORY_ALLOC;
    }

    // Calculate output dimensions preserving aspect ratio if requested
    gint output_width = renderer->config.max_width;
    gint output_height = renderer->config.max_height;

    if (renderer->config.preserve_aspect_ratio) {
        // Calculate font aspect ratio dynamically based on terminal pixel dimensions
        gdouble font_ratio = get_terminal_cell_aspect_ratio();

        // Calculate geometry that fits within bounds
        chafa_calc_canvas_geometry(width, height, &output_width, &output_height,
                                   font_ratio, TRUE, FALSE);
    }

    if (!renderer->canvas_config || output_width <= 0 || output_height <= 0) {
        return ERROR_CHAFA_INIT;
    }

    gint cell_w, cell_h;
    get_terminal_cell_geometry(&cell_w, &cell_h);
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

static void renderer_cache_add_unlocked(ImageRenderer *renderer,
                                        const char *filepath,
                                        GString *rendered) {
    if (!renderer || !filepath || !rendered) {
        return;
    }

    gchar *key = g_strdup(filepath);
    GString *value = g_string_new_len(rendered->str, rendered->len);

    g_hash_table_remove_all(renderer->cache);
    g_hash_table_insert(renderer->cache, key, value);
}

static GString *renderer_cache_get_unlocked(ImageRenderer *renderer, const char *filepath) {
    if (!renderer || !filepath) {
        return NULL;
    }

    GString *cached = g_hash_table_lookup(renderer->cache, filepath);
    return cached ? g_string_new_len(cached->str, cached->len) : NULL;
}

static void renderer_cache_clear_unlocked(ImageRenderer *renderer) {
    if (!renderer) {
        return;
    }

    g_hash_table_remove_all(renderer->cache);
}

// Add rendered image to cache
void renderer_cache_add(ImageRenderer *renderer, const char *filepath, GString *rendered) {
    if (!renderer) {
        return;
    }
    g_mutex_lock(&renderer->cache_mutex);
    renderer_cache_add_unlocked(renderer, filepath, rendered);
    g_mutex_unlock(&renderer->cache_mutex);
}

// Get rendered image from cache
GString *renderer_cache_get(ImageRenderer *renderer, const char *filepath) {
    if (!renderer) {
        return NULL;
    }
    g_mutex_lock(&renderer->cache_mutex);
    GString *rendered = renderer_cache_get_unlocked(renderer, filepath);
    g_mutex_unlock(&renderer->cache_mutex);
    return rendered;
}

// Clear all cached images
void renderer_cache_clear(ImageRenderer *renderer) {
    if (!renderer) {
        return;
    }
    g_mutex_lock(&renderer->cache_mutex);
    renderer_cache_clear_unlocked(renderer);
    g_mutex_unlock(&renderer->cache_mutex);
}

// Update terminal size information
ErrorCode renderer_update_terminal_size(ImageRenderer *renderer) {
    if (!renderer) {
        return ERROR_MEMORY_ALLOC;
    }

    ChafaTermDb *term_db = chafa_term_db_get_default();
    if (!term_db) {
        return ERROR_CHAFA_INIT;
    }

    // Force TrueColor support detection
    gchar **envp = g_get_environ();
    envp = g_environ_setenv(envp, "COLORTERM", "truecolor", TRUE);
    const gchar *term_env = g_environ_getenv(envp, "TERM");
    if (!term_env || g_strcmp0(term_env, "dumb") == 0) {
        envp = g_environ_setenv(envp, "TERM", "xterm-256color", TRUE);
    }
    ChafaTermInfo *term_info = chafa_term_db_detect(term_db, envp);
    g_strfreev(envp);

    if (!term_info) {
        return ERROR_CHAFA_INIT;
    }

    g_mutex_lock(&renderer->cache_mutex);
    ChafaTermInfo *previous_term = renderer->term_info;
    renderer->term_info = term_info;
    gboolean invalidate_cache = FALSE;

    RenderProtocol protocol = renderer_get_protocol(renderer);
    gboolean force_text_mode = protocol == RENDER_PROTOCOL_TEXT;
    gboolean force_kitty_mode = protocol == RENDER_PROTOCOL_KITTY && !force_text_mode;
    gboolean force_iterm2_mode = protocol == RENDER_PROTOCOL_ITERM2 && !force_kitty_mode && !force_text_mode;
    gboolean force_sixel_mode = protocol == RENDER_PROTOCOL_SIXEL && !force_kitty_mode && !force_iterm2_mode && !force_text_mode;
    if (force_sixel_mode || force_kitty_mode || force_iterm2_mode) {
        ChafaTermInfo *fallback = chafa_term_db_get_fallback_info(term_db);
        if (fallback) {
            chafa_term_info_supplement(renderer->term_info, fallback);
            chafa_term_info_unref(fallback);
        }
    }

    // Apply best modes from the new terminal info
    if (renderer->canvas_config && !renderer->canvas_config_override) {
        ChafaCanvasMode mode = renderer_get_best_canvas_mode(renderer->term_info);
        ChafaPixelMode pixel_mode = renderer_get_best_pixel_mode(renderer->term_info);
        if (force_text_mode) {
            pixel_mode = CHAFA_PIXEL_MODE_SYMBOLS;
            mode = CHAFA_CANVAS_MODE_TRUECOLOR;
        } else if (force_kitty_mode) {
            pixel_mode = CHAFA_PIXEL_MODE_KITTY;
            mode = CHAFA_CANVAS_MODE_TRUECOLOR;
        } else if (force_iterm2_mode) {
            pixel_mode = CHAFA_PIXEL_MODE_ITERM2;
            mode = CHAFA_CANVAS_MODE_TRUECOLOR;
        } else if (force_sixel_mode) {
            pixel_mode = CHAFA_PIXEL_MODE_SIXELS;
            mode = CHAFA_CANVAS_MODE_TRUECOLOR;
        } else if (pixel_mode != CHAFA_PIXEL_MODE_SYMBOLS) {
            mode = CHAFA_CANVAS_MODE_TRUECOLOR;
        }

        ChafaDitherMode dither_mode = renderer->config.dither ? renderer->config.dither_mode :
            pixel_mode == CHAFA_PIXEL_MODE_SIXELS ? renderer_get_sixel_default_dither_mode() : CHAFA_DITHER_MODE_NONE;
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
            invalidate_cache = TRUE;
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
    gint cell_w, cell_h;
    get_terminal_cell_geometry(&cell_w, &cell_h);
    gdouble aspect = get_terminal_cell_aspect_ratio();
    if (cell_w != renderer->cache_cell_width || cell_h != renderer->cache_cell_height ||
        aspect != renderer->cache_cell_aspect) invalidate_cache = TRUE;
    renderer->cache_cell_width = cell_w;
    renderer->cache_cell_height = cell_h;
    renderer->cache_cell_aspect = aspect;

    if (width != renderer->config.max_width || height - 3 != renderer->config.max_height) invalidate_cache = TRUE;
    if (!invalidate_cache && previous_term) {
        for (gint seq = 0; seq < CHAFA_TERM_SEQ_MAX; seq++) {
            if (g_strcmp0(chafa_term_info_get_seq(previous_term, seq), chafa_term_info_get_seq(term_info, seq))) {
                invalidate_cache = TRUE;
                break;
            }
        }
    }
    if (invalidate_cache) {
        renderer_cache_clear_unlocked(renderer);
    }
    if (previous_term) chafa_term_info_unref(previous_term);
    renderer->config.max_width = width;
    renderer->config.max_height = height - 3; // Leave space for UI
    g_mutex_unlock(&renderer->cache_mutex);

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

    GError *error = NULL;
    GdkPixbuf *pixbuf = pixbuf_utils_load_from_stream(filepath, &error);
    if (!pixbuf) {
        if (error) {
            g_error_free(error);
        }
        return ERROR_INVALID_IMAGE;
    }

    *width = gdk_pixbuf_get_width(pixbuf);
    *height = gdk_pixbuf_get_height(pixbuf);

    g_object_unref(pixbuf);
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
        return protocol == RENDER_PROTOCOL_KITTY ||
               protocol == RENDER_PROTOCOL_ITERM2 ||
               protocol == RENDER_PROTOCOL_SIXEL;
    }

    return chafa_canvas_config_get_pixel_mode(renderer->canvas_config) != CHAFA_PIXEL_MODE_SYMBOLS;
}
