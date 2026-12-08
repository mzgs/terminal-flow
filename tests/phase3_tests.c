#include "aead_gcm.h"
#include "sftp_client.h"
#include "ssh.h"
#include <stdio.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

static bool argv_has_pair(const tf_ssh_command *cmd, const char *a, const char *b) {
    for (int i = 0; i + 1 < cmd->argc; ++i) {
        if (strcmp(cmd->argv[i], a) == 0 && strcmp(cmd->argv[i + 1], b) == 0) return true;
    }
    return false;
}

static bool env_has_prefix(const tf_ssh_command *cmd, const char *prefix) {
    size_t plen = strlen(prefix);
    for (int i = 0; i < cmd->envc; ++i) {
        if (strncmp(cmd->env[i], prefix, plen) == 0) return true;
    }
    return false;
}

static void test_ssh_command_builder(void) {
    tf_ssh_profile p;
    tf_ssh_profile_defaults(&p);
    snprintf(p.name, sizeof p.name, "Prod");
    snprintf(p.host, sizeof p.host, "prod.example.com");
    p.port = 2222;
    snprintf(p.username, sizeof p.username, "deploy");

    /* Private key without secret -> BatchMode=yes */
    tf_ssh_command cmd;
    char err[256] = {0};
    CHECK(tf_ssh_build_command(&p, false, "/srv/app", &cmd, err, sizeof err));
    CHECK(strcmp(cmd.argv[0], "ssh") == 0 && strcmp(cmd.argv[1], "-tt") == 0);
    CHECK(argv_has_pair(&cmd, "-o", "StrictHostKeyChecking=accept-new"));
    CHECK(argv_has_pair(&cmd, "-o", "BatchMode=yes"));
    CHECK(argv_has_pair(&cmd, "-p", "2222"));
    CHECK(argv_has_pair(&cmd, "-l", "deploy"));
    CHECK(strstr(cmd.argv[cmd.argc - 1], "sh -c") != NULL);
    CHECK(strstr(cmd.argv[cmd.argc - 1], "/srv/app") != NULL);
    CHECK(strstr(cmd.argv[cmd.argc - 1], "PROMPT_COMMAND") != NULL);
    CHECK(strstr(cmd.argv[cmd.argc - 1], "add-zsh-hook") != NULL);
    tf_ssh_command_free(&cmd);

    /* Password auth without secret -> rejected */
    p.authentication = TF_AUTH_PASSWORD;
    CHECK(!tf_ssh_build_command(&p, false, NULL, &cmd, err, sizeof err));

    /* Password auth with encrypted secret -> SSH_ASKPASS env + PreferredAuthentications */
    CHECK(tf_secret_encrypt(p.id, "hunter2", p.secret, sizeof p.secret));
    CHECK(tf_ssh_build_command(&p, true, NULL, &cmd, err, sizeof err));
    CHECK(strcmp(cmd.argv[1], "-T") == 0 && strcmp(cmd.argv[2], "-s") == 0);
    CHECK(strcmp(cmd.argv[cmd.argc - 1], "sftp") == 0);
    CHECK(argv_has_pair(&cmd, "-o", "PubkeyAuthentication=no"));
    CHECK(!argv_has_pair(&cmd, "-o", "BatchMode=yes"));
    CHECK(env_has_prefix(&cmd, "SSH_ASKPASS="));
    CHECK(env_has_prefix(&cmd, "LOCAL_TERMINAL_ASKPASS=1"));
    CHECK(env_has_prefix(&cmd, "LOCAL_TERMINAL_SSH_SECRET=hunter2"));
    tf_ssh_command_free(&cmd);
}

static void test_host_key_recovery(void) {
    tf_host_key_recovery r;
    tf_host_key_recovery_init(&r);

    const char *warn = "WARNING: REMOTE HOST IDENTIFICATION HAS CHANGED!\r\n";
    tf_host_key_recovery_observe(&r, warn, strlen(warn));
    CHECK(tf_host_key_recovery_take_pending(&r));
    CHECK(!tf_host_key_recovery_take_pending(&r)); /* only triggers once */

    /* Must ignore warning after OSC 7 is observed (prevents remote spoofing) */
    tf_host_key_recovery_init(&r);
    const char *osc7 = "\x1b]7;file://localhost/home/user\x07";
    tf_host_key_recovery_observe(&r, osc7, strlen(osc7));
    tf_host_key_recovery_observe(&r, warn, strlen(warn));
    CHECK(!tf_host_key_recovery_take_pending(&r));
}

static void test_sftp_helpers(void) {
    char buf[128];

    CHECK(tf_sftp_child_path("/", "etc", buf, sizeof buf) && strcmp(buf, "/etc") == 0);
    CHECK(tf_sftp_child_path("/var/log/", "syslog", buf, sizeof buf) && strcmp(buf, "/var/log/syslog") == 0);
    CHECK(!tf_sftp_child_path("/var", ".", buf, sizeof buf));
    CHECK(!tf_sftp_child_path("/var", "..", buf, sizeof buf));
    CHECK(!tf_sftp_child_path("/var", "a/b", buf, sizeof buf));
    CHECK(!tf_sftp_child_path("relative", "file", buf, sizeof buf));

    CHECK(tf_sftp_parent_path("/var/log/syslog", buf, sizeof buf) && strcmp(buf, "/var/log") == 0);
    CHECK(tf_sftp_parent_path("/etc", buf, sizeof buf) && strcmp(buf, "/") == 0);
    CHECK(tf_sftp_parent_path("/", buf, sizeof buf) && strcmp(buf, "/") == 0);

    char perms[11];
    tf_sftp_format_perms(0040755u, perms);
    CHECK(strcmp(perms, "drwxr-xr-x") == 0);
    tf_sftp_format_perms(0104755u, perms);
    CHECK(strcmp(perms, "-rwsr-xr-x") == 0);
    tf_sftp_format_perms(0120777u, perms);
    CHECK(strcmp(perms, "lrwxrwxrwx") == 0);

    char sz[32];
    tf_sftp_format_size(512, sz);
    CHECK(strcmp(sz, "512 B") == 0);
    tf_sftp_format_size(2048, sz);
    CHECK(strcmp(sz, "2.0 KiB") == 0);

    char utc[32];
    tf_sftp_format_utc(0, utc);
    CHECK(strcmp(utc, "Modified time unavailable") == 0);
    tf_sftp_format_utc(1704067200u, utc); /* 2024-01-01 00:00 UTC */
    CHECK(strcmp(utc, "2024-01-01 00:00 UTC") == 0);

    /* Progress coalescing & percentage clamping */
    tf_sftp_progress *p = tf_sftp_progress_create();
    CHECK(p != NULL);
    tf_sftp_progress_update(p, "Uploading a.bin", 500, 1000);
    char lbl[64];
    int pct = 0;
    CHECK(tf_sftp_progress_read(p, lbl, sizeof lbl, &pct, NULL, NULL));
    CHECK(pct == 50 && strcmp(lbl, "Uploading a.bin") == 0);
    tf_sftp_progress_update(p, "Empty", 0, 0);
    CHECK(tf_sftp_progress_read(p, lbl, sizeof lbl, &pct, NULL, NULL) && pct == 100);
    tf_sftp_progress_destroy(p);
}

int main(void) {
    test_ssh_command_builder();
    test_host_key_recovery();
    test_sftp_helpers();
    printf("phase3 tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
