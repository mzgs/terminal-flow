#include <cui/cui_app.h>
#include <cui/cui.h>
#include "app_chrome.h"
#include "file_editor.h"
#include "ssh.h"
#include "ssh_dialogs.h"
#include "workspace.h"
#include <stdio.h>

typedef struct {
    app_chrome chrome;
    tf_workspace ws;
    tf_file_editor *editor;
    tf_ssh_dialogs ssh_dlgs;
    bool prev_modal_open;
} app_state;

static void act_new_tab(cui_ctx *ui, void *user) {
    (void)ui;
    app_state *app = user;
    tf_workspace_new_local_tab(&app->ws, NULL, NULL, NULL);
}
static bool allow_app_quit(void *user) {
    app_state *app = (app_state *)user;
    if (!app) return true;
    if (tf_file_editor_prevent_close(app->editor)) return false;
    tf_workspace_flush_session(&app->ws);
    return true;
}

static void act_close_tab(cui_ctx *ui, void *user) {
    (void)ui;
    app_state *app = user;
    if (app->ws.tab_count == 1 && !allow_app_quit(app)) return;
    tf_workspace_close_tab(&app->ws, app->ws.active_tab);
}
static void act_open_file(cui_ctx *ui, void *user) {
    (void)ui;
    app_state *app = user;
    if (app->editor) tf_file_editor_open_picker(app->editor);
}
static void act_add_ssh(cui_ctx *ui, void *user) {
    (void)ui;
    app_state *app = user;
    tf_ssh_dialogs_open_add(&app->ssh_dlgs);
}
static void act_manage_ssh(cui_ctx *ui, void *user) {
    (void)ui;
    app_state *app = user;
    tf_ssh_dialogs_open_manage(&app->ssh_dlgs);
}
static void act_split_right(cui_ctx *ui, void *user) {
    (void)ui;
    app_state *app = user;
    tf_workspace_split_pane(&app->ws, false);
}
static void act_split_down(cui_ctx *ui, void *user) {
    (void)ui;
    app_state *app = user;
    tf_workspace_split_pane(&app->ws, true);
}
static void act_close_pane(cui_ctx *ui, void *user) {
    (void)ui;
    app_state *app = user;
    tf_tab *tab = tf_workspace_active_tab(&app->ws);
    if (tab) tf_workspace_close_pane(&app->ws, app->ws.active_tab, tab->active_pane);
}
static void act_next_pane(cui_ctx *ui, void *user) { (void)ui; tf_workspace_next_pane(&((app_state *)user)->ws); }
static void act_prev_pane(cui_ctx *ui, void *user) { (void)ui; tf_workspace_prev_pane(&((app_state *)user)->ws); }
static void act_next_tab(cui_ctx *ui, void *user) { (void)ui; tf_workspace_next_tab(&((app_state *)user)->ws); }
static void act_prev_tab(cui_ctx *ui, void *user) { (void)ui; tf_workspace_prev_tab(&((app_state *)user)->ws); }

static void act_find(cui_ctx *ui, void *user) { (void)ui; tf_pane_open_find(tf_workspace_active_pane(&((app_state *)user)->ws)); }
static void act_find_next(cui_ctx *ui, void *user) { (void)ui; tf_pane_find_next(tf_workspace_active_pane(&((app_state *)user)->ws)); }
static void act_find_prev(cui_ctx *ui, void *user) { (void)ui; tf_pane_find_prev(tf_workspace_active_pane(&((app_state *)user)->ws)); }
static void act_copy(cui_ctx *ui, void *user) { tf_pane_copy(tf_workspace_active_pane(&((app_state *)user)->ws), ui); }
static void act_paste(cui_ctx *ui, void *user) { tf_pane_paste(tf_workspace_active_pane(&((app_state *)user)->ws), ui); }
static void act_select_all(cui_ctx *ui, void *user) { (void)ui; tf_pane_select_all(tf_workspace_active_pane(&((app_state *)user)->ws)); }
static void act_copy_screen(cui_ctx *ui, void *user) { tf_pane_copy_screen(tf_workspace_active_pane(&((app_state *)user)->ws), ui); }
static void act_clear(cui_ctx *ui, void *user) { (void)ui; tf_pane_clear(tf_workspace_active_pane(&((app_state *)user)->ws)); }
static void act_restart(cui_ctx *ui, void *user) { (void)ui; tf_pane_restart(tf_workspace_active_pane(&((app_state *)user)->ws)); }
static void act_zoom_in(cui_ctx *ui, void *user) { (void)ui; tf_pane_zoom(tf_workspace_active_pane(&((app_state *)user)->ws), 0.1f); }
static void act_zoom_out(cui_ctx *ui, void *user) { (void)ui; tf_pane_zoom(tf_workspace_active_pane(&((app_state *)user)->ws), -0.1f); }
static void act_reset_zoom(cui_ctx *ui, void *user) { (void)ui; tf_pane_reset_zoom(tf_workspace_active_pane(&((app_state *)user)->ws)); }
static void act_status_bar(cui_ctx *ui, void *user) { (void)ui; tf_pane_show_status_bar(tf_workspace_active_pane(&((app_state *)user)->ws), 4.0); }
static void act_open_selection(cui_ctx *ui, void *user) {
    (void)ui;
    app_state *app = user;
    tf_pane_open_selection(tf_workspace_active_pane(&app->ws), &app->ws.pane_hooks, app->ws.pane_hook_user);
}
static void act_download_selection(cui_ctx *ui, void *user) {
    (void)ui;
    app_state *app = user;
    tf_pane_download_selection(tf_workspace_active_pane(&app->ws), &app->ws.pane_hooks, app->ws.pane_hook_user);
}
static void act_edit_selection(cui_ctx *ui, void *user) {
    (void)ui;
    app_state *app = user;
    tf_pane_edit_selection(tf_workspace_active_pane(&app->ws), &app->ws.pane_hooks, app->ws.pane_hook_user);
}
static void act_extract_selection(cui_ctx *ui, void *user) {
    (void)ui;
    tf_pane_extract_selection(tf_workspace_active_pane(&((app_state *)user)->ws));
}
static void act_run_selection(cui_ctx *ui, void *user) {
    (void)ui;
    tf_pane_run_selection(tf_workspace_active_pane(&((app_state *)user)->ws));
}
static void act_search_selection(cui_ctx *ui, void *user) {
    (void)ui;
    tf_pane_search_selection(tf_workspace_active_pane(&((app_state *)user)->ws));
}

typedef struct {
    app_state *app;
    int index;
} quick_cmd_ctx;

static quick_cmd_ctx g_quick_cmd_ctxs[64];
static quick_cmd_ctx g_ssh_server_ctxs[64];

static void run_quick_cmd_by_idx(cui_ctx *ui, void *user) {
    (void)ui;
    quick_cmd_ctx *c = (quick_cmd_ctx *)user;
    if (!c || !c->app) return;
    if (c->index >= 0 && c->index < c->app->chrome.settings.quick_command_count) {
        tf_pane_send_quick_command(tf_workspace_active_pane(&c->app->ws),
                                   c->app->chrome.settings.quick_commands[c->index].command);
    }
    c->app->ws.focus_active_pane = true;
}

static void connect_ssh_by_idx(cui_ctx *ui, void *user) {
    (void)ui;
    quick_cmd_ctx *c = (quick_cmd_ctx *)user;
    if (!c || !c->app) return;
    if (c->index >= 0 && c->index < c->app->chrome.settings.ssh_server_count) {
        tf_workspace_connect_ssh(&c->app->ws, c->app->chrome.settings.ssh_servers[c->index].id, NULL);
    }
}

static void palette_provider(app_palette_builder *builder, void *user) {
    app_state *app = (app_state *)user;
    int n = app->chrome.settings.quick_command_count;
    if (n > 64) n = 64;
    for (int i = 0; i < n; ++i) {
        g_quick_cmd_ctxs[i].app = app;
        g_quick_cmd_ctxs[i].index = i;
        app_palette_add(builder, &(app_palette_command){
            .title = app->chrome.settings.quick_commands[i].name,
            .icon = CUI_ICON_PLAY,
            .group = "Quick Commands",
            .on_trigger = run_quick_cmd_by_idx,
            .user = &g_quick_cmd_ctxs[i],
        });
    }
    int sn = app->chrome.settings.ssh_server_count;
    if (sn > 64) sn = 64;
    for (int i = 0; i < sn; ++i) {
        const tf_ssh_profile *p = &app->chrome.settings.ssh_servers[i];
        char label[256];
        snprintf(label, sizeof label, "%s (%s@%s:%u)", p->name, p->username, p->host, (unsigned)p->port);
        g_ssh_server_ctxs[i].app = app;
        g_ssh_server_ctxs[i].index = i;
        app_palette_add(builder, &(app_palette_command){
            .title = label,
            .icon = CUI_ICON_SERVER,
            .group = "Servers",
            .on_trigger = connect_ssh_by_idx,
            .user = &g_ssh_server_ctxs[i],
        });
    }
}

static void sync_action_states(app_state *app) {
    bool can_split = tf_workspace_can_split(&app->ws);
    bool has_splits = tf_workspace_has_splits(&app->ws);
    bool multi_tab = app->ws.tab_count > 1;
    tf_pane *ap = tf_workspace_active_pane(&app->ws);
    tf_pane_selection_caps sc;
    tf_pane_selection_query(ap, &sc);

    app_chrome_set_action_enabled(&app->chrome, "split_right", can_split);
    app_chrome_set_action_enabled(&app->chrome, "split_down", can_split);
    app_chrome_set_action_enabled(&app->chrome, "next_pane", has_splits);
    app_chrome_set_action_enabled(&app->chrome, "prev_pane", has_splits);
    app_chrome_set_action_enabled(&app->chrome, "next_tab", multi_tab);
    app_chrome_set_action_enabled(&app->chrome, "prev_tab", multi_tab);
    app_chrome_set_action_enabled(&app->chrome, "copy", sc.has_selection);
    app_chrome_set_action_enabled(&app->chrome, "paste", ap != NULL);
    app_chrome_set_action_enabled(&app->chrome, "select_all", ap != NULL);
    app_chrome_set_action_enabled(&app->chrome, "open_selection", sc.can_open);
    app_chrome_set_action_enabled(&app->chrome, "download_selection", sc.can_download);
    app_chrome_set_action_enabled(&app->chrome, "edit_selection", sc.can_edit);
    app_chrome_set_action_enabled(&app->chrome, "extract_selection", sc.can_extract);
    app_chrome_set_action_enabled(&app->chrome, "run_selection", sc.can_run);
    app_chrome_set_action_enabled(&app->chrome, "search_selection", sc.can_search);
}

static void on_pane_edit_file(void *user, tf_pane *pane, const char *path) {
    app_state *app = (app_state *)user;
    if (!app || !app->editor || !pane || !path || !path[0]) return;
    if (pane->kind == TF_TAB_SSH && pane->has_ssh_profile && pane->browser) {
        tf_file_editor_open_remote(app->editor, &pane->ssh_profile,
                                   tf_sftp_browser_conn(pane->browser), path);
    } else {
        tf_file_editor_open_local(app->editor, path);
    }
}

static void on_pane_notify(void *user, cui_ctx *ui, const char *msg, cui_tone tone) {
    app_state *app = (app_state *)user;
    if (app && msg && msg[0]) app_chrome_notify(&app->chrome, ui, msg, tone);
}

static void on_sftp_edit_remote(void *user, const tf_ssh_profile *profile,
                                tf_sftp_conn *conn, const char *remote_path) {
    app_state *app = (app_state *)user;
    if (app && app->editor && profile && conn && remote_path) {
        tf_file_editor_open_remote(app->editor, profile, conn, remote_path);
    }
}

static void on_sftp_closed(void *user) {
    app_state *app = (app_state *)user;
    if (app) app->ws.focus_active_pane = true;
}

static void on_ws_open_file_picker(void *user) {
    app_state *app = (app_state *)user;
    if (app && app->editor) tf_file_editor_open_picker(app->editor);
}

static void on_ws_add_ssh(void *user) {
    app_state *app = (app_state *)user;
    if (app) tf_ssh_dialogs_open_add(&app->ssh_dlgs);
}

static void on_ws_edit_ssh(void *user, const char *profile_id) {
    app_state *app = (app_state *)user;
    if (app) tf_ssh_dialogs_open_edit(&app->ssh_dlgs, &app->chrome.settings, profile_id);
}

static void on_ws_manage_ssh(void *user) {
    app_state *app = (app_state *)user;
    if (app) tf_ssh_dialogs_open_manage(&app->ssh_dlgs);
}

static void on_ssh_dialog_connect(void *user, const char *profile_id) {
    app_state *app = (app_state *)user;
    if (app && profile_id) tf_workspace_connect_ssh(&app->ws, profile_id, NULL);
}

static void on_ssh_profiles_changed(void *user) {
    app_state *app = (app_state *)user;
    if (app) tf_workspace_sync_ssh_profiles(&app->ws);
}

static void frame(cui_ctx *ui, void *user) {
    app_state *app = user;
    app_chrome_begin_frame(&app->chrome, ui);

    if (!app->editor) app->editor = tf_file_editor_create();
    if (!app->ws.initialized) {
        tf_ssh_dialogs_init(&app->ssh_dlgs);
        tf_workspace_init(&app->ws, &app->chrome);
        app->ws.pane_hooks.on_edit_file = on_pane_edit_file;
        app->ws.pane_hooks.on_notify = on_pane_notify;
        app->ws.pane_hook_user = app;
        app->ws.sftp_hooks.on_edit_remote = on_sftp_edit_remote;
        app->ws.sftp_hooks.on_closed = on_sftp_closed;
        app->ws.sftp_hook_user = app;
        app->ws.ws_hooks.on_open_file_picker = on_ws_open_file_picker;
        app->ws.ws_hooks.on_add_ssh_server = on_ws_add_ssh;
        app->ws.ws_hooks.on_edit_ssh_server = on_ws_edit_ssh;
        app->ws.ws_hooks.on_manage_ssh_servers = on_ws_manage_ssh;
        app->ws.ws_hook_user = app;
    }

    bool modal_open = tf_file_editor_is_open(app->editor) || tf_ssh_dialogs_is_open(&app->ssh_dlgs);
    if (app->prev_modal_open && !modal_open) {
        app->ws.focus_active_pane = true;
    }
    app->prev_modal_open = modal_open;
    app->ws.modal_open = modal_open;

    sync_action_states(app);
    tf_workspace_frame(&app->ws, ui);
    tf_file_editor_draw(app->editor, ui);

    static const tf_ssh_dialogs_hooks ssh_hooks = {
        .on_connect = on_ssh_dialog_connect,
        .on_profiles_changed = on_ssh_profiles_changed,
    };
    tf_ssh_dialogs_draw(&app->ssh_dlgs, ui, &app->chrome, &app->ws.ssh_icons, &ssh_hooks, app);

    app_chrome_end_frame(&app->chrome, ui);
}

int main(int argc, char **argv) {
    int askpass_rc = 0;
    if (tf_ssh_askpass_main(argc, argv, &askpass_rc)) return askpass_rc;

    static app_state app;
    static const app_action_desc actions[] = {
        { .id = "new_tab",       .title = "New tab",          .icon = CUI_ICON_PLUS,         .menu = APP_MENU_FILE, .default_combo = { CUI_MOD_PRIMARY, CUI_KEY_T }, .on_trigger = act_new_tab },
        { .id = "open_file",     .title = "Open file…",       .icon = CUI_ICON_FILE_TEXT,    .menu = APP_MENU_FILE, .default_combo = { CUI_MOD_PRIMARY, CUI_KEY_O }, .on_trigger = act_open_file },
        { .id = "add_ssh",       .title = "Add SSH server…",  .icon = CUI_ICON_SERVER,       .menu = APP_MENU_FILE, .on_trigger = act_add_ssh },
        { .id = "manage_ssh",    .title = "Manage SSH servers…", .icon = CUI_ICON_SERVER,    .menu = APP_MENU_FILE, .default_combo = { CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_S }, .on_trigger = act_manage_ssh },
        { .id = "close_tab",     .title = "Close tab",        .icon = CUI_ICON_X,            .menu = APP_MENU_FILE, .default_combo = { CUI_MOD_PRIMARY, CUI_KEY_W }, .on_trigger = act_close_tab },
        { .id = "find",          .title = "Find…",            .icon = CUI_ICON_SEARCH,       .menu = APP_MENU_EDIT, .default_combo = { CUI_MOD_PRIMARY, CUI_KEY_F }, .on_trigger = act_find },
        { .id = "find_next",     .title = "Find next",        .icon = CUI_ICON_CHEVRON_DOWN, .menu = APP_MENU_EDIT, .default_combo = { CUI_MOD_PRIMARY, CUI_KEY_G }, .on_trigger = act_find_next },
        { .id = "find_prev",     .title = "Find previous",    .icon = CUI_ICON_CHEVRON_UP,   .menu = APP_MENU_EDIT, .default_combo = { CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_G }, .on_trigger = act_find_prev },
        { .id = "copy",          .title = "Copy",             .icon = CUI_ICON_COPY,         .menu =
#ifdef __APPLE__
            APP_MENU_NONE,
#else
            APP_MENU_EDIT,
#endif
            .hide_from_keybindings = true, .disabled = true, .on_trigger = act_copy },
        { .id = "paste",         .title = "Paste",            .icon = CUI_ICON_CLIPBOARD,    .menu =
#ifdef __APPLE__
            APP_MENU_NONE,
#else
            APP_MENU_EDIT,
#endif
            .hide_from_keybindings = true, .on_trigger = act_paste },
        { .id = "select_all",    .title = "Select all",       .icon = CUI_ICON_SQUARE,       .menu =
#ifdef __APPLE__
            APP_MENU_NONE,
#else
            APP_MENU_EDIT,
#endif
            .hide_from_keybindings = true, .on_trigger = act_select_all },
        { .id = "copy_screen",   .title = "Copy screen",      .icon = CUI_ICON_COPY,         .menu = APP_MENU_EDIT, .default_combo = { CUI_MOD_PRIMARY | CUI_MOD_ALT, CUI_KEY_C }, .on_trigger = act_copy_screen },
        { .id = "clear_terminal",.title = "Clear terminal",   .icon = CUI_ICON_TRASH_2,      .menu = APP_MENU_EDIT, .default_combo = { CUI_MOD_PRIMARY, CUI_KEY_K }, .on_trigger = act_clear },
        { .id = "open_selection",.title = "Open selected link or file", .icon = CUI_ICON_EXTERNAL_LINK, .menu = APP_MENU_EDIT, .default_combo = { CUI_MOD_PRIMARY, CUI_KEY_ENTER }, .disabled = true, .on_trigger = act_open_selection },
        { .id = "download_selection", .title = "Download selected file…", .icon = CUI_ICON_DOWNLOAD, .menu = APP_MENU_EDIT, .hide_from_keybindings = true, .disabled = true, .on_trigger = act_download_selection },
        { .id = "edit_selection",     .title = "Edit selected file…",     .icon = CUI_ICON_PENCIL,   .menu = APP_MENU_EDIT, .hide_from_keybindings = true, .disabled = true, .on_trigger = act_edit_selection },
        { .id = "extract_selection",  .title = "Extract selected archive",.icon = CUI_ICON_ARCHIVE,  .menu = APP_MENU_EDIT, .hide_from_keybindings = true, .disabled = true, .on_trigger = act_extract_selection },
        { .id = "run_selection",      .title = "Run",                     .icon = CUI_ICON_PLAY,     .menu = APP_MENU_EDIT, .hide_from_keybindings = true, .disabled = true, .on_trigger = act_run_selection },
        { .id = "search_selection",   .title = "Search selection with Google", .icon = CUI_ICON_SEARCH, .menu = APP_MENU_EDIT, .hide_from_keybindings = true, .disabled = true, .on_trigger = act_search_selection },
        { .id = "restart_shell", .title = "Restart shell",    .icon = CUI_ICON_ROTATE_CCW,   .menu = APP_MENU_FILE, .default_combo = { CUI_MOD_PRIMARY, CUI_KEY_R }, .on_trigger = act_restart },
        { .id = "zoom_in",       .title = "Zoom in",          .icon = CUI_ICON_PLUS,         .menu = APP_MENU_VIEW, .default_combo = { CUI_MOD_PRIMARY, CUI_KEY_EQUAL }, .on_trigger = act_zoom_in },
        { .id = "zoom_out",      .title = "Zoom out",         .icon = CUI_ICON_MINUS,        .menu = APP_MENU_VIEW, .default_combo = { CUI_MOD_PRIMARY, CUI_KEY_MINUS }, .on_trigger = act_zoom_out },
        { .id = "reset_zoom",    .title = "Actual size",      .icon = CUI_ICON_ROTATE_CCW,   .menu = APP_MENU_VIEW, .default_combo = { CUI_MOD_PRIMARY, CUI_KEY_0 }, .on_trigger = act_reset_zoom },
        { .id = "show_status",   .title = "Show status bar",  .icon = CUI_ICON_INFO,         .menu = APP_MENU_VIEW, .default_combo = { CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_B }, .on_trigger = act_status_bar },
        { .id = "split_right",   .title = "Split right",      .icon = CUI_ICON_PANEL_LEFT,   .menu = APP_MENU_VIEW, .default_combo = { CUI_MOD_PRIMARY, CUI_KEY_D }, .on_trigger = act_split_right },
        { .id = "split_down",    .title = "Split down",       .icon = CUI_ICON_LAYERS,       .menu = APP_MENU_VIEW, .default_combo = { CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_D }, .on_trigger = act_split_down },
        { .id = "close_pane",    .title = "Close pane",       .icon = CUI_ICON_X,            .menu = APP_MENU_VIEW, .default_combo = { CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_W }, .on_trigger = act_close_pane },
        { .id = "next_pane",     .title = "Next pane",        .icon = CUI_ICON_CHEVRON_RIGHT,.menu = APP_MENU_VIEW, .default_combo = { CUI_MOD_PRIMARY | CUI_MOD_ALT, CUI_KEY_RIGHT }, .on_trigger = act_next_pane },
        { .id = "prev_pane",     .title = "Previous pane",    .icon = CUI_ICON_CHEVRON_LEFT, .menu = APP_MENU_VIEW, .default_combo = { CUI_MOD_PRIMARY | CUI_MOD_ALT, CUI_KEY_LEFT }, .on_trigger = act_prev_pane },
        { .id = "next_tab",      .title = "Next tab",         .icon = CUI_ICON_CHEVRON_RIGHT,.menu = APP_MENU_VIEW, .default_combo = { CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_RIGHT_BRACKET }, .on_trigger = act_next_tab },
        { .id = "prev_tab",      .title = "Previous tab",     .icon = CUI_ICON_CHEVRON_LEFT, .menu = APP_MENU_VIEW, .default_combo = { CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_LEFT_BRACKET }, .on_trigger = act_prev_tab },
    };

    int exit_code = 0;
    if (!app_chrome_init(&app.chrome, argc, argv, &exit_code))
        return exit_code;
    app_chrome_register_actions(&app.chrome, actions,
                                sizeof actions / sizeof actions[0], &app);
    app_chrome_set_palette_provider(&app.chrome, palette_provider, &app);
    app_chrome_set_quit_guard(&app.chrome, allow_app_quit, &app);

    cui_app_desc desc = app_chrome_app_desc(&app.chrome);
    int status = cui_app_run(&desc, frame, &app);
    tf_file_editor_destroy(app.editor);
    tf_workspace_shutdown(&app.ws);
    app_chrome_shutdown(&app.chrome);
    return status;
}
