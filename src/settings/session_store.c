#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "session_store.h"
#include "aead_gcm.h"
#include "settings.h"
#include <yyjson.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <pthread.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap > 0) snprintf(err, cap, "%s", msg ? msg : "");
}

static char *dup_str(const char *s, size_t len) {
    char *p = (char *)malloc(len + 1);
    if (!p) return NULL;
    if (len > 0) memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

static void free_tab(tf_tab_snapshot *t) {
    if (!t) return;
    for (int i = 0; i < t->output_count; ++i) free(t->output[i]);
    free(t->output);
    t->output = NULL;
    t->output_count = 0;
}

void tf_session_snapshot_init(tf_session_snapshot *snap) {
    if (!snap) return;
    memset(snap, 0, sizeof *snap);
    snap->version = TF_SESSION_VERSION;
}

void tf_session_snapshot_free(tf_session_snapshot *snap) {
    if (!snap) return;
    for (int i = 0; i < snap->tab_count; ++i) free_tab(&snap->tabs[i]);
    free(snap->tabs);
    snap->tabs = NULL;
    snap->tab_count = 0;
    snap->tab_cap = 0;
}

bool tf_session_snapshot_add_tab(tf_session_snapshot *snap, const tf_tab_snapshot *tab) {
    if (!snap || !tab) return false;
    if (snap->tab_count >= snap->tab_cap) {
        int nc = snap->tab_cap ? snap->tab_cap * 2 : 4;
        tf_tab_snapshot *nt = (tf_tab_snapshot *)realloc(snap->tabs, (size_t)nc * sizeof(tf_tab_snapshot));
        if (!nt) return false;
        snap->tabs = nt;
        snap->tab_cap = nc;
    }
    tf_tab_snapshot dst = *tab;
    dst.output = NULL;
    dst.output_count = 0;
    if (tab->output_count > 0 && tab->output) {
        dst.output = (char **)calloc((size_t)tab->output_count, sizeof(char *));
        if (!dst.output) return false;
        for (int i = 0; i < tab->output_count; ++i) {
            const char *line = tab->output[i] ? tab->output[i] : "";
            dst.output[i] = dup_str(line, strlen(line));
            if (!dst.output[i]) {
                free_tab(&dst);
                return false;
            }
            dst.output_count++;
        }
    }
    snap->tabs[snap->tab_count++] = dst;
    return true;
}

static float clamp_finite(float v, float lo, float hi, float fallback) {
    if (!isfinite(v)) return fallback;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

bool tf_session_snapshot_validate(tf_session_snapshot *snap, char *err, size_t err_cap) {
    if (!snap) return false;
    if (snap->version != TF_SESSION_VERSION) {
        set_err(err, err_cap, "Unsupported terminal-session.json version");
        return false;
    }
    for (int i = 0; i < snap->tab_count; ++i) {
        tf_tab_snapshot *t = &snap->tabs[i];
        if (!tf_uuid_valid(t->id)) {
            set_err(err, err_cap, "Tab snapshot has invalid UUID");
            return false;
        }
        for (int j = 0; j < i; ++j) {
            if (strcmp(t->id, snap->tabs[j].id) == 0) {
                set_err(err, err_cap, "Duplicate tab ID in terminal-session.json");
                return false;
            }
        }
        if (t->kind == TF_TAB_SSH) {
            if (!tf_uuid_valid(t->profile_id)) {
                set_err(err, err_cap, "SSH tab snapshot has invalid profile_id");
                return false;
            }
            if (strchr(t->directory, '\n') || strchr(t->directory, '\r')) {
                set_err(err, err_cap, "SSH tab snapshot directory contains line breaks");
                return false;
            }
            /* SSH remote output is never persisted or restored. */
            free_tab(t);
        } else {
            /* Keep at most the last 500 output lines for local tabs. */
            if (t->output_count > TF_SESSION_MAX_OUTPUT_LINES) {
                int drop = t->output_count - TF_SESSION_MAX_OUTPUT_LINES;
                for (int k = 0; k < drop; ++k) free(t->output[k]);
                memmove(t->output, t->output + drop, (size_t)TF_SESSION_MAX_OUTPUT_LINES * sizeof(char *));
                t->output_count = TF_SESSION_MAX_OUTPUT_LINES;
            }
        }
        t->font_scale = clamp_finite(t->font_scale, TF_FONT_SCALE_MIN, TF_FONT_SCALE_MAX, 1.0f);
        if (!isfinite(t->scroll_offset) || t->scroll_offset < 0.0f) t->scroll_offset = 0.0f;
        t->browser_width = clamp_finite(t->browser_width, TF_BROWSER_WIDTH_MIN, TF_BROWSER_WIDTH_MAX, TF_BROWSER_WIDTH_DEFAULT);
    }

    if (snap->tab_count == 0) {
        snap->active_tab[0] = '\0';
    } else {
        bool found = false;
        for (int i = 0; i < snap->tab_count; ++i) {
            if (strcmp(snap->tabs[i].id, snap->active_tab) == 0) {
                found = true;
                break;
            }
        }
        if (!found) snprintf(snap->active_tab, sizeof snap->active_tab, "%s", snap->tabs[0].id);
    }
    return true;
}

static const char *json_cstr(yyjson_val *v, size_t *out_len) {
    if (!yyjson_is_str(v)) return NULL;
    const char *s = yyjson_get_str(v);
    size_t len = yyjson_get_len(v);
    if (!s || memchr(s, '\0', len)) return NULL;
    if (out_len) *out_len = len;
    return s;
}

bool tf_session_snapshot_load(const char *path, tf_session_snapshot *out,
                              bool *had_error, char *err, size_t err_cap) {
    if (had_error) *had_error = false;
    set_err(err, err_cap, "");
    if (!path || !*path || !out) return false;
    tf_session_snapshot_init(out);

    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errno == ENOENT) return false;
        if (had_error) *had_error = true;
        set_err(err, err_cap, "Could not open terminal-session.json");
        return false;
    }
    if (fseek(f, 0, SEEK_END) == 0) {
        long sz = ftell(f);
        if (sz > (long)TF_MAX_JSON_BYTES) {
            fclose(f);
            if (had_error) *had_error = true;
            set_err(err, err_cap, "terminal-session.json exceeds 16 MiB limit");
            return false;
        }
        rewind(f);
    }
    size_t cap = 4096, len = 0;
    char *raw = (char *)malloc(cap);
    if (!raw) { fclose(f); if (had_error) *had_error = true; return false; }
    for (;;) {
        if (len + 4096 > cap) {
            size_t nc = cap * 2;
            if (nc > (size_t)TF_MAX_JSON_BYTES + 2) nc = (size_t)TF_MAX_JSON_BYTES + 2;
            char *nb = (char *)realloc(raw, nc);
            if (!nb) { free(raw); fclose(f); if (had_error) *had_error = true; return false; }
            raw = nb;
            cap = nc;
        }
        size_t want = cap - len - 1;
        size_t n = fread(raw + len, 1, want, f);
        len += n;
        if (len > (size_t)TF_MAX_JSON_BYTES) {
            free(raw); fclose(f);
            if (had_error) *had_error = true;
            set_err(err, err_cap, "terminal-session.json exceeds 16 MiB limit");
            return false;
        }
        if (n < want) {
            if (ferror(f)) { free(raw); fclose(f); if (had_error) *had_error = true; return false; }
            break;
        }
    }
    fclose(f);
    raw[len] = '\0';

    yyjson_doc *doc = yyjson_read(raw, len, YYJSON_READ_ALLOW_BOM);
    free(raw);
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (had_error) *had_error = true;
        set_err(err, err_cap, "terminal-session.json is not a valid JSON object");
        return false;
    }

    yyjson_val *ver = yyjson_obj_get(root, "version");
    if (ver) {
        if (!yyjson_is_uint(ver) && !(yyjson_is_int(ver) && yyjson_get_sint(ver) >= 0)) {
            yyjson_doc_free(doc);
            if (had_error) *had_error = true;
            set_err(err, err_cap, "Invalid version in terminal-session.json");
            return false;
        }
        out->version = (uint32_t)yyjson_get_uint(ver);
    }

    size_t slen = 0;
    const char *s = json_cstr(yyjson_obj_get(root, "active_tab"), &slen);
    if (s && slen < sizeof out->active_tab) memcpy(out->active_tab, s, slen + 1);

    yyjson_val *tabs = yyjson_obj_get(root, "tabs");
    if (tabs && !yyjson_is_arr(tabs)) {
        yyjson_doc_free(doc);
        if (had_error) *had_error = true;
        set_err(err, err_cap, "tabs must be an array");
        return false;
    }
    if (tabs) {
        size_t idx = 0, max = 0;
        yyjson_val *item = NULL;
        yyjson_arr_foreach(tabs, idx, max, item) {
            if (!yyjson_is_obj(item)) {
                yyjson_doc_free(doc);
                tf_session_snapshot_free(out);
                if (had_error) *had_error = true;
                set_err(err, err_cap, "Invalid tab entry");
                return false;
            }
            tf_tab_snapshot t;
            memset(&t, 0, sizeof t);
            t.font_scale = 1.0f;
            t.browser_width = TF_BROWSER_WIDTH_DEFAULT;

            if ((s = json_cstr(yyjson_obj_get(item, "id"), &slen)) != NULL && slen < sizeof t.id)
                memcpy(t.id, s, slen + 1);

            yyjson_val *src = yyjson_obj_get(item, "source");
            if (yyjson_is_obj(src)) {
                const char *kind = json_cstr(yyjson_obj_get(src, "kind"), NULL);
                if (kind && strcmp(kind, "ssh") == 0) {
                    t.kind = TF_TAB_SSH;
                    if ((s = json_cstr(yyjson_obj_get(src, "profile_id"), &slen)) != NULL && slen < sizeof t.profile_id)
                        memcpy(t.profile_id, s, slen + 1);
                    if ((s = json_cstr(yyjson_obj_get(src, "directory"), &slen)) != NULL && slen < sizeof t.directory)
                        memcpy(t.directory, s, slen + 1);
                } else {
                    t.kind = TF_TAB_LOCAL;
                    if ((s = json_cstr(yyjson_obj_get(src, "directory"), &slen)) != NULL && slen < sizeof t.directory)
                        memcpy(t.directory, s, slen + 1);
                }
            }

            yyjson_val *v = yyjson_obj_get(item, "font_scale");
            if (yyjson_is_num(v)) t.font_scale = (float)yyjson_get_num(v);
            v = yyjson_obj_get(item, "scroll_offset");
            if (yyjson_is_num(v)) t.scroll_offset = (float)yyjson_get_num(v);
            yyjson_val *br = yyjson_obj_get(item, "browser");
            if (yyjson_is_obj(br)) {
                v = yyjson_obj_get(br, "width");
                if (yyjson_is_num(v)) t.browser_width = (float)yyjson_get_num(v);
            }

            yyjson_val *output = yyjson_obj_get(item, "output");
            if (t.kind == TF_TAB_LOCAL && yyjson_is_arr(output)) {
                size_t total = yyjson_arr_size(output);
                size_t start = total > TF_SESSION_MAX_OUTPUT_LINES ? total - TF_SESSION_MAX_OUTPUT_LINES : 0;
                size_t keep = total - start;
                if (keep > 0) {
                    t.output = (char **)calloc(keep, sizeof(char *));
                    if (t.output) {
                        size_t oi = 0, omax = 0;
                        yyjson_val *ov = NULL;
                        yyjson_arr_foreach(output, oi, omax, ov) {
                            if (oi < start) continue;
                            const char *line = json_cstr(ov, &slen);
                            if (!line) { line = ""; slen = 0; }
                            t.output[t.output_count] = dup_str(line, slen);
                            if (t.output[t.output_count]) t.output_count++;
                        }
                    }
                }
            }

            bool added = tf_session_snapshot_add_tab(out, &t);
            free_tab(&t);
            if (!added) {
                yyjson_doc_free(doc);
                tf_session_snapshot_free(out);
                if (had_error) *had_error = true;
                return false;
            }
        }
    }
    yyjson_doc_free(doc);

    if (!tf_session_snapshot_validate(out, err, err_cap)) {
        tf_session_snapshot_free(out);
        if (had_error) *had_error = true;
        return false;
    }
    return true;
}

bool tf_session_snapshot_write(const char *path, const tf_session_snapshot *snap) {
    if (!path || !*path || !snap) return false;
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (!doc) return false;
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);

    bool ok = root && yyjson_mut_obj_add_uint(doc, root, "version", snap->version);
    if (ok) {
        if (snap->active_tab[0])
            ok = yyjson_mut_obj_add_str(doc, root, "active_tab", snap->active_tab);
        else
            ok = yyjson_mut_obj_add_null(doc, root, "active_tab");
    }
    yyjson_mut_val *tabs = ok ? yyjson_mut_arr(doc) : NULL;
    ok = ok && tabs && yyjson_mut_obj_add_val(doc, root, "tabs", tabs);

    for (int i = 0; ok && i < snap->tab_count; ++i) {
        const tf_tab_snapshot *t = &snap->tabs[i];
        yyjson_mut_val *obj = yyjson_mut_obj(doc);
        yyjson_mut_val *src = yyjson_mut_obj(doc);
        yyjson_mut_val *out_arr = yyjson_mut_arr(doc);
        yyjson_mut_val *browser = yyjson_mut_obj(doc);
        ok = obj && src && out_arr && browser &&
             yyjson_mut_obj_add_str(doc, obj, "id", t->id);
        if (ok) {
            if (t->kind == TF_TAB_SSH) {
                ok = yyjson_mut_obj_add_str(doc, src, "kind", "ssh") &&
                     yyjson_mut_obj_add_str(doc, src, "profile_id", t->profile_id) &&
                     yyjson_mut_obj_add_str(doc, src, "directory", t->directory);
            } else {
                ok = yyjson_mut_obj_add_str(doc, src, "kind", "local") &&
                     (t->directory[0]
                          ? yyjson_mut_obj_add_str(doc, src, "directory", t->directory)
                          : yyjson_mut_obj_add_null(doc, src, "directory"));
            }
        }
        if (ok && t->kind == TF_TAB_LOCAL) {
            int start = t->output_count > TF_SESSION_MAX_OUTPUT_LINES
                            ? t->output_count - TF_SESSION_MAX_OUTPUT_LINES : 0;
            for (int k = start; ok && k < t->output_count; ++k) {
                ok = yyjson_mut_arr_add_str(doc, out_arr, t->output[k] ? t->output[k] : "");
            }
        }
        ok = ok &&
             yyjson_mut_obj_add_val(doc, obj, "source", src) &&
             yyjson_mut_obj_add_val(doc, obj, "output", out_arr) &&
             yyjson_mut_obj_add_real(doc, obj, "font_scale", round((double)t->font_scale * 100.0) / 100.0) &&
             yyjson_mut_obj_add_real(doc, obj, "scroll_offset", round((double)t->scroll_offset * 100.0) / 100.0) &&
             yyjson_mut_obj_add_real(doc, browser, "width", round((double)t->browser_width * 100.0) / 100.0) &&
             yyjson_mut_obj_add_val(doc, obj, "browser", browser) &&
             yyjson_mut_arr_append(tabs, obj);
    }

    bool saved = false;
    if (ok) {
        char temp[4096];
#ifdef _WIN32
        char uuid[37];
        if (tf_uuid_v4(uuid) && snprintf(temp, sizeof temp, "%s.%s.tmp", path, uuid) < (int)sizeof temp) {
            FILE *f = fopen(temp, "wb");
            bool w = f && yyjson_mut_write_fp(f, doc, YYJSON_WRITE_PRETTY_TWO_SPACES, NULL, NULL);
            if (f && fclose(f) != 0) w = false;
            if (w && MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING)) saved = true;
            else DeleteFileA(temp);
        }
#else
        int n = snprintf(temp, sizeof temp, "%s.XXXXXX", path);
        if (n > 0 && (size_t)n < sizeof temp) {
            int fd = mkstemp(temp);
            if (fd >= 0) {
                fchmod(fd, 0600);
                FILE *f = fdopen(fd, "wb");
                if (!f) close(fd);
                bool w = f && yyjson_mut_write_fp(f, doc, YYJSON_WRITE_PRETTY_TWO_SPACES, NULL, NULL);
                if (f && w) {
                    fflush(f);
                    fsync(fileno(f));
                }
                if (f && fclose(f) != 0) w = false;
                if (w && rename(temp, path) == 0) saved = true;
                else unlink(temp);
            }
        }
#endif
    }
    yyjson_mut_doc_free(doc);
    return saved;
}

/* ------------------------------------------------------------------------ */
/* Revision-ordered thread-safe session store                               */
/* ------------------------------------------------------------------------ */

struct tf_session_store {
    char path[4096];
    uint64_t next_rev;
    uint64_t last_written_rev;
#ifdef _WIN32
    CRITICAL_SECTION lock;
#else
    pthread_mutex_t lock;
#endif
};

tf_session_store *tf_session_store_create(const char *session_path) {
    if (!session_path || !*session_path) return NULL;
    tf_session_store *st = (tf_session_store *)calloc(1, sizeof *st);
    if (!st) return NULL;
    snprintf(st->path, sizeof st->path, "%s", session_path);
#ifdef _WIN32
    InitializeCriticalSection(&st->lock);
#else
    pthread_mutex_init(&st->lock, NULL);
#endif
    return st;
}

void tf_session_store_destroy(tf_session_store *store) {
    if (!store) return;
#ifdef _WIN32
    DeleteCriticalSection(&store->lock);
#else
    pthread_mutex_destroy(&store->lock);
#endif
    free(store);
}

uint64_t tf_session_store_next_revision(tf_session_store *store) {
    if (!store) return 0;
#ifdef _WIN32
    EnterCriticalSection(&store->lock);
    uint64_t rev = ++store->next_rev;
    LeaveCriticalSection(&store->lock);
#else
    pthread_mutex_lock(&store->lock);
    uint64_t rev = ++store->next_rev;
    pthread_mutex_unlock(&store->lock);
#endif
    return rev;
}

bool tf_session_store_save(tf_session_store *store, uint64_t revision, const tf_session_snapshot *snap) {
    if (!store || !snap) return false;
#ifdef _WIN32
    EnterCriticalSection(&store->lock);
    bool ok = true;
    if (revision > store->last_written_rev) {
        ok = tf_session_snapshot_write(store->path, snap);
        if (ok) store->last_written_rev = revision;
    }
    LeaveCriticalSection(&store->lock);
#else
    pthread_mutex_lock(&store->lock);
    bool ok = true;
    if (revision > store->last_written_rev) {
        ok = tf_session_snapshot_write(store->path, snap);
        if (ok) store->last_written_rev = revision;
    }
    pthread_mutex_unlock(&store->lock);
#endif
    return ok;
}
