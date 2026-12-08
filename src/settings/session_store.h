#ifndef TF_SESSION_STORE_H
#define TF_SESSION_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TF_SESSION_VERSION = 1,
    TF_SESSION_MAX_OUTPUT_LINES = 500,
};

#define TF_FONT_SCALE_MIN 0.5f
#define TF_FONT_SCALE_MAX 2.5f
#define TF_BROWSER_WIDTH_DEFAULT 20.0f
#define TF_BROWSER_WIDTH_MIN 15.0f
#define TF_BROWSER_WIDTH_MAX 40.0f

typedef enum {
    TF_TAB_LOCAL = 0,
    TF_TAB_SSH,
} tf_tab_source_kind;

typedef struct {
    char id[37];
    tf_tab_source_kind kind;
    char directory[1024];  /* local CWD or remote SSH directory */
    char profile_id[37];   /* valid UUID when kind == TF_TAB_SSH */
    char **output;         /* local restored output lines (up to 500; empty for SSH) */
    int output_count;
    float font_scale;      /* 0.5..=2.5, default 1.0 */
    float scroll_offset;   /* >= 0.0 */
    float browser_width;   /* rem, 15.0..=40.0, default 20.0 */
} tf_tab_snapshot;

typedef struct {
    uint32_t version;
    char active_tab[37];
    tf_tab_snapshot *tabs;
    int tab_count;
    int tab_cap;
} tf_session_snapshot;

typedef struct tf_session_store tf_session_store;

void tf_session_snapshot_init(tf_session_snapshot *snap);
void tf_session_snapshot_free(tf_session_snapshot *snap);
bool tf_session_snapshot_add_tab(tf_session_snapshot *snap, const tf_tab_snapshot *tab);
/* Normalizes/validates snapshot in place (clamps numbers, truncates output to last 500, clears SSH output, checks unique UUIDs). */
bool tf_session_snapshot_validate(tf_session_snapshot *snap, char *err, size_t err_cap);

/* Load terminal-session.json from explicit path. Missing file -> returns false with had_error=false. */
bool tf_session_snapshot_load(const char *path, tf_session_snapshot *out,
                              bool *had_error, char *err, size_t err_cap);
bool tf_session_snapshot_write(const char *path, const tf_session_snapshot *snap);

/* Thread-safe monotonic revision store (prevents out-of-order async saves from clobbering newer state). */
tf_session_store *tf_session_store_create(const char *session_path);
void tf_session_store_destroy(tf_session_store *store);
uint64_t tf_session_store_next_revision(tf_session_store *store);
/* Saves only if revision > last written revision. Returns true if saved or skipped as stale, false on I/O error. */
bool tf_session_store_save(tf_session_store *store, uint64_t revision, const tf_session_snapshot *snap);

#endif /* TF_SESSION_STORE_H */
