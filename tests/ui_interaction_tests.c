#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "aead_gcm.h"
#include "app_chrome.h"
#include "sftp_browser.h"
#include "workspace.h"
#include <cui/cui.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); g_fail++; } \
} while (0)

static void step_ws(cui_ctx *ui, tf_workspace *ws) {
    cui_begin_frame(ui, 0.016f);
    tf_workspace_frame(ws, ui);
    cui_end_frame(ui);
}

static void click_at(cui_ctx *ui, tf_workspace *ws, float x, float y, cui_mouse_button btn) {
    cui_input_mouse_move(ui, x, y);
    step_ws(ui, ws);
    cui_input_mouse_button(ui, btn, true);
    step_ws(ui, ws);
    cui_input_mouse_button(ui, btn, false);
    step_ws(ui, ws);
}

static cui_rect slot_rect_of(cui_ctx *ui, int slot_idx) {
    char name[32];
    snprintf(name, sizeof name, "tab-slot-%d", slot_idx);
    return cui_get_rect(ui, cui_make_id(ui, name));
}

static void test_tab_clicks_reorder_close_context_menu(void) {
    cui_ctx *ui = cui_create(&(cui_ctx_desc){ .theme = CUI_THEME_DARK });
    CHECK(ui != NULL, "create headless cui_ctx");
    if (!ui) return;
    cui_set_viewport(ui, 1000.0f, 600.0f, 1.0f);

    app_chrome chrome;
    memset(&chrome, 0, sizeof chrome);
    app_settings_init(&chrome.settings);
    chrome.settings.restore_session = false;
    chrome.cli.preview_mode = true;

    tf_workspace ws;
    CHECK(tf_workspace_init(&ws, &chrome), "workspace init");

    /* Create 3 tabs with distinct UIDs */
    tf_workspace_new_local_tab(&ws, NULL, "Tab-B", NULL);
    tf_workspace_new_local_tab(&ws, NULL, "Tab-C", NULL);
    CHECK(ws.tab_count == 3 && ws.active_tab == 2, "3 tabs created, Tab-C active");
    uint64_t uid0 = ws.tabs[0].uid;
    uint64_t uid1 = ws.tabs[1].uid;
    uint64_t uid2 = ws.tabs[2].uid;

    /* Pump 2 layout frames so slot rects populate */
    step_ws(ui, &ws);
    step_ws(ui, &ws);

    cui_rect r0 = slot_rect_of(ui, 0);
    cui_rect r1 = slot_rect_of(ui, 1);
    cui_rect r2 = slot_rect_of(ui, 2);
    CHECK(r0.w > 100.0f && r1.w > 100.0f && r2.w > 100.0f, "all 3 tab slots have valid laid-out rects");
    CHECK(r0.x < r1.x && r1.x < r2.x, "tab slots laid out left-to-right");

    /* 1. Left-click Tab 0 (left side, away from X button) -> switches active_tab to 0 */
    click_at(ui, &ws, r0.x + 40.0f, r0.y + r0.h * 0.5f, CUI_MOUSE_LEFT);
    CHECK(ws.active_tab == 0, "left-clicking Tab 0 activates Tab 0");

    /* 2. Left-click Tab 1 -> switches active_tab to 1 */
    click_at(ui, &ws, r1.x + 40.0f, r1.y + r1.h * 0.5f, CUI_MOUSE_LEFT);
    CHECK(ws.active_tab == 1, "left-clicking Tab 1 activates Tab 1");

    /* 3. Drag Tab 0 onto Tab 2 -> reorders [uid0, uid1, uid2] -> [uid1, uid2, uid0] without ping-pong! */
    cui_input_mouse_move(ui, r0.x + 40.0f, r0.y + r0.h * 0.5f);
    step_ws(ui, &ws);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    step_ws(ui, &ws);
    CHECK(ws.dragging_tab && ws.drag_tab_idx == 0, "mouse down on Tab 0 starts drag");

    /* Drag smoothly over Slot 1, then Slot 2 */
    cui_input_mouse_move(ui, r1.x + 60.0f, r1.y + r1.h * 0.5f);
    step_ws(ui, &ws);
    CHECK(ws.tabs[1].uid == uid0 && ws.drag_tab_idx == 1, "dragging onto Slot 1 moves Tab 0 to index 1");

    /* Hold mouse still for 4 more frames to prove ZERO ping-pong! */
    for (int k = 0; k < 4; ++k) step_ws(ui, &ws);
    CHECK(ws.tabs[1].uid == uid0 && ws.drag_tab_idx == 1, "holding mouse on Slot 1 does not ping-pong");

    cui_input_mouse_move(ui, r2.x + 60.0f, r2.y + r2.h * 0.5f);
    step_ws(ui, &ws);
    CHECK(ws.tabs[2].uid == uid0 && ws.tabs[0].uid == uid1 && ws.tabs[1].uid == uid2,
          "dragging onto Slot 2 moves Tab 0 to index 2");

    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    step_ws(ui, &ws);
    CHECK(!ws.dragging_tab && ws.tabs[2].uid == uid0, "releasing mouse commits reordered tab");

    /* 4. Drag Tab 2 back to Slot 0, then press Escape -> cancels reorder back to Slot 2! */
    cui_input_mouse_move(ui, r2.x + 40.0f, r2.y + r2.h * 0.5f);
    step_ws(ui, &ws);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    step_ws(ui, &ws);
    cui_input_mouse_move(ui, r0.x + 40.0f, r0.y + r0.h * 0.5f);
    step_ws(ui, &ws);
    CHECK(ws.tabs[0].uid == uid0, "dragged Tab 2 temporarily to Slot 0");
    cui_input_key(ui, CUI_KEY_ESCAPE, true, 0);
    step_ws(ui, &ws);
    cui_input_key(ui, CUI_KEY_ESCAPE, false, 0);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    step_ws(ui, &ws);
    CHECK(!ws.dragging_tab && ws.tabs[2].uid == uid0, "Escape during drag cancels reorder");

    /* 5. Right-click Tab 1 opens tab context menu popover */
    cui_input_mouse_move(ui, r1.x + 40.0f, r1.y + r1.h * 0.5f);
    step_ws(ui, &ws);
    cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, true);
    step_ws(ui, &ws);
    cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, false);
    step_ws(ui, &ws);
    CHECK(ws.active_tab == 1, "right-clicking Tab 1 selects Tab 1");

    /* Close popover via Escape */
    cui_input_key(ui, CUI_KEY_ESCAPE, true, 0);
    step_ws(ui, &ws);
    cui_input_key(ui, CUI_KEY_ESCAPE, false, 0);
    step_ws(ui, &ws);

    /* 6. Middle-click Tab 2 closes Tab 2 */
    click_at(ui, &ws, r2.x + 40.0f, r2.y + r2.h * 0.5f, CUI_MOUSE_MIDDLE);
    CHECK(ws.tab_count == 2, "middle-clicking Tab 2 closes it");

    /* 7. Click the 'X' close button on Tab 1 (right edge of slot 1) closes Tab 1 */
    cui_rect r1_now = slot_rect_of(ui, 1);
    click_at(ui, &ws, r1_now.x + r1_now.w - 14.0f, r1_now.y + r1_now.h * 0.5f, CUI_MOUSE_LEFT);
    CHECK(ws.tab_count == 1 && !ws.dragging_tab, "clicking Tab X button closes tab without starting drag");

    /* 7b. Closing the last remaining tab replaces it with a fresh tab instead of quitting */
    step_ws(ui, &ws);
    uint64_t last_uid = ws.tabs[0].uid;
    cui_rect r0_last = slot_rect_of(ui, 0);
    click_at(ui, &ws, r0_last.x + r0_last.w - 14.0f, r0_last.y + r0_last.h * 0.5f, CUI_MOUSE_LEFT);
    CHECK(ws.tab_count == 1 && ws.active_tab == 0 && ws.tabs[0].uid != last_uid && ws.tabs[0].pane_count == 1,
          "clicking X on last tab opens a fresh tab instead of quitting");

    /* Closing the sole pane of the last tab also replaces it with a fresh tab */
    uint64_t uid_before_pane_close = ws.tabs[0].uid;
    tf_workspace_close_pane(&ws, 0, 0);
    CHECK(ws.tab_count == 1 && ws.active_tab == 0 && ws.tabs[0].uid != uid_before_pane_close &&
          ws.tabs[0].pane_count == 1,
          "closing last pane of last tab opens a fresh tab instead of quitting");

    /* 8. Click the '+' toolbar button creates a new tab */
    cui_push_id(ui, "tb-new-tab");
    cui_id plus_id = cui_make_id(ui, CUI_ICON_PLUS);
    cui_pop_id(ui);
    cui_rect plus_r = cui_get_rect(ui, plus_id);
    if (plus_r.w > 0.0f) {
        click_at(ui, &ws, plus_r.x + plus_r.w * 0.5f, plus_r.y + plus_r.h * 0.5f, CUI_MOUSE_LEFT);
        CHECK(ws.tab_count == 2, "clicking '+' toolbar button creates new tab");
    }

    /* 9. Split pane mouse click switches active pane */
    CHECK(tf_workspace_split_pane(&ws, false), "split active tab into 2 panes");
    step_ws(ui, &ws);
    step_ws(ui, &ws);
    tf_tab *at = tf_workspace_active_tab(&ws);
    CHECK(at && at->pane_count == 2 && at->active_pane == 1, "new right pane is active");
    /* Click left pane area (x=200, y=300) */
    click_at(ui, &ws, 200.0f, 300.0f, CUI_MOUSE_LEFT);
    CHECK(at->active_pane == 0, "clicking left split pane switches active_pane to 0");

    /* 10. Horizontal trackpad scroll on overflowed tab strip shifts tab rects smoothly */
    for (int k = 0; k < 5; ++k) tf_workspace_new_local_tab(&ws, NULL, "Extra", NULL);
    step_ws(ui, &ws);
    step_ws(ui, &ws);
    cui_rect before_scroll = slot_rect_of(ui, 0);
    cui_input_mouse_move(ui, before_scroll.x + 80.0f, before_scroll.y + 16.0f);
    cui_input_scroll(ui, -3.0f, 0.0f);
    for (int k = 0; k < 6; ++k) step_ws(ui, &ws);
    cui_rect after_scroll = slot_rect_of(ui, 0);
    CHECK(after_scroll.x < before_scroll.x - 10.0f, "horizontal scroll smoothly shifts overflowed tab strip");

    /* 11. Vertical mouse wheel scroll over overflowed tab strip scrolls horizontally both ways */
    cui_input_mouse_move(ui, before_scroll.x + 80.0f, before_scroll.y + 16.0f);
    cui_input_scroll(ui, 0.0f, -3.0f);
    for (int k = 0; k < 6; ++k) step_ws(ui, &ws);
    cui_rect after_wheel_down = slot_rect_of(ui, 0);
    CHECK(after_wheel_down.x < after_scroll.x - 10.0f, "vertical mouse wheel down scrolls overflowed tab strip right");

    cui_input_scroll(ui, 0.0f, 6.0f);
    for (int k = 0; k < 10; ++k) step_ws(ui, &ws);
    cui_rect after_wheel_up = slot_rect_of(ui, 0);
    CHECK(after_wheel_up.x > after_wheel_down.x + 10.0f, "vertical mouse wheel up scrolls overflowed tab strip left");

    cui_input_scroll(ui, 0.05f, -3.0f);
    for (int k = 0; k < 6; ++k) step_ws(ui, &ws);
    cui_rect after_diag_wheel = slot_rect_of(ui, 0);
    CHECK(after_diag_wheel.x < after_wheel_up.x - 10.0f, "mostly-vertical wheel scroll still scrolls tab strip horizontally");

    /* 12. Closing a tab animates tabs to the right smoothly into place (and respects reduced motion) */
    cui_input_scroll(ui, 20.0f, 0.0f);
    for (int k = 0; k < 40; ++k) step_ws(ui, &ws);
    float orig_x1 = slot_rect_of(ui, 1).x;
    float orig_x2 = slot_rect_of(ui, 2).x;
    tf_workspace_close_tab(&ws, 1);
    step_ws(ui, &ws);
    float shift_mid1 = slot_rect_of(ui, 1).x;
    CHECK(shift_mid1 > orig_x1 + 20.0f && shift_mid1 < orig_x2,
          "closing a tab animates the next tab smoothly instead of snapping");
    step_ws(ui, &ws);
    step_ws(ui, &ws);
    float shift_mid2 = slot_rect_of(ui, 1).x;
    CHECK(shift_mid2 < shift_mid1 && shift_mid2 > orig_x1,
          "tab close animation progresses leftward across frames");

    /* Rapid second close mid-animation carries remaining offset smoothly */
    tf_workspace_close_tab(&ws, 1);
    step_ws(ui, &ws);
    float after_rapid = slot_rect_of(ui, 1).x;
    CHECK(after_rapid > shift_mid2 + 50.0f,
          "rapid tab close mid-animation carries remaining shift without snapping");

    for (int k = 0; k < 45; ++k) step_ws(ui, &ws);
    float settled_x1 = slot_rect_of(ui, 1).x;
    CHECK(fabsf(settled_x1 - orig_x1) < 0.5f, "tab close shift settles cleanly at target slot position");

    cui_set_reduced_motion(ui, true);
    tf_workspace_close_tab(&ws, 1);
    step_ws(ui, &ws);
    float snapped_x1 = slot_rect_of(ui, 1).x;
    CHECK(fabsf(snapped_x1 - orig_x1) < 0.5f, "reduced motion snaps tab shift immediately on close");

    /* 13. Primary+W closes the active tab even while terminal holds keyboard focus */
    int tabs_before_cmd_w = ws.tab_count;
    CHECK(tabs_before_cmd_w >= 2, "at least two tabs open before Primary+W shortcut");
    cui_input_key(ui, CUI_KEY_W, true, CUI_MOD_PRIMARY);
    step_ws(ui, &ws);
    cui_input_key(ui, CUI_KEY_W, false, 0);
    CHECK(ws.tab_count == tabs_before_cmd_w - 1, "Primary+W closes the current tab");

    tf_workspace_shutdown(&ws);
    app_settings_free(&chrome.settings);
    cui_destroy(ui);
}

#ifndef _WIN32
static int g_sftp_edited = 0;
static char g_sftp_edited_path[512] = "";
static void on_test_edit_remote(void *user, const tf_ssh_profile *p, tf_sftp_conn *c, const char *path) {
    (void)user; (void)p; (void)c;
    g_sftp_edited++;
    snprintf(g_sftp_edited_path, sizeof g_sftp_edited_path, "%s", path ? path : "");
}
#endif

static void test_sftp_row_clicks_and_double_click(void) {
#ifndef _WIN32
    if (access("/usr/libexec/sftp-server", X_OK) != 0) return;

    char tmpl[] = "/tmp/tf-ui-sftp-XXXXXX";
    char *root = mkdtemp(tmpl);
    if (!root) return;
    char bin_dir[512], shim[600], rdir[512], fpath[600], fpath2[600];
    snprintf(bin_dir, sizeof bin_dir, "%s/bin", root);
    snprintf(shim, sizeof shim, "%s/ssh", bin_dir);
    snprintf(rdir, sizeof rdir, "%s/remote", root);
    snprintf(fpath, sizeof fpath, "%s/notes.txt", rdir);
    snprintf(fpath2, sizeof fpath2, "%s/zeta.txt", rdir);
    mkdir(bin_dir, 0755);
    mkdir(rdir, 0755);
    FILE *f = fopen(shim, "wb");
    if (f) { fprintf(f, "#!/bin/sh\nexec /usr/libexec/sftp-server\n"); fclose(f); chmod(shim, 0755); }
    f = fopen(fpath, "wb");
    if (f) { fprintf(f, "hello\n"); fclose(f); }
    f = fopen(fpath2, "wb");
    if (f) { fprintf(f, "second\n"); fclose(f); }

    const char *orig_path = getenv("PATH");
    char *saved_path = orig_path ? strdup(orig_path) : NULL;
    char new_path[4096];
    snprintf(new_path, sizeof new_path, "%s:%s", bin_dir, orig_path ? orig_path : "/usr/bin:/bin");
    setenv("PATH", new_path, 1);

    cui_ctx *ui = cui_create(&(cui_ctx_desc){ .theme = CUI_THEME_DARK });
    cui_set_viewport(ui, 400.0f, 600.0f, 1.0f);

    tf_ssh_profile prof;
    tf_ssh_profile_defaults(&prof);
    tf_uuid_v4(prof.id);
    snprintf(prof.name, sizeof prof.name, "UI SFTP");
    snprintf(prof.host, sizeof prof.host, "localhost");
    snprintf(prof.username, sizeof prof.username, "tester");

    tf_sftp_browser *b = tf_sftp_browser_create(&prof);
    tf_sftp_browser_toggle(b, rdir);
    tf_ssh_icon_cache icons;
    memset(&icons, 0, sizeof icons);
    tf_sftp_browser_hooks hooks = { .on_edit_remote = on_test_edit_remote };

    /* Wait for background SFTP list to finish & layout */
    for (int k = 0; k < 25; ++k) {
        cui_begin_frame(ui, 0.016f);
        tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL);
        cui_end_frame(ui);
        struct timespec ts = { 0, 15000000L };
        nanosleep(&ts, NULL);
    }

    /* Find row 0 rect inside "sftp-files" scroll container */
    cui_push_id_int(ui, 0);
    cui_rect row0 = cui_get_rect(ui, cui_make_id(ui, "sftp-row"));
    cui_pop_id(ui);
    CHECK(row0.w > 100.0f && row0.h > 16.0f, "SFTP row 0 has valid laid-out rect");

    /* Double-click row 0 -> must invoke on_edit_remote for notes.txt! */
    g_sftp_edited = 0;
    float cx = row0.x + row0.w * 0.5f;
    float cy = row0.y + row0.h * 0.5f;
    cui_input_mouse_move(ui, cx, cy);
    for (int click = 0; click < 2; ++click) {
        cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
        cui_begin_frame(ui, 0.05f);
        tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL);
        cui_end_frame(ui);
        cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
        cui_begin_frame(ui, 0.05f);
        tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL);
        cui_end_frame(ui);
    }
    CHECK(g_sftp_edited == 1 && strstr(g_sftp_edited_path, "notes.txt") != NULL,
          "double-clicking SFTP row triggers on_edit_remote for notes.txt");

    /* Keyboard navigation: Down moves to row 1 (zeta.txt), Enter opens it; Up returns to notes.txt; Esc closes */
    cui_input_key(ui, CUI_KEY_DOWN, true, 0);
    cui_begin_frame(ui, 0.016f); tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL); cui_end_frame(ui);
    cui_input_key(ui, CUI_KEY_DOWN, false, 0);
    cui_input_key(ui, CUI_KEY_ENTER, true, 0);
    cui_begin_frame(ui, 0.016f); tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL); cui_end_frame(ui);
    cui_input_key(ui, CUI_KEY_ENTER, false, 0);
    CHECK(g_sftp_edited == 2 && strstr(g_sftp_edited_path, "zeta.txt") != NULL,
          "SFTP keyboard Down + Enter opens zeta.txt");

    cui_input_key(ui, CUI_KEY_UP, true, 0);
    cui_begin_frame(ui, 0.016f); tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL); cui_end_frame(ui);
    cui_input_key(ui, CUI_KEY_UP, false, 0);
    cui_input_key(ui, CUI_KEY_ENTER, true, 0);
    cui_begin_frame(ui, 0.016f); tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL); cui_end_frame(ui);
    cui_input_key(ui, CUI_KEY_ENTER, false, 0);
    CHECK(g_sftp_edited == 3 && strstr(g_sftp_edited_path, "notes.txt") != NULL,
          "SFTP keyboard Up + Enter opens notes.txt");

    /* Right-click row 1 (zeta.txt) -> context menu opens AT click point (near row 1, not top filter) */
    cui_push_id_int(ui, 1);
    cui_rect row1 = cui_get_rect(ui, cui_make_id(ui, "sftp-row"));
    cui_pop_id(ui);
    float rx = row1.x + 80.0f;
    float ry = row1.y + row1.h * 0.5f;
    cui_input_mouse_move(ui, rx, ry);
    cui_begin_frame(ui, 0.016f); tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL); cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, true);
    cui_begin_frame(ui, 0.016f); tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL); cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, false);
    cui_begin_frame(ui, 0.016f); tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL); cui_end_frame(ui);

    cui_rect ctx_r = cui_get_rect(ui, cui_make_id(ui, "sftp-row-ctx"));
    cui_rect open_r = cui_get_rect(ui, cui_make_id(ui, "sftp-ctx-open"));
    CHECK(ctx_r.w > 120.0f && ctx_r.w <= 180.0f, "SFTP context menu has compact width");
    CHECK(ctx_r.y >= row1.y - 4.0f && ctx_r.y <= row1.y + row1.h + 4.0f,
          "SFTP context menu opens right at right-clicked row (not top filter)");

    /* Click Edit in SFTP context menu -> opens zeta.txt */
    cui_input_mouse_move(ui, open_r.x + 40.0f, open_r.y + open_r.h * 0.5f);
    cui_begin_frame(ui, 0.016f); tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL); cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 0.016f); tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL); cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 0.016f); tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL); cui_end_frame(ui);
    CHECK(g_sftp_edited == 4 && strstr(g_sftp_edited_path, "zeta.txt") != NULL,
          "clicking Edit in SFTP context menu opens zeta.txt");

    cui_input_key(ui, CUI_KEY_ESCAPE, true, 0);
    cui_begin_frame(ui, 0.016f); tf_sftp_browser_draw(b, ui, &icons, &hooks, NULL); cui_end_frame(ui);
    cui_input_key(ui, CUI_KEY_ESCAPE, false, 0);
    CHECK(!tf_sftp_browser_is_open(b), "SFTP keyboard Escape closes browser");

    tf_sftp_browser_destroy(b);
    cui_destroy(ui);
    if (saved_path) { setenv("PATH", saved_path, 1); free(saved_path); }
    char rm_cmd[600];
    snprintf(rm_cmd, sizeof rm_cmd, "rm -rf '%s'", root);
    (void)system(rm_cmd);
#endif
}

static int g_srv_add_count = 0;
static int g_srv_connect_count = 0;
static int g_srv_edit_count = 0;
static char g_srv_last_id[64] = "";

static void on_test_add_ssh(void *user) { (void)user; g_srv_add_count++; }
static void on_test_connect_ssh(void *user, const char *id) {
    (void)user;
    g_srv_connect_count++;
    snprintf(g_srv_last_id, sizeof g_srv_last_id, "%s", id ? id : "");
}
static void on_test_edit_ssh(void *user, const char *id) {
    (void)user;
    g_srv_edit_count++;
    snprintf(g_srv_last_id, sizeof g_srv_last_id, "%s", id ? id : "");
}

static void test_server_dropdown_menu(void) {
    cui_ctx *ui = cui_create(&(cui_ctx_desc){ .theme = CUI_THEME_DARK });
    if (!ui) return;
    cui_set_viewport(ui, 1000.0f, 600.0f, 1.0f);

    app_chrome chrome;
    memset(&chrome, 0, sizeof chrome);
    app_settings_init(&chrome.settings);
    chrome.settings.restore_session = false;
    chrome.cli.preview_mode = true;

    tf_ssh_profile p0, p1;
    tf_ssh_profile_defaults(&p0);
    snprintf(p0.name, sizeof p0.name, "Ubuntu Home");
    snprintf(p0.icon, sizeof p0.icon, "linux");
    snprintf(p0.host, sizeof p0.host, "10.0.0.1");
    snprintf(p0.username, sizeof p0.username, "root");
    p0.port = 22;
    app_settings_upsert_ssh(&chrome.settings, &p0);

    tf_ssh_profile_defaults(&p1);
    snprintf(p1.name, sizeof p1.name, "Ionos Server");
    snprintf(p1.icon, sizeof p1.icon, "ubuntu");
    snprintf(p1.host, sizeof p1.host, "10.0.0.2");
    snprintf(p1.username, sizeof p1.username, "deploy");
    p1.port = 2222;
    app_settings_upsert_ssh(&chrome.settings, &p1);

    tf_workspace ws;
    tf_workspace_init(&ws, &chrome);
    ws.ws_hooks.on_add_ssh_server = on_test_add_ssh;
    ws.ws_hooks.on_connect_ssh = on_test_connect_ssh;
    ws.ws_hooks.on_edit_ssh_server = on_test_edit_ssh;

    g_srv_add_count = g_srv_connect_count = g_srv_edit_count = 0;
    g_srv_last_id[0] = '\0';

    step_ws(ui, &ws);
    step_ws(ui, &ws);

    /* Open server menu via right-most toolbar button */
    cui_rect tools = cui_get_rect(ui, cui_make_id(ui, "tf-header-tools"));
    CHECK(tools.w > 90.0f, "header tools rect is laid out");
    click_at(ui, &ws, tools.x + tools.w - 16.0f, tools.y + tools.h * 0.5f, CUI_MOUSE_LEFT);
    for (int k = 0; k < 10; ++k) step_ws(ui, &ws); /* settle open animation */

    cui_id pop_id = cui_make_id(ui, "tf-server-menu");
    cui_push_id_int(ui, (int)pop_id);
    cui_rect add_rect = cui_get_rect(ui, cui_make_id(ui, "srv-act-add"));
    cui_push_id_int(ui, 1);
    cui_rect srv1_rect = cui_get_rect(ui, cui_make_id(ui, "srv-row"));
    cui_pop_id(ui);
    cui_pop_id(ui);

    CHECK(add_rect.w > 180.0f && add_rect.h > 20.0f, "Add SSH Server menu item has valid rect");
    CHECK(srv1_rect.w > 180.0f && srv1_rect.h >= 40.0f, "SSH server row has 2-line card height");

    /* Click server row 1 -> connects to p1 */
    click_at(ui, &ws, srv1_rect.x + 60.0f, srv1_rect.y + srv1_rect.h * 0.5f, CUI_MOUSE_LEFT);
    CHECK(g_srv_connect_count == 1 && strcmp(g_srv_last_id, p1.id) == 0,
          "clicking server row triggers on_connect_ssh for p1");
    CHECK(g_srv_edit_count == 0, "clicking server row does not trigger edit");

    /* Re-open server menu, click Add SSH Server -> triggers on_add_ssh_server */
    for (int k = 0; k < 12; ++k) step_ws(ui, &ws);
    click_at(ui, &ws, tools.x + tools.w - 16.0f, tools.y + tools.h * 0.5f, CUI_MOUSE_LEFT);
    for (int k = 0; k < 10; ++k) step_ws(ui, &ws);
    click_at(ui, &ws, add_rect.x + 60.0f, add_rect.y + add_rect.h * 0.5f, CUI_MOUSE_LEFT);
    CHECK(g_srv_add_count == 1, "clicking Add SSH Server triggers on_add_ssh_server");

    /* Re-open server menu, hover server row 1 to reveal pencil button, click pencil -> edit only */
    for (int k = 0; k < 12; ++k) step_ws(ui, &ws);
    click_at(ui, &ws, tools.x + tools.w - 16.0f, tools.y + tools.h * 0.5f, CUI_MOUSE_LEFT);
    for (int k = 0; k < 10; ++k) step_ws(ui, &ws);
    cui_input_mouse_move(ui, srv1_rect.x + srv1_rect.w - 18.0f, srv1_rect.y + srv1_rect.h * 0.5f);
    step_ws(ui, &ws);
    step_ws(ui, &ws);
    click_at(ui, &ws, srv1_rect.x + srv1_rect.w - 18.0f, srv1_rect.y + srv1_rect.h * 0.5f, CUI_MOUSE_LEFT);
    CHECK(g_srv_edit_count == 1 && strcmp(g_srv_last_id, p1.id) == 0,
          "clicking hover-revealed pencil triggers on_edit_ssh_server for p1");
    CHECK(g_srv_connect_count == 1, "clicking pencil does not also trigger connect");

    tf_workspace_shutdown(&ws);
    app_settings_free(&chrome.settings);
    cui_destroy(ui);
}

static void test_terminal_context_menu(void) {
    cui_ctx *ui = cui_create(&(cui_ctx_desc){ .theme = CUI_THEME_DARK });
    if (!ui) return;
    cui_set_viewport(ui, 1000.0f, 600.0f, 1.0f);

    app_chrome chrome;
    memset(&chrome, 0, sizeof chrome);
    app_settings_init(&chrome.settings);
    chrome.settings.restore_session = false;
    chrome.cli.preview_mode = true;

    tf_workspace ws;
    tf_workspace_init(&ws, &chrome);
    step_ws(ui, &ws);
    step_ws(ui, &ws);

    tf_pane *ap = tf_workspace_active_pane(&ws);
    CHECK(ap != NULL, "active pane exists");
    if (!ap) { tf_workspace_shutdown(&ws); app_settings_free(&chrome.settings); cui_destroy(ui); return; }

    /* Right-click in terminal area -> opens compact context menu */
    click_at(ui, &ws, 200.0f, 200.0f, CUI_MOUSE_RIGHT);
    step_ws(ui, &ws);
    CHECK(ap->ctx_open, "right-clicking terminal opens context menu");

    char ctx_id[40];
    snprintf(ctx_id, sizeof ctx_id, "tf-ctx-%llu", (unsigned long long)ap->uid);
    cui_push_id_int(ui, (int)(ap->uid & 0x7fffffffu));
    cui_rect mr = cui_get_rect(ui, cui_make_id(ui, ctx_id));
    cui_rect find_r = cui_get_rect(ui, cui_make_id(ui, "ctx-find"));
    cui_pop_id(ui);
    CHECK(mr.w > 150.0f && mr.w <= 200.0f, "terminal context menu has compact width (<= 200px)");
    CHECK(find_r.w > 100.0f && find_r.h > 16.0f && find_r.h <= 32.0f, "context menu rows are compact");

    /* Left-click outside context menu (still on terminal!) -> closes immediately */
    click_at(ui, &ws, 700.0f, 400.0f, CUI_MOUSE_LEFT);
    CHECK(!ap->ctx_open, "clicking outside context menu on terminal closes it");

    /* Right-click again and click Find… -> opens Find bar and closes context menu */
    click_at(ui, &ws, 200.0f, 200.0f, CUI_MOUSE_RIGHT);
    step_ws(ui, &ws);
    CHECK(ap->ctx_open, "second right-click reopens context menu");
    click_at(ui, &ws, find_r.x + 40.0f, find_r.y + find_r.h * 0.5f, CUI_MOUSE_LEFT);
    CHECK(!ap->ctx_open && ap->search_open, "clicking Find in context menu opens Find and closes menu");

    /* With a file selected, right-clicking near bottom must NOT drift/slide upward over frames */
    cui_vterm_clear(ap->session, true);
    cui_vterm_feed(ap->session, "release.tar.gz", 14);
    tf_pane_select_all(ap);
    click_at(ui, &ws, 200.0f, 540.0f, CUI_MOUSE_RIGHT);
    step_ws(ui, &ws);
    cui_push_id_int(ui, (int)(ap->uid & 0x7fffffffu));
    cui_rect mr_first = cui_get_rect(ui, cui_make_id(ui, ctx_id));
    cui_pop_id(ui);
    for (int k = 0; k < 20; ++k) step_ws(ui, &ws);
    cui_push_id_int(ui, (int)(ap->uid & 0x7fffffffu));
    cui_rect mr_later = cui_get_rect(ui, cui_make_id(ui, ctx_id));
    cui_pop_id(ui);
    CHECK(ap->ctx_open && mr_first.y == mr_later.y && mr_first.h == mr_later.h,
          "context menu position and height stay stable (no upward sliding)");

    tf_workspace_shutdown(&ws);
    app_settings_free(&chrome.settings);
    cui_destroy(ui);
}

int main(void) {
    test_tab_clicks_reorder_close_context_menu();
    test_server_dropdown_menu();
    test_terminal_context_menu();
    test_sftp_row_clicks_and_double_click();
    printf("ui_interaction_tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
