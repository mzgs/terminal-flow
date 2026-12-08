#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "file_editor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); g_fail++; } \
} while (0)

static void test_detect_lang(void) {
    CHECK(strcmp(tf_editor_detect_lang("/a/b/Makefile"), "make") == 0, "Makefile -> make");
    CHECK(strcmp(tf_editor_detect_lang("GNUmakefile"), "make") == 0, "GNUmakefile -> make");
    CHECK(strcmp(tf_editor_detect_lang("/src/CMakeLists.txt"), "cmake") == 0, "CMakeLists.txt -> cmake");
    CHECK(strcmp(tf_editor_detect_lang("/home/u/.zshrc"), "bash") == 0, ".zshrc -> bash");
    CHECK(strcmp(tf_editor_detect_lang("/home/u/.bashrc"), "bash") == 0, ".bashrc -> bash");
    CHECK(strcmp(tf_editor_detect_lang("main.c"), "c") == 0, ".c -> c");
    CHECK(strcmp(tf_editor_detect_lang("foo.HPP"), "cpp") == 0, ".HPP -> cpp (case-insensitive)");
    CHECK(strcmp(tf_editor_detect_lang("lib.rs"), "rust") == 0, ".rs -> rust");
    CHECK(strcmp(tf_editor_detect_lang("app.tsx"), "tsx") == 0, ".tsx -> tsx");
    CHECK(strcmp(tf_editor_detect_lang("script.py"), "python") == 0, ".py -> python");
    CHECK(strcmp(tf_editor_detect_lang("cfg.yaml"), "yaml") == 0, ".yaml -> yaml");
    CHECK(strcmp(tf_editor_detect_lang("patch.diff"), "diff") == 0, ".diff -> diff");
    CHECK(strcmp(tf_editor_detect_lang("README"), "text") == 0, "no ext -> text");
    CHECK(strcmp(tf_editor_detect_lang("data.unknown"), "text") == 0, "unknown ext -> text");
    CHECK(strcmp(tf_editor_detect_lang(""), "text") == 0, "empty -> text");
}

static void test_utf8_and_binary_guard(void) {
    const uint8_t ok_ascii[] = "hello\tworld\r\nline 2\x0c\n";
    CHECK(tf_editor_is_valid_text(ok_ascii, sizeof(ok_ascii) - 1), "ASCII + tab/crlf/ff valid");

    const uint8_t ok_utf8[] = "Merhaba \xc3\xbc\xc4\x9f\xc5\x9f \xe2\x9c\x93 \xf0\x9f\x9a\x80";
    CHECK(tf_editor_is_valid_text(ok_utf8, sizeof(ok_utf8) - 1), "valid multi-byte UTF-8");

    const uint8_t nul_bin[] = { 'a', 'b', 0, 'c' };
    CHECK(!tf_editor_is_valid_text(nul_bin, sizeof nul_bin), "NUL byte rejected");

    const uint8_t ctrl_bin[] = { 'a', 0x07, 'b' };
    CHECK(!tf_editor_is_valid_text(ctrl_bin, sizeof ctrl_bin), "BEL control byte rejected");

    const uint8_t del_bin[] = { 'a', 0x7f, 'b' };
    CHECK(!tf_editor_is_valid_text(del_bin, sizeof del_bin), "DEL byte rejected");

    const uint8_t bad_utf8[] = { 0xc0, 0xaf }; /* overlong '/' */
    CHECK(!tf_editor_is_valid_text(bad_utf8, sizeof bad_utf8), "overlong UTF-8 rejected");

    const uint8_t surrogate[] = { 0xed, 0xa0, 0x80 }; /* U+D800 */
    CHECK(!tf_editor_is_valid_text(surrogate, sizeof surrogate), "UTF-8 surrogate rejected");

    const uint8_t trunc_utf8[] = { 0xe2, 0x9c };
    CHECK(!tf_editor_is_valid_text(trunc_utf8, sizeof trunc_utf8), "truncated UTF-8 rejected");

    CHECK(tf_editor_is_valid_text((const uint8_t *)"", 0), "empty file valid");
}

static void test_eol_roundtrip(void) {
    const uint8_t crlf[] = "a\r\nb\r\nc";
    CHECK(tf_editor_detect_eol(crlf, sizeof(crlf) - 1) == TF_EOL_CRLF, "detect CRLF");
    size_t lf_len = 0;
    char *lf = tf_editor_normalize_lf(crlf, sizeof(crlf) - 1, &lf_len);
    CHECK(lf != NULL && lf_len == 5 && strcmp(lf, "a\nb\nc") == 0, "normalize CRLF -> LF");

    size_t enc_len = 0;
    uint8_t *enc = tf_editor_encode_eol(lf, lf_len, TF_EOL_CRLF, &enc_len);
    CHECK(enc != NULL && enc_len == sizeof(crlf) - 1 && memcmp(enc, crlf, enc_len) == 0, "re-encode LF -> CRLF");
    free(enc);
    free(lf);

    const uint8_t cr[] = "x\ry\rz";
    CHECK(tf_editor_detect_eol(cr, sizeof(cr) - 1) == TF_EOL_CR, "detect CR");
    lf = tf_editor_normalize_lf(cr, sizeof(cr) - 1, &lf_len);
    CHECK(lf != NULL && strcmp(lf, "x\ny\nz") == 0, "normalize CR -> LF");
    enc = tf_editor_encode_eol(lf, lf_len, TF_EOL_CR, &enc_len);
    CHECK(enc != NULL && enc_len == sizeof(cr) - 1 && memcmp(enc, cr, enc_len) == 0, "re-encode LF -> CR");
    free(enc);
    free(lf);

    const uint8_t lf_in[] = "one\ntwo";
    CHECK(tf_editor_detect_eol(lf_in, sizeof(lf_in) - 1) == TF_EOL_LF, "detect LF");
    const uint8_t no_nl[] = "single line";
    CHECK(tf_editor_detect_eol(no_nl, sizeof(no_nl) - 1) == TF_EOL_LF, "no newline defaults to LF");
}

static void test_local_atomic_save_and_conflict(void) {
#ifndef _WIN32
    char tmpl[] = "/tmp/tf-phase4-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL, "mkdtemp");
    if (!dir) return;

    char path[512];
    snprintf(path, sizeof path, "%s/sample.txt", dir);
    const char *v1 = "hello\nworld\n";
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL, "create sample.txt");
    if (!f) return;
    fwrite(v1, 1, strlen(v1), f);
    fclose(f);
    chmod(path, 0640);

    /* Successful save matching original baseline */
    const char *v2 = "hello\nc-terminal\n";
    char err[256] = {0};
    bool ok = tf_editor_save_local_atomic(path, (const uint8_t *)v2, strlen(v2),
                                          (const uint8_t *)v1, strlen(v1), err, sizeof err);
    CHECK(ok, "atomic save succeeds when baseline matches");

    /* Verify file content and preserved mode */
    struct stat st;
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0640, "file mode 0640 preserved");
    f = fopen(path, "rb");
    char readback[64] = {0};
    size_t n = f ? fread(readback, 1, sizeof(readback) - 1, f) : 0;
    if (f) fclose(f);
    CHECK(n == strlen(v2) && strcmp(readback, v2) == 0, "saved content matches v2");

    /* Conflict detection: trying to save again using stale v1 baseline must fail */
    const char *v3 = "stale write\n";
    err[0] = '\0';
    ok = tf_editor_save_local_atomic(path, (const uint8_t *)v3, strlen(v3),
                                     (const uint8_t *)v1, strlen(v1), err, sizeof err);
    CHECK(!ok && strstr(err, "changed") != NULL, "conflict detected on stale baseline");

    /* Verify v2 was not clobbered */
    f = fopen(path, "rb");
    memset(readback, 0, sizeof readback);
    n = f ? fread(readback, 1, sizeof(readback) - 1, f) : 0;
    if (f) fclose(f);
    CHECK(n == strlen(v2) && strcmp(readback, v2) == 0, "disk content untouched after conflict");

    unlink(path);
    rmdir(dir);
#endif
}

int main(void) {
    test_detect_lang();
    test_utf8_and_binary_guard();
    test_eol_roundtrip();
    test_local_atomic_save_and_conflict();
    printf("phase4_tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
