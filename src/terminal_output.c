#include "terminal_output.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __linux__
#include <stdio_ext.h>
#endif

/* The main input/output owner services this queue; render workers never use it. */
static GQueue pending_output = G_QUEUE_INIT;
typedef struct {
    GString *bytes;
    gboolean replay_safe;
    int endpoint_fd;
} PendingOutput;
static gboolean cleanup_registered = FALSE;
static gint64 next_cleanup_retry_us = 0;
static gint64 next_detached_retry_us = 0;
static FILE *session_stdout;
static FILE *session_stream;
static const TerminalSink *endpoint;
static GString *frame;
static gboolean frame_failed;
static int session_fd = -1;
static int detached_fd = -1;
static guint detached_pending;
static gboolean detached_needs_restore;
static int detached_flags;
typedef struct { int fd, flags; } RetiredFlags;
static GQueue retired_flags = G_QUEUE_INIT;
static gboolean session_write_failed;
static int session_original_flags;
static gboolean session_needs_restore;
static gboolean session_pending_write;
static gboolean recovery_pending;
static GString *pending_chunk;
static gboolean chunk_failed;
static gsize pending_chunk_offset;
static gint64 pending_chunk_progress_us;
static int restore_fd = -1;
static int restore_flags;
static int (*fcntl_hook)(int, int, int);

static void terminal_output_release_detached_fd(void) {
    if (detached_fd >= 0 && !detached_pending && !detached_needs_restore) {
        close(detached_fd);
        detached_fd = -1;
        next_detached_retry_us = 0;
    }
}

static void terminal_output_free_pending(PendingOutput *pending) {
    if (detached_fd >= 0 && pending->endpoint_fd == detached_fd) detached_pending--;
    g_string_free(pending->bytes, TRUE);
    g_free(pending);
    terminal_output_release_detached_fd();
}

void terminal_output_set_fcntl_for_test(int (*hook)(int, int, int)) {
    fcntl_hook = hook;
}

static int output_fcntl(int fd, int operation, int flags) {
    return fcntl_hook ? fcntl_hook(fd, operation, flags) : fcntl(fd, operation, flags);
}

static void terminal_output_retry_detached_flags(void) {
    if (detached_needs_restore && output_fcntl(detached_fd, F_SETFL, detached_flags) == 0)
        detached_needs_restore = FALSE;
    terminal_output_release_detached_fd();
    for (GList *link = retired_flags.head; link;) {
        GList *next = link->next;
        RetiredFlags *pending = link->data;
        if (output_fcntl(pending->fd, F_SETFL, pending->flags) == 0) {
            close(pending->fd);
            g_queue_delete_link(&retired_flags, link);
            g_free(pending);
        }
        link = next;
    }
}

static gboolean restore_descriptor_flags(void) {
    if (restore_fd < 0) return TRUE;
    if (output_fcntl(restore_fd, F_SETFL, restore_flags) < 0) return FALSE;
    restore_fd = -1;
    return TRUE;
}

static gboolean restore_descriptor(int fd, int flags) {
    restore_fd = fd;
    restore_flags = flags;
    return restore_descriptor_flags();
}

gboolean terminal_output_retry_descriptor_restore(void) {
    return restore_descriptor_flags();
}

ssize_t terminal_output_descriptor_write(int fd, const char *bytes, gsize length, gboolean *attempted) {
    return terminal_output_descriptor_write_until(fd, bytes, length, attempted, 0);
}

ssize_t terminal_output_descriptor_write_until(int fd, const char *bytes, gsize length,
                                               gboolean *attempted, gint64 deadline_us) {
    if (!restore_descriptor_flags()) return -1;
    gboolean session_scope = session_stream && fd == session_fd && !session_pending_write;
    int flags = session_scope ? 0 : output_fcntl(fd, F_GETFL, 0);
    gboolean changed = !session_scope && flags >= 0 && !(flags & O_NONBLOCK);
    if (!session_scope && (flags < 0 || (changed && output_fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0))) return -1;
    gsize written = 0;
    /* SSH and terminal graphics consumers can pause longer than one render tick. */
    const gint64 idle_timeout_us = 2 * G_TIME_SPAN_SECOND;
    gint64 deadline = g_get_monotonic_time() + idle_timeout_us;
    if (deadline_us > 0) deadline = MIN(deadline, deadline_us);
    while (written < length) {
        if (g_get_monotonic_time() >= deadline) {
            errno = EAGAIN;
            break;
        }
        if (attempted) *attempted = TRUE;
        ssize_t count = write(fd, bytes + written, length - written);
        if (count > 0) {
            written += (gsize)count;
            deadline = g_get_monotonic_time() + idle_timeout_us;
            if (deadline_us > 0) deadline = MIN(deadline, deadline_us);
        } else if (count < 0 && errno == EINTR) {
            /* Interrupted writes still share the no-progress deadline. */
        } else if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            gint64 remaining = deadline - g_get_monotonic_time();
            if (remaining <= 0) break;
            struct pollfd output = {.fd = fd, .events = POLLOUT};
            if (poll(&output, 1, (int)((remaining + 999) / 1000)) < 0 && errno != EINTR) break;
        } else break;
        if (g_get_monotonic_time() >= deadline) break;
    }
    /* Preserve exact progress even when restoring flags needs a later retry. */
    int write_errno = errno;
    if (changed) restore_descriptor(fd, flags);
    errno = write_errno;
    return written || !length ? (ssize_t)written : -1;
}

#ifdef __APPLE__
static int terminal_output_session_write(void *data, const char *bytes, int length) {
    (void)data;
    if (session_write_failed) return -1;
    ssize_t written = terminal_output_descriptor_write(session_fd, bytes, (gsize)length, NULL);
    if (written != length || restore_fd >= 0) session_write_failed = TRUE;
    return (int)written;
}
#else
static ssize_t terminal_output_session_write(void *data, const char *bytes, size_t length) {
    (void)data;
    if (session_write_failed) return 0;
    ssize_t written = terminal_output_descriptor_write(session_fd, bytes, length, NULL);
    if (written < 0 || (gsize)written != length || restore_fd >= 0) session_write_failed = TRUE;
    return written < 0 ? 0 : written;
}
#endif

gboolean terminal_output_begin_session(void) {
    if (session_stream) return FALSE;
    if (endpoint)
        return TRUE;
    if (fileno(stdout) < 0) return TRUE;
    if (!terminal_output_flush()) return FALSE;
    session_fd = fcntl(fileno(stdout), F_DUPFD_CLOEXEC, 0);
    if (session_fd < 0) return FALSE;
    session_original_flags = output_fcntl(session_fd, F_GETFL, 0);
    if (session_original_flags < 0 ||
        (!(session_original_flags & O_NONBLOCK) &&
         output_fcntl(session_fd, F_SETFL, session_original_flags | O_NONBLOCK) < 0)) {
        close(session_fd);
        session_fd = -1;
        return FALSE;
    }
    session_needs_restore = !(session_original_flags & O_NONBLOCK);
#ifdef __APPLE__
    FILE *stream = funopen(NULL, NULL, terminal_output_session_write, NULL, NULL);
#else
    cookie_io_functions_t hooks = {.write = terminal_output_session_write};
    FILE *stream = fopencookie(NULL, "w", hooks);
#endif
    if (!stream) {
        if (session_needs_restore) output_fcntl(session_fd, F_SETFL, session_original_flags);
        close(session_fd);
        session_fd = -1;
        session_needs_restore = FALSE;
        return FALSE;
    }
    session_stdout = stdout;
    session_stream = stream;
    session_write_failed = FALSE;
    stdout = stream;
    return TRUE;
}

static void terminal_output_detach_session_fd(void) {
    guint pending_count = 0;
    for (GList *link = pending_output.head; link; link = link->next) {
        PendingOutput *pending = link->data;
        if (pending->endpoint_fd == session_fd) pending_count++;
    }
    if (!pending_count && restore_fd != session_fd) {
        close(session_fd);
    } else {
        /* Keep at most one retired endpoint; a newer failed teardown supersedes it. */
        if (detached_fd >= 0) {
            for (GList *link = pending_output.head; link;) {
                GList *next = link->next;
                PendingOutput *pending = link->data;
                if (pending->endpoint_fd == detached_fd && detached_fd >= 0) {
                    g_queue_delete_link(&pending_output, link);
                    terminal_output_free_pending(pending);
                }
                link = next;
            }
            if (detached_needs_restore) {
                RetiredFlags *pending = g_new(RetiredFlags, 1);
                *pending = (RetiredFlags){detached_fd, detached_flags};
                g_queue_push_tail(&retired_flags, pending);
                detached_needs_restore = FALSE;
            }
        }
        detached_fd = session_fd;
        detached_pending = pending_count;
        if (restore_fd == session_fd) {
            detached_flags = restore_flags;
            detached_needs_restore = TRUE;
            restore_fd = -1;
        }
        next_detached_retry_us = 0;
    }
    session_fd = -1;
}

gboolean terminal_output_end_session(void) {
    if (!session_stream) return TRUE;
    stdout = session_stream;
    gboolean success = terminal_output_flush();
    if (pending_chunk) {
        g_string_free(pending_chunk, TRUE);
        pending_chunk = NULL;
        chunk_failed = TRUE;
        terminal_output_defer_recovery();
    }
    terminal_output_discard();
    /* Purge state belongs to the closing stream, not the restored stdout. */
    recovery_pending = FALSE;
    next_cleanup_retry_us = 0;
    stdout = session_stdout;
    if (session_needs_restore) {
        if (!restore_descriptor(session_fd, session_original_flags)) success = FALSE;
        session_needs_restore = FALSE;
    }
    if (fclose(session_stream) != 0) success = FALSE;
    session_stdout = session_stream = NULL;
    terminal_output_detach_session_fd();
    return success;
}

static gssize stdout_sink_write(gpointer data, const char *bytes, gsize length);

void terminal_output_set_sink(const TerminalSink *sink) {
    g_return_if_fail(!session_stream);
    g_return_if_fail(!sink || (sink->write && sink->write != stdout_sink_write));
    if (frame)
        g_string_free(frame, TRUE);
    frame = sink ? g_string_new(NULL) : NULL;
    endpoint = sink;
    frame_failed = FALSE;
}

static gssize append_stdout(gpointer data, const char *bytes, gsize length) {
    /* A short stdio write can leave an unknown prefix buffered. Never retry it. */
    return fwrite(bytes, 1, length, data) == length ? (gssize)length : -1;
}

gboolean terminal_output_append(const char *bytes, gsize length) {
    if (frame_failed)
        return FALSE;
    TerminalSink sink = frame ? terminal_sink_gstring(frame)
                              : (TerminalSink){.data = stdout, .write = append_stdout};
    frame_failed = !terminal_sink_write(&sink, bytes, length);
    return !frame_failed;
}

void terminal_output_putc(char byte) {
    terminal_output_append(&byte, 1);
}

void terminal_output_printf(const char *format, ...) {
    if (frame_failed)
        return;
    char local[256];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(local, sizeof(local), format, args);
    va_end(args);
    if (length < 0) {
        frame_failed = TRUE;
    } else if ((gsize)length < sizeof(local)) {
        terminal_output_append(local, length);
    } else {
        char *text = g_malloc((gsize)length + 1);
        va_start(args, format);
        if (vsnprintf(text, (gsize)length + 1, format, args) == length)
            terminal_output_append(text, length);
        else
            frame_failed = TRUE;
        va_end(args);
        g_free(text);
    }
}

gboolean terminal_output_flush_frame(void) {
    if (frame_failed)
        return FALSE;
    if (!endpoint) {
        frame_failed = fflush(stdout) != 0 || ferror(stdout);
        return !frame_failed;
    }
    frame_failed =
        !terminal_sink_write(endpoint, frame->str, frame->len) || !terminal_sink_flush(endpoint);
    g_string_truncate(frame, 0);
    return !frame_failed;
}

/* Bound kernel writes without changing descriptor flags between submissions. */
static gboolean terminal_output_submit(const char *bytes, gsize length, gboolean *attempted) {
    if (attempted) *attempted = FALSE;
    if (!restore_descriptor_flags()) return FALSE;
    if (endpoint) {
        if (!terminal_output_flush_frame())
            return FALSE;
        if (!length)
            return TRUE;
        if (attempted)
            *attempted = TRUE;
        return terminal_sink_write(endpoint, bytes, length) && terminal_sink_flush(endpoint);
    }
    if (stdout == session_stream) {
        /* Keep buffered UI text first, then submit the whole frame in one flag scope. */
        if (fflush(stdout) || ferror(stdout) || session_write_failed)
            return FALSE;
        if (!length)
            return TRUE;
        ssize_t count = terminal_output_descriptor_write(session_fd, bytes, length, attempted);
        return count >= 0 && (gsize)count == length && restore_fd < 0;
    }
    int fd = fileno(stdout);
    int flags = fd >= 0 ? output_fcntl(fd, F_GETFL, 0) : -1;
    gboolean changed = flags >= 0 && !(flags & O_NONBLOCK);
    if (fd >= 0 && (flags < 0 || (changed && output_fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)))
        return FALSE;
    gsize written = 0;
    int flushed = fflush(stdout);
    if (flushed == 0 && !ferror(stdout)) {
        if (fd < 0) {
            if (attempted) *attempted = length > 0;
            written = length ? fwrite(bytes, 1, length, stdout) : 0;
            flushed = fflush(stdout);
        } else {
            ssize_t count = terminal_output_descriptor_write(fd, bytes, length, attempted);
            if (count > 0) written = (gsize)count;
            if (count < 0) flushed = -1;
        }
    }
    gboolean success = written == length && flushed == 0 && !ferror(stdout);
    if (changed && !restore_descriptor(fd, flags)) success = FALSE;
    return success;
}

static gboolean terminal_output_pending_uses_stdout(const PendingOutput *pending) {
    return pending->endpoint_fd < 0 ||
        (pending->endpoint_fd == session_fd && stdout == session_stream);
}

static gboolean terminal_output_submit_pending(const PendingOutput *pending, gboolean *attempted,
                                               gint64 deadline_us) {
    const GString *command = pending->bytes;
    if (terminal_output_pending_uses_stdout(pending)) {
        session_pending_write = pending->endpoint_fd == session_fd && stdout == session_stream;
        gboolean success = terminal_output_submit(command->str, command->len, attempted);
        session_pending_write = FALSE;
        return success;
    }
    int fd = pending->endpoint_fd;
    if (detached_needs_restore && fd == detached_fd) return FALSE;
    ssize_t count = terminal_output_descriptor_write_until(fd, command->str, command->len, attempted,
                                                           deadline_us);
    gboolean restored = restore_fd != fd;
    if (!restored && fd == detached_fd) {
        detached_flags = restore_flags;
        detached_needs_restore = TRUE;
        restore_fd = -1;
    }
    /* Exact delivery does not need replay just because detached flags need retry. */
    return count >= 0 && (gsize)count == command->len;
}

void terminal_output_discard(void) {
    frame_failed = FALSE;
    if (endpoint) {
        g_string_truncate(frame, 0);
        return;
    }
    if (stdout == session_stream) session_write_failed = FALSE;
#ifdef __linux__
    __fpurge(stdout);
#else
    fpurge(stdout);
#endif
    clearerr(stdout);
}

gboolean terminal_output_recover(void) {
    terminal_output_discard();
    terminal_output_defer_recovery();
    gboolean recovered = terminal_output_flush();
    return recovered;
}

gboolean terminal_output_ready(gint64 now_us) {
    if (now_us < next_cleanup_retry_us) return FALSE;
    return terminal_output_flush();
}

gint64 terminal_output_retry_deadline_us(void) {
    gint64 deadline = next_cleanup_retry_us ? next_cleanup_retry_us : G_MAXINT64;
    if (detached_fd >= 0 || !g_queue_is_empty(&retired_flags))
        deadline = MIN(deadline, next_detached_retry_us);
    return deadline;
}

gboolean terminal_output_chunk_pending(void) {
    return pending_chunk != NULL;
}

gint64 terminal_output_chunk_progress_us(void) {
    return pending_chunk_progress_us;
}

gboolean terminal_output_take_chunk_error(void) {
    gboolean failed = chunk_failed;
    chunk_failed = FALSE;
    return failed;
}

gboolean terminal_output_write_chunk(const char *bytes, gsize length) {
    if (!bytes || length > 8192 || !terminal_output_flush()) return FALSE;
    pending_chunk = g_string_new_len(bytes, length);
    pending_chunk_offset = 0;
    pending_chunk_progress_us = g_get_monotonic_time();
    /* The next ready/flush owns transmission, never the caller's buffer. */
    return TRUE;
}

static gboolean terminal_output_drain_chunk(void) {
    if (!pending_chunk) return TRUE;
    int fd = endpoint ? -1 : (stdout == session_stream ? session_fd : fileno(stdout));
    if (fd < 0) {
        if (!terminal_output_submit(pending_chunk->str + pending_chunk_offset,
                                   pending_chunk->len - pending_chunk_offset, NULL))
            goto failed;
        pending_chunk_offset = pending_chunk->len;
    } else {
        errno = 0;
        session_pending_write = stdout == session_stream && fd == session_fd;
        ssize_t count = terminal_output_descriptor_write_until(fd,
            pending_chunk->str + pending_chunk_offset,
            pending_chunk->len - pending_chunk_offset, NULL,
            g_get_monotonic_time() + 2000);
        session_pending_write = FALSE;
        if (count > 0) {
            pending_chunk_offset += (gsize)count;
            pending_chunk_progress_us = g_get_monotonic_time();
        } else if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            goto failed;
        }
    }
    if (pending_chunk_offset < pending_chunk->len) {
        if (g_get_monotonic_time() - pending_chunk_progress_us >= 2 * G_TIME_SPAN_SECOND)
            goto failed;
        return FALSE;
    }
    g_string_free(pending_chunk, TRUE);
    pending_chunk = NULL;
    return TRUE;
failed:
    chunk_failed = TRUE;
    g_string_free(pending_chunk, TRUE);
    pending_chunk = NULL;
    terminal_output_defer_recovery();
    next_cleanup_retry_us = g_get_monotonic_time() + 100000;
    return FALSE;
}

static gboolean terminal_output_drain_pending(gboolean detached_only, gint64 deadline_us) {
    for (GList *link = pending_output.head; link;) {
        PendingOutput *pending = link->data;
        GList *next = link->next;
        gboolean uses_stdout = terminal_output_pending_uses_stdout(pending);
        if (detached_only == uses_stdout) {
            link = next;
            continue;
        }
        if (detached_only && g_get_monotonic_time() >= deadline_us) return FALSE;
        gboolean attempted = FALSE;
        if (!terminal_output_submit_pending(pending, &attempted, deadline_us)) {
            if (uses_stdout) {
                terminal_output_discard();
                recovery_pending = TRUE;
            }
            /* Delivery may have succeeded: repeating d=I could delete a reused ID. */
            if (attempted && !pending->replay_safe) {
                g_string_assign(pending->bytes, "\033\\");
                pending->replay_safe = TRUE;
            }
            if (detached_only) next_detached_retry_us = g_get_monotonic_time() + 100000;
            else next_cleanup_retry_us = g_get_monotonic_time() + 100000;
            return FALSE;
        }
        g_queue_delete_link(&pending_output, link);
        terminal_output_free_pending(pending);
        link = next;
    }
    return TRUE;
}

gboolean terminal_output_flush(void) {
    /* Old endpoints must not wait for unrelated stdout output or failures. */
    gint64 now_us = g_get_monotonic_time();
    if ((detached_fd >= 0 || !g_queue_is_empty(&retired_flags)) && now_us >= next_detached_retry_us) {
        terminal_output_retry_detached_flags();
        if (detached_fd >= 0) {
            terminal_output_drain_pending(TRUE, now_us + 2000);
        }
        if (detached_fd >= 0 || !g_queue_is_empty(&retired_flags)) next_detached_retry_us = now_us + 100000;
    }
    if (!terminal_output_drain_chunk()) return FALSE;
    if (recovery_pending) terminal_output_discard();
    /* Check buffered UI bytes before clearing errors or submitting queued controls. */
    if (frame_failed || (!endpoint && ferror(stdout)) || !terminal_output_submit(NULL, 0, NULL)) {
        terminal_output_discard();
        terminal_output_defer_recovery();
        next_cleanup_retry_us = g_get_monotonic_time() + 100000;
        return FALSE;
    }
    if (!terminal_output_drain_pending(FALSE, 0)) return FALSE;
    next_cleanup_retry_us = 0;
    recovery_pending = FALSE;
    return TRUE;
}

static void terminal_output_cleanup_at_exit(void) {
    if (pending_chunk) {
        g_string_free(pending_chunk, TRUE);
        pending_chunk = NULL;
        terminal_output_defer_recovery();
    }
    next_detached_retry_us = 0;
    if (!terminal_output_flush()) {
        /* A sticky/buffered frame error must not consume the final restore attempt. */
        terminal_output_flush();
    }
    terminal_output_retry_detached_flags();
    /* Process exit is the last retry opportunity, even if the terminal is gone. */
    while (!g_queue_is_empty(&pending_output)) {
        PendingOutput *pending = g_queue_pop_head(&pending_output);
        /* A blocked head must not starve later independently ST-framed restores.
         * Already-attempted ambiguous releases have become ST-only above. */
        gboolean uses_stdout = terminal_output_pending_uses_stdout(pending);
        if (uses_stdout) terminal_output_discard();
        if (!terminal_output_submit_pending(pending, NULL, g_get_monotonic_time() + 2000) && uses_stdout)
            terminal_output_discard();
        terminal_output_free_pending(pending);
    }
    terminal_output_retry_detached_flags();
}

static void terminal_output_queue(GString *command, gboolean replay_safe) {
    if (!cleanup_registered) {
        cleanup_registered = atexit(terminal_output_cleanup_at_exit) == 0;
    }
    PendingOutput *pending = g_new0(PendingOutput, 1);
    pending->bytes = command;
    pending->replay_safe = replay_safe;
    pending->endpoint_fd = session_fd;
    g_queue_push_tail(&pending_output, pending);
}

void terminal_output_defer(const char *controls, TerminalOutputPolicy policy) {
    GString *command = g_string_new("\033\\");
    g_string_append(command, controls);
    for (GList *link = pending_output.head; link; link = link->next) {
        PendingOutput *pending = link->data;
        if (policy == TERMINAL_OUTPUT_RESTORE && pending->replay_safe &&
            pending->endpoint_fd == session_fd &&
            g_strcmp0(pending->bytes->str, command->str) == 0) {
            g_string_free(command, TRUE);
            return;
        }
    }
    terminal_output_queue(command, policy == TERMINAL_OUTPUT_RESTORE);
}

void terminal_output_defer_recovery(void) {
    recovery_pending = TRUE;
    PendingOutput *tail = g_queue_peek_tail(&pending_output);
    if (tail && tail->endpoint_fd == session_fd &&
        tail->bytes->len == 2 && memcmp(tail->bytes->str, "\033\\", 2) == 0) return;
    terminal_output_queue(g_string_new("\033\\"), TRUE);
}

static gssize stdout_sink_write(gpointer data, const char *bytes, gsize length) {
    (void)data;
    if (!terminal_output_flush())
        return -1;
    if (!endpoint)
        clearerr(stdout);
    if (terminal_output_submit(bytes, length, NULL))
        return (gssize)length;
    terminal_output_recover();
    return -1;
}

gboolean terminal_output_write(const char *bytes, gsize length) {
    TerminalSink sink = terminal_sink_stdout();
    return length ? terminal_sink_write(&sink, bytes, length) : terminal_sink_flush(&sink);
}

static gboolean stdout_sink_flush(gpointer data) {
    (void)data;
    return terminal_output_flush();
}

TerminalSink terminal_sink_stdout(void) {
    return (TerminalSink){.write = stdout_sink_write, .flush = stdout_sink_flush};
}

static gssize gstring_sink_write(gpointer data, const char *bytes, gsize length) {
    g_string_append_len(data, bytes, (gssize)length);
    return (gssize)length;
}

TerminalSink terminal_sink_gstring(GString *buffer) {
    if (!buffer)
        return (TerminalSink){0};
    return (TerminalSink){.data = buffer, .write = gstring_sink_write};
}

gboolean terminal_sink_write(const TerminalSink *sink, const char *bytes, gsize length) {
    if (!sink || !sink->write || (!bytes && length) || length > G_MAXSSIZE)
        return FALSE;
    while (length) {
        gssize count = sink->write(sink->data, bytes, length);
        if (count <= 0 || (gsize)count > length)
            return FALSE;
        bytes += count;
        length -= (gsize)count;
    }
    return TRUE;
}

gboolean terminal_sink_flush(const TerminalSink *sink) {
    return sink && sink->write && (!sink->flush || sink->flush(sink->data));
}
