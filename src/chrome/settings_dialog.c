#include "chrome_internal.h"
#include "aead_gcm.h"
#include "appearance.h"
#include "platform.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static void setting_row_begin(cui_ctx *ui, const char *label, bool compact, bool center) {
    cui_box_begin(ui, &(cui_box){
        .dir = compact ? CUI_COLUMN : CUI_ROW,
        .gap = compact ? 6 : 16,
        .align = center ? (compact ? CUI_ALIGN_STRETCH : CUI_ALIGN_CENTER) : CUI_ALIGN_DEFAULT,
    });
    cui_text(ui, label, .font = CUI_FONT_MEDIUM, .width = compact ? CUI_FILL : CUI_PX(168));
}

static cui_color rgb_u32(uint32_t hex) {
    return (cui_color){
        (uint8_t)((hex >> 16) & 0xffu),
        (uint8_t)((hex >> 8) & 0xffu),
        (uint8_t)(hex & 0xffu),
        255,
    };
}

static bool draw_general_section(app_chrome *chrome, cui_ctx *ui, bool compact) {
    static const char *const cursor_labels[TF_CURSOR_COUNT] = { "Bar", "Block", "Underline" };
    bool changed = false;
    tf_terminal_appearance *ta = &chrome->settings.terminal;

    /* Terminal defaults */
    cui_text(ui, "Terminal", .font = CUI_FONT_MEDIUM, .color = CUI_COLOR_TEXT_SECONDARY);

    setting_row_begin(ui, "Cursor style", compact, true);
    int cshape = (int)ta->cursor_shape;
    if (cui_segmented(ui, "cursor-style", cursor_labels, TF_CURSOR_COUNT, &cshape)) {
        ta->cursor_shape = (tf_cursor_shape)cshape;
        changed = true;
    }
    cui_box_end(ui);

    setting_row_begin(ui, "Blink cursor", compact, true);
    if (cui_switch(ui, "##cursor-blink", &ta->cursor_blink)) {
        changed = true;
    }
    cui_box_end(ui);

    setting_row_begin(ui, "Cursor width", compact, true);
    if (cui_slider(ui, "##cursor-width", &ta->cursor_width,
                   TF_CURSOR_WIDTH_MIN, TF_CURSOR_WIDTH_MAX,
                   .step = 1.0f, .show_value = true, .format = "%.0f px",
                   .disabled = (ta->cursor_shape != TF_CURSOR_BAR),
                   .width = CUI_FILL)) {
        changed = true;
    }
    cui_box_end(ui);

    setting_row_begin(ui, "Line height", compact, true);
    if (cui_slider(ui, "##line-height", &ta->line_height,
                   TF_LINE_HEIGHT_MIN, TF_LINE_HEIGHT_MAX,
                   .step = 0.05f, .show_value = true, .format = "%.2f",
                   .width = CUI_FILL)) {
        changed = true;
    }
    cui_box_end(ui);

    cui_separator(ui);
    cui_text(ui, "Startup & Storage", .font = CUI_FONT_MEDIUM, .color = CUI_COLOR_TEXT_SECONDARY);

    setting_row_begin(ui, "Restore session", compact, true);
    if (cui_checkbox(ui, "Restore the previous session on startup",
                     &chrome->settings.restore_session)) {
        changed = true;
    }
    cui_box_end(ui);

    setting_row_begin(ui, "New-tab directory", compact, false);
    int flags = cui_input(ui, "default-directory", chrome->settings.default_directory,
                          sizeof chrome->settings.default_directory,
                          .placeholder = "Home directory", .width = CUI_FILL);
    if (flags & CUI_CHANGED) chrome->settings_dirty = true;
    if (chrome->settings_dirty && (flags & (CUI_SUBMITTED | CUI_BLURRED))) changed = true;
    cui_box_end(ui);

    setting_row_begin(ui, "Settings file", compact, false);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .wrap = true) {
        if (cui_button(ui, "Import…", .icon = CUI_ICON_UPLOAD)) {
            char path[4096];
            bool native = false;
            bool ok = app_native_file_dialog(APP_FILE_OPEN, "Import Settings", NULL, NULL, "json",
                                             path, sizeof path, &native);
            if (native) {
                cui_input_focus(ui, false);
                cui_input_focus(ui, true);
                cui_input_mouse_leave(ui);
                cui_request_redraw(ui);
            } else {
                ok = cui_app_file_dialog(NULL, &(cui_file_dialog_opts){
                    .kind = CUI_FILE_OPEN,
                    .title = "Import Settings",
                    .filter_name = "JSON",
                    .filter = "json",
                }, path, sizeof path);
            }
            if (ok) {
                app_settings imported;
                memset(&imported, 0, sizeof imported);
                char err[256] = {0};
                if (app_settings_copy(&imported, &chrome->settings) &&
                    app_settings_import_backup(&imported, path, err, sizeof err)) {
                    imported.window = chrome->settings.window;
                    imported.updates.last_checked = chrome->settings.updates.last_checked;
                    app_settings_free(&chrome->settings);
                    chrome->settings = imported;
                    chrome_reload_appearance(chrome, ui);
                    changed = false;
                    if (chrome_save_settings(chrome, ui))
                        app_chrome_notify(chrome, ui, "Settings imported.", CUI_TONE_SUCCESS);
                } else {
                    app_settings_free(&imported);
                    app_chrome_notify(chrome, ui, err[0] ? err : "Couldn’t import settings.", CUI_TONE_DANGER);
                }
            }
        }
        if (cui_button(ui, "Export…", .icon = CUI_ICON_DOWNLOAD)) {
            char path[4096];
            bool native = false;
            bool ok = app_native_file_dialog(APP_FILE_SAVE, "Export Settings", NULL,
                                             "terminalflow-settings.json", "json",
                                             path, sizeof path, &native);
            if (native) {
                cui_input_focus(ui, false);
                cui_input_focus(ui, true);
                cui_input_mouse_leave(ui);
                cui_request_redraw(ui);
            } else {
                ok = cui_app_file_dialog(NULL, &(cui_file_dialog_opts){
                    .kind = CUI_FILE_SAVE,
                    .title = "Export Settings",
                    .filter_name = "JSON",
                    .filter = "json",
                    .default_name = "terminalflow-settings.json",
                }, path, sizeof path);
            }
            if (ok) {
                char err[256] = {0};
                if (app_settings_export_backup(&chrome->settings, path, err, sizeof err))
                    app_chrome_notify(chrome, ui, "Settings exported.", CUI_TONE_SUCCESS);
                else
                    app_chrome_notify(chrome, ui, err[0] ? err : "Couldn’t export settings.", CUI_TONE_DANGER);
            }
        }
        if (cui_button(ui, "Open Folder", .icon = CUI_ICON_FOLDER_OPEN)) {
            chrome_open_settings_folder(chrome, ui);
        }
    }
    cui_box_end(ui);

    setting_row_begin(ui, "Reset settings", compact, false);
    if (cui_confirm_button(ui, "Reset", .icon = CUI_ICON_ROTATE_CCW, .confirm_label = "Confirm")) {
        chrome_reset_settings(chrome);
        chrome_reload_appearance(chrome, ui);
        chrome_reset_window(chrome, ui);
        changed = false;
        if (chrome_save_settings(chrome, ui))
            app_chrome_notify(chrome, ui, "Settings reset to defaults.", CUI_TONE_INFO);
    }
    cui_box_end(ui);

    return changed;
}

static bool draw_appearance_section(app_chrome *chrome, cui_ctx *ui, bool compact) {
    static const char *const theme_labels[APP_THEME_COUNT] = { "System", "Light", "Dark" };
    static const char *const accent_labels[CUI_ACCENT_COUNT] = {
        "Neutral", "Violet", "Blue", "Green", "Amber", "Orange", "Coral", "Rose"
    };
    static const char *const weight_labels[TF_FONT_WEIGHT_COUNT] = {
        "300 Light", "400 Regular", "500 Medium", "600 SemiBold", "700 Bold"
    };
    static const int weight_values[TF_FONT_WEIGHT_COUNT] = { 300, 400, 500, 600, 700 };

    bool changed = false;
    tf_terminal_appearance *ta = &chrome->settings.terminal;
    const tf_color_scheme *cur_scheme =
        tf_effective_scheme(ta->scheme, cui_get_theme_mode(ui) == CUI_THEME_DARK);

    /* Terminal Typography */
    cui_text(ui, "Terminal Typography", .font = CUI_FONT_MEDIUM, .color = CUI_COLOR_TEXT_SECONDARY);

    int font_count = 0;
    const tf_font_spec *fonts = tf_font_list(&font_count);
    const char *font_labels[TF_FONT_COUNT];
    int font_idx = 0;
    for (int i = 0; i < font_count && i < TF_FONT_COUNT; ++i) {
        font_labels[i] = fonts[i].family;
        if (strcmp(fonts[i].family, ta->font_family) == 0) font_idx = i;
    }
    setting_row_begin(ui, "Font family", compact, true);
    if (cui_select(ui, "term-font", font_labels, font_count, &font_idx, .width = CUI_FILL)) {
        snprintf(ta->font_family, sizeof ta->font_family, "%s", fonts[font_idx].family);
        changed = true;
    }
    cui_box_end(ui);

    setting_row_begin(ui, "Font size", compact, true);
    if (cui_slider(ui, "##term-font-size", &ta->font_size,
                   TF_FONT_SIZE_MIN, TF_FONT_SIZE_MAX,
                   .step = 1.0f, .show_value = true, .format = "%.0f px",
                   .width = CUI_FILL)) {
        changed = true;
    }
    cui_box_end(ui);

    int weight_idx = 1;
    for (int i = 0; i < TF_FONT_WEIGHT_COUNT; ++i) {
        if (weight_values[i] == ta->font_weight) weight_idx = i;
    }
    setting_row_begin(ui, "Font weight", compact, true);
    if (cui_select(ui, "term-font-weight", weight_labels, TF_FONT_WEIGHT_COUNT, &weight_idx, .width = CUI_FILL)) {
        ta->font_weight = weight_values[weight_idx];
        changed = true;
    }
    cui_box_end(ui);

    /* Live Terminal Preview Card */
    tf_terminal_appearance preview_ta = *ta;
    snprintf(preview_ta.scheme, sizeof preview_ta.scheme, "%s", cur_scheme->id);
    cui_vterm_theme vt = tf_appearance_to_vterm_theme(&preview_ta);
    cui_box_begin(ui, &(cui_box){
        .dir = CUI_COLUMN,
        .width = CUI_FILL,
        .pad_x = 14,
        .pad_y = 12,
        .gap = 4,
        .radius = 10,
        .bg = vt.bg,
        .border = 1.0f,
        .border_color = CUI_COLOR_BORDER,
    });
    cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
        cui_text(ui, "mustafa@terminalflow", .font = CUI_FONT_MONO, .size = 13.0f, .color = vt.palette[2]);
        cui_text(ui, "~/projects/c-terminal", .font = CUI_FONT_MONO, .size = 13.0f, .color = vt.palette[4]);
        cui_text(ui, "$ git status -s", .font = CUI_FONT_MONO, .size = 13.0f, .color = vt.fg);
    }
    cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
        cui_text(ui, " M", .font = CUI_FONT_MONO, .size = 13.0f, .color = vt.palette[3]);
        cui_text(ui, "src/ui/workspace.c", .font = CUI_FONT_MONO, .size = 13.0f, .color = vt.fg);
        cui_box_begin(ui, &(cui_box){
            .pad_x = 4,
            .pad_y = 1,
            .radius = 3,
            .bg = vt.selection,
        });
        cui_text(ui, "selected", .font = CUI_FONT_MONO, .size = 12.0f, .color = vt.fg);
        cui_box_end(ui);
        cui_box_begin(ui, &(cui_box){
            .width = CUI_PX(ta->cursor_shape == TF_CURSOR_BLOCK ? 8.0f : (ta->cursor_shape == TF_CURSOR_UNDERLINE ? 10.0f : ta->cursor_width)),
            .height = CUI_PX(ta->cursor_shape == TF_CURSOR_UNDERLINE ? 2.0f : 14.0f),
            .bg = vt.cursor,
        });
        cui_box_end(ui);
    }
    cui_box_end(ui);

    /* Custom Cursor & Selection Colors */
    bool custom_cursor = ta->cursor_color[0] != '\0';
    cui_color cur_col = rgb_u32(cur_scheme->cursor);
    if (custom_cursor) tf_hex_color_parse(ta->cursor_color, &cur_col);

    setting_row_begin(ui, "Cursor color", compact, true);
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {
        if (cui_checkbox(ui, "Custom##cursor-col", &custom_cursor)) {
            if (!custom_cursor) ta->cursor_color[0] = '\0';
            else tf_hex_color_format(cur_col, false, ta->cursor_color);
            changed = true;
        }
        if (custom_cursor) {
            if (cui_color_picker(ui, "cursor-color-picker", &cur_col)) {
                tf_hex_color_format(cur_col, false, ta->cursor_color);
                changed = true;
            }
        } else {
            cui_text(ui, "Using palette default", .size = 12.0f, .color = CUI_COLOR_TEXT_MUTED);
        }
    }
    cui_box_end(ui);

    bool custom_sel = ta->selection_color[0] != '\0';
    cui_color sel_col = rgb_u32(cur_scheme->selection);
    sel_col.a = (uint8_t)(cur_scheme->selection_alpha * 255.0f + 0.5f);
    if (custom_sel) tf_hex_color_parse(ta->selection_color, &sel_col);

    setting_row_begin(ui, "Selection color", compact, true);
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {
        if (cui_checkbox(ui, "Custom##sel-col", &custom_sel)) {
            if (!custom_sel) ta->selection_color[0] = '\0';
            else tf_hex_color_format(sel_col, true, ta->selection_color);
            changed = true;
        }
        if (custom_sel) {
            if (cui_color_picker(ui, "selection-color-picker", &sel_col)) {
                tf_hex_color_format(sel_col, true, ta->selection_color);
                changed = true;
            }
        } else {
            cui_text(ui, "Using palette default", .size = 12.0f, .color = CUI_COLOR_TEXT_MUTED);
        }
    }
    cui_box_end(ui);

    /* 2-Column Color Scheme Grid (all 12 schemes) */
    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER) {
        cui_text(ui, "Color Schemes", .font = CUI_FONT_MEDIUM, .color = CUI_COLOR_TEXT_SECONDARY);
        cui_spacer(ui);
        if (cui_button(ui, "Reset appearance", .variant = CUI_BUTTON_GHOST,
                       .size = CUI_SIZE_SM, .icon = CUI_ICON_ROTATE_CCW)) {
            tf_terminal_appearance_defaults(ta);
            chrome_set_scheme(chrome, ui, ta->scheme);
            changed = true;
        }
    }

    int scount = 0;
    const tf_color_scheme *schemes = tf_scheme_list(&scount);
    static const int swatch_idx[6] = { 1, 2, 3, 4, 5, 6 };
    for (int row = 0; row < scount; row += 2) {
        cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_STRETCH) {
            for (int col = 0; col < 2; ++col) {
                int idx = row + col;
                if (idx >= scount) break;
                const tf_color_scheme *sc = &schemes[idx];
                bool active = strcmp(cur_scheme->id, sc->id) == 0;
                cui_push_id_int(ui, idx);
                bool clicked = cui_card_begin(ui, &(cui_card_opts){
                    .id = sc->id,
                    .width = CUI_GROW(1),
                    .pad = 10,
                    .gap = 8,
                    .dir = CUI_COLUMN,
                    .hoverable = true,
                    .selected = active,
                    .radius = 8,
                });
                /* Mini terminal preview strip */
                cui_box_begin(ui, &(cui_box){
                    .dir = CUI_ROW,
                    .width = CUI_FILL,
                    .pad_x = 8,
                    .pad_y = 6,
                    .gap = 6,
                    .radius = 6,
                    .align = CUI_ALIGN_CENTER,
                    .bg = rgb_u32(sc->background),
                });
                cui_text(ui, "$", .font = CUI_FONT_MONO, .size = 12.0f, .color = rgb_u32(sc->foreground));
                cui_spacer(ui);
                for (int k = 0; k < 6; ++k) {
                    cui_box_begin(ui, &(cui_box){
                        .width = CUI_PX(10),
                        .height = CUI_PX(10),
                        .radius = 5,
                        .bg = rgb_u32(sc->ansi[swatch_idx[k]]),
                    });
                    cui_box_end(ui);
                }
                cui_box_end(ui);
                cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER) {
                    cui_text(ui, sc->name, .font = CUI_FONT_MEDIUM, .size = 13.0f);
                    cui_spacer(ui);
                    if (active) {
                        cui_badge(ui, "Active", .tone = CUI_TONE_INFO, .size = CUI_SIZE_SM);
                    }
                }
                cui_card_end(ui);
                if (clicked && !active) {
                    chrome_set_scheme(chrome, ui, sc->id);
                    changed = true;
                }
                cui_pop_id(ui);
            }
        }
    }

    /* App Chrome Appearance */
    cui_separator(ui);
    cui_text(ui, "Window Chrome", .font = CUI_FONT_MEDIUM, .color = CUI_COLOR_TEXT_SECONDARY);

    setting_row_begin(ui, "Theme", compact, true);
    int mode = (int)chrome->settings.appearance.theme_mode;
    bool theme_changed = compact
        ? cui_select(ui, "theme-mode", theme_labels, APP_THEME_COUNT, &mode,
                     .icons = chrome_theme_icons, .width = CUI_FILL)
        : cui_segmented(ui, "theme-mode", theme_labels, APP_THEME_COUNT, &mode,
                        .icons = chrome_theme_icons);
    if (theme_changed) {
        chrome_set_theme_mode(chrome, ui, (app_theme_mode)mode);
        changed = true;
    }
    cui_box_end(ui);

    setting_row_begin(ui, "Accent color", compact, true);
    int accent = (int)chrome->settings.appearance.accent;
    if (cui_select(ui, "accent-color", accent_labels, CUI_ACCENT_COUNT, &accent, .width = CUI_FILL)) {
        chrome->settings.appearance.accent = (cui_accent)accent;
        chrome->env_accent_override = false;
        chrome_apply_appearance(chrome, ui);
        changed = true;
    }
    cui_box_end(ui);

    setting_row_begin(ui, "Text scale", compact, true);
    float percent = roundf(chrome->settings.appearance.font_scale * 100.0f);
    if (cui_slider(ui, "##text-scale", &percent,
                   FONT_SCALE_MIN * 100.0f, FONT_SCALE_MAX * 100.0f,
                   .step = 5.0f, .show_value = true, .format = "%.0f%%",
                   .width = CUI_FILL)) {
        chrome->settings.appearance.font_scale = percent / 100.0f;
        chrome_apply_appearance(chrome, ui);
        changed = true;
    }
    cui_box_end(ui);

    if (cui_switch(ui, "Reduce motion", &chrome->settings.appearance.reduced_motion,
                   .description = "Disable UI animations")) {
        chrome->appearance_force_motion = true;
        chrome_apply_appearance(chrome, ui);
        changed = true;
    }

    return changed;
}

static bool draw_quick_commands_section(app_chrome *chrome, cui_ctx *ui) {
    static char new_name[128] = "";
    static char new_cmd[2048] = "";
    static char qc_err[192] = "";
    static char edit_id[37] = "";
    static char edit_name[128] = "";
    static char edit_cmd[2048] = "";

    bool changed = false;

    cui_secondary(ui, "Run saved commands from the Command Palette (Cmd/Ctrl+P). Place $ where the cursor should land.");
    if (qc_err[0]) {
        cui_banner(ui, qc_err, NULL, .tone = CUI_TONE_DANGER);
    }

    /* Add new quick command card */
    cui_box_begin(ui, &(cui_box){
        .dir = CUI_COLUMN,
        .width = CUI_FILL,
        .pad = 12,
        .gap = 8,
        .radius = 8,
        .bg = CUI_COLOR_SURFACE,
        .border = 1.0f,
        .border_color = CUI_COLOR_BORDER,
    });
    cui_input(ui, "qc-new-name", new_name, sizeof new_name,
              .label = "Name", .placeholder = "e.g. Docker logs", .width = CUI_FILL);
    cui_textarea(ui, "qc-new-cmd", new_cmd, sizeof new_cmd,
                 .label = "Command", .placeholder = "docker logs -f $",
                 .width = CUI_FILL, .height = 68.0f);
    cui_row(ui, .width = CUI_FILL) {
        cui_spacer(ui);
        if (cui_button(ui, "Add command", .icon = CUI_ICON_PLUS, .variant = CUI_BUTTON_PRIMARY)) {
            tf_quick_command qc;
            memset(&qc, 0, sizeof qc);
            tf_uuid_v4(qc.id);
            snprintf(qc.name, sizeof qc.name, "%s", new_name);
            snprintf(qc.command, sizeof qc.command, "%s", new_cmd);
            qc_err[0] = '\0';
            if (tf_quick_command_validate(&qc, qc_err, sizeof qc_err)) {
                if (app_settings_upsert_quick_command(&chrome->settings, &qc)) {
                    new_name[0] = '\0';
                    new_cmd[0] = '\0';
                    changed = true;
                }
            }
        }
    }
    cui_box_end(ui);

    if (chrome->settings.quick_command_count == 0) {
        cui_secondary(ui, "No quick commands yet.");
        return changed;
    }

    int delete_idx = -1;
    for (int i = 0; i < chrome->settings.quick_command_count; ++i) {
        tf_quick_command *qc = &chrome->settings.quick_commands[i];
        bool is_editing = (edit_id[0] && strcmp(edit_id, qc->id) == 0);
        cui_push_id_int(ui, i);
        cui_box_begin(ui, &(cui_box){
            .dir = CUI_COLUMN,
            .width = CUI_FILL,
            .pad = 10,
            .gap = 6,
            .radius = 8,
            .bg = CUI_COLOR_SURFACE,
            .border = 1.0f,
            .border_color = CUI_COLOR_BORDER,
        });
        if (is_editing) {
            cui_input(ui, "qc-edit-name", edit_name, sizeof edit_name, .width = CUI_FILL);
            cui_textarea(ui, "qc-edit-cmd", edit_cmd, sizeof edit_cmd,
                         .width = CUI_FILL, .height = 64.0f);
            cui_row(ui, .width = CUI_FILL, .gap = 8) {
                cui_spacer(ui);
                if (cui_button(ui, "Cancel", .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) {
                    edit_id[0] = '\0';
                    qc_err[0] = '\0';
                }
                if (cui_button(ui, "Save", .icon = CUI_ICON_CHECK,
                               .variant = CUI_BUTTON_PRIMARY, .size = CUI_SIZE_SM)) {
                    tf_quick_command updated = *qc;
                    snprintf(updated.name, sizeof updated.name, "%s", edit_name);
                    snprintf(updated.command, sizeof updated.command, "%s", edit_cmd);
                    qc_err[0] = '\0';
                    if (tf_quick_command_validate(&updated, qc_err, sizeof qc_err)) {
                        *qc = updated;
                        edit_id[0] = '\0';
                        changed = true;
                    }
                }
            }
        } else {
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                cui_column(ui, .width = CUI_GROW(1), .gap = 2) {
                    cui_text(ui, qc->name, .font = CUI_FONT_MEDIUM);
                    cui_text(ui, qc->command, .font = CUI_FONT_MONO, .size = 12.0f,
                             .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
                }
                if (cui_icon_button(ui, CUI_ICON_PENCIL, .size = CUI_SIZE_SM, .tooltip = "Edit")) {
                    snprintf(edit_id, sizeof edit_id, "%s", qc->id);
                    snprintf(edit_name, sizeof edit_name, "%s", qc->name);
                    snprintf(edit_cmd, sizeof edit_cmd, "%s", qc->command);
                    qc_err[0] = '\0';
                }
                if (cui_icon_button(ui, CUI_ICON_TRASH_2, .size = CUI_SIZE_SM, .tooltip = "Delete")) {
                    delete_idx = i;
                }
            }
        }
        cui_box_end(ui);
        cui_pop_id(ui);
    }

    if (delete_idx >= 0 && delete_idx < chrome->settings.quick_command_count) {
        char rm_id[37];
        snprintf(rm_id, sizeof rm_id, "%s", chrome->settings.quick_commands[delete_idx].id);
        if (strcmp(edit_id, rm_id) == 0) edit_id[0] = '\0';
        if (app_settings_remove_quick_command(&chrome->settings, rm_id)) changed = true;
    }

    return changed;
}

static bool draw_keybindings_section(app_chrome *chrome, cui_ctx *ui) {
    bool changed = false;
    cui_table_column columns[] = {
        { "Action", CUI_FILL, CUI_TEXT_LEFT, false },
        { "Keys", CUI_PX(240), CUI_TEXT_LEFT, false },
    };
    cui_secondary(ui, "Click a shortcut, then press a key combination. Backspace clears.");
    cui_search(ui, "keybinding-filter", chrome->keybinding_filter,
               sizeof chrome->keybinding_filter,
               .placeholder = "Filter actions or keys...", .width = CUI_FILL);

    bool has_conflict = false;
    int visible = 0;
    for (int i = 0; i < chrome->settings.keybinding_count; ++i) {
        const app_keybinding *kb = &chrome->settings.keybindings[i];
        if (!has_conflict && chrome_keybinding_conflict(chrome, i) != APP_CONFLICT_NONE) {
            has_conflict = true;
        }
        if (app_contains_ignore_case(kb->label, chrome->keybinding_filter) ||
            app_contains_ignore_case(cui_shortcut_label(ui, kb->combo), chrome->keybinding_filter)) {
            ++visible;
        }
    }
    if (has_conflict) {
        cui_alert(ui, "Shortcut conflict",
                  .description = "Duplicate or reserved shortcuts are highlighted below.",
                  .tone = CUI_TONE_WARNING);
    }

    if (visible == 0) {
        cui_secondary(ui, "No shortcuts match your filter.");
        return false;
    }

    cui_table(ui, "keybindings", columns, 2, .striped = true, .compact = true, .height = CUI_FILL) {
        for (int i = 0; i < chrome->settings.keybinding_count; ++i) {
            app_keybinding *kb = &chrome->settings.keybindings[i];
            if (!app_contains_ignore_case(kb->label, chrome->keybinding_filter) &&
                !app_contains_ignore_case(cui_shortcut_label(ui, kb->combo), chrome->keybinding_filter))
                continue;
            int conflict = chrome_keybinding_conflict(chrome, i);
            cui_table_row(ui, false);
            if (conflict == APP_CONFLICT_NONE) {
                cui_table_cell_text(ui, kb->label);
            } else {
                cui_table_cell(ui);
                cui_text(ui, kb->label);
                cui_badge(ui, conflict == APP_CONFLICT_SETTINGS ? "Reserved" : "Conflict",
                          .tone = CUI_TONE_WARNING, .size = CUI_SIZE_SM);
            }
            cui_table_cell(ui);
            cui_theme *theme = cui_theme_get(ui);
            float control_height = theme->control_md;
            theme->control_md = theme->control_sm;
            if (cui_shortcut_recorder(ui, kb->id, &kb->combo, .width = CUI_FILL)) changed = true;
            theme->control_md = control_height;
        }
    }
    return changed;
}

static bool draw_about_section(app_chrome *chrome, cui_ctx *ui) {
    bool changed = false;
    cui_text(ui, APP_NAME, .font = CUI_FONT_MEDIUM);
    cui_secondary(ui, "Version " APP_VERSION);
    if (APP_DESCRIPTION[0]) cui_secondary(ui, APP_DESCRIPTION);

    if (app_updater_configured()) {
        if (chrome->settings_open && !chrome->update_auto_checked) {
            chrome_check_for_updates(chrome, false);
        }
        app_update_snapshot upd;
        chrome_updater_snapshot(chrome, &upd);
        bool can_self_update = app_updater_can_self_update();
        const char *ver_label = upd.latest_tag[0] ? upd.latest_tag : upd.latest_version;

        cui_separator(ui);
        switch (upd.state) {
        case APP_UPDATE_CHECKING:
            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                cui_spinner(ui, 16);
                cui_secondary(ui, "Checking for updates…");
            }
            break;
        case APP_UPDATE_UP_TO_DATE:
            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .wrap = true) {
                cui_badge(ui, "Up to date", .tone = CUI_TONE_SUCCESS, .icon = CUI_ICON_CHECK);
                cui_secondary(ui, "You have the latest version.");
                if (cui_button(ui, "Check Again", .variant = CUI_BUTTON_GHOST,
                               .size = CUI_SIZE_SM, .icon = CUI_ICON_REFRESH_CW)) {
                    chrome_check_for_updates(chrome, false);
                }
            }
            break;
        case APP_UPDATE_AVAILABLE: {
            char title[96];
            snprintf(title, sizeof title, "Update available: %s", ver_label);
            const char *desc = can_self_update
                ? "Download, install, and relaunch to update."
                : "A newer release is available on GitHub.";
            cui_alert(ui, title, .description = desc, .tone = CUI_TONE_INFO);
            break;
        }
        case APP_UPDATE_UPDATING: {
            char label[96];
            snprintf(label, sizeof label, "Updating to %s…", ver_label);
            cui_secondary(ui, label);
            cui_progress(ui, 0.0f, .indeterminate = true, .width = CUI_FILL);
            break;
        }
        case APP_UPDATE_READY_TO_RELAUNCH:
            cui_alert(ui, "Update installed",
                      .description = chrome->update_relaunch_failed
                          ? "Please restart the app to use the updated version."
                          : "Relaunching the updated version…",
                      .tone = CUI_TONE_SUCCESS);
            break;
        case APP_UPDATE_ERROR:
            cui_alert(ui, upd.has_update ? "Update failed" : "Couldn’t check for updates",
                      .description = upd.error[0] ? upd.error : "Please try again later.",
                      .tone = CUI_TONE_DANGER);
            if (!upd.has_update) {
                if (cui_button(ui, "Try Again", .variant = CUI_BUTTON_SECONDARY,
                               .size = CUI_SIZE_SM, .icon = CUI_ICON_REFRESH_CW)) {
                    chrome_check_for_updates(chrome, false);
                }
            }
            break;
        default:
            break;
        }

        if (upd.has_update && upd.state != APP_UPDATE_READY_TO_RELAUNCH) {
            cui_row(ui, .gap = 8, .wrap = true) {
                if (cui_button(ui, "Update",
                               .variant = CUI_BUTTON_PRIMARY,
                               .icon = can_self_update ? CUI_ICON_DOWNLOAD : CUI_ICON_EXTERNAL_LINK,
                               .loading = (upd.state == APP_UPDATE_UPDATING),
                               .tooltip = can_self_update ? "Download, install, and relaunch"
                                                          : "Open release page in browser")) {
                    chrome_start_update(chrome, ui);
                }
                if (can_self_update && upd.release_url[0]) {
                    if (cui_button(ui, "Release Notes",
                                   .variant = CUI_BUTTON_GHOST,
                                   .icon = CUI_ICON_EXTERNAL_LINK,
                                   .disabled = (upd.state == APP_UPDATE_UPDATING))) {
                        if (!cui_app_open_url(upd.release_url))
                            app_chrome_notify(chrome, ui, "Couldn’t open release page.", CUI_TONE_DANGER);
                    }
                }
            }
        }

        if (cui_switch(ui, "Check for updates on startup",
                       &chrome->settings.updates.check_on_startup,
                       .description = "Silently check GitHub Releases at most once a day on launch")) {
            changed = true;
        }
    }

    cui_separator(ui);
    char debug_info[4096];
    chrome_format_debug_info(chrome, ui, debug_info, sizeof debug_info);
    char log_path[4096] = "";
    bool has_log = app_log_copy_path(log_path, sizeof log_path);

    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        cui_text(ui, "Diagnostics", .font = CUI_FONT_MEDIUM);
        cui_spacer(ui);
        if (has_log) {
            if (cui_button(ui, "Open Log", .icon = CUI_ICON_FILE_TEXT,
                           .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) {
                chrome_open_log_file(chrome, ui);
            }
        }
        if (cui_copy_button(ui, "copy-debug-info", debug_info)) {
            app_chrome_notify(chrome, ui, "Debug info copied to clipboard.", CUI_TONE_INFO);
        }
    }
    cui_column(ui, .width = CUI_FILL, .bg = CUI_COLOR_SURFACE_MUTED,
               .radius = 10, .pad_x = 12, .pad_y = 10) {
        cui_text(ui, debug_info, .font = CUI_FONT_MONO, .size = 12, .selectable = true);
    }
    return changed;
}

void chrome_draw_settings_dialog(app_chrome *chrome, cui_ctx *ui) {
    cui_vec2 size = cui_viewport_size(ui);
    bool compact = size.x < 600.0f;
    app_update_snapshot nav_upd;
    chrome_updater_snapshot(chrome, &nav_upd);

    cui_dialog(ui, "Settings", &chrome->settings_open, .width = size.x * 0.9f) {
        /* shortcut: pinned CUI adds 94pt for the header, padding and gap; revisit if its layout changes. */
        cui_column(ui, .height = CUI_PX(fmaxf(0.0f, fminf(size.y * 0.9f, size.y - 48) - 94))) {
            cui_row(ui, .height = CUI_FILL, .gap = 16, .align = CUI_ALIGN_STRETCH) {
                cui_column(ui, .width = CUI_PCT(30), .min_width = 140, .max_width = 190,
                           .height = CUI_FILL) {
                    cui_scroll(ui, .id = "settings-sidebar", .gap = 4) {
                        for (int i = 0; i < SETTINGS_SECTION_COUNT; ++i) {
                            if (i == SETTINGS_SECTION_ABOUT) cui_separator(ui);
                            const char *badge = (i == SETTINGS_SECTION_ABOUT && nav_upd.has_update) ? "New" : NULL;
                            if (cui_nav_item(ui, chrome_section_labels[i], .icon = chrome_section_icons[i],
                                             .badge = badge,
                                             .selected = chrome->settings_section == i,
                                             .group = "settings-sections")) {
                                chrome->settings_section = i;
                            }
                        }
                    }
                }
                cui_separator(ui);
                cui_scroll(ui, .id = "settings-page", .width = CUI_FILL) {
                    cui_column(ui, .height = chrome->settings_section == SETTINGS_SECTION_KEYBINDINGS ? CUI_FILL : CUI_FIT,
                               .gap = 12) {
                        bool changed = false;
                        cui_heading(ui, chrome_section_labels[chrome->settings_section], 4);
                        switch (chrome->settings_section) {
                        case SETTINGS_SECTION_GENERAL:
                            changed = draw_general_section(chrome, ui, compact);
                            break;
                        case SETTINGS_SECTION_APPEARANCE:
                            changed = draw_appearance_section(chrome, ui, compact);
                            break;
                        case SETTINGS_SECTION_QUICK_COMMANDS:
                            changed = draw_quick_commands_section(chrome, ui);
                            break;
                        case SETTINGS_SECTION_KEYBINDINGS:
                            changed = draw_keybindings_section(chrome, ui);
                            break;
                        default:
                            changed = draw_about_section(chrome, ui);
                            break;
                        }
                        if (changed || (chrome->settings_dirty && chrome->settings_section != SETTINGS_SECTION_GENERAL)) {
                            chrome_save_settings(chrome, ui);
                        }
                        if (chrome->settings_save_failed) cui_secondary(ui, "Couldn’t save settings.");
                    }
                }
            }
        }
    }
    if (!chrome->settings_open && chrome->settings_dirty) {
        chrome_save_settings(chrome, ui);
    }
    if (chrome->update_auto_checked &&
        (!chrome->settings_open || chrome->settings_section != SETTINGS_SECTION_ABOUT)) {
        app_update_snapshot upd;
        chrome_updater_snapshot(chrome, &upd);
        if (upd.state == APP_UPDATE_UP_TO_DATE || (upd.state == APP_UPDATE_ERROR && !upd.has_update)) {
            chrome->update_auto_checked = false;
        }
    }
}
