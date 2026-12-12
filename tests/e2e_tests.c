#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "aead_gcm.h"
#include "app_chrome.h"
#include "file_editor.h"
#include "links.h"
#include "platform.h"
#include "selection_actions.h"
#include "settings.h"
#include "sftp_client.h"
#include "ssh.h"
#include "term_view.h"
#include "workspace.h"
#include <cui/cui_vterm.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); g_fail++; } \
} while (0)

#ifndef _WIN32
static void sleep_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static bool wait_for_screen_substr(tf_pane *p, const char *needle, int timeout_ms) {
    int elapsed = 0;
    while (elapsed < timeout_ms) {
        if (p->session) {
            cui_vterm_poll(p->session);
            char *scr = cui_vterm_copy_screen(p->session);
            if (scr) {
                bool found = strstr(scr, needle) != NULL;
                free(scr);
                if (found) return true;
            }
        }
        sleep_ms(25);
        elapsed += 25;
    }
    return false;
}

static void rm_rf_tmp(const char *path) {
    if (!path || strncmp(path, "/tmp/tf-e2e-", 12) != 0) return;
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", path);
    (void)system(cmd);
}

/* ------------------------------------------------------------------------ */
/* 1. Real SSH_ASKPASS self-binary execution                                */
/* ------------------------------------------------------------------------ */
static int run_askpass(const char *bin, const char *secret, const char *prompt,
                       char *out, size_t out_cap) {
    out[0] = '\0';
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        setenv("LOCAL_TERMINAL_ASKPASS", "1", 1);
        if (secret) setenv("LOCAL_TERMINAL_SSH_SECRET", secret, 1);
        else unsetenv("LOCAL_TERMINAL_SSH_SECRET");
        execl(bin, bin, prompt, (char *)NULL);
        _exit(127);
    }
    close(pfd[1]);
    size_t used = 0;
    while (used + 1 < out_cap) {
        ssize_t n = read(pfd[0], out + used, out_cap - 1 - used);
        if (n <= 0) break;
        used += (size_t)n;
    }
    out[used] = '\0';
    close(pfd[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void test_e2e_askpass_binary(void) {
    const char *bin = getenv("TF_APP_BINARY");
    if (!bin || !bin[0] || access(bin, X_OK) != 0) {
        printf("  [skip] TF_APP_BINARY not set\n");
        return;
    }
    char out[256];
    int rc = run_askpass(bin, "MySecret!99", "deploy@prod.example.com's password:", out, sizeof out);
    CHECK(rc == 0 && strcmp(out, "MySecret!99\n") == 0, "askpass returns password on password prompt");

    rc = run_askpass(bin, "KeyPass!77", "Enter passphrase for key '/Users/u/.ssh/id_ed25519':", out, sizeof out);
    CHECK(rc == 0 && strcmp(out, "KeyPass!77\n") == 0, "askpass returns passphrase on passphrase prompt");

    rc = run_askpass(bin, "MySecret!99", "Are you sure you want to continue connecting (yes/no)?", out, sizeof out);
    CHECK(rc != 0 && out[0] == '\0', "askpass refuses non-password prompt with empty stdout");
}

/* ------------------------------------------------------------------------ */
/* 2. Real Live PTY Terminal + Quick Command + Search + CWD + Restart       */
/* ------------------------------------------------------------------------ */
static void test_e2e_live_terminal(void) {
    char tmpl[] = "/tmp/tf-e2e-term-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL, "mkdtemp for live terminal");
    if (!dir) return;

    tf_pane *p = tf_pane_create_local(dir, 1.0f, NULL);
    CHECK(p != NULL && p->session != NULL, "create live local PTY pane");
    if (!p || !p->session) { rm_rf_tmp(dir); return; }

    /* Send command & verify live output appears on screen (split literal so PTY echo doesn't match early) */
    tf_pane_send_command(p, "printf 'E2E_%s\\n' MARKER_98765");
    CHECK(wait_for_screen_substr(p, "E2E_MARKER_98765", 4000), "live PTY echoes command output");

    /* Verify in-terminal search finds our marker */
    int matches = cui_vterm_search(p->session, "E2E_MARKER_98765", 0);
    CHECK(matches >= 1, "vterm live search matches output");
    cui_vterm_search_clear(p->session);

    /* Verify CWD tracking via OS child PID */
    char sub[512];
    snprintf(sub, sizeof sub, "%s/subcwd", dir);
    mkdir(sub, 0755);
    char cd_cmd[600];
    snprintf(cd_cmd, sizeof cd_cmd, "cd '%s' && printf 'CWD_%%s\\n' READY_123", sub);
    tf_pane_send_command(p, cd_cmd);
    CHECK(wait_for_screen_substr(p, "CWD_READY_123", 4000), "cd command executed");

    int child_pid = cui_vterm_child_pid(p->session);
    char proc_cwd[1024] = {0};
    bool got_cwd = child_pid > 0 && app_process_cwd(child_pid, proc_cwd, sizeof proc_cwd);
    CHECK(got_cwd && strstr(proc_cwd, "subcwd") != NULL, "app_process_cwd tracks live shell cd");

    /* Verify Quick Command '$' cursor placement works in a live shell line editor */
    tf_pane_send_quick_command(p, "echo QC_LEFT$_RIGHT");
    sleep_ms(120);
    cui_vterm_write(p->session, "MID\r", 4);
    CHECK(wait_for_screen_substr(p, "QC_LEFTMID_RIGHT", 4000),
          "quick command '$' cursor placement inserts text at marker");

    /* Verify output capture for session snapshot */
    char **lines = NULL;
    int line_count = 0;
    tf_pane_capture_output(p, &lines, &line_count);
    bool found_captured = false;
    for (int i = 0; i < line_count; ++i) {
        if (lines[i] && strstr(lines[i], "E2E_MARKER_98765")) found_captured = true;
        free(lines[i]);
    }
    free(lines);
    CHECK(line_count > 0 && found_captured, "tf_pane_capture_output captures real terminal lines");

    /* Verify clear & zoom */
    tf_pane_zoom(p, 0.2f);
    CHECK(p->font_scale > 1.15f && p->font_scale < 1.25f, "pane zoom in works");
    tf_pane_reset_zoom(p);
    CHECK(p->font_scale == 1.0f, "pane reset zoom works");

    tf_pane_clear(p);
    char *after_clear = cui_vterm_copy_screen(p->session);
    CHECK(after_clear != NULL && strstr(after_clear, "E2E_MARKER_98765") == NULL, "tf_pane_clear wipes screen");
    free(after_clear);

    /* Verify restart spawns a fresh responsive shell */
    tf_pane_restart(p);
    sleep_ms(150);
    tf_pane_send_command(p, "printf 'RESTART_%s\\n' ALIVE_42");
    CHECK(wait_for_screen_substr(p, "RESTART_ALIVE_42", 4000), "tf_pane_restart spawns live shell");

    tf_pane_destroy(p);
    rm_rf_tmp(dir);
}

/* ------------------------------------------------------------------------ */
/* 3. Real Workspace: Tabs, 4-Pane Splits, Reorder, Session Save & Restore  */
/* ------------------------------------------------------------------------ */
static void test_e2e_workspace_session_roundtrip(void) {
    char tmpl[] = "/tmp/tf-e2e-ws-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL, "mkdtemp for workspace");
    if (!dir) return;

    char settings_path[512];
    snprintf(settings_path, sizeof settings_path, "%s/settings.json", dir);

    app_chrome ch1;
    memset(&ch1, 0, sizeof ch1);
    app_settings_init(&ch1.settings);
    ch1.settings.restore_session = true;
    ch1.cli.settings_path = settings_path;

    tf_workspace ws1;
    CHECK(tf_workspace_init(&ws1, &ch1), "workspace init #1");
    CHECK(ws1.tab_count == 1, "starts with 1 local tab");

    /* Create second tab, generate output, set custom browser_width */
    int idx2 = tf_workspace_new_local_tab(&ws1, dir, NULL, NULL);
    CHECK(idx2 == 1 && ws1.tab_count == 2, "second tab added");
    ws1.tabs[1].browser_width = 29.0f;

    tf_pane *p2 = tf_workspace_active_pane(&ws1);
    tf_pane_send_command(p2, "printf 'SESSION_%s\\n' SURVIVED_777");
    CHECK(wait_for_screen_substr(p2, "SESSION_SURVIVED_777", 4000), "tab 2 output ready before save");

    /* Test 4-pane split limit on tab 1 */
    tf_workspace_select_tab(&ws1, 0);
    CHECK(tf_workspace_split_pane(&ws1, false), "split pane 2");
    CHECK(tf_workspace_split_pane(&ws1, false), "split pane 3");
    CHECK(tf_workspace_split_pane(&ws1, false), "split pane 4");
    CHECK(!tf_workspace_can_split(&ws1), "cannot split past 4 panes");
    CHECK(!tf_workspace_split_pane(&ws1, false), "5th split rejected");

    /* Reorder tabs & switch active to the tab with SESSION_SURVIVED_777 */
    tf_workspace_move_tab(&ws1, 1, 0);
    CHECK(ws1.tabs[0].browser_width == 29.0f, "moved tab 1 to slot 0");
    tf_workspace_select_tab(&ws1, 0);

    /* Flush session & shut down workspace #1 */
    tf_workspace_flush_session(&ws1);
    tf_workspace_shutdown(&ws1);
    app_settings_free(&ch1.settings);

    /* Start fresh workspace #2 pointing at the same settings dir -> must restore! */
    app_chrome ch2;
    memset(&ch2, 0, sizeof ch2);
    app_settings_init(&ch2.settings);
    ch2.settings.restore_session = true;
    ch2.cli.settings_path = settings_path;

    tf_workspace ws2;
    CHECK(tf_workspace_init(&ws2, &ch2), "workspace init #2 (restore)");
    CHECK(!ch2.persistence_disabled, "session restored cleanly without degraded persistence");
    CHECK(ws2.tab_count == 2, "restored both tabs");
    CHECK(ws2.active_tab == 0, "restored active tab index 0");
    CHECK(ws2.tabs[0].browser_width > 28.5f && ws2.tabs[0].browser_width < 29.5f,
          "restored browser_width");

    tf_pane *rp = tf_workspace_active_pane(&ws2);
    CHECK(rp != NULL && wait_for_screen_substr(rp, "SESSION_SURVIVED_777", 2000),
          "restored local scrollback output appears in terminal");

    tf_workspace_shutdown(&ws2);
    app_settings_free(&ch2.settings);
    rm_rf_tmp(dir);
}

/* ------------------------------------------------------------------------ */
/* 4. Real SFTP v3 Binary Protocol vs Apple OpenSSH /usr/libexec/sftp-server*/
/* ------------------------------------------------------------------------ */
static void test_e2e_sftp_real_server(void) {
    if (access("/usr/libexec/sftp-server", X_OK) != 0) {
        printf("  [skip] /usr/libexec/sftp-server not available\n");
        return;
    }

    char tmpl[] = "/tmp/tf-e2e-sftp-XXXXXX";
    char *root = mkdtemp(tmpl);
    CHECK(root != NULL, "mkdtemp for SFTP E2E");
    if (!root) return;

    /* Create shim bin dir with 'ssh' -> exec /usr/libexec/sftp-server */
    char bin_dir[512], shim_ssh[600], remote_dir[512], local_dir[512], canary[512];
    snprintf(bin_dir, sizeof bin_dir, "%s/bin", root);
    snprintf(shim_ssh, sizeof shim_ssh, "%s/ssh", bin_dir);
    snprintf(remote_dir, sizeof remote_dir, "%s/remote", root);
    snprintf(local_dir, sizeof local_dir, "%s/local", root);
    snprintf(canary, sizeof canary, "%s/outside_canary.txt", root);
    mkdir(bin_dir, 0755);
    mkdir(remote_dir, 0755);
    mkdir(local_dir, 0755);

    FILE *f = fopen(shim_ssh, "wb");
    CHECK(f != NULL, "write ssh shim");
    if (!f) { rm_rf_tmp(root); return; }
    fprintf(f, "#!/bin/sh\nexec /usr/libexec/sftp-server\n");
    fclose(f);
    chmod(shim_ssh, 0755);

    f = fopen(canary, "wb");
    if (f) { fprintf(f, "DO_NOT_DELETE\n"); fclose(f); }

    const char *orig_path = getenv("PATH");
    char *saved_path = orig_path ? strdup(orig_path) : NULL;
    char new_path[4096];
    snprintf(new_path, sizeof new_path, "%s:%s", bin_dir, orig_path ? orig_path : "/usr/bin:/bin");
    setenv("PATH", new_path, 1);

    tf_ssh_profile prof;
    tf_ssh_profile_defaults(&prof);
    tf_uuid_v4(prof.id);
    snprintf(prof.name, sizeof prof.name, "Local SFTP Test");
    snprintf(prof.host, sizeof prof.host, "localhost");
    snprintf(prof.username, sizeof prof.username, "tester");

    tf_sftp_conn *conn = tf_sftp_conn_create(&prof);
    CHECK(conn != NULL, "create tf_sftp_conn");

    char err[256] = {0};

    /* Create dir & file over SFTP */
    char sub_dir[600], f1_path[600], f2_path[600];
    snprintf(sub_dir, sizeof sub_dir, "%s/alpha_dir", remote_dir);
    snprintf(f1_path, sizeof f1_path, "%s/hello.txt", remote_dir);
    snprintf(f2_path, sizeof f2_path, "%s/renamed.txt", remote_dir);

    CHECK(tf_sftp_create(conn, sub_dir, true, err, sizeof err), "SFTP mkdir");
    CHECK(tf_sftp_create(conn, f1_path, false, err, sizeof err), "SFTP create_file (EXCL)");
    CHECK(!tf_sftp_create(conn, f1_path, false, err, sizeof err), "SFTP duplicate create_file rejected");

    /* List directory -> dirs-first ordering */
    tf_sftp_listing lr;
    memset(&lr, 0, sizeof lr);
    CHECK(tf_sftp_list(conn, remote_dir, &lr, err, sizeof err), "SFTP list remote dir");
    CHECK(lr.count == 2 && tf_sftp_entry_is_dir(&lr.entries[0]) && strcmp(lr.entries[0].name, "alpha_dir") == 0 &&
          !tf_sftp_entry_is_dir(&lr.entries[1]) && strcmp(lr.entries[1].name, "hello.txt") == 0,
          "SFTP list returns dirs first then files sorted");
    tf_sftp_listing_free(&lr);

    /* Multi-chunk (> 64 KiB) atomic save_file + read_file + conflict detection */
    size_t big_len = 80 * 1024;
    uint8_t *big = (uint8_t *)malloc(big_len);
    for (size_t i = 0; i < big_len; ++i) big[i] = (uint8_t)('A' + (i % 26));

    CHECK(tf_sftp_save_file(conn, f1_path, big, big_len, (const uint8_t *)"", 0,
                            TF_EDITOR_REMOTE_LIMIT, err, sizeof err),
          "SFTP atomic save_file (80 KiB multi-chunk)");

    uint8_t *rd = NULL;
    size_t rd_len = 0;
    CHECK(tf_sftp_read_file(conn, f1_path, TF_EDITOR_REMOTE_LIMIT, &rd, &rd_len, NULL, err, sizeof err),
          "SFTP read_file (80 KiB)");
    CHECK(rd != NULL && rd_len == big_len && memcmp(rd, big, big_len) == 0,
          "SFTP read_file matches saved 80 KiB payload byte-for-byte");

    /* Conflict detection: stale baseline must fail! */
    err[0] = '\0';
    CHECK(!tf_sftp_save_file(conn, f1_path, (const uint8_t *)"overwrite", 9,
                             (const uint8_t *)"stale", 5, TF_EDITOR_REMOTE_LIMIT, err, sizeof err),
          "SFTP save_file rejects stale baseline (conflict detection)");
    free(rd);

    /* Rename over SFTP */
    CHECK(tf_sftp_rename(conn, f1_path, f2_path, err, sizeof err), "SFTP rename file");

    /* Recursive upload (nested folder + 100 KiB file) */
    char up_src[600], up_sub[650], up_f1[700], up_f2[700];
    snprintf(up_src, sizeof up_src, "%s/bundle", local_dir);
    snprintf(up_sub, sizeof up_sub, "%s/nested", up_src);
    snprintf(up_f1, sizeof up_f1, "%s/root.dat", up_src);
    snprintf(up_f2, sizeof up_f2, "%s/leaf.txt", up_sub);
    mkdir(up_src, 0755);
    mkdir(up_sub, 0755);

    size_t bin_len = 100 * 1024;
    uint8_t *bin_data = (uint8_t *)malloc(bin_len);
    for (size_t i = 0; i < bin_len; ++i) bin_data[i] = (uint8_t)((i * 131u) & 0xffu);
    f = fopen(up_f1, "wb");
    if (f) { fwrite(bin_data, 1, bin_len, f); fclose(f); }
    f = fopen(up_f2, "wb");
    if (f) { fprintf(f, "nested leaf content\n"); fclose(f); }

    tf_sftp_progress *prog = tf_sftp_progress_create();
    const char *up_paths[1] = { up_src };
    CHECK(tf_sftp_upload(conn, remote_dir, up_paths, 1, prog, err, sizeof err),
          "SFTP recursive upload succeeds");
    char prog_label[128] = {0};
    int prog_pct = 0;
    uint64_t prog_done = 0, prog_total = 0;
    bool has_prog = tf_sftp_progress_read(prog, prog_label, sizeof prog_label,
                                          &prog_pct, &prog_done, &prog_total);
    CHECK(has_prog && prog_done >= bin_len, "SFTP upload progress tracked transferred bytes");

    /* Staged download_to & byte-for-byte verify */
    char rem_bin[700], dl_dest[700];
    snprintf(rem_bin, sizeof rem_bin, "%s/bundle/root.dat", remote_dir);
    snprintf(dl_dest, sizeof dl_dest, "%s/downloaded.dat", local_dir);
    CHECK(tf_sftp_download_to(conn, rem_bin, dl_dest, prog, err, sizeof err),
          "SFTP staged download_to succeeds");

    f = fopen(dl_dest, "rb");
    uint8_t *dl_buf = (uint8_t *)malloc(bin_len);
    size_t dl_n = f ? fread(dl_buf, 1, bin_len, f) : 0;
    if (f) fclose(f);
    CHECK(dl_n == bin_len && memcmp(dl_buf, bin_data, bin_len) == 0,
          "SFTP downloaded 100 KiB file matches original byte-for-byte");

    /* Symlink-safe delete: symlink pointing outside sandbox must NOT delete target! */
    char sym_path[700];
    snprintf(sym_path, sizeof sym_path, "%s/escape_link", remote_dir);
    CHECK(symlink(canary, sym_path) == 0, "create test symlink");
    CHECK(tf_sftp_delete(conn, sym_path, err, sizeof err), "SFTP delete symlink");
    CHECK(access(canary, F_OK) == 0, "SFTP delete preserved external symlink target!");

    /* Recursive directory delete */
    char rem_bundle[700];
    snprintf(rem_bundle, sizeof rem_bundle, "%s/bundle", remote_dir);
    CHECK(tf_sftp_delete(conn, rem_bundle, err, sizeof err), "SFTP recursive delete directory");
    CHECK(access(rem_bundle, F_OK) != 0, "remote bundle directory fully removed");

    /* Verify tf_sftp_conn_cancel kills subprocess cleanly and next op reconnects transparently */
    tf_sftp_conn_cancel(conn);
    memset(&lr, 0, sizeof lr);
    CHECK(tf_sftp_list(conn, remote_dir, &lr, err, sizeof err),
          "SFTP reconnects transparently after tf_sftp_conn_cancel");
    tf_sftp_listing_free(&lr);

    /* Remote File Editor async load over real SFTP! */
    tf_file_editor *ed = tf_file_editor_create();
    CHECK(tf_file_editor_open_remote(ed, &prof, conn, f2_path), "file_editor async open_remote");
    tf_sftp_conn_destroy(conn);
    cui_ctx *ui = cui_create(&(cui_ctx_desc){ .theme = CUI_THEME_DARK });
    cui_set_viewport(ui, 1000, 600, 1);
    for (int i = 0; i < 200 && tf_file_editor_prevent_close(ed); i++) {
        cui_begin_frame(ui, 0.016f);
        tf_file_editor_draw(ed, ui);
        cui_end_frame(ui);
        sleep_ms(5);
    }
    CHECK(tf_file_editor_is_open(ed) && !tf_file_editor_prevent_close(ed),
          "editor finishes loading after the original connection owner closes");
    tf_file_editor_destroy(ed);
    cui_destroy(ui);

    tf_sftp_progress_destroy(prog);
    free(big);
    free(bin_data);
    free(dl_buf);

    if (saved_path) { setenv("PATH", saved_path, 1); free(saved_path); }
    rm_rf_tmp(root);
}

static void test_close_busy_ssh_tab(void) {
    char dir[] = "/tmp/tf-e2e-close-XXXXXX";
    if (!mkdtemp(dir)) { CHECK(false, "create SFTP close fixture"); return; }
    char shim[256], started[256], dest[256];
    snprintf(shim, sizeof shim, "%s/ssh", dir);
    snprintf(started, sizeof started, "%s/started", dir);
    snprintf(dest, sizeof dest, "%s/download", dir);
    FILE *f = fopen(shim, "w");
    CHECK(f != NULL, "create stalled SSH shim");
    if (!f) { rm_rf_tmp(dir); return; }
    fprintf(f, "#!/bin/sh\necho started >> '%s'\nexec /bin/sleep 10\n", started);
    fclose(f);
    chmod(shim, 0755);
    char *saved_path = getenv("PATH") ? strdup(getenv("PATH")) : NULL;
    setenv("PATH", dir, 1);

    tf_ssh_profile prof;
    tf_ssh_profile_defaults(&prof);
    tf_uuid_v4(prof.id);
    strcpy(prof.name, "Close test");
    strcpy(prof.host, "localhost");
    strcpy(prof.username, "tester");
    tf_pane *pane = calloc(1, sizeof *pane);
    pane->kind = TF_TAB_SSH;
    pane->browser = tf_sftp_browser_create(&prof);
    tf_tab tabs[2] = {{ .panes = {pane}, .pane_count = 1 }};
    tf_workspace ws = { .tabs = tabs, .tab_count = 2 };
    tf_sftp_browser_toggle(pane->browser, "/");
    for (int i = 0; i < 200 && access(started, F_OK); i++) sleep_ms(5);
    CHECK(access(started, F_OK) == 0, "browser is waiting for SFTP handshake");
    pane->transfer = tf_sftp_transfer_start(pane->browser, "/file", dest, NULL, 0);
    CHECK(pane->transfer != NULL, "queue terminal download behind browser listing");
    tf_sftp_job *pending = tf_sftp_transfer_start(pane->browser, "/other", dest, NULL, 0);
    tf_workspace_close_tab(&ws, 0);
    CHECK(ws.tab_count == 1, "closed busy SSH tab");

    const char *result = NULL;
    for (int i = 0; pending && !result && i < 200; i++) {
        result = tf_sftp_transfer_poll(pending, NULL, 0, NULL);
        if (!result) sleep_ms(5);
    }
    CHECK(result && strcmp(result, "SFTP connection closed") == 0 && access(dest, F_OK) != 0,
          "queued work stops without reconnecting");
    tf_sftp_job_release(pending);
    if (saved_path) { setenv("PATH", saved_path, 1); free(saved_path); }
    else unsetenv("PATH");
    rm_rf_tmp(dir);
}

/* ------------------------------------------------------------------------ */
/* 5. Real Backup Export/Import + enc-v1 Secret Round-Trip                  */
/* ------------------------------------------------------------------------ */
static void test_e2e_backup_roundtrip(void) {
    char tmpl[] = "/tmp/tf-e2e-bak-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL, "mkdtemp for backup");
    if (!dir) return;

    char bak_path[512];
    snprintf(bak_path, sizeof bak_path, "%s/backup.json", dir);

    app_settings src;
    app_settings_init(&src);
    snprintf(src.terminal.scheme, sizeof src.terminal.scheme, "dracula");
    snprintf(src.terminal.font_family, sizeof src.terminal.font_family, "Fira Code");
    src.terminal.font_size = 16.0f;
    src.terminal.cursor_shape = TF_CURSOR_BLOCK;
    snprintf(src.terminal.cursor_color, sizeof src.terminal.cursor_color, "#ff79c6");

    tf_ssh_profile p;
    tf_ssh_profile_defaults(&p);
    tf_uuid_v4(p.id);
    snprintf(p.name, sizeof p.name, "Prod DB");
    snprintf(p.icon, sizeof p.icon, "postgresql");
    snprintf(p.host, sizeof p.host, "db.internal.test");
    p.port = 2222;
    snprintf(p.username, sizeof p.username, "admin");
    p.authentication = TF_AUTH_PASSWORD;
    CHECK(tf_secret_encrypt(p.id, "SuperSecretDBPass!", p.secret, sizeof p.secret),
          "encrypt SSH password with enc-v1");
    CHECK(app_settings_upsert_ssh(&src, &p), "upsert SSH server");

    tf_quick_command qc;
    memset(&qc, 0, sizeof qc);
    tf_uuid_v4(qc.id);
    snprintf(qc.name, sizeof qc.name, "Tail Logs");
    snprintf(qc.command, sizeof qc.command, "journalctl -u $ -f");
    CHECK(app_settings_upsert_quick_command(&src, &qc), "upsert quick command");

    char err[256] = {0};
    CHECK(app_settings_export_backup(&src, bak_path, err, sizeof err), "export backup JSON");

    app_settings dst;
    app_settings_init(&dst);
    CHECK(app_settings_import_backup(&dst, bak_path, err, sizeof err), "import backup JSON");
    CHECK(strcmp(dst.terminal.scheme, "dracula") == 0 &&
          strcmp(dst.terminal.font_family, "Fira Code") == 0 &&
          dst.terminal.font_size == 16.0f &&
          dst.terminal.cursor_shape == TF_CURSOR_BLOCK &&
          strcmp(dst.terminal.cursor_color, "#ff79c6") == 0,
          "imported terminal appearance matches");
    CHECK(dst.ssh_server_count == 1 && strcmp(dst.ssh_servers[0].name, "Prod DB") == 0 &&
          strcmp(dst.ssh_servers[0].icon, "postgresql") == 0 && dst.ssh_servers[0].port == 2222,
          "imported SSH profile matches");
    char dec[128] = {0};
    CHECK(tf_secret_decrypt(dst.ssh_servers[0].id, dst.ssh_servers[0].secret, dec, sizeof dec) &&
          strcmp(dec, "SuperSecretDBPass!") == 0,
          "imported enc-v1 SSH password decrypts identically");
    CHECK(dst.quick_command_count == 1 && strcmp(dst.quick_commands[0].command, "journalctl -u $ -f") == 0,
          "imported quick command matches");

    app_settings_free(&src);
    app_settings_free(&dst);
    rm_rf_tmp(dir);
}

/* ------------------------------------------------------------------------ */
/* 6. Real archive-extract.sh execution on an actual .tar.gz archive        */
/* ------------------------------------------------------------------------ */
static void test_e2e_archive_extract(void) {
    char tmpl[] = "/tmp/tf-e2e-arc-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL, "mkdtemp for archive test");
    if (!dir) return;

    char src_dir[512], src_file[600], tgz[600], setup_cmd[1200];
    snprintf(src_dir, sizeof src_dir, "%s/payload", dir);
    snprintf(src_file, sizeof src_file, "%s/note.txt", src_dir);
    snprintf(tgz, sizeof tgz, "%s/demo.tar.gz", dir);
    mkdir(src_dir, 0755);
    FILE *f = fopen(src_file, "wb");
    if (f) { fprintf(f, "ARCHIVE_OK_314\n"); fclose(f); }
    snprintf(setup_cmd, sizeof setup_cmd, "tar -czf '%s' -C '%s' payload", tgz, dir);
    CHECK(system(setup_cmd) == 0, "create real demo.tar.gz");

    /* Remove original payload dir, then run tf_extract_archive_command! */
    char rm_cmd[700];
    snprintf(rm_cmd, sizeof rm_cmd, "rm -rf '%s'", src_dir);
    (void)system(rm_cmd);

    char extract_cmd[4096] = {0};
    CHECK(tf_extract_archive_command(tgz, true, extract_cmd, sizeof extract_cmd),
          "generate Unix archive extract command");

    char run_cmd[4600];
    snprintf(run_cmd, sizeof run_cmd, "cd '%s' && %s", dir, extract_cmd);
    CHECK(system(run_cmd) == 0, "archive-extract.sh executes with exit 0");

    /* Verify extracted file exists under demo/payload/note.txt or payload/note.txt */
    char out1[700], out2[700];
    snprintf(out1, sizeof out1, "%s/demo/payload/note.txt", dir);
    snprintf(out2, sizeof out2, "%s/payload/note.txt", dir);
    CHECK(access(out1, R_OK) == 0 || access(out2, R_OK) == 0,
          "extracted payload/note.txt present on disk");

    rm_rf_tmp(dir);
}

static void test_e2e_selection_query(void) {
    tf_pane *p = tf_pane_create_local("/tmp", 1.0f, NULL);
    CHECK(p != NULL, "create pane for selection query");
    if (!p) return;

    tf_pane_selection_caps sc;
    tf_pane_selection_query(p, &sc);
    CHECK(!sc.has_selection && !sc.can_edit && !sc.can_extract && !sc.can_run && !sc.can_search,
          "no selection -> all selection actions disabled");

    /* Feed an archive name into the headless vterm and select all */
    cui_vterm_clear(p->session, true);
    cui_vterm_feed(p->session, "release.tar.gz", 14);
    tf_pane_select_all(p);
    tf_pane_selection_query(p, &sc);
    CHECK(sc.has_selection && sc.can_search && sc.can_edit && sc.can_extract && !sc.can_download && !sc.can_run,
          "selecting archive enables copy/edit/extract/search on local pane");

    /* Feed a runnable script name and select all */
    cui_vterm_clear(p->session, true);
    cui_vterm_feed(p->session, "deploy.sh", 9);
    tf_pane_select_all(p);
    tf_pane_selection_query(p, &sc);
    CHECK(sc.has_selection && sc.can_run && sc.can_edit && !sc.can_extract,
          "selecting .sh script enables run and edit");

    tf_pane_destroy(p);
}
#endif

int main(void) {
#ifndef _WIN32
    test_e2e_askpass_binary();
    test_e2e_live_terminal();
    test_e2e_workspace_session_roundtrip();
    test_e2e_sftp_real_server();
    test_close_busy_ssh_tab();
    test_e2e_backup_roundtrip();
    test_e2e_archive_extract();
    test_e2e_selection_query();
#endif
    printf("e2e_tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
