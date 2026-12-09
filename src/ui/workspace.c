#include "workspace.h"
#include "aead_gcm.h"
#include "automation.h"
#include "platform.h"
#include "tab_strip.h"
#include <cui/cui_app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t g_next_tab_uid = 1;

static uint64_t fnv1a_update(uint64_t h, const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static uint64_t hash_snapshot(const tf_session_snapshot *s) {
    uint64_t h = 14695981039346656037ULL;
    h = fnv1a_update(h, &s->version, sizeof s->version);
    h = fnv1a_update(h, s->active_tab, strlen(s->active_tab));
    h = fnv1a_update(h, &s->tab_count, sizeof s->tab_count);
    for (int i = 0; i < s->tab_count; ++i) {
        const tf_tab_snapshot *t = &s->tabs[i];
        h = fnv1a_update(h, t->id, strlen(t->id));
        h = fnv1a_update(h, &t->kind, sizeof t->kind);
        h = fnv1a_update(h, t->directory, strlen(t->directory));
        h = fnv1a_update(h, t->profile_id, strlen(t->profile_id));
        h = fnv1a_update(h, &t->font_scale, sizeof t->font_scale);
        h = fnv1a_update(h, &t->scroll_offset, sizeof t->scroll_offset);
        h = fnv1a_update(h, &t->browser_width, sizeof t->browser_width);
        h = fnv1a_update(h, &t->output_count, sizeof t->output_count);
        for (int k = 0; k < t->output_count; ++k) {
            if (t->output[k]) h = fnv1a_update(h, t->output[k], strlen(t->output[k]));
            h = fnv1a_update(h, "\n", 1);
        }
    }
    return h;
}

static const char *local_shell_basename(void) {
    const char *sh = getenv("SHELL");
#ifdef _WIN32
    if (!sh || !sh[0]) return "powershell.exe";
#else
    if (!sh || !sh[0]) return "shell";
#endif
    const char *slash = strrchr(sh, '/');
#ifdef _WIN32
    const char *bs = strrchr(sh, '\\');
    if (bs && (!slash || bs > slash)) slash = bs;
#endif
    return (slash && slash[1]) ? slash + 1 : sh;
}

static void format_display_dir(const char *dir, char *out, size_t cap) {
    if (!dir || !dir[0]) {
        snprintf(out, cap, "~");
        return;
    }
    char home[1024];
    if (app_home_dir(home, sizeof home) && home[0]) {
        size_t hlen = strlen(home);
        if (strncmp(dir, home, hlen) == 0) {
            if (dir[hlen] == '\0') {
                snprintf(out, cap, "~");
                return;
            }
            if (dir[hlen] == '/' || dir[hlen] == '\\') {
                snprintf(out, cap, "~%s", dir + hlen);
                return;
            }
        }
    }
    if (strcmp(dir, "/") == 0) {
        snprintf(out, cap, "/");
        return;
    }
    size_t len = strlen(dir);
    while (len > 1 && (dir[len - 1] == '/' || dir[len - 1] == '\\')) len--;
    const char *last = NULL;
    for (size_t i = 0; i < len; ++i) {
        if (dir[i] == '/' || dir[i] == '\\') last = dir + i;
    }
    if (last && (size_t)(last - dir) + 1 < len) {
        size_t base_len = len - (size_t)(last - dir) - 1;
        if (base_len >= cap) base_len = cap - 1;
        memcpy(out, last + 1, base_len);
        out[base_len] = '\0';
        return;
    }
    snprintf(out, cap, "%s", dir);
}

void tf_workspace_pane_title(const tf_workspace *ws, const tf_pane *pane, char *out, size_t out_cap) {
    if (!out || out_cap == 0) return;
    if (!pane) {
        snprintf(out, out_cap, "Terminal");
        return;
    }
    if (pane->custom_title[0]) {
        snprintf(out, out_cap, "%s", pane->custom_title);
        return;
    }
    if (pane->kind == TF_TAB_SSH) {
        if (ws && ws->chrome) {
            int idx = app_settings_find_ssh(&ws->chrome->settings, pane->profile_id);
            if (idx >= 0) {
                snprintf(out, out_cap, "%s", ws->chrome->settings.ssh_servers[idx].name);
                return;
            }
        }
        snprintf(out, out_cap, "Missing SSH profile");
        return;
    }
    char dir_short[256];
    format_display_dir(tf_pane_current_dir(pane), dir_short, sizeof dir_short);
    snprintf(out, out_cap, "%s — %s", dir_short, local_shell_basename());
}

void tf_workspace_tab_title(const tf_workspace *ws, const tf_tab *tab, char *out, size_t out_cap) {
    if (!tab || tab->pane_count <= 0) {
        if (out && out_cap) snprintf(out, out_cap, "Terminal");
        return;
    }
    int idx = (tab->active_pane >= 0 && tab->active_pane < tab->pane_count) ? tab->active_pane : 0;
    tf_workspace_pane_title(ws, tab->panes[idx], out, out_cap);
}

tf_tab *tf_workspace_active_tab(tf_workspace *ws) {
    if (!ws || ws->active_tab < 0 || ws->active_tab >= ws->tab_count) return NULL;
    return &ws->tabs[ws->active_tab];
}

tf_pane *tf_workspace_active_pane(tf_workspace *ws) {
    tf_tab *tab = tf_workspace_active_tab(ws);
    if (!tab || tab->active_pane < 0 || tab->active_pane >= tab->pane_count) return NULL;
    return tab->panes[tab->active_pane];
}

bool tf_workspace_can_split(const tf_workspace *ws) {
    if (!ws || ws->active_tab < 0 || ws->active_tab >= ws->tab_count) return false;
    return ws->tabs[ws->active_tab].pane_count < TF_MAX_PANES_PER_TAB;
}

bool tf_workspace_has_splits(const tf_workspace *ws) {
    if (!ws || ws->active_tab < 0 || ws->active_tab >= ws->tab_count) return false;
    return ws->tabs[ws->active_tab].pane_count > 1;
}

static bool append_tab(tf_workspace *ws, tf_pane *initial_pane, const char *saved_id, float browser_width) {
    if (!ws || !initial_pane) return false;
    if (ws->tab_count >= ws->tab_cap) {
        int nc = ws->tab_cap ? ws->tab_cap * 2 : 8;
        tf_tab *nt = (tf_tab *)realloc(ws->tabs, (size_t)nc * sizeof(tf_tab));
        if (!nt) return false;
        ws->tabs = nt;
        ws->tab_cap = nc;
    }
    tf_tab *t = &ws->tabs[ws->tab_count++];
    memset(t, 0, sizeof *t);
    t->uid = g_next_tab_uid++;
    if (saved_id && tf_uuid_valid(saved_id)) {
        snprintf(t->saved_id, sizeof t->saved_id, "%s", saved_id);
    } else {
        tf_uuid_v4(t->saved_id);
    }
    t->panes[0] = initial_pane;
    t->pane_count = 1;
    t->active_pane = 0;
    t->browser_width = (browser_width >= TF_BROWSER_WIDTH_MIN && browser_width <= TF_BROWSER_WIDTH_MAX)
                           ? browser_width : TF_BROWSER_WIDTH_DEFAULT;
    return true;
}

int tf_workspace_new_local_tab(tf_workspace *ws, const char *cwd, const char *custom_title,
                               const char *startup_cmd) {
    if (!ws) return -1;
    const char *dir = cwd;
    if ((!dir || !dir[0]) && ws->chrome && ws->chrome->settings.default_directory[0]) {
        dir = ws->chrome->settings.default_directory;
    }
    tf_pane *p = tf_pane_create_local(dir, 1.0f, custom_title);
    if (!p) return -1;
    if (!append_tab(ws, p, NULL, TF_BROWSER_WIDTH_DEFAULT)) {
        tf_pane_destroy(p);
        return -1;
    }
    if (startup_cmd && startup_cmd[0]) {
        tf_pane_send_command(p, startup_cmd);
    }
    ws->active_tab = ws->tab_count - 1;
    ws->focus_active_pane = true;
    return ws->active_tab;
}

int tf_workspace_connect_ssh(tf_workspace *ws, const char *profile_id, const char *remote_dir) {
    if (!ws || !ws->chrome || !profile_id || !profile_id[0]) return -1;
    int idx = app_settings_find_ssh(&ws->chrome->settings, profile_id);
    if (idx < 0) return -1;
    const tf_ssh_profile *prof = &ws->chrome->settings.ssh_servers[idx];
    tf_pane *p = tf_pane_create_ssh(prof, remote_dir, 1.0f);
    if (!p) return -1;
    if (!append_tab(ws, p, NULL, TF_BROWSER_WIDTH_DEFAULT)) {
        tf_pane_destroy(p);
        return -1;
    }
    ws->active_tab = ws->tab_count - 1;
    ws->focus_active_pane = true;
    return ws->active_tab;
}

void tf_workspace_sync_ssh_profiles(tf_workspace *ws) {
    if (!ws || !ws->chrome) return;
    for (int i = 0; i < ws->tab_count; ++i) {
        for (int p = 0; p < ws->tabs[i].pane_count; ++p) {
            tf_pane *pane = ws->tabs[i].panes[p];
            if (!pane || pane->kind != TF_TAB_SSH) continue;
            int idx = app_settings_find_ssh(&ws->chrome->settings, pane->profile_id);
            tf_pane_configure_ssh(pane, idx >= 0 ? &ws->chrome->settings.ssh_servers[idx] : NULL);
        }
    }
}

void tf_workspace_toggle_sftp(tf_workspace *ws) {
    tf_pane *ap = tf_workspace_active_pane(ws);
    if (!ap || ap->kind != TF_TAB_SSH || !ap->browser) return;
    bool was_open = tf_sftp_browser_is_open(ap->browser);
    tf_sftp_browser_toggle(ap->browser, tf_pane_current_dir(ap));
    if (was_open) ws->focus_active_pane = true;
}

void tf_workspace_select_tab(tf_workspace *ws, int tab_idx) {
    if (!ws || tab_idx < 0 || tab_idx >= ws->tab_count) return;
    ws->active_tab = tab_idx;
    ws->focus_active_pane = true;
}

void tf_workspace_next_tab(tf_workspace *ws) {
    if (!ws || ws->tab_count <= 1) return;
    ws->active_tab = (ws->active_tab + 1) % ws->tab_count;
    ws->focus_active_pane = true;
}

void tf_workspace_prev_tab(tf_workspace *ws) {
    if (!ws || ws->tab_count <= 1) return;
    ws->active_tab = (ws->active_tab - 1 + ws->tab_count) % ws->tab_count;
    ws->focus_active_pane = true;
}

void tf_workspace_move_tab(tf_workspace *ws, int from_idx, int to_idx) {
    if (!ws || from_idx < 0 || from_idx >= ws->tab_count || to_idx < 0 || to_idx >= ws->tab_count)
        return;
    if (from_idx == to_idx) return;
    tf_tab moved = ws->tabs[from_idx];
    if (from_idx < to_idx) {
        memmove(&ws->tabs[from_idx], &ws->tabs[from_idx + 1], (size_t)(to_idx - from_idx) * sizeof(tf_tab));
    } else {
        memmove(&ws->tabs[to_idx + 1], &ws->tabs[to_idx], (size_t)(from_idx - to_idx) * sizeof(tf_tab));
    }
    ws->tabs[to_idx] = moved;
    if (ws->active_tab == from_idx) ws->active_tab = to_idx;
    else if (from_idx < ws->active_tab && ws->active_tab <= to_idx) ws->active_tab--;
    else if (to_idx <= ws->active_tab && ws->active_tab < from_idx) ws->active_tab++;
}

void tf_workspace_close_tab(tf_workspace *ws, int tab_idx) {
    if (!ws || tab_idx < 0 || tab_idx >= ws->tab_count) return;
    if (ws->dragging_tab) ws->dragging_tab = false;

    /* Closing the last tab replaces it with a fresh local tab instead of quitting. */
    if (ws->tab_count == 1) {
        if (tf_workspace_new_local_tab(ws, NULL, NULL, NULL) < 0) return;
        tf_tab *old = &ws->tabs[0];
        for (int i = 0; i < old->pane_count; ++i) tf_pane_destroy(old->panes[i]);
        ws->tabs[0] = ws->tabs[1];
        ws->tab_count = 1;
        ws->active_tab = 0;
        ws->focus_active_pane = true;
        return;
    }

    tf_tab *t = &ws->tabs[tab_idx];
    float carry_shift = t->close_shift_cur + (float)(TF_TAB_SLOT_W + TF_TAB_SLOT_GAP);
    for (int i = 0; i < t->pane_count; ++i) tf_pane_destroy(t->panes[i]);
    for (int i = tab_idx; i + 1 < ws->tab_count; ++i) ws->tabs[i] = ws->tabs[i + 1];
    ws->tab_count--;
    if (tab_idx < ws->tab_count) {
        ws->tabs[tab_idx].close_shift_target += carry_shift;
        ws->tabs[tab_idx].close_shift_cur += carry_shift;
    }

    if (ws->active_tab == tab_idx) {
        if (ws->active_tab >= ws->tab_count) ws->active_tab = ws->tab_count - 1;
        ws->focus_active_pane = true;
    } else if (tab_idx < ws->active_tab) {
        ws->active_tab--;
    }
}

bool tf_workspace_split_pane(tf_workspace *ws, bool vertical) {
    tf_tab *tab = tf_workspace_active_tab(ws);
    if (!tab || tab->pane_count >= TF_MAX_PANES_PER_TAB) return false;
    tf_pane *src = tab->panes[tab->active_pane];
    if (!src) return false;

    /* First split sets the tab's single axis; subsequent splits append along the same axis. */
    if (tab->pane_count == 1) {
        tab->split_vertical = vertical;
    }
    tf_pane *np = NULL;
    if (src->kind == TF_TAB_SSH && src->has_ssh_profile) {
        np = tf_pane_create_ssh(&src->ssh_profile, tf_pane_current_dir(src), src->font_scale);
    } else {
        np = tf_pane_create_local(tf_pane_current_dir(src), src->font_scale, NULL);
    }
    if (!np) return false;
    tab->panes[tab->pane_count] = np;
    tab->active_pane = tab->pane_count;
    tab->pane_count++;
    ws->focus_active_pane = true;
    return true;
}

void tf_workspace_close_pane(tf_workspace *ws, int tab_idx, int pane_idx) {
    if (!ws || tab_idx < 0 || tab_idx >= ws->tab_count) return;
    tf_tab *tab = &ws->tabs[tab_idx];
    if (pane_idx < 0 || pane_idx >= tab->pane_count) return;
    if (tab->pane_count == 1) {
        tf_workspace_close_tab(ws, tab_idx);
        return;
    }
    tf_pane_destroy(tab->panes[pane_idx]);
    for (int i = pane_idx; i + 1 < tab->pane_count; ++i) tab->panes[i] = tab->panes[i + 1];
    tab->pane_count--;
    tab->panes[tab->pane_count] = NULL;
    if (tab->active_pane == pane_idx) {
        if (tab->active_pane >= tab->pane_count) tab->active_pane = tab->pane_count - 1;
        if (tab_idx == ws->active_tab) ws->focus_active_pane = true;
    } else if (pane_idx < tab->active_pane) {
        tab->active_pane--;
    }
}

void tf_workspace_select_pane(tf_workspace *ws, int tab_idx, int pane_idx) {
    if (!ws || tab_idx < 0 || tab_idx >= ws->tab_count) return;
    tf_tab *tab = &ws->tabs[tab_idx];
    if (pane_idx < 0 || pane_idx >= tab->pane_count) return;
    tab->active_pane = pane_idx;
    if (tab_idx == ws->active_tab) ws->focus_active_pane = true;
}

void tf_workspace_next_pane(tf_workspace *ws) {
    tf_tab *tab = tf_workspace_active_tab(ws);
    if (!tab || tab->pane_count <= 1) return;
    tab->active_pane = (tab->active_pane + 1) % tab->pane_count;
    ws->focus_active_pane = true;
}

void tf_workspace_prev_pane(tf_workspace *ws) {
    tf_tab *tab = tf_workspace_active_tab(ws);
    if (!tab || tab->pane_count <= 1) return;
    tab->active_pane = (tab->active_pane - 1 + tab->pane_count) % tab->pane_count;
    ws->focus_active_pane = true;
}

static bool capture_snapshot(const tf_workspace *ws, tf_session_snapshot *out) {
    tf_session_snapshot_init(out);
    if (!ws) return false;
    if (ws->active_tab >= 0 && ws->active_tab < ws->tab_count) {
        snprintf(out->active_tab, sizeof out->active_tab, "%s", ws->tabs[ws->active_tab].saved_id);
    }
    for (int i = 0; i < ws->tab_count; ++i) {
        const tf_tab *tab = &ws->tabs[i];
        const tf_pane *p = (tab->active_pane >= 0 && tab->active_pane < tab->pane_count)
                               ? tab->panes[tab->active_pane] : NULL;
        if (!p) continue;
        tf_tab_snapshot ts;
        memset(&ts, 0, sizeof ts);
        snprintf(ts.id, sizeof ts.id, "%s", tab->saved_id);
        ts.kind = p->kind;
        snprintf(ts.directory, sizeof ts.directory, "%s", tf_pane_current_dir(p));
        snprintf(ts.profile_id, sizeof ts.profile_id, "%s", p->profile_id);
        ts.font_scale = p->font_scale;
        ts.scroll_offset = p->session ? (float)cui_vterm_scroll_offset(p->session) : 0.0f;
        ts.browser_width = tab->browser_width;
        if (p->kind == TF_TAB_LOCAL) {
            tf_pane_capture_output(p, &ts.output, &ts.output_count);
        }
        bool added = tf_session_snapshot_add_tab(out, &ts);
        for (int k = 0; k < ts.output_count; ++k) free(ts.output[k]);
        free(ts.output);
        if (!added) {
            tf_session_snapshot_free(out);
            return false;
        }
    }
    return tf_session_snapshot_validate(out, NULL, 0);
}

void tf_workspace_flush_session(tf_workspace *ws) {
    if (!ws || !ws->session_store || !ws->chrome || ws->chrome->persistence_disabled ||
        ws->chrome->cli.preview_mode) {
        return;
    }
    tf_session_snapshot snap;
    if (!capture_snapshot(ws, &snap)) return;
    uint64_t h = hash_snapshot(&snap);
    if (h != ws->last_saved_hash) {
        uint64_t rev = tf_session_store_next_revision(ws->session_store);
        if (tf_session_store_save(ws->session_store, rev, &snap)) {
            ws->last_saved_hash = h;
        }
    }
    tf_session_snapshot_free(&snap);
}

bool tf_workspace_init(tf_workspace *ws, app_chrome *chrome) {
    if (!ws || !chrome) return false;
    memset(ws, 0, sizeof *ws);
    ws->chrome = chrome;
    ws->active_tab = -1;

    app_url_install_handler();

    char dir[4096];
    if (app_settings_dir(dir, sizeof dir, chrome->cli.settings_path, true)) {
        size_t dlen = strlen(dir);
#ifdef _WIN32
        const char *sep = (dlen > 0 && (dir[dlen - 1] == '/' || dir[dlen - 1] == '\\')) ? "" : "\\";
#else
        const char *sep = (dlen > 0 && dir[dlen - 1] == '/') ? "" : "/";
#endif
        snprintf(ws->session_path, sizeof ws->session_path, "%s%sterminal-session.json", dir, sep);
        ws->session_store = tf_session_store_create(ws->session_path);
    }

    /* Restore previous session when enabled and not in --preview or degraded mode. */
    if (!chrome->cli.preview_mode && !chrome->persistence_disabled &&
        chrome->settings.restore_session && ws->session_path[0]) {
        tf_session_snapshot snap;
        bool had_err = false;
        char err[256] = {0};
        if (tf_session_snapshot_load(ws->session_path, &snap, &had_err, err, sizeof err)) {
            int restored_active = 0;
            for (int i = 0; i < snap.tab_count; ++i) {
                const tf_tab_snapshot *ts = &snap.tabs[i];
                if (ts->kind == TF_TAB_LOCAL) {
                    tf_pane *p = tf_pane_create_local(ts->directory, ts->font_scale, NULL);
                    if (p) {
                        tf_pane_restore_output(p, ts->output, ts->output_count, ts->scroll_offset);
                        if (append_tab(ws, p, ts->id, ts->browser_width)) {
                            if (strcmp(ts->id, snap.active_tab) == 0) restored_active = ws->tab_count - 1;
                        } else {
                            tf_pane_destroy(p);
                        }
                    }
                } else if (ts->kind == TF_TAB_SSH) {
                    int pidx = app_settings_find_ssh(&chrome->settings, ts->profile_id);
                    if (pidx >= 0) {
                        tf_pane *p = tf_pane_create_ssh(&chrome->settings.ssh_servers[pidx],
                                                        ts->directory, ts->font_scale);
                        if (p) {
                            if (append_tab(ws, p, ts->id, ts->browser_width)) {
                                if (strcmp(ts->id, snap.active_tab) == 0) restored_active = ws->tab_count - 1;
                            } else {
                                tf_pane_destroy(p);
                            }
                        }
                    }
                }
            }
            if (ws->tab_count > 0) ws->active_tab = restored_active;
            tf_session_snapshot_free(&snap);
        } else if (had_err) {
            chrome->persistence_disabled = true;
            snprintf(chrome->persistence_error, sizeof chrome->persistence_error,
                     "Couldn’t load session data: %s. Existing files have been preserved; saving is disabled.",
                     err[0] ? err : "invalid terminal-session.json");
        }
    }

    if (ws->tab_count == 0) {
        tf_workspace_new_local_tab(ws, NULL, NULL, NULL);
    }
    ws->initialized = true;
    ws->focus_active_pane = true;
    return ws->tab_count > 0;
}

void tf_workspace_shutdown(tf_workspace *ws) {
    if (!ws) return;
    tf_workspace_flush_session(ws);
    for (int i = 0; i < ws->tab_count; ++i) {
        for (int p = 0; p < ws->tabs[i].pane_count; ++p) {
            tf_pane_destroy(ws->tabs[i].panes[p]);
        }
    }
    free(ws->tabs);
    ws->tabs = NULL;
    ws->tab_count = 0;
    ws->tab_cap = 0;
    tf_session_store_destroy(ws->session_store);
    ws->session_store = NULL;
}

static void handle_workspace_shortcuts(tf_workspace *ws, cui_ctx *ui) {
    if (ws->modal_open || (ws->chrome && (ws->chrome->settings_open || ws->chrome->palette_open))) return;

    /* Cmd/Ctrl + 1..9 switches to visible tab 1..9 (always consumes key so digits don't leak to shell). */
    int mods = cui_key_mods(ui);
    if (mods == CUI_MOD_PRIMARY) {
        for (int i = 0; i < 9; ++i) {
            cui_key k = (cui_key)(CUI_KEY_1 + i);
            if (cui_key_pressed(ui, k)) {
                cui_key_consume(ui, k);
                cui_input_text_consume(ui);
                if (i < ws->tab_count) tf_workspace_select_tab(ws, i);
                return;
            }
        }
    }

    /* Safety guard at 4-pane limit: swallow split shortcuts so Ctrl+D never leaks EOF to shell. */
    if (!tf_workspace_can_split(ws)) {
        bool split_combo =
            cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_D) ||
            cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_D) ||
            cui_shortcut(ui, CUI_MOD_CTRL | CUI_MOD_SHIFT, CUI_KEY_D) ||
            cui_shortcut(ui, CUI_MOD_CTRL | CUI_MOD_ALT, CUI_KEY_D);
        if (split_combo) {
            cui_key_consume(ui, CUI_KEY_D);
            cui_input_text_consume(ui);
        }
    }

    /* Direct terminal shortcuts that must work even while terminal holds keyboard focus. */
    tf_pane *ap = tf_workspace_active_pane(ws);
    if (!ap) return;

    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_F)) {
        cui_key_consume(ui, CUI_KEY_F);
        cui_input_text_consume(ui);
        tf_pane_open_find(ap);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_G)) {
        cui_key_consume(ui, CUI_KEY_G);
        cui_input_text_consume(ui);
        tf_pane_find_next(ap);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_G)) {
        cui_key_consume(ui, CUI_KEY_G);
        cui_input_text_consume(ui);
        tf_pane_find_prev(ap);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_T)) {
        cui_key_consume(ui, CUI_KEY_T);
        cui_input_text_consume(ui);
        tf_workspace_new_local_tab(ws, NULL, NULL, NULL);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_W)) {
        cui_key_consume(ui, CUI_KEY_W);
        cui_input_text_consume(ui);
        tf_workspace_close_tab(ws, ws->active_tab);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_W)) {
        cui_key_consume(ui, CUI_KEY_W);
        cui_input_text_consume(ui);
        tf_tab *tab = tf_workspace_active_tab(ws);
        if (tab) tf_workspace_close_pane(ws, ws->active_tab, tab->active_pane);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_D)) {
        cui_key_consume(ui, CUI_KEY_D);
        cui_input_text_consume(ui);
        tf_workspace_split_pane(ws, false);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_D)) {
        cui_key_consume(ui, CUI_KEY_D);
        cui_input_text_consume(ui);
        tf_workspace_split_pane(ws, true);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_ALT, CUI_KEY_RIGHT)) {
        cui_key_consume(ui, CUI_KEY_RIGHT);
        tf_workspace_next_pane(ws);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_ALT, CUI_KEY_LEFT)) {
        cui_key_consume(ui, CUI_KEY_LEFT);
        tf_workspace_prev_pane(ws);
    } else if (cui_shortcut(ui, CUI_MOD_CTRL, CUI_KEY_TAB) ||
               cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_RIGHT_BRACKET)) {
        cui_key_consume(ui, CUI_KEY_TAB);
        cui_key_consume(ui, CUI_KEY_RIGHT_BRACKET);
        cui_input_text_consume(ui);
        tf_workspace_next_tab(ws);
    } else if (cui_shortcut(ui, CUI_MOD_CTRL | CUI_MOD_SHIFT, CUI_KEY_TAB) ||
               cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_LEFT_BRACKET)) {
        cui_key_consume(ui, CUI_KEY_TAB);
        cui_key_consume(ui, CUI_KEY_LEFT_BRACKET);
        cui_input_text_consume(ui);
        tf_workspace_prev_tab(ws);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_EQUAL)) {
        cui_key_consume(ui, CUI_KEY_EQUAL);
        cui_input_text_consume(ui);
        tf_pane_zoom(ap, 0.1f);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_MINUS)) {
        cui_key_consume(ui, CUI_KEY_MINUS);
        cui_input_text_consume(ui);
        tf_pane_zoom(ap, -0.1f);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_0)) {
        cui_key_consume(ui, CUI_KEY_0);
        cui_input_text_consume(ui);
        tf_pane_reset_zoom(ap);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_K)) {
        cui_key_consume(ui, CUI_KEY_K);
        cui_input_text_consume(ui);
        tf_pane_clear(ap);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_R)) {
        cui_key_consume(ui, CUI_KEY_R);
        cui_input_text_consume(ui);
        tf_pane_restart(ap);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_ALT, CUI_KEY_C)) {
        cui_key_consume(ui, CUI_KEY_C);
        cui_input_text_consume(ui);
        tf_pane_copy_screen(ap, ui);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_B)) {
        cui_key_consume(ui, CUI_KEY_B);
        cui_input_text_consume(ui);
        tf_pane_show_status_bar(ap, 4.0);
    } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_ENTER)) {
        cui_key_consume(ui, CUI_KEY_ENTER);
        tf_pane_open_selection(ap, &ws->pane_hooks, ws->pane_hook_user);
    } else {
        cui_key_combo pal = { CUI_MOD_PRIMARY, CUI_KEY_P };
        if (ws->chrome && ws->chrome->command_palette_kb >= 0 &&
            ws->chrome->command_palette_kb < ws->chrome->settings.keybinding_count) {
            pal = ws->chrome->settings.keybindings[ws->chrome->command_palette_kb].combo;
        }
        if (pal.key != CUI_KEY_NONE && cui_shortcut(ui, pal.mods, pal.key)) {
            cui_key_consume(ui, pal.key);
            cui_input_text_consume(ui);
            if (ws->chrome) ws->chrome->palette_open = true;
        } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_O)) {
            cui_key_consume(ui, CUI_KEY_O);
            cui_input_text_consume(ui);
            if (ws->ws_hooks.on_open_file_picker) ws->ws_hooks.on_open_file_picker(ws->ws_hook_user);
        } else if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_S)) {
            cui_key_consume(ui, CUI_KEY_S);
            cui_input_text_consume(ui);
            if (ws->ws_hooks.on_manage_ssh_servers) ws->ws_hooks.on_manage_ssh_servers(ws->ws_hook_user);
        }
    }
}

static void poll_incoming_urls(tf_workspace *ws, cui_ctx *ui) {
    char url[2048];
    while (app_url_pop(url, sizeof url)) {
        app_activate_window(cui_app_native_window(NULL), cui_app_backend(NULL));
        tf_auto_request req;
        char err[256] = {0};
        if (!tf_automation_parse(url, &req, err, sizeof err)) {
            app_chrome_notify(ws->chrome, ui, err[0] ? err : "Invalid terminalflow:// URL", CUI_TONE_DANGER);
            continue;
        }
        if (req.kind == TF_AUTO_NEW_TERMINAL) {
            tf_workspace_new_local_tab(ws, req.cwd[0] ? req.cwd : NULL,
                                       req.title[0] ? req.title : NULL,
                                       req.command[0] ? req.command : NULL);
        }
    }
}

static void default_on_ssh_drop(void *user, tf_pane *pane, const char *const *paths, int count) {
    (void)user;
    tf_pane_start_ssh_upload(pane, paths, count);
}

static void default_on_download_file(void *user, tf_pane *pane, const char *path) {
    (void)user;
    tf_pane_start_ssh_download(pane, path);
}

static void default_on_cancel_transfer(void *user, tf_pane *pane) {
    (void)user;
    tf_pane_cancel_transfer(pane);
}

static void default_sftp_closed(void *user) {
    tf_workspace *ws = (tf_workspace *)user;
    if (ws) ws->focus_active_pane = true;
}

static void render_active_panes(tf_workspace *ws, cui_ctx *ui, tf_tab *tab) {
    bool want_focus = ws->focus_active_pane && !ws->modal_open && !ws->chrome->settings_open && !ws->chrome->palette_open;
    if (want_focus) ws->focus_active_pane = false;

    int close_pane_idx = -1;
    int focus_pane_idx = -1;
    bool has_splits = tab->pane_count > 1;

    tf_pane_hooks effective_hooks = ws->pane_hooks;
    if (!effective_hooks.on_ssh_drop) effective_hooks.on_ssh_drop = default_on_ssh_drop;
    if (!effective_hooks.on_download_file) effective_hooks.on_download_file = default_on_download_file;
    if (!effective_hooks.on_cancel_transfer) effective_hooks.on_cancel_transfer = default_on_cancel_transfer;

    cui_box_begin(ui, &(cui_box){
        .dir = tab->split_vertical ? CUI_COLUMN : CUI_ROW,
        .width = CUI_FILL,
        .height = CUI_FILL,
        .gap = has_splits ? 1.0f : 0.0f,
        .bg = CUI_COLOR_BORDER,
    });

    int target_active = tab->active_pane;
    for (int i = 0; i < tab->pane_count; ++i) {
        tf_pane *pane = tab->panes[i];
        bool is_active = (i == target_active);

        cui_push_id_int(ui, (int)(pane->uid & 0x7fffffffu));
        if (want_focus && is_active) tf_pane_focus(pane, ui);
        cui_box_begin(ui, &(cui_box){
            .dir = CUI_COLUMN,
            .width = tab->split_vertical ? CUI_FILL : CUI_GROW(1),
            .height = tab->split_vertical ? CUI_GROW(1) : CUI_FILL,
            .gap = 0,
            .border_color = (has_splits && is_active)
                                ? cui_alpha(cui_color_of(ui, CUI_COLOR_ACCENT), 0.55f)
                                : (cui_color){0, 0, 0, 0},
            .border = (has_splits && is_active) ? 1.0f : 0.0f,
        });

        if (has_splits) {
            char ptitle[128];
            tf_workspace_pane_title(ws, pane, ptitle, sizeof ptitle);
            cui_box_begin(ui, &(cui_box){
                .dir = CUI_ROW,
                .width = CUI_FILL,
                .height = CUI_PX(28),
                .pad_x = 8,
                .gap = 6,
                .align = CUI_ALIGN_CENTER,
                .bg = is_active ? CUI_COLOR_SURFACE_RAISED : CUI_COLOR_SURFACE,
                .border_color = CUI_COLOR_BORDER,
                .border = 1.0f,
            });
            if (cui_button(ui, ptitle, .variant = CUI_BUTTON_GHOST,
                           .size = CUI_SIZE_SM, .width = CUI_GROW(1))) {
                focus_pane_idx = i;
            }
            if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM, .tooltip = "Close pane")) {
                close_pane_idx = i;
            }
            cui_box_end(ui);
        }

        tf_pane_draw(pane, ui, &ws->chrome->settings, &ws->fonts, is_active,
                     &effective_hooks, ws->pane_hook_user);
        if (pane->clicked_this_frame || (!want_focus && pane->focused_this_frame)) {
            if (target_active != i) focus_pane_idx = i;
        }

        cui_box_end(ui);
        cui_pop_id(ui);
    }

    cui_box_end(ui);

    if (focus_pane_idx >= 0) tf_workspace_select_pane(ws, ws->active_tab, focus_pane_idx);
    if (close_pane_idx >= 0) tf_workspace_close_pane(ws, ws->active_tab, close_pane_idx);
}

void tf_workspace_frame(tf_workspace *ws, cui_ctx *ui) {
    if (!ws || !ui || !ws->chrome) return;
    if (!ws->initialized) tf_workspace_init(ws, ws->chrome);

    poll_incoming_urls(ws, ui);
    handle_workspace_shortcuts(ws, ui);

    double now = cui_time(ui);

    /* 250ms SSH auto-reconnect ticker while active tab & window are focused */
    tf_pane *ap = tf_workspace_active_pane(ws);
    if (ap && ap->kind == TF_TAB_SSH && ap->reconnect_at > 0.0 && cui_window_focused(ui)) {
        if (now >= ap->reconnect_at) {
            tf_pane_reconnect_ssh(ap);
        } else if (now - ws->last_reconnect_check >= 0.25) {
            ws->last_reconnect_check = now;
            cui_request_wakeup(ui, 0.25f);
        }
    }

    /* Periodic 1s dirty session save */
    if (now - ws->last_save_check >= 1.0) {
        ws->last_save_check = now;
        tf_workspace_flush_session(ws);
    }

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 0) {
        /* Top bar with tabs & toolbar */
        tf_tab_strip_draw(ws, ui);

        /* Degraded persistence warning banner */
        if (ws->chrome->persistence_disabled && ws->chrome->persistence_error[0]) {
            cui_banner(ui, ws->chrome->persistence_error, NULL, .tone = CUI_TONE_DANGER);
        }

        /* Active tab's 1..4 panes + optional SFTP browser right panel */
        tf_tab *tab = tf_workspace_active_tab(ws);
        if (tab && tab->pane_count > 0) {
            tf_pane *active_p = tab->panes[tab->active_pane];
            bool sftp_open = active_p && active_p->kind == TF_TAB_SSH &&
                             active_p->browser && tf_sftp_browser_is_open(active_p->browser);
            tf_sftp_browser_hooks shooks = ws->sftp_hooks;
            void *shook_user = ws->sftp_hook_user;
            if (!shooks.on_closed && !shooks.on_edit_remote) {
                shooks.on_closed = default_sftp_closed;
                shook_user = ws;
            }

            cui_box_begin(ui, &(cui_box){
                .dir = CUI_STACK,
                .width = CUI_FILL,
                .height = CUI_GROW(1),
            });

            if (!sftp_open) {
                render_active_panes(ws, ui, tab);
            } else {
                cui_vec2 win_sz = cui_app_size(NULL);
                float win_w = win_sz.x > 0.0f ? win_sz.x : 1000.0f;
                float br_px = tab->browser_width * 16.0f;
                if (br_px < 240.0f) br_px = 240.0f;
                if (br_px > 640.0f) br_px = 640.0f;

                if (win_w >= 900.0f) {
                    /* Wide window: resizable side-by-side split */
                    float ratio = 1.0f - (br_px / win_w);
                    if (ratio < 0.35f) ratio = 0.35f;
                    if (ratio > 0.85f) ratio = 0.85f;
                    cui_split_begin(ui, "tf-sftp-split", &ratio, &(cui_split_opts){
                        .width = CUI_FILL,
                        .height = CUI_FILL,
                        .min_first = 320.0f,
                        .min_second = 240.0f,
                    });
                    render_active_panes(ws, ui, tab);
                    cui_split_next(ui);
                    tf_sftp_browser_draw(active_p->browser, ui, &ws->ssh_icons, &shooks, shook_user);
                    cui_split_end(ui);
                    float new_rem = ((1.0f - ratio) * win_w) / 16.0f;
                    if (new_rem < TF_BROWSER_WIDTH_MIN) new_rem = TF_BROWSER_WIDTH_MIN;
                    if (new_rem > TF_BROWSER_WIDTH_MAX) new_rem = TF_BROWSER_WIDTH_MAX;
                    tab->browser_width = new_rem;
                } else {
                    /* Narrow window: right-docked overlay capped at 75% width */
                    render_active_panes(ws, ui, tab);
                    float ov_w = br_px;
                    if (ov_w > win_w * 0.75f) ov_w = win_w * 0.75f;
                    cui_box_begin(ui, &(cui_box){
                        .dir = CUI_ROW,
                        .width = CUI_FILL,
                        .height = CUI_FILL,
                        .justify = CUI_JUSTIFY_END,
                    });
                    cui_box_begin(ui, &(cui_box){
                        .dir = CUI_COLUMN,
                        .width = CUI_PX(ov_w),
                        .height = CUI_FILL,
                    });
                    tf_sftp_browser_draw(active_p->browser, ui, &ws->ssh_icons, &shooks, shook_user);
                    cui_box_end(ui);
                    cui_box_end(ui);
                }
            }

            cui_box_end(ui);
        }
    }
}
