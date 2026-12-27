#include <glib.h>
#include <string.h>
#include "text_utils.h"

// Test sanitize_for_terminal
static void test_sanitize_for_terminal_null(void) {
    gchar *result = sanitize_for_terminal(NULL);
    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, "");
    g_free(result);
}

static void test_sanitize_for_terminal_simple(void) {
    const gchar *input = "Hello World";
    gchar *result = sanitize_for_terminal(input);
    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, "Hello World");
    g_free(result);
}

static void test_sanitize_for_terminal_empty(void) {
    const gchar *input = "";
    gchar *result = sanitize_for_terminal(input);
    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, "");
    g_free(result);
}

static void test_sanitize_for_terminal_replaces_c1_controls(void) {
    const gchar input[] = {'a', (gchar)0x9b, 'b', (gchar)0x9d, 'c', '\0'};
    gchar *result = sanitize_for_terminal(input);

    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, "a?b?c");
    g_free(result);
}

static void test_sanitize_for_terminal_replaces_escape_and_preserves_utf8(void) {
    const gchar *input = "文\033字";
    gchar *result = sanitize_for_terminal(input);

    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, "文?字");
    g_free(result);
}

static void test_sanitize_for_terminal_replaces_bidi_controls(void) {
    gchar *result = sanitize_for_terminal("/媒体/\u061C\u200E\u200F\u202A\u202B\u202C\u202D\u202E"
                                          "\u2066\u2067\u2068\u2069صورة.png");
    g_assert_cmpstr(result, ==, "/媒体/????????????صورة.png");
    g_free(result);
}

static void test_sanitize_for_terminal_preserves_valid_utf8(void) {
    const gchar *input = "中文 日本語 emoji 😀";
    gchar *result = sanitize_for_terminal(input);

    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, input);
    g_free(result);
}

// Test utf8_display_width
static void test_utf8_display_width_ascii(void) {
    gint width = utf8_display_width("Hello");
    g_assert_cmpint(width, ==, 5);
}

static void test_utf8_display_width_empty(void) {
    gint width = utf8_display_width("");
    g_assert_cmpint(width, ==, 0);
}

static void test_utf8_display_width_null(void) {
    gint width = utf8_display_width(NULL);
    g_assert_cmpint(width, ==, 0);
}

// Test utf8_prefix_by_width
static void test_utf8_prefix_by_width_full(void) {
    gchar *result = utf8_prefix_by_width("Hello", 10);
    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, "Hello");
    g_free(result);
}

static void test_utf8_prefix_by_width_truncate(void) {
    gchar *result = utf8_prefix_by_width("Hello World", 5);
    g_assert_nonnull(result);
    // Should return first 5 characters worth of width
    g_assert_cmpint(utf8_display_width(result), <=, 5);
    // Verify it's a proper prefix
    g_assert_true(g_str_has_prefix("Hello World", result));
    g_free(result);
}

static void test_utf8_prefix_by_width_zero(void) {
    gchar *result = utf8_prefix_by_width("Hello", 0);
    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, "");
    g_free(result);
}

// Test utf8_suffix_by_width
static void test_utf8_suffix_by_width_full(void) {
    gchar *result = utf8_suffix_by_width("Hello", 10);
    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, "Hello");
    g_free(result);
}

static void test_utf8_suffix_by_width_truncate(void) {
    gchar *result = utf8_suffix_by_width("Hello World", 5);
    g_assert_nonnull(result);
    // Should return last 5 characters worth of width
    g_assert_cmpint(utf8_display_width(result), <=, 5);
    // Verify it's a proper suffix
    g_assert_true(g_str_has_suffix("Hello World", result));
    g_free(result);
}

// Test truncate_utf8_for_display
static void test_truncate_utf8_for_display_no_truncate(void) {
    gchar *result = truncate_utf8_for_display("Hello", 10);
    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, "Hello");
    g_free(result);
}

static void test_truncate_utf8_for_display_truncate(void) {
    gchar *result = truncate_utf8_for_display("Hello World", 8);
    g_assert_nonnull(result);
    // Should be truncated with ellipsis
    g_assert_cmpint(utf8_display_width(result), <=, 8);
    // Should contain ellipsis when truncated
    g_assert_true(strstr(result, "...") != NULL || g_utf8_strlen(result, -1) < 11);
    g_free(result);
}

static void test_truncate_utf8_for_display_null(void) {
    gchar *result = truncate_utf8_for_display(NULL, 10);
    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, "");
    g_free(result);
}

// Test truncate_utf8_middle_keep_suffix
static void test_truncate_utf8_middle_no_truncate(void) {
    gchar *result = truncate_utf8_middle_keep_suffix("Hello", 10);
    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, "Hello");
    g_free(result);
}

static void test_truncate_utf8_middle_truncate(void) {
    gchar *result = truncate_utf8_middle_keep_suffix("/very/long/path/file.txt", 15);
    g_assert_nonnull(result);
    // Should be truncated in the middle with ellipsis
    g_assert_cmpint(utf8_display_width(result), <=, 15);
    // Should preserve extension suffix when width is constrained
    g_assert_true(g_str_has_suffix(result, ".txt"));
    // Should start with the prefix
    g_assert_true(g_str_has_prefix(result, "/very"));
    g_free(result);
}

static void test_truncate_utf8_middle_null(void) {
    gchar *result = truncate_utf8_middle_keep_suffix(NULL, 10);
    g_assert_nonnull(result);
    g_assert_cmpstr(result, ==, "");
    g_free(result);
}

static void test_basename_order(void) {
    const char *paths[] = {NULL, "z/A", "a/a", "B", "x/Frame10.png", "Frame2.png", "Frame2.png.bak",
                           "0",  "é"};
    for (guint i = 0; i < G_N_ELEMENTS(paths); i++) {
        for (guint j = 0; j < G_N_ELEMENTS(paths); j++) {
            gint result = compare_path_basenames_aabb(&paths[i], &paths[j]);
            g_assert_cmpint((result > 0) - (result < 0), ==, (i > j) - (i < j));
        }
    }
    const char *aliases[][2] = {{"/tmp/A///", "A"}, {"", "."}, {"/", "///"}};
    for (guint i = 0; i < G_N_ELEMENTS(aliases); i++)
        g_assert_cmpint(compare_path_basenames_aabb(&aliases[i][0], &aliases[i][1]), ==, 0);
}

void register_text_utils_tests(void) {
    g_test_add_func("/text_utils/basename_order", test_basename_order);
    // sanitize_for_terminal tests
    g_test_add_func("/text_utils/sanitize/null", test_sanitize_for_terminal_null);
    g_test_add_func("/text_utils/sanitize/simple", test_sanitize_for_terminal_simple);
    g_test_add_func("/text_utils/sanitize/empty", test_sanitize_for_terminal_empty);
    g_test_add_func("/text_utils/sanitize/c1_controls", test_sanitize_for_terminal_replaces_c1_controls);
    g_test_add_func("/text_utils/sanitize/escape_and_utf8", test_sanitize_for_terminal_replaces_escape_and_preserves_utf8);
    g_test_add_func("/text_utils/sanitize/preserves_valid_utf8", test_sanitize_for_terminal_preserves_valid_utf8);
    g_test_add_func("/text_utils/sanitize/bidi_controls", test_sanitize_for_terminal_replaces_bidi_controls);

    // utf8_display_width tests
    g_test_add_func("/text_utils/display_width/ascii", test_utf8_display_width_ascii);
    g_test_add_func("/text_utils/display_width/empty", test_utf8_display_width_empty);
    g_test_add_func("/text_utils/display_width/null", test_utf8_display_width_null);

    // utf8_prefix_by_width tests
    g_test_add_func("/text_utils/prefix/full", test_utf8_prefix_by_width_full);
    g_test_add_func("/text_utils/prefix/truncate", test_utf8_prefix_by_width_truncate);
    g_test_add_func("/text_utils/prefix/zero", test_utf8_prefix_by_width_zero);

    // utf8_suffix_by_width tests
    g_test_add_func("/text_utils/suffix/full", test_utf8_suffix_by_width_full);
    g_test_add_func("/text_utils/suffix/truncate", test_utf8_suffix_by_width_truncate);

    // truncate_utf8_for_display tests
    g_test_add_func("/text_utils/truncate/no_truncate", test_truncate_utf8_for_display_no_truncate);
    g_test_add_func("/text_utils/truncate/truncate", test_truncate_utf8_for_display_truncate);
    g_test_add_func("/text_utils/truncate/null", test_truncate_utf8_for_display_null);

    // truncate_utf8_middle_keep_suffix tests
    g_test_add_func("/text_utils/truncate_middle/no_truncate", test_truncate_utf8_middle_no_truncate);
    g_test_add_func("/text_utils/truncate_middle/truncate", test_truncate_utf8_middle_truncate);
    g_test_add_func("/text_utils/truncate_middle/null", test_truncate_utf8_middle_null);
}
