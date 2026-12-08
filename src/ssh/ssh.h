#ifndef TF_SSH_H
#define TF_SSH_H

#include "settings.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Call at the very start of main(). If invoked in SSH_ASKPASS mode
 * (LOCAL_TERMINAL_ASKPASS=1), handles the prompt and returns true with *exit_code set. */
bool tf_ssh_askpass_main(int argc, char **argv, int *exit_code);

/* Built argv & env vectors for spawning `ssh` (interactive PTY or `-T -s ... sftp`). */
typedef struct {
    char **argv;
    int argc;
    char **env;
    int envc;
} tf_ssh_command;

void tf_ssh_command_free(tf_ssh_command *cmd);

/* Build POSIX `sh -c '...'` remote bootstrap installing bash/zsh OSC 7 hooks + optional cd & run_command. */
bool tf_ssh_build_remote_bootstrap(const char *remote_dir, const char *run_command,
                                   char *out, size_t out_cap);

/* Build full `ssh` argv & env for either an interactive session (is_sftp=false) or SFTP subsystem (is_sftp=true). */
bool tf_ssh_build_command(const tf_ssh_profile *profile, bool is_sftp,
                          const char *override_dir, tf_ssh_command *out,
                          char *err, size_t err_cap);

/* Detects OpenSSH "HOST IDENTIFICATION HAS CHANGED" warnings before the first OSC 7. */
typedef struct {
    char tail[8192];
    size_t tail_len;
    bool saw_osc7;
    bool triggered;
    bool pending;
} tf_host_key_recovery;

void tf_host_key_recovery_init(tf_host_key_recovery *r);
void tf_host_key_recovery_observe(tf_host_key_recovery *r, const char *bytes, size_t len);
bool tf_host_key_recovery_take_pending(tf_host_key_recovery *r);

/* Runs `ssh-keygen -R <host|[host]:port> -f ~/.ssh/known_hosts`. */
bool tf_ssh_remove_known_host(const char *host, uint16_t port, char *err, size_t err_cap);

#endif /* TF_SSH_H */
