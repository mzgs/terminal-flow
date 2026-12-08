#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "file_editor.h"
#include "aead_gcm.h"
#include "platform.h"
#include <cui/cui_app.h>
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
#  include <fcntl.h>
#  include <pthread.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

/* ------------------------------------------------------------------------ */
/* Pure text, UTF-8, EOL & language helpers                                 */
/* ------------------------------------------------------------------------ */

static bool str_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++; b++;
    }
    return *a == *b;
}

const char *tf_editor_detect_lang(const char *path) {
    if (!path || !path[0]) return "text";
    const char *base = strrchr(path, '/');
#ifdef _WIN32
    const char *bs = strrchr(path, '\\');
    if (bs && (!base || bs > base)) base = bs;
#endif
    base = base ? base + 1 : path;

    if (str_eq_ci(base, "makefile") || str_eq_ci(base, "gnumakefile")) return "make";
    if (str_eq_ci(base, "cmakelists.txt")) return "cmake";
    if (str_eq_ci(base, ".bashrc") || str_eq_ci(base, ".bash_profile") ||
        str_eq_ci(base, ".profile") || str_eq_ci(base, ".zshrc")) return "bash";

    const char *dot = strrchr(base, '.');
    if (!dot || !dot[1]) return "text";
    const char *ext = dot + 1;

    static const struct { const char *ext; const char *lang; } map[] = {
        { "js", "javascript" }, { "mjs", "javascript" }, { "cjs", "javascript" }, { "jsx", "javascript" },
        { "ts", "typescript" }, { "mts", "typescript" }, { "cts", "typescript" }, { "tsx", "tsx" },
        { "html", "html" }, { "htm", "html" },
        { "css", "css" }, { "scss", "css" },
        { "json", "json" }, { "jsonc", "json" },
        { "md", "markdown" }, { "mdx", "markdown" }, { "markdown", "markdown" },
        { "py", "python" }, { "pyi", "python" },
        { "java", "java" }, { "sql", "sql" },
        { "yaml", "yaml" }, { "yml", "yaml" },
        { "sh", "bash" }, { "bash", "bash" }, { "zsh", "bash" },
        { "toml", "toml" },
        { "diff", "diff" }, { "patch", "diff" },
        { "rs", "rust" }, { "go", "go" },
        { "c", "c" }, { "h", "c" },
        { "cpp", "cpp" }, { "hpp", "cpp" }, { "cc", "cpp" }, { "cxx", "cpp" },
        { "rb", "ruby" }, { "php", "php" }, { "swift", "swift" },
        { "lua", "lua" }, { "zig", "zig" }, { "svelte", "svelte" },
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); ++i) {
        if (str_eq_ci(ext, map[i].ext)) return map[i].lang;
    }
    return "text";
}

bool tf_editor_is_valid_text(const uint8_t *bytes, size_t len) {
    size_t i = 0;
    while (i < len) {
        uint8_t b = bytes[i];
        /* Binary guard: reject control bytes except \t, \n, \r, \x0c, and reject DEL (0x7f). */
        if (b == 0x7f || (b < 0x20 && b != '\t' && b != '\n' && b != '\r' && b != 0x0c))
            return false;
        if (b < 0x80) {
            i++;
        } else if ((b & 0xe0u) == 0xc0u) {
            if (i + 1 >= len || (bytes[i + 1] & 0xc0u) != 0x80u || b < 0xc2u) return false;
            i += 2;
        } else if ((b & 0xf0u) == 0xe0u) {
            if (i + 2 >= len || (bytes[i + 1] & 0xc0u) != 0x80u || (bytes[i + 2] & 0xc0u) != 0x80u)
                return false;
            uint32_t cp = ((uint32_t)(b & 0x0fu) << 12) | ((uint32_t)(bytes[i + 1] & 0x3fu) << 6) | (bytes[i + 2] & 0x3fu);
            if (cp < 0x800u || (cp >= 0xd800u && cp <= 0xdfffu)) return false;
            i += 3;
        } else if ((b & 0xf8u) == 0xf0u) {
            if (i + 3 >= len || (bytes[i + 1] & 0xc0u) != 0x80u ||
                (bytes[i + 2] & 0xc0u) != 0x80u || (bytes[i + 3] & 0xc0u) != 0x80u)
                return false;
            uint32_t cp = ((uint32_t)(b & 0x07u) << 18) | ((uint32_t)(bytes[i + 1] & 0x3fu) << 12) |
                          ((uint32_t)(bytes[i + 2] & 0x3fu) << 6) | (bytes[i + 3] & 0x3fu);
            if (cp < 0x10000u || cp > 0x10ffffu) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

tf_line_ending tf_editor_detect_eol(const uint8_t *bytes, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        if (bytes[i] == '\r') {
            return (i + 1 < len && bytes[i + 1] == '\n') ? TF_EOL_CRLF : TF_EOL_CR;
        }
        if (bytes[i] == '\n') return TF_EOL_LF;
    }
    return TF_EOL_LF;
}

char *tf_editor_normalize_lf(const uint8_t *bytes, size_t len, size_t *out_len) {
    char *out = (char *)malloc(len + 1);
    if (!out) return NULL;
    size_t n = 0;
    for (size_t i = 0; i < len; ++i) {
        if (bytes[i] == '\r') {
            out[n++] = '\n';
            if (i + 1 < len && bytes[i + 1] == '\n') i++;
        } else {
            out[n++] = (char)bytes[i];
        }
    }
    out[n] = '\0';
    if (out_len) *out_len = n;
    return out;
}

uint8_t *tf_editor_encode_eol(const char *lf_text, size_t len, tf_line_ending eol, size_t *out_len) {
    size_t extra = 0;
    if (eol == TF_EOL_CRLF) {
        for (size_t i = 0; i < len; ++i) if (lf_text[i] == '\n') extra++;
    }
    uint8_t *out = (uint8_t *)malloc(len + extra + 1);
    if (!out) return NULL;
    size_t n = 0;
    for (size_t i = 0; i < len; ++i) {
        if (lf_text[i] == '\n') {
            if (eol == TF_EOL_CRLF) { out[n++] = '\r'; out[n++] = '\n'; }
            else if (eol == TF_EOL_CR) { out[n++] = '\r'; }
            else { out[n++] = '\n'; }
        } else {
            out[n++] = (uint8_t)lf_text[i];
        }
    }
    out[n] = 0;
    if (out_len) *out_len = n;
    return out;
}

/* ------------------------------------------------------------------------ */
/* Local atomic read/save with byte-for-byte conflict detection             */
/* ------------------------------------------------------------------------ */

static bool read_local_regular(const char *path, size_t max_bytes,
                               uint8_t **out_bytes, size_t *out_len, uint32_t *out_mode,
                               char *err, size_t err_cap) {
    *out_bytes = NULL;
    *out_len = 0;
    if (!app_is_regular_file(path)) {
        snprintf(err, err_cap, "Only regular files can be opened (directories and symlinks are not supported).");
        return false;
    }
#ifndef _WIN32
    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        snprintf(err, err_cap, "Couldn’t inspect file.");
        return false;
    }
    if ((uint64_t)st.st_size > max_bytes) {
        snprintf(err, err_cap, "File exceeds the 100 MiB editor limit.");
        return false;
    }
    if (out_mode) *out_mode = (uint32_t)(st.st_mode & 0777u);
    size_t expected = (size_t)st.st_size;
#else
    if (out_mode) *out_mode = 0644;
    size_t expected = 0;
#endif
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(err, err_cap, "Couldn’t open file for reading.");
        return false;
    }
    size_t cap = expected + 64;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) { fclose(f); return false; }
    size_t len = 0;
    for (;;) {
        if (len + 4096 > cap) {
            size_t nc = cap * 2;
            if (nc > max_bytes + 2) nc = max_bytes + 2;
            uint8_t *nb = (uint8_t *)realloc(buf, nc);
            if (!nb) { free(buf); fclose(f); return false; }
            buf = nb;
            cap = nc;
        }
        size_t want = cap - len - 1;
        size_t n = fread(buf + len, 1, want, f);
        len += n;
        if (len > max_bytes) {
            free(buf); fclose(f);
            snprintf(err, err_cap, "File exceeds the 100 MiB editor limit.");
            return false;
        }
        if (n < want) {
            if (ferror(f)) { free(buf); fclose(f); snprintf(err, err_cap, "Read error."); return false; }
            break;
        }
    }
    fclose(f);
    buf[len] = 0;
    *out_bytes = buf;
    *out_len = len;
    return true;
}

bool tf_editor_save_local_atomic(const char *path, const uint8_t *bytes, size_t len,
                                 const uint8_t *original, size_t original_len,
                                 char *err, size_t err_cap) {
    uint8_t *cur = NULL;
    size_t cur_len = 0;
    uint32_t mode = 0644;
    if (!read_local_regular(path, TF_EDITOR_LOCAL_LIMIT, &cur, &cur_len, &mode, err, err_cap))
        return false;
    bool matches = (cur_len == original_len) && (cur_len == 0 || memcmp(cur, original, cur_len) == 0);
    free(cur);
    if (!matches) {
        snprintf(err, err_cap, "File changed on disk since it was opened.");
        return false;
    }

    char dir[1024], uuid[37], temp[1200];
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *bs = strrchr(path, '\\');
    if (bs && (!slash || bs > slash)) slash = bs;
#endif
    if (slash) {
        size_t dl = (size_t)(slash - path);
        if (dl == 0) strcpy(dir, "/");
        else if (dl < sizeof dir) { memcpy(dir, path, dl); dir[dl] = '\0'; }
        else return false;
    } else {
        strcpy(dir, ".");
    }
    if (!tf_uuid_v4(uuid) || snprintf(temp, sizeof temp, "%s/.terminal-edit-%s", dir, uuid) >= (int)sizeof temp) {
        snprintf(err, err_cap, "Path too long for temporary save file.");
        return false;
    }

#ifdef _WIN32
    FILE *f = fopen(temp, "wb");
    if (!f) { snprintf(err, err_cap, "Couldn’t create temporary file."); return false; }
    bool ok = (len == 0 || fwrite(bytes, 1, len, f) == len);
    if (fclose(f) != 0) ok = false;
    if (ok && MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileA(temp);
    snprintf(err, err_cap, "Couldn’t replace file on disk.");
    return false;
#else
    int fd = open(temp, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) { snprintf(err, err_cap, "Couldn’t create temporary file."); return false; }
    FILE *f = fdopen(fd, "wb");
    if (!f) { close(fd); unlink(temp); return false; }
    bool ok = (len == 0 || fwrite(bytes, 1, len, f) == len);
    if (ok) {
        fflush(f);
        fchmod(fileno(f), (mode_t)mode);
        fsync(fileno(f));
    }
    if (fclose(f) != 0) ok = false;
    if (ok && rename(temp, path) == 0) return true;
    unlink(temp);
    snprintf(err, err_cap, "Couldn’t replace file on disk.");
    return false;
#endif
}

/* ------------------------------------------------------------------------ */
/* Editor state & async worker                                              */
/* ------------------------------------------------------------------------ */

typedef enum {
    ED_JOB_LOAD = 0,
    ED_JOB_SAVE,
} ed_job_kind;

struct tf_file_editor {
    bool open;
    bool remote;
    bool busy;
    bool load_failed;
    bool dirty;
    bool confirm_discard;
    uint64_t revision;

    char path[1024];
    char lang[32];
    tf_line_ending eol;
    tf_ssh_profile ssh_profile;
    tf_sftp_conn *sftp_conn; /* borrowed from tab's browser while open */

    /* Editable NUL-terminated LF buffer for cui_code_editor */
    char *buf;
    size_t cap;
    /* Original raw bytes on disk for conflict detection & dirty comparison */
    uint8_t *original;
    size_t original_len;

    char error_msg[256];

#ifdef _WIN32
    CRITICAL_SECTION lock;
#else
    pthread_mutex_t lock;
#endif
    bool has_res;
    uint64_t res_rev;
    ed_job_kind res_kind;
    bool res_ok;
    uint8_t *res_bytes;
    size_t res_len;
    char res_err[256];
};

typedef struct {
    tf_file_editor *ed;
    uint64_t rev;
    ed_job_kind kind;
    bool remote;
    tf_sftp_conn *conn;
    char path[1024];
    uint8_t *save_bytes;
    size_t save_len;
    uint8_t *orig_bytes;
    size_t orig_len;
} ed_worker_args;

static void ed_lock(tf_file_editor *ed) {
#ifdef _WIN32
    EnterCriticalSection(&ed->lock);
#else
    pthread_mutex_lock(&ed->lock);
#endif
}

static void ed_unlock(tf_file_editor *ed) {
#ifdef _WIN32
    LeaveCriticalSection(&ed->lock);
#else
    pthread_mutex_unlock(&ed->lock);
#endif
}

#ifdef _WIN32
static DWORD WINAPI ed_worker_proc(LPVOID param) {
#else
static void *ed_worker_proc(void *param) {
#endif
    ed_worker_args *a = (ed_worker_args *)param;
    tf_file_editor *ed = a->ed;
    bool ok = false;
    uint8_t *bytes = NULL;
    size_t len = 0;
    char err[256] = {0};

    if (a->kind == ED_JOB_LOAD) {
        if (a->remote) {
            ok = tf_sftp_read_file(a->conn, a->path, TF_EDITOR_REMOTE_LIMIT, &bytes, &len, NULL, err, sizeof err);
        } else {
            ok = read_local_regular(a->path, TF_EDITOR_LOCAL_LIMIT, &bytes, &len, NULL, err, sizeof err);
        }
        if (ok && !tf_editor_is_valid_text(bytes, len)) {
            free(bytes);
            bytes = NULL;
            len = 0;
            ok = false;
            snprintf(err, sizeof err, "Only UTF-8 plain text files can be opened in the editor.");
        }
    } else {
        if (a->remote) {
            ok = tf_sftp_save_file(a->conn, a->path, a->save_bytes, a->save_len,
                                   a->orig_bytes, a->orig_len, TF_EDITOR_REMOTE_LIMIT, err, sizeof err);
        } else {
            ok = tf_editor_save_local_atomic(a->path, a->save_bytes, a->save_len,
                                             a->orig_bytes, a->orig_len, err, sizeof err);
        }
        if (ok) {
            bytes = a->save_bytes;
            len = a->save_len;
            a->save_bytes = NULL;
        }
    }

    ed_lock(ed);
    if (a->rev == ed->revision) {
        free(ed->res_bytes);
        ed->has_res = true;
        ed->res_rev = a->rev;
        ed->res_kind = a->kind;
        ed->res_ok = ok;
        ed->res_bytes = bytes;
        ed->res_len = len;
        snprintf(ed->res_err, sizeof ed->res_err, "%s", err);
    } else {
        free(bytes);
    }
    ed_unlock(ed);

    cui_app *app = cui_app_current();
    if (app) cui_app_wakeup(app);

    free(a->save_bytes);
    free(a->orig_bytes);
    free(a);
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

static bool ed_spawn(tf_file_editor *ed, ed_job_kind kind,
                     const uint8_t *save_bytes, size_t save_len) {
    ed_worker_args *a = (ed_worker_args *)calloc(1, sizeof *a);
    if (!a) return false;
    a->ed = ed;
    a->rev = ++ed->revision;
    a->kind = kind;
    a->remote = ed->remote;
    a->conn = ed->sftp_conn;
    snprintf(a->path, sizeof a->path, "%s", ed->path);
    if (kind == ED_JOB_SAVE) {
        a->save_bytes = (uint8_t *)malloc(save_len + 1);
        a->orig_bytes = (uint8_t *)malloc(ed->original_len + 1);
        if (!a->save_bytes || !a->orig_bytes) {
            free(a->save_bytes);
            free(a->orig_bytes);
            free(a);
            return false;
        }
        if (save_len > 0) memcpy(a->save_bytes, save_bytes, save_len);
        a->save_bytes[save_len] = 0;
        a->save_len = save_len;
        if (ed->original_len > 0) memcpy(a->orig_bytes, ed->original, ed->original_len);
        a->orig_bytes[ed->original_len] = 0;
        a->orig_len = ed->original_len;
    }
    ed->busy = true;
    ed->error_msg[0] = '\0';

#ifdef _WIN32
    HANDLE th = CreateThread(NULL, 0, ed_worker_proc, a, 0, NULL);
    if (!th) { free(a->save_bytes); free(a->orig_bytes); free(a); ed->busy = false; return false; }
    CloseHandle(th);
#else
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&th, &attr, ed_worker_proc, a);
    pthread_attr_destroy(&attr);
    if (rc != 0) { free(a->save_bytes); free(a->orig_bytes); free(a); ed->busy = false; return false; }
#endif
    return true;
}

tf_file_editor *tf_file_editor_create(void) {
    tf_file_editor *ed = (tf_file_editor *)calloc(1, sizeof *ed);
    if (!ed) return NULL;
#ifdef _WIN32
    InitializeCriticalSection(&ed->lock);
#else
    pthread_mutex_init(&ed->lock, NULL);
#endif
    return ed;
}

void tf_file_editor_destroy(tf_file_editor *ed) {
    if (!ed) return;
    ed->revision++;
    free(ed->buf);
    free(ed->original);
    free(ed->res_bytes);
#ifdef _WIN32
    DeleteCriticalSection(&ed->lock);
#else
    pthread_mutex_destroy(&ed->lock);
#endif
    free(ed);
}

bool tf_file_editor_is_open(const tf_file_editor *ed) { return ed && ed->open; }
bool tf_file_editor_is_dirty(const tf_file_editor *ed) { return ed && ed->open && ed->dirty; }

bool tf_file_editor_prevent_close(tf_file_editor *ed) {
    if (!ed || !ed->open) return false;
    if (ed->busy) return true;
    if (ed->dirty) {
        ed->confirm_discard = true;
        return true;
    }
    return false;
}

static bool open_common(tf_file_editor *ed, bool remote, const tf_ssh_profile *profile,
                        tf_sftp_conn *conn, const char *path) {
    if (!ed || !path || !path[0] || ed->open) return false;
    free(ed->buf);
    free(ed->original);
    ed->buf = (char *)calloc(1, 65536);
    ed->cap = ed->buf ? 65536 : 0;
    ed->original = NULL;
    ed->original_len = 0;

    ed->open = true;
    ed->remote = remote;
    ed->load_failed = false;
    ed->dirty = false;
    ed->confirm_discard = false;
    ed->error_msg[0] = '\0';
    snprintf(ed->path, sizeof ed->path, "%s", path);
    snprintf(ed->lang, sizeof ed->lang, "%s", tf_editor_detect_lang(path));
    ed->eol = TF_EOL_LF;
    if (remote && profile) ed->ssh_profile = *profile;
    ed->sftp_conn = remote ? conn : NULL;

    return ed_spawn(ed, ED_JOB_LOAD, NULL, 0);
}

bool tf_file_editor_open_local(tf_file_editor *ed, const char *path) {
    return open_common(ed, false, NULL, NULL, path);
}

bool tf_file_editor_open_remote(tf_file_editor *ed, const tf_ssh_profile *profile,
                                tf_sftp_conn *conn, const char *remote_path) {
    return open_common(ed, true, profile, conn, remote_path);
}

void tf_file_editor_open_picker(tf_file_editor *ed) {
    if (!ed || ed->open) return;
    char path[4096];
    bool native = false;
    bool ok = app_native_file_dialog(APP_FILE_OPEN, "Open local file", NULL, NULL, NULL,
                                     path, sizeof path, &native);
    if (native) {
        cui_ctx *ui = cui_app_ui(NULL);
        if (ui) {
            cui_input_focus(ui, false);
            cui_input_focus(ui, true);
            cui_input_mouse_leave(ui);
            cui_request_redraw(ui);
        }
    } else {
        ok = cui_app_file_dialog(NULL, &(cui_file_dialog_opts){
            .kind = CUI_FILE_OPEN,
            .title = "Open local file",
        }, path, sizeof path);
    }
    if (ok) tf_file_editor_open_local(ed, path);
}

static void close_editor(tf_file_editor *ed) {
    ed->revision++;
    ed->open = false;
    ed->busy = false;
    ed->dirty = false;
    ed->confirm_discard = false;
    ed->sftp_conn = NULL;
    free(ed->buf); ed->buf = NULL; ed->cap = 0;
    free(ed->original); ed->original = NULL; ed->original_len = 0;
}

static void trigger_save(tf_file_editor *ed) {
    if (!ed || !ed->open || ed->busy || ed->load_failed || !ed->dirty || !ed->buf) return;
    size_t enc_len = 0;
    uint8_t *enc = tf_editor_encode_eol(ed->buf, strlen(ed->buf), ed->eol, &enc_len);
    if (!enc) return;
    size_t limit = ed->remote ? TF_EDITOR_REMOTE_LIMIT : TF_EDITOR_LOCAL_LIMIT;
    if (enc_len > limit) {
        free(enc);
        snprintf(ed->error_msg, sizeof ed->error_msg, "File exceeds maximum editor size limit.");
        return;
    }
    ed_spawn(ed, ED_JOB_SAVE, enc, enc_len);
    free(enc);
}

static void poll_editor_result(tf_file_editor *ed) {
    ed_lock(ed);
    if (!ed->has_res) { ed_unlock(ed); return; }
    bool match = (ed->res_rev == ed->revision);
    ed_job_kind kind = ed->res_kind;
    bool ok = ed->res_ok;
    uint8_t *bytes = ed->res_bytes;
    size_t len = ed->res_len;
    ed->res_bytes = NULL;
    ed->res_len = 0;
    char err[256];
    snprintf(err, sizeof err, "%s", ed->res_err);
    ed->has_res = false;
    ed_unlock(ed);

    if (!match) { free(bytes); return; }
    ed->busy = false;
    if (!ok) {
        free(bytes);
        snprintf(ed->error_msg, sizeof ed->error_msg, "%s", err[0] ? err : "File operation failed.");
        if (kind == ED_JOB_LOAD) ed->load_failed = true;
        return;
    }
    ed->error_msg[0] = '\0';
    if (kind == ED_JOB_LOAD) {
        ed->eol = tf_editor_detect_eol(bytes, len);
        size_t lf_len = 0;
        char *lf = tf_editor_normalize_lf(bytes, len, &lf_len);
        if (!lf) {
            free(bytes);
            ed->load_failed = true;
            snprintf(ed->error_msg, sizeof ed->error_msg, "Out of memory opening file.");
            return;
        }
        size_t need_cap = lf_len + 65536;
        char *grown = (char *)realloc(lf, need_cap);
        free(ed->buf);
        ed->buf = grown ? grown : lf;
        ed->cap = grown ? need_cap : (lf_len + 1);
        free(ed->original);
        ed->original = bytes;
        ed->original_len = len;
        ed->dirty = false;
        ed->load_failed = false;
    } else {
        free(ed->original);
        ed->original = bytes;
        ed->original_len = len;
        ed->dirty = false;
        ed->confirm_discard = false;
    }
}

void tf_file_editor_draw(tf_file_editor *ed, cui_ctx *ui) {
    if (!ed || !ed->open || !ui) return;
    poll_editor_result(ed);

    /* Ensure headroom in editing buffer so cui_code_editor doesn't refuse keystrokes */
    if (ed->buf && !ed->busy && !ed->load_failed) {
        size_t cur_len = strlen(ed->buf);
        size_t limit = ed->remote ? TF_EDITOR_REMOTE_LIMIT : TF_EDITOR_LOCAL_LIMIT;
        if (cur_len + 4096 >= ed->cap && ed->cap < limit) {
            size_t nc = ed->cap * 2;
            if (nc > limit) nc = limit;
            char *nb = (char *)realloc(ed->buf, nc);
            if (nb) { ed->buf = nb; ed->cap = nc; }
        }
    }

    const char *fname = strrchr(ed->path, '/');
#ifdef _WIN32
    const char *bs = strrchr(ed->path, '\\');
    if (bs && (!fname || bs > fname)) fname = bs;
#endif
    fname = (fname && fname[1]) ? fname + 1 : ed->path;

    cui_vec2 win = cui_app_size(NULL);
    float dlg_w = (win.x > 240.0f ? win.x - 60.0f : 860.0f);
    if (dlg_w > 1040.0f) dlg_w = 1040.0f;
    float ed_h = (win.y > 320.0f ? win.y - 220.0f : 380.0f);
    if (ed_h < 220.0f) ed_h = 220.0f;

    /* Cmd/Ctrl+S saves inside editor */
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_S)) {
        cui_key_consume(ui, CUI_KEY_S);
        cui_input_text_consume(ui);
        trigger_save(ed);
    }

    bool mopen = true;
    cui_dialog(ui, fname, &mopen, .width = dlg_w, .persistent = ed->busy) {
        /* Header: path + live stats */
        size_t cur_len = ed->buf ? strlen(ed->buf) : 0;
        size_t line_count = 1;
        size_t crlf_extra = 0;
        if (ed->buf) {
            for (size_t i = 0; i < cur_len; ++i) {
                if (ed->buf[i] == '\n') { line_count++; if (ed->eol == TF_EOL_CRLF) crlf_extra++; }
            }
        }
        const char *eol_str = ed->eol == TF_EOL_CRLF ? "CRLF" : (ed->eol == TF_EOL_CR ? "CR" : "LF");
        const char *state_str = ed->busy ? "Working…"
                              : ed->load_failed ? "File unavailable"
                              : ed->dirty ? "Unsaved" : "Saved";
        char meta[192];
        snprintf(meta, sizeof meta, "%zu bytes · %zu lines · %s · %s · %s",
                 cur_len + crlf_extra, line_count, ed->lang, eol_str, state_str);

        cui_row(ui, .width = CUI_FILL, .gap = 12, .align = CUI_ALIGN_CENTER) {
            cui_text(ui, ed->path, .size = 12.0f, .color = CUI_COLOR_TEXT_MUTED,
                     .width = CUI_GROW(1), .nowrap = true);
            cui_text(ui, meta, .size = 12.0f, .color = CUI_COLOR_TEXT_SECONDARY);
        }

        if (ed->error_msg[0]) {
            cui_banner(ui, ed->error_msg, NULL, .tone = CUI_TONE_DANGER);
        }

        /* Code editor body */
        if (ed->buf) {
            cui_code_editor_result cr = cui_code_editor(ui, "tf-file-editor", ed->buf, ed->cap,
                                                        .lang = ed->lang,
                                                        .width = CUI_FILL,
                                                        .height = ed_h,
                                                        .read_only = ed->busy || ed->load_failed);
            if (cr.changed && !ed->busy && !ed->load_failed) {
                /* Compare encoded bytes against original baseline so undo restores clean state */
                size_t elen = 0;
                uint8_t *enc = tf_editor_encode_eol(ed->buf, strlen(ed->buf), ed->eol, &elen);
                if (enc) {
                    ed->dirty = (elen != ed->original_len) ||
                                (elen > 0 && memcmp(enc, ed->original, elen) != 0);
                    free(enc);
                } else {
                    ed->dirty = true;
                }
            }
        }

        /* Footer: either Discard confirmation or Cancel / Save */
        cui_dialog_footer(ui) {
            if (ed->confirm_discard) {
                cui_text(ui, "Discard unsaved changes?", .font = CUI_FONT_MEDIUM);
                cui_spacer(ui);
                if (cui_button(ui, "Keep editing", .variant = CUI_BUTTON_GHOST)) {
                    ed->confirm_discard = false;
                }
                if (cui_button(ui, "Discard", .variant = CUI_BUTTON_DANGER)) {
                    close_editor(ed);
                }
            } else {
                if (cui_button(ui, "Cancel", .variant = CUI_BUTTON_GHOST, .disabled = ed->busy)) {
                    if (ed->dirty) ed->confirm_discard = true;
                    else close_editor(ed);
                }
                if (cui_button(ui, "Save", .icon = CUI_ICON_SAVE,
                               .variant = CUI_BUTTON_PRIMARY,
                               .disabled = ed->busy || ed->load_failed || !ed->dirty)) {
                    trigger_save(ed);
                }
            }
        }
    }

    if (!mopen && ed->open) {
        if (ed->busy) {
            /* Keep open while saving */
        } else if (ed->dirty) {
            ed->confirm_discard = true;
        } else {
            close_editor(ed);
        }
    }
}
