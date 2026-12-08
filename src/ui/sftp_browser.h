#ifndef TF_SFTP_BROWSER_H
#define TF_SFTP_BROWSER_H

#include "settings.h"
#include "sftp_client.h"
#include "ssh_icons.h"
#include <cui/cui.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct tf_sftp_browser tf_sftp_browser;

typedef struct {
    void (*on_edit_remote)(void *user, const tf_ssh_profile *profile, tf_sftp_conn *conn, const char *remote_path);
    void (*on_closed)(void *user);
} tf_sftp_browser_hooks;

tf_sftp_browser *tf_sftp_browser_create(const tf_ssh_profile *profile);
void tf_sftp_browser_destroy(tf_sftp_browser *b);
void tf_sftp_browser_configure(tf_sftp_browser *b, const tf_ssh_profile *profile);
tf_sftp_conn *tf_sftp_browser_conn(tf_sftp_browser *b);

bool tf_sftp_browser_is_open(const tf_sftp_browser *b);
void tf_sftp_browser_toggle(tf_sftp_browser *b, const char *initial_dir);
void tf_sftp_browser_close(tf_sftp_browser *b);

/* Poll background job completion & draw the SFTP side panel inside the current container. */
void tf_sftp_browser_draw(tf_sftp_browser *b, cui_ctx *ui, tf_ssh_icon_cache *icons,
                          const tf_sftp_browser_hooks *hooks, void *hook_user);

#endif /* TF_SFTP_BROWSER_H */
