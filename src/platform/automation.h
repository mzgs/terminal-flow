#ifndef TF_AUTOMATION_H
#define TF_AUTOMATION_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    TF_AUTO_ACTIVATE = 0,
    TF_AUTO_NEW_TERMINAL,
} tf_auto_kind;

typedef struct {
    tf_auto_kind kind;
    char cwd[1024];
    char title[256];
    char command[2048];
} tf_auto_request;

/* Strictly validates & parses a terminalflow:// URL. */
bool tf_automation_parse(const char *url, tf_auto_request *out, char *err, size_t err_cap);

#endif /* TF_AUTOMATION_H */
