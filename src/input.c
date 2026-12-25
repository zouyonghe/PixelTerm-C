#include "input.h"
#include "input_internal.h"
#include "terminal_probe.h"
#include "terminal_output.h"
#include <termios.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <sys/time.h>
#include <sys/select.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>

static gboolean input_discard_control_string(InputHandler *handler);
static gboolean g_scroll_coalesce_active = FALSE;

#define INPUT_SGR_MOUSE_BUTTON_MAX 255

static gboolean input_read_error_is_transient(int error_number) {
    return error_number == EINTR || error_number == EAGAIN || error_number == EWOULDBLOCK;
}

static void input_handle_select_result(InputHandler *handler, int result, int error_number) {
    if (handler && result < 0 && !input_read_error_is_transient(error_number)) {
        handler->should_exit = TRUE;
    }
}

static void input_handle_read_result(InputHandler *handler, ssize_t result, int error_number) {
    if (!handler) {
        return;
    }
    if (result == 0 || (result < 0 && !input_read_error_is_transient(error_number))) {
        handler->should_exit = TRUE;
    }
}

static gboolean input_parse_sgr_int(const gchar *text, gint min_value, gint max_value, gint *out_value) {
    if (!text || !out_value) {
        return FALSE;
    }

    errno = 0;
    char *end = NULL;
    long value = strtol(text, &end, 10);
    if (errno != 0 || end == text || (end && *end != '\0')) {
        return FALSE;
    }
    if (value < min_value || value > max_value) {
        return FALSE;
    }

    *out_value = (gint)value;
    return TRUE;
}

gboolean input_mouse_click_is_double(gint64 last_click_time_us,
                                     gint64 now_us,
                                     MouseButton last_click_button,
                                     MouseButton button,
                                     gint last_click_x,
                                     gint last_click_y,
                                     gint x,
                                     gint y) {
    return last_click_time_us > 0 &&
           now_us - last_click_time_us < INPUT_DOUBLE_CLICK_THRESHOLD_US &&
           abs(x - last_click_x) <= 1 &&
           y == last_click_y &&
           button == last_click_button;
}
static InputRawModeObserverForTest g_input_enable_raw_mode_observer_for_test = NULL;
static InputRawModeObserverForTest g_input_disable_raw_mode_observer_for_test = NULL;
static gpointer g_input_enable_raw_mode_observer_user_data = NULL;
static gpointer g_input_disable_raw_mode_observer_user_data = NULL;

void input_set_enable_raw_mode_observer_for_test(InputRawModeObserverForTest observer,
                                                 gpointer user_data) {
    g_input_enable_raw_mode_observer_for_test = observer;
    g_input_enable_raw_mode_observer_user_data = observer ? user_data : NULL;
}

void input_set_disable_raw_mode_observer_for_test(InputRawModeObserverForTest observer,
                                                  gpointer user_data) {
    g_input_disable_raw_mode_observer_for_test = observer;
    g_input_disable_raw_mode_observer_user_data = observer ? user_data : NULL;
}

void input_reset_raw_mode_observers_for_test(void) {
    g_input_enable_raw_mode_observer_for_test = NULL;
    g_input_disable_raw_mode_observer_for_test = NULL;
    g_input_enable_raw_mode_observer_user_data = NULL;
    g_input_disable_raw_mode_observer_user_data = NULL;
}

// Create a new input handler
InputHandler* input_handler_create(void) {
    InputHandler *handler = g_new0(InputHandler, 1);
    if (!handler) {
        return NULL;
    }

    handler->raw_mode_enabled = FALSE;
    handler->mouse_enabled = FALSE;
    handler->use_alt_screen = TRUE;
    handler->alt_screen_enabled = FALSE;
    handler->terminal_width = 80;
    handler->terminal_height = 24;
    handler->should_exit = FALSE;
    handler->has_orig_termios = FALSE;
    handler->last_scroll_button = (MouseButton)0;
    handler->last_scroll_x = 0;
    handler->last_scroll_y = 0;
    handler->ignore_input_until_us = 0;
    handler->has_pending_event = FALSE;
    handler->has_pending_byte = FALSE;
    handler->apc_discarding = FALSE;
    handler->apc_saw_esc = FALSE;

    return handler;
}

// Destroy input handler
void input_handler_destroy(InputHandler *handler) {
    if (!handler) {
        return;
    }

    // Ensure terminal is restored to normal mode
    if (handler->raw_mode_enabled) {
        input_disable_raw_mode(handler);
    }

    g_free(handler);
}

void input_handler_reset_mouse_timing(InputHandler *handler) {
    if (!handler) {
        return;
    }

    handler->last_click_time_us = 0;
    handler->last_click_x = 0;
    handler->last_click_y = 0;
    handler->last_click_button = (MouseButton)0;
    handler->last_scroll_time_us = 0;
    handler->last_scroll_button = (MouseButton)0;
    handler->last_scroll_x = 0;
    handler->last_scroll_y = 0;
    handler->ignore_input_until_us = 0;
}

// Initialize input handler
ErrorCode input_handler_initialize(InputHandler *handler) {
    if (!handler) {
        return ERROR_MEMORY_ALLOC;
    }

    // Get initial terminal size
    ErrorCode error = input_update_terminal_size(handler);
    if (error != ERROR_NONE) {
        return error;
    }

    return ERROR_NONE;
}

// Enable raw terminal mode
ErrorCode input_enable_raw_mode(InputHandler *handler) {
    if (g_input_enable_raw_mode_observer_for_test) {
        g_input_enable_raw_mode_observer_for_test(handler,
                                                  g_input_enable_raw_mode_observer_user_data);
    }

    if (!handler) {
        return ERROR_NONE;
    }

    // Check if stdin is a terminal
    gboolean restored_original = FALSE;
    if (!terminal_probe_retry_restore_for_input(&restored_original)) return ERROR_TERMINAL_SIZE;
    if (restored_original) handler->raw_mode_enabled = FALSE;
    if (handler->raw_mode_enabled) return ERROR_NONE;
    if (!isatty(STDIN_FILENO)) {
        return ERROR_NONE;
    }

    struct termios term;
    if (tcgetattr(STDIN_FILENO, &term) != 0) {
        return ERROR_TERMINAL_SIZE;
    }

    // Save original settings for restoration
    handler->orig_termios = term;
    handler->has_orig_termios = TRUE;

    // Modify terminal settings for raw mode but keep ISIG for Ctrl+C
    term.c_lflag &= ~(ICANON | ECHO | IEXTEN);
    term.c_lflag |= ISIG; // Keep signal handling for Ctrl+C
    term.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    term.c_cflag |= CS8;
    // Keep OPOST enabled for proper text formatting and alignment
    // term.c_oflag &= ~OPOST;  // Commented out to allow proper text formatting
    term.c_cc[VMIN] = 1;  // Minimum number of characters for non-canonical read
    term.c_cc[VTIME] = 0; // Timeout in deciseconds for non-canonical read

    if (tcsetattr(STDIN_FILENO, TCSANOW, &term) != 0) {
        return ERROR_TERMINAL_SIZE;
    }

    handler->raw_mode_enabled = TRUE;
    // Record attempted controls before submission so failed entry can unwind.
    if (isatty(STDOUT_FILENO)) {
        if (handler->use_alt_screen) {
            handler->alt_screen_enabled = TRUE;
        }
        const char *entry = handler->use_alt_screen ? "\033[?1049h\033[?25l" : "\033[?25l";
        if (!terminal_output_write(entry, strlen(entry))) return ERROR_OUTPUT_IO;
    }
    return ERROR_NONE;
}

// Disable raw terminal mode
ErrorCode input_disable_raw_mode(InputHandler *handler) {
    if (g_input_disable_raw_mode_observer_for_test) {
        g_input_disable_raw_mode_observer_for_test(handler,
                                                   g_input_disable_raw_mode_observer_user_data);
    }

    if (!handler || !handler->raw_mode_enabled) {
        return ERROR_NONE;
    }

    gboolean restored = TRUE;
    if (handler->has_orig_termios) {
        /* Preserve the outer settings even if stdin is temporarily no longer a TTY. */
        restored = terminal_probe_restore_original(&handler->orig_termios);
    } else if (isatty(STDIN_FILENO)) {
        struct termios term;
        if (tcgetattr(STDIN_FILENO, &term) == 0) {
            term.c_lflag |= (ICANON | ECHO);
            restored = terminal_probe_restore_original(&term);
        } else {
            restored = FALSE;
        }
    } else {
        restored = FALSE;
    }

    // Restore main screen (if we switched), then show cursor
    terminal_output_defer(handler->alt_screen_enabled ?
        "\033[?1049l\033[0m\033[?25h" : "\033[0m\033[?25h", TERMINAL_OUTPUT_RESTORE);
    /* The queue, rather than raw_mode_enabled, now owns pending screen restoration. */
    handler->alt_screen_enabled = FALSE;
    gboolean output_restored = terminal_output_flush();

    handler->raw_mode_enabled = !restored;
    return !restored ? ERROR_TERMINAL_SIZE : output_restored ? ERROR_NONE : ERROR_OUTPUT_IO;
}

// Enable mouse tracking
ErrorCode input_enable_mouse(InputHandler *handler) {
    if (!handler || handler->mouse_enabled) {
        return ERROR_NONE;
    }

    if (!isatty(STDOUT_FILENO)) {
        return ERROR_NONE;
    }

    // Enable mouse tracking with button event tracking (supports scroll wheel)
    handler->mouse_enabled = TRUE;
    const char enable[] = "\033[?1002;1006h";
    return terminal_output_write(enable, sizeof(enable) - 1) ? ERROR_NONE : ERROR_OUTPUT_IO;
}

// Disable mouse tracking
ErrorCode input_disable_mouse(InputHandler *handler) {
    if (!handler || !handler->mouse_enabled) {
        return ERROR_NONE;
    }

    // Disable mouse tracking
    terminal_output_defer("\033[?1002;1006l", TERMINAL_OUTPUT_RESTORE);
    handler->mouse_enabled = FALSE;
    return terminal_output_flush() ? ERROR_NONE : ERROR_OUTPUT_IO;
}

/* shortcut: ESC/Alt keys and replies share bytes; allow 250 ms idle gaps,
 * and revisit this bound if supporting slower terminal transports. */
#define INPUT_REPLY_IDLE_TIMEOUT_US 250000
#define INPUT_REPLY_TOTAL_TIMEOUT_US 2000000

enum {
    INPUT_PREFIX_NONE,
    INPUT_PREFIX_DCS_GT,
    INPUT_PREFIX_DCS_PIPE,
    INPUT_PREFIX_APC_G
};

static void input_reply_reset(InputHandler *handler) {
    handler->apc_discarding = FALSE;
    handler->apc_saw_esc = FALSE;
    handler->csi_pending = FALSE;
    handler->csi_discarding = FALSE;
    handler->control_prefix_pending = INPUT_PREFIX_NONE;
    handler->reply_idle_deadline_us = 0;
    handler->reply_deadline_us = 0;
}

static void input_reply_start(InputHandler *handler) {
    gint64 now = g_get_monotonic_time();
    handler->reply_idle_deadline_us = now + INPUT_REPLY_IDLE_TIMEOUT_US;
    handler->reply_deadline_us = now + INPUT_REPLY_TOTAL_TIMEOUT_US;
}

static gboolean input_reply_expired(const InputHandler *handler) {
    gint64 now = g_get_monotonic_time();
    return handler->reply_idle_deadline_us > 0 &&
           (now >= handler->reply_idle_deadline_us || now >= handler->reply_deadline_us);
}

static void input_read_control_prefix(InputHandler *handler, InputEvent *event) {
    while (handler->control_prefix_pending != INPUT_PREFIX_NONE) {
        gint ch = input_read_char_with_timeout(handler, 0);
        if (ch == 0) {
            return;
        }
        guint8 prefix = handler->control_prefix_pending;
        gint expected = prefix == INPUT_PREFIX_DCS_GT ? '>' :
                        prefix == INPUT_PREFIX_DCS_PIPE ? '|' : 'G';
        if (ch != expected || input_reply_expired(handler)) {
            input_reply_reset(handler);
            if (prefix == INPUT_PREFIX_DCS_PIPE) {
                event->key_code = (KeyCode)'>';
            }
            handler->pending_byte = (guchar)ch;
            handler->has_pending_byte = TRUE;
            return;
        }
        handler->reply_idle_deadline_us = g_get_monotonic_time() + INPUT_REPLY_IDLE_TIMEOUT_US;
        if (prefix == INPUT_PREFIX_DCS_GT) {
            handler->control_prefix_pending = INPUT_PREFIX_DCS_PIPE;
        } else {
            handler->control_prefix_pending = INPUT_PREFIX_NONE;
            handler->apc_discarding = TRUE;
            if (input_discard_control_string(handler)) {
                input_reply_reset(handler);
            }
            return;
        }
    }
}

// Read and parse input event
ErrorCode input_get_event(InputHandler *handler, InputEvent *event) {
    if (!handler || !event) {
        return ERROR_MEMORY_ALLOC;
    }

    if (handler->has_pending_event) {
        *event = handler->pending_event;
        handler->has_pending_event = FALSE;
        return ERROR_NONE;
    }

    // Initialize event
    memset(event, 0, sizeof(InputEvent));
    event->type = INPUT_KEY_PRESS;
    event->key_code = KEY_UNKNOWN;

    if (input_reply_expired(handler)) {
        gboolean replay_gt = handler->control_prefix_pending == INPUT_PREFIX_DCS_PIPE;
        input_reply_reset(handler);
        if (replay_gt) {
            event->key_code = (KeyCode)'>';
            goto finish_event;
        }
    }
    if (handler->control_prefix_pending != INPUT_PREFIX_NONE) {
        input_read_control_prefix(handler, event);
        goto finish_event;
    }
    if (handler->apc_discarding || handler->csi_discarding) {
        if (!input_discard_control_string(handler)) {
            goto finish_event;
        }
        input_reply_reset(handler);
        goto finish_event;
    }

    // Read first character (treat as unsigned byte to avoid sign-extension issues)
    gint c = handler->csi_pending ? '\033' : input_read_key(handler);
    if (handler->should_exit) {
        return ERROR_INPUT_EOF;
    }
    if (c < 0) {
        c = (unsigned char)c;
    }

    // Handle escape sequences
    if (c == '\033') {
        // Check if it's an escape sequence or just ESC key
        // We use a timeout to wait for potential following characters
        gint next = handler->csi_pending ? '[' :
                    input_read_char_with_timeout(handler, INPUT_REPLY_IDLE_TIMEOUT_US / 1000);

        if (next != 0) {
            if (next == '_' || next == 'P') {
                handler->control_prefix_pending = next == 'P' ? INPUT_PREFIX_DCS_GT : INPUT_PREFIX_APC_G;
                input_reply_start(handler);
                input_read_control_prefix(handler, event);
                goto finish_event;
            }
            // We have a character following ESC
            if (next == '[' || next == 'O') {
                // ANSI escape sequence or Application Cursor Keys
                gchar buffer[32] = {0};
                gsize buf_idx = 0;
                gchar terminator = 0;

                // Read the sequence until we hit a terminator
                while (buf_idx < sizeof(buffer) - 1) {
                    gint ch = input_read_char_with_timeout(handler, 50);
                    if (ch != 0) {
                        if (handler->csi_pending) {
                            input_reply_reset(handler);
                            if (ch != '?' && !g_ascii_isdigit(ch) && ch != ';' && ch != '<' &&
                                strchr("ABCDHF", ch) == NULL) {
                                handler->pending_byte = (guchar)ch;
                                handler->has_pending_byte = TRUE;
                                goto finish_event;
                            }
                        }
                        if (next == '[' && buf_idx == 0 && ch == '?') {
                            handler->csi_discarding = TRUE;
                            input_reply_start(handler);
                            if (!input_discard_control_string(handler)) {
                                goto finish_event;
                            }
                            input_reply_reset(handler);
                            goto finish_event;
                        }
                        buffer[buf_idx++] = (gchar)ch;
                        // Stop reading if we hit a terminator (letter, ~, M, m)
                        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '~' || ch == 'M' || ch == 'm') {
                            terminator = ch;
                            break;
                        }
                    } else {
                        if (next == '[' && buf_idx == 0 && !handler->csi_pending) {
                            handler->csi_pending = TRUE;
                            input_reply_start(handler);
                        }
                        break; // No more data available
                    }
                }

                // Parse mouse events first (terminator M or m)
                if (terminator == 'M' || terminator == 'm') {
                    // Mouse event: \033[<button>;<x>;<y>M or \033[<button>;<x>;<y>m (SGR)
                    // Or older format: \033[M... (but we look for terminator M/m so likely SGR or URXVT)
                    
                    gchar *params[3] = {0};
                    gint param_count = 0;
                    gchar *token = strtok(buffer, ";");

                    while (token && param_count < 3) {
                        params[param_count++] = token;
                        token = strtok(NULL, ";");
                    }

                    if (param_count >= 3) {
                        gchar *btn_str = params[0];
                        if (btn_str[0] != '<') {
                            event->type = INPUT_KEY_PRESS;
                            event->key_code = KEY_UNKNOWN;
                            goto finish_event;
                        }
                        btn_str++;
                        if (params[2]) {
                            gsize y_len = strlen(params[2]);
                            if (y_len > 0 && (params[2][y_len - 1] == 'M' || params[2][y_len - 1] == 'm')) {
                                params[2][y_len - 1] = '\0';
                            }
                        }
                        
                        gint button = 0;
                        gint x = 0;
                        gint y = 0;
                        if (!input_parse_sgr_int(btn_str, 0, INPUT_SGR_MOUSE_BUTTON_MAX, &button) ||
                            !input_parse_sgr_int(params[1], 1, G_MAXINT, &x) ||
                            !input_parse_sgr_int(params[2], 1, G_MAXINT, &y)) {
                            event->type = INPUT_KEY_PRESS;
                            event->key_code = KEY_UNKNOWN;
                            goto finish_event;
                        }

                        event->mouse_button = (MouseButton)button;
                        event->mouse_x = x;
                        event->mouse_y = y;

                        if (button >= 64) {
                            MouseButton scroll_button = (button & 1) ? MOUSE_SCROLL_DOWN : MOUSE_SCROLL_UP;
                            event->mouse_button = scroll_button;
                            // Scroll event
                            // Only handle Press ('M'), ignore Release ('m') for scroll
                            if (terminator == 'M') {
                                gint64 now_us = g_get_monotonic_time();
                                gint64 diff_ms = (now_us - handler->last_scroll_time_us) / 1000;

                                // Debounce: many terminals emit multiple scroll events per wheel notch.
                                // Filter very fast duplicates (especially for preview page scrolling).
                                const glong debounce_ms = 200;
                                gboolean is_fast_duplicate = (diff_ms >= 0 && diff_ms < debounce_ms &&
                                                             handler->last_scroll_button == scroll_button);
                                if (!is_fast_duplicate) {
                                    event->type = INPUT_MOUSE_SCROLL;
                                    handler->last_scroll_time_us = now_us;
                                    handler->last_scroll_button = scroll_button;
                                    handler->last_scroll_x = x;
                                    handler->last_scroll_y = y;
                                } else {
                                    // Treat as ignored/release to avoid double processing
                                    event->type = INPUT_MOUSE_RELEASE;
                                }
                            } else {
                                event->type = INPUT_MOUSE_RELEASE;
                            }
                        } else if (terminator == 'M') {
                            // Press event
                            event->type = INPUT_MOUSE_PRESS;
                            
                            // Check for double click
                            gint64 now_us = g_get_monotonic_time();
                            
                            if (input_mouse_click_is_double(handler->last_click_time_us,
                                                            now_us,
                                                            handler->last_click_button,
                                                            (MouseButton)button,
                                                            handler->last_click_x,
                                                            handler->last_click_y,
                                                            x,
                                                            y)) {
                                
                                event->type = INPUT_MOUSE_DOUBLE_CLICK;
                                // Reset last click to avoid triple->double
                                handler->last_click_time_us = 0;
                            } else {
                                // Update last click
                                handler->last_click_time_us = now_us;
                                handler->last_click_x = x;
                                handler->last_click_y = y;
                                handler->last_click_button = (MouseButton)button;
                            }
                        } else {
                            // Release event
                            event->type = INPUT_MOUSE_RELEASE;
                        }
                    } else {
                        event->type = INPUT_KEY_PRESS;
                        event->key_code = KEY_UNKNOWN;
                    }
                } else {
                    // Handle other ANSI sequences
                    // Parse the buffer as before
                    gint seq[3] = {0};
                    gint i = 0;
                    for (gsize j = 0; j < buf_idx && i < 3; j++) {
                        if (buffer[j] != ';') {
                            seq[i++] = buffer[j];
                        }
                    }

                    // Parse specific sequences
                    if (i == 1) {
                        switch (seq[0]) {
                            case 'A': event->key_code = KEY_UP; break;
                            case 'B': event->key_code = KEY_DOWN; break;
                            case 'C': event->key_code = KEY_RIGHT; break;
                            case 'D': event->key_code = KEY_LEFT; break;
                            case 'H': event->key_code = KEY_HOME; break;
                            case 'F': event->key_code = KEY_END; break;
                            default: event->key_code = KEY_UNKNOWN; break;
                        }
                    } else if (i == 2 && seq[0] == '5' && seq[1] == '~') {
                        event->key_code = KEY_PAGE_UP;
                    } else if (i == 2 && seq[0] == '6' && seq[1] == '~') {
                        event->key_code = KEY_PAGE_DOWN;
                    } else if (i == 3 && seq[0] == '1' && seq[1] == '5' && seq[2] == '~') {
                        event->key_code = KEY_F5;
                    } else if (i == 3 && seq[2] >= 'A' && seq[2] <= 'D') {
                        // Arrow keys with modifiers
                        switch (seq[2]) {
                            case 'A': event->key_code = KEY_UP; break;
                            case 'B': event->key_code = KEY_DOWN; break;
                            case 'C': event->key_code = KEY_RIGHT; break;
                            case 'D': event->key_code = KEY_LEFT; break;
                            default: event->key_code = KEY_UNKNOWN; break;
                        }
                        // Parse modifiers from seq[1]
                        if (seq[1] >= '2' && seq[1] <= '8') {
                            event->modifiers = seq[1] - '1';
                        }
                    }
                }
            } else {
                // Other escape sequence (ESC + something else)
                event->key_code = KEY_UNKNOWN;
            }
        } else {
            // Just ESC key (timeout reached without new data)
            event->key_code = KEY_ESCAPE;
        }
    } else {
        // Regular character (including basic UTF-8 punctuation we care about)
        // Some IMEs/terminals send fullwidth punctuation while the app expects ASCII shortcuts.
        if (c == 0xEF) {
            gint b2 = input_read_char_with_timeout(handler, 5);
            if (b2 < 0) b2 = (unsigned char)b2;
            gint b3 = input_read_char_with_timeout(handler, 5);
            if (b3 < 0) b3 = (unsigned char)b3;
            if (b2 == 0xBD && b3 == 0x9E) {
                event->key_code = (KeyCode)'~';
            } else if (b2 == 0xBC && b3 == 0x9F) {
                event->key_code = (KeyCode)'?';
            } else {
                event->key_code = KEY_UNKNOWN;
            }
        } else {
            event->key_code = (KeyCode)c;
        }
    }

    if (event->type == INPUT_MOUSE_SCROLL && !g_scroll_coalesce_active) {
        g_scroll_coalesce_active = TRUE;
        InputEvent extra = {0};
        for (gint i = 0; i < 64; i++) {
            if (!input_has_pending_input(handler)) {
                break;
            }
            ErrorCode extra_err = input_get_event(handler, &extra);
            if (extra_err != ERROR_NONE) {
                break;
            }
            if (extra.type == INPUT_MOUSE_SCROLL) {
                continue;
            }
            input_unget_event(handler, &extra);
            break;
        }
        g_scroll_coalesce_active = FALSE;
    }

finish_event: {
    gint64 now_us = 0;
    gboolean check_ignore = (handler->ignore_input_until_us > 0 || event->type == INPUT_MOUSE_SCROLL);
    if (check_ignore) {
        now_us = g_get_monotonic_time();
    }
    if (handler->ignore_input_until_us > 0 && now_us > 0 &&
        now_us < handler->ignore_input_until_us) {
        event->type = INPUT_KEY_PRESS;
        event->key_code = KEY_UNKNOWN;
    } else if (event->type == INPUT_MOUSE_SCROLL && now_us > 0) {
        handler->ignore_input_until_us = now_us + 200000;
    }
    // Update terminal size in event
    event->terminal_width = handler->terminal_width;
    event->terminal_height = handler->terminal_height;

    return ERROR_NONE;
}
}

/* Only a partial DCS pipe prefix can produce input without another byte. */
gint64 input_replay_deadline_us(const InputHandler *handler) {
    if (handler->control_prefix_pending != INPUT_PREFIX_DCS_PIPE ||
        !handler->reply_idle_deadline_us)
        return G_MAXINT64;
    return MIN(handler->reply_idle_deadline_us, handler->reply_deadline_us);
}

// Check if there's pending input
gboolean input_has_pending_input(InputHandler *handler) {
    if (!handler) {
        return FALSE;
    }
    if (handler->has_pending_event) {
        return TRUE;
    }
    if (handler->has_pending_byte) {
        return TRUE;
    }
    if (terminal_probe_has_pending_input()) {
        return TRUE;
    }
    if (handler->control_prefix_pending == INPUT_PREFIX_DCS_PIPE && input_reply_expired(handler)) {
        return TRUE;
    }

    struct timeval tv = {0, 0};
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);

    int result = select(STDIN_FILENO + 1, &fds, NULL, NULL, &tv);
    int select_errno = result < 0 ? errno : 0;
    input_handle_select_result(handler, result, select_errno);
    if (result <= 0) {
        return FALSE;
    }

    unsigned char byte;
    ssize_t n = read(STDIN_FILENO, &byte, 1);
    if (n == 0) {
        input_handle_read_result(handler, n, 0);
        return FALSE;
    }
    if (n < 0) {
        int read_errno = errno;
        input_handle_read_result(handler, n, read_errno);
        return FALSE;
    }
    handler->pending_byte = byte;
    handler->has_pending_byte = TRUE;
    return TRUE;
}

// Flush input buffer
ErrorCode input_flush_buffer(InputHandler *handler) {
    if (!handler) {
        return ERROR_MEMORY_ALLOC;
    }

    handler->has_pending_event = FALSE;
    handler->has_pending_byte = FALSE;
    input_reply_reset(handler);
    while (terminal_probe_take_pending_byte() >= 0) {
    }
    tcflush(STDIN_FILENO, TCIFLUSH);
    return ERROR_NONE;
}

ErrorCode input_unget_event(InputHandler *handler, const InputEvent *event) {
    if (!handler || !event) {
        return ERROR_MEMORY_ALLOC;
    }
    if (handler->has_pending_event) {
        return ERROR_NONE;
    }

    handler->pending_event = *event;
    handler->has_pending_event = TRUE;
    return ERROR_NONE;
}

// Read a key (handles escape sequences)
gint input_read_key(InputHandler *handler) {
    if (!handler) {
        return -1;
    }

    return input_read_char(handler);
}



// Read a single character
gint input_read_char(InputHandler *handler) {
    if (!handler) {
        return 0;
    }

    if (handler->has_pending_byte) {
        handler->has_pending_byte = FALSE;
        return handler->pending_byte;
    }
    gint pending = terminal_probe_take_pending_byte();
    if (pending >= 0) {
        return pending;
    }

    unsigned char c;
    ssize_t n = read(STDIN_FILENO, &c, 1);
    if (n == 1) {
        return c;
    }
    int read_errno = n < 0 ? errno : 0;
    input_handle_read_result(handler, n, read_errno);
    return 0;
}

// Read a single character with timeout (in milliseconds)
gint input_read_char_with_timeout(InputHandler *handler, gint timeout_ms) {
    if (!handler) {
        return 0;
    }

    if (handler->has_pending_byte) {
        handler->has_pending_byte = FALSE;
        return handler->pending_byte;
    }
    gint pending = terminal_probe_take_pending_byte();
    if (pending >= 0) {
        return pending;
    }

    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);
    
    int result = select(STDIN_FILENO + 1, &fds, NULL, NULL, &tv);
    int select_errno = result < 0 ? errno : 0;
    input_handle_select_result(handler, result, select_errno);
    if (result <= 0) {
        return 0; // Timeout or error
    }
    
    if (FD_ISSET(STDIN_FILENO, &fds)) {
        unsigned char c;
        ssize_t n = read(STDIN_FILENO, &c, 1);
        if (n == 1) {
            return c;
        }
        int read_errno = n < 0 ? errno : 0;
        input_handle_read_result(handler, n, read_errno);
        return 0;
    }
    
    return 0;
}

static gboolean input_discard_control_string(InputHandler *handler) {
    if (!handler) {
        return TRUE;
    }

    const gint64 deadline = g_get_monotonic_time() + 100000;
    while (g_get_monotonic_time() < deadline) {
        if (input_reply_expired(handler)) {
            return TRUE;
        }
        gint ch = input_read_char_with_timeout(handler, 0);
        if (ch == 0) {
            return FALSE;
        }
        if (input_reply_expired(handler)) {
            handler->pending_byte = (guchar)ch;
            handler->has_pending_byte = TRUE;
            return TRUE;
        }
        handler->reply_idle_deadline_us = g_get_monotonic_time() + INPUT_REPLY_IDLE_TIMEOUT_US;
        if (handler->csi_discarding) {
            if (ch == 'c') {
                return TRUE;
            }
            if (!g_ascii_isdigit(ch) && ch != ';') {
                handler->pending_byte = (guchar)ch;
                handler->has_pending_byte = TRUE;
                return TRUE;
            }
            continue;
        }
        if (!handler->csi_discarding && handler->apc_saw_esc && ch == '\\') {
            handler->apc_saw_esc = FALSE;
            return TRUE;
        }
        handler->apc_saw_esc = (ch == '\033');
    }

    return FALSE;
}

static gboolean input_response_has_sixel(const char *buffer) {
    if (!buffer) {
        return FALSE;
    }

    const char *reply = buffer;
    while ((reply = strstr(reply, "\033[?")) != NULL) {
        const char *cursor = reply + 3;
        gboolean first = TRUE;
        gboolean has_sixel = FALSE;
        for (;;) {
            const char *number = cursor;
            while (g_ascii_isdigit(*cursor)) {
                cursor++;
            }
            if (cursor == number) {
                break;
            }
            /* DA1's first number is a device class, not a capability. */
            if (!first && cursor - number == 1 && *number == '4') {
                has_sixel = TRUE;
            }
            if (*cursor == 'c') {
                if (has_sixel) {
                    return TRUE;
                }
                break;
            }
            if (*cursor != ';') {
                break;
            }
            cursor++;
            first = FALSE;
        }
        reply += 3;
    }

    return FALSE;
}

static gboolean input_response_has_xtversion(const char *buffer, const char *terminal_name) {
    if (!buffer) {
        return FALSE;
    }

    gsize name_length = strlen(terminal_name);
    const char *reply = buffer;
    while ((reply = strstr(reply, "\033P>|")) != NULL) {
        reply += 4;
        const char *end = strstr(reply, "\033\\");
        if (end && (gsize)(end - reply) >= name_length &&
            g_ascii_strncasecmp(reply, terminal_name, name_length) == 0 &&
            (reply + name_length == end || reply[name_length] == ' ' ||
             reply[name_length] == '(')) {
            return TRUE;
        }
    }

    return FALSE;
}

static gboolean input_response_has_kitty(const char *buffer) {
    if (!buffer) {
        return FALSE;
    }
    /* The query action neither stores nor displays the one-pixel image. */
    const char *reply = strstr(buffer, "\033_Gi=31;");
    if (reply) {
        return g_str_has_prefix(reply, "\033_Gi=31;OK\033\\");
    }
    return input_response_has_xtversion(buffer, "kitty") ||
           input_response_has_xtversion(buffer, "ghostty") ||
           input_response_has_xtversion(buffer, "libghostty");
}

static gboolean input_response_has_iterm2(const char *buffer) {
    return input_response_has_xtversion(buffer, "iTerm2");
}

static gboolean input_probe_collect_response(InputHandler *handler,
                                             const char *query,
                                             gint timeout_ms,
                                             gchar terminator,
                                             char *buffer,
                                             gsize buffer_size) {
    if (!handler || timeout_ms <= 0) {
        return FALSE;
    }

    gssize length = terminal_probe_query_response(query,
                                                  timeout_ms,
                                                  TERMINAL_PROBE_POLL_TIMEOUT_MS,
                                                  terminator,
                                                  buffer,
                                                  buffer_size);
    return length > 0;
}

gboolean input_probe_sixel_support(InputHandler *handler, gint timeout_ms) {
    char buffer[128];

    if (!input_probe_collect_response(handler,
                                      "\033[c",
                                      timeout_ms,
                                      'c',
                                      buffer,
                                      sizeof(buffer))) {
        return FALSE;
    }

    return input_response_has_sixel(buffer);
}

gboolean input_probe_kitty_support(InputHandler *handler, gint timeout_ms) {
    char buffer[256];

    if (!input_probe_collect_response(handler,
                                      "\033_Gi=31,s=1,v=1,a=q,t=d,f=24;AAAA\033\\\033[>q\033[5n",
                                      timeout_ms,
                                      '\0',
                                      buffer,
                                      sizeof(buffer))) {
        return FALSE;
    }

    return input_response_has_kitty(buffer);
}

gboolean input_probe_iterm2_support(InputHandler *handler, gint timeout_ms) {
    char buffer[256];

    if (!input_probe_collect_response(handler,
                                      "\033[>q\033[5n",
                                      timeout_ms,
                                      '\0',
                                      buffer,
                                      sizeof(buffer))) {
        return FALSE;
    }

    return input_response_has_iterm2(buffer);
}

// Update terminal size
ErrorCode input_update_terminal_size(InputHandler *handler) {
    if (!handler) {
        return ERROR_MEMORY_ALLOC;
    }

    // Check if stdout is a terminal
    if (!isatty(STDOUT_FILENO)) {
        handler->terminal_width = 80;
        handler->terminal_height = 24;
        return ERROR_NONE;
    }

    get_terminal_size(&handler->terminal_width, &handler->terminal_height);
    return ERROR_NONE;
}
