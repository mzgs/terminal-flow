#ifndef TF_SFTP_CLIENT_H
#define TF_SFTP_CLIENT_H

#include "settings.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TF_SFTP_CHUNK_SIZE = 32768,
    TF_SFTP_MAX_PACKET = 1024 * 1024,
    TF_SFTP_MAX_ENTRIES = 100000,
    TF_SFTP_MAX_DEPTH = 64,
};

typedef struct {
    char name[256];
    uint64_t size;
    uint32_t permissions;
    uint32_t modified; /* Unix seconds (0 = unavailable) */
} tf_sftp_entry;

typedef struct {
    char directory[1024]; /* resolved REALPATH */
    tf_sftp_entry *entries;
    int count;
} tf_sftp_listing;

typedef struct tf_sftp_progress tf_sftp_progress;
typedef struct tf_sftp_conn tf_sftp_conn;

/* Entry helpers & formatting */
bool tf_sftp_entry_is_dir(const tf_sftp_entry *e);
bool tf_sftp_entry_is_symlink(const tf_sftp_entry *e);
bool tf_sftp_entry_is_regular(const tf_sftp_entry *e);
void tf_sftp_format_perms(uint32_t mode, char out[11]);
void tf_sftp_format_size(uint64_t bytes, char out[32]);
void tf_sftp_format_utc(uint32_t unix_sec, char out[32]);

/* Strict path helpers (rejects empty, ".", "..", '/', '\0'; requires '/' parent). */
bool tf_sftp_child_path(const char *parent, const char *name, char *out, size_t out_cap);
bool tf_sftp_parent_path(const char *path, char *out, size_t out_cap);

/* Coalesced transfer progress (thread-safe). */
tf_sftp_progress *tf_sftp_progress_create(void);
void tf_sftp_progress_destroy(tf_sftp_progress *p);
void tf_sftp_progress_update(tf_sftp_progress *p, const char *label, uint64_t done, uint64_t total);
bool tf_sftp_progress_read(tf_sftp_progress *p, char *label_out, size_t label_cap,
                           int *pct_out, uint64_t *done_out, uint64_t *total_out);

/* Connection lifecycle (thread-safe; cancel/close kills child immediately without blocking I/O). */
tf_sftp_conn *tf_sftp_conn_create(const tf_ssh_profile *profile);
/* Browser and editor each own a share. Last owner cancels outstanding work. */
tf_sftp_conn *tf_sftp_conn_share(tf_sftp_conn *conn);
/* Register before spawning. Queued workers keep the connection alive through completion. */
void tf_sftp_conn_worker_begin(tf_sftp_conn *conn);
void tf_sftp_conn_worker_end(tf_sftp_conn *conn);
void tf_sftp_conn_configure(tf_sftp_conn *conn, const tf_ssh_profile *profile);
void tf_sftp_conn_cancel(tf_sftp_conn *conn); /* kills current process; next op reconnects */
void tf_sftp_conn_destroy(tf_sftp_conn *conn);

/* Listing memory cleanup */
void tf_sftp_listing_free(tf_sftp_listing *listing);

/* SFTP operations (blocking — call on background worker thread). */
bool tf_sftp_list(tf_sftp_conn *conn, const char *path, tf_sftp_listing *out, char *err, size_t err_cap);
bool tf_sftp_create(tf_sftp_conn *conn, const char *path, bool is_dir, char *err, size_t err_cap);
bool tf_sftp_rename(tf_sftp_conn *conn, const char *old_path, const char *new_path, char *err, size_t err_cap);
bool tf_sftp_delete(tf_sftp_conn *conn, const char *path, char *err, size_t err_cap);

/* Read regular file up to max_bytes (caller frees *out_bytes). */
bool tf_sftp_read_file(tf_sftp_conn *conn, const char *path, size_t max_bytes,
                       uint8_t **out_bytes, size_t *out_len, uint32_t *out_perms,
                       char *err, size_t err_cap);

/* Atomic remote file save: verifies remote bytes still match original, writes sibling temp + FSETSTAT + posix-rename. */
bool tf_sftp_save_file(tf_sftp_conn *conn, const char *path,
                       const uint8_t *bytes, size_t len,
                       const uint8_t *original, size_t original_len,
                       size_t max_bytes, char *err, size_t err_cap);

/* Recursive upload of local file/directory paths into remote_dir. */
bool tf_sftp_upload(tf_sftp_conn *conn, const char *remote_dir,
                    const char *const *local_paths, int path_count,
                    tf_sftp_progress *progress, char *err, size_t err_cap);

/* Staged download of remote file or directory to local_dest. */
bool tf_sftp_download_to(tf_sftp_conn *conn, const char *remote_path, const char *local_dest,
                         tf_sftp_progress *progress, char *err, size_t err_cap);

#endif /* TF_SFTP_CLIENT_H */
