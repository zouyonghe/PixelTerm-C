#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <poll.h>
#include <fcntl.h>
#include <errno.h>
#include <locale.h>
#include <unistd.h>
#include <math.h>

#include <glib.h>

#include "app.h"
#include "app_startup.h"
#include "app_cli.h"
#include "app_config_runtime.h"
#include "input.h"
#include "input_dispatch.h"
#include "common.h"
#include "terminal_output.h"
#include "media_utils.h"
#include "terminal_probe.h"
#include "ui_render_utils.h"
#include "text_utils.h"

// Global application instance
static PixelTermApp *g_app = NULL;
static volatile sig_atomic_t g_terminate_requested = 0;
static volatile sig_atomic_t g_last_signal = 0;
static volatile sig_atomic_t g_signal_wake_fd = -1;
static int g_signal_read_fd = -1;


// Signal handler for graceful shutdown
static void signal_handler(int sig) {
    int saved_errno = errno;
    if (sig != SIGWINCH) {
        g_last_signal = sig;
        g_terminate_requested = 1;
    }
    if (g_signal_wake_fd >= 0) {
        const unsigned char wake = 1;
        while (write(g_signal_wake_fd, &wake, sizeof(wake)) < 0 && errno == EINTR) {}
    }
    errno = saved_errno;
}

static void main_wait_for_activity(InputHandler *input_handler, gint64 deadline_us, gboolean watch_input) {
    struct pollfd descriptors[2] = {
        {.fd = watch_input ? STDIN_FILENO : -1, .events = POLLIN},
        {.fd = g_signal_read_fd, .events = POLLIN}
    };
    nfds_t count = g_signal_read_fd >= 0 ? 2 : 1;
    gint64 remaining = deadline_us - g_get_monotonic_time();
    if (remaining <= 0 || g_terminate_requested || input_handler->should_exit) return;
    gint timeout = (gint)((remaining + 999) / 1000);
    int result = poll(descriptors, count, timeout);
    if (result < 0 && errno != EINTR) {
        input_handler->should_exit = TRUE;
        return;
    }
    if (result > 0 && descriptors[1].revents) {
        unsigned char bytes[32];
        ssize_t drained = read(g_signal_read_fd, bytes, sizeof(bytes));
        (void)drained;
    }
}

static gint64 main_next_deadline(PixelTermApp *app, InputHandler *input_handler, gint64 now_us) {
    /* Some terminals change geometry without delivering SIGWINCH. */
    gint64 deadline = now_us + 250000;
    if (app->delete_pending && app->delete_deadline_us) deadline = MIN(deadline, app->delete_deadline_us);
    if (app->input.single_click.pending)
        deadline = MIN(deadline, app->input.single_click.pending_time + INPUT_DOUBLE_CLICK_THRESHOLD_US + 1);
    if (app->input.preview_click.pending)
        deadline = MIN(deadline, app->input.preview_click.pending_time + INPUT_DOUBLE_CLICK_THRESHOLD_US + 1);
    if (app->input.file_manager_click.pending)
        deadline = MIN(deadline, app->input.file_manager_click.pending_time + INPUT_DOUBLE_CLICK_THRESHOLD_US + 1);
    gint64 reply = MIN(input_handler->reply_idle_deadline_us, input_handler->reply_deadline_us);
    if (reply > now_us) deadline = MIN(deadline, reply);
    if (app->async.image_pending) deadline = MIN(deadline, now_us + 10000);
    if (app->video_player && video_player_is_playing(app->video_player)) deadline = MIN(deadline, now_us + 10000);
    if (app->gif_player && gif_player_is_playing(app->gif_player)) deadline = MIN(deadline, now_us + 10000);
    return deadline;
}

static ErrorCode run_application_cleanup(InputHandler *input_handler) {
    if (!input_handler) {
        return ERROR_NONE;
    }

    terminal_probe_retry_restore();
    const char clear[] = "\033[2J\033[H\033[0m";
    gboolean cleared = terminal_output_write(clear, sizeof(clear) - 1);

    input_disable_mouse(input_handler);
    gboolean original_known = input_handler->has_orig_termios;
    ErrorCode restore_error = input_disable_raw_mode(input_handler);
    input_handler_destroy(input_handler);
    gboolean restored = terminal_probe_retry_restore();
    if (!restored || (!original_known && restore_error == ERROR_TERMINAL_SIZE)) {
        return ERROR_TERMINAL_SIZE;
    }
    gboolean output_restored = terminal_output_flush();
    return cleared && output_restored ? ERROR_NONE : ERROR_OUTPUT_IO;
}

static ErrorCode finish_application(InputHandler *input_handler, ErrorCode primary_error) {
    ErrorCode cleanup_error = run_application_cleanup(input_handler);
    if (primary_error != ERROR_NONE && cleanup_error != ERROR_NONE) {
        fprintf(stderr, "Terminal restoration failed: %s\n", error_code_to_string(cleanup_error));
    }
    return primary_error != ERROR_NONE ? primary_error : cleanup_error;
}

static ErrorCode run_application_loop(PixelTermApp *app, gboolean alt_screen_enabled) {
    if (!terminal_output_flush()) return ERROR_OUTPUT_IO;
    InputHandler *input_handler = input_handler_create();
    if (!input_handler) {
        return ERROR_MEMORY_ALLOC;
    }
    input_handler->use_alt_screen = alt_screen_enabled;

    ErrorCode error = ERROR_NONE;

    error = input_handler_initialize(input_handler);
    if (error != ERROR_NONE) {
        input_handler_destroy(input_handler);
        return error;
    }

    error = input_enable_raw_mode(input_handler);
    if (error != ERROR_NONE) {
        if (!input_handler->raw_mode_enabled) {
            input_handler_destroy(input_handler);
            return error;
        }
        return finish_application(input_handler, error);
    }

    error = input_enable_mouse(input_handler);
    if (error != ERROR_NONE) {
        return finish_application(input_handler, error);
    }

    // Initial render
    if (!terminal_output_flush()) {
        return finish_application(input_handler, ERROR_OUTPUT_IO);
    }
    if (input_handler->alt_screen_enabled) {
        app->suppress_full_clear = TRUE;
    }
    error = app_render_by_mode(app);
    if (app->suppress_full_clear) {
        app->suppress_full_clear = FALSE;
    }
    if (error != ERROR_NONE) {
        return finish_application(input_handler, error);
    }

    // Main event loop
    InputEvent event;
    GQueue deferred_events = G_QUEUE_INIT;
    gint last_term_width = 0, last_term_height = 0;
    gboolean resize_pending = FALSE;
    gint64 resize_settle_deadline_us = 0;
    gint64 output_blocked_since_us = 0;
    // Initialize terminal size tracking
    last_term_width = input_handler->terminal_width;
    last_term_height = input_handler->terminal_height;
        
    while (app->running && !input_handler->should_exit) {
        if (app->last_error != ERROR_NONE) break;
        if (!terminal_probe_retry_restore()) {
            error = ERROR_TERMINAL_SIZE;
            break;
        }
        if (g_terminate_requested) {
            app->running = FALSE;
            input_handler->should_exit = TRUE;
            break;
        }
        gint64 now_us = g_get_monotonic_time();
        if (!terminal_output_ready(now_us)) {
            if (!output_blocked_since_us) output_blocked_since_us = now_us;
            output_blocked_since_us = MAX(output_blocked_since_us, terminal_output_chunk_progress_us());
            if (input_has_pending_input(input_handler)) {
                InputEvent deferred_event;
                error = input_get_event(input_handler, &deferred_event);
                if (error != ERROR_NONE) break;
                if (deferred_event.type == INPUT_KEY_PRESS && deferred_event.key_code == KEY_ESCAPE) {
                    app->running = FALSE;
                    input_handler->should_exit = TRUE;
                    break;
                }
                if (deferred_event.type != INPUT_KEY_PRESS || deferred_event.key_code != KEY_UNKNOWN) {
                    InputEvent *queued = g_new(InputEvent, 1);
                    *queued = deferred_event;
                    g_queue_push_tail(&deferred_events, queued);
                }
            }
            if (now_us - output_blocked_since_us >= 2 * G_TIME_SPAN_SECOND) {
                error = ERROR_OUTPUT_IO;
                break;
            }
            /* Keep deferred input bounded by the output retry cadence. */
            main_wait_for_activity(input_handler, now_us + 10000, FALSE);
            continue;
        }
        output_blocked_since_us = 0;
        
        // Check for terminal size changes
        input_update_terminal_size(input_handler);
        if (last_term_width != input_handler->terminal_width || 
            last_term_height != input_handler->terminal_height) {
            // Wait for resize events to settle before repainting heavy image frames.
            last_term_width = input_handler->terminal_width;
            last_term_height = input_handler->terminal_height;
            app->term_width = last_term_width;
            app->term_height = last_term_height;

            if (!resize_pending) {
                const gchar *path = app_get_current_filepath(app);
                MediaKind kind = path ? media_classify(path) : MEDIA_KIND_IMAGE;
                app->preserve_media_pause_on_redraw =
                    (media_is_video(kind) && app->video_player &&
                     !video_player_is_playing(app->video_player)) ||
                    (media_is_animated_image(kind) && app->gif_player &&
                     !gif_player_is_playing(app->gif_player));
            }
            input_dispatch_pause_video_for_resize(app);
            if (app->last_error != ERROR_NONE) break;
            if (app->gif_player && gif_player_is_playing(app->gif_player)) {
                error = gif_player_pause(app->gif_player);
                if (error != ERROR_NONE) break;
            }
            if (!terminal_output_ready(g_get_monotonic_time())) {
                resize_pending = TRUE;
                continue;
            }
            if (app_is_preview_mode(app)) {
                app->needs_screen_clear = TRUE;
            }
            if (!ui_clear_kitty_images(app)) {
                error = ERROR_OUTPUT_IO;
                break;
            }
            ui_clear_screen_for_refresh(app);
            if (!terminal_output_flush()) {
                error = ERROR_OUTPUT_IO;
                break;
            }
            resize_pending = TRUE;
            resize_settle_deadline_us = g_get_monotonic_time() + 100000;
            main_wait_for_activity(input_handler, resize_settle_deadline_us, FALSE);
            continue;
        }

        if (resize_pending) {
            if (g_get_monotonic_time() < resize_settle_deadline_us) {
                main_wait_for_activity(input_handler, resize_settle_deadline_us, FALSE);
                continue;
            }
            resize_pending = FALSE;
            resize_settle_deadline_us = 0;
            gboolean resume_video_after_resize = app->video_was_playing_before_resize;
            app->video_was_playing_before_resize = FALSE;
            get_terminal_size(&app->term_width, &app->term_height);
            app->suppress_full_clear = FALSE;
            error = app_render_by_mode(app);
            app->preserve_media_pause_on_redraw = FALSE;
            if (error != ERROR_NONE) break;
            if (resume_video_after_resize && app->video_player) {
                error = video_player_play(app->video_player);
                if (error != ERROR_NONE) break;
            }
            continue;
        }
        
        gboolean handled_input = FALSE;

        input_dispatch_process_pending(app);
        if (app->last_error != ERROR_NONE) break;
        if (!terminal_output_ready(g_get_monotonic_time())) continue;

        if (!g_queue_is_empty(&deferred_events) || input_has_pending_input(input_handler)) {
            if (!g_queue_is_empty(&deferred_events)) {
                InputEvent *queued = g_queue_pop_head(&deferred_events);
                event = *queued;
                g_free(queued);
                error = ERROR_NONE;
            } else error = input_get_event(input_handler, &event);
            if (error != ERROR_NONE) {
                break;
            }

            input_dispatch_handle_event(app, input_handler, &event);
            handled_input = TRUE;
        }

        if (app->last_error != ERROR_NONE) break;
        if (!terminal_output_ready(g_get_monotonic_time())) continue;
        input_dispatch_process_animations(app);
        if (app->last_error != ERROR_NONE) break;
        if (!terminal_output_ready(g_get_monotonic_time())) continue;
        app_process_async_render(app);
        if (app->last_error != ERROR_NONE) break;
        if (!terminal_output_ready(g_get_monotonic_time())) continue;
        error = app_update_video_progress(app);
        if (error != ERROR_NONE) break;

        if (handled_input) {
            continue;
        }

        if (!app->running || input_handler->should_exit) break;
        gint64 deadline = main_next_deadline(app, input_handler, g_get_monotonic_time());
        if (!input_has_pending_input(input_handler)) {
            main_wait_for_activity(input_handler, deadline, TRUE);
            continue;
        }

        error = input_get_event(input_handler, &event);
        if (error != ERROR_NONE) {
            break;
        }

        input_dispatch_handle_event(app, input_handler, &event);
    }

    g_queue_clear_full(&deferred_events, g_free);
    if (error == ERROR_NONE) error = app->last_error;
    return finish_application(input_handler, error);
}

static ErrorCode run_application(PixelTermApp *app, gboolean alt_screen_enabled) {
    if (!terminal_output_begin_session()) return ERROR_OUTPUT_IO;
    ErrorCode error = run_application_loop(app, alt_screen_enabled);
    gboolean output_restored = terminal_output_end_session();
    return error != ERROR_NONE ? error : output_restored ? ERROR_NONE : ERROR_OUTPUT_IO;
}

int main(int argc, char *argv[]) {
    // Set locale for proper character handling
    setlocale(LC_ALL, "");

    // Setup signal handlers
    struct sigaction shutdown_action = {0};
    sigemptyset(&shutdown_action.sa_mask);
    shutdown_action.sa_handler = signal_handler;
    int signal_pipe[2];
    if (pipe(signal_pipe) != 0) { perror("pipe"); return 1; }
    for (guint i = 0; i < G_N_ELEMENTS(signal_pipe); i++) {
        if (signal_pipe[i] <= STDERR_FILENO) {
            int moved = fcntl(signal_pipe[i], F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
            if (moved < 0) return 1;
            close(signal_pipe[i]);
            signal_pipe[i] = moved;
        }
        int flags = fcntl(signal_pipe[i], F_GETFL);
        int descriptor_flags = fcntl(signal_pipe[i], F_GETFD);
        if (flags < 0 || descriptor_flags < 0 ||
            fcntl(signal_pipe[i], F_SETFL, flags | O_NONBLOCK) != 0 ||
            fcntl(signal_pipe[i], F_SETFD, descriptor_flags | FD_CLOEXEC) != 0) {
            perror("fcntl"); close(signal_pipe[0]); close(signal_pipe[1]); return 1;
        }
    }
    /* Process lifetime: a handler on another thread may still be writing at exit. */
    g_signal_read_fd = signal_pipe[0];
    g_signal_wake_fd = signal_pipe[1];
    if (sigaction(SIGINT, &shutdown_action, NULL) != 0 ||
        sigaction(SIGTERM, &shutdown_action, NULL) != 0) {
        perror("sigaction");
        return 1;
    }
    shutdown_action.sa_flags = SA_RESTART;
    if (sigaction(SIGWINCH, &shutdown_action, NULL) != 0) {
        perror("sigaction");
        return 1;
    }

    /* Ignore SIGPIPE so broken pipe writes return EPIPE instead of terminating. */
    struct sigaction pipe_action = {0};
    sigemptyset(&pipe_action.sa_mask);
    pipe_action.sa_handler = SIG_IGN;
    if (sigaction(SIGPIPE, &pipe_action, NULL) != 0) {
        perror("sigaction");
        return 1;
    }

    // Parse command line arguments
    char *path = NULL;
    AppConfig config;
    AppStartupPathDecision startup = {0};
    app_config_init(&config);
    
    ErrorCode error = app_parse_arguments(argc, argv, &path, &config);
    if (error != ERROR_NONE) {
        if (path) g_free(path);
        if (error == ERROR_HELP_EXIT || error == ERROR_VERSION_EXIT) {
            return 0;
        }
        return 1;
    }
    
    app_config_resolve_protocol(&config);

    // Create and initialize application
    g_app = app_create();
    if (!g_app) {
        g_free(path);
        return 1;
    }

    app_config_apply_runtime(g_app, &config);
    error = app_initialize(g_app, g_app->render_profile.dither_enabled);
    if (error != ERROR_NONE) {
        fprintf(stderr, "Failed to initialize application: %s\n", error_code_to_string(error));
        app_destroy(g_app);
        g_free(path);
        return 1;
    }

    // Validate and classify startup path
    error = app_startup_classify_path(path, &startup);
    if (error != ERROR_NONE) {
        const char *display_path = path ? path : "current directory";
        gchar *safe_display_path = sanitize_for_terminal(display_path);
        if (startup.failure_errno != 0) {
            fprintf(stderr, "Error: Cannot open '%s': %s\n",
                    safe_display_path,
                    g_strerror(startup.failure_errno));
        } else if (error == ERROR_INVALID_IMAGE) {
            fprintf(stderr, "Unsupported file type: %s\n", safe_display_path);
        } else {
            fprintf(stderr, "Error: Path '%s' not found or inaccessible\n", safe_display_path);
        }
        g_free(safe_display_path);
        app_destroy(g_app);
        g_free(path);
        return 1;
    }

    g_free(path);
    path = startup.path;

    if (startup.kind == APP_STARTUP_PATH_DIRECTORY) {
        error = app_load_directory(g_app, path);
        if (error == ERROR_NONE) {
            // Always start in file manager for directories
            error = app_enter_file_manager(g_app);
        }
    } else {
        if (startup.kind == APP_STARTUP_PATH_BOOK) {
            error = app_open_book(g_app, path);
            if (error == ERROR_NONE) {
                error = app_enter_book_page(g_app, 0);
            }
        } else {
            // Load the single valid file as normal
            error = app_load_single_file(g_app, path);
        }
    }

    if (error != ERROR_NONE) {
        gchar *safe_path = sanitize_for_terminal(path);
        fprintf(stderr, "Error: Failed to load images from '%s'\n", safe_path);
        g_free(safe_path);
        app_destroy(g_app);
        g_free(path);
        return 1;
    }

    if (!app_has_images(g_app) && !app_is_book_mode(g_app) && !app_is_book_preview_mode(g_app) &&
        !app_is_file_manager_mode(g_app)) {
        // No displayable content: start in file manager mode for browsing
        error = app_enter_file_manager(g_app);
        if (error != ERROR_NONE) {
            fprintf(stderr, "Failed to start file manager: %s\n", error_code_to_string(error));
            app_destroy(g_app);
            g_free(path);
            return 1;
        }
        error = run_application(g_app, config.alt_screen_enabled);
        if (error != ERROR_NONE) {
            fprintf(stderr, "Application error: %s\n", error_code_to_string(error));
        }
        app_destroy(g_app);
        g_free(path);
        g_app = NULL;
        if (g_terminate_requested) {
            if (g_last_signal == SIGINT) return 130;
            if (g_last_signal == SIGTERM) return 143;
            return 1;
        }
        return error == ERROR_NONE ? 0 : 1;
    }

    // Run main application loop
    error = run_application(g_app, config.alt_screen_enabled);
    if (error != ERROR_NONE) {
        fprintf(stderr, "Application error: %s\n", error_code_to_string(error));
    }

    // Cleanup
    app_destroy(g_app);
    g_free(path);
    g_app = NULL;

    if (g_terminate_requested) {
        if (g_last_signal == SIGINT) return 130;
        if (g_last_signal == SIGTERM) return 143;
        return 1;
    }
    return error == ERROR_NONE ? 0 : 1;
}
