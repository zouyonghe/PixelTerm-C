#ifndef PROCESS_ENV_H
#define PROCESS_ENV_H

#include "common.h"

const gchar *pixelterm_getenv(const gchar *name);

static inline gboolean pixelterm_is_ssh(void) {
    return pixelterm_getenv("SSH_CONNECTION") || pixelterm_getenv("SSH_CLIENT") ||
           pixelterm_getenv("SSH_TTY");
}

void pixelterm_env_set_for_test(const gchar *name, const gchar *value);
void pixelterm_env_unset_for_test(const gchar *name);
void pixelterm_env_reset_for_test(void);

#endif
