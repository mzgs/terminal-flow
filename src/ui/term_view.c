#include "term_view.h"
#include "app_config.h"
#include "links.h"
#include "platform.h"
#include "selection_actions.h"
#include <cui/cui_app.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <pthread.h>
#endif

static uint64_t g_next_pane_uid = 1;

static bool is_unix_pane(const tf_pane *pane) {
#ifdef _WIN32
    return pane && pane->kind == TF_TAB_SSH;
#else
    (void)pane;
    return true;
#endif
}

static bool is_known_unix_shell(const char *exe) {
    static const char *const shells[] = {
        "sh", "bash", "zsh", "fish", "dash", "ksh", "ksh93", "csh", "tcsh", "nu", "xonsh"
    };
    if (!exe || !exe[0]) return false;
    for (size_t i = 0; i < sizeof(shells) / sizeof(shells[0]); ++i) {
        if (strcmp(exe, shells[i]) == 0) return true;
    }
    return false;
}

/* Scan raw PTY output for DECSET 2004 enable/disable (\x1b[?2004h / \x1b[?2004l) across chunk boundaries. */
static void scan_decset_2004(tf_pane *pane, const char *data, size_t len) {
    static const char on_seq[] = "\x1b[?2004h";
    static const char off_seq[] = "\x1b[?2004l";
    char window[16 + 256];
    size_t off = 0;
    while (off < len) {
        size_t chunk = len - off;
        if (chunk > 256) chunk = 256;
        memcpy(window, pane->decset_tail, pane->decset_tail_len);
        memcpy(window + pane->decset_tail_len, data + off, chunk);
        size_t total = pane->decset_tail_len + chunk;

        for (size_t i = 0; i + 8 <= total; ++i) {
            if (memcmp(window + i, on_seq, 8) == 0) pane->bracketed_paste = true;
            else if (memcmp(window + i, off_seq, 8) == 0) pane->bracketed_paste = false;
        }
        size_t keep = total < 7 ? total : 7;
        memcpy(pane->decset_tail, window + total - keep, keep);
        pane->decset_tail_len = keep;
        off += chunk;
    }
}

static void on_pane_cwd(void *user, const char *cwd) {
    tf_pane *pane = (tf_pane *)user;
    if (!pane || !cwd || !cwd[0]) return;
    snprintf(pane->cwd, sizeof pane->cwd, "%s", cwd);
    if (pane->connecting) pane->connecting = false;
}

static void on_pane_output(void *user, const char *data, size_t len) {
    tf_pane *pane = (tf_pane *)user;
    if (!pane || !data || len == 0) return;
    scan_decset_2004(pane, data, len);
    if (pane->kind == TF_TAB_SSH) {
        tf_host_key_recovery_observe(&pane->host_key_recovery, data, len);
    }
}

static void on_pane_exit(void *user, int exit_code) {
    tf_pane *pane = (tf_pane *)user;
    if (!pane) return;
    pane->connecting = false;
    if (pane->kind == TF_TAB_SSH && exit_code != 0 && !pane->closed_cleanly) {
        if (pane->host_key_recovery.pending) {
            pane->reconnect_at = pane->now_time;
            tf_pane_set_status(pane, "SSH host key changed — reconnecting once…", 5.0);
        } else {
            pane->reconnect_at = pane->now_time + 5.0;
            char msg[160];
            snprintf(msg, sizeof msg, "SSH exited (%d) · Automatic retry in 5s while active", exit_code);
            tf_pane_set_status(pane, msg, 5.0);
        }
        return;
    }
    char msg[128];
    snprintf(msg, sizeof msg, "Process exited (%d). Press Restart to start a new shell.", exit_code);
    tf_pane_set_status(pane, msg, 4.0);
}

static bool on_pane_key(void *user, cui_key key, int mods) {
    tf_pane *pane = (tf_pane *)user;
    if (!pane || !pane->session) return false;

    /* Escape closes Find bar first, then clears selection, else passes to PTY. */
    if (key == CUI_KEY_ESCAPE && mods == 0) {
        if (pane->search_open) {
            pane->search_open = false;
            cui_vterm_search_clear(pane->session);
            return true;
        }
        if (cui_vterm_has_selection(pane->session)) {
            cui_vterm_clear_selection(pane->session);
            return true;
        }
        return false;
    }

    /* Shift+PageUp/PageDown/Home/End scrollback navigation. */
    if ((mods & CUI_MOD_SHIFT) && !(mods & (CUI_MOD_CTRL | CUI_MOD_ALT | CUI_MOD_SUPER))) {
        int page = cui_vterm_rows(pane->session);
        if (page < 1) page = 24;
        if (key == CUI_KEY_PAGE_UP) { cui_vterm_scroll_lines(pane->session, page); return true; }
        if (key == CUI_KEY_PAGE_DOWN) { cui_vterm_scroll_lines(pane->session, -page); return true; }
        if (key == CUI_KEY_HOME) { cui_vterm_scroll_to_top(pane->session); return true; }
        if (key == CUI_KEY_END) { cui_vterm_scroll_to_bottom(pane->session); return true; }
    }

    /* Unix Ctrl+D root-shell protection: never exit an idle root shell accidentally. */
#ifndef _WIN32
    if (pane->kind == TF_TAB_LOCAL && key == CUI_KEY_D && mods == CUI_MOD_CTRL) {
        int child = cui_vterm_child_pid(pane->session);
        int fg = cui_vterm_fg_pid(pane->session);
        if (child > 0 && fg == child) {
            char exe[128];
            if (app_process_exe_name(child, exe, sizeof exe) && is_known_unix_shell(exe)) {
                return true;
            }
        }
    }
#endif
    return false;
}

tf_pane *tf_pane_create_local(const char *cwd, float font_scale, const char *custom_title) {
    tf_pane *pane = (tf_pane *)calloc(1, sizeof *pane);
    if (!pane) return NULL;
    pane->uid = g_next_pane_uid++;
    pane->kind = TF_TAB_LOCAL;
    pane->font_scale = (isfinite(font_scale) && font_scale >= TF_FONT_SCALE_MIN && font_scale <= TF_FONT_SCALE_MAX)
                           ? font_scale : 1.0f;
    if (custom_title && custom_title[0]) {
        snprintf(pane->custom_title, sizeof pane->custom_title, "%s", custom_title);
    }

    char start_dir[1024] = {0};
    if (cwd && cwd[0]) {
        char expanded[1024];
        if (app_expand_tilde(cwd, expanded, sizeof expanded) && app_is_directory(expanded)) {
            snprintf(start_dir, sizeof start_dir, "%s", expanded);
        }
    }
    if (!start_dir[0]) app_home_dir(start_dir, sizeof start_dir);
    snprintf(pane->cwd, sizeof pane->cwd, "%s", start_dir);

    char ver_env[64];
    snprintf(ver_env, sizeof ver_env, "TERM_PROGRAM_VERSION=%s", APP_VERSION);
    const char *env[] = {
        "TERM_PROGRAM=local-terminal",
        ver_env,
        NULL
    };

    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.cwd = start_dir[0] ? start_dir : NULL;
    d.env = env;
    d.cols = 80;
    d.rows = 24;
    d.scrollback_lines = 3500;
    d.app = cui_app_current();
    d.user = pane;
    d.on_cwd = on_pane_cwd;
    d.on_output = on_pane_output;
    d.on_exit = on_pane_exit;

    pane->session = cui_vterm_create(&d);
    if (!pane->session) {
        /* Fallback to headless session displaying error banner so tab remains usable. */
        d.no_pty = true;
        pane->session = cui_vterm_create(&d);
        if (!pane->session) {
            free(pane);
            return NULL;
        }
        tf_pane_set_status(pane, "Couldn’t start local shell.", 6.0);
    }
    return pane;
}

tf_pane *tf_pane_create_ssh(const tf_ssh_profile *profile, const char *remote_dir, float font_scale) {
    if (!profile) return NULL;
    tf_pane *pane = (tf_pane *)calloc(1, sizeof *pane);
    if (!pane) return NULL;
    pane->uid = g_next_pane_uid++;
    pane->kind = TF_TAB_SSH;
    snprintf(pane->profile_id, sizeof pane->profile_id, "%s", profile->id);
    pane->ssh_profile = *profile;
    pane->has_ssh_profile = true;
    pane->font_scale = (isfinite(font_scale) && font_scale >= TF_FONT_SCALE_MIN && font_scale <= TF_FONT_SCALE_MAX)
                           ? font_scale : 1.0f;
    if (remote_dir && remote_dir[0]) {
        snprintf(pane->cwd, sizeof pane->cwd, "%s", remote_dir);
    } else if (profile->remote_directory[0]) {
        snprintf(pane->cwd, sizeof pane->cwd, "%s", profile->remote_directory);
    }
    tf_host_key_recovery_init(&pane->host_key_recovery);
    pane->browser = tf_sftp_browser_create(profile);
    pane->transfer_progress = tf_sftp_progress_create();

    tf_ssh_command cmd;
    char err[256] = {0};
    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.cols = 80;
    d.rows = 24;
    d.scrollback_lines = 3500;
    d.app = cui_app_current();
    d.user = pane;
    d.on_cwd = on_pane_cwd;
    d.on_output = on_pane_output;
    d.on_exit = on_pane_exit;

    if (tf_ssh_build_command(profile, false, pane->cwd[0] ? pane->cwd : NULL, &cmd, err, sizeof err)) {
        d.shell = cmd.argv[0];
        d.argv = (const char *const *)cmd.argv;
        d.env = (const char *const *)cmd.env;
        pane->connecting = true;
        pane->session = cui_vterm_create(&d);
        tf_ssh_command_free(&cmd);
    }

    if (!pane->session) {
        d.shell = NULL;
        d.argv = NULL;
        d.env = NULL;
        d.no_pty = true;
        pane->connecting = false;
        pane->session = cui_vterm_create(&d);
        if (!pane->session) {
            tf_pane_destroy(pane);
            return NULL;
        }
        char banner[320];
        snprintf(banner, sizeof banner, "Couldn’t connect to %s: %s\r\n",
                 profile->name, err[0] ? err : "SSH launch failed");
        cui_vterm_feed(pane->session, banner, strlen(banner));
        tf_pane_set_status(pane, err[0] ? err : "SSH connection failed", 6.0);
    }
    return pane;
}

void tf_pane_destroy(tf_pane *pane) {
    if (!pane) return;
    pane->closed_cleanly = true;
    pane->transfer_rev++;
    if (pane->browser) {
        tf_sftp_browser_destroy(pane->browser);
        pane->browser = NULL;
    }
    if (pane->transfer_progress) {
        tf_sftp_progress_destroy(pane->transfer_progress);
        pane->transfer_progress = NULL;
    }
    if (pane->session) {
        cui_vterm_destroy(pane->session);
        pane->session = NULL;
    }
    free(pane->ctx_sel);
    pane->ctx_sel = NULL;
    free(pane);
}

void tf_pane_configure_ssh(tf_pane *pane, const tf_ssh_profile *profile) {
    if (!pane || pane->kind != TF_TAB_SSH) return;
    if (!profile) {
        pane->has_ssh_profile = false;
        pane->reconnect_at = 0.0;
        if (pane->browser) {
            tf_sftp_browser_destroy(pane->browser);
            pane->browser = NULL;
        }
        return;
    }
    pane->ssh_profile = *profile;
    pane->has_ssh_profile = true;
    if (pane->browser) tf_sftp_browser_configure(pane->browser, profile);
    else pane->browser = tf_sftp_browser_create(profile);
}

bool tf_pane_reconnect_ssh(tf_pane *pane) {
    if (!pane || pane->kind != TF_TAB_SSH || !pane->session) return false;
    pane->reconnect_at = 0.0;
    if (!pane->has_ssh_profile) {
        const char *msg = "\r\nSSH profile was deleted.\r\n";
        cui_vterm_feed(pane->session, msg, strlen(msg));
        tf_pane_set_status(pane, "SSH profile was deleted.", 5.0);
        return false;
    }

    if (tf_host_key_recovery_take_pending(&pane->host_key_recovery)) {
        const char *notice = "\r\nSSH host key changed. Removing the saved key and reconnecting once.\r\n";
        cui_vterm_feed(pane->session, notice, strlen(notice));
        char kerr[128] = {0};
        tf_ssh_remove_known_host(pane->ssh_profile.host, pane->ssh_profile.port, kerr, sizeof kerr);
    }

    int cr = 0, cc = 0;
    bool vis = false;
    cui_vterm_cursor_pos(pane->session, &cr, &cc, &vis);
    if (cc != 0) cui_vterm_feed(pane->session, "\r\n", 2);

    tf_ssh_command cmd;
    char err[256] = {0};
    if (!tf_ssh_build_command(&pane->ssh_profile, false, pane->cwd[0] ? pane->cwd : NULL,
                              &cmd, err, sizeof err)) {
        tf_pane_set_status(pane, err[0] ? err : "SSH reconnect failed", 5.0);
        return false;
    }

    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.shell = cmd.argv[0];
    d.argv = (const char *const *)cmd.argv;
    d.env = (const char *const *)cmd.env;
    d.cols = cui_vterm_cols(pane->session);
    d.rows = cui_vterm_rows(pane->session);
    d.scrollback_lines = 3500;
    d.app = cui_app_current();
    d.user = pane;
    d.on_cwd = on_pane_cwd;
    d.on_output = on_pane_output;
    d.on_exit = on_pane_exit;

    pane->connecting = true;
    pane->bracketed_paste = false;
    bool ok = cui_vterm_restart_keep_screen(pane->session, &d);
    tf_ssh_command_free(&cmd);
    if (!ok) {
        pane->connecting = false;
        pane->reconnect_at = pane->now_time + 5.0;
        tf_pane_set_status(pane, "SSH reconnect failed · Retrying in 5s while active", 5.0);
    }
    return ok;
}

typedef struct {
    tf_pane *pane;
    tf_sftp_conn *conn;
    tf_sftp_progress *progress;
    uint64_t rev;
    bool is_upload;
    char remote_path[1024];
    char local_dest[1024];
    char **paths;
    int path_count;
} pane_xfer_args;

#ifdef _WIN32
static DWORD WINAPI pane_xfer_worker(LPVOID param) {
#else
static void *pane_xfer_worker(void *param) {
#endif
    pane_xfer_args *a = (pane_xfer_args *)param;
    char err[256] = {0};
    bool ok = false;
    if (a->is_upload) {
        ok = tf_sftp_upload(a->conn, a->remote_path, (const char *const *)a->paths, a->path_count,
                            a->progress, err, sizeof err);
    } else {
        ok = tf_sftp_download_to(a->conn, a->remote_path, a->local_dest, a->progress, err, sizeof err);
    }
    if (a->pane->transfer_rev == a->rev) {
        a->pane->transfer_ok = ok;
        if (ok) {
            snprintf(a->pane->transfer_done_msg, sizeof a->pane->transfer_done_msg,
                     a->is_upload ? "Upload complete." : "Downloaded to %s", a->local_dest);
        } else {
            snprintf(a->pane->transfer_done_msg, sizeof a->pane->transfer_done_msg, "%s",
                     err[0] ? err : "Transfer failed.");
        }
        a->pane->transfer_done = true;
    }
    cui_app *app = cui_app_current();
    if (app) cui_app_wakeup(app);
    for (int i = 0; i < a->path_count; ++i) free(a->paths[i]);
    free(a->paths);
    free(a);
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

void tf_pane_start_ssh_upload(tf_pane *pane, const char *const *local_paths, int count) {
    if (!pane || pane->kind != TF_TAB_SSH || !pane->browser || !local_paths || count <= 0) return;
    if (pane->transfer_active) {
        tf_pane_set_status(pane, "Another transfer is already in progress.", 3.0);
        return;
    }
    const char *osc7 = pane->session ? cui_vterm_cwd(pane->session) : "";
    if (!osc7 || osc7[0] != '/') {
        tf_pane_set_status(pane, "Waiting for remote shell directory (OSC 7) before uploading.", 4.0);
        return;
    }
    pane_xfer_args *a = (pane_xfer_args *)calloc(1, sizeof *a);
    if (!a) return;
    a->pane = pane;
    a->conn = tf_sftp_browser_conn(pane->browser);
    a->progress = pane->transfer_progress;
    a->rev = ++pane->transfer_rev;
    a->is_upload = true;
    snprintf(a->remote_path, sizeof a->remote_path, "%s", osc7);
    a->paths = (char **)calloc((size_t)count, sizeof(char *));
    if (!a->paths) { free(a); return; }
    for (int i = 0; i < count; ++i) {
        size_t n = strlen(local_paths[i]) + 1;
        a->paths[i] = (char *)malloc(n);
        if (a->paths[i]) { memcpy(a->paths[i], local_paths[i], n); a->path_count++; }
    }
    pane->transfer_active = true;
    pane->transfer_done = false;
    pane->transfer_pct = 0;
    snprintf(pane->transfer_label, sizeof pane->transfer_label, "Uploading…");

#ifdef _WIN32
    HANDLE th = CreateThread(NULL, 0, pane_xfer_worker, a, 0, NULL);
    if (th) CloseHandle(th);
    else { pane->transfer_active = false; free(a); }
#else
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, pane_xfer_worker, a) != 0) {
        pane->transfer_active = false;
        free(a);
    }
    pthread_attr_destroy(&attr);
#endif
}

void tf_pane_start_ssh_download(tf_pane *pane, const char *remote_path) {
    if (!pane || pane->kind != TF_TAB_SSH || !pane->browser || !remote_path || remote_path[0] != '/') return;
    if (pane->transfer_active) {
        tf_pane_set_status(pane, "Another transfer is already in progress.", 3.0);
        return;
    }
    char dl_dir[1024];
    if (!app_downloads_dir(dl_dir, sizeof dl_dir)) {
        tf_pane_set_status(pane, "Couldn’t locate Downloads folder.", 4.0);
        return;
    }
    const char *base = strrchr(remote_path, '/');
    base = (base && base[1]) ? base + 1 : "download";

    pane_xfer_args *a = (pane_xfer_args *)calloc(1, sizeof *a);
    if (!a) return;
    a->pane = pane;
    a->conn = tf_sftp_browser_conn(pane->browser);
    a->progress = pane->transfer_progress;
    a->rev = ++pane->transfer_rev;
    a->is_upload = false;
    snprintf(a->remote_path, sizeof a->remote_path, "%s", remote_path);
    snprintf(a->local_dest, sizeof a->local_dest, "%s/%s", dl_dir, base);

    pane->transfer_active = true;
    pane->transfer_done = false;
    pane->transfer_pct = 0;
    snprintf(pane->transfer_label, sizeof pane->transfer_label, "Downloading %s…", base);

#ifdef _WIN32
    HANDLE th = CreateThread(NULL, 0, pane_xfer_worker, a, 0, NULL);
    if (th) CloseHandle(th);
    else { pane->transfer_active = false; free(a); }
#else
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, pane_xfer_worker, a) != 0) {
        pane->transfer_active = false;
        free(a);
    }
    pthread_attr_destroy(&attr);
#endif
}

void tf_pane_cancel_transfer(tf_pane *pane) {
    if (!pane || !pane->transfer_active) return;
    pane->transfer_rev++;
    pane->transfer_active = false;
    pane->transfer_done = false;
    if (pane->browser) tf_sftp_conn_cancel(tf_sftp_browser_conn(pane->browser));
    tf_pane_set_status(pane, "Transfer cancelled.", 3.0);
}

tf_pane_status tf_pane_get_status(const tf_pane *pane) {
    if (!pane || !pane->session) return TF_PANE_CLOSED;
    if (pane->connecting) return TF_PANE_CONNECTING;
    if (pane->reconnect_at > 0.0) return TF_PANE_RECONNECTING;
    return cui_vterm_is_running(pane->session) ? TF_PANE_READY : TF_PANE_CLOSED;
}

void tf_pane_set_status(tf_pane *pane, const char *msg, double duration_sec) {
    if (!pane) return;
    snprintf(pane->status_msg, sizeof pane->status_msg, "%s", msg ? msg : "");
    pane->status_until = pane->now_time + (duration_sec > 0.0 ? duration_sec : 4.0);
}

void tf_pane_show_status_bar(tf_pane *pane, double duration_sec) {
    if (!pane) return;
    pane->status_until = pane->now_time + (duration_sec > 0.0 ? duration_sec : 4.0);
}

const char *tf_pane_current_dir(const tf_pane *pane) {
    if (!pane) return "";
    if (pane->session) {
        const char *osc7 = cui_vterm_cwd(pane->session);
        if (osc7 && osc7[0]) return osc7;
    }
    return pane->cwd;
}

void tf_sanitize_restored_line(const char *in, char *out, size_t out_cap) {
    if (!out || out_cap == 0) return;
    if (!in) { out[0] = '\0'; return; }
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && n + 1 < out_cap; ++p) {
        if (*p == '\t' || (*p >= 0x20 && *p != 0x7f)) {
            out[n++] = (char)*p;
        }
    }
    out[n] = '\0';
}

bool tf_pane_capture_output(const tf_pane *pane, char ***out_lines, int *out_count) {
    if (out_lines) *out_lines = NULL;
    if (out_count) *out_count = 0;
    if (!pane || !pane->session || pane->kind != TF_TAB_LOCAL) return true;
    if (cui_vterm_is_alt_screen(pane->session)) return true;

    int sb = cui_vterm_scrollback_count(pane->session);
    int rows = cui_vterm_rows(pane->session);
    int cur_row = 0, cur_col = 0;
    bool cur_vis = false;
    cui_vterm_cursor_pos(pane->session, &cur_row, &cur_col, &cur_vis);
    bool running = cui_vterm_is_running(pane->session);

    /* Stop before live prompt row when running so restarts don't duplicate prompts. */
    int screen_end = running ? cur_row : rows;
    if (screen_end < 0) screen_end = 0;
    if (screen_end > rows) screen_end = rows;

    int total = sb + screen_end;
    int start = total > TF_SESSION_MAX_OUTPUT_LINES ? total - TF_SESSION_MAX_OUTPUT_LINES : 0;
    int keep = total - start;
    if (keep <= 0) return true;

    char **arr = (char **)calloc((size_t)keep, sizeof(char *));
    if (!arr) return false;
    int count = 0;
    for (int i = start; i < total; ++i) {
        char *line = (i < sb)
                         ? cui_vterm_get_scrollback_line(pane->session, i)
                         : cui_vterm_get_line_text(pane->session, i - sb);
        if (!line) {
            line = (char *)calloc(1, 1);
            if (!line) break;
        }
        arr[count++] = line;
    }

    /* Strip trailing empty lines and duplicate copies of the live cursor line. */
    char *cursor_line = running ? cui_vterm_get_line_text(pane->session, cur_row) : NULL;
    while (count > 0) {
        const char *last = arr[count - 1];
        bool empty = (!last || last[0] == '\0');
        bool dup_prompt = (cursor_line && cursor_line[0] && last && strcmp(last, cursor_line) == 0);
        if (!empty && !dup_prompt) break;
        free(arr[--count]);
    }
    free(cursor_line);

    if (count == 0) {
        free(arr);
        arr = NULL;
    }
    *out_lines = arr;
    *out_count = count;
    return true;
}

void tf_pane_restore_output(tf_pane *pane, char *const *lines, int count, float scroll_offset) {
    if (!pane || !pane->session || !lines || count <= 0) return;
    char safe[4096];
    for (int i = 0; i < count; ++i) {
        tf_sanitize_restored_line(lines[i], safe, sizeof safe);
        size_t len = strlen(safe);
        if (len > 0) cui_vterm_feed(pane->session, safe, len);
        cui_vterm_feed(pane->session, "\r\n", 2);
    }
    if (isfinite(scroll_offset) && scroll_offset >= 1.0f) {
        cui_vterm_scroll_lines(pane->session, (int)lroundf(scroll_offset));
    }
}

static void pane_vterm_id(const tf_pane *pane, char out[32]) {
    snprintf(out, 32, "tf-vt-%llu", (unsigned long long)pane->uid);
}

void tf_pane_focus(tf_pane *pane, cui_ctx *ui) {
    if (!pane || !ui) return;
    char id[32];
    pane_vterm_id(pane, id);
    cui_set_focus(ui, cui_make_id(ui, id));
}

void tf_pane_open_find(tf_pane *pane) {
    if (!pane) return;
    pane->search_open = true;
    pane->search_focus_pending = true;
    if (pane->session && pane->search_buf[0]) {
        cui_vterm_search(pane->session, pane->search_buf, false);
    }
}

void tf_pane_close_find(tf_pane *pane, cui_ctx *ui) {
    if (!pane) return;
    pane->search_open = false;
    pane->search_focus_pending = false;
    if (pane->session) cui_vterm_search_clear(pane->session);
    if (ui) tf_pane_focus(pane, ui);
}

void tf_pane_find_next(tf_pane *pane) {
    if (pane && pane->session && pane->search_open) cui_vterm_search_next(pane->session);
}

void tf_pane_find_prev(tf_pane *pane) {
    if (pane && pane->session && pane->search_open) cui_vterm_search_prev(pane->session);
}

void tf_pane_copy(tf_pane *pane, cui_ctx *ui) {
    if (!pane || !pane->session || !ui) return;
    char *txt = cui_vterm_copy_selection(pane->session);
    if (txt) {
        cui_clipboard_set(ui, txt);
        free(txt);
    }
}

void tf_pane_copy_screen(tf_pane *pane, cui_ctx *ui) {
    if (!pane || !pane->session || !ui) return;
    char *txt = cui_vterm_copy_screen(pane->session);
    if (txt) {
        cui_clipboard_set(ui, txt);
        free(txt);
    }
}

void tf_pane_paste(tf_pane *pane, cui_ctx *ui) {
    if (!pane || !pane->session || !ui) return;
    const char *clip = cui_clipboard_get(ui);
    if (clip && clip[0]) {
        cui_vterm_scroll_to_bottom(pane->session);
        cui_vterm_paste(pane->session, clip);
    }
}

void tf_pane_select_all(tf_pane *pane) {
    if (pane && pane->session) cui_vterm_select_all(pane->session);
}

void tf_pane_clear(tf_pane *pane) {
    if (pane && pane->session) cui_vterm_clear(pane->session, true);
}

void tf_pane_restart(tf_pane *pane) {
    if (!pane || !pane->session) return;
    if (pane->kind == TF_TAB_SSH) {
        tf_pane_reconnect_ssh(pane);
        return;
    }
    pane->reconnect_at = 0.0;
    pane->bracketed_paste = false;
    if (cui_vterm_restart(pane->session, NULL)) {
        tf_pane_set_status(pane, "Restarted shell.", 3.0);
    } else {
        tf_pane_set_status(pane, "Couldn’t restart shell.", 4.0);
    }
}

void tf_pane_zoom(tf_pane *pane, float delta) {
    if (!pane) return;
    float next = pane->font_scale + delta;
    if (next < TF_FONT_SCALE_MIN) next = TF_FONT_SCALE_MIN;
    if (next > TF_FONT_SCALE_MAX) next = TF_FONT_SCALE_MAX;
    pane->font_scale = roundf(next * 10.0f) / 10.0f;
}

void tf_pane_reset_zoom(tf_pane *pane) {
    if (pane) pane->font_scale = 1.0f;
}

void tf_pane_send_command(tf_pane *pane, const char *command) {
    if (!pane || !pane->session || !command || !command[0]) return;
    if (!cui_vterm_is_running(pane->session)) return;
    cui_vterm_scroll_to_bottom(pane->session);
    cui_vterm_paste(pane->session, command);
    cui_vterm_write(pane->session, "\r", 1);
}

static size_t utf8_char_count(const char *s) {
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        if ((*p & 0xc0u) != 0x80u) n++;
    }
    return n;
}

bool tf_pane_send_quick_command(tf_pane *pane, const char *command) {
    if (!pane || !pane->session || !command || !command[0]) return false;
    if (!cui_vterm_is_running(pane->session) || pane->connecting) return false;

    const char *marker = strchr(command, '$');
    if (!marker) {
        tf_pane_send_command(pane, command);
        return true;
    }

    /* Multiline quick command with $ marker requires bracketed paste so shell doesn't run early. */
    if ((strchr(command, '\n') || strchr(command, '\r')) && !pane->bracketed_paste) {
        tf_pane_set_status(pane, "Multiline quick commands with $ require bracketed paste.", 4.0);
        return false;
    }

    size_t before_len = (size_t)(marker - command);
    const char *after = marker + 1;
    size_t after_len = strlen(after);
    char *joined = (char *)malloc(before_len + after_len + 1);
    if (!joined) return false;
    if (before_len > 0) memcpy(joined, command, before_len);
    if (after_len > 0) memcpy(joined + before_len, after, after_len);
    joined[before_len + after_len] = '\0';

    cui_vterm_scroll_to_bottom(pane->session);
    cui_vterm_paste(pane->session, joined);
    free(joined);

    size_t left_steps = utf8_char_count(after);
    if (left_steps > 0) {
        for (size_t i = 0; i < left_steps; ++i) {
            cui_vterm_write(pane->session, "\x1b[D", 3);
        }
    } else {
        /* Clear paste highlight when $ is at end of command. */
        cui_vterm_write(pane->session, "\x1b[D\x1b[C", 6);
    }
    return true;
}

typedef struct {
    tf_pane_selection_caps caps;
    bool is_url;
    bool has_path;
    bool can_extract_cmd;
    bool can_run_cmd;
    tf_link_target link_t;
    char resolved_path[1024];
    char archive_cmd[8192];
    char run_cmd[2200];
    char *raw_sel;
} pane_sel_info;

static void inspect_selection_text(const tf_pane *pane, const char *sel, pane_sel_info *info) {
    memset(info, 0, sizeof *info);
    if (!pane || !pane->session || !sel || !sel[0]) return;

    bool running = cui_vterm_is_running(pane->session);
    bool unix_pane = is_unix_pane(pane);
    info->caps.has_selection = true;
    info->caps.can_search = true;

    if (tf_link_parse(sel, &info->link_t)) {
        if (info->link_t.kind == TF_LINK_URL) {
            info->is_url = true;
            info->caps.can_open = true;
        } else if (info->link_t.kind == TF_LINK_FILE) {
            char link_resolved[1024];
            if (tf_resolve_selected_path(info->link_t.target, tf_pane_current_dir(pane),
                                         pane->kind == TF_TAB_SSH, link_resolved, sizeof link_resolved)) {
                info->caps.can_open = true;
            }
        }
    }

    info->has_path = tf_resolve_selected_path(sel, tf_pane_current_dir(pane),
                                              pane->kind == TF_TAB_SSH,
                                              info->resolved_path, sizeof info->resolved_path);
    info->caps.can_edit = info->has_path;
    info->caps.can_download = (pane->kind == TF_TAB_SSH) && running &&
                              !pane->transfer_active && info->has_path;

    char cleaned[1024] = {0};
    if (tf_selected_path_clean(sel, cleaned, sizeof cleaned)) {
        info->can_extract_cmd = tf_extract_archive_command(cleaned, unix_pane,
                                                           info->archive_cmd, sizeof info->archive_cmd);
        info->can_run_cmd = tf_run_script_command(cleaned, unix_pane,
                                                  info->run_cmd, sizeof info->run_cmd);
        info->caps.can_extract = info->can_extract_cmd && running;
        info->caps.can_run = info->can_run_cmd && running;
    }
}

static void inspect_selection(const tf_pane *pane, bool keep_raw, pane_sel_info *info) {
    memset(info, 0, sizeof *info);
    if (!pane || !pane->session || !cui_vterm_has_selection(pane->session)) return;
    char *sel = cui_vterm_copy_selection(pane->session);
    if (!sel || !sel[0]) {
        free(sel);
        return;
    }
    inspect_selection_text(pane, sel, info);
    if (keep_raw) info->raw_sel = sel;
    else free(sel);
}

static bool ctx_pt_in_rect(cui_vec2 p, cui_rect r) {
    return r.w > 0.0f && r.h > 0.0f &&
           p.x >= r.x && p.x <= r.x + r.w &&
           p.y >= r.y && p.y <= r.y + r.h;
}

static bool ctx_menu_row(cui_ctx *ui, const char *id, const char *icon, const char *label,
                         bool disabled, cui_vec2 mp, bool left_click,
                         cui_color hover_bg, cui_color fg, cui_color fg_disabled) {
    cui_id rid = cui_make_id(ui, id);
    cui_rect r = cui_get_rect(ui, rid);
    bool hovered = !disabled && ctx_pt_in_rect(mp, r);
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
    cui_color tc = disabled ? fg_disabled : fg;
    if (icon) cui_icon(ui, icon, 13.0f, tc);
    cui_text(ui, label, .font = CUI_FONT_BODY, .size = 12.5f, .color = tc, .line_height = 1.2f);
    cui_box_end(ui);
    return hovered && left_click;
}

static void ctx_menu_sep(cui_ctx *ui, cui_color col) {
    cui_box_begin(ui, &(cui_box){ .width = CUI_FILL, .pad_y = 3.0f });
    cui_box_begin(ui, &(cui_box){ .width = CUI_FILL, .height = CUI_PX(1), .bg = col });
    cui_box_end(ui);
    cui_box_end(ui);
}

static void close_pane_ctx(tf_pane *pane) {
    pane->ctx_open = false;
    free(pane->ctx_sel);
    pane->ctx_sel = NULL;
}

void tf_pane_selection_query(const tf_pane *pane, tf_pane_selection_caps *out) {
    if (!out) return;
    pane_sel_info info;
    inspect_selection(pane, false, &info);
    *out = info.caps;
}

void tf_pane_open_selection(tf_pane *pane, const tf_pane_hooks *hooks, void *hook_user) {
    if (!pane || !pane->session) return;
    char *sel = cui_vterm_copy_selection(pane->session);
    if (!sel) return;
    tf_link_target target;
    if (tf_link_parse(sel, &target)) {
        if (target.kind == TF_LINK_URL) {
            cui_app_open_url(target.target);
        } else if (target.kind == TF_LINK_FILE) {
            char resolved[1024];
            if (tf_resolve_selected_path(target.target, tf_pane_current_dir(pane),
                                         pane->kind == TF_TAB_SSH, resolved, sizeof resolved)) {
                if (hooks && hooks->on_edit_file) {
                    hooks->on_edit_file(hook_user, pane, resolved);
                } else {
                    tf_pane_set_status(pane, "Built-in file editor not wired yet.", 3.0);
                }
            }
        }
    }
    free(sel);
}

void tf_pane_download_selection(tf_pane *pane, const tf_pane_hooks *hooks, void *hook_user) {
    pane_sel_info info;
    inspect_selection(pane, false, &info);
    if (!info.caps.can_download) return;
    if (hooks && hooks->on_download_file)
        hooks->on_download_file(hook_user, pane, info.resolved_path);
    else
        tf_pane_start_ssh_download(pane, info.resolved_path);
}

void tf_pane_edit_selection(tf_pane *pane, const tf_pane_hooks *hooks, void *hook_user) {
    pane_sel_info info;
    inspect_selection(pane, false, &info);
    if (!info.caps.can_edit) return;
    if (hooks && hooks->on_edit_file)
        hooks->on_edit_file(hook_user, pane, info.resolved_path);
    else
        tf_pane_set_status(pane, "Built-in file editor not wired yet.", 3.0);
}

void tf_pane_extract_selection(tf_pane *pane) {
    pane_sel_info info;
    inspect_selection(pane, false, &info);
    if (info.caps.can_extract) tf_pane_send_command(pane, info.archive_cmd);
}

void tf_pane_run_selection(tf_pane *pane) {
    pane_sel_info info;
    inspect_selection(pane, false, &info);
    if (info.caps.can_run) tf_pane_send_command(pane, info.run_cmd);
}

void tf_pane_search_selection(tf_pane *pane) {
    pane_sel_info info;
    inspect_selection(pane, true, &info);
    if (info.raw_sel) {
        char gurl[2048];
        if (tf_google_search_url(info.raw_sel, gurl, sizeof gurl)) cui_app_open_url(gurl);
        free(info.raw_sel);
    }
}

void tf_pane_draw(tf_pane *pane, cui_ctx *ui, const app_settings *settings,
                  tf_font_cache *fonts, bool is_active_pane,
                  const tf_pane_hooks *hooks, void *hook_user) {
    if (!pane || !pane->session || !ui || !settings) return;
    double now = cui_time(ui);
    pane->now_time = now;
    pane->clicked_this_frame = false;

    /* Poll terminal-initiated SFTP transfer progress / completion */
    if (pane->transfer_active) {
        if (pane->transfer_done) {
            pane->transfer_active = false;
            pane->transfer_done = false;
            tf_pane_set_status(pane, pane->transfer_done_msg, 5.0);
        } else {
            tf_sftp_progress_read(pane->transfer_progress,
                                  pane->transfer_label, sizeof pane->transfer_label,
                                  &pane->transfer_pct, NULL, NULL);
            cui_request_wakeup(ui, 0.1f);
        }
    }

    /* Local CWD fallback polling (250ms) when shell hasn't emitted OSC 7. */
    if (pane->kind == TF_TAB_LOCAL && cui_vterm_is_running(pane->session)) {
        const char *osc7 = cui_vterm_cwd(pane->session);
        if ((!osc7 || !osc7[0]) && (now - pane->last_cwd_poll >= 0.25)) {
            pane->last_cwd_poll = now;
            int pid = cui_vterm_child_pid(pane->session);
            char polled[1024];
            if (pid > 0 && app_process_cwd(pid, polled, sizeof polled)) {
                snprintf(pane->cwd, sizeof pane->cwd, "%s", polled);
            }
        }
    }

    cui_vterm_theme vtheme = tf_appearance_to_vterm_theme(&settings->terminal);
    cui_font font = tf_font_cache_get(fonts, ui, settings->terminal.font_family, settings->terminal.font_weight);
    float font_size = settings->terminal.font_size * pane->font_scale;

    char vt_id[32];
    pane_vterm_id(pane, vt_id);

    cui_box_begin(ui, &(cui_box){
        .dir = CUI_STACK,
        .width = CUI_FILL,
        .height = CUI_FILL,
        .clip = true,
    });

    cui_vterm_result r = cui_vterm(ui, vt_id, pane->session,
                                   .width = CUI_FILL,
                                   .height = CUI_FILL,
                                   .font = font,
                                   .font_size = font_size,
                                   .line_height = settings->terminal.line_height,
                                   .pad_x = 10.0f,
                                   .pad_y = 8.0f,
                                   .radius = -1.0f,
                                   .border = -1.0f,
                                   .cursor_style = tf_cursor_to_vterm(settings->terminal.cursor_shape),
                                   .cursor_width = settings->terminal.cursor_width,
                                   .cursor_blink = settings->terminal.cursor_blink,
                                   .no_focus_ring = true,
                                   .no_exit_banner = true,
                                   .no_file_drop = (pane->kind == TF_TAB_SSH),
                                   .on_key = on_pane_key,
                                   .user = pane,
                                   .theme = &vtheme);

    pane->last_cols = r.cols;
    pane->last_rows = r.rows;
    pane->focused_this_frame = r.focused;
    cui_rect vt_rect = cui_last_rect(ui);

    if (r.hovered && (cui_mouse_clicked(ui, CUI_MOUSE_LEFT) || cui_mouse_clicked(ui, CUI_MOUSE_RIGHT))) {
        pane->clicked_this_frame = true;
    }

    /* Clickable links reported by cui_vterm. */
    if (r.clicked_link && r.clicked_link[0]) {
        tf_link_target target;
        if (tf_link_parse(r.clicked_link, &target)) {
            if (target.kind == TF_LINK_URL) {
                cui_app_open_url(target.target);
            } else if (target.kind == TF_LINK_FILE && hooks && hooks->on_edit_file) {
                char resolved[1024];
                if (tf_resolve_selected_path(target.target, tf_pane_current_dir(pane),
                                             pane->kind == TF_TAB_SSH, resolved, sizeof resolved)) {
                    hooks->on_edit_file(hook_user, pane, resolved);
                }
            }
        }
    }

    /* SSH external file drop -> upload via SFTP hook. */
    if (pane->kind == TF_TAB_SSH && r.hovered && cui_dropped_file_count(ui) > 0) {
        int n = cui_dropped_file_count(ui);
        const char *paths[64];
        if (n > 64) n = 64;
        for (int i = 0; i < n; ++i) paths[i] = cui_dropped_file(ui, i);
        cui_dropped_files_claim(ui);
        if (hooks && hooks->on_ssh_drop) {
            hooks->on_ssh_drop(hook_user, pane, paths, n);
        }
    }

    /* Right-click context menu (compact floating menu, closes on any outside click or Escape). */
    cui_vec2 ctx_mp = cui_mouse_pos(ui);
    bool ctx_opened_now = false;
    if (!cui_vterm_is_mouse_grabbed(pane->session) &&
        r.hovered && cui_mouse_clicked(ui, CUI_MOUSE_RIGHT)) {
        free(pane->ctx_sel);
        pane->ctx_sel = cui_vterm_has_selection(pane->session)
                            ? cui_vterm_copy_selection(pane->session)
                            : NULL;
        pane->ctx_open = true;
        pane->ctx_x = ctx_mp.x - vt_rect.x;
        pane->ctx_y = ctx_mp.y - vt_rect.y;
        if (pane->ctx_x < 0.0f) pane->ctx_x = 0.0f;
        if (pane->ctx_y < 0.0f) pane->ctx_y = 0.0f;
        ctx_opened_now = true;
    } else if (cui_vterm_is_mouse_grabbed(pane->session) && pane->ctx_open) {
        close_pane_ctx(pane);
    }

    if (pane->ctx_open) {
        char ctx_id[40];
        snprintf(ctx_id, sizeof ctx_id, "tf-ctx-%llu", (unsigned long long)pane->uid);
        cui_id ctx_box_id = cui_make_id(ui, ctx_id);
        cui_rect mr = cui_get_rect(ui, ctx_box_id);

        bool any_click = cui_mouse_clicked(ui, CUI_MOUSE_LEFT) ||
                         cui_mouse_clicked(ui, CUI_MOUSE_RIGHT) ||
                         cui_mouse_clicked(ui, CUI_MOUSE_MIDDLE);
        if (!ctx_opened_now && any_click && !ctx_pt_in_rect(ctx_mp, mr)) {
            close_pane_ctx(pane);
        } else if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
            cui_key_consume(ui, CUI_KEY_ESCAPE);
            close_pane_ctx(pane);
        } else if (!cui_window_focused(ui)) {
            close_pane_ctx(pane);
        }
    }

    if (pane->ctx_open) {
        char ctx_id[40];
        snprintf(ctx_id, sizeof ctx_id, "tf-ctx-%llu", (unsigned long long)pane->uid);
        pane_sel_info si;
        inspect_selection_text(pane, pane->ctx_sel, &si);

        int n_rows = 6 + (!r.running ? 1 : 0);
        int n_seps = 2;
        if (si.caps.has_selection) {
            n_seps++;
            n_rows += 2; /* Edit, Search with Google */
            if (pane->kind == TF_TAB_SSH) n_rows++;
            if (si.is_url) n_rows++;
            if (si.can_extract_cmd) n_rows++;
            if (si.can_run_cmd) n_rows++;
        }

        float menu_w = 184.0f;
        float est_h = 14.0f + (float)n_rows * 26.0f + (float)n_seps * 8.0f;
        float mx = pane->ctx_x;
        float my = pane->ctx_y;
        if (vt_rect.w > menu_w + 8.0f && mx + menu_w > vt_rect.w - 4.0f)
            mx = vt_rect.w - menu_w - 4.0f;
        if (vt_rect.h > est_h + 8.0f && my + est_h > vt_rect.h - 4.0f)
            my = vt_rect.h - est_h - 4.0f;
        if (mx < 4.0f) mx = 4.0f;
        if (my < 4.0f) my = 4.0f;

        cui_color bg_c = cui_color_of(ui, CUI_COLOR_BACKGROUND);
        bool dark = ((int)bg_c.r + (int)bg_c.g + (int)bg_c.b) < 384;
        cui_color menu_bg   = dark ? (cui_color){ 0x0d, 0x10, 0x15, 255 } : CUI_COLOR_SURFACE_RAISED;
        cui_color menu_bdr  = dark ? (cui_color){ 0x70, 0x96, 0xbd, 0x38 } : CUI_COLOR_BORDER;
        cui_color hover_bg  = dark ? (cui_color){ 0xff, 0xff, 0xff, 0x14 }
                                   : cui_alpha(cui_color_of(ui, CUI_COLOR_FOREGROUND), 0.06f);
        cui_color fg        = dark ? (cui_color){ 0xee, 0xf4, 0xff, 255 } : CUI_COLOR_FOREGROUND;
        cui_color fg_dis    = dark ? (cui_color){ 0x64, 0x74, 0x8b, 255 } : CUI_COLOR_TEXT_MUTED;
        cui_color sep_col   = dark ? (cui_color){ 0xff, 0xff, 0xff, 0x16 } : CUI_COLOR_BORDER;
        bool left_click = !ctx_opened_now && cui_mouse_clicked(ui, CUI_MOUSE_LEFT);

        bool close_now = false;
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
            .id = ctx_id,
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
            if (ctx_menu_row(ui, "ctx-copy", CUI_ICON_COPY, "Copy", !si.caps.has_selection,
                             ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                if (pane->ctx_sel && pane->ctx_sel[0]) cui_clipboard_set(ui, pane->ctx_sel);
                close_now = true;
            }
            if (ctx_menu_row(ui, "ctx-paste", CUI_ICON_CLIPBOARD, "Paste", false,
                             ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                tf_pane_paste(pane, ui);
                close_now = true;
            }

            if (si.caps.has_selection) {
                ctx_menu_sep(ui, sep_col);
                if (pane->kind == TF_TAB_SSH) {
                    if (ctx_menu_row(ui, "ctx-dl", CUI_ICON_DOWNLOAD, "Download", !si.caps.can_download,
                                     ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                        if (hooks && hooks->on_download_file)
                            hooks->on_download_file(hook_user, pane, si.resolved_path);
                        else
                            tf_pane_start_ssh_download(pane, si.resolved_path);
                        close_now = true;
                    }
                }
                if (ctx_menu_row(ui, "ctx-edit", CUI_ICON_PENCIL, "Edit", !si.caps.can_edit,
                                 ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                    if (hooks && hooks->on_edit_file)
                        hooks->on_edit_file(hook_user, pane, si.resolved_path);
                    else
                        tf_pane_set_status(pane, "Built-in file editor not wired yet.", 3.0);
                    close_now = true;
                }
                if (si.is_url && ctx_menu_row(ui, "ctx-link", CUI_ICON_EXTERNAL_LINK, "Open link", false,
                                              ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                    cui_app_open_url(si.link_t.target);
                    close_now = true;
                }
                if (si.can_extract_cmd && ctx_menu_row(ui, "ctx-ext", CUI_ICON_ARCHIVE, "Extract archive",
                                                       !r.running, ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                    tf_pane_send_command(pane, si.archive_cmd);
                    close_now = true;
                }
                if (si.can_run_cmd && ctx_menu_row(ui, "ctx-run", CUI_ICON_PLAY, "Run", !r.running,
                                                   ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                    tf_pane_send_command(pane, si.run_cmd);
                    close_now = true;
                }
                if (ctx_menu_row(ui, "ctx-google", CUI_ICON_SEARCH, "Search with Google", false,
                                 ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                    char gurl[2048];
                    if (pane->ctx_sel && tf_google_search_url(pane->ctx_sel, gurl, sizeof gurl))
                        cui_app_open_url(gurl);
                    close_now = true;
                }
            }

            ctx_menu_sep(ui, sep_col);
            if (ctx_menu_row(ui, "ctx-all", CUI_ICON_SQUARE, "Select all", false,
                             ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                tf_pane_select_all(pane);
                close_now = true;
            }
            if (ctx_menu_row(ui, "ctx-scr", CUI_ICON_COPY, "Copy screen", false,
                             ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                tf_pane_copy_screen(pane, ui);
                close_now = true;
            }
            if (ctx_menu_row(ui, "ctx-find", CUI_ICON_SEARCH, "Find…", false,
                             ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                tf_pane_open_find(pane);
                close_now = true;
            }
            ctx_menu_sep(ui, sep_col);
            if (ctx_menu_row(ui, "ctx-clr", CUI_ICON_TRASH_2, "Clear terminal", false,
                             ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                tf_pane_clear(pane);
                close_now = true;
            }
            if (!r.running && ctx_menu_row(ui, "ctx-rst", CUI_ICON_ROTATE_CCW, "Restart shell", false,
                                           ctx_mp, left_click, hover_bg, fg, fg_dis)) {
                tf_pane_restart(pane);
                close_now = true;
            }
        cui_box_end(ui);
        cui_box_end(ui);
        if (close_now) close_pane_ctx(pane);
    }

    /* Floating top-right Find overlay (does not resize terminal grid). */
    if (pane->search_open) {
        cui_box_begin(ui, &(cui_box){
            .dir = CUI_ROW,
            .width = CUI_FILL,
            .height = CUI_FIT,
            .pad = 8,
            .justify = CUI_JUSTIFY_END,
            .align = CUI_ALIGN_START,
        });
        cui_card(ui, .width = CUI_PX(360), .pad = 8, .gap = 6) {
            cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
                char fid[40];
                snprintf(fid, sizeof fid, "tf-find-%llu", (unsigned long long)pane->uid);
                if (pane->search_focus_pending) {
                    cui_set_focus(ui, cui_make_id(ui, fid));
                    pane->search_focus_pending = false;
                }
                int fl = cui_search(ui, fid, pane->search_buf, sizeof pane->search_buf,
                                    .placeholder = "Search terminal…",
                                    .width = CUI_GROW(1), .size = CUI_SIZE_SM, .clearable = true);
                if (strcmp(pane->search_buf, pane->search_last) != 0) {
                    snprintf(pane->search_last, sizeof pane->search_last, "%s", pane->search_buf);
                    cui_vterm_search(pane->session, pane->search_buf, false);
                }
                if (fl & CUI_SUBMITTED) {
                    if (cui_key_mods(ui) & CUI_MOD_SHIFT) cui_vterm_search_prev(pane->session);
                    else cui_vterm_search_next(pane->session);
                }
                if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
                    cui_key_consume(ui, CUI_KEY_ESCAPE);
                    tf_pane_close_find(pane, ui);
                }

                int mc = cui_vterm_search_count(pane->session);
                int mi = cui_vterm_search_current(pane->session);
                char mstr[32];
                if (!pane->search_buf[0]) mstr[0] = '\0';
                else if (mc > 0) snprintf(mstr, sizeof mstr, "%d of %d", mi + 1, mc);
                else snprintf(mstr, sizeof mstr, "No matches");
                if (mstr[0]) cui_muted(ui, mstr);

                if (cui_icon_button(ui, CUI_ICON_CHEVRON_UP, .size = CUI_SIZE_SM, .tooltip = "Previous match"))
                    cui_vterm_search_prev(pane->session);
                if (cui_icon_button(ui, CUI_ICON_CHEVRON_DOWN, .size = CUI_SIZE_SM, .tooltip = "Next match"))
                    cui_vterm_search_next(pane->session);
                if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM, .tooltip = "Close find"))
                    tf_pane_close_find(pane, ui);
            }
        }
        cui_box_end(ui);
    }

    /* Auto-hiding bottom status bar overlay (hover bottom 24px zone, 4s timer, or active transfer). */
    cui_vec2 mp = cui_mouse_pos(ui);
    float zone_h = pane->status_hovered ? 28.0f : 8.0f;
    pane->status_hovered = mp.x >= vt_rect.x && mp.x <= vt_rect.x + vt_rect.w &&
                           mp.y >= vt_rect.y + vt_rect.h - zone_h && mp.y <= vt_rect.y + vt_rect.h;
    bool timer_active = now < pane->status_until;
    if (timer_active) {
        cui_request_wakeup(ui, (float)(pane->status_until - now) + 0.05f);
    }
    bool show_bar = pane->status_hovered || timer_active || pane->transfer_active || !r.running;

    if (show_bar) {
        cui_box_begin(ui, &(cui_box){
            .dir = CUI_COLUMN,
            .width = CUI_FILL,
            .height = CUI_FILL,
            .justify = CUI_JUSTIFY_END,
        });
        cui_box_begin(ui, &(cui_box){
            .dir = CUI_ROW,
            .width = CUI_FILL,
            .height = CUI_PX(24),
            .pad_x = 10,
            .gap = 8,
            .align = CUI_ALIGN_CENTER,
            .bg = cui_alpha(cui_color_of(ui, CUI_COLOR_SURFACE), 0.94f),
            .border_color = CUI_COLOR_BORDER,
            .border = 1.0f,
        });
        if (pane->transfer_active) {
            cui_progress(ui, (float)pane->transfer_pct / 100.0f, .width = CUI_PX(96));
            cui_textf(ui, "%d%%", pane->transfer_pct);
            if (pane->transfer_label[0]) cui_muted(ui, pane->transfer_label);
            if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM, .tooltip = "Cancel transfer")) {
                if (hooks && hooks->on_cancel_transfer) hooks->on_cancel_transfer(hook_user, pane);
            }
        } else if (pane->status_msg[0]) {
            cui_secondary(ui, pane->status_msg);
        } else if (!r.running) {
            cui_secondary(ui, "Session closed");
        } else if (pane->cwd[0]) {
            cui_muted(ui, tf_pane_current_dir(pane));
        }
        cui_spacer(ui);
        if (fabsf(pane->font_scale - 1.0f) > 0.01f) {
            char zbuf[16];
            snprintf(zbuf, sizeof zbuf, "%.0f%%", pane->font_scale * 100.0f);
            cui_muted(ui, zbuf);
        }
        cui_textf(ui, "%d × %d", r.cols, r.rows);
        cui_box_end(ui);
        cui_box_end(ui);
    }

    (void)is_active_pane;
    cui_box_end(ui);
}
