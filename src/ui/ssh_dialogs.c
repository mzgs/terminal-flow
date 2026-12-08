#include "ssh_dialogs.h"
#include "aead_gcm.h"
#include "platform.h"
#include "appearance.h"
#include <cui/cui_app.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void trim_inplace(char *s) {
    if (!s) return;
    size_t len = strlen(s);
    size_t start = 0;
    while (start < len && isspace((unsigned char)s[start])) start++;
    size_t end = len;
    while (end > start && isspace((unsigned char)s[end - 1])) end--;
    if (start > 0 && end > start) memmove(s, s + start, end - start);
    s[end - start] = '\0';
}

void tf_ssh_dialogs_init(tf_ssh_dialogs *d) {
    if (!d) return;
    memset(d, 0, sizeof *d);
}

bool tf_ssh_dialogs_is_open(const tf_ssh_dialogs *d) {
    return d && (d->form_open || d->manage_open);
}

void tf_ssh_dialogs_open_add(tf_ssh_dialogs *d) {
    if (!d) return;
    d->form_open = true;
    d->editing = false;
    d->edit_id[0] = '\0';
    d->name[0] = '\0';
    snprintf(d->icon, sizeof d->icon, "%s", TF_DEFAULT_SSH_ICON);
    d->host[0] = '\0';
    snprintf(d->port_str, sizeof d->port_str, "22");
    d->username[0] = '\0';
    d->auth_mode = (int)TF_AUTH_PRIVATE_KEY;
    d->private_key[0] = '\0';
    d->secret_input[0] = '\0';
    d->existing_secret[0] = '\0';
    d->remote_directory[0] = '\0';
    d->run_command[0] = '\0';
    d->form_error[0] = '\0';
}

void tf_ssh_dialogs_open_edit(tf_ssh_dialogs *d, const app_settings *settings, const char *profile_id) {
    if (!d || !settings || !profile_id) return;
    int idx = app_settings_find_ssh(settings, profile_id);
    if (idx < 0) return;
    const tf_ssh_profile *p = &settings->ssh_servers[idx];
    d->form_open = true;
    d->editing = true;
    snprintf(d->edit_id, sizeof d->edit_id, "%s", p->id);
    snprintf(d->name, sizeof d->name, "%s", p->name);
    snprintf(d->icon, sizeof d->icon, "%s", tf_ssh_icon_normalize(p->icon));
    snprintf(d->host, sizeof d->host, "%s", p->host);
    snprintf(d->port_str, sizeof d->port_str, "%u", (unsigned)(p->port ? p->port : 22));
    snprintf(d->username, sizeof d->username, "%s", p->username);
    d->auth_mode = (int)p->authentication;
    snprintf(d->private_key, sizeof d->private_key, "%s", p->private_key);
    d->secret_input[0] = '\0';
    snprintf(d->existing_secret, sizeof d->existing_secret, "%s", p->secret);
    snprintf(d->remote_directory, sizeof d->remote_directory, "%s", p->remote_directory);
    snprintf(d->run_command, sizeof d->run_command, "%s", p->run_command);
    d->form_error[0] = '\0';
}

void tf_ssh_dialogs_open_manage(tf_ssh_dialogs *d) {
    if (!d) return;
    d->manage_open = true;
    d->has_deleted = false;
}

static bool submit_ssh_form(tf_ssh_dialogs *d, cui_ctx *ui, app_chrome *chrome,
                            const tf_ssh_dialogs_hooks *hooks, void *user) {
    d->form_error[0] = '\0';

    tf_ssh_profile p;
    tf_ssh_profile_defaults(&p);
    if (d->editing && d->edit_id[0]) {
        snprintf(p.id, sizeof p.id, "%s", d->edit_id);
    } else if (!tf_uuid_v4(p.id)) {
        snprintf(d->form_error, sizeof d->form_error, "Couldn’t generate profile ID.");
        return false;
    }

    snprintf(p.name, sizeof p.name, "%s", d->name);
    trim_inplace(p.name);
    snprintf(p.icon, sizeof p.icon, "%s", tf_ssh_icon_normalize(d->icon));
    snprintf(p.host, sizeof p.host, "%s", d->host);
    trim_inplace(p.host);
    snprintf(p.username, sizeof p.username, "%s", d->username);
    trim_inplace(p.username);

    char port_buf[16];
    snprintf(port_buf, sizeof port_buf, "%s", d->port_str);
    trim_inplace(port_buf);
    if (!port_buf[0]) {
        p.port = 22;
    } else {
        char *end = NULL;
        long v = strtol(port_buf, &end, 10);
        if (!end || *end != '\0' || v < 1 || v > 65535) {
            snprintf(d->form_error, sizeof d->form_error, "Port must be between 1 and 65535.");
            return false;
        }
        p.port = (uint16_t)v;
    }

    p.authentication = (d->auth_mode == 1) ? TF_AUTH_PASSWORD : TF_AUTH_PRIVATE_KEY;
    if (p.authentication == TF_AUTH_PRIVATE_KEY) {
        snprintf(p.private_key, sizeof p.private_key, "%s", d->private_key);
        trim_inplace(p.private_key);
    } else {
        p.private_key[0] = '\0';
    }
    snprintf(p.remote_directory, sizeof p.remote_directory, "%s", d->remote_directory);
    trim_inplace(p.remote_directory);
    snprintf(p.run_command, sizeof p.run_command, "%s", d->run_command);

    if (d->secret_input[0]) {
        if (!tf_secret_encrypt(p.id, d->secret_input, p.secret, sizeof p.secret)) {
            snprintf(d->form_error, sizeof d->form_error, "Couldn’t encrypt secret.");
            return false;
        }
    } else if (d->existing_secret[0]) {
        snprintf(p.secret, sizeof p.secret, "%s", d->existing_secret);
    }

    if (!tf_ssh_profile_validate(&p, d->form_error, sizeof d->form_error)) {
        return false;
    }
    if (!app_settings_upsert_ssh(&chrome->settings, &p)) {
        snprintf(d->form_error, sizeof d->form_error, "Out of memory saving SSH server.");
        return false;
    }
    app_chrome_save_settings(chrome, ui);
    if (hooks && hooks->on_profiles_changed) hooks->on_profiles_changed(user);
    memset(d->secret_input, 0, sizeof d->secret_input);
    d->form_open = false;
    return true;
}

static void draw_ssh_form_dialog(tf_ssh_dialogs *d, cui_ctx *ui, app_chrome *chrome,
                                 tf_ssh_icon_cache *icons, const tf_ssh_dialogs_hooks *hooks, void *user) {
    if (!d->form_open) return;

    const char *title = d->editing ? "Edit SSH server" : "Add SSH server";
    static const char *const auth_labels[2] = { "Private key", "Password" };
    cui_vec2 vp = cui_viewport_size(ui);
    float body_h = vp.y > 260.0f ? vp.y - 200.0f : 320.0f;
    if (body_h > 460.0f) body_h = 460.0f;

    cui_dialog(ui, title, &d->form_open, .width = 560.0f) {
        if (d->form_error[0]) {
            cui_banner(ui, d->form_error, NULL, .tone = CUI_TONE_DANGER);
        }

        cui_scroll_begin(ui, &(cui_scroll_opts){
            .id = "ssh-form-scroll",
            .width = CUI_FILL,
            .height = CUI_PX(body_h),
            .gap = 10,
        });

        /* Icon + Name row */
        cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_END) {
            cui_column(ui, .gap = 4) {
                cui_text(ui, "Icon", .size = 12.0f, .color = CUI_COLOR_TEXT_SECONDARY);
                cui_texture cur_tex = icons ? tf_ssh_icon_texture(icons, ui, d->icon) : 0;
                cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                    if (cur_tex) {
                        cui_image(ui, cur_tex, .width = CUI_PX(20), .height = CUI_PX(20));
                    }
                    if (cui_button(ui, d->icon, .variant = CUI_BUTTON_SECONDARY,
                                   .size = CUI_SIZE_SM, .icon = CUI_ICON_CHEVRON_DOWN)) {
                        cui_popover_toggle(ui, "ssh-icon-picker");
                    }
                }
                bool close_icon_picker = false;
                if (cui_popover_begin(ui, "ssh-icon-picker", &(cui_popover_opts){
                        .placement = CUI_PLACE_BOTTOM_START,
                        .width = 340.0f,
                    })) {
                    int icount = 0;
                    const char *const *ilist = tf_ssh_icon_list(&icount);
                    cui_scroll_begin(ui, &(cui_scroll_opts){
                        .id = "ssh-icon-grid",
                        .width = CUI_FILL,
                        .height = CUI_PX(220),
                    });
                    cui_row(ui, .width = CUI_FILL, .gap = 6, .wrap = true) {
                        for (int i = 0; i < icount; ++i) {
                            const char *id = ilist[i];
                            bool sel = strcmp(d->icon, id) == 0;
                            cui_push_id_int(ui, i);
                            cui_texture tex = icons ? tf_ssh_icon_texture(icons, ui, id) : 0;
                            cui_box_begin(ui, &(cui_box){
                                .dir = CUI_ROW,
                                .pad_x = 6,
                                .pad_y = 4,
                                .gap = 5,
                                .radius = 6,
                                .align = CUI_ALIGN_CENTER,
                                .bg = sel ? CUI_COLOR_ACCENT_SUBTLE : CUI_COLOR_SURFACE,
                                .border = 1.0f,
                                .border_color = sel ? CUI_COLOR_ACCENT : CUI_COLOR_BORDER,
                            });
                            if (tex) cui_image(ui, tex, .width = CUI_PX(16), .height = CUI_PX(16));
                            if (cui_button(ui, id, .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) {
                                snprintf(d->icon, sizeof d->icon, "%s", id);
                                close_icon_picker = true;
                            }
                            cui_box_end(ui);
                            cui_pop_id(ui);
                        }
                    }
                    cui_scroll_end(ui);
                    cui_popover_end(ui);
                }
                if (close_icon_picker) cui_popover_close(ui, "ssh-icon-picker");
            }

            cui_column(ui, .width = CUI_GROW(1), .gap = 4) {
                cui_input(ui, "ssh-name", d->name, sizeof d->name,
                          .label = "Name", .placeholder = "Production API", .width = CUI_FILL);
            }
        }

        /* Host + Port */
        cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_END) {
            cui_column(ui, .width = CUI_GROW(1)) {
                cui_input(ui, "ssh-host", d->host, sizeof d->host,
                          .label = "Host", .placeholder = "server.example.com", .width = CUI_FILL);
            }
            cui_column(ui, .width = CUI_PX(96)) {
                cui_input(ui, "ssh-port", d->port_str, sizeof d->port_str,
                          .label = "Port", .placeholder = "22", .width = CUI_FILL);
            }
        }

        /* Username */
        cui_input(ui, "ssh-user", d->username, sizeof d->username,
                  .label = "Username", .placeholder = "ubuntu", .width = CUI_FILL);

        /* Authentication */
        cui_column(ui, .width = CUI_FILL, .gap = 6) {
            cui_text(ui, "Authentication", .size = 12.0f, .color = CUI_COLOR_TEXT_SECONDARY);
            int prev_auth = d->auth_mode;
            if (cui_segmented(ui, "ssh-auth", auth_labels, 2, &d->auth_mode)) {
                if (d->auth_mode != prev_auth) {
                    /* Switching auth method clears any saved secret. */
                    d->existing_secret[0] = '\0';
                    memset(d->secret_input, 0, sizeof d->secret_input);
                }
            }
        }

        if (d->auth_mode == (int)TF_AUTH_PRIVATE_KEY) {
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_END) {
                cui_column(ui, .width = CUI_GROW(1)) {
                    cui_input(ui, "ssh-key", d->private_key, sizeof d->private_key,
                              .label = "Private key (optional)", .placeholder = "~/.ssh/id_ed25519",
                              .width = CUI_FILL);
                }
                if (cui_button(ui, "Browse…", .variant = CUI_BUTTON_SECONDARY)) {
                    char picked[512];
                    bool native = false;
                    bool ok = app_native_file_dialog(APP_FILE_OPEN, "Choose SSH Private Key",
                                                     NULL, NULL, NULL, picked, sizeof picked, &native);
                    if (native) {
                        cui_input_focus(ui, false);
                        cui_input_focus(ui, true);
                        cui_input_mouse_leave(ui);
                        cui_request_redraw(ui);
                    } else {
                        ok = cui_app_file_dialog(NULL, &(cui_file_dialog_opts){
                            .kind = CUI_FILE_OPEN,
                            .title = "Choose SSH Private Key",
                        }, picked, sizeof picked);
                    }
                    if (ok) snprintf(d->private_key, sizeof d->private_key, "%s", picked);
                }
            }
            cui_input(ui, "ssh-passphrase", d->secret_input, sizeof d->secret_input,
                      .label = "Key passphrase (optional)",
                      .placeholder = d->existing_secret[0] ? "Saved — leave blank to keep" : "Optional passphrase",
                      .password = true, .width = CUI_FILL);
        } else {
            cui_input(ui, "ssh-password", d->secret_input, sizeof d->secret_input,
                      .label = "Password",
                      .placeholder = d->existing_secret[0] ? "Saved — leave blank to keep" : "Enter SSH password",
                      .password = true, .width = CUI_FILL);
        }

        cui_input(ui, "ssh-rdir", d->remote_directory, sizeof d->remote_directory,
                  .label = "Remote directory (optional)", .placeholder = "/var/www/app", .width = CUI_FILL);

        cui_textarea(ui, "ssh-runcmd", d->run_command, sizeof d->run_command,
                     .label = "Run command after connect (optional)",
                     .placeholder = "tmux attach || tmux", .width = CUI_FILL, .height = 68.0f);

        cui_scroll_end(ui);

        cui_dialog_footer(ui) {
            if (cui_button(ui, "Cancel", .variant = CUI_BUTTON_GHOST)) {
                memset(d->secret_input, 0, sizeof d->secret_input);
                d->form_open = false;
            }
            if (cui_button(ui, d->editing ? "Save changes" : "Add server",
                           .variant = CUI_BUTTON_PRIMARY)) {
                submit_ssh_form(d, ui, chrome, hooks, user);
            }
        }
    }
}

static void draw_manage_servers_dialog(tf_ssh_dialogs *d, cui_ctx *ui, app_chrome *chrome,
                                       tf_ssh_icon_cache *icons, const tf_ssh_dialogs_hooks *hooks, void *user) {
    if (!d->manage_open) return;

    char connect_id[37] = {0};
    char edit_id[37] = {0};
    int delete_idx = -1;
    bool open_add = false;

    cui_dialog(ui, "SSH Servers", &d->manage_open, .width = 620.0f) {
        if (d->has_deleted) {
            cui_box_begin(ui, &(cui_box){
                .dir = CUI_ROW,
                .width = CUI_FILL,
                .pad_x = 12,
                .pad_y = 8,
                .gap = 10,
                .radius = 8,
                .align = CUI_ALIGN_CENTER,
                .bg = CUI_COLOR_SURFACE_RAISED,
                .border = 1.0f,
                .border_color = CUI_COLOR_BORDER,
            });
            char msg[180];
            snprintf(msg, sizeof msg, "Deleted %s", d->deleted_profile.name);
            cui_text(ui, msg, .width = CUI_GROW(1));
            if (cui_button(ui, "Undo", .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM)) {
                if (app_settings_upsert_ssh(&chrome->settings, &d->deleted_profile)) {
                    app_chrome_save_settings(chrome, ui);
                    if (hooks && hooks->on_profiles_changed) hooks->on_profiles_changed(user);
                }
                d->has_deleted = false;
            }
            cui_box_end(ui);
        }

        if (chrome->settings.ssh_server_count == 0) {
            cui_secondary(ui, "No SSH servers saved yet. Add one to connect in a single click.");
        } else {
            cui_scroll_begin(ui, &(cui_scroll_opts){
                .id = "ssh-manage-list",
                .width = CUI_FILL,
                .height = CUI_PX(340),
                .gap = 6,
            });
            for (int i = 0; i < chrome->settings.ssh_server_count; ++i) {
                const tf_ssh_profile *p = &chrome->settings.ssh_servers[i];
                cui_push_id_int(ui, i);
                cui_box_begin(ui, &(cui_box){
                    .dir = CUI_ROW,
                    .width = CUI_FILL,
                    .pad_x = 12,
                    .pad_y = 8,
                    .gap = 10,
                    .radius = 8,
                    .align = CUI_ALIGN_CENTER,
                    .bg = CUI_COLOR_SURFACE,
                    .border = 1.0f,
                    .border_color = CUI_COLOR_BORDER,
                });
                cui_texture tex = icons ? tf_ssh_icon_texture(icons, ui, p->icon) : 0;
                if (tex) cui_image(ui, tex, .width = CUI_PX(22), .height = CUI_PX(22));
                cui_column(ui, .width = CUI_GROW(1), .gap = 2) {
                    cui_text(ui, p->name, .font = CUI_FONT_MEDIUM, .nowrap = true);
                    char sub[320];
                    snprintf(sub, sizeof sub, "%s@%s:%u", p->username, p->host, (unsigned)(p->port ? p->port : 22));
                    cui_text(ui, sub, .size = 12.0f, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
                }
                if (cui_button(ui, "Connect", .variant = CUI_BUTTON_PRIMARY, .size = CUI_SIZE_SM)) {
                    snprintf(connect_id, sizeof connect_id, "%s", p->id);
                }
                if (cui_icon_button(ui, CUI_ICON_PENCIL, .size = CUI_SIZE_SM, .tooltip = "Edit server")) {
                    snprintf(edit_id, sizeof edit_id, "%s", p->id);
                }
                if (cui_icon_button(ui, CUI_ICON_TRASH_2, .size = CUI_SIZE_SM, .tooltip = "Delete server")) {
                    delete_idx = i;
                }
                cui_box_end(ui);
                cui_pop_id(ui);
            }
            cui_scroll_end(ui);
        }

        cui_dialog_footer(ui) {
            if (cui_button(ui, "Add server…", .icon = CUI_ICON_PLUS, .variant = CUI_BUTTON_SECONDARY)) {
                open_add = true;
            }
            cui_spacer(ui);
            if (cui_button(ui, "Done", .variant = CUI_BUTTON_PRIMARY)) {
                d->manage_open = false;
            }
        }
    }

    if (delete_idx >= 0 && delete_idx < chrome->settings.ssh_server_count) {
        d->deleted_profile = chrome->settings.ssh_servers[delete_idx];
        d->has_deleted = true;
        if (app_settings_remove_ssh(&chrome->settings, d->deleted_profile.id)) {
            app_chrome_save_settings(chrome, ui);
            if (hooks && hooks->on_profiles_changed) hooks->on_profiles_changed(user);
        }
    }
    if (connect_id[0]) {
        d->manage_open = false;
        if (hooks && hooks->on_connect) hooks->on_connect(user, connect_id);
    } else if (edit_id[0]) {
        tf_ssh_dialogs_open_edit(d, &chrome->settings, edit_id);
    } else if (open_add) {
        tf_ssh_dialogs_open_add(d);
    }
}

void tf_ssh_dialogs_draw(tf_ssh_dialogs *d, cui_ctx *ui, app_chrome *chrome,
                         tf_ssh_icon_cache *icons, const tf_ssh_dialogs_hooks *hooks, void *user) {
    if (!d || !ui || !chrome) return;
    /* Draw manage dialog first; if Add/Edit is opened on top, draw form dialog on top. */
    if (!d->form_open) {
        draw_manage_servers_dialog(d, ui, chrome, icons, hooks, user);
    }
    draw_ssh_form_dialog(d, ui, chrome, icons, hooks, user);
}
