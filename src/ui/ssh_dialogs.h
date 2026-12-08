#ifndef TF_SSH_DIALOGS_H
#define TF_SSH_DIALOGS_H

#include "app_chrome.h"
#include "ssh_icons.h"
#include <cui/cui.h>
#include <stdbool.h>

typedef struct {
    void (*on_connect)(void *user, const char *profile_id);
    void (*on_profiles_changed)(void *user);
} tf_ssh_dialogs_hooks;

typedef struct {
    /* Add / Edit SSH Server modal */
    bool form_open;
    bool editing;
    char edit_id[37];
    char name[128];
    char icon[48];
    char host[256];
    char port_str[16];
    char username[128];
    int auth_mode; /* 0 = TF_AUTH_PRIVATE_KEY, 1 = TF_AUTH_PASSWORD */
    char private_key[512];
    char secret_input[256];
    char existing_secret[512];
    char remote_directory[512];
    char run_command[1024];
    char form_error[256];

    /* Manage SSH Servers modal */
    bool manage_open;
    bool has_deleted;
    tf_ssh_profile deleted_profile;
} tf_ssh_dialogs;

void tf_ssh_dialogs_init(tf_ssh_dialogs *d);
bool tf_ssh_dialogs_is_open(const tf_ssh_dialogs *d);

void tf_ssh_dialogs_open_add(tf_ssh_dialogs *d);
void tf_ssh_dialogs_open_edit(tf_ssh_dialogs *d, const app_settings *settings, const char *profile_id);
void tf_ssh_dialogs_open_manage(tf_ssh_dialogs *d);

void tf_ssh_dialogs_draw(tf_ssh_dialogs *d, cui_ctx *ui, app_chrome *chrome,
                         tf_ssh_icon_cache *icons, const tf_ssh_dialogs_hooks *hooks, void *user);

#endif /* TF_SSH_DIALOGS_H */
