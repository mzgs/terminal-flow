#ifndef TF_TERM_VIEW_H
#define TF_TERM_VIEW_H

#include "font_cache.h"
#include "session_store.h"
#include "settings.h"
#include "sftp_browser.h"
#include "ssh.h"
#include <cui/cui.h>
#include <cui/cui_vterm.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct tf_pane tf_pane;

typedef enum {
    TF_PANE_READY = 0,
    TF_PANE_CONNECTING,
    TF_PANE_RECONNECTING,
    TF_PANE_CLOSED,
} tf_pane_status;

typedef struct {
    void (*on_edit_file)(void *user, tf_pane *pane, const char *path);
    void (*on_download_file)(void *user, tf_pane *pane, const char *path);
    void (*on_ssh_drop)(void *user, tf_pane *pane, const char *const *paths, int count);
    void (*on_cancel_transfer)(void *user, tf_pane *pane);
    void (*on_notify)(void *user, cui_ctx *ui, const char *msg, cui_tone tone);
} tf_pane_hooks;

struct tf_pane {
    uint64_t uid;
    cui_vterm_session *session;
    tf_tab_source_kind kind;
    char profile_id[37];
    char custom_title[256];
    char cwd[1024];
    double last_cwd_poll;
    float font_scale;

    /* SSH profile & SFTP browser (only when kind == TF_TAB_SSH) */
    tf_ssh_profile ssh_profile;
    bool has_ssh_profile;
    tf_host_key_recovery host_key_recovery;
    tf_sftp_browser *browser;

    /* Connection & protocol state */
    bool connecting;
    bool bracketed_paste;
    char decset_tail[16];
    size_t decset_tail_len;
    double reconnect_at;
    bool closed_cleanly;

    /* Per-pane right-click context menu */
    bool ctx_open;
    float ctx_x;
    float ctx_y;
    char *ctx_sel;

    /* Per-pane floating search overlay */
    bool search_open;
    bool search_focus_pending;
    char search_buf[256];
    char search_last[256];

    /* Per-pane auto-hiding status bar */
    char status_msg[256];
    double status_until;
    bool status_hovered;

    /* Transfer progress (SFTP upload/download from terminal drag-drop / selection Download) */
    bool transfer_active;
    int transfer_pct;
    char transfer_label[128];
    tf_sftp_progress *transfer_progress;
    uint64_t transfer_rev;
    bool transfer_done;
    bool transfer_ok;
    char transfer_done_msg[256];

    /* Runtime frame feedback */
    int last_cols;
    int last_rows;
    bool clicked_this_frame;
    bool focused_this_frame;
    double now_time;
};

tf_pane *tf_pane_create_local(const char *cwd, float font_scale, const char *custom_title);
tf_pane *tf_pane_create_ssh(const tf_ssh_profile *profile, const char *remote_dir, float font_scale);
void tf_pane_destroy(tf_pane *pane);

void tf_pane_configure_ssh(tf_pane *pane, const tf_ssh_profile *profile);
bool tf_pane_reconnect_ssh(tf_pane *pane);
void tf_pane_start_ssh_upload(tf_pane *pane, const char *const *local_paths, int count);
void tf_pane_start_ssh_download(tf_pane *pane, const char *remote_path);
void tf_pane_cancel_transfer(tf_pane *pane);

tf_pane_status tf_pane_get_status(const tf_pane *pane);
void tf_pane_set_status(tf_pane *pane, const char *msg, double duration_sec);
void tf_pane_show_status_bar(tf_pane *pane, double duration_sec);
const char *tf_pane_current_dir(const tf_pane *pane);

/* Session output capture (up to 500 lines, live-prompt stripped) & safe restore (strips control chars). */
bool tf_pane_capture_output(const tf_pane *pane, char ***out_lines, int *out_count);
void tf_pane_restore_output(tf_pane *pane, char *const *lines, int count, float scroll_offset);

/* Actions */
void tf_pane_focus(tf_pane *pane, cui_ctx *ui);
void tf_pane_open_find(tf_pane *pane);
void tf_pane_close_find(tf_pane *pane, cui_ctx *ui);
void tf_pane_find_next(tf_pane *pane);
void tf_pane_find_prev(tf_pane *pane);
void tf_pane_copy(tf_pane *pane, cui_ctx *ui);
void tf_pane_copy_screen(tf_pane *pane, cui_ctx *ui);
void tf_pane_paste(tf_pane *pane, cui_ctx *ui);
void tf_pane_select_all(tf_pane *pane);
void tf_pane_clear(tf_pane *pane);
void tf_pane_restart(tf_pane *pane);
void tf_pane_zoom(tf_pane *pane, float delta);
void tf_pane_reset_zoom(tf_pane *pane);
typedef struct {
    bool has_selection;
    bool can_open;
    bool can_download;
    bool can_edit;
    bool can_extract;
    bool can_run;
    bool can_search;
} tf_pane_selection_caps;

void tf_pane_selection_query(const tf_pane *pane, tf_pane_selection_caps *out);
void tf_pane_open_selection(tf_pane *pane, const tf_pane_hooks *hooks, void *hook_user);
void tf_pane_download_selection(tf_pane *pane, const tf_pane_hooks *hooks, void *hook_user);
void tf_pane_edit_selection(tf_pane *pane, const tf_pane_hooks *hooks, void *hook_user);
void tf_pane_extract_selection(tf_pane *pane);
void tf_pane_run_selection(tf_pane *pane);
void tf_pane_search_selection(tf_pane *pane);
bool tf_pane_send_quick_command(tf_pane *pane, const char *command);
void tf_pane_send_command(tf_pane *pane, const char *command);

/* Pure helpers exposed for unit tests. */
void tf_sanitize_restored_line(const char *in, char *out, size_t out_cap);

/* Draw terminal widget + floating search bar + auto-hiding status bar + context menu. */
void tf_pane_draw(tf_pane *pane, cui_ctx *ui, const app_settings *settings,
                  tf_font_cache *fonts, bool is_active_pane,
                  const tf_pane_hooks *hooks, void *hook_user);

#endif /* TF_TERM_VIEW_H */
