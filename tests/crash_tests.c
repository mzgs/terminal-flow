#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "aead_gcm.h"
#include "appearance.h"
#include "automation.h"
#include "file_editor.h"
#include "links.h"
#include "session_store.h"
#include "settings.h"
#include <cui/cui_vterm.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <unistd.h>
#endif

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); g_fail++; } \
} while (0)

static void test_nan_inf_appearance_and_session(void) {
    tf_terminal_appearance a;
    tf_terminal_appearance_defaults(&a);
    char err[128] = {0};

    a.font_size = NAN;
    CHECK(!tf_terminal_appearance_validate(&a, err, sizeof err), "NaN font_size rejected");
    a.font_size = INFINITY;
    CHECK(!tf_terminal_appearance_validate(&a, err, sizeof err), "+Inf font_size rejected");
    a.font_size = -5.0f;
    CHECK(!tf_terminal_appearance_validate(&a, err, sizeof err), "negative font_size rejected");
    a.font_size = 14.0f;

    a.line_height = NAN;
    CHECK(!tf_terminal_appearance_validate(&a, err, sizeof err), "NaN line_height rejected");
    a.line_height = 1.35f;

    a.cursor_width = INFINITY;
    CHECK(!tf_terminal_appearance_validate(&a, err, sizeof err), "Inf cursor_width rejected");
    a.cursor_width = 2.0f;

    snprintf(a.cursor_color, sizeof a.cursor_color, "#ZZZZZZ");
    CHECK(!tf_terminal_appearance_validate(&a, err, sizeof err), "invalid hex cursor_color rejected");
    a.cursor_color[0] = '\0';
    CHECK(tf_terminal_appearance_validate(&a, err, sizeof err), "valid defaults pass");

    /* Session snapshot clamps NaN/Inf/extreme numeric fields instead of crashing */
    tf_session_snapshot snap;
    tf_session_snapshot_init(&snap);
    tf_tab_snapshot tab;
    memset(&tab, 0, sizeof tab);
    tf_uuid_v4(tab.id);
    tab.kind = TF_TAB_LOCAL;
    snprintf(tab.directory, sizeof tab.directory, "/tmp");
    tab.font_scale = NAN;
    tab.scroll_offset = -INFINITY;
    tab.browser_width = 999999.0f;
    CHECK(tf_session_snapshot_add_tab(&snap, &tab), "add extreme tab");
    CHECK(tf_session_snapshot_validate(&snap, err, sizeof err), "session snapshot validates");
    CHECK(isfinite(snap.tabs[0].font_scale) && snap.tabs[0].font_scale >= 0.5f && snap.tabs[0].font_scale <= 3.0f,
          "font_scale clamped from NaN");
    CHECK(isfinite(snap.tabs[0].scroll_offset) && snap.tabs[0].scroll_offset >= 0.0f,
          "scroll_offset clamped from -Inf");
    CHECK(isfinite(snap.tabs[0].browser_width) && snap.tabs[0].browser_width <= TF_BROWSER_WIDTH_MAX,
          "browser_width clamped from extreme");
    tf_session_snapshot_free(&snap);
}

static void test_capacity_boundaries(void) {
    app_settings s;
    app_settings_init(&s);

    /* Insert 128 SSH servers and 128 quick commands to exercise realloc growth */
    for (int i = 0; i < 128; ++i) {
        tf_ssh_profile p;
        tf_ssh_profile_defaults(&p);
        snprintf(p.id, sizeof p.id, "ssh-%04d", i);
        snprintf(p.name, sizeof p.name, "Server %d", i);
        snprintf(p.host, sizeof p.host, "host%d.example.com", i);
        snprintf(p.username, sizeof p.username, "user%d", i);
        CHECK(app_settings_upsert_ssh(&s, &p), "upsert ssh server");

        tf_quick_command qc;
        memset(&qc, 0, sizeof qc);
        snprintf(qc.id, sizeof qc.id, "qc-%04d", i);
        snprintf(qc.name, sizeof qc.name, "Cmd %d", i);
        snprintf(qc.command, sizeof qc.command, "echo %d", i);
        CHECK(app_settings_upsert_quick_command(&s, &qc), "upsert quick command");
    }
    CHECK(s.ssh_server_count == 128, "128 SSH servers stored");
    CHECK(s.quick_command_count == 128, "128 quick commands stored");

    /* Remove half and verify count */
    for (int i = 0; i < 64; ++i) {
        char id[32];
        snprintf(id, sizeof id, "ssh-%04d", i);
        CHECK(app_settings_remove_ssh(&s, id), "remove ssh server");
        snprintf(id, sizeof id, "qc-%04d", i);
        CHECK(app_settings_remove_quick_command(&s, id), "remove quick command");
    }
    CHECK(s.ssh_server_count == 64 && s.quick_command_count == 64, "64 remain after removal");
    app_settings_free(&s);
}

static void test_vterm_fuzz_and_ris_recovery(void) {
    cui_vterm_session *vt = cui_vterm_create(&(cui_vterm_desc){
        .no_pty = true,
        .cols = 80,
        .rows = 24,
    });
    CHECK(vt != NULL, "create headless vterm");
    if (!vt) return;

    /* 1. Fragmented multi-byte UTF-8 across individual feeds */
    const unsigned char rocket[] = { 0xF0, 0x9F, 0x9A, 0x80 }; /* U+1F680 */
    for (size_t i = 0; i < sizeof rocket; ++i) {
        cui_vterm_feed(vt, (const char *)&rocket[i], 1);
    }

    /* 2. Invalid UTF-8 bytes */
    const unsigned char junk[] = { 0xFF, 0xFE, 0x80, 0xC0, 0xAF, 0xED, 0xA0, 0x80, 0xF5, 0x90, 0x80, 0x80 };
    cui_vterm_feed(vt, (const char *)junk, sizeof junk);

    /* 3. Huge CSI parameters & extreme cursor moves */
    const char *huge_csi =
        "\x1b[999999999;999999999H"
        "\x1b[2147483647m"
        "\x1b[100000A\x1b[100000B\x1b[100000C\x1b[100000D"
        "\x1b[999999S\x1b[999999T"
        "\x1b[38;2;999;999;999m"
        "\x1b[999999L\x1b[999999M";
    cui_vterm_feed(vt, huge_csi, strlen(huge_csi));

    /* 4. Alternate screen + clear + return */
    const char *alt = "\x1b[?1049hALT SCREEN\x1b[2J\x1b[?1049l\x1b[3J";
    cui_vterm_feed(vt, alt, strlen(alt));

    /* 5. Malformed/oversized OSC 7 + valid OSC 7 recovery */
    char big_osc[3000];
    memset(big_osc, 'a', sizeof big_osc);
    memcpy(big_osc, "\x1b]7;file://host/", 16);
    big_osc[sizeof(big_osc) - 2] = '\x07';
    big_osc[sizeof(big_osc) - 1] = '\0';
    cui_vterm_feed(vt, big_osc, sizeof(big_osc) - 1);

    const char *good_osc = "\x1b]7;file://localhost/tmp/recovered\x07";
    cui_vterm_feed(vt, good_osc, strlen(good_osc));
    const char *cwd = cui_vterm_cwd(vt);
    CHECK(cwd != NULL && strcmp(cwd, "/tmp/recovered") == 0, "OSC 7 recovers after oversized OSC");

    /* 6. Extreme resize transitions */
    cui_vterm_resize(vt, 1, 1);
    cui_vterm_feed(vt, "tiny\r\n", 6);
    cui_vterm_resize(vt, 240, 80);
    cui_vterm_feed(vt, "wide\r\n", 6);
    cui_vterm_resize(vt, 80, 24);

    /* 7. RIS full reset + clean text recovery */
    const char *ris = "\x1b" "cRECOVERY_OK_42";
    cui_vterm_feed(vt, ris, strlen(ris));
    char *screen = cui_vterm_copy_screen(vt);
    CHECK(screen != NULL && strstr(screen, "RECOVERY_OK_42") != NULL, "RIS recovers clean screen");
    free(screen);

    cui_vterm_destroy(vt);
}

static void test_corrupt_json_and_crypto_boundaries(void) {
#ifndef _WIN32
    char tmpl[] = "/tmp/tf-crash-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL, "mkdtemp for corrupt JSON tests");
    if (!dir) return;

    char path[512];
    snprintf(path, sizeof path, "%s/corrupt.json", dir);
    FILE *f = fopen(path, "wb");
    if (f) {
        const char *bad = "{ \"terminal\": { \"font_size\": \"not_a_number\", \"scheme\": [1,2,3] ";
        fwrite(bad, 1, strlen(bad), f);
        fclose(f);
    }

    app_settings s;
    app_settings_init(&s);
    bool had_err = false;
    char err[256] = {0};
    bool ok = app_settings_load_ex(&s, path, &had_err, err, sizeof err);
    CHECK(!ok && had_err, "corrupt settings.json reports load error cleanly");
    app_settings_free(&s);

    tf_session_snapshot snap;
    tf_session_snapshot_init(&snap);
    bool s_err = false;
    CHECK(!tf_session_snapshot_load(path, &snap, &s_err, err, sizeof err) && s_err,
          "corrupt session.json rejected cleanly");
    tf_session_snapshot_free(&snap);

    unlink(path);
    rmdir(dir);
#endif

    /* Tampered & truncated encrypted secrets */
    char enc[256] = {0};
    char dec[256] = {0};
    CHECK(tf_secret_encrypt("prof-1", "s3cr3t", enc, sizeof enc), "encrypt valid secret");
    CHECK(!tf_secret_decrypt("prof-2", enc, dec, sizeof dec), "wrong AAD rejected");
    enc[strlen(enc) - 2] ^= 0x05;
    CHECK(!tf_secret_decrypt("prof-1", enc, dec, sizeof dec), "tampered tag/ciphertext rejected");
    CHECK(!tf_secret_decrypt("prof-1", "enc-v1:short", dec, sizeof dec), "truncated secret rejected");
    CHECK(!tf_secret_decrypt("prof-1", "", dec, sizeof dec), "empty secret rejected");

    /* Adversarial URL & link extraction */
    char garbage[2048];
    memset(garbage, '%', sizeof(garbage) - 1);
    garbage[sizeof(garbage) - 1] = '\0';
    tf_auto_request req;
    char aerr[128] = {0};
    CHECK(!tf_automation_parse(garbage, &req, aerr, sizeof aerr), "garbage URL rejected safely");

    tf_link_target lm;
    CHECK(!tf_link_parse(garbage, &lm), "garbage text produces no link match");
}

int main(void) {
    test_nan_inf_appearance_and_session();
    test_capacity_boundaries();
    test_vterm_fuzz_and_ris_recovery();
    test_corrupt_json_and_crypto_boundaries();
    printf("crash_tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
