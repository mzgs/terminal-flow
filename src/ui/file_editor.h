#ifndef TF_FILE_EDITOR_H
#define TF_FILE_EDITOR_H

#include "settings.h"
#include "sftp_client.h"
#include <cui/cui.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TF_EDITOR_LOCAL_LIMIT  = 100 * 1024 * 1024,
    TF_EDITOR_REMOTE_LIMIT = 16 * 1024 * 1024,
};

typedef enum {
    TF_EOL_LF = 0,
    TF_EOL_CRLF,
    TF_EOL_CR,
} tf_line_ending;

typedef struct tf_file_editor tf_file_editor;

tf_file_editor *tf_file_editor_create(void);
void tf_file_editor_destroy(tf_file_editor *ed);

bool tf_file_editor_is_open(const tf_file_editor *ed);
bool tf_file_editor_is_dirty(const tf_file_editor *ed);
/* Returns true if quit/close should be prevented (prompts discard if dirty or blocks while busy). */
bool tf_file_editor_prevent_close(tf_file_editor *ed);

bool tf_file_editor_open_local(tf_file_editor *ed, const char *path);
bool tf_file_editor_open_remote(tf_file_editor *ed, const tf_ssh_profile *profile,
                                tf_sftp_conn *conn, const char *remote_path);
void tf_file_editor_open_picker(tf_file_editor *ed);

/* Draw modal editor dialog when open. */
void tf_file_editor_draw(tf_file_editor *ed, cui_ctx *ui);

/* Pure helpers exposed for unit testing. */
const char *tf_editor_detect_lang(const char *path);
bool tf_editor_is_valid_text(const uint8_t *bytes, size_t len);
tf_line_ending tf_editor_detect_eol(const uint8_t *bytes, size_t len);
char *tf_editor_normalize_lf(const uint8_t *bytes, size_t len, size_t *out_len);
uint8_t *tf_editor_encode_eol(const char *lf_text, size_t len, tf_line_ending eol, size_t *out_len);
bool tf_editor_save_local_atomic(const char *path, const uint8_t *bytes, size_t len,
                                 const uint8_t *original, size_t original_len,
                                 char *err, size_t err_cap);

#endif /* TF_FILE_EDITOR_H */
