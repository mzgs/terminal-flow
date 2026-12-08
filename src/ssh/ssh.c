#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "ssh.h"
#include "aead_gcm.h"
#include "platform.h"
#include "selection_actions.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <sys/wait.h>
#  include <unistd.h>
#endif

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap > 0) snprintf(err, cap, "%s", msg ? msg : "");
}

static bool contains_ci(const char *hay, size_t hay_len, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0 || hay_len < nlen) return false;
    for (size_t i = 0; i + nlen <= hay_len; ++i) {
        size_t j = 0;
        while (j < nlen && tolower((unsigned char)hay[i + j]) == tolower((unsigned char)needle[j])) j++;
        if (j == nlen) return true;
    }
    return false;
}

bool tf_ssh_askpass_main(int argc, char **argv, int *exit_code) {
    const char *flag = getenv("LOCAL_TERMINAL_ASKPASS");
    if (!flag || strcmp(flag, "1") != 0) return false;

    const char *prompt = (argc > 1 && argv[1]) ? argv[1] : "";
    size_t plen = strlen(prompt);
    const char *secret = getenv("LOCAL_TERMINAL_SSH_SECRET");
    if (secret && secret[0] &&
        (contains_ci(prompt, plen, "password") || contains_ci(prompt, plen, "passphrase"))) {
        fputs(secret, stdout);
        fputc('\n', stdout);
        fflush(stdout);
        if (exit_code) *exit_code = 0;
    } else {
        if (exit_code) *exit_code = 1;
    }
    return true;
}

static char *dup_cstr(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static bool push_str(char ***arr, int *count, const char *s) {
    char *copy = dup_cstr(s);
    if (!copy) return false;
    char **na = (char **)realloc(*arr, (size_t)(*count + 2) * sizeof(char *));
    if (!na) {
        free(copy);
        return false;
    }
    *arr = na;
    (*arr)[(*count)++] = copy;
    (*arr)[*count] = NULL;
    return true;
}

void tf_ssh_command_free(tf_ssh_command *cmd) {
    if (!cmd) return;
    if (cmd->argv) {
        for (int i = 0; i < cmd->argc; ++i) free(cmd->argv[i]);
        free(cmd->argv);
    }
    if (cmd->env) {
        for (int i = 0; i < cmd->envc; ++i) {
            if (cmd->env[i]) memset(cmd->env[i], 0, strlen(cmd->env[i]));
            free(cmd->env[i]);
        }
        free(cmd->env);
    }
    memset(cmd, 0, sizeof *cmd);
}

bool tf_ssh_build_remote_bootstrap(const char *remote_dir, const char *run_command,
                                   char *out, size_t out_cap) {
    if (!out || out_cap < 256) return false;
    char script[6144];
    size_t used = 0;

    int n = snprintf(script + used, sizeof(script) - used,
        "shell_path=${SHELL:-/bin/sh}\n");
    if (n <= 0 || (size_t)n >= sizeof(script) - used) return false;
    used += (size_t)n;

    if (remote_dir && remote_dir[0]) {
        char qdir[1024];
        if (!tf_shell_quote_posix(remote_dir, qdir, sizeof qdir)) return false;
        n = snprintf(script + used, sizeof(script) - used,
                     "cd -- %s 2>/dev/null || :\n", qdir);
        if (n <= 0 || (size_t)n >= sizeof(script) - used) return false;
        used += (size_t)n;
    }

    n = snprintf(script + used, sizeof(script) - used,
        "emit_cwd() {\n"
        "  p=$(printf '%%s' \"$PWD\" | sed 's/%%/%%25/g; s/#/%%23/g; s/?/%%3F/g; s/ /%%20/g')\n"
        "  printf '\\033]7;file://localhost%%s\\007' \"$p\"\n"
        "}\n");
    if (n <= 0 || (size_t)n >= sizeof(script) - used) return false;
    used += (size_t)n;

    if (run_command && run_command[0]) {
        char qcmd[2400];
        if (!tf_shell_quote_posix(run_command, qcmd, sizeof qcmd)) return false;
        n = snprintf(script + used, sizeof(script) - used,
                     "emit_cwd\neval %s\n", qcmd);
        if (n <= 0 || (size_t)n >= sizeof(script) - used) return false;
        used += (size_t)n;
    }

    n = snprintf(script + used, sizeof(script) - used,
        "shell_name=${shell_path##*/}\n"
        "if [ \"$shell_name\" = bash ]; then\n"
        "  export PROMPT_COMMAND='printf \"\\033]7;file://localhost%%s\\007\" \"$(printf \"%%s\" \"$PWD\" | sed \"s/%%/%%25/g; s/#/%%23/g; s/?/%%3F/g; s/ /%%20/g\")\"'${PROMPT_COMMAND:+\";$PROMPT_COMMAND\"}\n"
        "  emit_cwd\n"
        "  exec \"$shell_path\" -il\n"
        "elif [ \"$shell_name\" = zsh ]; then\n"
        "  zd=$(mktemp -d \"${TMPDIR:-/tmp}/terminalflow-zsh.XXXXXX\" 2>/dev/null || true)\n"
        "  if [ -n \"$zd\" ]; then\n"
        "    for f in .zshenv .zprofile .zshrc .zlogin; do\n"
        "      printf '[ -f \"$HOME/%%s\" ] && source \"$HOME/%%s\"\\n' \"$f\" \"$f\" > \"$zd/$f\"\n"
        "    done\n"
        "    cat <<'TFZSH' >> \"$zd/.zshrc\"\n"
        "_tf_osc7() { local p; p=$(printf '%%s' \"$PWD\" | sed 's/%%/%%25/g; s/#/%%23/g; s/?/%%3F/g; s/ /%%20/g'); printf '\\033]7;file://localhost%%s\\007' \"$p\"; }\n"
        "autoload -Uz add-zsh-hook && add-zsh-hook precmd _tf_osc7\n"
        "TFZSH\n"
        "    printf 'rm -rf -- \"$ZDOTDIR\"\\n' > \"$zd/.zlogout\"\n"
        "    emit_cwd\n"
        "    exec env ZDOTDIR=\"$zd\" \"$shell_path\" -il\n"
        "  fi\n"
        "fi\n"
        "emit_cwd\n"
        "exec \"$shell_path\" -il\n");
    if (n <= 0 || (size_t)n >= sizeof(script) - used) return false;

    char qscript[7000];
    if (!tf_shell_quote_posix(script, qscript, sizeof qscript)) return false;
    int total = snprintf(out, out_cap, "sh -c %s", qscript);
    return total > 0 && (size_t)total < out_cap;
}

bool tf_ssh_build_command(const tf_ssh_profile *profile, bool is_sftp,
                          const char *override_dir, tf_ssh_command *out,
                          char *err, size_t err_cap) {
    if (!profile || !out) return false;
    memset(out, 0, sizeof *out);
    if (!tf_ssh_profile_validate(profile, err, err_cap)) return false;

    char secret_plain[512] = {0};
    bool has_secret = false;
    if (profile->secret[0]) {
        if (!tf_secret_decrypt(profile->id, profile->secret, secret_plain, sizeof secret_plain)) {
            set_err(err, err_cap, "Couldn’t decrypt saved SSH password");
            return false;
        }
        has_secret = secret_plain[0] != '\0';
    }
    if (profile->authentication == TF_AUTH_PASSWORD && !has_secret) {
        set_err(err, err_cap, "SSH password is required for password authentication");
        return false;
    }

    char key_path[1024] = {0};
    if (profile->authentication == TF_AUTH_PRIVATE_KEY && profile->private_key[0]) {
        if (!app_expand_tilde(profile->private_key, key_path, sizeof key_path) ||
            !app_is_regular_file(key_path)) {
            set_err(err, err_cap, "SSH private key file does not exist");
            memset(secret_plain, 0, sizeof secret_plain);
            return false;
        }
    }

    bool ok = push_str(&out->argv, &out->argc, "ssh") &&
              push_str(&out->argv, &out->argc, is_sftp ? "-T" : "-tt");
    if (is_sftp) ok = ok && push_str(&out->argv, &out->argc, "-s");

    /* Common OpenSSH flags matching Rust ssh.rs */
    ok = ok &&
         push_str(&out->argv, &out->argc, "-o") && push_str(&out->argv, &out->argc, "StrictHostKeyChecking=accept-new") &&
         push_str(&out->argv, &out->argc, "-o") && push_str(&out->argv, &out->argc, "ConnectTimeout=10") &&
         push_str(&out->argv, &out->argc, "-o") && push_str(&out->argv, &out->argc, "ServerAliveInterval=5") &&
         push_str(&out->argv, &out->argc, "-o") && push_str(&out->argv, &out->argc, "ServerAliveCountMax=2") &&
         push_str(&out->argv, &out->argc, "-o") && push_str(&out->argv, &out->argc, "NumberOfPasswordPrompts=1");

    if (profile->authentication == TF_AUTH_PASSWORD) {
        ok = ok &&
             push_str(&out->argv, &out->argc, "-o") && push_str(&out->argv, &out->argc, "PreferredAuthentications=password,keyboard-interactive") &&
             push_str(&out->argv, &out->argc, "-o") && push_str(&out->argv, &out->argc, "PubkeyAuthentication=no");
    } else if (key_path[0]) {
        ok = ok &&
             push_str(&out->argv, &out->argc, "-i") && push_str(&out->argv, &out->argc, key_path) &&
             push_str(&out->argv, &out->argc, "-o") && push_str(&out->argv, &out->argc, "IdentitiesOnly=yes");
    }

    if (has_secret) {
        char exe[4096];
        if (!app_executable_path(exe, sizeof exe)) {
            set_err(err, err_cap, "Couldn’t resolve executable path for SSH_ASKPASS");
            memset(secret_plain, 0, sizeof secret_plain);
            tf_ssh_command_free(out);
            return false;
        }
        char env_askpass[4200], env_secret[600];
        snprintf(env_askpass, sizeof env_askpass, "SSH_ASKPASS=%s", exe);
        snprintf(env_secret, sizeof env_secret, "LOCAL_TERMINAL_SSH_SECRET=%s", secret_plain);
        ok = ok &&
             push_str(&out->env, &out->envc, env_askpass) &&
             push_str(&out->env, &out->envc, "SSH_ASKPASS_REQUIRE=force") &&
             push_str(&out->env, &out->envc, "DISPLAY=terminal:0") &&
             push_str(&out->env, &out->envc, "LOCAL_TERMINAL_ASKPASS=1") &&
             push_str(&out->env, &out->envc, env_secret);
        memset(env_secret, 0, sizeof env_secret);
    } else {
        ok = ok &&
             push_str(&out->argv, &out->argc, "-o") && push_str(&out->argv, &out->argc, "BatchMode=yes");
    }
    memset(secret_plain, 0, sizeof secret_plain);

    char port_str[16];
    snprintf(port_str, sizeof port_str, "%u", (unsigned)profile->port);
    ok = ok &&
         push_str(&out->argv, &out->argc, "-p") && push_str(&out->argv, &out->argc, port_str) &&
         push_str(&out->argv, &out->argc, "-l") && push_str(&out->argv, &out->argc, profile->username) &&
         push_str(&out->argv, &out->argc, "--") && push_str(&out->argv, &out->argc, profile->host);

    if (is_sftp) {
        ok = ok && push_str(&out->argv, &out->argc, "sftp");
    } else {
        const char *rdir = (override_dir && override_dir[0]) ? override_dir : profile->remote_directory;
        char bootstrap[8192];
        if (!tf_ssh_build_remote_bootstrap(rdir, profile->run_command, bootstrap, sizeof bootstrap)) {
            set_err(err, err_cap, "Remote SSH startup command is too long");
            tf_ssh_command_free(out);
            return false;
        }
        ok = ok && push_str(&out->argv, &out->argc, bootstrap);
    }

    if (!ok) {
        set_err(err, err_cap, "Out of memory building SSH command");
        tf_ssh_command_free(out);
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------------ */
/* HostKeyRecovery                                                          */
/* ------------------------------------------------------------------------ */

void tf_host_key_recovery_init(tf_host_key_recovery *r) {
    if (r) memset(r, 0, sizeof *r);
}

void tf_host_key_recovery_observe(tf_host_key_recovery *r, const char *bytes, size_t len) {
    if (!r || !bytes || len == 0 || r->saw_osc7 || r->triggered) return;

    /* Append into sliding 8192-byte tail buffer. */
    if (len >= sizeof(r->tail)) {
        memcpy(r->tail, bytes + (len - sizeof(r->tail)), sizeof(r->tail));
        r->tail_len = sizeof(r->tail);
    } else {
        if (r->tail_len + len > sizeof(r->tail)) {
            size_t drop = (r->tail_len + len) - sizeof(r->tail);
            memmove(r->tail, r->tail + drop, r->tail_len - drop);
            r->tail_len -= drop;
        }
        memcpy(r->tail + r->tail_len, bytes, len);
        r->tail_len += len;
    }

    /* Stop observing as soon as remote shell emits OSC 7 so remote output can't spoof warning. */
    static const char osc7[] = "\x1b]7;file://";
    for (size_t i = 0; i + sizeof(osc7) - 1 <= r->tail_len; ++i) {
        if (memcmp(r->tail + i, osc7, sizeof(osc7) - 1) == 0) {
            r->saw_osc7 = true;
            return;
        }
    }

    if (contains_ci(r->tail, r->tail_len, "host identification has changed")) {
        r->triggered = true;
        r->pending = true;
    }
}

bool tf_host_key_recovery_take_pending(tf_host_key_recovery *r) {
    if (!r || !r->pending) return false;
    r->pending = false;
    return true;
}

bool tf_ssh_remove_known_host(const char *host, uint16_t port, char *err, size_t err_cap) {
    if (!host || !host[0] || host[0] == '-') {
        set_err(err, err_cap, "Invalid host for known_hosts removal");
        return false;
    }
    char target[320];
    if (port == 22 || port == 0) {
        snprintf(target, sizeof target, "%s", host);
    } else {
        snprintf(target, sizeof target, "[%s]:%u", host, (unsigned)port);
    }
    char known_hosts[1024];
    if (!app_expand_tilde("~/.ssh/known_hosts", known_hosts, sizeof known_hosts)) {
        set_err(err, err_cap, "Couldn’t locate ~/.ssh/known_hosts");
        return false;
    }
#ifdef _WIN32
    char cmdline[1600];
    snprintf(cmdline, sizeof cmdline, "ssh-keygen -R \"%s\" -f \"%s\"", target, known_hosts);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    memset(&pi, 0, sizeof pi);
    si.cb = sizeof si;
    if (!CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        set_err(err, err_cap, "Couldn’t run ssh-keygen");
        return false;
    }
    WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return code == 0;
#else
    pid_t pid = fork();
    if (pid < 0) {
        set_err(err, err_cap, "fork() failed for ssh-keygen");
        return false;
    }
    if (pid == 0) {
        char *const argv[] = { "ssh-keygen", "-R", target, "-f", known_hosts, NULL };
        execvp("ssh-keygen", argv);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        set_err(err, err_cap, "ssh-keygen -R failed");
        return false;
    }
    return true;
#endif
}
