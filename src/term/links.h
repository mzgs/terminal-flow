#ifndef TF_LINKS_H
#define TF_LINKS_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    TF_LINK_NONE = 0,
    TF_LINK_URL,
    TF_LINK_FILE,
} tf_link_kind;

typedef struct {
    tf_link_kind kind;
    char target[2048];
} tf_link_target;

/* Parse a selected string or URI into an HTTP(S) URL or file path (strips :line:col, balances parens,
 * decodes file:// URIs, rejects unsafe schemes like javascript: or ftp:). */
bool tf_link_parse(const char *raw, tf_link_target *out);

/* Clean a selected filename/path (trims whitespace, surrounding quotes, and unquoted ls -F trailing '*'). */
bool tf_selected_path_clean(const char *raw, char *out, size_t out_cap);

#endif /* TF_LINKS_H */
