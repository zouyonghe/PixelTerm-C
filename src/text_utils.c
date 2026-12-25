#include "text_utils.h"

#include <string.h>

gint compare_path_basenames_aabb(gconstpointer a, gconstpointer b) {
    const gchar *path_a = *(const gchar *const *)a;
    const gchar *path_b = *(const gchar *const *)b;
    if (!path_a || !path_b) {
        return path_a ? 1 : (path_b ? -1 : 0);
    }

    // Compare basenames using an AaBb… ordering: uppercase letters first,
    // then lowercase letters of the same alphabet, while still sorting by
    // alphabetical order within each case group.
    gchar *base_a = g_path_get_basename(path_a);
    gchar *base_b = g_path_get_basename(path_b);

    const gchar *pa = base_a;
    const gchar *pb = base_b;
    while (*pa && *pb) {
        gboolean a_is_alpha = g_ascii_isalpha(*pa);
        gboolean b_is_alpha = g_ascii_isalpha(*pb);

        gint weight_a;
        gint weight_b;

        if (a_is_alpha) {
            weight_a = (g_ascii_tolower(*pa) - 'a') * 2 + (g_ascii_isupper(*pa) ? 0 : 1);
        } else {
            weight_a = 1000 + (guchar)(*pa); // Non-letters sort after letters
        }

        if (b_is_alpha) {
            weight_b = (g_ascii_tolower(*pb) - 'a') * 2 + (g_ascii_isupper(*pb) ? 0 : 1);
        } else {
            weight_b = 1000 + (guchar)(*pb);
        }

        if (weight_a != weight_b) {
            gint diff = weight_a - weight_b;
            g_free(base_a);
            g_free(base_b);
            return diff;
        }

        pa++;
        pb++;
    }

    // All compared characters matched; shorter string wins
    gint result = (gint)(*pa) - (gint)(*pb);

    g_free(base_a);
    g_free(base_b);
    return result;
}

gchar* sanitize_for_terminal(const gchar *text) {
    if (!text) {
        return g_strdup("");
    }

    gsize len = strlen(text);
    GString *safe = g_string_sized_new(len);
    const gchar *p = text;
    const gchar *end = text + len;
    while (*p) {
        gunichar ch = g_utf8_get_char_validated(p, end - p);
        if (ch == (gunichar)-1 || ch == (gunichar)-2) {
            g_string_append_c(safe, '?');
            p++;
            continue;
        }

        /* Explicit bidi formatting can disguise the displayed filename. */
        gboolean bidi_control = ch == 0x061c || ch == 0x200e || ch == 0x200f ||
                                (ch >= 0x202a && ch <= 0x202e) ||
                                (ch >= 0x2066 && ch <= 0x2069);
        if (ch < 0x20 || (ch >= 0x7f && ch <= 0x9f) || bidi_control) {
            g_string_append_c(safe, '?');
        } else {
            g_string_append_unichar(safe, ch);
        }
        p = g_utf8_next_char(p);
    }
    return g_string_free(safe, FALSE);
}

gint utf8_display_width(const gchar *text) {
    if (!text) {
        return 0;
    }

    gint width = 0;
    const gchar *p = text;
    while (*p) {
        gunichar ch = g_utf8_get_char_validated(p, -1);
        if (ch == (gunichar)-1 || ch == (gunichar)-2) {
            width++;
            p++;
            continue;
        }

        if (!g_unichar_iszerowidth(ch)) {
            width += g_unichar_iswide(ch) ? 2 : 1;
        }
        p = g_utf8_next_char(p);
    }

    return width;
}

gchar* utf8_prefix_by_width(const gchar *text, gint max_width) {
    if (!text || max_width <= 0) {
        return g_strdup("");
    }

    gint width = 0;
    const gchar *p = text;
    const gchar *end = text;
    while (*p) {
        gunichar ch = g_utf8_get_char_validated(p, -1);
        gint char_width = 1;
        const gchar *next = p + 1;
        if (ch != (gunichar)-1 && ch != (gunichar)-2) {
            if (g_unichar_iszerowidth(ch)) {
                char_width = 0;
            } else {
                char_width = g_unichar_iswide(ch) ? 2 : 1;
            }
            next = g_utf8_next_char(p);
        }
        if (width + char_width > max_width) {
            break;
        }
        width += char_width;
        end = next;
        p = next;
    }

    return g_strndup(text, end - text);
}

gchar* utf8_suffix_by_width(const gchar *text, gint max_width) {
    if (!text || max_width <= 0) {
        return g_strdup("");
    }

    const gchar *end = text + strlen(text);
    const gchar *p = end;
    const gchar *start = end;
    gint width = 0;
    while (p > text) {
        const gchar *prev = g_utf8_prev_char(p);
        gunichar ch = g_utf8_get_char_validated(prev, -1);
        gint char_width = 1;
        if (ch != (gunichar)-1 && ch != (gunichar)-2) {
            if (g_unichar_iszerowidth(ch)) {
                char_width = 0;
            } else {
                char_width = g_unichar_iswide(ch) ? 2 : 1;
            }
        }
        if (width + char_width > max_width) {
            break;
        }
        width += char_width;
        start = prev;
        p = prev;
    }

    return g_strndup(start, end - start);
}

gchar* truncate_utf8_for_display(const gchar *text, gint max_width) {
    if (!text || max_width <= 0) {
        return g_strdup("");
    }

    gint width = utf8_display_width(text);
    if (width <= max_width) {
        return g_strdup(text);
    }

    if (max_width <= 3) {
        gchar *dots = g_malloc((gsize)max_width + 1);
        memset(dots, '.', (gsize)max_width);
        dots[max_width] = '\0';
        return dots;
    }

    gint target_width = max_width - 3;
    gint current_width = 0;
    const gchar *p = text;
    const gchar *end = text;
    while (*p) {
        gunichar ch = g_utf8_get_char_validated(p, -1);
        gint char_width = 1;
        const gchar *next = p + 1;
        if (ch != (gunichar)-1 && ch != (gunichar)-2) {
            if (g_unichar_iszerowidth(ch)) {
                char_width = 0;
            } else {
                char_width = g_unichar_iswide(ch) ? 2 : 1;
            }
            next = g_utf8_next_char(p);
        }
        if (current_width + char_width > target_width) {
            break;
        }
        current_width += char_width;
        end = next;
        p = next;
    }

    gchar *prefix = g_strndup(text, end - text);
    gchar *result = g_strdup_printf("%s...", prefix);
    g_free(prefix);
    return result;
}

gchar* truncate_utf8_middle_keep_suffix(const gchar *text, gint max_width) {
    if (!text || max_width <= 0) {
        return g_strdup("");
    }

    gint width = utf8_display_width(text);
    if (width <= max_width) {
        return g_strdup(text);
    }

    if (max_width <= 3) {
        return truncate_utf8_for_display(text, max_width);
    }

    const gchar *ext = strrchr(text, '.');
    gint ext_width = 0;
    if (ext && ext != text && *(ext + 1) != '\0') {
        ext_width = utf8_display_width(ext);
    }

    gint suffix_width = max_width / 3;
    if (suffix_width < ext_width) {
        suffix_width = ext_width;
    }
    gint max_suffix = max_width - 4;
    if (max_suffix < 1) {
        max_suffix = 1;
    }
    if (suffix_width > max_suffix) {
        suffix_width = max_suffix;
    }
    gint prefix_width = max_width - 3 - suffix_width;
    if (prefix_width < 1) {
        prefix_width = 1;
        suffix_width = max_width - 4;
        if (suffix_width < ext_width && ext_width <= max_width - 3) {
            prefix_width = max_width - 3 - ext_width;
            if (prefix_width < 0) {
                prefix_width = 0;
            }
            suffix_width = max_width - 3 - prefix_width;
        }
    }

    if (prefix_width <= 0) {
        return truncate_utf8_for_display(text, max_width);
    }

    gchar *prefix = utf8_prefix_by_width(text, prefix_width);
    gchar *suffix = utf8_suffix_by_width(text, suffix_width);
    gchar *result = g_strdup_printf("%s...%s", prefix, suffix);
    g_free(prefix);
    g_free(suffix);
    return result;
}
