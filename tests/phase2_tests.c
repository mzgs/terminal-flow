#include "aead_gcm.h"
#include "automation.h"
#include "links.h"
#include "platform.h"
#include "selection_actions.h"
#include "term_view.h"
#include <stdio.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

static void test_automation_urls(void) {
    tf_auto_request req;
    char err[128];

    CHECK(tf_automation_parse("terminalflow://activate", &req, err, sizeof err));
    CHECK(req.kind == TF_AUTO_ACTIVATE);

    CHECK(!tf_automation_parse("terminalflow://activate?foo=1", &req, err, sizeof err));
    CHECK(!tf_automation_parse("http://activate", &req, err, sizeof err));
    CHECK(!tf_automation_parse("terminalflow://new-terminal#frag", &req, err, sizeof err));
    CHECK(!tf_automation_parse("terminalflow://user@new-terminal", &req, err, sizeof err));
    CHECK(!tf_automation_parse("terminalflow://new-terminal:80", &req, err, sizeof err));
    CHECK(!tf_automation_parse("terminalflow://new-terminal/extra", &req, err, sizeof err));
    CHECK(!tf_automation_parse("terminalflow://new-terminal?unknown=1", &req, err, sizeof err));
    CHECK(!tf_automation_parse("terminalflow://new-terminal?title=a&title=b", &req, err, sizeof err));
    CHECK(!tf_automation_parse("terminalflow://new-terminal?title=bad%07bell", &req, err, sizeof err));
    CHECK(!tf_automation_parse("terminalflow://new-terminal?command=bad%1bseq", &req, err, sizeof err));
    CHECK(!tf_automation_parse("terminalflow://new-terminal?cwd=relative/path", &req, err, sizeof err));
    CHECK(!tf_automation_parse("terminalflow://new-terminal?cwd=/nonexistent-tf-dir-xyz", &req, err, sizeof err));

#ifdef _WIN32
    CHECK(tf_automation_parse("terminalflow://new-terminal?cwd=C%3A%2FWindows&title=Build+Log&command=ls%20-la%0A",
                              &req, err, sizeof err));
    CHECK(req.kind == TF_AUTO_NEW_TERMINAL);
    CHECK(strcmp(req.cwd, "C:/Windows") == 0);
#else
    CHECK(tf_automation_parse("terminalflow://new-terminal?cwd=%2Ftmp&title=Build+Log&command=ls%20-la%0A",
                              &req, err, sizeof err));
    CHECK(req.kind == TF_AUTO_NEW_TERMINAL);
    CHECK(strcmp(req.cwd, "/tmp") == 0);
#endif
    CHECK(strcmp(req.title, "Build Log") == 0);
    CHECK(strcmp(req.command, "ls -la\n") == 0);
}

static void test_links_and_paths(void) {
    tf_link_target t;

    CHECK(tf_link_parse("  (https://example.com/a_(b)?x=1#here).  ", &t));
    CHECK(t.kind == TF_LINK_URL && strcmp(t.target, "https://example.com/a_(b)?x=1#here") == 0);

    CHECK(!tf_link_parse("javascript:alert(1)", &t));
    CHECK(!tf_link_parse("ftp://example.com/file", &t));

    CHECK(tf_link_parse("file://localhost/tmp/hello%20world.txt", &t));
    CHECK(t.kind == TF_LINK_FILE && strcmp(t.target, "/tmp/hello world.txt") == 0);

    CHECK(tf_link_parse("'src/notes file.c:12:3'", &t));
    CHECK(t.kind == TF_LINK_FILE && strcmp(t.target, "src/notes file.c") == 0);

    CHECK(!tf_link_parse("..", &t));
    CHECK(!tf_link_parse("plainword", &t));

    char clean[256];
    CHECK(tf_selected_path_clean("  deploy.sh*  ", clean, sizeof clean));
    CHECK(strcmp(clean, "deploy.sh") == 0);
    CHECK(tf_selected_path_clean("'my script*.sh'", clean, sizeof clean));
    CHECK(strcmp(clean, "my script*.sh") == 0);
}

static void test_selection_actions(void) {
    char cmd[8192], url[1024], path[1024];

    CHECK(tf_shell_quote_posix("a'b c", cmd, sizeof cmd));
    CHECK(strcmp(cmd, "'a'\\''b c'") == 0);

    CHECK(tf_extract_archive_command("release.tar.gz", true, cmd, sizeof cmd));
    CHECK(strcmp(cmd, "tar -xf 'release.tar.gz'") == 0);

    CHECK(tf_extract_archive_command("pack.zip", true, cmd, sizeof cmd));
    CHECK(strstr(cmd, "sh -c") != NULL && strstr(cmd, "'pack.zip' zip") != NULL);

    CHECK(tf_extract_archive_command("backup.tar.zst", true, cmd, sizeof cmd));
    CHECK(strstr(cmd, "'backup.tar.zst' tar") != NULL);

    /* Windows .tar.zst / .tzst / .zst -> base64 PowerShell scriptblock + single-quote escaping */
    CHECK(tf_extract_archive_command("my'backup.tar.zst", false, cmd, sizeof cmd));
    {
        static const char ps_prefix[] =
            "& ([scriptblock]::Create([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('";
        CHECK(strncmp(cmd, ps_prefix, sizeof(ps_prefix) - 1) == 0);
        CHECK(strstr(cmd, "'my''backup.tar.zst' $true") != NULL);
        const char *b64_start = cmd + sizeof(ps_prefix) - 1;
        const char *b64_end = strchr(b64_start, '\'');
        CHECK(b64_end != NULL);
        uint8_t decoded[4096];
        size_t dlen = 0;
        CHECK(tf_base64_decode(b64_start, (size_t)(b64_end - b64_start), decoded, sizeof decoded - 1, &dlen));
        decoded[dlen] = '\0';
        CHECK(strstr((const char *)decoded, "param([string]$Archive, [bool]$IsTar)") != NULL);
        CHECK(strstr((const char *)decoded, "Get-FileHash -LiteralPath $zip -Algorithm SHA256") != NULL);
    }
    CHECK(tf_extract_archive_command("snap.tzst", false, cmd, sizeof cmd));
    CHECK(strstr(cmd, "'snap.tzst' $true") != NULL);
    CHECK(tf_extract_archive_command("dump.zst", false, cmd, sizeof cmd));
    CHECK(strstr(cmd, "'dump.zst' $false") != NULL);
    CHECK(!tf_extract_archive_command("dump.zst", false, cmd, 128));

    CHECK(tf_extract_archive_command("notes.gz", true, cmd, sizeof cmd));
    CHECK(strcmp(cmd, "gzip -dk 'notes.gz'") == 0);

    CHECK(!tf_extract_archive_command("readme.txt", true, cmd, sizeof cmd));

    CHECK(tf_run_script_command("deploy.sh", true, cmd, sizeof cmd));
    CHECK(strcmp(cmd, "chmod +x './deploy.sh' && './deploy.sh'") == 0);

    CHECK(tf_run_script_command("./bin/server", true, cmd, sizeof cmd));
    CHECK(strcmp(cmd, "chmod +x './bin/server' && './bin/server'") == 0);

    CHECK(!tf_run_script_command("notes.txt", true, cmd, sizeof cmd));
    CHECK(!tf_run_script_command("deploy.sh", false, cmd, sizeof cmd));

    CHECK(tf_google_search_url("  hello c++ world  ", url, sizeof url));
    CHECK(strcmp(url, "https://www.google.com/search?q=hello+c%2B%2B+world") == 0);

    CHECK(tf_resolve_selected_path("app.log", "/var/log", true, path, sizeof path));
    CHECK(strcmp(path, "/var/log/app.log") == 0);
    CHECK(!tf_resolve_selected_path("app.log", "", true, path, sizeof path));
}

static void test_sanitize_restored_line(void) {
    char out[128];
    tf_sanitize_restored_line("hello\x1b]52;c;evil\x07\tworld\r\n", out, sizeof out);
    CHECK(strcmp(out, "hello]52;c;evil\tworld") == 0);
}

int main(void) {
    test_automation_urls();
    test_links_and_paths();
    test_selection_actions();
    test_sanitize_restored_line();
    printf("phase2 tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
