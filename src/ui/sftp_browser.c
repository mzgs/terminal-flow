#include "sftp_browser.h"
#include "platform.h"
#include "file_job.h"
#include <cui/cui_app.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    SFTP_JOB_NONE = 0,
    SFTP_JOB_LIST,
    SFTP_JOB_CREATE_FILE,
    SFTP_JOB_CREATE_DIR,
    SFTP_JOB_RENAME,
    SFTP_JOB_DELETE,
    SFTP_JOB_UPLOAD,
    SFTP_JOB_DOWNLOAD,
} sftp_job_kind;

typedef enum {
    SFTP_MODAL_NONE = 0,
    SFTP_MODAL_NEW_FILE,
    SFTP_MODAL_NEW_DIR,
    SFTP_MODAL_RENAME,
    SFTP_MODAL_DELETE,
} sftp_modal_kind;

struct tf_sftp_job {
    tf_file_job *worker;
    tf_sftp_conn *conn;
    tf_sftp_progress *progress;
    sftp_job_kind kind;
    char arg1[1024];
    char arg2[1024];
    char **upload_paths;
    int upload_count;
    bool ok;
    tf_sftp_listing listing;
    char msg[256];
    char err[256];
};

struct tf_sftp_browser {
    tf_ssh_profile profile;
    tf_sftp_conn *conn;
    tf_sftp_job *job;
    bool open;

    char directory[1024];
    char path_input[1024];
    char filter[128];
    tf_sftp_listing listing;
    int selected_index; /* index in listing.entries, or -1 */
    bool list_focused;
    bool ctx_open;
    int ctx_index;
    float ctx_x;
    float ctx_y;
    int pending_dialog; /* 0 = none, 1 = download, 2 = upload */

    char status_msg[256];
    char error_msg[256];

    /* Modal state */
    sftp_modal_kind modal;
    char modal_input[256];
    char modal_target[1024];
    char modal_error[256];
};

static bool contains_ci(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return true;
    for (const char *p = hay; *p; ++p) {
        const char *a = p, *b = needle;
        while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
        if (!*b) return true;
    }
    return false;
}

static bool ends_with_ci(const char *s, const char *suf) {
    size_t sl = strlen(s), fl = strlen(suf);
    if (sl < fl) return false;
    for (size_t i = 0; i < fl; ++i) {
        if (tolower((unsigned char)s[sl - fl + i]) != tolower((unsigned char)suf[i])) return false;
    }
    return true;
}

static const char *entry_icon(const tf_sftp_entry *e) {
    if (tf_sftp_entry_is_dir(e)) return CUI_ICON_FOLDER;
    if (tf_sftp_entry_is_symlink(e)) return CUI_ICON_EXTERNAL_LINK;
    if (ends_with_ci(e->name, ".c") || ends_with_ci(e->name, ".h") || ends_with_ci(e->name, ".rs") ||
        ends_with_ci(e->name, ".py") || ends_with_ci(e->name, ".js") || ends_with_ci(e->name, ".ts") ||
        ends_with_ci(e->name, ".json") || ends_with_ci(e->name, ".sh") || ends_with_ci(e->name, ".yaml") ||
        ends_with_ci(e->name, ".yml") || ends_with_ci(e->name, ".toml") || ends_with_ci(e->name, ".md")) {
        return CUI_ICON_CODE;
    }
    return CUI_ICON_FILE_TEXT;
}

static void free_job_args(void *param) {
    tf_sftp_job *a = param;
    for (int i = 0; i < a->upload_count; ++i) free(a->upload_paths[i]);
    free(a->upload_paths);
    tf_sftp_progress_destroy(a->progress);
    tf_sftp_listing_free(&a->listing);
    free(a);
}

void tf_sftp_job_release(tf_sftp_job *job) {
    if (job) tf_file_job_release(job->worker);
}

static void sftp_worker_proc(void *param) {
    tf_sftp_job *a = param;
    bool ok = false;
    switch (a->kind) {
    case SFTP_JOB_LIST:
        ok = tf_sftp_list(a->conn, a->arg1, &a->listing, a->err, sizeof a->err);
        break;
    case SFTP_JOB_CREATE_FILE:
        ok = tf_sftp_create(a->conn, a->arg1, false, a->err, sizeof a->err);
        if (ok) snprintf(a->msg, sizeof a->msg, "Created file.");
        break;
    case SFTP_JOB_CREATE_DIR:
        ok = tf_sftp_create(a->conn, a->arg1, true, a->err, sizeof a->err);
        if (ok) snprintf(a->msg, sizeof a->msg, "Created folder.");
        break;
    case SFTP_JOB_RENAME:
        ok = tf_sftp_rename(a->conn, a->arg1, a->arg2, a->err, sizeof a->err);
        if (ok) snprintf(a->msg, sizeof a->msg, "Renamed entry.");
        break;
    case SFTP_JOB_DELETE:
        ok = tf_sftp_delete(a->conn, a->arg1, a->err, sizeof a->err);
        if (ok) snprintf(a->msg, sizeof a->msg, "Deleted entry.");
        break;
    case SFTP_JOB_UPLOAD:
        ok = tf_sftp_upload(a->conn, a->arg1, (const char *const *)a->upload_paths, a->upload_count,
                            a->progress, a->err, sizeof a->err);
        if (ok) snprintf(a->msg, sizeof a->msg, "Upload complete.");
        break;
    case SFTP_JOB_DOWNLOAD:
        ok = tf_sftp_download_to(a->conn, a->arg1, a->arg2, a->progress, a->err, sizeof a->err);
        if (ok) snprintf(a->msg, sizeof a->msg, "Downloaded to %s", a->arg2);
        break;
    default:
        break;
    }

    a->ok = ok;
}

static tf_sftp_job *start_job(tf_sftp_browser *b, sftp_job_kind kind, const char *arg1,
                              const char *arg2, const char *const *upload_paths, int upload_count) {
    if (!b || !b->conn) return NULL;
    tf_sftp_job *a = calloc(1, sizeof *a);
    if (!a) return NULL;
    a->conn = b->conn;
    if (kind == SFTP_JOB_UPLOAD || kind == SFTP_JOB_DOWNLOAD) {
        a->progress = tf_sftp_progress_create();
        if (!a->progress) { free(a); return NULL; }
    }
    a->kind = kind;
    if (arg1) snprintf(a->arg1, sizeof a->arg1, "%s", arg1);
    if (arg2) snprintf(a->arg2, sizeof a->arg2, "%s", arg2);
    if (upload_count > 0 && upload_paths) {
        a->upload_paths = (char **)calloc((size_t)upload_count, sizeof(char *));
        if (!a->upload_paths) { free_job_args(a); return NULL; }
        for (int i = 0; i < upload_count; ++i) {
            size_t n = strlen(upload_paths[i]) + 1;
            a->upload_paths[i] = (char *)malloc(n);
            if (!a->upload_paths[i]) { free_job_args(a); return NULL; }
            memcpy(a->upload_paths[i], upload_paths[i], n);
            a->upload_count++;
        }
    }

    tf_file_job *worker = tf_file_job_start(b->conn, a, sftp_worker_proc, free_job_args);
    if (!worker) return NULL;
    a->worker = worker;
    return a;
}

tf_sftp_job *tf_sftp_transfer_start(tf_sftp_browser *b, const char *remote_path,
                                    const char *download_dest, const char *const *uploads, int count) {
    return start_job(b, download_dest ? SFTP_JOB_DOWNLOAD : SFTP_JOB_UPLOAD,
                     remote_path, download_dest, uploads, count);
}

const char *tf_sftp_transfer_poll(tf_sftp_job *job, char *label, size_t cap, int *pct) {
    if (tf_file_job_result(job->worker))
        return job->ok ? job->msg : (job->err[0] ? job->err : "Transfer failed.");
    tf_sftp_progress_read(job->progress, label, cap, pct, NULL, NULL);
    return NULL;
}

static void spawn_job(tf_sftp_browser *b, sftp_job_kind kind, const char *arg1, const char *arg2,
                      const char *const *upload_paths, int upload_count) {
    if (b->job) return;
    b->job = start_job(b, kind, arg1, arg2, upload_paths, upload_count);
    if (!b->job) {
        snprintf(b->error_msg, sizeof b->error_msg, "Couldn’t start SFTP operation.");
        return;
    }
    b->error_msg[0] = '\0';
    if (kind == SFTP_JOB_LIST) snprintf(b->status_msg, sizeof b->status_msg, "Loading…");
}

static void navigate_to(tf_sftp_browser *b, const char *path) {
    const char *target = (path && path[0]) ? path : (b->directory[0] ? b->directory : ".");
    spawn_job(b, SFTP_JOB_LIST, target, NULL, NULL, 0);
}

static void cancel_transfer(tf_sftp_browser *b) {
    if (!b || !b->job) return;
    tf_sftp_conn_cancel(b->conn);
    tf_sftp_job_release(b->job);
    b->job = NULL;
    snprintf(b->status_msg, sizeof b->status_msg, "Transfer cancelled.");
    b->error_msg[0] = '\0';
}

tf_sftp_browser *tf_sftp_browser_create(const tf_ssh_profile *profile) {
    if (!profile) return NULL;
    tf_sftp_browser *b = (tf_sftp_browser *)calloc(1, sizeof *b);
    if (!b) return NULL;
    b->profile = *profile;
    b->conn = tf_sftp_conn_create(profile);
    if (!b->conn) { free(b); return NULL; }
    b->selected_index = -1;
    return b;
}

void tf_sftp_browser_destroy(tf_sftp_browser *b) {
    if (!b) return;
    tf_sftp_job_release(b->job);
    tf_sftp_conn_destroy(b->conn);
    tf_sftp_listing_free(&b->listing);
    free(b);
}

void tf_sftp_browser_configure(tf_sftp_browser *b, const tf_ssh_profile *profile) {
    if (!b || !profile) return;
    b->profile = *profile;
    tf_sftp_conn_configure(b->conn, profile);
}

tf_sftp_conn *tf_sftp_browser_conn(tf_sftp_browser *b) {
    return b ? b->conn : NULL;
}

bool tf_sftp_browser_is_open(const tf_sftp_browser *b) {
    return b && b->open;
}

void tf_sftp_browser_toggle(tf_sftp_browser *b, const char *initial_dir) {
    if (!b) return;
    if (b->open) {
        b->open = false;
        b->list_focused = false;
        b->ctx_open = false;
        return;
    }
    b->open = true;
    b->list_focused = true;
    b->ctx_open = false;
    const char *start = (initial_dir && initial_dir[0])
                            ? initial_dir
                            : (b->profile.remote_directory[0] ? b->profile.remote_directory : ".");
    if (!b->job) navigate_to(b, start);
}

void tf_sftp_browser_close(tf_sftp_browser *b) {
    if (b) {
        b->open = false;
        b->list_focused = false;
        b->ctx_open = false;
    }
}

static void poll_result(tf_sftp_browser *b) {
    tf_sftp_job *job = b->job;
    if (!job || !tf_file_job_result(job->worker)) return;
    b->job = NULL;
    sftp_job_kind kind = job->kind;
    if (!job->ok) {
        snprintf(b->error_msg, sizeof b->error_msg, "%s", job->err[0] ? job->err : "SFTP operation failed");
        snprintf(b->path_input, sizeof b->path_input, "%s", b->directory);
        tf_sftp_job_release(job);
        return;
    }

    b->error_msg[0] = '\0';
    if (kind == SFTP_JOB_LIST) {
        tf_sftp_listing list = job->listing;
        job->listing = (tf_sftp_listing){0};
        bool same_dir = (strcmp(b->directory, list.directory) == 0);
        char prev_name[256] = {0};
        if (same_dir && b->selected_index >= 0 && b->selected_index < b->listing.count) {
            snprintf(prev_name, sizeof prev_name, "%s", b->listing.entries[b->selected_index].name);
        }
        tf_sftp_listing_free(&b->listing);
        b->listing = list;
        snprintf(b->directory, sizeof b->directory, "%s", list.directory);
        snprintf(b->path_input, sizeof b->path_input, "%s", list.directory);
        if (!same_dir) b->filter[0] = '\0';
        b->selected_index = -1;
        if (prev_name[0]) {
            for (int i = 0; i < b->listing.count; ++i) {
                if (strcmp(b->listing.entries[i].name, prev_name) == 0) {
                    b->selected_index = i;
                    break;
                }
            }
        }
        snprintf(b->status_msg, sizeof b->status_msg, "%d %s",
                 b->listing.count, b->listing.count == 1 ? "item" : "items");
    } else {
        snprintf(b->status_msg, sizeof b->status_msg, "%s", job->msg);
        if (kind != SFTP_JOB_DOWNLOAD && b->directory[0]) {
            navigate_to(b, b->directory);
        }
    }
    tf_sftp_job_release(job);
}

static bool sftp_file_dialog(cui_ctx *ui, app_file_dialog_kind kind, const char *title,
                             const char *default_dir, const char *default_name,
                             char *out, size_t cap) {
    bool native = false;
    bool ok = app_native_file_dialog(kind, title, default_dir, default_name, NULL, out, cap, &native);
    if (native) {
        if (ui) {
            cui_input_focus(ui, false);
            cui_input_focus(ui, true);
            cui_input_mouse_leave(ui);
            cui_request_redraw(ui);
        }
        return ok;
    }
    cui_file_dialog_kind ck = (kind == APP_FILE_SAVE)   ? CUI_FILE_SAVE
                            : (kind == APP_FILE_FOLDER) ? CUI_FILE_FOLDER
                                                        : CUI_FILE_OPEN;
    return cui_app_file_dialog(NULL, &(cui_file_dialog_opts){
        .kind = ck,
        .title = title,
        .default_name = default_name,
    }, out, cap);
}

static bool pick_unique_download_dest(const char *dl_dir, const char *name, bool is_dir,
                                      char *out, size_t cap) {
    int n = snprintf(out, cap, "%s/%s", dl_dir, name);
    if (n <= 0 || (size_t)n >= cap) return false;
    if (!app_is_regular_file(out) && !app_is_directory(out)) return true;

    const char *dot = (!is_dir) ? strrchr(name, '.') : NULL;
    if (dot == name) dot = NULL;
    size_t stem_len = dot ? (size_t)(dot - name) : strlen(name);
    const char *ext = dot ? dot : "";
    for (int i = 1; i <= 999; ++i) {
        n = snprintf(out, cap, "%s/%.*s (%d)%s", dl_dir, (int)stem_len, name, i, ext);
        if (n <= 0 || (size_t)n >= cap) return false;
        if (!app_is_regular_file(out) && !app_is_directory(out)) return true;
    }
    return false;
}

static void start_download_selected(tf_sftp_browser *b) {
    if (b->job || b->selected_index < 0 || b->selected_index >= b->listing.count) return;
    const tf_sftp_entry *e = &b->listing.entries[b->selected_index];
    char rpath[1024];
    if (!tf_sftp_child_path(b->directory, e->name, rpath, sizeof rpath)) return;
    char dl_dir[1024] = {0};
    if (!app_downloads_dir(dl_dir, sizeof dl_dir)) {
        snprintf(b->error_msg, sizeof b->error_msg, "Couldn’t locate Downloads folder.");
        return;
    }
    char dest[1024];
    if (!pick_unique_download_dest(dl_dir, e->name, tf_sftp_entry_is_dir(e), dest, sizeof dest)) {
        snprintf(b->error_msg, sizeof b->error_msg, "Couldn’t choose download destination.");
        return;
    }
    spawn_job(b, SFTP_JOB_DOWNLOAD, rpath, dest, NULL, 0);
}

static void open_entry(tf_sftp_browser *b, int idx, const tf_sftp_browser_hooks *hooks, void *hook_user) {
    if (b->job || idx < 0 || idx >= b->listing.count) return;
    const tf_sftp_entry *e = &b->listing.entries[idx];
    char rpath[1024];
    if (!tf_sftp_child_path(b->directory, e->name, rpath, sizeof rpath)) return;
    if (tf_sftp_entry_is_dir(e) || tf_sftp_entry_is_symlink(e)) {
        navigate_to(b, rpath);
    } else if (hooks && hooks->on_edit_remote) {
        hooks->on_edit_remote(hook_user, &b->profile, b->conn, rpath);
    }
}

static void select_visible_step(tf_sftp_browser *b, int delta, cui_ctx *ui, float list_h) {
    int first = -1, last = -1, prev = -1, next = -1;
    int cur_vis = -1, vis_count = 0;
    for (int i = 0; i < b->listing.count; ++i) {
        if (!contains_ci(b->listing.entries[i].name, b->filter)) continue;
        if (first < 0) first = i;
        if (i == b->selected_index) cur_vis = vis_count;
        else if (cur_vis < 0) prev = i;
        else if (next < 0) next = i;
        last = i;
        vis_count++;
    }
    if (vis_count == 0) {
        b->selected_index = -1;
        return;
    }

    int target = b->selected_index;
    int target_vis = cur_vis;
    if (delta == 0) {
        if (cur_vis < 0) { target = first; target_vis = 0; }
    } else if (delta > 1) {
        target = last;
        target_vis = vis_count - 1;
    } else if (delta < -1) {
        target = first;
        target_vis = 0;
    } else if (delta > 0) {
        if (cur_vis < 0) { target = first; target_vis = 0; }
        else if (next >= 0) { target = next; target_vis = cur_vis + 1; }
    } else {
        if (cur_vis < 0) { target = last; target_vis = vis_count - 1; }
        else if (prev >= 0) { target = prev; target_vis = cur_vis - 1; }
    }

    b->selected_index = target;
    if (ui && target_vis >= 0 && list_h > 40.0f) {
        float row_h = 42.0f;
        float y = (float)target_vis * row_h - list_h * 0.4f;
        if (y < 0.0f) y = 0.0f;
        cui_scroll_to(ui, "sftp-files", y);
    }
}

static bool sftp_pt_in_rect(cui_vec2 p, cui_rect r) {
    return r.w > 0.0f && r.h > 0.0f &&
           p.x >= r.x && p.x <= r.x + r.w &&
           p.y >= r.y && p.y <= r.y + r.h;
}

static bool sftp_ctx_row(cui_ctx *ui, const char *id, const char *icon, const char *label,
                         bool disabled, cui_vec2 mp, bool left_click,
                         cui_color hover_bg, cui_color fg, cui_color fg_dis) {
    cui_id rid = cui_make_id(ui, id);
    cui_rect r = cui_get_rect(ui, rid);
    bool hovered = !disabled && sftp_pt_in_rect(mp, r);
    if (hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);

    cui_box_begin(ui, &(cui_box){
        .id = id,
        .dir = CUI_ROW,
        .width = CUI_FILL,
        .pad_x = 8.0f,
        .pad_y = 4.5f,
        .gap = 8.0f,
        .align = CUI_ALIGN_CENTER,
        .bg = hovered ? hover_bg : (cui_color){0},
        .radius = 6.0f,
    });
    cui_color tc = disabled ? fg_dis : fg;
    if (icon) cui_icon(ui, icon, 13.0f, tc);
    cui_text(ui, label, .font = CUI_FONT_BODY, .size = 12.5f, .color = tc, .line_height = 1.2f);
    cui_box_end(ui);
    return hovered && left_click;
}

static void sftp_ctx_sep(cui_ctx *ui, cui_color col) {
    cui_box_begin(ui, &(cui_box){ .width = CUI_FILL, .pad_y = 3.0f });
    cui_box_begin(ui, &(cui_box){ .width = CUI_FILL, .height = CUI_PX(1), .bg = col });
    cui_box_end(ui);
    cui_box_end(ui);
}

void tf_sftp_browser_draw(tf_sftp_browser *b, cui_ctx *ui, tf_ssh_icon_cache *icons,
                          const tf_sftp_browser_hooks *hooks, void *hook_user) {
    if (!b || !b->open || !ui) return;
    poll_result(b);
    if (b->ctx_open && (b->ctx_index < 0 || b->ctx_index >= b->listing.count)) {
        b->ctx_open = false;
    }

    /* Run deferred OS file dialog after the previous frame closed any context menu/popover. */
    if (b->pending_dialog != 0) {
        int dlg = b->pending_dialog;
        b->pending_dialog = 0;
        if (dlg == 2 && !b->job && b->directory[0]) {
            char local_path[4096];
            if (sftp_file_dialog(ui, APP_FILE_OPEN, "Upload file to remote folder",
                                 NULL, NULL, local_path, sizeof local_path)) {
                const char *arr[1] = { local_path };
                spawn_job(b, SFTP_JOB_UPLOAD, b->directory, NULL, arr, 1);
            }
        }
    }

    cui_box_begin(ui, &(cui_box){
        .dir = CUI_STACK,
        .width = CUI_FILL,
        .height = CUI_FILL,
    });

    cui_id panel_id = cui_box_begin(ui, &(cui_box){
        .id = "sftp-panel",
        .dir = CUI_COLUMN,
        .width = CUI_FILL,
        .height = CUI_FILL,
        .pad = 10,
        .gap = 8,
        .bg = CUI_COLOR_SURFACE,
        .border_color = CUI_COLOR_BORDER,
        .border = 1.0f,
    });
    cui_rect panel_r = cui_get_rect(ui, panel_id);

    /* Header: SSH icon, profile name, user@host:port, Close */
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        cui_texture tex = icons ? tf_ssh_icon_texture(icons, ui, b->profile.icon) : 0;
        if (tex) cui_image(ui, tex, .width = CUI_PX(18), .height = CUI_PX(18));
        cui_column(ui, .width = CUI_GROW(1), .gap = 1) {
            cui_text(ui, b->profile.name, .font = CUI_FONT_MEDIUM, .nowrap = true);
            char sub[320];
            snprintf(sub, sizeof sub, "%s@%s:%u", b->profile.username, b->profile.host, (unsigned)b->profile.port);
            cui_text(ui, sub, .size = 11.0f, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
        }
        if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM, .tooltip = "Close SFTP browser")) {
            b->open = false;
            if (hooks && hooks->on_closed) hooks->on_closed(hook_user);
        }
    }

    /* Navigation & Actions Toolbar */
    cui_row(ui, .width = CUI_FILL, .gap = 4, .align = CUI_ALIGN_CENTER) {
        bool at_root = (!b->directory[0] || strcmp(b->directory, "/") == 0);
        if (cui_icon_button(ui, CUI_ICON_CHEVRON_UP, .size = CUI_SIZE_SM,
                            .disabled = b->job || at_root, .tooltip = "Parent folder")) {
            char parent[1024];
            if (tf_sftp_parent_path(b->directory, parent, sizeof parent)) navigate_to(b, parent);
        }
        int pfl = cui_input(ui, "sftp-path", b->path_input, sizeof b->path_input,
                            .placeholder = "/remote/path", .width = CUI_GROW(1), .size = CUI_SIZE_SM);
        if ((pfl & CUI_SUBMITTED) && !b->job) navigate_to(b, b->path_input);

        if (cui_icon_button(ui, CUI_ICON_REFRESH_CW, .size = CUI_SIZE_SM,
                            .disabled = b->job != NULL, .tooltip = "Refresh folder")) {
            navigate_to(b, b->path_input[0] ? b->path_input : b->directory);
        }
        if (cui_icon_button(ui, CUI_ICON_UPLOAD, .size = CUI_SIZE_SM,
                            .disabled = b->job || !b->directory[0], .tooltip = "Upload file…")) {
            b->ctx_open = false;
            b->pending_dialog = 2;
            cui_request_redraw(ui);
        }
        if (cui_icon_button(ui, CUI_ICON_ELLIPSIS, .size = CUI_SIZE_SM,
                            .disabled = b->job || !b->directory[0], .tooltip = "More actions")) {
            b->ctx_open = false;
            cui_popover_toggle(ui, "sftp-actions");
        }
        bool close_sftp_actions = false;
        if (cui_popover_begin(ui, "sftp-actions", &(cui_popover_opts){
                .placement = CUI_PLACE_BOTTOM_END,
                .width = 176.0f,
                .pad = 0.001f,
                .gap = 0.0f,
            })) {
            cui_vec2 amp = cui_mouse_pos(ui);
            bool aclick = !cui_is_disabled(ui) && cui_mouse_clicked(ui, CUI_MOUSE_LEFT);
            bool dark = (cui_get_theme_mode(ui) == CUI_THEME_DARK);
            cui_color menu_bg  = CUI_COLOR_SURFACE_RAISED;
            cui_color menu_bdr = CUI_COLOR_BORDER;
            cui_color hover_bg = cui_alpha(cui_color_of(ui, CUI_COLOR_FOREGROUND), dark ? 0.10f : 0.06f);
            cui_color fg       = CUI_COLOR_FOREGROUND;
            cui_color fg_dis   = CUI_COLOR_TEXT_MUTED;
            cui_color fg_del   = CUI_COLOR_DANGER;
            cui_color sep_col  = CUI_COLOR_BORDER;

            bool has_sel = (b->selected_index >= 0 && b->selected_index < b->listing.count);
            const tf_sftp_entry *se = has_sel ? &b->listing.entries[b->selected_index] : NULL;
            cui_box_begin(ui, &(cui_box){
                .dir = CUI_COLUMN,
                .width = CUI_FILL,
                .pad = 4.0f,
                .gap = 1.0f,
                .bg = menu_bg,
                .border = 1.0f,
                .border_color = menu_bdr,
                .radius = 12.0f,
            });
                if (has_sel) {
                    bool is_dir_like = tf_sftp_entry_is_dir(se) || tf_sftp_entry_is_symlink(se);
                    if (sftp_ctx_row(ui, "sftp-act-open",
                                     is_dir_like ? CUI_ICON_FOLDER_OPEN : CUI_ICON_PENCIL,
                                     is_dir_like ? "Open" : "Edit",
                                     b->job != NULL, amp, aclick, hover_bg, fg, fg_dis)) {
                        close_sftp_actions = true;
                        open_entry(b, b->selected_index, hooks, hook_user);
                    }
                    if (sftp_ctx_row(ui, "sftp-act-dl", CUI_ICON_DOWNLOAD, "Download",
                                     b->job != NULL, amp, aclick, hover_bg, fg, fg_dis)) {
                        close_sftp_actions = true;
                        start_download_selected(b);
                    }
                    sftp_ctx_sep(ui, sep_col);
                }
                if (sftp_ctx_row(ui, "sftp-act-newfile", CUI_ICON_FILE_TEXT, "New file…",
                                 b->job != NULL, amp, aclick, hover_bg, fg, fg_dis)) {
                    close_sftp_actions = true;
                    b->modal = SFTP_MODAL_NEW_FILE;
                    b->modal_input[0] = '\0';
                    b->modal_error[0] = '\0';
                }
                if (sftp_ctx_row(ui, "sftp-act-newdir", CUI_ICON_FOLDER, "New folder…",
                                 b->job != NULL, amp, aclick, hover_bg, fg, fg_dis)) {
                    close_sftp_actions = true;
                    b->modal = SFTP_MODAL_NEW_DIR;
                    b->modal_input[0] = '\0';
                    b->modal_error[0] = '\0';
                }
                if (has_sel) {
                    if (sftp_ctx_row(ui, "sftp-act-ren", CUI_ICON_SQUARE_PEN, "Rename…",
                                     b->job != NULL, amp, aclick, hover_bg, fg, fg_dis)) {
                        close_sftp_actions = true;
                        b->modal = SFTP_MODAL_RENAME;
                        snprintf(b->modal_input, sizeof b->modal_input, "%s", se->name);
                        tf_sftp_child_path(b->directory, se->name, b->modal_target, sizeof b->modal_target);
                        b->modal_error[0] = '\0';
                    }
                    sftp_ctx_sep(ui, sep_col);
                    if (sftp_ctx_row(ui, "sftp-act-del", CUI_ICON_TRASH_2, "Delete…",
                                     b->job != NULL, amp, aclick, hover_bg, fg_del, fg_dis)) {
                        close_sftp_actions = true;
                        b->modal = SFTP_MODAL_DELETE;
                        snprintf(b->modal_input, sizeof b->modal_input, "%s", se->name);
                        tf_sftp_child_path(b->directory, se->name, b->modal_target, sizeof b->modal_target);
                    }
                }
            cui_box_end(ui);
            cui_popover_end(ui);
        }
        if (close_sftp_actions) cui_popover_close(ui, "sftp-actions");
    }

    /* Live file filter */
    int ffl = cui_search(ui, "sftp-filter", b->filter, sizeof b->filter,
                         .placeholder = "Filter files…", .width = CUI_FILL, .size = CUI_SIZE_SM, .clearable = true);
    cui_id filter_id = cui_make_id(ui, "sftp-filter");
    cui_id path_id = cui_make_id(ui, "sftp-path");
    bool filter_focused = cui_is_focused(ui, filter_id);
    bool path_focused = cui_is_focused(ui, path_id);

    /* File list (with external drag-and-drop upload support) */
    cui_id list_id = cui_make_id(ui, "sftp-files");
    cui_rect list_r = cui_get_rect(ui, list_id);
    cui_vec2 mp = cui_mouse_pos(ui);
    bool over_panel = panel_r.w > 0.0f && panel_r.h > 0.0f &&
                      mp.x >= panel_r.x && mp.x <= panel_r.x + panel_r.w &&
                      mp.y >= panel_r.y && mp.y <= panel_r.y + panel_r.h;
    bool over_list = list_r.w > 0.0f && list_r.h > 0.0f &&
                     mp.x >= list_r.x && mp.x <= list_r.x + list_r.w &&
                     mp.y >= list_r.y && mp.y <= list_r.y + list_r.h;
    bool in_list_view = (list_r.w <= 0.0f) || over_list;

    if (cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) {
        if (over_list) {
            b->list_focused = true;
            cui_set_focus(ui, 0);
        } else if (!over_panel) {
            b->list_focused = false;
        }
    }
    if (path_focused || (!filter_focused && cui_wants_keyboard(ui))) {
        b->list_focused = false;
    }

    if (ffl & CUI_CHANGED) {
        select_visible_step(b, 0, ui, list_r.h);
    }

    int open_idx = -1;
    bool ctx_opened_now = false;
    cui_rect ctx_mr = cui_get_rect(ui, cui_make_id(ui, "sftp-row-ctx"));
    bool over_ctx = b->ctx_open && sftp_pt_in_rect(mp, ctx_mr);
    bool can_kb = (b->modal == SFTP_MODAL_NONE) && !b->ctx_open &&
                  !cui_popover_is_open(ui, "sftp-actions") &&
                  (b->list_focused || filter_focused);
    if (can_kb) {
        if (cui_key_pressed(ui, CUI_KEY_DOWN)) {
            cui_key_consume(ui, CUI_KEY_DOWN);
            select_visible_step(b, 1, ui, list_r.h);
        } else if (cui_key_pressed(ui, CUI_KEY_UP)) {
            cui_key_consume(ui, CUI_KEY_UP);
            select_visible_step(b, -1, ui, list_r.h);
        } else if ((ffl & CUI_SUBMITTED) || cui_key_pressed(ui, CUI_KEY_ENTER)) {
            if (b->selected_index >= 0 && b->selected_index < b->listing.count &&
                contains_ci(b->listing.entries[b->selected_index].name, b->filter)) {
                cui_key_consume(ui, CUI_KEY_ENTER);
                open_idx = b->selected_index;
            }
        } else if (!filter_focused) {
            if (cui_key_pressed(ui, CUI_KEY_HOME)) {
                cui_key_consume(ui, CUI_KEY_HOME);
                select_visible_step(b, -2, ui, list_r.h);
            } else if (cui_key_pressed(ui, CUI_KEY_END)) {
                cui_key_consume(ui, CUI_KEY_END);
                select_visible_step(b, 2, ui, list_r.h);
            } else if (cui_key_pressed(ui, CUI_KEY_BACKSPACE)) {
                bool at_root = (!b->directory[0] || strcmp(b->directory, "/") == 0);
                if (!b->job && !at_root) {
                    cui_key_consume(ui, CUI_KEY_BACKSPACE);
                    char parent[1024];
                    if (tf_sftp_parent_path(b->directory, parent, sizeof parent)) navigate_to(b, parent);
                }
            } else if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
                cui_key_consume(ui, CUI_KEY_ESCAPE);
                if (b->filter[0]) {
                    b->filter[0] = '\0';
                } else {
                    b->open = false;
                    b->list_focused = false;
                    if (hooks && hooks->on_closed) hooks->on_closed(hook_user);
                }
            }
        }
    }

    cui_scroll_begin(ui, &(cui_scroll_opts){
        .id = "sftp-files", .width = CUI_FILL, .height = CUI_GROW(1),
    });
    int shown = 0;
    cui_column(ui, .width = CUI_FILL, .gap = 2) {
        for (int i = 0; i < b->listing.count; ++i) {
            const tf_sftp_entry *e = &b->listing.entries[i];
            if (!contains_ci(e->name, b->filter)) continue;
            shown++;
            bool sel = (i == b->selected_index);
            cui_push_id_int(ui, i);

            cui_id row_id = cui_box_begin(ui, &(cui_box){
                .id = "sftp-row",
                .dir = CUI_ROW,
                .width = CUI_FILL,
                .pad_x = 6,
                .pad_y = 4,
                .gap = 8,
                .align = CUI_ALIGN_CENTER,
                .bg = sel ? CUI_COLOR_ACCENT_SUBTLE : (cui_color){0, 0, 0, 0},
                .radius = 6.0f,
            });
            cui_text(ui, entry_icon(e), .font = CUI_FONT_ICONS, .color = CUI_COLOR_TEXT_SECONDARY);
            cui_column(ui, .width = CUI_GROW(1), .gap = 1) {
                cui_text(ui, e->name, .font = sel ? CUI_FONT_MEDIUM : CUI_FONT_BODY, .nowrap = true);
                char perms[11], sz[32], utc[32], meta[128];
                tf_sftp_format_perms(e->permissions, perms);
                if (tf_sftp_entry_is_dir(e)) snprintf(sz, sizeof sz, "Folder");
                else tf_sftp_format_size(e->size, sz);
                tf_sftp_format_utc(e->modified, utc);
                snprintf(meta, sizeof meta, "%s · %s · %s", perms, sz, utc);
                cui_text(ui, meta, .size = 11.0f, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
            }
            cui_box_end(ui);
            cui_rect row_r = cui_get_rect(ui, row_id);
            bool over = in_list_view && row_r.w > 0.0f && row_r.h > 0.0f &&
                        mp.x >= row_r.x && mp.x <= row_r.x + row_r.w &&
                        mp.y >= row_r.y && mp.y <= row_r.y + row_r.h;
            if (over && !over_ctx) {
                cui_set_cursor(ui, CUI_CURSOR_HAND);
                if (cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) {
                    b->list_focused = true;
                    b->selected_index = i;
                    b->ctx_open = false;
                    if (cui_mouse_clicks(ui) >= 2) open_idx = i;
                } else if (cui_mouse_clicked(ui, CUI_MOUSE_RIGHT)) {
                    b->list_focused = true;
                    b->selected_index = i;
                    b->ctx_open = true;
                    b->ctx_index = i;
                    b->ctx_x = mp.x - panel_r.x;
                    b->ctx_y = mp.y - panel_r.y;
                    if (b->ctx_x < 0.0f) b->ctx_x = 0.0f;
                    if (b->ctx_y < 0.0f) b->ctx_y = 0.0f;
                    ctx_opened_now = true;
                }
            }
            cui_pop_id(ui);
        }
        if (!b->job && shown == 0) {
            cui_muted(ui, b->listing.count == 0 ? "This folder is empty" : "No matching files");
        }
    }
    cui_scroll_end(ui);
    if (open_idx >= 0) open_entry(b, open_idx, hooks, hook_user);

    /* External OS file drop onto SFTP file list -> upload */
    if (!b->job && b->directory[0] && over_list && cui_dropped_file_count(ui) > 0) {
        int n = cui_dropped_file_count(ui);
        const char *paths[64];
        if (n > 64) n = 64;
        for (int i = 0; i < n; ++i) paths[i] = cui_dropped_file(ui, i);
        cui_dropped_files_claim(ui);
        spawn_job(b, SFTP_JOB_UPLOAD, b->directory, NULL, paths, n);
    }

    /* Footer: error, progress + cancel, or status */
    if (b->error_msg[0]) {
        cui_text(ui, b->error_msg, .size = 12.0f, .color = CUI_COLOR_DANGER);
    }
    if (b->job && b->job->progress) {
        char plbl[256] = {0};
        int pct = 0;
        tf_sftp_progress_read(b->job->progress, plbl, sizeof plbl, &pct, NULL, NULL);
        cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
            cui_progress(ui, (float)pct / 100.0f, .width = CUI_GROW(1));
            cui_textf(ui, "%d%%", pct);
            if (cui_button(ui, "Cancel", .size = CUI_SIZE_SM, .variant = CUI_BUTTON_GHOST)) {
                cancel_transfer(b);
            }
        }
        if (plbl[0]) cui_text(ui, plbl, .size = 11.0f, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
    } else if (b->job) {
        cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
            cui_spinner(ui, 14.0f);
            cui_muted(ui, b->status_msg[0] ? b->status_msg : "Working…");
        }
    } else if (b->status_msg[0]) {
        cui_text(ui, b->status_msg, .size = 11.0f, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
    }

    cui_box_end(ui); /* sftp-panel */

    /* Floating right-click context menu positioned at the click point inside panel_r */
    if (b->ctx_open) {
        bool any_click = cui_mouse_clicked(ui, CUI_MOUSE_LEFT) ||
                         cui_mouse_clicked(ui, CUI_MOUSE_RIGHT) ||
                         cui_mouse_clicked(ui, CUI_MOUSE_MIDDLE);
        if (!ctx_opened_now && any_click && !over_ctx) {
            b->ctx_open = false;
        } else if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
            cui_key_consume(ui, CUI_KEY_ESCAPE);
            b->ctx_open = false;
        } else if (!cui_window_focused(ui)) {
            b->ctx_open = false;
        }
    }

    if (b->ctx_open && b->ctx_index >= 0 && b->ctx_index < b->listing.count) {
        const tf_sftp_entry *ce = &b->listing.entries[b->ctx_index];
        bool is_dir_like = tf_sftp_entry_is_dir(ce) || tf_sftp_entry_is_symlink(ce);
        float menu_w = 164.0f;
        float est_h = 14.0f + 4.0f * 26.0f + 8.0f;
        float mx = b->ctx_x;
        float my = b->ctx_y;
        if (panel_r.w > menu_w + 8.0f && mx + menu_w > panel_r.w - 4.0f)
            mx = panel_r.w - menu_w - 4.0f;
        if (panel_r.h > est_h + 8.0f && my + est_h > panel_r.h - 4.0f)
            my = panel_r.h - est_h - 4.0f;
        if (mx < 4.0f) mx = 4.0f;
        if (my < 4.0f) my = 4.0f;

        bool dark = (cui_get_theme_mode(ui) == CUI_THEME_DARK);
        cui_color menu_bg  = CUI_COLOR_SURFACE_RAISED;
        cui_color menu_bdr = CUI_COLOR_BORDER;
        cui_color hover_bg = cui_alpha(cui_color_of(ui, CUI_COLOR_FOREGROUND), dark ? 0.10f : 0.06f);
        cui_color fg       = CUI_COLOR_FOREGROUND;
        cui_color fg_dis   = CUI_COLOR_TEXT_MUTED;
        cui_color fg_del   = CUI_COLOR_DANGER;
        cui_color sep_col  = CUI_COLOR_BORDER;
        bool left_click = !ctx_opened_now && cui_mouse_clicked(ui, CUI_MOUSE_LEFT);
        bool close_ctx = false;

        cui_box_begin(ui, &(cui_box){
            .dir = CUI_COLUMN,
            .width = CUI_FILL,
            .height = CUI_FILL,
            .pad_left = mx,
            .pad_top = my,
            .align = CUI_ALIGN_START,
            .justify = CUI_JUSTIFY_START,
        });
        cui_box_begin(ui, &(cui_box){
            .id = "sftp-row-ctx",
            .dir = CUI_COLUMN,
            .width = CUI_PX(menu_w),
            .pad = 4.0f,
            .gap = 1.0f,
            .bg = menu_bg,
            .border = 1.0f,
            .border_color = menu_bdr,
            .radius = 10.0f,
            .elevation = CUI_ELEVATION_FLOATING,
        });
            if (sftp_ctx_row(ui, "sftp-ctx-open",
                             is_dir_like ? CUI_ICON_FOLDER_OPEN : CUI_ICON_PENCIL,
                             is_dir_like ? "Open" : "Edit",
                             b->job != NULL, mp, left_click, hover_bg, fg, fg_dis)) {
                open_entry(b, b->ctx_index, hooks, hook_user);
                close_ctx = true;
            }
            if (sftp_ctx_row(ui, "sftp-ctx-dl", CUI_ICON_DOWNLOAD, "Download",
                             b->job != NULL, mp, left_click, hover_bg, fg, fg_dis)) {
                b->selected_index = b->ctx_index;
                start_download_selected(b);
                close_ctx = true;
            }
            if (sftp_ctx_row(ui, "sftp-ctx-ren", CUI_ICON_SQUARE_PEN, "Rename…",
                             b->job != NULL, mp, left_click, hover_bg, fg, fg_dis)) {
                b->modal = SFTP_MODAL_RENAME;
                snprintf(b->modal_input, sizeof b->modal_input, "%s", ce->name);
                tf_sftp_child_path(b->directory, ce->name, b->modal_target, sizeof b->modal_target);
                b->modal_error[0] = '\0';
                close_ctx = true;
            }
            sftp_ctx_sep(ui, sep_col);
            if (sftp_ctx_row(ui, "sftp-ctx-del", CUI_ICON_TRASH_2, "Delete…",
                             b->job != NULL, mp, left_click, hover_bg, fg_del, fg_dis)) {
                b->modal = SFTP_MODAL_DELETE;
                snprintf(b->modal_input, sizeof b->modal_input, "%s", ce->name);
                tf_sftp_child_path(b->directory, ce->name, b->modal_target, sizeof b->modal_target);
                close_ctx = true;
            }
        cui_box_end(ui);
        cui_box_end(ui);
        if (close_ctx) b->ctx_open = false;
    }

    cui_box_end(ui); /* stack */

    /* Modals: New file, New folder, Rename, Delete */
    if (b->modal == SFTP_MODAL_NEW_FILE || b->modal == SFTP_MODAL_NEW_DIR || b->modal == SFTP_MODAL_RENAME) {
        bool mopen = true;
        const char *mtitle = (b->modal == SFTP_MODAL_NEW_FILE) ? "New file"
                           : (b->modal == SFTP_MODAL_NEW_DIR)  ? "New folder"
                                                               : "Rename entry";
        const char *ok_lbl = (b->modal == SFTP_MODAL_RENAME) ? "Rename" : "Create";
        cui_dialog(ui, mtitle, &mopen, .width = 380.0f) {
            int fl = cui_input(ui, "sftp-modal-name", b->modal_input, sizeof b->modal_input,
                               .placeholder = "Name", .width = CUI_FILL);
            if (b->modal_error[0]) cui_text(ui, b->modal_error, .color = CUI_COLOR_DANGER, .size = 12.0f);
            bool submit = (fl & CUI_SUBMITTED) != 0;
            cui_dialog_footer(ui) {
                if (cui_button(ui, "Cancel", .variant = CUI_BUTTON_GHOST)) mopen = false;
                if (cui_button(ui, ok_lbl, .variant = CUI_BUTTON_PRIMARY)) submit = true;
            }
            if (submit) {
                char dest[1024];
                if (!tf_sftp_child_path(b->directory, b->modal_input, dest, sizeof dest)) {
                    snprintf(b->modal_error, sizeof b->modal_error, "Enter a valid filename (no slashes, '.', or '..').");
                } else {
                    if (b->modal == SFTP_MODAL_NEW_FILE) spawn_job(b, SFTP_JOB_CREATE_FILE, dest, NULL, NULL, 0);
                    else if (b->modal == SFTP_MODAL_NEW_DIR) spawn_job(b, SFTP_JOB_CREATE_DIR, dest, NULL, NULL, 0);
                    else spawn_job(b, SFTP_JOB_RENAME, b->modal_target, dest, NULL, 0);
                    mopen = false;
                }
            }
        }
        if (!mopen) b->modal = SFTP_MODAL_NONE;
    } else if (b->modal == SFTP_MODAL_DELETE) {
        bool mopen = true;
        char title[300];
        snprintf(title, sizeof title, "Delete “%s”?", b->modal_input);
        cui_dialog(ui, title, &mopen, .width = 400.0f) {
            cui_secondary(ui, "This permanently deletes the selected item (folders are deleted recursively; symbolic links are removed without deleting their targets).");
            cui_dialog_footer(ui) {
                if (cui_button(ui, "Cancel", .variant = CUI_BUTTON_GHOST)) mopen = false;
                if (cui_button(ui, "Delete", .variant = CUI_BUTTON_DANGER)) {
                    spawn_job(b, SFTP_JOB_DELETE, b->modal_target, NULL, NULL, 0);
                    mopen = false;
                }
            }
        }
        if (!mopen) b->modal = SFTP_MODAL_NONE;
    }
    if (b->job) cui_request_wakeup(ui, 0.05f);
}
