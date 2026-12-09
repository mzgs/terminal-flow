#include "aead_gcm.h"
#include "appearance.h"
#include "session_store.h"
#include "settings.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <direct.h>
#  include <process.h>
#  define getpid _getpid
#else
#  include <sys/stat.h>
#  include <unistd.h>
#endif

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

static void make_temp_dir(char *out, size_t cap, const char *tag) {
    char uuid[37];
    tf_uuid_v4(uuid);
    const char *tmp = getenv("TMPDIR");
#ifdef _WIN32
    if (!tmp || !tmp[0]) tmp = getenv("TEMP");
    if (!tmp || !tmp[0]) tmp = ".";
    snprintf(out, cap, "%s\\tf-%s-%d-%s", tmp, tag, (int)getpid(), uuid);
    _mkdir(out);
#else
    if (!tmp || !tmp[0]) tmp = "/tmp";
    snprintf(out, cap, "%s/tf-%s-%d-%s", tmp, tag, (int)getpid(), uuid);
    mkdir(out, 0700);
#endif
}

static void hex_to_bytes(const char *hex, uint8_t *out, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        unsigned v = 0;
        sscanf(hex + i * 2, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}

static void test_sha256_and_aes_gcm_vectors(void) {
    /* FIPS 180-4 SHA-256("abc") */
    uint8_t digest[32], exp_sha[32];
    tf_sha256((const uint8_t *)"abc", 3, digest);
    hex_to_bytes("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", exp_sha, 32);
    CHECK(memcmp(digest, exp_sha, 32) == 0);

    /* NIST SP 800-38D AES-256-GCM Test Case 16 (key, iv, aad, pt -> ct, tag) */
    uint8_t key[32], iv[12], aad[20], pt[60], ct[60], dec[60], tag[16], exp_ct[60], exp_tag[16];
    hex_to_bytes("feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308", key, 32);
    hex_to_bytes("cafebabefacedbaddecaf888", iv, 12);
    hex_to_bytes("feedfacedeadbeeffeedfacedeadbeefabaddad2", aad, 20);
    hex_to_bytes("d9313225f88406e5a55909c5aff5269a"
                 "86a7a9531534f7da2e4c303d8a318a72"
                 "1c3c0c95956809532fcf0e2449a6b525"
                 "b16aedf5aa0de657ba637b39", pt, 60);
    hex_to_bytes("522dc1f099567d07f47f37a32a84427d"
                 "643a8cdcbfe5c0c97598a2bd2555d1aa"
                 "8cb08e48590dbb3da7b08b1056828838"
                 "c5f61e6393ba7a0abcc9f662", exp_ct, 60);
    hex_to_bytes("76fc6ece0f4e1768cddf8853bb2d551b", exp_tag, 16);

    CHECK(tf_aes256_gcm_encrypt(key, iv, aad, sizeof aad, pt, sizeof pt, ct, tag));
    CHECK(memcmp(ct, exp_ct, sizeof pt) == 0);
    CHECK(memcmp(tag, exp_tag, 16) == 0);

    CHECK(tf_aes256_gcm_decrypt(key, iv, aad, sizeof aad, ct, sizeof ct, tag, dec));
    CHECK(memcmp(dec, pt, sizeof pt) == 0);

    /* Tampering tag or AAD fails and wipes output */
    tag[0] ^= 0x01;
    CHECK(!tf_aes256_gcm_decrypt(key, iv, aad, sizeof aad, ct, sizeof ct, tag, dec));
    tag[0] ^= 0x01;
    aad[0] ^= 0x01;
    CHECK(!tf_aes256_gcm_decrypt(key, iv, aad, sizeof aad, ct, sizeof ct, tag, dec));
}

static void test_uuid_base64_and_secret_codec(void) {
    char id[37];
    CHECK(tf_uuid_v4(id));
    CHECK(tf_uuid_valid(id));
    CHECK(id[14] == '4');
    CHECK(!tf_uuid_valid("not-a-uuid"));
    CHECK(!tf_uuid_valid("12345678-1234-1234-1234-12345678901g"));

    char enc[256], dec[256];
    CHECK(tf_secret_encrypt(id, "s3cr3t!pass#123", enc, sizeof enc));
    CHECK(strncmp(enc, "enc-v1:", 7) == 0);
    CHECK(tf_secret_decrypt(id, enc, dec, sizeof dec));
    CHECK(strcmp(dec, "s3cr3t!pass#123") == 0);

    /* Wrong profile ID (AAD mismatch) must fail */
    char other_id[37];
    tf_uuid_v4(other_id);
    CHECK(!tf_secret_decrypt(other_id, enc, dec, sizeof dec));

    /* Malformed formats rejected */
    CHECK(!tf_secret_decrypt(id, "enc-v1:a:b:c", dec, sizeof dec));
    CHECK(!tf_secret_decrypt(id, "enc-v1:::", dec, sizeof dec));
    CHECK(!tf_secret_decrypt(id, "enc-v1:a:b:c:extra", dec, sizeof dec));
}

static void test_appearance(void) {
    int n = 0;
    const tf_color_scheme *list = tf_scheme_list(&n);
    CHECK(n == TF_SCHEME_COUNT && list != NULL);
    CHECK(tf_scheme_find("midnight-blue") != NULL);
    CHECK(tf_scheme_find("one-light") != NULL && tf_scheme_find("one-light")->light);
    CHECK(tf_scheme_find("nonexistent") == NULL);

    tf_terminal_appearance a;
    tf_terminal_appearance_defaults(&a);
    CHECK(tf_terminal_appearance_validate(&a, NULL, 0));

    cui_vterm_theme th = tf_appearance_to_vterm_theme(&a);
    CHECK(th.bg.r == 0 && th.bg.g == 0 && th.bg.b == 0 && th.bg.a == 255);
    CHECK(th.fg.r == 0xf5 && th.fg.g == 0xf5 && th.fg.b == 0xf5);

    snprintf(a.cursor_color, sizeof a.cursor_color, "#112233");
    snprintf(a.selection_color, sizeof a.selection_color, "#44556680");
    CHECK(tf_terminal_appearance_validate(&a, NULL, 0));
    th = tf_appearance_to_vterm_theme(&a);
    CHECK(th.cursor.r == 0x11 && th.cursor.g == 0x22 && th.cursor.b == 0x33 && th.cursor.a == 255);
    CHECK(th.selection.r == 0x44 && th.selection.g == 0x55 && th.selection.b == 0x66 && th.selection.a == 0x80);

    snprintf(a.cursor_color, sizeof a.cursor_color, "#zzz");
    CHECK(!tf_terminal_appearance_validate(&a, NULL, 0));

    int icon_count = 0;
    const char *const *icons = tf_ssh_icon_list(&icon_count);
    CHECK(icon_count == 47 && icons != NULL);
    CHECK(strcmp(tf_ssh_icon_normalize("docker"), "docker") == 0);
    CHECK(strcmp(tf_ssh_icon_normalize("unknown-icon"), "linux") == 0);

    /* Effective scheme resolution & full CUI theme derivation */
    CHECK(strcmp(tf_effective_scheme("dracula", true)->id, "dracula") == 0);
    CHECK(strcmp(tf_effective_scheme("dracula", false)->id, "one-light") == 0);
    CHECK(strcmp(tf_effective_scheme("one-light", false)->id, "one-light") == 0);
    CHECK(strcmp(tf_effective_scheme("one-light", true)->id, TF_DEFAULT_SCHEME) == 0);

    for (int i = 0; i < n; ++i) {
        cui_theme t;
        memset(&t, 0, sizeof t);
        tf_scheme_apply_to_cui_theme(&t, &list[i], CUI_ACCENT_NEUTRAL);
        cui_color bg = t.colors[CUI_TOKEN_BACKGROUND];
        cui_color surf = t.colors[CUI_TOKEN_SURFACE];
        cui_color raised = t.colors[CUI_TOKEN_SURFACE_RAISED];
        cui_color fg = t.colors[CUI_TOKEN_FOREGROUND];
        CHECK(bg.r == ((list[i].background >> 16) & 0xffu) &&
              bg.g == ((list[i].background >> 8) & 0xffu) &&
              bg.b == (list[i].background & 0xffu));
        CHECK(fg.r == ((list[i].foreground >> 16) & 0xffu) &&
              fg.g == ((list[i].foreground >> 8) & 0xffu) &&
              fg.b == (list[i].foreground & 0xffu));
        CHECK(surf.r != bg.r || surf.g != bg.g || surf.b != bg.b);
        CHECK(raised.r != surf.r || raised.g != surf.g || raised.b != surf.b);
    }
}

static void test_settings_and_rust_backup_import(void) {
    char dir[512], path[600], rust_backup[600];
    make_temp_dir(dir, sizeof dir, "settings");
    snprintf(path, sizeof path, "%s/settings.json", dir);
    snprintf(rust_backup, sizeof rust_backup, "%s/rust-backup.json", dir);

    app_settings s;
    app_settings_init(&s);
    snprintf(s.terminal.scheme, sizeof s.terminal.scheme, "tokyo-night");
    s.terminal.font_size = 16.0f;
    s.terminal.font_weight = 500;
    s.terminal.cursor_shape = TF_CURSOR_BLOCK;
    s.terminal.cursor_width = 3.0f;

    tf_ssh_profile p;
    tf_ssh_profile_defaults(&p);
    snprintf(p.name, sizeof p.name, "Prod API");
    snprintf(p.icon, sizeof p.icon, "docker");
    snprintf(p.host, sizeof p.host, "10.0.0.5");
    p.port = 2222;
    snprintf(p.username, sizeof p.username, "deploy");
    p.authentication = TF_AUTH_PASSWORD;
    CHECK(tf_secret_encrypt(p.id, "my-secret", p.secret, sizeof p.secret));
    CHECK(app_settings_upsert_ssh(&s, &p));

    tf_quick_command qc;
    memset(&qc, 0, sizeof qc);
    tf_uuid_v4(qc.id);
    snprintf(qc.name, sizeof qc.name, "Tail logs");
    snprintf(qc.command, sizeof qc.command, "journalctl -u $ -f");
    CHECK(app_settings_upsert_quick_command(&s, &qc));

    /* Reject option-injection host/user */
    tf_ssh_profile bad = p;
    snprintf(bad.host, sizeof bad.host, "-oProxyCommand=evil");
    CHECK(!tf_ssh_profile_validate(&bad, NULL, 0));

    CHECK(app_settings_export_backup(&s, path, NULL, 0));

    app_settings loaded;
    app_settings_init(&loaded);
    bool had_err = false;
    CHECK(app_settings_load_ex(&loaded, path, &had_err, NULL, 0) && !had_err);
    CHECK(strcmp(loaded.terminal.scheme, "tokyo-night") == 0);
    CHECK(loaded.terminal.font_size == 16.0f && loaded.terminal.font_weight == 500);
    CHECK(loaded.ssh_server_count == 1 && strcmp(loaded.ssh_servers[0].name, "Prod API") == 0);
    CHECK(loaded.ssh_servers[0].port == 2222 && loaded.ssh_servers[0].authentication == TF_AUTH_PASSWORD);
    char plain[64];
    CHECK(tf_secret_decrypt(loaded.ssh_servers[0].id, loaded.ssh_servers[0].secret, plain, sizeof plain));
    CHECK(strcmp(plain, "my-secret") == 0);
    CHECK(loaded.quick_command_count == 1 && strcmp(loaded.quick_commands[0].command, "journalctl -u $ -f") == 0);

    /* Corrupt JSON sets had_error = true and leaves settings untouched */
    FILE *f = fopen(rust_backup, "wb");
    CHECK(f != NULL);
    if (f) { fputs("{corrupt json", f); fclose(f); }
    CHECK(!app_settings_load_ex(&loaded, rust_backup, &had_err, NULL, 0) && had_err);

    app_settings_free(&s);
    app_settings_free(&loaded);
}

static void test_session_store(void) {
    char dir[512], path[600];
    make_temp_dir(dir, sizeof dir, "session");
    snprintf(path, sizeof path, "%s/terminal-session.json", dir);

    tf_session_snapshot snap;
    tf_session_snapshot_init(&snap);

    /* Tab 1: local with 505 lines + out-of-range numbers */
    tf_tab_snapshot t1;
    memset(&t1, 0, sizeof t1);
    tf_uuid_v4(t1.id);
    t1.kind = TF_TAB_LOCAL;
    snprintf(t1.directory, sizeof t1.directory, "/tmp");
    t1.font_scale = 99.0f;
    t1.scroll_offset = -5.0f;
    t1.browser_width = 999.0f;
    t1.output_count = 505;
    t1.output = (char **)calloc(505, sizeof(char *));
    char linebuf[32];
    for (int i = 0; i < 505; ++i) {
        snprintf(linebuf, sizeof linebuf, "line-%d", i);
        t1.output[i] = (char *)malloc(strlen(linebuf) + 1);
        strcpy(t1.output[i], linebuf);
    }
    CHECK(tf_session_snapshot_add_tab(&snap, &t1));
    for (int i = 0; i < 505; ++i) free(t1.output[i]);
    free(t1.output);

    /* Tab 2: SSH tab with output that must be cleared */
    tf_tab_snapshot t2;
    memset(&t2, 0, sizeof t2);
    tf_uuid_v4(t2.id);
    t2.kind = TF_TAB_SSH;
    tf_uuid_v4(t2.profile_id);
    snprintf(t2.directory, sizeof t2.directory, "/var/log");
    char *ssh_line = "should-not-persist";
    t2.output = &ssh_line;
    t2.output_count = 1;
    t2.font_scale = NAN;
    t2.scroll_offset = INFINITY;
    t2.browser_width = 5.0f;
    CHECK(tf_session_snapshot_add_tab(&snap, &t2));

    CHECK(tf_session_snapshot_validate(&snap, NULL, 0));
    CHECK(snap.tabs[0].output_count == 500);
    CHECK(strcmp(snap.tabs[0].output[0], "line-5") == 0);
    CHECK(strcmp(snap.tabs[0].output[499], "line-504") == 0);
    CHECK(snap.tabs[0].font_scale == TF_FONT_SCALE_MAX);
    CHECK(snap.tabs[0].scroll_offset == 0.0f);
    CHECK(snap.tabs[0].browser_width == TF_BROWSER_WIDTH_MAX);
    CHECK(snap.tabs[1].output_count == 0);
    CHECK(snap.tabs[1].font_scale == 1.0f);
    CHECK(snap.tabs[1].scroll_offset == 0.0f);
    CHECK(snap.tabs[1].browser_width == TF_BROWSER_WIDTH_MIN);
    CHECK(strcmp(snap.active_tab, snap.tabs[0].id) == 0);

    /* Revision ordering: saving older revision after newer revision must not overwrite */
    tf_session_store *store = tf_session_store_create(path);
    CHECK(store != NULL);
    uint64_t r1 = tf_session_store_next_revision(store);
    uint64_t r2 = tf_session_store_next_revision(store);
    CHECK(tf_session_store_save(store, r2, &snap));

    tf_session_snapshot stale;
    tf_session_snapshot_init(&stale);
    CHECK(tf_session_store_save(store, r1, &stale)); /* ignored because r1 < r2 */

    tf_session_snapshot reloaded;
    bool had_err = false;
    CHECK(tf_session_snapshot_load(path, &reloaded, &had_err, NULL, 0) && !had_err);
    CHECK(reloaded.tab_count == 2);
    CHECK(reloaded.tabs[0].output_count == 500);
    CHECK(reloaded.tabs[1].kind == TF_TAB_SSH && reloaded.tabs[1].output_count == 0);

    tf_session_store_destroy(store);
    tf_session_snapshot_free(&snap);
    tf_session_snapshot_free(&stale);
    tf_session_snapshot_free(&reloaded);
}

int main(void) {
    test_sha256_and_aes_gcm_vectors();
    test_uuid_base64_and_secret_codec();
    test_appearance();
    test_settings_and_rust_backup_import();
    test_session_store();
    printf("phase1 tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
