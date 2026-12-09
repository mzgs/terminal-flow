#ifndef TF_WORKSPACE_H
#define TF_WORKSPACE_H

#include "app_chrome.h"
#include "font_cache.h"
#include "session_store.h"
#include "ssh_icons.h"
#include "term_view.h"
#include <cui/cui.h>
#include <stdbool.h>
#include <stdint.h>

enum { TF_MAX_PANES_PER_TAB = 4, TF_TAB_SLOT_W = 192, TF_TAB_SLOT_GAP = 8 };

typedef struct {
    uint64_t uid;
    char saved_id[37];
    tf_pane *panes[TF_MAX_PANES_PER_TAB];
    int pane_count;
    int active_pane;
    bool split_vertical; /* false = horizontal (side-by-side), true = vertical (stacked) */
    float browser_width;
    float close_shift_target; /* cumulative close-shift spring target for smooth tab slide */
    float close_shift_cur;    /* remaining visual shift carried across rapid closes */
} tf_tab;

typedef struct tf_workspace tf_workspace;

typedef struct {
    void (*on_open_settings)(void *user);
    void (*on_add_ssh_server)(void *user);
    void (*on_edit_ssh_server)(void *user, const char *profile_id);
    void (*on_manage_ssh_servers)(void *user);
    void (*on_connect_ssh)(void *user, const char *profile_id);
    void (*on_toggle_sftp)(void *user, tf_pane *pane);
    void (*on_open_file_picker)(void *user);
} tf_workspace_hooks;

struct tf_workspace {
    app_chrome *chrome;
    tf_font_cache fonts;
    tf_ssh_icon_cache ssh_icons;
    tf_session_store *session_store;

    tf_tab *tabs;
    int tab_count;
    int tab_cap;
    int active_tab;

    /* Persistence & lifecycle */
    bool initialized;
    bool focus_active_pane;
    bool modal_open;
    double last_save_check;
    uint64_t last_saved_hash;
    char session_path[4096];

    /* Tab drag-and-drop reorder state */
    bool dragging_tab;
    bool drag_moved;
    int drag_tab_idx;
    int drag_orig_idx;
    float drag_grab_offset;
    float drag_start_x;

    /* Hooks for SSH/SFTP/Editor/Dialogs */
    tf_pane_hooks pane_hooks;
    void *pane_hook_user;
    tf_sftp_browser_hooks sftp_hooks;
    void *sftp_hook_user;
    tf_workspace_hooks ws_hooks;
    void *ws_hook_user;
    double last_reconnect_check;
};

bool tf_workspace_init(tf_workspace *ws, app_chrome *chrome);
void tf_workspace_shutdown(tf_workspace *ws);
void tf_workspace_flush_session(tf_workspace *ws);

/* Active accessors */
tf_tab *tf_workspace_active_tab(tf_workspace *ws);
tf_pane *tf_workspace_active_pane(tf_workspace *ws);
bool tf_workspace_can_split(const tf_workspace *ws);
bool tf_workspace_has_splits(const tf_workspace *ws);

/* Tab & pane title formatting (matches Rust TerminalFlow rules). */
void tf_workspace_pane_title(const tf_workspace *ws, const tf_pane *pane, char *out, size_t out_cap);
void tf_workspace_tab_title(const tf_workspace *ws, const tf_tab *tab, char *out, size_t out_cap);

/* Tab & pane mutations */
int tf_workspace_new_local_tab(tf_workspace *ws, const char *cwd, const char *custom_title,
                               const char *startup_cmd);
int tf_workspace_connect_ssh(tf_workspace *ws, const char *profile_id, const char *remote_dir);
void tf_workspace_sync_ssh_profiles(tf_workspace *ws);
void tf_workspace_toggle_sftp(tf_workspace *ws);
void tf_workspace_close_tab(tf_workspace *ws, int tab_idx);
void tf_workspace_select_tab(tf_workspace *ws, int tab_idx);
void tf_workspace_next_tab(tf_workspace *ws);
void tf_workspace_prev_tab(tf_workspace *ws);
void tf_workspace_move_tab(tf_workspace *ws, int from_idx, int to_idx);

bool tf_workspace_split_pane(tf_workspace *ws, bool vertical);
void tf_workspace_close_pane(tf_workspace *ws, int tab_idx, int pane_idx);
void tf_workspace_select_pane(tf_workspace *ws, int tab_idx, int pane_idx);
void tf_workspace_next_pane(tf_workspace *ws);
void tf_workspace_prev_pane(tf_workspace *ws);

/* Per-frame render + background polling (URLs, auto-save, shortcuts). */
void tf_workspace_frame(tf_workspace *ws, cui_ctx *ui);

#endif /* TF_WORKSPACE_H */
