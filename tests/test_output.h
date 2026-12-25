#ifndef TEST_OUTPUT_H
#define TEST_OUTPUT_H

#include "terminal_output.h"

static inline gchar *capture_output(void (*draw)(gpointer), gpointer user_data) {
    GString *output = g_string_new(NULL);
    TerminalSink sink = terminal_sink_gstring(output);
    terminal_output_set_sink(&sink);
    draw(user_data);
    g_assert_true(terminal_output_flush_frame());
    terminal_output_set_sink(NULL);
    return g_string_free(output, FALSE);
}

#endif
