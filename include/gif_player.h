#ifndef GIF_PLAYER_H
#define GIF_PLAYER_H

#include <gdk-pixbuf/gdk-pixbuf.h>

#include "common.h"
#include "render_profile.h"
#include "renderer.h"

typedef struct GifAnimation GifAnimation;
typedef struct GifCursor GifCursor;

// GIF animation player structure
typedef struct {
    gboolean is_playing;
    gboolean is_animated;
    gint current_frame;
    gint total_frames;
    gint frame_delay;  // in milliseconds
    gint loop_count;
    gint current_loop;
    guint timer_id;    // For storing timer source ID
    ChafaCanvas *canvas;  // Canvas for rendering frames
    gchar *filepath;
    
    // Animation state
    GifAnimation *animation;
    GifCursor *iter;
    gboolean resume_from_current_frame;

    // Native Kitty animation state
    guint32 kitty_animation_id;
    gboolean kitty_animation_prepared;
    gboolean kitty_animation_complete;
    gboolean kitty_animation_disabled;
    guint kitty_animation_frame_count;
    /* Native preload and displayed playback have independent clocks. */
    GifCursor *kitty_animation_iter;
    GArray *kitty_animation_delays;
    guint kitty_animation_resume_frame;
    gint64 kitty_animation_play_started_us;
    gint64 kitty_animation_play_position_us;
    gboolean kitty_animation_hidden;
    gboolean synthetic_timeline;
    gint64 kitty_animation_elapsed_ms;
    gint kitty_animation_current_delay_ms;
    gint kitty_animation_source_width;
    gint kitty_animation_source_height;
    gint kitty_animation_display_width;
    gint kitty_animation_display_height;
    guint kitty_animation_unchanged_ticks;
    GPtrArray *kitty_animation_shm_names;
    GString *kitty_animation_upload;
    gsize kitty_animation_upload_offset;
    gint kitty_animation_transfer_width;
    gint kitty_animation_transfer_height;
    
    // Renderer reference
    ImageRenderer *renderer;
    gboolean owns_renderer;

    // Render layout for single image mode
    gint render_area_top_row;
    gint render_area_height;
    gint render_max_width;
    gint render_max_height;
    gint render_term_width;
    gint render_term_height;
    gboolean render_layout_valid;
    gint last_frame_top_row;
    gint last_frame_height;
    gint fixed_frame_top_row;
    gboolean fixed_frame_valid;
    gboolean terminal_valid;
    RenderProtocol terminal_protocol;
    GString *frame_output;
    GString *last_frame_text;
    gint last_frame_padding;
} GifPlayer;

// GIF Player functions
/**
 * @brief Creates a new `GifPlayer` instance.
 *
 * Allocates memory for a new `GifPlayer` structure and initializes its
 * members to default values (e.g., NULL pointers, zero counts).
 *
 * @param profile Non-NULL rendering settings copied into the default renderer.
 * @return A newly allocated player, or NULL if profile is NULL or allocation fails.
 */
GifPlayer *gif_player_new(const RenderProfile *profile);
/**
 * @brief Destroys a `GifPlayer` instance and frees all associated resources.
 *
 * This function stops any active GIF playback and cleans up all allocated
 * memory, including the GifAnimation and ImageRenderer.
 *
 * @param player A pointer to the `GifPlayer` instance to destroy.
 */
void gif_player_destroy(GifPlayer *player);
/**
 * @brief Sets the image renderer to be used by the GIF player.
 * 
 * This allows the GIF player to use a specific `ImageRenderer` instance
 * for processing and rendering GIF frames. The caller retains ownership
 * of the renderer provided here.
 * 
 * @param player A pointer to the `GifPlayer` instance.
 * @param renderer A pointer to the `ImageRenderer` instance to set.
 */
void gif_player_set_renderer(GifPlayer *player, ImageRenderer *renderer);
/**
 * @brief Sets the render area to avoid overwriting UI text during playback.
 *
 * @param player A pointer to the `GifPlayer` instance.
 * @param term_width Terminal width in characters.
 * @param term_height Terminal height in characters.
 * @param area_top_row Top row (1-based) of the image area.
 * @param area_height Height of the image area in rows.
 * @param max_width Maximum render width in characters.
 * @param max_height Maximum render height in characters.
 * @return `ERROR_NONE` on success or no change, or the cleanup/presentation error.
 */
ErrorCode gif_player_set_render_area(GifPlayer *player,
                                gint term_width,
                                gint term_height,
                                gint area_top_row,
                                gint area_height,
                                gint max_width,
                                gint max_height);
/**
 * @brief Loads a GIF file for playback.
 * 
 * This function loads the specified GIF file, determines if it's animated,
 * and extracts relevant animation properties such as total frames, frame delays,
 * and loop count. Any previously loaded GIF is stopped and unloaded.
 * 
 * @param player A pointer to the `GifPlayer` instance.
 * @param filepath The path to the GIF file to load.
 * @return `ERROR_NONE` on successful loading, or an appropriate `ErrorCode`
 *         if the file is not found, is not a valid GIF, or loading fails.
 */
ErrorCode gif_player_load(GifPlayer *player, const gchar *filepath);
/**
 * @brief Starts or resumes playback of the loaded animated GIF.
 * 
 * If a GIF is loaded and is animated, this function initiates the timer
 * to sequentially display frames, creating an animation effect.
 * 
 * @param player A pointer to the `GifPlayer` instance.
 * @return `ERROR_NONE` on success, `ERROR_INVALID_IMAGE` if no animated GIF is
 *         loaded, or `ERROR_OUTPUT_IO` on failed terminal submission or cleanup.
 */
ErrorCode gif_player_play(GifPlayer *player);
/**
 * @brief Suspends playback for redraw while preserving the current frame.
 * @return `ERROR_NONE` on success or no active playback, or `ERROR_OUTPUT_IO`
 *         if native animation cleanup fails.
 */
ErrorCode gif_player_prepare_for_redraw(GifPlayer *player);
/* Render the iterator's current frame without advancing or starting playback. */
ErrorCode gif_player_refresh_paused_frame(GifPlayer *player);
/**
 * @brief Pauses playback of the loaded animated GIF.
 * 
 * This function stops the timer responsible for advancing GIF frames,
 * effectively pausing the animation at its current frame.
 * 
 * @param player A pointer to the `GifPlayer` instance.
 * @return `ERROR_NONE` on success, `ERROR_INVALID_IMAGE` for a NULL player,
 *         or `ERROR_OUTPUT_IO` if the native animation stop command fails.
 */
ErrorCode gif_player_pause(GifPlayer *player);
/**
 * @brief Stops playback of the loaded animated GIF and resets its state.
 * 
 * This function halts the animation, resets the current frame to the beginning,
 * and clears any animation-related internal state.
 * 
 * @param player A pointer to the `GifPlayer` instance.
 * @return `ERROR_NONE` on success, `ERROR_INVALID_IMAGE` for a NULL player,
 *         or `ERROR_OUTPUT_IO` if image release is blocked or fails submission.
 */
ErrorCode gif_player_stop(GifPlayer *player);
/**
 * @brief Checks if the GIF player is currently playing an animation.
 * 
 * @param player A pointer to the constant `GifPlayer` instance.
 * @return `TRUE` if an animation is active, `FALSE` otherwise.
 */
gboolean gif_player_is_playing(const GifPlayer *player);
/**
 * @brief Checks if the currently loaded GIF is animated.
 * 
 * @param player A pointer to the constant `GifPlayer` instance.
 * @return `TRUE` if an animated GIF is loaded, `FALSE` otherwise.
 */
gboolean gif_player_is_animated(const GifPlayer *player);
/**
 * @brief Returns whether the requested path is currently loaded.
 *
 * The returned value does not expose the player's internal path storage.
 * Call from the player-owning main context.
 *
 * @param player A pointer to the GIF player.
 * @param filepath A borrowed path to compare.
 * @return TRUE when the loaded path matches, otherwise FALSE.
 */
gboolean gif_player_is_loaded_file(const GifPlayer *player, const gchar *filepath);
/**
 * @brief Updates the color enhancement setting of the GIF renderer.
 *
 * Call from the player-owning main context before playback starts.
 *
 * @param player A pointer to the GIF player.
 * @param color_enhance The renderer color enhancement mode.
 */
void gif_player_set_color_enhance(GifPlayer *player, ColorEnhanceMode color_enhance);
/**
 * @brief Updates the GIF player's internal terminal size information.
 * 
 * This function should be called when the terminal dimensions change to ensure
 * that GIF frames are rendered correctly according to the new size.
 * 
 * @param player A pointer to the `GifPlayer` instance.
 * @return `ERROR_NONE` on success.
 */
ErrorCode gif_player_update_terminal_size(GifPlayer *player);

#endif // GIF_PLAYER_H
