#include <glib.h>
#include <glib/gstdio.h>

#include "app_cli.h"
#include "app_config_runtime.h"
#include "input.h"
#include "process_env.h"
#include "terminal_probe.h"

#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define AUTO_PROBE_QUERY "\033[c\033_Gi=31,s=1,v=1,a=q,t=d,f=24;AAAA\033\\\033[>q\033[5n"

static const gchar * const k_app_cli_env_keys[] = {
    "TERM_PROGRAM",
    "LC_TERMINAL",
    "TERMINAL_NAME",
    "TERM",
    "SSH_CONNECTION",
    "SSH_CLIENT",
    "SSH_TTY",
    "TMUX",
    "STY",
    "XDG_CONFIG_HOME",
    NULL,
};

typedef struct {
    gint unused;
} AppCliFixture;

typedef struct {
    const gchar *value;
    RenderProtocol expected_mode;
} ProtocolCase;

typedef struct {
    const gchar *value;
    TextSymbolMode expected_mode;
} TextSymbolCase;

typedef struct {
    const gchar *value;
    ColorEnhanceMode expected_mode;
} ColorEnhanceCase;

typedef struct {
    const gchar *value;
    KittyTransferMode expected_mode;
} KittyTransferCase;

typedef struct {
    char **argv;
    gchar **path_out;
    AppConfig *config;
    ErrorCode error;
} AppCliParseInvocation;

typedef struct {
    const gchar *option;
    const gchar *value;
    gboolean expected_value;
} BooleanAliasCase;

typedef struct {
    const gchar *response;
    gboolean query_aware;
    gchar combined_response[512];
    gboolean query_written;
    const gchar *sixel_response;
    const gchar *version_response;
    const gchar *kitty_response;
    gsize response_length;
    gsize response_offset;
    gint64 now_us;
    gint response_delay_ms;
    gint64 response_ready_us;
    GString *writes;
    gint enable_raw_mode_calls;
    gint disable_raw_mode_calls;
} AppCliProbeFixture;

static gchar *g_app_cli_shared_config_root = NULL;

static void remove_path(gpointer data) {
    if (!data) {
        return;
    }

    g_remove((const gchar *)data);
    g_free(data);
}

static void remove_empty_dir(gpointer data) {
    if (!data) {
        return;
    }

    g_rmdir((const gchar *)data);
    g_free(data);
}

static gboolean remove_tree_recursive(const gchar *path) {
    GError *error = NULL;
    GDir *dir = g_dir_open(path, 0, &error);
    if (!dir) {
        if (error) {
            g_error_free(error);
        }
        return g_remove(path) == 0;
    }

    const gchar *name = NULL;
    while ((name = g_dir_read_name(dir)) != NULL) {
        gchar *child = g_build_filename(path, name, NULL);
        remove_tree_recursive(child);
        g_free(child);
    }

    g_dir_close(dir);
    return g_rmdir(path) == 0;
}

static void remove_tree(gpointer data) {
    if (!data) {
        return;
    }

    remove_tree_recursive((const gchar *)data);
    g_free(data);
}

static void app_cli_cleanup_shared_config_root(void) {
    if (!g_app_cli_shared_config_root) {
        return;
    }

    gchar *root = g_steal_pointer(&g_app_cli_shared_config_root);
    remove_tree(root);
}

static gboolean app_cli_probe_fixture_stdin_is_tty(gpointer user_data) {
    (void)user_data;
    return TRUE;
}

static gboolean app_cli_probe_fixture_stdout_is_tty(gpointer user_data) {
    (void)user_data;
    return TRUE;
}

static int app_cli_probe_fixture_tcgetattr(struct termios *termios_state, gpointer user_data) {
    (void)user_data;

    memset(termios_state, 0, sizeof(*termios_state));
    termios_state->c_lflag = ICANON | ECHO | IEXTEN;
    termios_state->c_iflag = BRKINT | ICRNL | INPCK | ISTRIP | IXON;
    termios_state->c_cc[VMIN] = 1;
    termios_state->c_cc[VTIME] = 0;
    return 0;
}

static int app_cli_probe_fixture_tcsetattr(gint optional_actions,
                                           const struct termios *termios_state,
                                           gpointer user_data) {
    (void)optional_actions;
    (void)termios_state;
    (void)user_data;
    return 0;
}

static int app_cli_probe_fixture_tcflush(gint queue_selector, gpointer user_data) {
    (void)queue_selector;
    (void)user_data;
    return 0;
}

static ssize_t app_cli_probe_fixture_write(const char *buf, size_t len, gpointer user_data) {
    AppCliProbeFixture *fixture = user_data;

    g_assert_nonnull(buf);
    g_string_append_len(fixture->writes, buf, len);
    fixture->query_written = TRUE;
    fixture->response_ready_us = fixture->now_us + (gint64)fixture->response_delay_ms * 1000;
    if (fixture->query_aware) {
        gchar *query = g_strndup(buf, len);
        fixture->response = NULL;
        if (strcmp(query, AUTO_PROBE_QUERY) == 0) {
            // Return the lowest-priority reply first to exercise out-of-order delivery.
            g_snprintf(fixture->combined_response, sizeof(fixture->combined_response), "%s%s%s",
                       fixture->sixel_response ? fixture->sixel_response : "",
                       fixture->version_response ? fixture->version_response : "",
                       fixture->kitty_response ? fixture->kitty_response : "");
            fixture->response = fixture->combined_response;
        }
        fixture->response_length = fixture->response ? strlen(fixture->response) : 0;
        fixture->response_offset = 0;
        g_free(query);
    }
    return (ssize_t)len;
}

static gint app_cli_probe_fixture_read_char_with_timeout(gint timeout_ms, gpointer user_data) {
    AppCliProbeFixture *fixture = user_data;

    if (!fixture->query_written) {
        return TERMINAL_PROBE_READ_TIMEOUT;
    }
    if (fixture->now_us < fixture->response_ready_us) {
        gint64 wait_us = MIN((gint64)timeout_ms * 1000,
                             fixture->response_ready_us - fixture->now_us);
        fixture->now_us += wait_us;
        if (fixture->now_us < fixture->response_ready_us || timeout_ms == 0) {
            return TERMINAL_PROBE_READ_TIMEOUT;
        }
    }
    if (!fixture->response || fixture->response_offset >= fixture->response_length) {
        fixture->now_us += (gint64)timeout_ms * 1000;
        return TERMINAL_PROBE_READ_TIMEOUT;
    }

    fixture->now_us += 1000;
    return (guchar)fixture->response[fixture->response_offset++];
}

static gint64 app_cli_probe_fixture_monotonic_time_us(gpointer user_data) {
    AppCliProbeFixture *fixture = user_data;
    return fixture->now_us;
}

static void reset_app_cli_probe_hooks(gpointer user_data) {
    (void)user_data;
    terminal_probe_reset_transport_hooks_for_test();
    input_reset_raw_mode_observers_for_test();
}

static void queue_terminal_protocol_env_restore_and_clear(void) {
    static const gchar * const keys[] = {
        "TERM",
        "TERM_PROGRAM",
        "SSH_CONNECTION",
        "SSH_CLIENT",
        "SSH_TTY",
        "TMUX",
        "STY",
        "WEZTERM_EXECUTABLE",
        "WEZTERM_EXECUTABLE_DIR",
        "WEZTERM_PANE",
        "WEZTERM_UNIX_SOCKET",
        "KITTY_WINDOW_ID",
        "KITTY_PID",
        "KITTY_INSTALLATION_DIR",
        "ITERM_SESSION_ID",
        "LC_TERMINAL",
        "GHOSTTY_RESOURCES_DIR",
        "GHOSTTY_BIN_DIR",
        "TERMINAL_NAME",
        "EAT_SHELL_INTEGRATION_DIR",
        "MLTERM",
        "KONSOLE_VERSION",
        "CTX_BACKEND",
        "VTE_VERSION",
        "ComSpec",
        "COMSPEC",
        "XTERM_VERSION",
        NULL,
    };

    for (gsize i = 0; keys[i] != NULL; i++) {
        pixelterm_env_unset_for_test(keys[i]);
    }

    pixelterm_env_set_for_test("TERM", "pixelterm-test-unknown");
}

static void app_cli_probe_fixture_enable_raw_mode(InputHandler *handler, gpointer user_data) {
    (void)handler;
    AppCliProbeFixture *fixture = user_data;
    fixture->enable_raw_mode_calls++;
}

static void app_cli_probe_fixture_disable_raw_mode(InputHandler *handler, gpointer user_data) {
    (void)handler;
    AppCliProbeFixture *fixture = user_data;
    fixture->disable_raw_mode_calls++;
}

static void assert_app_cli_probe_resolves_to_kitty(const gchar *response,
                                                   const gchar *env_key,
                                                   const gchar *env_value) {
    static const TerminalProbeTransportHooks hooks = {
        .stdin_is_tty = app_cli_probe_fixture_stdin_is_tty,
        .stdout_is_tty = app_cli_probe_fixture_stdout_is_tty,
        .tcgetattr_fn = app_cli_probe_fixture_tcgetattr,
        .tcsetattr_fn = app_cli_probe_fixture_tcsetattr,
        .tcflush_fn = app_cli_probe_fixture_tcflush,
        .write_fn = app_cli_probe_fixture_write,
        .read_char_with_timeout_fn = app_cli_probe_fixture_read_char_with_timeout,
        .monotonic_time_us_fn = app_cli_probe_fixture_monotonic_time_us,
    };
    AppCliProbeFixture probe_fixture = {
        .response = response,
        .response_length = strlen(response),
        .writes = g_string_new(NULL),
    };
    AppConfig config;

    queue_terminal_protocol_env_restore_and_clear();
    if (env_key && env_value) {
        pixelterm_env_set_for_test(env_key, env_value);
    }

    terminal_probe_set_transport_hooks_for_test(&hooks, &probe_fixture);
    g_test_queue_destroy(reset_app_cli_probe_hooks, NULL);
    input_set_enable_raw_mode_observer_for_test(app_cli_probe_fixture_enable_raw_mode,
                                                &probe_fixture);
    input_set_disable_raw_mode_observer_for_test(app_cli_probe_fixture_disable_raw_mode,
                                                 &probe_fixture);

    app_config_init(&config);
    app_config_resolve_protocol(&config);

    g_assert_cmpint(config.render_profile.protocol, ==, RENDER_PROTOCOL_KITTY);
    g_assert_cmpstr(probe_fixture.writes->str, ==, AUTO_PROBE_QUERY);
    g_assert_cmpint(probe_fixture.enable_raw_mode_calls, ==, 0);
    g_assert_cmpint(probe_fixture.disable_raw_mode_calls, ==, 0);

    g_string_free(probe_fixture.writes, TRUE);
}

static const gchar *app_cli_shared_config_root(void) {
    if (g_app_cli_shared_config_root) {
        return g_app_cli_shared_config_root;
    }

    GError *error = NULL;
    g_app_cli_shared_config_root = g_dir_make_tmp("pixelterm-app-cli-XXXXXX", &error);
    if (!g_app_cli_shared_config_root) {
        g_error("Failed to create shared app_cli config root: %s",
                error ? error->message : "unknown error");
    }

    if (error) {
        g_error_free(error);
    }

    atexit(app_cli_cleanup_shared_config_root);
    return g_app_cli_shared_config_root;
}

static void clear_app_cli_env(void) {
    for (gsize i = 0; k_app_cli_env_keys[i]; i++) {
        pixelterm_env_unset_for_test(k_app_cli_env_keys[i]);
    }
}

static void app_cli_fixture_set_up(AppCliFixture *fixture, gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    pixelterm_env_reset_for_test();
    clear_app_cli_env();
    pixelterm_env_set_for_test("XDG_CONFIG_HOME", app_cli_shared_config_root());
}

static void app_cli_fixture_tear_down(AppCliFixture *fixture, gconstpointer user_data) {
    (void)fixture;
    (void)user_data;
    pixelterm_env_reset_for_test();
}

static void add_app_cli_test(const gchar *path,
                             void (*test_func)(AppCliFixture *fixture, gconstpointer user_data)) {
    g_test_add(path, AppCliFixture, NULL,
               app_cli_fixture_set_up,
               test_func,
               app_cli_fixture_tear_down);
}

static ErrorCode parse_cli_args(char *argv[], gchar **path_out, AppConfig *config) {
    gint argc = 0;
    while (argv[argc] != NULL) {
        argc++;
    }

    *path_out = NULL;
    return app_parse_arguments(argc, argv, path_out, config);
}

static void invoke_parse_cli_args(gpointer data) {
    AppCliParseInvocation *invocation = data;

    invocation->error = parse_cli_args(invocation->argv,
                                       invocation->path_out,
                                       invocation->config);
}

static gchar *capture_stderr(void (*func)(gpointer), gpointer data) {
    GError *error = NULL;
    gchar *capture_path = NULL;
    gint capture_fd = g_file_open_tmp("pixelterm-app-cli-stderr-XXXXXX", &capture_path, &error);
    if (capture_fd < 0) {
        g_error("Failed to create stderr capture file: %s",
                error ? error->message : "unknown error");
    }
    if (error) {
        g_error_free(error);
        error = NULL;
    }

    fflush(stderr);
    gint saved_fd = dup(STDERR_FILENO);
    if (saved_fd < 0) {
        close(capture_fd);
        g_error("Failed to duplicate stderr");
    }
    if (dup2(capture_fd, STDERR_FILENO) < 0) {
        close(saved_fd);
        close(capture_fd);
        g_error("Failed to redirect stderr");
    }
    close(capture_fd);

    func(data);

    fflush(stderr);
    if (dup2(saved_fd, STDERR_FILENO) < 0) {
        close(saved_fd);
        g_error("Failed to restore stderr");
    }
    close(saved_fd);

    gchar *captured = NULL;
    if (!g_file_get_contents(capture_path, &captured, NULL, &error)) {
        g_error("Failed to read stderr capture: %s",
                error ? error->message : "unknown error");
    }
    if (error) {
        g_error_free(error);
    }

    g_remove(capture_path);
    g_free(capture_path);
    return captured;
}

static gchar *capture_stdout(void (*func)(gpointer), gpointer data) {
    GError *error = NULL;
    gchar *capture_path = NULL;
    gint capture_fd = g_file_open_tmp("pixelterm-app-cli-stdout-XXXXXX", &capture_path, &error);
    if (capture_fd < 0) {
        g_error("Failed to create stdout capture file: %s",
                error ? error->message : "unknown error");
    }
    if (error) {
        g_error_free(error);
        error = NULL;
    }

    fflush(stdout);
    gint saved_fd = dup(STDOUT_FILENO);
    if (saved_fd < 0) {
        close(capture_fd);
        g_error("Failed to duplicate stdout");
    }
    if (dup2(capture_fd, STDOUT_FILENO) < 0) {
        close(saved_fd);
        close(capture_fd);
        g_error("Failed to redirect stdout");
    }
    close(capture_fd);

    func(data);

    fflush(stdout);
    if (dup2(saved_fd, STDOUT_FILENO) < 0) {
        close(saved_fd);
        g_error("Failed to restore stdout");
    }
    close(saved_fd);

    gchar *captured = NULL;
    if (!g_file_get_contents(capture_path, &captured, NULL, &error)) {
        g_error("Failed to read stdout capture: %s",
                error ? error->message : "unknown error");
    }
    if (error) {
        g_error_free(error);
    }

    g_remove(capture_path);
    g_free(capture_path);
    return captured;
}

static gchar *write_temp_config_file(const gchar *contents) {
    GError *error = NULL;
    gchar *path = NULL;
    gint fd = g_file_open_tmp("pixelterm-app-cli-config-XXXXXX.ini", &path, &error);
    if (fd < 0 || !path) {
        g_error("Failed to create temp config file: %s", error ? error->message : "unknown error");
    }

    if (error) {
        g_error_free(error);
        error = NULL;
    }

    g_close(fd, &error);
    if (error) {
        g_error("Failed to close temp config file: %s", error->message);
    }

    if (error) {
        g_error_free(error);
        error = NULL;
    }

    if (!g_file_set_contents(path, contents, -1, &error)) {
        g_error("Failed to write temp config file: %s", error ? error->message : "unknown error");
    }

    if (error) {
        g_error_free(error);
    }

    g_test_queue_destroy(remove_path, g_strdup(path));
    return path;
}

static gchar *make_temp_config_root(void) {
    GError *error = NULL;
    gchar *path = g_dir_make_tmp("pixelterm-app-cli-root-XXXXXX", &error);
    if (!path) {
        g_error("Failed to create temp config root: %s", error ? error->message : "unknown error");
    }

    if (error) {
        g_error_free(error);
    }

    g_test_queue_destroy(remove_tree, g_strdup(path));
    return path;
}

static gchar *write_default_config_file_at_root(const gchar *config_root, const gchar *contents) {
    gchar *config_dir = g_build_filename(config_root, "pixelterm", NULL);
    if (g_mkdir_with_parents(config_dir, 0700) != 0) {
        g_error("Failed to create default config directory: %s", config_dir);
    }

    gchar *path = g_build_filename(config_dir, "config.ini", NULL);
    GError *error = NULL;
    if (!g_file_set_contents(path, contents, -1, &error)) {
        g_error("Failed to write default config file: %s", error ? error->message : "unknown error");
    }

    if (error) {
        g_error_free(error);
    }

    g_test_queue_destroy(remove_path, g_strdup(path));
    g_test_queue_destroy(remove_empty_dir, g_strdup(config_dir));
    g_free(config_dir);
    return path;
}

static gchar *write_default_config_file(const gchar *contents) {
    return write_default_config_file_at_root(app_cli_shared_config_root(), contents);
}

static void test_cli_boolean_aliases_parse_for_preload_and_alt_screen(AppCliFixture *fixture,
                                                                      gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    static const BooleanAliasCase cases[] = {
        {"--preload", "on", TRUE},
        {"--preload", "off", FALSE},
        {"--preload", "1", TRUE},
        {"--preload", "0", FALSE},
        {"--alt-screen", "yes", TRUE},
        {"--alt-screen", "no", FALSE},
    };

    for (gsize i = 0; i < G_N_ELEMENTS(cases); i++) {
        AppConfig config;
        gchar *path = NULL;
        app_config_init(&config);

        char *argv[] = {
            "pixelterm",
            (char *)cases[i].option,
            (char *)cases[i].value,
            NULL,
        };

        g_assert_cmpint(parse_cli_args(argv, &path, &config), ==, ERROR_NONE);
        g_assert_null(path);

        if (strcmp(cases[i].option, "--preload") == 0) {
            g_assert_cmpint(config.preload_enabled, ==, cases[i].expected_value);
        } else {
            g_assert_cmpint(config.alt_screen_enabled, ==, cases[i].expected_value);
        }

        g_free(path);
    }
}

static void test_cli_invalid_boolean_values_return_error(AppCliFixture *fixture,
                                                         gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    static const BooleanAliasCase cases[] = {
        {"--preload", "maybe", FALSE},
        {"--alt-screen", "2", FALSE},
    };

    for (gsize i = 0; i < G_N_ELEMENTS(cases); i++) {
        AppConfig config;
        gchar *path = NULL;
        AppCliParseInvocation invocation = {0};
        app_config_init(&config);

        char *argv[] = {
            "pixelterm",
            (char *)cases[i].option,
            (char *)cases[i].value,
            NULL,
        };

        invocation.argv = argv;
        invocation.path_out = &path;
        invocation.config = &config;

        gchar *stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);

        g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
        g_assert_null(path);
        g_assert_nonnull(stderr_output);
        if (strcmp(cases[i].option, "--preload") == 0) {
            g_assert_cmpstr(stderr_output,
                            ==,
                            "Invalid --preload value: maybe (expected true/false, yes/no, on/off, or 1/0)\n");
        } else {
            g_assert_cmpstr(stderr_output,
                            ==,
                            "Invalid --alt-screen value: 2 (expected true/false, yes/no, on/off, or 1/0)\n");
        }
        g_free(stderr_output);
        g_free(path);
    }
}

static void test_cli_protocol_argument_parses_supported_modes(AppCliFixture *fixture,
                                                              gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    static const ProtocolCase cases[] = {
        {"auto", RENDER_PROTOCOL_AUTO},     {"TEXT", RENDER_PROTOCOL_TEXT},
        {"Sixel", RENDER_PROTOCOL_SIXEL},   {"kitty", RENDER_PROTOCOL_KITTY},
        {"iTerm2", RENDER_PROTOCOL_ITERM2},
    };

    for (gsize i = 0; i < G_N_ELEMENTS(cases); i++) {
        AppConfig config;
        gchar *path = NULL;
        app_config_init(&config);

        char *argv[] = {
            "pixelterm",
            "--protocol",
            (char *)cases[i].value,
            NULL,
        };

        g_assert_cmpint(parse_cli_args(argv, &path, &config), ==, ERROR_NONE);
        g_assert_null(path);
        g_assert_cmpint(config.render_profile.protocol, ==, cases[i].expected_mode);
        g_free(path);
    }
}

static void test_cli_text_symbols_argument_parses_supported_modes(AppCliFixture *fixture,
                                                                  gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    static const TextSymbolCase cases[] = {
        {"auto", TEXT_SYMBOL_MODE_AUTO},
        {"HALF", TEXT_SYMBOL_MODE_HALF},
        {"quarter", TEXT_SYMBOL_MODE_QUARTER},
    };

    for (gsize i = 0; i < G_N_ELEMENTS(cases); i++) {
        AppConfig config;
        gchar *path = NULL;
        app_config_init(&config);

        char *argv[] = {
            "pixelterm",
            "--text-symbols",
            (char *)cases[i].value,
            NULL,
        };

        g_assert_cmpint(parse_cli_args(argv, &path, &config), ==, ERROR_NONE);
        g_assert_null(path);
        g_assert_cmpint(config.render_profile.text_symbol_mode, ==, cases[i].expected_mode);
        g_free(path);
    }
}

static void test_cli_protocol_argument_rejects_unknown_mode(AppCliFixture *fixture,
                                                            gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    AppConfig config;
    gchar *path = NULL;
    AppCliParseInvocation invocation = {0};
    app_config_init(&config);

    char *argv[] = {"pixelterm", "--protocol", "foo", NULL};

    invocation.argv = argv;
    invocation.path_out = &path;
    invocation.config = &config;

    gchar *stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);

    g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
    g_assert_null(path);
    g_assert_cmpstr(stderr_output,
                    ==,
                    "Invalid --protocol value: foo (expected auto, text, sixel, kitty, or iterm2)\n");

    g_free(stderr_output);
    g_free(path);
}

static void test_cli_text_symbols_argument_rejects_unknown_mode(AppCliFixture *fixture,
                                                                gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    AppConfig config;
    gchar *path = NULL;
    AppCliParseInvocation invocation = {0};
    app_config_init(&config);

    char *argv[] = {"pixelterm", "--text-symbols", "ascii", NULL};

    invocation.argv = argv;
    invocation.path_out = &path;
    invocation.config = &config;

    gchar *stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);

    g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
    g_assert_null(path);
    g_assert_cmpstr(stderr_output,
                    ==,
                    "Invalid --text-symbols value: ascii (expected auto, half, or quarter)\n");

    g_free(stderr_output);
    g_free(path);
}

static void test_cli_help_mentions_xdg_and_home_config_defaults(AppCliFixture *fixture,
                                                                gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    AppConfig config;
    gchar *path = NULL;
    AppCliParseInvocation invocation = {0};
    app_config_init(&config);

    char *argv[] = {
        "pixelterm",
        "--help",
        NULL,
    };

    invocation.argv = argv;
    invocation.path_out = &path;
    invocation.config = &config;

    gchar *stdout_output = capture_stdout(invoke_parse_cli_args, &invocation);

    g_assert_cmpint(invocation.error, ==, ERROR_HELP_EXIT);
    g_assert_null(path);
    g_assert_nonnull(stdout_output);
    g_assert_nonnull(g_strstr_len(stdout_output,
                                  -1,
                                  "$XDG_CONFIG_HOME/pixelterm/config.ini, fallback: $HOME/.config/pixelterm/config.ini"));

    g_free(stdout_output);
    g_free(path);
}

static void test_cli_apply_runtime_copies_app_owned_config_fields(AppCliFixture *fixture,
                                                                  gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    AppConfig config;
    PixelTermApp app = {0};

    app_config_init(&config);
    config.preload_enabled = FALSE;
    config.render_profile.dither_enabled = TRUE;
    config.clear_workaround_enabled = TRUE;
    config.render_profile.work_factor = 4;
    config.render_profile.gamma = 1.75;
    config.render_profile.gamma_set = TRUE;
    config.render_profile.color_enhance = COLOR_ENHANCE_VIVID;
    config.render_profile.kitty_transfer = KITTY_TRANSFER_SHM;
    config.render_profile.protocol = RENDER_PROTOCOL_KITTY;
    config.render_profile.text_symbol_mode = TEXT_SYMBOL_MODE_QUARTER;

    app.running = TRUE;
    app.video_scale = 2.0;

    app_config_apply_runtime(&app, &config);

    g_assert_false(app.preload_enabled);
    g_assert_true(app.render_profile.dither_enabled);
    g_assert_true(app.clear_workaround_enabled);
    g_assert_cmpint(app.render_profile.work_factor, ==, 4);
    g_assert_cmpfloat_with_epsilon(app.render_profile.gamma, 1.75, 0.0001);
    g_assert_true(app.render_profile.gamma_set);
    g_assert_cmpint(app.render_profile.color_enhance, ==, COLOR_ENHANCE_VIVID);
    g_assert_cmpint(app.render_profile.kitty_transfer, ==, KITTY_TRANSFER_SHM);
    g_assert_cmpint(app.render_profile.protocol, ==, RENDER_PROTOCOL_KITTY);
    g_assert_cmpint(app.render_profile.text_symbol_mode, ==, TEXT_SYMBOL_MODE_QUARTER);
    g_assert_true(app.running);
    g_assert_cmpfloat_with_epsilon(app.video_scale, 2.0, 0.0001);
}

static void test_cli_default_config_applies_terminal_specific_precedence(AppCliFixture *fixture,
                                                                         gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    gchar *default_config_path = write_default_config_file(
        "[default]\n"
        "preload=false\n"
        "alt_screen=true\n"
        "clear_workaround=false\n"
        "work_factor=3\n"
        "protocol=text\n"
        "text_symbols=quarter\n"
        "kitty_transfer=direct\n"
        "color_enhance=off\n"
        "gamma=1.25\n"
        "\n"
        "[WarpTerminal]\n"
        "alt_screen=false\n"
        "clear_workaround=true\n"
        "protocol=kitty\n"
        "text_symbols=half\n"
        "kitty_transfer=shm\n"
        "color_enhance=vivid\n");

    pixelterm_env_set_for_test("TERM_PROGRAM", "WarpTerminal");

    AppConfig config;
    gchar *path = NULL;
    app_config_init(&config);

    char *argv[] = {"pixelterm", NULL};

    g_assert_cmpint(parse_cli_args(argv, &path, &config), ==, ERROR_NONE);
    g_assert_null(path);
    g_assert_false(config.preload_enabled);
    g_assert_false(config.alt_screen_enabled);
    g_assert_true(config.clear_workaround_enabled);
    g_assert_cmpint(config.render_profile.work_factor, ==, 3);
    g_assert_cmpint(config.render_profile.protocol, ==, RENDER_PROTOCOL_KITTY);
    g_assert_cmpint(config.render_profile.text_symbol_mode, ==, TEXT_SYMBOL_MODE_HALF);
    g_assert_cmpint(config.render_profile.kitty_transfer, ==, KITTY_TRANSFER_SHM);
    g_assert_cmpint(config.render_profile.color_enhance, ==, COLOR_ENHANCE_VIVID);
    g_assert_true(config.render_profile.gamma_set);
    g_assert_cmpfloat_with_epsilon(config.render_profile.gamma, 1.25, 0.0001);
    g_free(path);
    g_free(default_config_path);
}

static void test_cli_config_abbreviation_matches_parser_and_skips_option_values(
    AppCliFixture *fixture,
    gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    gchar *config_path = write_temp_config_file("[default]\npreload=false\nwork_factor=3\n");
    AppConfig config;
    gchar *path = NULL;
    app_config_init(&config);
    gchar *argv[] = {"pixelterm", "--conf", config_path, "--preload", "true", NULL};

    g_assert_cmpint(parse_cli_args(argv, &path, &config), ==, ERROR_NONE);
    g_assert_true(config.preload_enabled);
    g_assert_cmpint(config.render_profile.work_factor, ==, 3);
    g_assert_null(path);

    gchar *stderr_output = NULL;
    AppCliParseInvocation invocation = {0};
    gchar *config_like_value_argv[] = {
        "pixelterm", "--protocol", "--config=/missing/config.ini", NULL
    };
    app_config_init(&config);
    invocation.argv = config_like_value_argv;
    invocation.path_out = &path;
    invocation.config = &config;
    stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);
    g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
    g_assert_null(strstr(stderr_output, "Failed to load config file"));
    g_free(stderr_output);

    gchar *invalid_option_argv[] = {
        "pixelterm", "--unknown-option", "--config=/missing/config.ini", NULL
    };
    invocation.argv = invalid_option_argv;
    stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);
    g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
    g_assert_nonnull(strstr(stderr_output, "Invalid option: --unknown-option"));

    g_free(stderr_output);
    g_free(config_path);
    g_free(path);
}

static void test_cli_fps(AppCliFixture *fixture, gconstpointer user_data) {
    (void)fixture;
    (void)user_data;
    AppConfig config;
    gchar *path = NULL;
    gchar *file = write_temp_config_file("[default]\nfps=30\n[WarpTerminal]\nfps=24\n");
    gchar *args[] = {"pixelterm", "--config", file, NULL};
    app_config_init(&config);
    g_assert_cmpint(config.render_profile.video_fps, ==, 0);
    pixelterm_env_set_for_test("TERM_PROGRAM", "Other");
    g_assert_cmpint(parse_cli_args(args, &path, &config), ==, ERROR_NONE);
    g_assert_cmpint(config.render_profile.video_fps, ==, 30);
    pixelterm_env_set_for_test("TERM_PROGRAM", "WarpTerminal");
    app_config_init(&config);
    g_assert_cmpint(parse_cli_args(args, &path, &config), ==, ERROR_NONE);
    g_assert_cmpint(config.render_profile.video_fps, ==, 24);
    gchar *values[] = {"0", "240", "-1", "241", "1.5", "", "30fps"};
    for (guint i = 0; i < G_N_ELEMENTS(values); i++) {
        gchar *argv[] = {"pixelterm", "--config", file, "--fps", values[i], NULL};
        app_config_init(&config);
        AppCliParseInvocation call = {.argv = argv, .path_out = &path, .config = &config};
        g_free(capture_stderr(invoke_parse_cli_args, &call));
        g_assert_cmpint(call.error, ==, i < 2 ? ERROR_NONE : ERROR_INVALID_ARGS);
        if (i < 2)
            g_assert_cmpint(config.render_profile.video_fps, ==, i == 0 ? 0 : 240);
    }
    g_assert_true(g_file_set_contents(file, "[default]\nfps=241\n", -1, NULL));
    app_config_init(&config);
    AppCliParseInvocation invalid = {.argv = args, .path_out = &path, .config = &config};
    g_free(capture_stderr(invoke_parse_cli_args, &invalid));
    g_assert_cmpint(invalid.error, ==, ERROR_INVALID_ARGS);
    g_free(file);
    g_free(path);
}

static void test_cli_rejects_non_finite_gamma(AppCliFixture *fixture,
                                               gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    const gchar *values[] = {"nan", "inf", "-inf"};
    for (guint i = 0; i < G_N_ELEMENTS(values); i++) {
        AppConfig config;
        gchar *path = NULL;
        AppCliParseInvocation invocation = {0};
        gchar *argv[] = {"pixelterm", "--gamma", (gchar *)values[i], NULL};
        app_config_init(&config);
        invocation.argv = argv;
        invocation.path_out = &path;
        invocation.config = &config;

        gchar *stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);
        g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
        g_assert_null(path);
        g_assert_nonnull(g_strstr_len(stderr_output, -1, "Invalid --gamma value"));
        g_free(stderr_output);
    }
}

static void test_cli_sanitizes_config_path_in_errors(AppCliFixture *fixture,
                                                     gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    gchar *config_path = g_strdup_printf("%s/pixelterm-config-\033[31m-invalid.ini",
                                         g_get_tmp_dir());
    AppConfig config;
    gchar *path = NULL;
    AppCliParseInvocation invocation = {0};
    gchar *argv[] = {"pixelterm", "--config", config_path, NULL};
    app_config_init(&config);
    invocation.argv = argv;
    invocation.path_out = &path;
    invocation.config = &config;

    gchar *stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);
    g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
    g_assert_null(path);
    g_assert_null(strchr(stderr_output, '\033'));
    g_assert_nonnull(strstr(stderr_output, "?"));

    g_free(stderr_output);
    g_free(config_path);
}

static void test_cli_sanitizes_config_group_and_value_in_errors(AppCliFixture *fixture,
                                                                gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    gchar *config_path = write_temp_config_file(
        "[bad\033[31mgroup]\n"
        "protocol=bad\033[32mvalue\n");
    pixelterm_env_set_for_test("TERM_PROGRAM", "bad\033[31mgroup");
    AppConfig config;
    gchar *path = NULL;
    AppCliParseInvocation invocation = {0};
    gchar *argv[] = {"pixelterm", "--config", config_path, NULL};
    app_config_init(&config);
    invocation.argv = argv;
    invocation.path_out = &path;
    invocation.config = &config;

    gchar *stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);
    g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
    g_assert_null(path);
    g_assert_null(strchr(stderr_output, '\033'));

    g_free(stderr_output);
    g_free(path);
    g_free(config_path);

    config_path = write_temp_config_file(
        "[default]\n"
        "protocol=bad\033[32mvalue\n");
    app_config_init(&config);
    path = NULL;
    invocation.argv = argv;
    invocation.path_out = &path;
    invocation.config = &config;
    argv[2] = config_path;

    stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);
    g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
    g_assert_null(path);
    g_assert_null(strchr(stderr_output, '\033'));

    g_free(stderr_output);
    g_free(path);
    g_free(config_path);
}

static void test_cli_config_invalid_enum_lists_expected_values(AppCliFixture *fixture,
                                                              gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    gchar *config_path = write_temp_config_file(
        "[default]\n"
        "protocol=sixels\n");
    AppConfig config;
    gchar *path = NULL;
    AppCliParseInvocation invocation = {0};
    app_config_init(&config);

    char *argv[] = {
        "pixelterm",
        "--config",
        config_path,
        NULL,
    };

    invocation.argv = argv;
    invocation.path_out = &path;
    invocation.config = &config;

    gchar *stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);
    gchar *expected = g_strdup_printf(
        "Invalid 'protocol' in config file '%s' group '[default]': sixels (expected auto, text, sixel, kitty, or iterm2)\n",
        config_path);

    g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
    g_assert_null(path);
    g_assert_cmpstr(stderr_output, ==, expected);

    g_free(expected);
    g_free(stderr_output);
    g_free(path);
    g_free(config_path);
}

static void test_cli_default_config_respects_runtime_xdg_after_glib_cache_prime(void) {
    pixelterm_env_reset_for_test();
    clear_app_cli_env();
    (void)g_get_user_config_dir();

    gchar *config_root = make_temp_config_root();
    gchar *default_config_path = write_default_config_file_at_root(
        config_root,
        "[default]\n"
        "preload=false\n"
        "alt_screen=true\n"
        "clear_workaround=false\n"
        "work_factor=3\n"
        "protocol=text\n"
        "text_symbols=quarter\n"
        "kitty_transfer=direct\n"
        "color_enhance=off\n"
        "gamma=1.25\n"
        "\n"
        "[WarpTerminal]\n"
        "alt_screen=false\n"
        "clear_workaround=true\n"
        "protocol=kitty\n"
        "text_symbols=half\n"
        "kitty_transfer=shm\n"
        "color_enhance=vivid\n");

    pixelterm_env_set_for_test("XDG_CONFIG_HOME", config_root);
    pixelterm_env_set_for_test("TERM_PROGRAM", "WarpTerminal");

    AppConfig config;
    gchar *path = NULL;
    app_config_init(&config);

    char *argv[] = {"pixelterm", NULL};

    g_assert_cmpint(parse_cli_args(argv, &path, &config), ==, ERROR_NONE);
    g_assert_null(path);
    g_assert_false(config.preload_enabled);
    g_assert_false(config.alt_screen_enabled);
    g_assert_true(config.clear_workaround_enabled);
    g_assert_cmpint(config.render_profile.work_factor, ==, 3);
    g_assert_cmpint(config.render_profile.protocol, ==, RENDER_PROTOCOL_KITTY);
    g_assert_cmpint(config.render_profile.text_symbol_mode, ==, TEXT_SYMBOL_MODE_HALF);
    g_assert_cmpint(config.render_profile.kitty_transfer, ==, KITTY_TRANSFER_SHM);
    g_assert_cmpint(config.render_profile.color_enhance, ==, COLOR_ENHANCE_VIVID);
    g_assert_true(config.render_profile.gamma_set);
    g_assert_cmpfloat_with_epsilon(config.render_profile.gamma, 1.25, 0.0001);

    g_free(path);
    g_free(default_config_path);
    g_free(config_root);
    pixelterm_env_reset_for_test();
}

static void test_cli_flags_override_loaded_config_values(AppCliFixture *fixture,
                                                         gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    gchar *config_path = write_temp_config_file(
        "[default]\n"
        "preload=false\n"
        "dither=false\n"
        "alt_screen=false\n"
        "clear_workaround=false\n"
        "work_factor=2\n"
        "protocol=text\n"
        "text_symbols=half\n"
        "kitty_transfer=direct\n"
        "color_enhance=off\n"
        "gamma=1.5\n");

    AppConfig config;
    gchar *path = NULL;
    app_config_init(&config);

    char *argv[] = {
        "pixelterm",
        "--config",
        config_path,
        "--preload",
        "on",
        "--dither",
        "--alt-screen",
        "yes",
        "--clear-workaround",
        "--work-factor",
        "8",
        "--protocol",
        "sixel",
        "--text-symbols",
        "quarter",
        "--kitty-transfer",
        "shm",
        "--color-enhance",
        "vivid",
        "--gamma",
        "2.5",
        "sample.png",
        NULL,
    };

    g_assert_cmpint(parse_cli_args(argv, &path, &config), ==, ERROR_NONE);
    g_assert_cmpstr(path, ==, "sample.png");
    g_assert_true(config.preload_enabled);
    g_assert_true(config.render_profile.dither_enabled);
    g_assert_true(config.alt_screen_enabled);
    g_assert_true(config.clear_workaround_enabled);
    g_assert_cmpint(config.render_profile.work_factor, ==, 8);
    g_assert_cmpint(config.render_profile.protocol, ==, RENDER_PROTOCOL_SIXEL);
    g_assert_cmpint(config.render_profile.text_symbol_mode, ==, TEXT_SYMBOL_MODE_QUARTER);
    g_assert_cmpint(config.render_profile.kitty_transfer, ==, KITTY_TRANSFER_SHM);
    g_assert_cmpint(config.render_profile.color_enhance, ==, COLOR_ENHANCE_VIVID);
    g_assert_true(config.render_profile.gamma_set);
    g_assert_cmpfloat_with_epsilon(config.render_profile.gamma, 2.5, 0.0001);
    g_free(path);
    g_free(config_path);
}

static void test_cli_color_enhance_argument_parses_supported_modes(AppCliFixture *fixture,
                                                                   gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    const ColorEnhanceCase cases[] = {
        {"off", COLOR_ENHANCE_OFF},
        {"vivid", COLOR_ENHANCE_VIVID},
        {"VIVID", COLOR_ENHANCE_VIVID},
    };

    for (gsize i = 0; i < G_N_ELEMENTS(cases); i++) {
        AppConfig config;
        gchar *path = NULL;
        app_config_init(&config);

        char *argv[] = {"pixelterm", "--color-enhance", (char *)cases[i].value, "sample.png", NULL};

        g_assert_cmpint(parse_cli_args(argv, &path, &config), ==, ERROR_NONE);
        g_assert_cmpint(config.render_profile.color_enhance, ==, cases[i].expected_mode);
        g_assert_cmpstr(path, ==, "sample.png");
        g_free(path);
    }
}

static void test_cli_kitty_transfer_argument_parses_supported_modes(AppCliFixture *fixture,
                                                                    gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    const KittyTransferCase cases[] = {
        {"auto", KITTY_TRANSFER_AUTO},
        {"DIRECT", KITTY_TRANSFER_DIRECT},
        {"shm", KITTY_TRANSFER_SHM},
    };

    for (gsize i = 0; i < G_N_ELEMENTS(cases); i++) {
        AppConfig config;
        gchar *path = NULL;
        app_config_init(&config);

        char *argv[] = {"pixelterm", "--kitty-transfer", (char *)cases[i].value, "sample.mp4", NULL};

        g_assert_cmpint(parse_cli_args(argv, &path, &config), ==, ERROR_NONE);
        g_assert_cmpint(config.render_profile.kitty_transfer, ==, cases[i].expected_mode);
        g_assert_cmpstr(path, ==, "sample.mp4");
        g_free(path);
    }
}

static void test_cli_kitty_transfer_argument_rejects_unknown_mode(AppCliFixture *fixture,
                                                                  gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    AppConfig config;
    gchar *path = NULL;
    AppCliParseInvocation invocation = {0};
    app_config_init(&config);

    char *argv[] = {"pixelterm", "--kitty-transfer", "pipe", NULL};

    invocation.argv = argv;
    invocation.path_out = &path;
    invocation.config = &config;

    gchar *stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);

    g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
    g_assert_null(path);
    g_assert_cmpstr(stderr_output,
                    ==,
                    "Invalid --kitty-transfer value: pipe (expected auto, direct, or shm)\n");
    g_free(stderr_output);
}

static void test_cli_color_enhance_argument_rejects_unknown_mode(AppCliFixture *fixture,
                                                                 gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    AppConfig config;
    gchar *path = NULL;
    AppCliParseInvocation invocation = {0};
    app_config_init(&config);

    char *argv[] = {"pixelterm", "--color-enhance", "neon", NULL};

    invocation.argv = argv;
    invocation.path_out = &path;
    invocation.config = &config;

    gchar *stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);

    g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
    g_assert_null(path);
    g_assert_cmpstr(stderr_output,
                    ==,
                    "Invalid --color-enhance value: neon (expected off or vivid)\n");
    g_free(stderr_output);
}

static void test_cli_double_dash_preserves_positional_config_like_path(AppCliFixture *fixture,
                                                                       gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    AppConfig config;
    gchar *path = NULL;
    app_config_init(&config);

    char *argv[] = {
        "pixelterm",
        "--",
        "--config=gallery.txt",
        NULL,
    };

    g_assert_cmpint(parse_cli_args(argv, &path, &config), ==, ERROR_NONE);
    g_assert_cmpstr(path, ==, "--config=gallery.txt");
    g_assert_true(config.preload_enabled);
    g_assert_true(config.alt_screen_enabled);
    g_assert_cmpint(config.render_profile.protocol, ==, RENDER_PROTOCOL_AUTO);
    g_free(path);
}

static void test_cli_rejects_extra_positional_arguments(AppCliFixture *fixture,
                                                        gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    AppConfig config;
    gchar *path = NULL;
    AppCliParseInvocation invocation = {0};
    app_config_init(&config);

    char *argv[] = {
        "pixelterm",
        "image1.png",
        "image2.png",
        NULL,
    };

    invocation.argv = argv;
    invocation.path_out = &path;
    invocation.config = &config;

    gchar *stderr_output = capture_stderr(invoke_parse_cli_args, &invocation);

    g_assert_cmpint(invocation.error, ==, ERROR_INVALID_ARGS);
    g_assert_null(path);
    g_assert_cmpstr(stderr_output,
                    ==,
                    "Unexpected argument: image2.png\nUse --help for usage information\n");

    g_free(stderr_output);
    g_free(path);
}

static void test_cli_protocol_resolution_auto_probe_avoids_raw_mode_transitions(AppCliFixture *fixture,
                                                                                 gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    static const gchar k_sixel_response[] = "\033[?62;4;1;2c";
    static const TerminalProbeTransportHooks hooks = {
        .stdin_is_tty = app_cli_probe_fixture_stdin_is_tty,
        .stdout_is_tty = app_cli_probe_fixture_stdout_is_tty,
        .tcgetattr_fn = app_cli_probe_fixture_tcgetattr,
        .tcsetattr_fn = app_cli_probe_fixture_tcsetattr,
        .tcflush_fn = app_cli_probe_fixture_tcflush,
        .write_fn = app_cli_probe_fixture_write,
        .read_char_with_timeout_fn = app_cli_probe_fixture_read_char_with_timeout,
        .monotonic_time_us_fn = app_cli_probe_fixture_monotonic_time_us,
    };
    AppCliProbeFixture probe_fixture = {
        .response = k_sixel_response,
        .response_length = sizeof(k_sixel_response) - 1,
        .writes = g_string_new(NULL),
    };
    AppConfig config;

    queue_terminal_protocol_env_restore_and_clear();

    terminal_probe_set_transport_hooks_for_test(&hooks, &probe_fixture);
    g_test_queue_destroy(reset_app_cli_probe_hooks, NULL);
    input_set_enable_raw_mode_observer_for_test(app_cli_probe_fixture_enable_raw_mode,
                                                &probe_fixture);
    input_set_disable_raw_mode_observer_for_test(app_cli_probe_fixture_disable_raw_mode,
                                                 &probe_fixture);

    app_config_init(&config);
    app_config_resolve_protocol(&config);

    g_assert_cmpint(config.render_profile.protocol, ==, RENDER_PROTOCOL_SIXEL);
    g_assert_cmpstr(probe_fixture.writes->str, ==, AUTO_PROBE_QUERY);
    g_assert_cmpint(probe_fixture.enable_raw_mode_calls, ==, 0);
    g_assert_cmpint(probe_fixture.disable_raw_mode_calls, ==, 0);

    g_string_free(probe_fixture.writes, TRUE);
}

static void test_cli_protocol_resolution_auto_accepts_kitty_xtversion(AppCliFixture *fixture,
                                                                      gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    static const gchar k_kitty_response[] = "\033P>|kitty 0.40.0\033\\";
    static const TerminalProbeTransportHooks hooks = {
        .stdin_is_tty = app_cli_probe_fixture_stdin_is_tty,
        .stdout_is_tty = app_cli_probe_fixture_stdout_is_tty,
        .tcgetattr_fn = app_cli_probe_fixture_tcgetattr,
        .tcsetattr_fn = app_cli_probe_fixture_tcsetattr,
        .tcflush_fn = app_cli_probe_fixture_tcflush,
        .write_fn = app_cli_probe_fixture_write,
        .read_char_with_timeout_fn = app_cli_probe_fixture_read_char_with_timeout,
        .monotonic_time_us_fn = app_cli_probe_fixture_monotonic_time_us,
    };
    AppCliProbeFixture probe_fixture = {
        .response = k_kitty_response,
        .response_length = sizeof(k_kitty_response) - 1,
        .writes = g_string_new(NULL),
    };
    AppConfig config;

    queue_terminal_protocol_env_restore_and_clear();
    pixelterm_env_set_for_test("TERM", "xterm-kitty");

    terminal_probe_set_transport_hooks_for_test(&hooks, &probe_fixture);
    g_test_queue_destroy(reset_app_cli_probe_hooks, NULL);
    input_set_enable_raw_mode_observer_for_test(app_cli_probe_fixture_enable_raw_mode,
                                                &probe_fixture);
    input_set_disable_raw_mode_observer_for_test(app_cli_probe_fixture_disable_raw_mode,
                                                 &probe_fixture);

    app_config_init(&config);
    app_config_resolve_protocol(&config);

    g_assert_cmpint(config.render_profile.protocol, ==, RENDER_PROTOCOL_KITTY);
    g_assert_cmpstr(probe_fixture.writes->str, ==, AUTO_PROBE_QUERY);
    g_assert_cmpint(probe_fixture.enable_raw_mode_calls, ==, 0);
    g_assert_cmpint(probe_fixture.disable_raw_mode_calls, ==, 0);

    g_string_free(probe_fixture.writes, TRUE);
}

static void test_cli_protocol_resolution_auto_accepts_libghostty_xtversion_as_kitty_signal(
    AppCliFixture *fixture,
    gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    assert_app_cli_probe_resolves_to_kitty("\033P>|libghostty\033\\", "TERM_PROGRAM", "ghostty");
}

static void test_cli_protocol_resolution_auto_accepts_ghostty_xtversion_as_kitty_signal(
    AppCliFixture *fixture,
    gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    assert_app_cli_probe_resolves_to_kitty("\033P>|Ghostty 1.2.3\033\\", "TERM", "xterm-ghostty");
}

static void
test_cli_protocol_resolution_auto_multi_protocol_hint_prefers_kitty(AppCliFixture *fixture,
                                                                    gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    static const gchar k_replies[] = "\033_Gi=31;OK\033\\\033[?62;4;1;2c";
    static const TerminalProbeTransportHooks hooks = {
        .stdin_is_tty = app_cli_probe_fixture_stdin_is_tty,
        .stdout_is_tty = app_cli_probe_fixture_stdout_is_tty,
        .tcgetattr_fn = app_cli_probe_fixture_tcgetattr,
        .tcsetattr_fn = app_cli_probe_fixture_tcsetattr,
        .tcflush_fn = app_cli_probe_fixture_tcflush,
        .write_fn = app_cli_probe_fixture_write,
        .read_char_with_timeout_fn = app_cli_probe_fixture_read_char_with_timeout,
        .monotonic_time_us_fn = app_cli_probe_fixture_monotonic_time_us,
    };
    AppCliProbeFixture probe_fixture = {
        .response = k_replies,
        .response_length = sizeof(k_replies) - 1,
        .writes = g_string_new(NULL),
    };
    AppConfig config;

    queue_terminal_protocol_env_restore_and_clear();
    pixelterm_env_set_for_test("TERM_PROGRAM", "WezTerm");

    terminal_probe_set_transport_hooks_for_test(&hooks, &probe_fixture);
    g_test_queue_destroy(reset_app_cli_probe_hooks, NULL);
    input_set_enable_raw_mode_observer_for_test(app_cli_probe_fixture_enable_raw_mode,
                                                &probe_fixture);
    input_set_disable_raw_mode_observer_for_test(app_cli_probe_fixture_disable_raw_mode,
                                                 &probe_fixture);

    app_config_init(&config);
    app_config_resolve_protocol(&config);

    g_assert_cmpint(config.render_profile.protocol, ==, RENDER_PROTOCOL_KITTY);
    g_assert_cmpstr(probe_fixture.writes->str, ==, AUTO_PROBE_QUERY);
    g_assert_cmpint(probe_fixture.enable_raw_mode_calls, ==, 0);
    g_assert_cmpint(probe_fixture.disable_raw_mode_calls, ==, 0);

    g_string_free(probe_fixture.writes, TRUE);
}

static void test_cli_protocol_resolution_auto_prefers_warp_hint_without_affirmative_probe(
    AppCliFixture *fixture,
    gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    static const TerminalProbeTransportHooks hooks = {
        .stdin_is_tty = app_cli_probe_fixture_stdin_is_tty,
        .stdout_is_tty = app_cli_probe_fixture_stdout_is_tty,
        .tcgetattr_fn = app_cli_probe_fixture_tcgetattr,
        .tcsetattr_fn = app_cli_probe_fixture_tcsetattr,
        .tcflush_fn = app_cli_probe_fixture_tcflush,
        .write_fn = app_cli_probe_fixture_write,
        .read_char_with_timeout_fn = app_cli_probe_fixture_read_char_with_timeout,
        .monotonic_time_us_fn = app_cli_probe_fixture_monotonic_time_us,
    };
    AppCliProbeFixture probe_fixture = {
        .writes = g_string_new(NULL),
    };
    AppConfig config;

    queue_terminal_protocol_env_restore_and_clear();
    pixelterm_env_set_for_test("TERM_PROGRAM", "WarpTerminal");

    terminal_probe_set_transport_hooks_for_test(&hooks, &probe_fixture);
    g_test_queue_destroy(reset_app_cli_probe_hooks, NULL);
    input_set_enable_raw_mode_observer_for_test(app_cli_probe_fixture_enable_raw_mode,
                                                &probe_fixture);
    input_set_disable_raw_mode_observer_for_test(app_cli_probe_fixture_disable_raw_mode,
                                                 &probe_fixture);

    app_config_init(&config);
    app_config_resolve_protocol(&config);

    g_assert_cmpint(config.render_profile.protocol, ==, RENDER_PROTOCOL_KITTY);
    g_assert_cmpstr(probe_fixture.writes->str, ==, AUTO_PROBE_QUERY);
    g_assert_cmpint(probe_fixture.enable_raw_mode_calls, ==, 0);
    g_assert_cmpint(probe_fixture.disable_raw_mode_calls, ==, 0);

    g_string_free(probe_fixture.writes, TRUE);
}

static void test_cli_protocol_resolution_auto_uses_text_when_probe_is_inconclusive(
    AppCliFixture *fixture,
    gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    static const TerminalProbeTransportHooks hooks = {
        .stdin_is_tty = app_cli_probe_fixture_stdin_is_tty,
        .stdout_is_tty = app_cli_probe_fixture_stdout_is_tty,
        .tcgetattr_fn = app_cli_probe_fixture_tcgetattr,
        .tcsetattr_fn = app_cli_probe_fixture_tcsetattr,
        .tcflush_fn = app_cli_probe_fixture_tcflush,
        .write_fn = app_cli_probe_fixture_write,
        .read_char_with_timeout_fn = app_cli_probe_fixture_read_char_with_timeout,
        .monotonic_time_us_fn = app_cli_probe_fixture_monotonic_time_us,
    };
    AppCliProbeFixture probe_fixture = {
        .writes = g_string_new(NULL),
    };
    AppConfig config;

    queue_terminal_protocol_env_restore_and_clear();

    terminal_probe_set_transport_hooks_for_test(&hooks, &probe_fixture);
    g_test_queue_destroy(reset_app_cli_probe_hooks, NULL);
    input_set_enable_raw_mode_observer_for_test(app_cli_probe_fixture_enable_raw_mode,
                                                &probe_fixture);
    input_set_disable_raw_mode_observer_for_test(app_cli_probe_fixture_disable_raw_mode,
                                                 &probe_fixture);

    app_config_init(&config);
    app_config_resolve_protocol(&config);

    g_assert_cmpint(config.render_profile.protocol, ==, RENDER_PROTOCOL_TEXT);
    g_assert_cmpint(probe_fixture.enable_raw_mode_calls, ==, 0);
    g_assert_cmpint(probe_fixture.disable_raw_mode_calls, ==, 0);

    g_string_free(probe_fixture.writes, TRUE);
}

static void test_cli_protocol_resolution_auto_direct_ssh_probes_without_hint(
    AppCliFixture *fixture,
    gconstpointer user_data) {
    (void)fixture;
    (void)user_data;

    static const gchar k_sixel_response[] = "\033[?62;4;1;2c";
    static const TerminalProbeTransportHooks hooks = {
        .stdin_is_tty = app_cli_probe_fixture_stdin_is_tty,
        .stdout_is_tty = app_cli_probe_fixture_stdout_is_tty,
        .tcgetattr_fn = app_cli_probe_fixture_tcgetattr,
        .tcsetattr_fn = app_cli_probe_fixture_tcsetattr,
        .tcflush_fn = app_cli_probe_fixture_tcflush,
        .write_fn = app_cli_probe_fixture_write,
        .read_char_with_timeout_fn = app_cli_probe_fixture_read_char_with_timeout,
        .monotonic_time_us_fn = app_cli_probe_fixture_monotonic_time_us,
    };
    AppCliProbeFixture probe_fixture = {
        .response = k_sixel_response,
        .response_length = sizeof(k_sixel_response) - 1,
        .writes = g_string_new(NULL),
    };
    AppConfig config;

    queue_terminal_protocol_env_restore_and_clear();
    pixelterm_env_set_for_test("SSH_CONNECTION", "client 22 server 22");

    terminal_probe_set_transport_hooks_for_test(&hooks, &probe_fixture);
    g_test_queue_destroy(reset_app_cli_probe_hooks, NULL);
    input_set_enable_raw_mode_observer_for_test(app_cli_probe_fixture_enable_raw_mode,
                                                &probe_fixture);
    input_set_disable_raw_mode_observer_for_test(app_cli_probe_fixture_disable_raw_mode,
                                                 &probe_fixture);

    app_config_init(&config);
    app_config_resolve_protocol(&config);

    g_assert_cmpint(config.render_profile.protocol, ==, RENDER_PROTOCOL_SIXEL);
    g_assert_cmpstr(probe_fixture.writes->str, ==, AUTO_PROBE_QUERY);
    g_assert_cmpint(probe_fixture.enable_raw_mode_calls, ==, 0);
    g_assert_cmpint(probe_fixture.disable_raw_mode_calls, ==, 0);

    g_string_free(probe_fixture.writes, TRUE);
}

typedef struct {
    const gchar *name;
    const gchar *term_program;
    const gchar *sixel_response;
    const gchar *version_response;
    const gchar *kitty_response;
    RenderProtocol override;
    RenderProtocol expected;
} SshProtocolCase;

static void test_cli_probe_fixture_rejects_unrecognized_queries(void) {
    static const char *queries[] = {"unrelated", "\033[garbage", "prefix\033[>q", "\033_Ggarbage"};
    AppCliProbeFixture probe = {
        .query_aware = TRUE,
        .sixel_response = "\033[?62;4c",
        .version_response = "\033P>|iTerm2\033\\",
        .kitty_response = "\033_Gi=31;OK\033\\",
        .writes = g_string_new(NULL),
    };
    for (gsize i = 0; i < G_N_ELEMENTS(queries); i++) {
        app_cli_probe_fixture_write(queries[i], strlen(queries[i]), &probe);
        g_assert_null(probe.response);
        g_assert_cmpuint(probe.response_length, ==, 0);
    }
    g_string_free(probe.writes, TRUE);
}

static void test_cli_protocol_resolution_ssh(AppCliFixture *fixture G_GNUC_UNUSED,
                                             gconstpointer user_data) {
    const SshProtocolCase *test = user_data;
    static const TerminalProbeTransportHooks hooks = {
        .stdin_is_tty = app_cli_probe_fixture_stdin_is_tty,
        .stdout_is_tty = app_cli_probe_fixture_stdout_is_tty,
        .tcgetattr_fn = app_cli_probe_fixture_tcgetattr,
        .tcsetattr_fn = app_cli_probe_fixture_tcsetattr,
        .tcflush_fn = app_cli_probe_fixture_tcflush,
        .write_fn = app_cli_probe_fixture_write,
        .read_char_with_timeout_fn = app_cli_probe_fixture_read_char_with_timeout,
        .monotonic_time_us_fn = app_cli_probe_fixture_monotonic_time_us,
    };
    AppCliProbeFixture probe = {
        .query_aware = TRUE,
        .sixel_response = test->sixel_response,
        .version_response = test->version_response,
        .kitty_response = test->kitty_response,
        .writes = g_string_new(NULL),
    };
    queue_terminal_protocol_env_restore_and_clear();
    pixelterm_env_set_for_test("TERM", "xterm-256color");
    pixelterm_env_set_for_test("SSH_TTY", "/dev/pts/1");
    if (test->term_program) {
        pixelterm_env_set_for_test("TERM_PROGRAM", test->term_program);
    }
    terminal_probe_set_transport_hooks_for_test(&hooks, &probe);
    g_test_queue_destroy(reset_app_cli_probe_hooks, NULL);

    AppConfig config;
    app_config_init(&config);
    config.render_profile.protocol = test->override;
    app_config_resolve_protocol(&config);

    g_assert_cmpint(config.render_profile.protocol, ==, test->expected);
    if (test->override != RENDER_PROTOCOL_AUTO) {
        g_assert_cmpuint(probe.writes->len, ==, 0);
    } else {
        g_assert_cmpstr(probe.writes->str, ==, AUTO_PROBE_QUERY);
    }
    g_string_free(probe.writes, TRUE);
}

typedef struct {
    const char *name;
    const char *ssh_key;
    const char *sixel;
    const char *version;
    const char *kitty;
    gint delay_ms;
    RenderProtocol expected;
} ProbeLatencyCase;

static void test_cli_protocol_probe_latency(AppCliFixture *fixture G_GNUC_UNUSED,
                                           gconstpointer user_data) {
    const ProbeLatencyCase *test = user_data;
    static const TerminalProbeTransportHooks hooks = {
        .stdin_is_tty = app_cli_probe_fixture_stdin_is_tty,
        .stdout_is_tty = app_cli_probe_fixture_stdout_is_tty,
        .tcgetattr_fn = app_cli_probe_fixture_tcgetattr,
        .tcsetattr_fn = app_cli_probe_fixture_tcsetattr,
        .tcflush_fn = app_cli_probe_fixture_tcflush,
        .write_fn = app_cli_probe_fixture_write,
        .read_char_with_timeout_fn = app_cli_probe_fixture_read_char_with_timeout,
        .monotonic_time_us_fn = app_cli_probe_fixture_monotonic_time_us,
    };
    AppCliProbeFixture probe = {
        .query_aware = TRUE,
        .sixel_response = test->sixel,
        .version_response = test->version,
        .kitty_response = test->kitty,
        .response_delay_ms = test->delay_ms,
        .writes = g_string_new(NULL),
    };
    queue_terminal_protocol_env_restore_and_clear();
    pixelterm_env_set_for_test("TERM", "xterm-256color");
    if (test->ssh_key) {
        pixelterm_env_set_for_test(test->ssh_key, "ssh-test");
    }
    terminal_probe_set_transport_hooks_for_test(&hooks, &probe);
    g_test_queue_destroy(reset_app_cli_probe_hooks, NULL);
    AppConfig config;
    app_config_init(&config);
    app_config_resolve_protocol(&config);
    g_assert_cmpint(config.render_profile.protocol, ==, test->expected);
    gint64 deadline_us = test->ssh_key ? 500000 : 120000;
    // The fixture delivers one byte per millisecond after the initial delay.
    if (test->expected == RENDER_PROTOCOL_KITTY && (strstr(probe.combined_response, "\033[0n") ||
                                                    strstr(probe.combined_response, "\033[3n"))) {
        deadline_us = (test->delay_ms + probe.response_length) * 1000;
    }
    g_assert_cmpint(probe.now_us, ==, deadline_us);
    g_string_free(probe.writes, TRUE);
}

void register_app_cli_tests(void) {
    static const ProbeLatencyCase latency_cases[] = {
        {"local_status", NULL, "\033[?62;4c\033[0n", NULL, NULL, 2, RENDER_PROTOCOL_SIXEL},
        {"status_before_kitty", NULL, "\033[?62;4c\033[0n", NULL, "\033_Gi=31;OK\033\\", 2,
         RENDER_PROTOCOL_KITTY},
        {"status_before_version", "SSH_TTY", "\033[?62;4c\033[3n", "\033P>|iTerm2\033\\", NULL, 170,
         RENDER_PROTOCOL_ITERM2},
        {"ssh_status", "SSH_TTY", "\033[?62;4c", "\033P>|iTerm2\033\\",
         "\033_Gi=31;OK\033\\\033[3n", 170, RENDER_PROTOCOL_KITTY},
        {"rio_measured_da", "SSH_TTY", "\033[?62;4;6;22c", "\033P>|Rio 0.2.37\033\\", NULL, 165,
         RENDER_PROTOCOL_SIXEL},
        {"iterm2_measured_da", "SSH_CONNECTION", "\033[?64;1;2;4;6;17;18;21;22;52c",
         "\033P>|iTerm2 3.7.7\033\\", NULL, 178, RENDER_PROTOCOL_ITERM2},
        {"iterm2_measured_version", "SSH_CLIENT", NULL, "\033P>|iTerm2 3.7.7\033\\", NULL, 167,
         RENDER_PROTOCOL_ITERM2},
        {"kitty_delayed_query", "SSH_TTY", NULL, NULL, "\033_Gi=31;OK\033\\", 180,
         RENDER_PROTOCOL_KITTY},
        {"local_keeps_short_timeout", NULL, "\033[?62;4;6;22c", NULL, NULL, 165,
         RENDER_PROTOCOL_TEXT},
        {"ssh_still_has_deadline", "SSH_TTY", "\033[?62;4;6;22c", NULL, NULL, 700,
         RENDER_PROTOCOL_TEXT},
        {"ssh_no_reply_is_bounded", "SSH_TTY", NULL, NULL, NULL, 0, RENDER_PROTOCOL_TEXT},
    };
    for (gsize i = 0; i < G_N_ELEMENTS(latency_cases); i++) {
        gchar *path = g_strdup_printf("/app_cli/protocol_latency/%s", latency_cases[i].name);
        g_test_add(path, AppCliFixture, &latency_cases[i], app_cli_fixture_set_up,
                   test_cli_protocol_probe_latency, app_cli_fixture_tear_down);
        g_free(path);
    }
    g_test_add_func("/app_cli/protocol_resolution/fixture_rejects_unrecognized_queries",
                     test_cli_probe_fixture_rejects_unrecognized_queries);
    static const SshProtocolCase ssh_cases[] = {
        {"iterm2_all", "iTerm.app", "\033[?64;1;2;4;6;17;18;21;22;52c",
         "\033P>|iTerm2 3.7.11\033\\", "\033_Gi=31;OK\033\\", RENDER_PROTOCOL_AUTO,
         RENDER_PROTOCOL_KITTY},
        {"unknown_all", NULL, "\033[?62;4c", "\033P>|iTerm2\033\\", "\033_Gi=31;OK\033\\",
         RENDER_PROTOCOL_AUTO, RENDER_PROTOCOL_KITTY},
        {"kitty_error_iterm2", NULL, "\033[?62;4c", "\033P>|iTerm2\033\\",
         "\033_Gi=31;EINVAL\033\\", RENDER_PROTOCOL_AUTO, RENDER_PROTOCOL_ITERM2},
        {"sixel", NULL, "\033[?62;4;22c", NULL, NULL, RENDER_PROTOCOL_AUTO, RENDER_PROTOCOL_SIXEL},
        {"kitty", NULL, "\033[?62;22c", "\033P>|unknown\033\\", "\033_Gi=31;OK\033\\",
         RENDER_PROTOCOL_AUTO, RENDER_PROTOCOL_KITTY},
        {"iterm2", NULL, "\033[?62;22c", "\033P>|iTerm2 3.5.0\033\\", NULL, RENDER_PROTOCOL_AUTO,
         RENDER_PROTOCOL_ITERM2},
        {"warp_fallback", "WarpTerminal", NULL, NULL, NULL, RENDER_PROTOCOL_AUTO,
         RENDER_PROTOCOL_KITTY},
        {"warp_compatibility", "WarpTerminal", "\033[?62;4c", "\033P>|iTerm2\033\\", NULL,
         RENDER_PROTOCOL_AUTO, RENDER_PROTOCOL_KITTY},
        {"warp_positive_query", "WarpTerminal", NULL, NULL, "\033_Gi=31;OK\033\\",
         RENDER_PROTOCOL_AUTO, RENDER_PROTOCOL_KITTY},
        {"unknown_timeout", NULL, NULL, NULL, NULL, RENDER_PROTOCOL_AUTO, RENDER_PROTOCOL_TEXT},
        {"hint_without_response", "iTerm.app", NULL, NULL, NULL, RENDER_PROTOCOL_AUTO,
         RENDER_PROTOCOL_TEXT},
        {"kitty_error", NULL, NULL, NULL, "\033_Gi=31;EINVAL:unsupported\033\\",
         RENDER_PROTOCOL_AUTO, RENDER_PROTOCOL_TEXT},
        {"kitty_wrong_id", NULL, NULL, NULL, "\033_Gi=32;OK\033\\", RENDER_PROTOCOL_AUTO,
         RENDER_PROTOCOL_TEXT},
        {"kitty_incomplete", NULL, NULL, NULL, "\033_Gi=31;OK", RENDER_PROTOCOL_AUTO,
         RENDER_PROTOCOL_TEXT},
        {"generic_status", NULL, "\033[?62;22c", "\033[0n", "\033[0n", RENDER_PROTOCOL_AUTO,
         RENDER_PROTOCOL_TEXT},
        {"override_text", "WarpTerminal", NULL, NULL, NULL, RENDER_PROTOCOL_TEXT,
         RENDER_PROTOCOL_TEXT},
        {"override_sixel", NULL, NULL, NULL, NULL, RENDER_PROTOCOL_SIXEL, RENDER_PROTOCOL_SIXEL},
        {"override_kitty", NULL, NULL, NULL, NULL, RENDER_PROTOCOL_KITTY, RENDER_PROTOCOL_KITTY},
        {"override_iterm2", NULL, NULL, NULL, NULL, RENDER_PROTOCOL_ITERM2, RENDER_PROTOCOL_ITERM2},
    };
    for (gsize i = 0; i < G_N_ELEMENTS(ssh_cases); i++) {
        gchar *path = g_strdup_printf("/app_cli/protocol_resolution/ssh/%s", ssh_cases[i].name);
        g_test_add(path, AppCliFixture, &ssh_cases[i], app_cli_fixture_set_up,
                   test_cli_protocol_resolution_ssh, app_cli_fixture_tear_down);
        g_free(path);
    }
    g_test_add_func("/app_cli/config/runtime_xdg_after_glib_cache_prime",
                    test_cli_default_config_respects_runtime_xdg_after_glib_cache_prime);
    add_app_cli_test("/app_cli/parse/boolean_aliases", test_cli_boolean_aliases_parse_for_preload_and_alt_screen);
    add_app_cli_test("/app_cli/parse/invalid_boolean_values", test_cli_invalid_boolean_values_return_error);
    add_app_cli_test("/app_cli/parse/rejects_non_finite_gamma",
                     test_cli_rejects_non_finite_gamma);
    add_app_cli_test("/app_cli/errors/sanitizes_config_path",
                     test_cli_sanitizes_config_path_in_errors);
    add_app_cli_test("/app_cli/errors/sanitizes_config_group_and_value",
                     test_cli_sanitizes_config_group_and_value_in_errors);
    add_app_cli_test("/app_cli/parse/double_dash_preserves_positional_config_like_path",
                     test_cli_double_dash_preserves_positional_config_like_path);
    add_app_cli_test("/app_cli/parse/rejects_extra_positional_arguments",
                     test_cli_rejects_extra_positional_arguments);
    add_app_cli_test("/app_cli/parse/help_mentions_xdg_and_home_config_defaults",
                     test_cli_help_mentions_xdg_and_home_config_defaults);
    add_app_cli_test("/app_cli/parse/config_abbreviation_matches_parser",
                     test_cli_config_abbreviation_matches_parser_and_skips_option_values);
    add_app_cli_test("/app_cli/parse/protocol", test_cli_protocol_argument_parses_supported_modes);
    add_app_cli_test("/app_cli/parse/protocol_rejects_unknown_mode",
                     test_cli_protocol_argument_rejects_unknown_mode);
    add_app_cli_test("/app_cli/parse/text_symbols",
                     test_cli_text_symbols_argument_parses_supported_modes);
    add_app_cli_test("/app_cli/parse/text_symbols_rejects_unknown_mode",
                     test_cli_text_symbols_argument_rejects_unknown_mode);
    add_app_cli_test("/app_cli/parse/color_enhance",
                      test_cli_color_enhance_argument_parses_supported_modes);
    add_app_cli_test("/app_cli/parse/color_enhance_invalid",
                      test_cli_color_enhance_argument_rejects_unknown_mode);
    add_app_cli_test("/app_cli/parse/fps", test_cli_fps);
    add_app_cli_test("/app_cli/parse/kitty_transfer",
                     test_cli_kitty_transfer_argument_parses_supported_modes);
    add_app_cli_test("/app_cli/parse/kitty_transfer_invalid",
                     test_cli_kitty_transfer_argument_rejects_unknown_mode);
    add_app_cli_test("/app_cli/protocol_resolution/auto_accepts_kitty_xtversion",
                     test_cli_protocol_resolution_auto_accepts_kitty_xtversion);
    add_app_cli_test("/app_cli/protocol_resolution/auto_accepts_libghostty_xtversion_as_kitty_signal",
                     test_cli_protocol_resolution_auto_accepts_libghostty_xtversion_as_kitty_signal);
    add_app_cli_test("/app_cli/protocol_resolution/auto_accepts_ghostty_xtversion_as_kitty_signal",
                     test_cli_protocol_resolution_auto_accepts_ghostty_xtversion_as_kitty_signal);
    add_app_cli_test("/app_cli/protocol_resolution/auto_multi_protocol_hint_prefers_kitty",
                     test_cli_protocol_resolution_auto_multi_protocol_hint_prefers_kitty);
    add_app_cli_test("/app_cli/protocol_resolution/auto_prefers_warp_hint_without_affirmative_probe",
                     test_cli_protocol_resolution_auto_prefers_warp_hint_without_affirmative_probe);
    add_app_cli_test("/app_cli/protocol_resolution/auto_probe_avoids_raw_mode_transitions",
                     test_cli_protocol_resolution_auto_probe_avoids_raw_mode_transitions);
    add_app_cli_test("/app_cli/protocol_resolution/auto_direct_ssh_probes_without_hint",
                     test_cli_protocol_resolution_auto_direct_ssh_probes_without_hint);
    add_app_cli_test("/app_cli/protocol_resolution/auto_uses_text_when_probe_is_inconclusive",
                     test_cli_protocol_resolution_auto_uses_text_when_probe_is_inconclusive);
    add_app_cli_test("/app_cli/config/apply_runtime_copies_app_fields",
                     test_cli_apply_runtime_copies_app_owned_config_fields);
    add_app_cli_test("/app_cli/config/default_file_terminal_precedence", test_cli_default_config_applies_terminal_specific_precedence);
    add_app_cli_test("/app_cli/config/invalid_enum_lists_expected_values",
                     test_cli_config_invalid_enum_lists_expected_values);
    add_app_cli_test("/app_cli/config/cli_overrides_loaded_values", test_cli_flags_override_loaded_config_values);
}
