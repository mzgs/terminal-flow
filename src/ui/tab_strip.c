#include "tab_strip.h"
#include "platform.h"
#include <cui/cui_app.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static bool is_dark_theme(cui_ctx *ui) {
    cui_color bg = cui_color_of(ui, CUI_COLOR_BACKGROUND);
    return ((int)bg.r + (int)bg.g + (int)bg.b) < 384;
}

static bool pt_in_rect(cui_vec2 p, cui_rect r) {
    return r.w > 0.0f && r.h > 0.0f &&
           p.x >= r.x && p.x <= r.x + r.w &&
           p.y >= r.y && p.y <= r.y + r.h;
}

static cui_color status_dot_color(tf_pane_status st, bool dark) {
    if (!dark) {
        switch (st) {
        case TF_PANE_READY:        return CUI_COLOR_SUCCESS;
        case TF_PANE_CONNECTING:
        case TF_PANE_RECONNECTING: return CUI_COLOR_WARNING;
        case TF_PANE_CLOSED:
        default:                   return CUI_COLOR_DANGER;
        }
    }
    switch (st) {
    case TF_PANE_READY:        return (cui_color){ 0x7b, 0xf2, 0xb0, 255 };
    case TF_PANE_CONNECTING:
    case TF_PANE_RECONNECTING: return (cui_color){ 0xff, 0xd4, 0x79, 255 };
    case TF_PANE_CLOSED:
    default:                   return (cui_color){ 0xff, 0x8d, 0x89, 255 };
    }
}

static bool toolbar_icon_btn(cui_ctx *ui, const char *id, const char *icon, const char *tooltip,
                             bool dark, cui_color bg, cui_color border, cui_color fg) {
    cui_push_id(ui, id);
    cui_box_begin(ui, &(cui_box){
        .dir = CUI_ROW,
        .width = CUI_PX(32),
        .height = CUI_PX(32),
        .align = CUI_ALIGN_CENTER,
        .justify = CUI_JUSTIFY_CENTER,
        .bg = bg,
        .border_color = border,
        .border = 1.0f,
        .radius = 8.0f,
    });
    bool clicked = cui_icon_button(ui, icon,
                                   .variant = CUI_BUTTON_GHOST,
                                   .size = CUI_SIZE_SM,
                                   .color = dark ? fg : (cui_color){0},
                                   .tooltip = tooltip);
    cui_box_end(ui);
    cui_pop_id(ui);
    return clicked;
}

static bool menu_action_row(cui_ctx *ui, const char *id, const char *icon, const char *label,
                            cui_vec2 mp, bool click_allowed, cui_color hover_bg, cui_color fg) {
    cui_id rid = cui_make_id(ui, id);
    cui_rect r = cui_get_rect(ui, rid);
    bool hovered = !cui_is_disabled(ui) && pt_in_rect(mp, r);
    if (hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);

    cui_box_begin(ui, &(cui_box){
        .id = id,
        .dir = CUI_ROW,
        .width = CUI_FILL,
        .pad_x = 10.0f,
        .pad_y = 7.0f,
        .gap = 10.0f,
        .align = CUI_ALIGN_CENTER,
        .bg = hovered ? hover_bg : (cui_color){0},
        .radius = 6.0f,
    });
    cui_icon(ui, icon, 16.0f, fg);
    cui_text(ui, label, .font = CUI_FONT_BODY, .size = 13.5f, .color = fg,
             .nowrap = true, .line_height = 1.25f);
    cui_box_end(ui);
    return hovered && click_allowed;
}

void tf_tab_strip_draw(tf_workspace *ws, cui_ctx *ui) {
    if (!ws || !ui) return;

    bool dark = is_dark_theme(ui);
    cui_color bar_bg        = dark ? (cui_color){ 0x08, 0x0c, 0x12, 255 } : CUI_COLOR_SURFACE;
    cui_color border_col    = dark ? (cui_color){ 0x70, 0x96, 0xbd, 0x38 } : CUI_COLOR_BORDER;
    cui_color tab_bg_idle   = dark ? (cui_color){ 0xff, 0xff, 0xff, 0x0a } : cui_alpha(cui_color_of(ui, CUI_COLOR_FOREGROUND), 0.04f);
    cui_color tab_bg_hover  = dark ? (cui_color){ 0xff, 0xff, 0xff, 0x14 } : cui_alpha(cui_color_of(ui, CUI_COLOR_FOREGROUND), 0.08f);
    cui_color tab_bg_active = dark ? (cui_color){ 0xff, 0xff, 0xff, 0x1a } : CUI_COLOR_SURFACE_RAISED;
    cui_color tab_bdr_act   = dark ? (cui_color){ 0xff, 0xff, 0xff, 0x38 } : CUI_COLOR_BORDER_STRONG;
    cui_color fg_active     = dark ? (cui_color){ 0xee, 0xf4, 0xff, 255 } : CUI_COLOR_FOREGROUND;
    cui_color fg_idle       = dark ? (cui_color){ 0xcf, 0xd9, 0xea, 255 } : CUI_COLOR_TEXT_SECONDARY;
    cui_color fg_muted      = dark ? (cui_color){ 0x94, 0xa3, 0xb8, 255 } : CUI_COLOR_TEXT_MUTED;

    bool mac_traffic_lights = false;
#ifdef __APPLE__
    const char *backend = cui_app_backend(NULL);
    if (backend && strcmp(backend, "cocoa") == 0 && !cui_app_is_fullscreen(NULL)) {
        mac_traffic_lights = true;
    }
#endif

    bool ui_blocked = ws->modal_open ||
                      (ws->chrome && (ws->chrome->settings_open || ws->chrome->palette_open));
    cui_vec2 mp = cui_mouse_pos(ui);
    bool left_down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
    bool left_clicked = !ui_blocked && cui_mouse_clicked(ui, CUI_MOUSE_LEFT);
    bool mid_clicked  = !ui_blocked && cui_mouse_clicked(ui, CUI_MOUSE_MIDDLE);
    bool right_clicked = !ui_blocked && cui_mouse_clicked(ui, CUI_MOUSE_RIGHT);

    int close_idx = -1;
    int split_tab_idx = -1;
    bool split_tab_vertical = false;
    int select_idx = -1;
    int move_to_idx = -1;
    bool any_tab_hit = false;

    if (ws->dragging_tab) {
        if (ui_blocked) {
            ws->dragging_tab = false;
            ws->drag_moved = false;
        } else if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
            cui_key_consume(ui, CUI_KEY_ESCAPE);
            tf_workspace_move_tab(ws, ws->drag_tab_idx, ws->drag_orig_idx);
            ws->dragging_tab = false;
            ws->drag_moved = false;
        } else if (!left_down) {
            ws->dragging_tab = false;
            ws->drag_moved = false;
            ws->focus_active_pane = true;
        } else if (!ws->drag_moved && fabsf(mp.x - ws->drag_start_x) >= 4.0f) {
            ws->drag_moved = true;
        }
    }
    bool live_dragging = ws->dragging_tab && ws->drag_moved &&
                         ws->drag_tab_idx >= 0 && ws->drag_tab_idx < ws->tab_count;
    if (live_dragging) cui_set_cursor(ui, CUI_CURSOR_MOVE);

    cui_column(ui, .width = CUI_FILL, .gap = 0) {
        cui_box_begin(ui, &(cui_box){
            .dir = CUI_STACK,
            .width = CUI_FILL,
            .height = CUI_PX(48),
        });
        cui_id bar_id = cui_box_begin(ui, &(cui_box){
            .id = "tf-header-bar",
            .dir = CUI_ROW,
            .width = CUI_FILL,
            .height = CUI_FILL,
            .pad_x = 12.0f,
            .gap = 8,
            .align = CUI_ALIGN_CENTER,
            .bg = bar_bg,
        });
        cui_rect bar_rect = cui_get_rect(ui, bar_id);

        /* Reserve space for native macOS traffic lights when integrated in header */
        if (mac_traffic_lights) {
            cui_box_begin(ui, &(cui_box){ .width = CUI_PX(64), .height = CUI_PX(1) });
            cui_box_end(ui);
        }

        /* Left: App title + plain muted tab count */
        cui_id title_id = cui_row_begin(ui, &(cui_box){
            .id = "tf-title",
            .gap = 8,
            .align = CUI_ALIGN_CENTER,
        });
        cui_text(ui, APP_NAME, .font = CUI_FONT_MEDIUM, .size = 14.0f, .color = fg_active, .nowrap = true);
        char count_buf[32];
        snprintf(count_buf, sizeof count_buf, "%d %s", ws->tab_count, ws->tab_count == 1 ? "tab" : "tabs");
        cui_text(ui, count_buf, .size = 12.0f, .color = fg_muted, .nowrap = true);
        cui_box_begin(ui, &(cui_box){ .width = CUI_PX(4), .height = CUI_PX(1) });
        cui_box_end(ui);
        cui_box_end(ui);
        cui_rect title_rect = cui_get_rect(ui, title_id);

        /* Center: Native smooth horizontal scroll with the scrollbar clipped out below the 36px viewport. */
        float vp_w = cui_viewport_size(ui).x;
        float left_used = 12.0f + (mac_traffic_lights ? (64.0f + 8.0f) : 0.0f) +
                          (title_rect.w > 0.0f ? title_rect.w : 145.0f) + 8.0f;
        float right_used = 8.0f + 112.0f + 12.0f; /* 3x32px buttons + 2x8px gaps + right pad */
        float strip_w = vp_w - left_used - right_used;
        if (strip_w < 80.0f) strip_w = 80.0f;

        cui_id strip_id = cui_box_begin(ui, &(cui_box){
            .id = "tf-tab-strip",
            .dir = CUI_COLUMN,
            .width = CUI_PX(strip_w),
            .height = CUI_PX(36),
            .clip = true,
        });
        cui_rect strip_rect = cui_get_rect(ui, strip_id);
        bool in_strip_view = (strip_rect.w <= 0.0f) || pt_in_rect(mp, strip_rect);

        float raw_drag_x = mp.x - ws->drag_grab_offset;
        float raw_drag_cx = raw_drag_x + 96.0f;
        float drag_x = raw_drag_x;
        if (strip_rect.w > 192.0f) {
            float min_x = strip_rect.x;
            float max_x = strip_rect.x + strip_rect.w - 192.0f;
            if (drag_x < min_x) drag_x = min_x;
            if (drag_x > max_x) drag_x = max_x;
        }

        /* Map vertical mouse wheel over the tab strip to horizontal scroll (CUI only maps Shift+wheel). */
        cui_vec2 wheel = cui_scroll_delta(ui);
        bool mapped_wheel = !ui_blocked && strip_rect.w > 0.0f && pt_in_rect(mp, strip_rect) &&
                            wheel.y != 0.0f && fabsf(wheel.y) > fabsf(wheel.x);
        if (mapped_wheel) {
            cui_scroll_consume(ui);
            cui_input_scroll(ui, wheel.y, 0.0f);
        }

        /* shortcut: CUI_SCROLL has no no_scrollbar option; 54px height pushes the 6px bar + 14px hit zone past the 36px clip. */
        cui_scroll_begin(ui, &(cui_scroll_opts){
            .id = "tf-tab-scroll",
            .width = CUI_FILL,
            .height = CUI_PX(54),
            .horizontal = true,
            .fade_edges = true,
            .fade_color = bar_bg,
        });
        if (mapped_wheel) {
            cui_vec2 rem = cui_scroll_delta(ui);
            if (rem.x != 0.0f || rem.y != 0.0f) {
                /* Higher layer (e.g. overlapping popover) owns scroll_target; restore original delta. */
                cui_scroll_consume(ui);
                cui_input_scroll(ui, wheel.x, wheel.y);
            }
        }
        cui_row(ui, .height = CUI_PX(36), .gap = 0, .align = CUI_ALIGN_CENTER) {
            for (int i = 0; i < ws->tab_count; ++i) {
                tf_tab *tab = &ws->tabs[i];
                const tf_pane *active_p = (tab->active_pane >= 0 && tab->active_pane < tab->pane_count)
                                              ? tab->panes[tab->active_pane] : NULL;
                bool is_active = (i == ws->active_tab);
                bool is_dragged = (live_dragging && i == ws->drag_tab_idx);
                char title[128];
                tf_workspace_tab_title(ws, tab, title, sizeof title);
                cui_color dot = status_dot_color(tf_pane_get_status(active_p), dark);

                /* Smoothly collapse the space left behind when a tab to the left closes. */
                cui_push_id_int(ui, (int)(tab->uid & 0x7fffffffu));
                cui_id shift_id = cui_make_id(ui, "tab-close-shift");
                cui_pop_id(ui);
                float shift_anim = cui_animate_spring(ui, shift_id, tab->close_shift_target, 0.24f, 0.0f);
                float shift_rem = tab->close_shift_target - shift_anim;
                if (shift_rem < 0.0f) shift_rem = 0.0f;
                tab->close_shift_cur = shift_rem;
                float lead = (i > 0 ? (float)TF_TAB_SLOT_GAP : 0.0f) + shift_rem;
                if (lead > 0.0f) cui_gap(ui, lead);

                /* Slot-keyed wrapper keeps slot geometry stable across swaps so drag-reorder never ping-pongs. */
                char slot_name[32];
                snprintf(slot_name, sizeof slot_name, "tab-slot-%d", i);
                cui_id slot_id = cui_box_begin(ui, &(cui_box){
                    .id = slot_name,
                    .dir = CUI_ROW,
                    .width = CUI_PX(TF_TAB_SLOT_W),
                    .height = CUI_PX(32),
                });
                cui_rect slot_rect = cui_get_rect(ui, slot_id);
                bool over_slot = !ui_blocked && in_strip_view && pt_in_rect(mp, slot_rect);

                cui_push_id_int(ui, (int)(tab->uid & 0x7fffffffu));

                cui_color bg = is_active ? tab_bg_active : (over_slot ? tab_bg_hover : tab_bg_idle);

                cui_box_begin(ui, &(cui_box){
                    .dir = CUI_ROW,
                    .width = CUI_FILL,
                    .height = CUI_FILL,
                    .pad_x = 10,
                    .gap = 8,
                    .align = CUI_ALIGN_CENTER,
                    .bg = bg,
                    .border_color = is_active ? tab_bdr_act : border_col,
                    .border = 1.0f,
                    .radius = 8.0f,
                    .opacity = is_dragged ? 0.25f : 1.0f,
                });

                /* Status dot (6x6 circle) */
                cui_box_begin(ui, &(cui_box){
                    .width = CUI_PX(6),
                    .height = CUI_PX(6),
                    .radius = 3.0f,
                    .bg = dot,
                });
                cui_box_end(ui);

                /* Optional SSH server PNG icon */
                if (active_p && active_p->kind == TF_TAB_SSH && active_p->has_ssh_profile) {
                    cui_texture itex = tf_ssh_icon_texture(&ws->ssh_icons, ui, active_p->ssh_profile.icon);
                    if (itex) cui_image(ui, itex, .width = CUI_PX(14), .height = CUI_PX(14));
                }

                /* Tab label (truncated) */
                cui_text(ui, title,
                         .font = CUI_FONT_BODY,
                         .size = 13.5f,
                         .color = (is_active || over_slot) ? fg_active : fg_idle,
                         .width = CUI_GROW(1),
                         .nowrap = true);

                /* Close button */
                if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM,
                                    .color = is_active ? fg_active : fg_muted,
                                    .tooltip = "Close tab")) {
                    close_idx = i;
                }
                cui_rect close_rect = cui_last_rect(ui);

                cui_box_end(ui); /* visual tab box */

                bool over_close = pt_in_rect(mp, close_rect);
                if (over_slot) {
                    any_tab_hit = true;
                    if (!over_close) cui_set_cursor(ui, CUI_CURSOR_HAND);
                }

                /* Middle-click closes tab immediately */
                if (over_slot && mid_clicked) {
                    close_idx = i;
                    ws->dragging_tab = false;
                    ws->drag_moved = false;
                } else if (over_slot && !over_close && left_clicked) {
                    select_idx = i;
                    ws->dragging_tab = true;
                    ws->drag_moved = false;
                    ws->drag_tab_idx = i;
                    ws->drag_orig_idx = i;
                    ws->drag_start_x = mp.x;
                    ws->drag_grab_offset = mp.x - slot_rect.x;
                } else if (over_slot && right_clicked) {
                    select_idx = i;
                    cui_popover_open(ui, "tab-ctx");
                }

                /* Deferred live drag-to-reorder when dragged tab center enters another slot */
                if (live_dragging && slot_rect.w > 0.0f && i != ws->drag_tab_idx) {
                    bool in_slot = (raw_drag_cx >= slot_rect.x && raw_drag_cx <= slot_rect.x + slot_rect.w);
                    bool before_first = (i == 0 && raw_drag_cx < slot_rect.x);
                    bool after_last = (i == ws->tab_count - 1 && raw_drag_cx > slot_rect.x + slot_rect.w);
                    if (in_slot || before_first || after_last) {
                        move_to_idx = i;
                    }
                }

                /* Right-click tab context menu (popover anchored to tab) */
                bool close_tab_ctx = false;
                if (cui_popover_begin(ui, "tab-ctx", &(cui_popover_opts){
                        .placement = CUI_PLACE_BOTTOM_START,
                        .width = 160.0f,
                        .pad = 6.0f,
                        .gap = 2.0f,
                    })) {
                    bool can_split = tab->pane_count < TF_MAX_PANES_PER_TAB;
                    if (cui_button(ui, "Split right", .variant = CUI_BUTTON_GHOST,
                                   .size = CUI_SIZE_SM, .width = CUI_FILL, .disabled = !can_split)) {
                        split_tab_idx = i;
                        split_tab_vertical = false;
                        close_tab_ctx = true;
                    }
                    if (cui_button(ui, "Split down", .variant = CUI_BUTTON_GHOST,
                                   .size = CUI_SIZE_SM, .width = CUI_FILL, .disabled = !can_split)) {
                        split_tab_idx = i;
                        split_tab_vertical = true;
                        close_tab_ctx = true;
                    }
                    cui_separator(ui);
                    if (cui_button(ui, "Close tab", .variant = CUI_BUTTON_GHOST,
                                   .size = CUI_SIZE_SM, .width = CUI_FILL)) {
                        close_idx = i;
                        close_tab_ctx = true;
                    }
                    cui_popover_end(ui);
                }
                if (close_tab_ctx) cui_popover_close(ui, "tab-ctx");

                cui_pop_id(ui);
                cui_box_end(ui); /* slot box */
            }
        }
        cui_scroll_end(ui);
        cui_box_end(ui); /* tf-tab-strip clip */

        /* Right toolbar: 3 outlined 32x32 rounded square icon buttons (+, Folder/SFTP, Server) */
        cui_id tools_id = cui_row_begin(ui, &(cui_box){
            .id = "tf-header-tools",
            .gap = 8,
            .align = CUI_ALIGN_CENTER,
        });
        cui_rect tools_rect = cui_get_rect(ui, tools_id);

        /* Drag window only when clicking empty header space (never over tabs or toolbar buttons) */
        if (mac_traffic_lights && !ws->dragging_tab && !any_tab_hit && left_clicked) {
            bool in_bar = pt_in_rect(mp, bar_rect) || pt_in_rect(mp, title_rect) || pt_in_rect(mp, strip_rect);
            bool in_tools = pt_in_rect(mp, tools_rect);
            if (in_bar && !in_tools) {
                app_window_start_drag(cui_app_native_window(NULL), cui_app_backend(NULL));
            }
        }
            if (toolbar_icon_btn(ui, "tb-new-tab", CUI_ICON_PLUS, "New tab (Cmd/Ctrl+T)",
                                 dark, tab_bg_idle, border_col, fg_active)) {
                tf_workspace_new_local_tab(ws, NULL, NULL, NULL);
            }

            tf_pane *ap = tf_workspace_active_pane(ws);
            const char *folder_tip = (ap && ap->kind == TF_TAB_SSH) ? "SFTP browser" : "Reveal current directory";
            if (toolbar_icon_btn(ui, "tb-folder", CUI_ICON_FOLDER_OPEN, folder_tip,
                                 dark, tab_bg_idle, border_col, fg_active)) {
                if (ap) {
                    if (ap->kind == TF_TAB_SSH) {
                        if (ws->ws_hooks.on_toggle_sftp) ws->ws_hooks.on_toggle_sftp(ws->ws_hook_user, ap);
                        else tf_workspace_toggle_sftp(ws);
                    } else {
                        const char *dir = tf_pane_current_dir(ap);
                        if (dir && dir[0]) cui_app_open_url(dir);
                    }
                }
            }

            if (toolbar_icon_btn(ui, "tb-server", CUI_ICON_SERVER, NULL,
                                 dark, tab_bg_idle, border_col, fg_active)) {
                cui_popover_toggle(ui, "tf-server-menu");
            }
            bool close_server_menu = false;
            if (cui_popover_begin(ui, "tf-server-menu", &(cui_popover_opts){
                    .placement = CUI_PLACE_BOTTOM_END,
                    .width = 272.0f,
                    .pad = 0.001f,
                    .gap = 0.0f,
                })) {
                bool menu_click = !cui_is_disabled(ui) && cui_mouse_clicked(ui, CUI_MOUSE_LEFT);
                cui_color menu_bg   = dark ? (cui_color){ 0x0d, 0x10, 0x15, 255 } : CUI_COLOR_SURFACE_RAISED;
                cui_color row_hover = dark ? (cui_color){ 0xff, 0xff, 0xff, 0x12 }
                                           : cui_alpha(cui_color_of(ui, CUI_COLOR_FOREGROUND), 0.06f);
                cui_color badge_bg  = dark ? (cui_color){ 0x08, 0x0c, 0x12, 255 } : CUI_COLOR_SURFACE;
                cui_color badge_bdr = dark ? (cui_color){ 0x70, 0x96, 0xbd, 0x6b } : CUI_COLOR_BORDER;
                cui_color div_col   = dark ? (cui_color){ 0xff, 0xff, 0xff, 0x16 } : CUI_COLOR_BORDER;

                cui_box_begin(ui, &(cui_box){
                    .dir = CUI_COLUMN,
                    .width = CUI_FILL,
                    .pad = 6.0f,
                    .gap = 2.0f,
                    .bg = menu_bg,
                    .border = 1.0f,
                    .border_color = dark ? border_col : CUI_COLOR_BORDER,
                    .radius = 13.0f,
                });
                    if (menu_action_row(ui, "srv-act-add", CUI_ICON_PLUS_CIRCLE, "Add SSH Server",
                                        mp, menu_click, row_hover, fg_active)) {
                        close_server_menu = true;
                        if (ws->ws_hooks.on_add_ssh_server) ws->ws_hooks.on_add_ssh_server(ws->ws_hook_user);
                    }

                    int srv_count = ws->chrome ? ws->chrome->settings.ssh_server_count : 0;
                    if (srv_count > 0) {
                        cui_box_begin(ui, &(cui_box){
                            .width = CUI_FILL,
                            .pad_y = 4.0f,
                        });
                        cui_box_begin(ui, &(cui_box){
                            .width = CUI_FILL,
                            .height = CUI_PX(1),
                            .bg = div_col,
                        });
                        cui_box_end(ui);
                        cui_box_end(ui);

                        bool scroll_list = srv_count > 6;
                        if (scroll_list) {
                            cui_scroll_begin(ui, &(cui_scroll_opts){
                                .id = "tf-server-list",
                                .width = CUI_FILL,
                                .height = CUI_PX(316),
                            });
                        }
                        cui_column(ui, .width = CUI_FILL, .gap = 0) {
                            for (int i = 0; i < srv_count; ++i) {
                                const tf_ssh_profile *p = &ws->chrome->settings.ssh_servers[i];
                                cui_push_id_int(ui, i);
                                cui_id row_id = cui_make_id(ui, "srv-row");
                                cui_rect row_rect = cui_get_rect(ui, row_id);
                                bool row_hovered = !cui_is_disabled(ui) && pt_in_rect(mp, row_rect);
                                if (row_hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);

                                bool edit_clicked = false;
                                bool over_edit = false;

                                cui_box_begin(ui, &(cui_box){
                                    .id = "srv-row",
                                    .dir = CUI_ROW,
                                    .width = CUI_FILL,
                                    .pad_x = 8.0f,
                                    .pad_y = 6.0f,
                                    .gap = 12.0f,
                                    .align = CUI_ALIGN_CENTER,
                                    .bg = row_hovered ? row_hover : (cui_color){0},
                                    .radius = 8.0f,
                                });
                                    /* Rounded icon badge matching Rust TerminalFlow */
                                    cui_box_begin(ui, &(cui_box){
                                        .dir = CUI_ROW,
                                        .width = CUI_PX(32),
                                        .height = CUI_PX(32),
                                        .align = CUI_ALIGN_CENTER,
                                        .justify = CUI_JUSTIFY_CENTER,
                                        .bg = badge_bg,
                                        .border_color = badge_bdr,
                                        .border = 1.0f,
                                        .radius = 9.0f,
                                    });
                                    cui_texture itex = tf_ssh_icon_texture(&ws->ssh_icons, ui, p->icon);
                                    if (itex) {
                                        cui_image(ui, itex, .width = CUI_PX(18), .height = CUI_PX(18));
                                    } else {
                                        cui_icon(ui, CUI_ICON_SERVER, 15.0f, fg_muted);
                                    }
                                    cui_box_end(ui);

                                    /* Two-line server name + user@host:port (clipped without nowrap tooltip) */
                                    cui_box_begin(ui, &(cui_box){
                                        .dir = CUI_COLUMN,
                                        .width = CUI_GROW(1),
                                        .gap = 1.0f,
                                        .clip = true,
                                    });
                                    char addr[320];
                                    snprintf(addr, sizeof addr, "%s@%s:%u",
                                             p->username, p->host, (unsigned)p->port);
                                    cui_box_begin(ui, &(cui_box){
                                        .width = CUI_FILL,
                                        .height = CUI_PX(17),
                                        .clip = true,
                                    });
                                    cui_text(ui, p->name, .font = CUI_FONT_MEDIUM, .size = 13.5f,
                                             .color = fg_active, .line_height = 1.25f);
                                    cui_box_end(ui);
                                    cui_box_begin(ui, &(cui_box){
                                        .width = CUI_FILL,
                                        .height = CUI_PX(16),
                                        .clip = true,
                                    });
                                    cui_text(ui, addr, .font = CUI_FONT_BODY, .size = 12.5f,
                                             .color = fg_muted, .line_height = 1.25f);
                                    cui_box_end(ui);
                                    cui_box_end(ui);

                                    /* Hover-revealed Edit button */
                                    if (row_hovered) {
                                        if (cui_icon_button(ui, CUI_ICON_PENCIL,
                                                            .variant = CUI_BUTTON_GHOST,
                                                            .size = CUI_SIZE_SM,
                                                            .color = fg_muted)) {
                                            edit_clicked = true;
                                        }
                                        over_edit = pt_in_rect(mp, cui_last_rect(ui));
                                    }
                                cui_box_end(ui);

                                if (edit_clicked) {
                                    close_server_menu = true;
                                    if (ws->ws_hooks.on_edit_ssh_server)
                                        ws->ws_hooks.on_edit_ssh_server(ws->ws_hook_user, p->id);
                                } else if (row_hovered && !over_edit && menu_click) {
                                    close_server_menu = true;
                                    if (ws->ws_hooks.on_connect_ssh)
                                        ws->ws_hooks.on_connect_ssh(ws->ws_hook_user, p->id);
                                    else
                                        tf_workspace_connect_ssh(ws, p->id, NULL);
                                }
                                cui_pop_id(ui);
                            }
                        }
                        if (scroll_list) {
                            cui_scroll_end(ui);
                        }
                    }
                cui_box_end(ui);
                cui_popover_end(ui);
            }
            if (close_server_menu) cui_popover_close(ui, "tf-server-menu");
        cui_box_end(ui); /* tf-header-tools */

        cui_box_end(ui); /* tf-header-bar */

        /* Floating dragged tab preview following the cursor live while reordering */
        if (live_dragging) {
            const tf_tab *dtab = &ws->tabs[ws->drag_tab_idx];
            const tf_pane *dp = (dtab->active_pane >= 0 && dtab->active_pane < dtab->pane_count)
                                    ? dtab->panes[dtab->active_pane] : NULL;
            char dtitle[128];
            tf_workspace_tab_title(ws, dtab, dtitle, sizeof dtitle);
            cui_color ddot = status_dot_color(tf_pane_get_status(dp), dark);
            cui_color float_bg = dark ? (cui_color){ 0x16, 0x1f, 0x2c, 248 } : CUI_COLOR_SURFACE_RAISED;
            float pad_l = drag_x > 0.0f ? drag_x : 0.0f;

            cui_box_begin(ui, &(cui_box){
                .dir = CUI_ROW,
                .width = CUI_FILL,
                .height = CUI_FILL,
                .pad_left = pad_l,
                .align = CUI_ALIGN_CENTER,
            });
            cui_box_begin(ui, &(cui_box){
                .dir = CUI_ROW,
                .width = CUI_PX(192),
                .height = CUI_PX(32),
                .pad_x = 10,
                .gap = 8,
                .align = CUI_ALIGN_CENTER,
                .bg = float_bg,
                .border_color = tab_bdr_act,
                .border = 1.0f,
                .radius = 8.0f,
                .elevation = CUI_ELEVATION_FLOATING,
            });
            cui_box_begin(ui, &(cui_box){
                .width = CUI_PX(6),
                .height = CUI_PX(6),
                .radius = 3.0f,
                .bg = ddot,
            });
            cui_box_end(ui);
            if (dp && dp->kind == TF_TAB_SSH && dp->has_ssh_profile) {
                cui_texture itex = tf_ssh_icon_texture(&ws->ssh_icons, ui, dp->ssh_profile.icon);
                if (itex) cui_image(ui, itex, .width = CUI_PX(14), .height = CUI_PX(14));
            }
            cui_text(ui, dtitle,
                     .font = CUI_FONT_MEDIUM,
                     .size = 13.5f,
                     .color = fg_active,
                     .width = CUI_GROW(1),
                     .nowrap = true);
            cui_text(ui, CUI_ICON_X, .font = CUI_FONT_ICONS, .size = 13.0f, .color = fg_muted);
            cui_box_end(ui);
            cui_box_end(ui);
        }

        cui_box_end(ui); /* CUI_STACK header */

        /* Crisp 1px bottom hairline divider */
        cui_box_begin(ui, &(cui_box){
            .width = CUI_FILL,
            .height = CUI_PX(1),
            .bg = border_col,
        });
        cui_box_end(ui);

        /* Apply deferred mutations safely outside loop */
        if (select_idx >= 0) tf_workspace_select_tab(ws, select_idx);
        if (move_to_idx >= 0 && ws->dragging_tab && move_to_idx != ws->drag_tab_idx) {
            tf_workspace_move_tab(ws, ws->drag_tab_idx, move_to_idx);
            ws->drag_tab_idx = move_to_idx;
        }
        if (split_tab_idx >= 0) {
            tf_workspace_select_tab(ws, split_tab_idx);
            tf_workspace_split_pane(ws, split_tab_vertical);
        }
        if (close_idx >= 0) tf_workspace_close_tab(ws, close_idx);
    }
}
