#include "chrome_internal.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum {
    BUILTIN_NONE = -1,
    BUILTIN_OPEN_SETTINGS = 0,
    BUILTIN_APPEARANCE_SETTINGS,
    BUILTIN_KEYBINDINGS,
    BUILTIN_ABOUT,
    BUILTIN_THEME_SYSTEM,
    BUILTIN_THEME_LIGHT,
    BUILTIN_THEME_DARK,
    BUILTIN_TOGGLE_FULLSCREEN,
    BUILTIN_OPEN_SETTINGS_FOLDER,
    BUILTIN_OPEN_LOG_FILE,
    BUILTIN_CHECK_UPDATES,
};

typedef struct {
    app_action_fn on_trigger;
    void *user;
    int builtin_id;
} palette_dispatch;

struct app_palette_builder {
    cui_command commands[APP_MAX_PALETTE_COMMANDS];
    palette_dispatch dispatch[APP_MAX_PALETTE_COMMANDS];
    int count;
    int max_dynamic;
    char text_pool[8192];
    size_t text_used;
    void *default_user;
};

static const char *pool_strdup(app_palette_builder *builder, const char *str) {
    if (!str || !str[0]) return NULL;
    size_t len = strlen(str);
    if (builder->text_used + len + 1 > sizeof builder->text_pool) return NULL;
    char *dst = builder->text_pool + builder->text_used;
    memcpy(dst, str, len + 1);
    builder->text_used += len + 1;
    return dst;
}

static bool palette_push_raw(app_palette_builder *builder,
                             const char *title, const char *icon,
                             const char *group, const char *shortcut,
                             app_action_fn on_trigger, void *user,
                             int builtin_id) {
    int limit = (builtin_id == BUILTIN_NONE && builder && builder->max_dynamic > 0)
        ? builder->max_dynamic : APP_MAX_PALETTE_COMMANDS;
    if (!builder || !title || !title[0] || builder->count >= limit)
        return false;
    int idx = builder->count++;
    builder->commands[idx] = (cui_command){
        .title = title,
        .icon = (icon && icon[0]) ? icon : NULL,
        .group = (group && group[0]) ? group : "Actions",
        .shortcut = (shortcut && shortcut[0]) ? shortcut : NULL,
    };
    builder->dispatch[idx] = (palette_dispatch){
        .on_trigger = on_trigger,
        .user = user,
        .builtin_id = builtin_id,
    };
    return true;
}

bool app_palette_add(app_palette_builder *builder, const app_palette_command *cmd) {
    if (!builder || !cmd || !cmd->title || !cmd->title[0]) return false;
    int limit = builder->max_dynamic > 0 ? builder->max_dynamic : APP_MAX_PALETTE_COMMANDS;
    if (builder->count >= limit) return false;

    size_t saved_used = builder->text_used;
    const char *title = pool_strdup(builder, cmd->title);
    if (!title) return false;

    const char *icon = NULL;
    if (cmd->icon && cmd->icon[0]) {
        icon = pool_strdup(builder, cmd->icon);
        if (!icon) {
            builder->text_used = saved_used;
            return false;
        }
    }

    const char *group = "Actions";
    if (cmd->group && cmd->group[0]) {
        group = pool_strdup(builder, cmd->group);
        if (!group) {
            builder->text_used = saved_used;
            return false;
        }
    }

    const char *shortcut = NULL;
    if (cmd->shortcut && cmd->shortcut[0]) {
        shortcut = pool_strdup(builder, cmd->shortcut);
        if (!shortcut) {
            builder->text_used = saved_used;
            return false;
        }
    }

    void *user = cmd->user ? cmd->user : builder->default_user;
    return palette_push_raw(builder, title, icon, group, shortcut,
                            cmd->on_trigger, user, BUILTIN_NONE);
}

static bool groups_equal(const char *a, const char *b) {
    if (a == b) return true;
    if (!a || !b) return false;
    return strcmp(a, b) == 0;
}

static void coalesce_groups(const app_palette_builder *builder,
                            cui_command *ordered_cmds,
                            palette_dispatch *ordered_dispatch) {
    bool emitted[APP_MAX_PALETTE_COMMANDS];
    memset(emitted, 0, sizeof emitted);
    int out = 0;
    for (int i = 0; i < builder->count; ++i) {
        if (emitted[i]) continue;
        const char *group = builder->commands[i].group;
        for (int j = i; j < builder->count; ++j) {
            if (emitted[j] || !groups_equal(builder->commands[j].group, group)) continue;
            emitted[j] = true;
            ordered_cmds[out] = builder->commands[j];
            if (ordered_dispatch) ordered_dispatch[out] = builder->dispatch[j];
            ++out;
        }
    }
}

static void populate_palette(app_chrome *chrome, cui_ctx *ui, app_palette_builder *builder) {
    memset(builder, 0, sizeof *builder);
    int builtin_count = 10 + (app_updater_configured() ? 1 : 0);
    builder->max_dynamic = APP_MAX_PALETTE_COMMANDS - builtin_count;

    /* 1. App-registered actions */
    for (int i = 0; i < chrome->action_count; ++i) {
        const app_registered_action *action = &chrome->actions[i];
        if (action->hide_from_palette || !action->enabled) continue;
        cui_key_combo combo = chrome_action_combo(chrome, action);
        const char *shortcut = (ui && combo.key != CUI_KEY_NONE)
            ? cui_shortcut_label(ui, combo) : NULL;
        palette_push_raw(builder, action->title, action->icon, action->group, shortcut,
                         action->on_trigger, action->user, BUILTIN_NONE);
    }

    /* 2. Dynamic provider commands */
    if (chrome->palette_provider) {
        builder->default_user = chrome->palette_provider_user;
        chrome->palette_provider(builder, chrome->palette_provider_user);
        builder->default_user = NULL;
    }

    /* 3. Built-in chrome commands */
    const char *settings_shortcut = ui
        ? cui_shortcut_label(ui, (cui_key_combo){ CUI_MOD_PRIMARY, CUI_KEY_COMMA })
        : NULL;

    palette_push_raw(builder, "Open Settings", chrome_section_icons[SETTINGS_SECTION_GENERAL],
                     "Navigation", settings_shortcut, NULL, NULL, BUILTIN_OPEN_SETTINGS);
    palette_push_raw(builder, "Appearance Settings", chrome_section_icons[SETTINGS_SECTION_APPEARANCE],
                     "Navigation", NULL, NULL, NULL, BUILTIN_APPEARANCE_SETTINGS);
    palette_push_raw(builder, "Keybindings", chrome_section_icons[SETTINGS_SECTION_KEYBINDINGS],
                     "Navigation", NULL, NULL, NULL, BUILTIN_KEYBINDINGS);
    palette_push_raw(builder, "About " APP_NAME, chrome_section_icons[SETTINGS_SECTION_ABOUT],
                     "Navigation", NULL, NULL, NULL, BUILTIN_ABOUT);

    palette_push_raw(builder, "Theme: System", chrome_theme_icons[APP_THEME_SYSTEM],
                     "Appearance", NULL, NULL, NULL, BUILTIN_THEME_SYSTEM);
    palette_push_raw(builder, "Theme: Light", chrome_theme_icons[APP_THEME_LIGHT],
                     "Appearance", NULL, NULL, NULL, BUILTIN_THEME_LIGHT);
    palette_push_raw(builder, "Theme: Dark", chrome_theme_icons[APP_THEME_DARK],
                     "Appearance", NULL, NULL, NULL, BUILTIN_THEME_DARK);
    palette_push_raw(builder, "Toggle Fullscreen", CUI_ICON_MAXIMIZE_2,
                     "Appearance", NULL, NULL, NULL, BUILTIN_TOGGLE_FULLSCREEN);

    palette_push_raw(builder, "Open Settings Folder", CUI_ICON_FOLDER_OPEN,
                     "Actions", NULL, NULL, NULL, BUILTIN_OPEN_SETTINGS_FOLDER);
    palette_push_raw(builder, "Open Log File", CUI_ICON_FILE_TEXT,
                     "Actions", NULL, NULL, NULL, BUILTIN_OPEN_LOG_FILE);
    if (app_updater_configured()) {
        palette_push_raw(builder, "Check for Updates", CUI_ICON_REFRESH_CW,
                         "Actions", NULL, NULL, NULL, BUILTIN_CHECK_UPDATES);
    }
}

static const char *rebase_pool_ptr(const char *ptr, const char *src_base, size_t src_len,
                                   const char *dst_base) {
    if (!ptr) return NULL;
    uintptr_t p = (uintptr_t)ptr;
    uintptr_t base = (uintptr_t)src_base;
    if (p >= base && p - base < src_len) {
        return dst_base + (size_t)(p - base);
    }
    return ptr;
}

void chrome_collect_palette_snapshot(app_chrome *chrome, cui_ctx *ui, chrome_palette_snapshot *out) {
    if (!chrome || !out) return;
    memset(out, 0, sizeof *out);
    app_palette_builder builder;
    populate_palette(chrome, ui, &builder);
    memcpy(out->text_pool, builder.text_pool, builder.text_used);
    out->text_used = builder.text_used;
    out->count = builder.count;
    coalesce_groups(&builder, out->commands, NULL);
    for (int i = 0; i < out->count; ++i) {
        out->commands[i].title = rebase_pool_ptr(out->commands[i].title,
                                                 builder.text_pool, builder.text_used, out->text_pool);
        out->commands[i].icon = rebase_pool_ptr(out->commands[i].icon,
                                                builder.text_pool, builder.text_used, out->text_pool);
        out->commands[i].group = rebase_pool_ptr(out->commands[i].group,
                                                 builder.text_pool, builder.text_used, out->text_pool);
        out->commands[i].shortcut = rebase_pool_ptr(out->commands[i].shortcut,
                                                    builder.text_pool, builder.text_used, out->text_pool);
    }
}

static void dispatch_builtin(app_chrome *chrome, cui_ctx *ui, int builtin_id) {
    switch (builtin_id) {
    case BUILTIN_OPEN_SETTINGS:
        chrome->settings_open = true;
        break;
    case BUILTIN_APPEARANCE_SETTINGS:
        chrome->settings_section = SETTINGS_SECTION_APPEARANCE;
        chrome->settings_open = true;
        break;
    case BUILTIN_KEYBINDINGS:
        chrome->settings_section = SETTINGS_SECTION_KEYBINDINGS;
        chrome->settings_open = true;
        break;
    case BUILTIN_ABOUT:
        chrome->settings_section = SETTINGS_SECTION_ABOUT;
        chrome->settings_open = true;
        break;
    case BUILTIN_THEME_SYSTEM:
    case BUILTIN_THEME_LIGHT:
    case BUILTIN_THEME_DARK: {
        static const app_theme_mode modes[] = { APP_THEME_SYSTEM, APP_THEME_LIGHT, APP_THEME_DARK };
        static const char *const messages[] = {
            "Theme set to System.", "Theme set to Light.", "Theme set to Dark."
        };
        int idx = builtin_id - BUILTIN_THEME_SYSTEM;
        chrome->settings.appearance.theme_mode = modes[idx];
        chrome->env_theme_override = false;
        chrome->has_cached_system_dark = false;
        chrome_apply_appearance(chrome, ui);
        if (chrome_save_settings(chrome, ui))
            app_chrome_notify(chrome, ui, messages[idx], CUI_TONE_INFO);
        break;
    }
    case BUILTIN_TOGGLE_FULLSCREEN:
        chrome_toggle_fullscreen();
        break;
    case BUILTIN_OPEN_SETTINGS_FOLDER:
        chrome_open_settings_folder(chrome, ui);
        break;
    case BUILTIN_OPEN_LOG_FILE:
        chrome_open_log_file(chrome, ui);
        break;
    case BUILTIN_CHECK_UPDATES:
        chrome->settings_section = SETTINGS_SECTION_ABOUT;
        chrome->settings_open = true;
        chrome_check_for_updates(chrome, false);
        break;
    default:
        break;
    }
}

typedef struct {
    char query[128];
    int highlight;
    bool was_open;
    float prev_mx;
    float prev_my;
    bool has_mouse;
} palette_ui_state;

static char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static bool has_nonspace(const char *s) {
    if (!s) return false;
    for (; *s; ++s) {
        if (*s != ' ' && *s != '\t') return true;
    }
    return false;
}

static bool is_word_sep(char c) {
    return c == ' ' || c == ':' || c == '-' || c == '_' || c == '/';
}

static int fuzzy_score(const char *text, const char *q) {
    if (!q || !*q) return 1;
    if (!text) return -1;
    int score = 0;
    int run = 0;
    const char *t = text;
    for (const char *c = q; *c; ++c) {
        char qc = ascii_lower(*c);
        if (qc == ' ' || qc == '\t') continue;
        bool found = false;
        while (*t) {
            char tc = ascii_lower(*t);
            bool word_start = (t == text) || is_word_sep(t[-1]);
            ++t;
            if (tc == qc) {
                found = true;
                ++run;
                score += 1 + run + (word_start ? 3 : 0);
                break;
            }
            run = 0;
        }
        if (!found) return -1;
    }
    return score;
}

static int palette_match_score(const cui_command *cmd, const char *q) {
    if (!has_nonspace(q)) return 1;
    int best = -1;
    int st = fuzzy_score(cmd->title, q);
    if (st >= 0 && st + 2 > best) best = st + 2;
    if (cmd->group && cmd->group[0]) {
        int sg = fuzzy_score(cmd->group, q);
        if (sg >= 0 && sg + 1 > best) best = sg + 1;
        /* Also match queries spanning section title and command title in either order. */
        char combined[384];
        snprintf(combined, sizeof combined, "%s %s", cmd->group, cmd->title ? cmd->title : "");
        int sc = fuzzy_score(combined, q);
        if (sc > best) best = sc;
        snprintf(combined, sizeof combined, "%s %s", cmd->title ? cmd->title : "", cmd->group);
        sc = fuzzy_score(combined, q);
        if (sc > best) best = sc;
    }
    return best;
}

static bool pt_in_rect(cui_vec2 p, cui_rect r) {
    return r.w > 0.0f && r.h > 0.0f &&
           p.x >= r.x && p.x <= r.x + r.w &&
           p.y >= r.y && p.y <= r.y + r.h;
}

void chrome_draw_command_palette(app_chrome *chrome, cui_ctx *ui) {
    palette_ui_state *st = cui_state(ui, cui_make_id(ui, "#tf-command-palette"), sizeof *st);
    bool is_open = chrome->palette_open;
    bool just_opened = is_open && !st->was_open;
    if (just_opened) {
        st->query[0] = '\0';
        st->highlight = 0;
        st->has_mouse = false;
    }
    st->was_open = is_open;

    /* Close immediately on a single Esc even while the search field has focus. */
    if (is_open && cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
        chrome->palette_open = false;
        cui_key_consume(ui, CUI_KEY_ESCAPE);
    }

    int chosen = -1;
    app_palette_builder builder;
    cui_command ordered_cmds[APP_MAX_PALETTE_COMMANDS];
    palette_dispatch ordered_dispatch[APP_MAX_PALETTE_COMMANDS];
    int cmd_count = 0;

    if (cui_dialog_begin(ui, "Command Palette", &chrome->palette_open,
                         &(cui_dialog_opts){ .width = 580.0f })) {
        populate_palette(chrome, ui, &builder);
        coalesce_groups(&builder, ordered_cmds, ordered_dispatch);
        cmd_count = builder.count;

        bool active = chrome->palette_open;
        cui_vec2 mp = cui_mouse_pos(ui);
        bool mouse_moved = st->has_mouse && (mp.x != st->prev_mx || mp.y != st->prev_my);
        st->prev_mx = mp.x;
        st->prev_my = mp.y;
        st->has_mouse = true;

        cui_column_begin(ui, &(cui_box){ .width = CUI_FILL, .gap = 10 });

        cui_id qid = cui_make_id(ui, "palette-query");
        if (active && !cui_is_focused(ui, qid))
            cui_set_focus(ui, qid);
        int qflags = cui_search(ui, "palette-query", st->query, sizeof st->query,
                                .placeholder = "Type a command or section…",
                                .size = CUI_SIZE_LG,
                                .width = CUI_FILL);
        bool reset_scroll = just_opened;
        if (qflags & CUI_CHANGED) {
            st->highlight = 0;
            reset_scroll = true;
        }

        bool searching = has_nonspace(st->query);
        int order[APP_MAX_PALETTE_COMMANDS];
        int scores[APP_MAX_PALETTE_COMMANDS];
        int n = 0;
        for (int k = 0; k < cmd_count; ++k) {
            int s = palette_match_score(&ordered_cmds[k], st->query);
            if (s < 0) continue;
            order[n] = k;
            scores[n] = s;
            ++n;
        }
        if (searching) {
            for (int a = 1; a < n; ++a) {
                int o2 = order[a];
                int s2 = scores[a];
                int b = a - 1;
                while (b >= 0 && scores[b] < s2) {
                    order[b + 1] = order[b];
                    scores[b + 1] = scores[b];
                    --b;
                }
                order[b + 1] = o2;
                scores[b + 1] = s2;
            }
        }

        bool nav_moved = false;
        if (active && n > 0) {
            if (cui_key_pressed(ui, CUI_KEY_DOWN)) {
                st->highlight = (st->highlight + 1) % n;
                cui_key_consume(ui, CUI_KEY_DOWN);
                nav_moved = true;
            }
            if (cui_key_pressed(ui, CUI_KEY_UP)) {
                st->highlight = (st->highlight + n - 1) % n;
                cui_key_consume(ui, CUI_KEY_UP);
                nav_moved = true;
            }
            if (st->highlight < 0) st->highlight = 0;
            if (st->highlight >= n) st->highlight = n - 1;
        }

        const float row_h = 38.0f;
        const float gap_y = 2.0f;
        const float pad_y = 2.0f;
        float item_top[APP_MAX_PALETTE_COMMANDS];
        float cur_y = pad_y;
        const char *prev_g = NULL;
        for (int j = 0; j < n; ++j) {
            const cui_command *c = &ordered_cmds[order[j]];
            if (!searching && c->group && (!prev_g || strcmp(prev_g, c->group) != 0)) {
                if (j > 0) cur_y += gap_y;
                cur_y += (j == 0 ? 22.0f : 28.0f) + gap_y;
                prev_g = c->group;
            } else if (j > 0) {
                cur_y += gap_y;
            }
            item_top[j] = cur_y;
            cur_y += row_h;
        }
        float content_h = (n > 0) ? (cur_y + pad_y) : 76.0f;
        cui_vec2 vp = cui_viewport_size(ui);
        float max_list_h = vp.y > 340.0f ? vp.y - 240.0f : 100.0f;
        if (max_list_h > 340.0f) max_list_h = 340.0f;
        float list_h = content_h < max_list_h ? content_h : max_list_h;

        cui_id list_id = cui_make_id(ui, "palette-list");
        cui_rect list_r = cui_get_rect(ui, list_id);
        bool in_list = active && pt_in_rect(mp, list_r);

        if (reset_scroll) {
            cui_scroll_to(ui, "palette-list", 0.0f);
        } else if (nav_moved && n > 0) {
            float view_h = list_r.h > 0.0f ? list_r.h : list_h;
            cui_push_id_int(ui, order[0]);
            cui_rect r0 = cui_get_rect(ui, cui_make_id(ui, "palette-row"));
            cui_pop_id(ui);
            float cur_scroll = (r0.h > 0.0f && list_r.h > 0.0f)
                ? (list_r.y + item_top[0] - r0.y) : 0.0f;
            float hl_top = item_top[st->highlight];
            float hl_bot = hl_top + row_h;
            if (hl_bot > cur_scroll + view_h) {
                cui_scroll_to(ui, "palette-list", hl_bot - view_h + 6.0f);
            } else if (hl_top < cur_scroll) {
                cui_scroll_to(ui, "palette-list", hl_top > 6.0f ? hl_top - 6.0f : 0.0f);
            }
        }

        cui_scroll_begin(ui, &(cui_scroll_opts){
            .id = "palette-list",
            .width = CUI_FILL,
            .height = CUI_PX(list_h),
            .pad = pad_y,
            .gap = gap_y,
        });
        const char *last_group = NULL;
        for (int j = 0; j < n; ++j) {
            const cui_command *c = &ordered_cmds[order[j]];
            if (!searching && c->group && (!last_group || strcmp(last_group, c->group) != 0)) {
                cui_box_begin(ui, &(cui_box){
                    .width = CUI_FILL,
                    .height = CUI_PX(j == 0 ? 22.0f : 28.0f),
                    .pad_top = j == 0 ? 2.0f : 8.0f,
                    .pad_left = 10.0f,
                    .pad_bottom = 2.0f,
                    .justify = CUI_JUSTIFY_END,
                });
                cui_text(ui, c->group, .font = CUI_FONT_MEDIUM, .size = 12.0f,
                         .color = CUI_COLOR_TEXT_MUTED);
                cui_box_end(ui);
                last_group = c->group;
            }

            cui_push_id_int(ui, order[j]);
            cui_id row_id = cui_make_id(ui, "palette-row");
            cui_rect row_r = cui_get_rect(ui, row_id);
            bool hovered = in_list && pt_in_rect(mp, row_r);
            if (hovered) {
                cui_set_cursor(ui, CUI_CURSOR_HAND);
                if (mouse_moved) st->highlight = j;
                if (cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) chosen = order[j];
            }
            bool hl = (st->highlight == j);

            cui_box_begin(ui, &(cui_box){
                .id = "palette-row",
                .dir = CUI_ROW,
                .width = CUI_FILL,
                .height = CUI_PX(row_h),
                .pad_x = 10.0f,
                .gap = 10.0f,
                .align = CUI_ALIGN_CENTER,
                .radius = 6.0f,
                .bg = hl ? CUI_TOKEN_COLOR(CUI_TOKEN_ACTIVE) : (cui_color){0, 0, 0, 0},
            });
            if (c->icon) {
                cui_icon(ui, c->icon, 16.0f,
                         hl ? CUI_COLOR_FOREGROUND : CUI_COLOR_TEXT_SECONDARY);
            }
            cui_text(ui, c->title, .width = CUI_GROW(1), .nowrap = true,
                     .color = CUI_COLOR_FOREGROUND);
            if (searching && c->group && c->group[0]) {
                cui_text(ui, c->group, .size = 12.0f,
                         .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
            }
            if (c->shortcut) cui_kbd(ui, c->shortcut);
            cui_box_end(ui);
            cui_pop_id(ui);
        }
        if (n == 0) {
            cui_box_begin(ui, &(cui_box){
                .width = CUI_FILL,
                .height = CUI_PX(72.0f),
                .align = CUI_ALIGN_CENTER,
                .justify = CUI_JUSTIFY_CENTER,
            });
            cui_text(ui, "No results found", .color = CUI_COLOR_TEXT_MUTED);
            cui_box_end(ui);
        }
        cui_scroll_end(ui);

        if (active && n > 0 && chosen < 0 &&
            ((qflags & CUI_SUBMITTED) || cui_key_pressed(ui, CUI_KEY_ENTER))) {
            chosen = order[st->highlight];
            cui_key_consume(ui, CUI_KEY_ENTER);
        }

        cui_separator(ui);
        cui_row_begin(ui, &(cui_box){
            .width = CUI_FILL,
            .gap = 16.0f,
            .align = CUI_ALIGN_CENTER,
            .wrap = true,
        });
        static const char *const hints[3][2] = {
            { "\xe2\x86\x91 \xe2\x86\x93", "Navigate" },
            { "\xe2\x86\xb5", "Select" },
            { "Esc", "Close" },
        };
        for (int k = 0; k < 3; ++k) {
            cui_row_begin(ui, &(cui_box){ .gap = 6.0f, .align = CUI_ALIGN_CENTER });
            cui_kbd(ui, hints[k][0]);
            cui_text(ui, hints[k][1], .size = 12.0f, .color = CUI_COLOR_TEXT_SECONDARY);
            cui_box_end(ui);
        }
        cui_box_end(ui);

        cui_box_end(ui); /* palette column */

        if (chosen >= 0) {
            chrome->palette_open = false;
            st->was_open = false;
        }
        cui_dialog_end(ui);
    }

    if (chosen < 0 || chosen >= cmd_count) return;

    palette_dispatch picked = ordered_dispatch[chosen];
    if (picked.builtin_id != BUILTIN_NONE) {
        dispatch_builtin(chrome, ui, picked.builtin_id);
    } else if (picked.on_trigger) {
        picked.on_trigger(ui, picked.user);
    }
}
