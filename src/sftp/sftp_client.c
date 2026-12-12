#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "sftp_client.h"
#include "aead_gcm.h"
#include "platform.h"
#include "ssh.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <dirent.h>
#  include <fcntl.h>
#  include <poll.h>
#  include <pthread.h>
#  include <signal.h>
#  include <sys/stat.h>
#  include <sys/wait.h>
#  include <unistd.h>
#endif

/* SFTP v3 constants (draft-ietf-secsh-filexfer-02) */
enum {
    FXP_INIT     = 1,
    FXP_VERSION  = 2,
    FXP_OPEN     = 3,
    FXP_CLOSE    = 4,
    FXP_READ     = 5,
    FXP_WRITE    = 6,
    FXP_LSTAT    = 7,
    FXP_FSETSTAT = 10,
    FXP_OPENDIR  = 11,
    FXP_READDIR  = 12,
    FXP_REMOVE   = 13,
    FXP_MKDIR    = 14,
    FXP_RMDIR    = 15,
    FXP_REALPATH = 16,
    FXP_STAT     = 17,
    FXP_RENAME   = 18,
    FXP_STATUS   = 101,
    FXP_HANDLE   = 102,
    FXP_DATA     = 103,
    FXP_NAME     = 104,
    FXP_ATTRS    = 105,
    FXP_EXTENDED = 200,

    FX_OK                = 0,
    FX_EOF               = 1,
    FX_NO_SUCH_FILE      = 2,
    FX_PERMISSION_DENIED = 3,

    FXF_READ  = 0x00000001u,
    FXF_WRITE = 0x00000002u,
    FXF_CREAT = 0x00000008u,
    FXF_TRUNC = 0x00000010u,
    FXF_EXCL  = 0x00000020u,

    ATTR_SIZE        = 0x00000001u,
    ATTR_UIDGID      = 0x00000002u,
    ATTR_PERMISSIONS = 0x00000004u,
    ATTR_ACMODTIME   = 0x00000008u,
    ATTR_EXTENDED    = 0x80000000u,

    SFTP_IO_TIMEOUT_MS   = 30000,
    SFTP_IDLE_TIMEOUT_S  = 300,
};

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap > 0) snprintf(err, cap, "%s", msg ? msg : "");
}

/* ------------------------------------------------------------------------ */
/* Public entry & path helpers                                              */
/* ------------------------------------------------------------------------ */

bool tf_sftp_entry_is_dir(const tf_sftp_entry *e) {
    return e && ((e->permissions & 0170000u) == 0040000u);
}

bool tf_sftp_entry_is_symlink(const tf_sftp_entry *e) {
    return e && ((e->permissions & 0170000u) == 0120000u);
}

bool tf_sftp_entry_is_regular(const tf_sftp_entry *e) {
    return e && ((e->permissions & 0170000u) == 0100000u);
}

void tf_sftp_format_perms(uint32_t mode, char out[11]) {
    if (!out) return;
    uint32_t ft = mode & 0170000u;
    out[0] = (ft == 0040000u) ? 'd' : (ft == 0120000u) ? 'l' : '-';
    out[1] = (mode & 0400u) ? 'r' : '-';
    out[2] = (mode & 0200u) ? 'w' : '-';
    out[3] = (mode & 04000u) ? ((mode & 0100u) ? 's' : 'S') : ((mode & 0100u) ? 'x' : '-');
    out[4] = (mode & 0040u) ? 'r' : '-';
    out[5] = (mode & 0020u) ? 'w' : '-';
    out[6] = (mode & 02000u) ? ((mode & 0010u) ? 's' : 'S') : ((mode & 0010u) ? 'x' : '-');
    out[7] = (mode & 0004u) ? 'r' : '-';
    out[8] = (mode & 0002u) ? 'w' : '-';
    out[9] = (mode & 01000u) ? ((mode & 0001u) ? 't' : 'T') : ((mode & 0001u) ? 'x' : '-');
    out[10] = '\0';
}

void tf_sftp_format_size(uint64_t bytes, char out[32]) {
    if (!out) return;
    if (bytes < 1024u) {
        snprintf(out, 32, "%llu B", (unsigned long long)bytes);
    } else if (bytes < 1024u * 1024u) {
        snprintf(out, 32, "%.1f KiB", (double)bytes / 1024.0);
    } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        snprintf(out, 32, "%.1f MiB", (double)bytes / (1024.0 * 1024.0));
    } else {
        snprintf(out, 32, "%.2f GiB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    }
}

void tf_sftp_format_utc(uint32_t unix_sec, char out[32]) {
    if (!out) return;
    if (unix_sec == 0) {
        snprintf(out, 32, "Modified time unavailable");
        return;
    }
    /* Howard Hinnant civil-from-days algorithm (thread-safe, no gmtime). */
    int64_t secs = (int64_t)unix_sec;
    int64_t days = secs / 86400;
    int64_t rem = secs % 86400;
    int hour = (int)(rem / 3600);
    int min = (int)((rem % 3600) / 60);

    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp < 10 ? mp + 3 : mp - 9;
    y += (m <= 2);
    snprintf(out, 32, "%04lld-%02u-%02u %02d:%02d UTC", (long long)y, m, d, hour, min);
}

bool tf_sftp_child_path(const char *parent, const char *name, char *out, size_t out_cap) {
    if (!parent || parent[0] != '/' || !name || !name[0] || !out || out_cap < 3) return false;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return false;
    if (strchr(name, '/') != NULL) return false;
    size_t plen = strlen(parent);
    while (plen > 1 && parent[plen - 1] == '/') plen--;
    int n;
    if (plen == 1) n = snprintf(out, out_cap, "/%s", name);
    else n = snprintf(out, out_cap, "%.*s/%s", (int)plen, parent, name);
    return n > 0 && (size_t)n < out_cap;
}

bool tf_sftp_parent_path(const char *path, char *out, size_t out_cap) {
    if (!path || path[0] != '/' || !out || out_cap < 2) return false;
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/') len--;
    if (len == 1) {
        snprintf(out, out_cap, "/");
        return true;
    }
    while (len > 1 && path[len - 1] != '/') len--;
    if (len > 1) len--;
    if (len >= out_cap) return false;
    memcpy(out, path, len);
    out[len] = '\0';
    return true;
}

/* ------------------------------------------------------------------------ */
/* Coalesced TransferProgress                                               */
/* ------------------------------------------------------------------------ */

struct tf_sftp_progress {
#ifdef _WIN32
    CRITICAL_SECTION lock;
#else
    pthread_mutex_t lock;
#endif
    bool valid;
    char label[256];
    uint64_t done;
    uint64_t total;
};

tf_sftp_progress *tf_sftp_progress_create(void) {
    tf_sftp_progress *p = (tf_sftp_progress *)calloc(1, sizeof *p);
    if (!p) return NULL;
#ifdef _WIN32
    InitializeCriticalSection(&p->lock);
#else
    pthread_mutex_init(&p->lock, NULL);
#endif
    return p;
}

void tf_sftp_progress_destroy(tf_sftp_progress *p) {
    if (!p) return;
#ifdef _WIN32
    DeleteCriticalSection(&p->lock);
#else
    pthread_mutex_destroy(&p->lock);
#endif
    free(p);
}

void tf_sftp_progress_update(tf_sftp_progress *p, const char *label, uint64_t done, uint64_t total) {
    if (!p) return;
#ifdef _WIN32
    EnterCriticalSection(&p->lock);
#else
    pthread_mutex_lock(&p->lock);
#endif
    p->valid = true;
    snprintf(p->label, sizeof p->label, "%s", label ? label : "");
    p->done = done;
    p->total = total;
#ifdef _WIN32
    LeaveCriticalSection(&p->lock);
#else
    pthread_mutex_unlock(&p->lock);
#endif
}

bool tf_sftp_progress_read(tf_sftp_progress *p, char *label_out, size_t label_cap,
                           int *pct_out, uint64_t *done_out, uint64_t *total_out) {
    if (!p) return false;
#ifdef _WIN32
    EnterCriticalSection(&p->lock);
#else
    pthread_mutex_lock(&p->lock);
#endif
    bool ok = p->valid;
    if (ok) {
        if (label_out && label_cap > 0) snprintf(label_out, label_cap, "%s", p->label);
        if (done_out) *done_out = p->done;
        if (total_out) *total_out = p->total;
        if (pct_out) {
            int pct = 100;
            if (p->total > 0) {
                uint64_t d = p->done > p->total ? p->total : p->done;
                pct = (int)((double)d * 100.0 / (double)p->total);
                if (pct > 100) pct = 100;
            }
            *pct_out = pct;
        }
    }
#ifdef _WIN32
    LeaveCriticalSection(&p->lock);
#else
    pthread_mutex_unlock(&p->lock);
#endif
    return ok;
}

/* ------------------------------------------------------------------------ */
/* Binary packet buffer helpers                                             */
/* ------------------------------------------------------------------------ */

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} pkt_writer;

static bool pw_reserve(pkt_writer *w, size_t extra) {
    if (w->len + extra <= w->cap) return true;
    size_t nc = w->cap ? w->cap * 2 : 256;
    while (nc < w->len + extra) nc *= 2;
    uint8_t *nd = (uint8_t *)realloc(w->data, nc);
    if (!nd) return false;
    w->data = nd;
    w->cap = nc;
    return true;
}

static bool pw_u8(pkt_writer *w, uint8_t v) {
    if (!pw_reserve(w, 1)) return false;
    w->data[w->len++] = v;
    return true;
}

static bool pw_u32(pkt_writer *w, uint32_t v) {
    if (!pw_reserve(w, 4)) return false;
    w->data[w->len++] = (uint8_t)(v >> 24);
    w->data[w->len++] = (uint8_t)(v >> 16);
    w->data[w->len++] = (uint8_t)(v >> 8);
    w->data[w->len++] = (uint8_t)v;
    return true;
}

static bool pw_u64(pkt_writer *w, uint64_t v) {
    return pw_u32(w, (uint32_t)(v >> 32)) && pw_u32(w, (uint32_t)v);
}

static bool pw_bytes(pkt_writer *w, const uint8_t *b, uint32_t n) {
    if (!pw_u32(w, n) || !pw_reserve(w, n)) return false;
    if (n > 0) memcpy(w->data + w->len, b, n);
    w->len += n;
    return true;
}

static bool pw_str(pkt_writer *w, const char *s) {
    return pw_bytes(w, (const uint8_t *)s, (uint32_t)strlen(s));
}

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
} pkt_reader;

static bool pr_u8(pkt_reader *r, uint8_t *out) {
    if (r->pos + 1 > r->len) return false;
    *out = r->data[r->pos++];
    return true;
}

static bool pr_u32(pkt_reader *r, uint32_t *out) {
    if (r->pos + 4 > r->len) return false;
    const uint8_t *p = r->data + r->pos;
    *out = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    r->pos += 4;
    return true;
}

static bool pr_u64(pkt_reader *r, uint64_t *out) {
    uint32_t hi = 0, lo = 0;
    if (!pr_u32(r, &hi) || !pr_u32(r, &lo)) return false;
    *out = ((uint64_t)hi << 32) | lo;
    return true;
}

static bool pr_bytes(pkt_reader *r, const uint8_t **out, uint32_t *out_len) {
    uint32_t n = 0;
    if (!pr_u32(r, &n) || r->pos + n > r->len) return false;
    *out = r->data + r->pos;
    *out_len = n;
    r->pos += n;
    return true;
}

typedef struct {
    uint32_t flags;
    uint64_t size;
    uint32_t permissions;
    uint32_t modified;
} sftp_attrs;

static bool pr_attrs(pkt_reader *r, sftp_attrs *a) {
    memset(a, 0, sizeof *a);
    if (!pr_u32(r, &a->flags)) return false;
    if ((a->flags & ~0x8000000fu) != 0) return false;
    if (a->flags & ATTR_SIZE) { if (!pr_u64(r, &a->size)) return false; }
    if (a->flags & ATTR_UIDGID) {
        uint32_t u = 0, g = 0;
        if (!pr_u32(r, &u) || !pr_u32(r, &g)) return false;
    }
    if (a->flags & ATTR_PERMISSIONS) { if (!pr_u32(r, &a->permissions)) return false; }
    if (a->flags & ATTR_ACMODTIME) {
        uint32_t atime = 0;
        if (!pr_u32(r, &atime) || !pr_u32(r, &a->modified)) return false;
    }
    if (a->flags & ATTR_EXTENDED) {
        uint32_t count = 0;
        if (!pr_u32(r, &count) || count > 4096) return false;
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t *k = NULL, *v = NULL;
            uint32_t kl = 0, vl = 0;
            if (!pr_bytes(r, &k, &kl) || !pr_bytes(r, &v, &vl)) return false;
        }
    }
    return true;
}

/* ------------------------------------------------------------------------ */
/* SFTP child process + transport                                           */
/* ------------------------------------------------------------------------ */

typedef struct {
#ifdef _WIN32
    HANDLE proc;
    HANDLE in_w;
    HANDLE out_r;
#else
    pid_t pid;
    int in_fd;
    int out_fd;
    int err_fd;
#endif
    uint32_t next_id;
    bool posix_rename;
    bool healthy;
    time_t last_used;
    char stderr_buf[8192];
    size_t stderr_len;
} sftp_client;

struct tf_sftp_conn {
#ifdef _WIN32
    CRITICAL_SECTION op_lock;
    CRITICAL_SECTION proc_lock;
    HANDLE active_proc;
#else
    pthread_mutex_t op_lock;
    pthread_mutex_t proc_lock;
    pid_t active_pid;
#endif
    tf_ssh_profile profile;
    sftp_client *client;
    unsigned owners;
    unsigned workers;
    bool cancelled;
};

static void lock_op(tf_sftp_conn *c) {
#ifdef _WIN32
    EnterCriticalSection(&c->op_lock);
#else
    pthread_mutex_lock(&c->op_lock);
#endif
}

static void unlock_op(tf_sftp_conn *c) {
#ifdef _WIN32
    LeaveCriticalSection(&c->op_lock);
#else
    pthread_mutex_unlock(&c->op_lock);
#endif
}

static void lock_proc(tf_sftp_conn *conn) {
#ifdef _WIN32
    EnterCriticalSection(&conn->proc_lock);
#else
    pthread_mutex_lock(&conn->proc_lock);
#endif
}

static void unlock_proc(tf_sftp_conn *conn) {
#ifdef _WIN32
    LeaveCriticalSection(&conn->proc_lock);
#else
    pthread_mutex_unlock(&conn->proc_lock);
#endif
}

static bool conn_cancelled(tf_sftp_conn *conn) {
    lock_proc(conn);
    bool cancelled = conn->cancelled;
    unlock_proc(conn);
    return cancelled;
}

static void drain_stderr(sftp_client *cl) {
#ifndef _WIN32
    if (!cl || cl->err_fd < 0) return;
    char tmp[512];
    for (;;) {
        ssize_t n = read(cl->err_fd, tmp, sizeof tmp);
        if (n <= 0) break;
        size_t avail = sizeof(cl->stderr_buf) - 1 - cl->stderr_len;
        size_t take = (size_t)n < avail ? (size_t)n : avail;
        if (take > 0) {
            memcpy(cl->stderr_buf + cl->stderr_len, tmp, take);
            cl->stderr_len += take;
            cl->stderr_buf[cl->stderr_len] = '\0';
        }
    }
#else
    (void)cl;
#endif
}

static void sftp_client_destroy(tf_sftp_conn *conn, sftp_client *cl) {
    if (!cl) return;
    lock_proc(conn);
#ifdef _WIN32
    if (conn->active_proc == cl->proc) conn->active_proc = NULL;
    unlock_proc(conn);
    if (cl->in_w) CloseHandle(cl->in_w);
    if (cl->out_r) CloseHandle(cl->out_r);
    if (cl->proc) {
        TerminateProcess(cl->proc, 1);
        WaitForSingleObject(cl->proc, 2000);
        CloseHandle(cl->proc);
    }
#else
    if (conn->active_pid == cl->pid) conn->active_pid = 0;
    unlock_proc(conn);
    if (cl->in_fd >= 0) close(cl->in_fd);
    if (cl->out_fd >= 0) close(cl->out_fd);
    if (cl->err_fd >= 0) close(cl->err_fd);
    if (cl->pid > 0) {
        kill(cl->pid, SIGTERM);
        int status = 0;
        bool reaped = false;
        for (int i = 0; i < 10; ++i) {
            if (waitpid(cl->pid, &status, WNOHANG) != 0) { reaped = true; break; }
            struct timespec ts = { 0, 10000000 };
            nanosleep(&ts, NULL);
        }
        if (!reaped) {
            kill(cl->pid, SIGKILL);
            waitpid(cl->pid, &status, 0);
        }
    }
#endif
    free(cl);
}

static bool io_write_all(sftp_client *cl, const uint8_t *buf, size_t len) {
#ifdef _WIN32
    size_t off = 0;
    while (off < len) {
        DWORD written = 0;
        if (!WriteFile(cl->in_w, buf + off, (DWORD)(len - off), &written, NULL) || written == 0)
            return false;
        off += written;
    }
    return true;
#else
    size_t off = 0;
    while (off < len) {
        struct pollfd pfd = { cl->in_fd, POLLOUT, 0 };
        int rc = poll(&pfd, 1, SFTP_IO_TIMEOUT_MS);
        if (rc < 0 && errno == EINTR) continue;
        if (rc <= 0) return false;
        ssize_t n = write(cl->in_fd, buf + off, len - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        off += (size_t)n;
    }
    return true;
#endif
}

static bool io_read_exact(sftp_client *cl, uint8_t *buf, size_t len) {
#ifdef _WIN32
    size_t off = 0;
    while (off < len) {
        DWORD got = 0;
        if (!ReadFile(cl->out_r, buf + off, (DWORD)(len - off), &got, NULL) || got == 0)
            return false;
        off += got;
    }
    return true;
#else
    size_t off = 0;
    while (off < len) {
        drain_stderr(cl);
        struct pollfd pfd = { cl->out_fd, POLLIN, 0 };
        int rc = poll(&pfd, 1, SFTP_IO_TIMEOUT_MS);
        if (rc < 0 && errno == EINTR) continue;
        if (rc <= 0) return false;
        ssize_t n = read(cl->out_fd, buf + off, len - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        off += (size_t)n;
    }
    return true;
#endif
}

static bool sftp_send_pkt(sftp_client *cl, const pkt_writer *w) {
    if (w->len == 0 || w->len > TF_SFTP_MAX_PACKET) return false;
    uint8_t hdr[4];
    uint32_t n = (uint32_t)w->len;
    hdr[0] = (uint8_t)(n >> 24);
    hdr[1] = (uint8_t)(n >> 16);
    hdr[2] = (uint8_t)(n >> 8);
    hdr[3] = (uint8_t)n;
    return io_write_all(cl, hdr, 4) && io_write_all(cl, w->data, w->len);
}

static bool sftp_recv_pkt(sftp_client *cl, uint8_t **out_buf, size_t *out_len) {
    *out_buf = NULL;
    *out_len = 0;
    uint8_t hdr[4];
    if (!io_read_exact(cl, hdr, 4)) return false;
    uint32_t n = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) | ((uint32_t)hdr[2] << 8) | hdr[3];
    if (n < 1 || n > TF_SFTP_MAX_PACKET) return false;
    uint8_t *buf = (uint8_t *)malloc(n);
    if (!buf) return false;
    if (!io_read_exact(cl, buf, n)) {
        free(buf);
        return false;
    }
    *out_buf = buf;
    *out_len = n;
    return true;
}

static void format_transport_err(sftp_client *cl, const char *fallback, char *err, size_t cap) {
    drain_stderr(cl);
    if (cl && cl->stderr_len > 0) {
        /* Trim trailing whitespace from stderr for clean UI error message. */
        size_t len = cl->stderr_len;
        while (len > 0 && isspace((unsigned char)cl->stderr_buf[len - 1])) len--;
        if (len > 0) {
            snprintf(err, cap, "%.*s", (int)len, cl->stderr_buf);
            return;
        }
    }
    set_err(err, cap, fallback);
}

static bool sftp_rpc(sftp_client *cl, const pkt_writer *req, uint32_t expected_id,
                     uint8_t *out_type, uint8_t **out_body, size_t *out_len,
                     bool *transport_broken, char *err, size_t err_cap) {
    *transport_broken = false;
    *out_body = NULL;
    *out_len = 0;
    if (!sftp_send_pkt(cl, req)) {
        cl->healthy = false;
        *transport_broken = true;
        format_transport_err(cl, "SFTP connection closed while sending request", err, err_cap);
        return false;
    }
    uint8_t *raw = NULL;
    size_t raw_len = 0;
    if (!sftp_recv_pkt(cl, &raw, &raw_len)) {
        cl->healthy = false;
        *transport_broken = true;
        format_transport_err(cl, "SFTP connection timed out or closed", err, err_cap);
        return false;
    }
    pkt_reader r = { raw, raw_len, 0 };
    uint8_t ptype = 0;
    uint32_t rid = 0;
    if (!pr_u8(&r, &ptype) || !pr_u32(&r, &rid) || rid != expected_id) {
        free(raw);
        cl->healthy = false;
        *transport_broken = true;
        set_err(err, err_cap, "Invalid SFTP response packet");
        return false;
    }
    *out_type = ptype;
    *out_body = raw;
    *out_len = raw_len;
    cl->last_used = time(NULL);
    return true;
}

static void status_err_msg(pkt_reader *r, uint32_t *out_code, char *err, size_t cap) {
    uint32_t code = 0;
    if (!pr_u32(r, &code)) {
        if (out_code) *out_code = 4;
        set_err(err, cap, "SFTP server error");
        return;
    }
    if (out_code) *out_code = code;
    const uint8_t *msg = NULL;
    uint32_t mlen = 0;
    if (pr_bytes(r, &msg, &mlen) && mlen > 0) {
        snprintf(err, cap, "SFTP error (%u): %.*s", code, (int)mlen, (const char *)msg);
    } else {
        snprintf(err, cap, "SFTP error code %u", code);
    }
}

static sftp_client *sftp_client_spawn(tf_sftp_conn *conn, char *err, size_t err_cap) {
    tf_ssh_command cmd;
    if (!tf_ssh_build_command(&conn->profile, true, NULL, &cmd, err, err_cap)) return NULL;

    sftp_client *cl = (sftp_client *)calloc(1, sizeof *cl);
    if (!cl) {
        tf_ssh_command_free(&cmd);
        return NULL;
    }
#ifndef _WIN32
    cl->in_fd = cl->out_fd = cl->err_fd = -1;
    int p_in[2] = { -1, -1 }, p_out[2] = { -1, -1 }, p_err[2] = { -1, -1 };
    if (pipe(p_in) != 0 || pipe(p_out) != 0 || pipe(p_err) != 0) {
        if (p_in[0] >= 0) { close(p_in[0]); close(p_in[1]); }
        if (p_out[0] >= 0) { close(p_out[0]); close(p_out[1]); }
        if (p_err[0] >= 0) { close(p_err[0]); close(p_err[1]); }
        tf_ssh_command_free(&cmd);
        free(cl);
        set_err(err, err_cap, "pipe() failed starting SFTP");
        return NULL;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(p_in[0]); close(p_in[1]);
        close(p_out[0]); close(p_out[1]);
        close(p_err[0]); close(p_err[1]);
        tf_ssh_command_free(&cmd);
        free(cl);
        set_err(err, err_cap, "fork() failed starting SFTP");
        return NULL;
    }
    if (pid == 0) {
        sigset_t mask;
        sigemptyset(&mask);
        sigaddset(&mask, SIGPIPE);
        sigprocmask(SIG_UNBLOCK, &mask, NULL);
        dup2(p_in[0], STDIN_FILENO);
        dup2(p_out[1], STDOUT_FILENO);
        dup2(p_err[1], STDERR_FILENO);
        close(p_in[0]); close(p_in[1]);
        close(p_out[0]); close(p_out[1]);
        close(p_err[0]); close(p_err[1]);
        for (int i = 0; i < cmd.envc; ++i) {
            char *eq = strchr(cmd.env[i], '=');
            if (eq) {
                *eq = '\0';
                setenv(cmd.env[i], eq + 1, 1);
                *eq = '=';
            }
        }
        execvp(cmd.argv[0], cmd.argv);
        _exit(127);
    }
    close(p_in[0]);
    close(p_out[1]);
    close(p_err[1]);
    fcntl(p_err[0], F_SETFL, O_NONBLOCK);
    cl->pid = pid;
    cl->in_fd = p_in[1];
    cl->out_fd = p_out[0];
    cl->err_fd = p_err[0];
    lock_proc(conn);
    conn->active_pid = pid;
    bool cancelled = conn->cancelled;
    unlock_proc(conn);
    if (cancelled) {
        tf_ssh_command_free(&cmd);
        sftp_client_destroy(conn, cl);
        return NULL;
    }
#else
    /* shortcut: Windows pipe-based ssh -s sftp spawn stub; implement CreateProcessW + pipes when verifying on Windows. */
    tf_ssh_command_free(&cmd);
    free(cl);
    set_err(err, err_cap, "SFTP subsystem spawn not yet implemented on Windows");
    return NULL;
#endif
    tf_ssh_command_free(&cmd);

    /* Handshake: SSH_FXP_INIT(v3) -> SSH_FXP_VERSION(v3) */
    pkt_writer w = {0};
    bool ok = pw_u8(&w, FXP_INIT) && pw_u32(&w, 3u) && sftp_send_pkt(cl, &w);
    free(w.data);
    if (!ok) {
        format_transport_err(cl, "Couldn’t send SFTP handshake", err, err_cap);
        sftp_client_destroy(conn, cl);
        return NULL;
    }
    uint8_t *raw = NULL;
    size_t raw_len = 0;
    if (!sftp_recv_pkt(cl, &raw, &raw_len)) {
        format_transport_err(cl, "Couldn’t connect SFTP subsystem", err, err_cap);
        sftp_client_destroy(conn, cl);
        return NULL;
    }
    pkt_reader r = { raw, raw_len, 0 };
    uint8_t ptype = 0;
    uint32_t ver = 0;
    if (!pr_u8(&r, &ptype) || ptype != FXP_VERSION || !pr_u32(&r, &ver) || ver != 3u) {
        free(raw);
        set_err(err, err_cap, "Unsupported SFTP server version (expected v3)");
        sftp_client_destroy(conn, cl);
        return NULL;
    }
    while (r.pos < r.len) {
        const uint8_t *ek = NULL, *ev = NULL;
        uint32_t ekl = 0, evl = 0;
        if (!pr_bytes(&r, &ek, &ekl) || !pr_bytes(&r, &ev, &evl)) break;
        if (ekl == 24 && memcmp(ek, "posix-rename@openssh.com", 24) == 0 &&
            evl == 1 && ev[0] == '1') {
            cl->posix_rename = true;
        }
    }
    free(raw);
    cl->healthy = true;
    cl->last_used = time(NULL);
    return cl;
}

static sftp_client *conn_ensure_client(tf_sftp_conn *conn, char *err, size_t err_cap) {
    lock_proc(conn);
    bool closed = conn->owners == 0;
    bool cancelled = conn->cancelled;
    if (!closed) conn->cancelled = false;
    unlock_proc(conn);
    if (closed) {
        set_err(err, err_cap, "SFTP connection closed");
        return NULL;
    }
    if (conn->client) {
        time_t now = time(NULL);
        if (cancelled || !conn->client->healthy || (now - conn->client->last_used) >= SFTP_IDLE_TIMEOUT_S) {
            sftp_client_destroy(conn, conn->client);
            conn->client = NULL;
        }
    }
    if (!conn->client) {
        conn->client = sftp_client_spawn(conn, err, err_cap);
    }
    return conn->client;
}

static void sftp_close_handle(sftp_client *cl, const uint8_t *handle, uint32_t hlen) {
    if (!cl || !cl->healthy || !handle || hlen == 0) return;
    uint32_t id = ++cl->next_id;
    pkt_writer w = {0};
    if (pw_u8(&w, FXP_CLOSE) && pw_u32(&w, id) && pw_bytes(&w, handle, hlen)) {
        uint8_t pt = 0;
        uint8_t *body = NULL;
        size_t blen = 0;
        bool broken = false;
        char ignored[64];
        sftp_rpc(cl, &w, id, &pt, &body, &blen, &broken, ignored, sizeof ignored);
        free(body);
    }
    free(w.data);
}

static bool sftp_stat_impl(sftp_client *cl, const char *path, bool follow_links,
                           sftp_attrs *out, uint32_t *status_code,
                           bool *broken, char *err, size_t err_cap) {
    if (status_code) *status_code = FX_OK;
    uint32_t id = ++cl->next_id;
    pkt_writer w = {0};
    if (!pw_u8(&w, follow_links ? FXP_STAT : FXP_LSTAT) || !pw_u32(&w, id) || !pw_str(&w, path)) {
        free(w.data);
        return false;
    }
    uint8_t pt = 0;
    uint8_t *body = NULL;
    size_t blen = 0;
    bool ok = sftp_rpc(cl, &w, id, &pt, &body, &blen, broken, err, err_cap);
    free(w.data);
    if (!ok) return false;
    pkt_reader r = { body, blen, 5 };
    if (pt == FXP_ATTRS && pr_attrs(&r, out)) {
        free(body);
        return true;
    }
    if (pt == FXP_STATUS) status_err_msg(&r, status_code, err, err_cap);
    else set_err(err, err_cap, "Unexpected SFTP stat reply");
    free(body);
    return false;
}

/* ------------------------------------------------------------------------ */
/* Public connection lifecycle                                              */
/* ------------------------------------------------------------------------ */

tf_sftp_conn *tf_sftp_conn_create(const tf_ssh_profile *profile) {
    if (!profile) return NULL;
    tf_sftp_conn *c = (tf_sftp_conn *)calloc(1, sizeof *c);
    if (!c) return NULL;
    c->profile = *profile;
    c->owners = 1;
#ifdef _WIN32
    InitializeCriticalSection(&c->op_lock);
    InitializeCriticalSection(&c->proc_lock);
#else
    pthread_mutex_init(&c->op_lock, NULL);
    pthread_mutex_init(&c->proc_lock, NULL);
#endif
    return c;
}

void tf_sftp_conn_configure(tf_sftp_conn *conn, const tf_ssh_profile *profile) {
    if (!conn || !profile) return;
    lock_op(conn);
    conn->profile = *profile;
    if (conn->client) {
        sftp_client_destroy(conn, conn->client);
        conn->client = NULL;
    }
    unlock_op(conn);
}

static void cancel_locked(tf_sftp_conn *conn) {
    conn->cancelled = true;
#ifdef _WIN32
    if (conn->active_proc) TerminateProcess(conn->active_proc, 1);
#else
    if (conn->active_pid > 0) kill(conn->active_pid, SIGKILL);
#endif
}

void tf_sftp_conn_cancel(tf_sftp_conn *conn) {
    if (!conn) return;
    lock_proc(conn);
    cancel_locked(conn);
    unlock_proc(conn);
}

tf_sftp_conn *tf_sftp_conn_share(tf_sftp_conn *conn) {
    if (!conn) return NULL;
    lock_proc(conn);
    conn->owners++;
    unlock_proc(conn);
    return conn;
}

void tf_sftp_conn_worker_begin(tf_sftp_conn *conn) {
    if (!conn) return;
    lock_proc(conn);
    conn->workers++;
    unlock_proc(conn);
}

static void release_conn(tf_sftp_conn *conn, bool worker) {
    if (!conn) return;
    lock_proc(conn);
    if (worker) conn->workers--;
    else if (--conn->owners == 0) cancel_locked(conn);
    bool last = !conn->owners && !conn->workers;
    unlock_proc(conn);
    if (!last) return;
    lock_op(conn);
    sftp_client_destroy(conn, conn->client);
    unlock_op(conn);
#ifdef _WIN32
    DeleteCriticalSection(&conn->op_lock);
    DeleteCriticalSection(&conn->proc_lock);
#else
    pthread_mutex_destroy(&conn->op_lock);
    pthread_mutex_destroy(&conn->proc_lock);
#endif
    free(conn);
}

void tf_sftp_conn_worker_end(tf_sftp_conn *conn) {
    release_conn(conn, true);
}

void tf_sftp_conn_destroy(tf_sftp_conn *conn) {
    release_conn(conn, false);
}

void tf_sftp_listing_free(tf_sftp_listing *listing) {
    if (!listing) return;
    free(listing->entries);
    listing->entries = NULL;
    listing->count = 0;
}

/* ------------------------------------------------------------------------ */
/* Operations                                                               */
/* ------------------------------------------------------------------------ */

static int cmp_entries(const void *a, const void *b) {
    const tf_sftp_entry *ea = (const tf_sftp_entry *)a;
    const tf_sftp_entry *eb = (const tf_sftp_entry *)b;
    bool da = tf_sftp_entry_is_dir(ea);
    bool db = tf_sftp_entry_is_dir(eb);
    if (da != db) return da ? -1 : 1;
    const unsigned char *pa = (const unsigned char *)ea->name;
    const unsigned char *pb = (const unsigned char *)eb->name;
    while (*pa && *pb) {
        int ca = tolower(*pa), cb = tolower(*pb);
        if (ca != cb) return ca - cb;
        pa++; pb++;
    }
    if (*pa != *pb) return (int)*pa - (int)*pb;
    return strcmp(ea->name, eb->name);
}

static bool sftp_list_once(sftp_client *cl, const char *path, tf_sftp_listing *out,
                           bool *broken, char *err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    /* 1. REALPATH */
    uint32_t id = ++cl->next_id;
    pkt_writer w = {0};
    if (!pw_u8(&w, FXP_REALPATH) || !pw_u32(&w, id) || !pw_str(&w, (path && path[0]) ? path : ".")) {
        free(w.data);
        return false;
    }
    uint8_t pt = 0;
    uint8_t *body = NULL;
    size_t blen = 0;
    bool ok = sftp_rpc(cl, &w, id, &pt, &body, &blen, broken, err, err_cap);
    free(w.data);
    if (!ok) return false;

    pkt_reader r = { body, blen, 5 };
    uint32_t count = 0;
    const uint8_t *rpath = NULL;
    uint32_t rplen = 0;
    if (pt == FXP_NAME && pr_u32(&r, &count) && count >= 1 && pr_bytes(&r, &rpath, &rplen) &&
        rplen > 0 && rplen < sizeof(out->directory) && rpath[0] == '/') {
        memcpy(out->directory, rpath, rplen);
        out->directory[rplen] = '\0';
        free(body);
    } else {
        if (pt == FXP_STATUS) status_err_msg(&r, NULL, err, err_cap);
        else set_err(err, err_cap, "Invalid REALPATH response");
        free(body);
        return false;
    }

    /* 2. OPENDIR */
    id = ++cl->next_id;
    memset(&w, 0, sizeof w);
    if (!pw_u8(&w, FXP_OPENDIR) || !pw_u32(&w, id) || !pw_str(&w, out->directory)) {
        free(w.data);
        return false;
    }
    ok = sftp_rpc(cl, &w, id, &pt, &body, &blen, broken, err, err_cap);
    free(w.data);
    if (!ok) return false;
    r = (pkt_reader){ body, blen, 5 };
    const uint8_t *hptr = NULL;
    uint32_t hlen = 0;
    if (pt != FXP_HANDLE || !pr_bytes(&r, &hptr, &hlen) || hlen == 0 || hlen > 256) {
        if (pt == FXP_STATUS) status_err_msg(&r, NULL, err, err_cap);
        else set_err(err, err_cap, "Couldn’t open remote directory");
        free(body);
        return false;
    }
    uint8_t handle[256];
    memcpy(handle, hptr, hlen);
    free(body);

    /* 3. READDIR loop */
    int cap = 0;
    bool done = false;
    bool list_ok = true;
    while (!done && list_ok) {
        id = ++cl->next_id;
        memset(&w, 0, sizeof w);
        if (!pw_u8(&w, FXP_READDIR) || !pw_u32(&w, id) || !pw_bytes(&w, handle, hlen)) {
            free(w.data);
            list_ok = false;
            break;
        }
        ok = sftp_rpc(cl, &w, id, &pt, &body, &blen, broken, err, err_cap);
        free(w.data);
        if (!ok) { list_ok = false; break; }
        r = (pkt_reader){ body, blen, 5 };
        if (pt == FXP_STATUS) {
            uint32_t code = 0;
            status_err_msg(&r, &code, err, err_cap);
            if (code == FX_EOF) done = true;
            else list_ok = false;
        } else if (pt == FXP_NAME) {
            uint32_t n = 0;
            if (!pr_u32(&r, &n)) { list_ok = false; set_err(err, err_cap, "Malformed READDIR packet"); }
            for (uint32_t i = 0; list_ok && i < n; ++i) {
                const uint8_t *fn = NULL, *ln = NULL;
                uint32_t fnl = 0, lnl = 0;
                sftp_attrs at;
                if (!pr_bytes(&r, &fn, &fnl) || !pr_bytes(&r, &ln, &lnl) || !pr_attrs(&r, &at)) {
                    list_ok = false;
                    set_err(err, err_cap, "Malformed directory entry");
                    break;
                }
                if ((fnl == 1 && fn[0] == '.') || (fnl == 2 && fn[0] == '.' && fn[1] == '.')) continue;
                if (fnl == 0 || fnl >= sizeof(out->entries[0].name) || memchr(fn, '\0', fnl)) continue;
                if (out->count >= TF_SFTP_MAX_ENTRIES) {
                    list_ok = false;
                    set_err(err, err_cap, "Remote directory exceeds 100,000 entries");
                    break;
                }
                if (out->count >= cap) {
                    int nc = cap ? cap * 2 : 64;
                    tf_sftp_entry *ne = (tf_sftp_entry *)realloc(out->entries, (size_t)nc * sizeof(tf_sftp_entry));
                    if (!ne) { list_ok = false; break; }
                    out->entries = ne;
                    cap = nc;
                }
                tf_sftp_entry *e = &out->entries[out->count++];
                memset(e, 0, sizeof *e);
                memcpy(e->name, fn, fnl);
                e->name[fnl] = '\0';
                e->size = at.size;
                e->permissions = at.permissions;
                e->modified = at.modified;
            }
        } else {
            list_ok = false;
            set_err(err, err_cap, "Unexpected READDIR reply");
        }
        free(body);
    }

    sftp_close_handle(cl, handle, hlen);
    if (!list_ok) {
        tf_sftp_listing_free(out);
        return false;
    }
    if (out->count > 1) qsort(out->entries, (size_t)out->count, sizeof(tf_sftp_entry), cmp_entries);
    return true;
}

bool tf_sftp_list(tf_sftp_conn *conn, const char *path, tf_sftp_listing *out, char *err, size_t err_cap) {
    if (!conn || !out) return false;
    lock_op(conn);
    bool ok = false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        sftp_client *cl = conn_ensure_client(conn, err, err_cap);
        if (!cl) break;
        bool broken = false;
        ok = sftp_list_once(cl, path, out, &broken, err, err_cap);
        if (ok || !broken || conn_cancelled(conn)) break;
    }
    unlock_op(conn);
    return ok;
}

bool tf_sftp_create(tf_sftp_conn *conn, const char *path, bool is_dir, char *err, size_t err_cap) {
    if (!conn || !path || path[0] != '/') return false;
    lock_op(conn);
    sftp_client *cl = conn_ensure_client(conn, err, err_cap);
    if (!cl) { unlock_op(conn); return false; }

    uint32_t id = ++cl->next_id;
    pkt_writer w = {0};
    bool ok = false;
    if (is_dir) {
        ok = pw_u8(&w, FXP_MKDIR) && pw_u32(&w, id) && pw_str(&w, path) && pw_u32(&w, 0u);
    } else {
        ok = pw_u8(&w, FXP_OPEN) && pw_u32(&w, id) && pw_str(&w, path) &&
             pw_u32(&w, FXF_WRITE | FXF_CREAT | FXF_EXCL) && pw_u32(&w, 0u);
    }
    uint8_t pt = 0;
    uint8_t *body = NULL;
    size_t blen = 0;
    bool broken = false;
    ok = ok && sftp_rpc(cl, &w, id, &pt, &body, &blen, &broken, err, err_cap);
    free(w.data);
    if (ok) {
        pkt_reader r = { body, blen, 5 };
        if (is_dir) {
            uint32_t code = 0;
            if (pt == FXP_STATUS) {
                status_err_msg(&r, &code, err, err_cap);
                ok = (code == FX_OK);
            } else ok = false;
        } else {
            const uint8_t *hp = NULL;
            uint32_t hl = 0;
            if (pt == FXP_HANDLE && pr_bytes(&r, &hp, &hl)) {
                sftp_close_handle(cl, hp, hl);
                ok = true;
            } else {
                if (pt == FXP_STATUS) status_err_msg(&r, NULL, err, err_cap);
                ok = false;
            }
        }
        free(body);
    }
    unlock_op(conn);
    return ok;
}

bool tf_sftp_rename(tf_sftp_conn *conn, const char *old_path, const char *new_path, char *err, size_t err_cap) {
    if (!conn || !old_path || !new_path) return false;
    lock_op(conn);
    sftp_client *cl = conn_ensure_client(conn, err, err_cap);
    if (!cl) { unlock_op(conn); return false; }

    uint32_t id = ++cl->next_id;
    pkt_writer w = {0};
    bool ok = pw_u8(&w, FXP_RENAME) && pw_u32(&w, id) && pw_str(&w, old_path) && pw_str(&w, new_path);
    uint8_t pt = 0;
    uint8_t *body = NULL;
    size_t blen = 0;
    bool broken = false;
    ok = ok && sftp_rpc(cl, &w, id, &pt, &body, &blen, &broken, err, err_cap);
    free(w.data);
    if (ok) {
        pkt_reader r = { body, blen, 5 };
        uint32_t code = 0;
        if (pt == FXP_STATUS) { status_err_msg(&r, &code, err, err_cap); ok = (code == FX_OK); }
        else ok = false;
        free(body);
    }
    unlock_op(conn);
    return ok;
}

static bool sftp_delete_rec(sftp_client *cl, const char *path, int depth, char *err, size_t err_cap) {
    if (depth >= TF_SFTP_MAX_DEPTH || strcmp(path, "/") == 0) {
        set_err(err, err_cap, "Refused unsafe recursive delete");
        return false;
    }
    sftp_attrs at;
    bool broken = false;
    if (!sftp_stat_impl(cl, path, false, &at, NULL, &broken, err, err_cap)) return false;

    uint8_t req_type = FXP_REMOVE;
    if ((at.permissions & 0170000u) == 0040000u) {
        tf_sftp_listing sub;
        if (!sftp_list_once(cl, path, &sub, &broken, err, err_cap)) return false;
        for (int i = 0; i < sub.count; ++i) {
            char child[1024];
            if (!tf_sftp_child_path(path, sub.entries[i].name, child, sizeof child) ||
                !sftp_delete_rec(cl, child, depth + 1, err, err_cap)) {
                tf_sftp_listing_free(&sub);
                return false;
            }
        }
        tf_sftp_listing_free(&sub);
        req_type = FXP_RMDIR;
    }

    uint32_t id = ++cl->next_id;
    pkt_writer w = {0};
    bool ok = pw_u8(&w, req_type) && pw_u32(&w, id) && pw_str(&w, path);
    uint8_t pt = 0;
    uint8_t *body = NULL;
    size_t blen = 0;
    ok = ok && sftp_rpc(cl, &w, id, &pt, &body, &blen, &broken, err, err_cap);
    free(w.data);
    if (ok) {
        pkt_reader r = { body, blen, 5 };
        uint32_t code = 0;
        if (pt == FXP_STATUS) { status_err_msg(&r, &code, err, err_cap); ok = (code == FX_OK); }
        else ok = false;
        free(body);
    }
    return ok;
}

bool tf_sftp_delete(tf_sftp_conn *conn, const char *path, char *err, size_t err_cap) {
    if (!conn || !path || path[0] != '/' || strcmp(path, "/") == 0) return false;
    lock_op(conn);
    sftp_client *cl = conn_ensure_client(conn, err, err_cap);
    bool ok = cl && sftp_delete_rec(cl, path, 0, err, err_cap);
    unlock_op(conn);
    return ok;
}

static bool sftp_read_file_once(sftp_client *cl, const char *path, size_t max_bytes,
                                uint8_t **out_bytes, size_t *out_len, uint32_t *out_perms,
                                bool *broken, char *err, size_t err_cap) {
    *out_bytes = NULL;
    *out_len = 0;
    sftp_attrs at;
    if (!sftp_stat_impl(cl, path, false, &at, NULL, broken, err, err_cap)) return false;
    if ((at.permissions & 0170000u) != 0100000u) {
        set_err(err, err_cap, "Only regular files can be opened in the editor");
        return false;
    }
    if (at.size > max_bytes) {
        set_err(err, err_cap, "Remote file exceeds maximum editor size limit");
        return false;
    }
    if (out_perms) *out_perms = at.permissions;

    uint32_t id = ++cl->next_id;
    pkt_writer w = {0};
    if (!pw_u8(&w, FXP_OPEN) || !pw_u32(&w, id) || !pw_str(&w, path) ||
        !pw_u32(&w, FXF_READ) || !pw_u32(&w, 0u)) {
        free(w.data);
        return false;
    }
    uint8_t pt = 0;
    uint8_t *body = NULL;
    size_t blen = 0;
    bool ok = sftp_rpc(cl, &w, id, &pt, &body, &blen, broken, err, err_cap);
    free(w.data);
    if (!ok) return false;
    pkt_reader r = { body, blen, 5 };
    const uint8_t *hp = NULL;
    uint32_t hl = 0;
    if (pt != FXP_HANDLE || !pr_bytes(&r, &hp, &hl) || hl == 0 || hl > 256) {
        if (pt == FXP_STATUS) status_err_msg(&r, NULL, err, err_cap);
        free(body);
        return false;
    }
    uint8_t handle[256];
    memcpy(handle, hp, hl);
    free(body);

    size_t cap = (size_t)at.size + 1;
    if (cap < 256) cap = 256;
    uint8_t *buf = (uint8_t *)malloc(cap);
    size_t len = 0;
    bool read_ok = (buf != NULL);
    while (read_ok) {
        id = ++cl->next_id;
        memset(&w, 0, sizeof w);
        if (!pw_u8(&w, FXP_READ) || !pw_u32(&w, id) || !pw_bytes(&w, handle, hl) ||
            !pw_u64(&w, (uint64_t)len) || !pw_u32(&w, TF_SFTP_CHUNK_SIZE)) {
            free(w.data);
            read_ok = false;
            break;
        }
        ok = sftp_rpc(cl, &w, id, &pt, &body, &blen, broken, err, err_cap);
        free(w.data);
        if (!ok) { read_ok = false; break; }
        r = (pkt_reader){ body, blen, 5 };
        if (pt == FXP_STATUS) {
            uint32_t code = 0;
            status_err_msg(&r, &code, err, err_cap);
            free(body);
            if (code == FX_EOF) break;
            read_ok = false;
            break;
        } else if (pt == FXP_DATA) {
            const uint8_t *chunk = NULL;
            uint32_t clen = 0;
            if (!pr_bytes(&r, &chunk, &clen) || clen == 0) { free(body); break; }
            if (len + clen > max_bytes) {
                free(body);
                set_err(err, err_cap, "Remote file grew past maximum size limit");
                read_ok = false;
                break;
            }
            if (len + clen + 1 > cap) {
                size_t nc = cap * 2;
                while (nc < len + clen + 1) nc *= 2;
                uint8_t *nb = (uint8_t *)realloc(buf, nc);
                if (!nb) { free(body); read_ok = false; break; }
                buf = nb;
                cap = nc;
            }
            memcpy(buf + len, chunk, clen);
            len += clen;
            free(body);
        } else {
            free(body);
            set_err(err, err_cap, "Unexpected READ reply");
            read_ok = false;
            break;
        }
    }
    sftp_close_handle(cl, handle, hl);
    if (!read_ok) {
        free(buf);
        return false;
    }
    buf[len] = '\0';
    *out_bytes = buf;
    *out_len = len;
    return true;
}

bool tf_sftp_read_file(tf_sftp_conn *conn, const char *path, size_t max_bytes,
                       uint8_t **out_bytes, size_t *out_len, uint32_t *out_perms,
                       char *err, size_t err_cap) {
    if (!conn || !path || !out_bytes || !out_len) return false;
    lock_op(conn);
    bool ok = false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        sftp_client *cl = conn_ensure_client(conn, err, err_cap);
        if (!cl) break;
        bool broken = false;
        ok = sftp_read_file_once(cl, path, max_bytes, out_bytes, out_len, out_perms, &broken, err, err_cap);
        if (ok || !broken || conn_cancelled(conn)) break;
    }
    unlock_op(conn);
    return ok;
}

bool tf_sftp_save_file(tf_sftp_conn *conn, const char *path,
                       const uint8_t *bytes, size_t len,
                       const uint8_t *original, size_t original_len,
                       size_t max_bytes, char *err, size_t err_cap) {
    if (!conn || !path || path[0] != '/') return false;
    lock_op(conn);
    sftp_client *cl = conn_ensure_client(conn, err, err_cap);
    if (!cl) { unlock_op(conn); return false; }

    if (!cl->posix_rename) {
        set_err(err, err_cap, "Remote SFTP server does not support atomic posix-rename@openssh.com");
        unlock_op(conn);
        return false;
    }

    /* Byte-for-byte conflict detection */
    uint8_t *cur = NULL;
    size_t cur_len = 0;
    uint32_t perms = 0644;
    bool broken = false;
    if (!sftp_read_file_once(cl, path, max_bytes, &cur, &cur_len, &perms, &broken, err, err_cap)) {
        unlock_op(conn);
        return false;
    }
    bool matches = (cur_len == original_len) && (cur_len == 0 || memcmp(cur, original, cur_len) == 0);
    free(cur);
    if (!matches) {
        set_err(err, err_cap, "Remote file changed on disk since it was opened");
        unlock_op(conn);
        return false;
    }

    char parent[1024], uuid[37], temp_name[96], temp_path[1200];
    if (!tf_sftp_parent_path(path, parent, sizeof parent) || !tf_uuid_v4(uuid) ||
        snprintf(temp_name, sizeof temp_name, ".terminal-edit-%s", uuid) >= (int)sizeof temp_name ||
        !tf_sftp_child_path(parent, temp_name, temp_path, sizeof temp_path)) {
        set_err(err, err_cap, "Couldn’t construct temporary remote path");
        unlock_op(conn);
        return false;
    }

    uint32_t mode = perms & 0777u;
    uint32_t id = ++cl->next_id;
    pkt_writer w = {0};
    bool ok = pw_u8(&w, FXP_OPEN) && pw_u32(&w, id) && pw_str(&w, temp_path) &&
              pw_u32(&w, FXF_WRITE | FXF_CREAT | FXF_EXCL) &&
              pw_u32(&w, ATTR_PERMISSIONS) && pw_u32(&w, mode);
    uint8_t pt = 0;
    uint8_t *body = NULL;
    size_t blen = 0;
    ok = ok && sftp_rpc(cl, &w, id, &pt, &body, &blen, &broken, err, err_cap);
    free(w.data);
    if (!ok) { unlock_op(conn); return false; }

    pkt_reader r = { body, blen, 5 };
    const uint8_t *hp = NULL;
    uint32_t hl = 0;
    if (pt != FXP_HANDLE || !pr_bytes(&r, &hp, &hl) || hl == 0 || hl > 256) {
        if (pt == FXP_STATUS) status_err_msg(&r, NULL, err, err_cap);
        free(body);
        unlock_op(conn);
        return false;
    }
    uint8_t handle[256];
    memcpy(handle, hp, hl);
    free(body);

    size_t off = 0;
    while (ok && off < len) {
        uint32_t chunk = (len - off > TF_SFTP_CHUNK_SIZE) ? TF_SFTP_CHUNK_SIZE : (uint32_t)(len - off);
        id = ++cl->next_id;
        memset(&w, 0, sizeof w);
        ok = pw_u8(&w, FXP_WRITE) && pw_u32(&w, id) && pw_bytes(&w, handle, hl) &&
             pw_u64(&w, (uint64_t)off) && pw_bytes(&w, bytes + off, chunk) &&
             sftp_rpc(cl, &w, id, &pt, &body, &blen, &broken, err, err_cap);
        free(w.data);
        if (ok) {
            r = (pkt_reader){ body, blen, 5 };
            uint32_t code = 0;
            if (pt == FXP_STATUS) { status_err_msg(&r, &code, err, err_cap); ok = (code == FX_OK); }
            else ok = false;
            free(body);
        }
        off += chunk;
    }

    /* Restore exact mode past server umask via FSETSTAT */
    if (ok) {
        id = ++cl->next_id;
        memset(&w, 0, sizeof w);
        ok = pw_u8(&w, FXP_FSETSTAT) && pw_u32(&w, id) && pw_bytes(&w, handle, hl) &&
             pw_u32(&w, ATTR_PERMISSIONS) && pw_u32(&w, mode) &&
             sftp_rpc(cl, &w, id, &pt, &body, &blen, &broken, err, err_cap);
        free(w.data);
        if (ok) {
            r = (pkt_reader){ body, blen, 5 };
            uint32_t code = 0;
            if (pt == FXP_STATUS) { status_err_msg(&r, &code, err, err_cap); ok = (code == FX_OK); }
            else ok = false;
            free(body);
        }
    }
    sftp_close_handle(cl, handle, hl);

    /* Atomic swap via posix-rename@openssh.com */
    if (ok) {
        id = ++cl->next_id;
        memset(&w, 0, sizeof w);
        ok = pw_u8(&w, FXP_EXTENDED) && pw_u32(&w, id) && pw_str(&w, "posix-rename@openssh.com") &&
             pw_str(&w, temp_path) && pw_str(&w, path) &&
             sftp_rpc(cl, &w, id, &pt, &body, &blen, &broken, err, err_cap);
        free(w.data);
        if (ok) {
            r = (pkt_reader){ body, blen, 5 };
            uint32_t code = 0;
            if (pt == FXP_STATUS) { status_err_msg(&r, &code, err, err_cap); ok = (code == FX_OK); }
            else ok = false;
            free(body);
        }
    }

    if (!ok && cl->healthy) {
        /* Best-effort cleanup of temp file */
        id = ++cl->next_id;
        memset(&w, 0, sizeof w);
        if (pw_u8(&w, FXP_REMOVE) && pw_u32(&w, id) && pw_str(&w, temp_path)) {
            char ig[64];
            if (sftp_rpc(cl, &w, id, &pt, &body, &blen, &broken, ig, sizeof ig)) free(body);
        }
        free(w.data);
    }
    unlock_op(conn);
    return ok;
}

/* ------------------------------------------------------------------------ */
/* Recursive upload & staged download                                       */
/* ------------------------------------------------------------------------ */

static const char *path_basename(const char *p) {
    const char *s = strrchr(p, '/');
#ifdef _WIN32
    const char *b = strrchr(p, '\\');
    if (b && (!s || b > s)) s = b;
#endif
    return s ? s + 1 : p;
}

static bool upload_file(sftp_client *cl, const char *local_path, const char *remote_path,
                        tf_sftp_progress *progress, uint64_t *done_total, uint64_t grand_total,
                        char *err, size_t err_cap) {
    FILE *f = fopen(local_path, "rb");
    if (!f) { set_err(err, err_cap, "Couldn’t open local file for upload"); return false; }
    uint32_t mode = 0644;
#ifndef _WIN32
    struct stat st;
    if (fstat(fileno(f), &st) == 0) mode = (uint32_t)(st.st_mode & 0777u);
#endif

    uint32_t id = ++cl->next_id;
    pkt_writer w = {0};
    bool ok = pw_u8(&w, FXP_OPEN) && pw_u32(&w, id) && pw_str(&w, remote_path) &&
              pw_u32(&w, FXF_WRITE | FXF_CREAT | FXF_TRUNC) &&
              pw_u32(&w, ATTR_PERMISSIONS) && pw_u32(&w, mode);
    uint8_t pt = 0;
    uint8_t *body = NULL;
    size_t blen = 0;
    bool broken = false;
    ok = ok && sftp_rpc(cl, &w, id, &pt, &body, &blen, &broken, err, err_cap);
    free(w.data);
    if (!ok) { fclose(f); return false; }

    pkt_reader r = { body, blen, 5 };
    const uint8_t *hp = NULL;
    uint32_t hl = 0;
    if (pt != FXP_HANDLE || !pr_bytes(&r, &hp, &hl) || hl == 0 || hl > 256) {
        if (pt == FXP_STATUS) status_err_msg(&r, NULL, err, err_cap);
        free(body);
        fclose(f);
        return false;
    }
    uint8_t handle[256];
    memcpy(handle, hp, hl);
    free(body);

    uint8_t chunk[TF_SFTP_CHUNK_SIZE];
    uint64_t off = 0;
    const char *base = path_basename(local_path);
    while (ok) {
        size_t n = fread(chunk, 1, sizeof chunk, f);
        if (n == 0) {
            if (ferror(f)) { ok = false; set_err(err, err_cap, "Error reading local file"); }
            break;
        }
        id = ++cl->next_id;
        memset(&w, 0, sizeof w);
        ok = pw_u8(&w, FXP_WRITE) && pw_u32(&w, id) && pw_bytes(&w, handle, hl) &&
             pw_u64(&w, off) && pw_bytes(&w, chunk, (uint32_t)n) &&
             sftp_rpc(cl, &w, id, &pt, &body, &blen, &broken, err, err_cap);
        free(w.data);
        if (ok) {
            r = (pkt_reader){ body, blen, 5 };
            uint32_t code = 0;
            if (pt == FXP_STATUS) { status_err_msg(&r, &code, err, err_cap); ok = (code == FX_OK); }
            else ok = false;
            free(body);
        }
        off += n;
        *done_total += n;
        if (progress) {
            char lbl[256];
            snprintf(lbl, sizeof lbl, "Uploading %s", base);
            tf_sftp_progress_update(progress, lbl, *done_total, grand_total);
        }
    }
    fclose(f);
    sftp_close_handle(cl, handle, hl);
    return ok;
}

static uint64_t local_tree_size(const char *path, int depth) {
    if (depth >= TF_SFTP_MAX_DEPTH) return 0;
#ifndef _WIN32
    struct stat st;
    if (lstat(path, &st) != 0) return 0;
    if (S_ISREG(st.st_mode)) return (uint64_t)st.st_size;
    if (!S_ISDIR(st.st_mode)) return 0;
    uint64_t total = 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[1024];
        if (snprintf(child, sizeof child, "%s/%s", path, ent->d_name) < (int)sizeof child) {
            total += local_tree_size(child, depth + 1);
        }
    }
    closedir(d);
    return total;
#else
    (void)path;
    return 0;
#endif
}

static bool upload_rec(sftp_client *cl, const char *local_path, const char *remote_dir,
                       int depth, tf_sftp_progress *progress, uint64_t *done_total,
                       uint64_t grand_total, char *err, size_t err_cap) {
    if (depth >= TF_SFTP_MAX_DEPTH) { set_err(err, err_cap, "Upload directory nesting too deep"); return false; }
    const char *base = path_basename(local_path);
    char target[1024];
    if (!tf_sftp_child_path(remote_dir, base, target, sizeof target)) {
        set_err(err, err_cap, "Invalid filename for remote upload");
        return false;
    }
    if (app_is_regular_file(local_path)) {
        return upload_file(cl, local_path, target, progress, done_total, grand_total, err, err_cap);
    }
    if (!app_is_directory(local_path)) {
        set_err(err, err_cap, "Only regular files and folders can be uploaded");
        return false;
    }

    /* Ensure remote folder exists */
    sftp_attrs at;
    uint32_t scode = 0;
    bool broken = false;
    if (sftp_stat_impl(cl, target, true, &at, &scode, &broken, err, err_cap)) {
        if ((at.permissions & 0170000u) != 0040000u) {
            set_err(err, err_cap, "Remote destination exists and is not a folder");
            return false;
        }
    } else if (!broken && scode == FX_NO_SUCH_FILE) {
        uint32_t id = ++cl->next_id;
        pkt_writer w = {0};
        uint8_t pt = 0;
        uint8_t *body = NULL;
        size_t blen = 0;
        bool ok = pw_u8(&w, FXP_MKDIR) && pw_u32(&w, id) && pw_str(&w, target) && pw_u32(&w, 0u) &&
                  sftp_rpc(cl, &w, id, &pt, &body, &blen, &broken, err, err_cap);
        free(w.data);
        if (!ok) return false;
        pkt_reader r = { body, blen, 5 };
        uint32_t mc = 0;
        if (pt == FXP_STATUS) { status_err_msg(&r, &mc, err, err_cap); ok = (mc == FX_OK); }
        else ok = false;
        free(body);
        if (!ok) return false;
    } else {
        return false;
    }

#ifndef _WIN32
    DIR *d = opendir(local_path);
    if (!d) { set_err(err, err_cap, "Couldn’t open local folder"); return false; }
    struct dirent *ent;
    bool ok = true;
    while (ok && (ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[1024];
        if (snprintf(child, sizeof child, "%s/%s", local_path, ent->d_name) >= (int)sizeof child) {
            ok = false;
            break;
        }
        ok = upload_rec(cl, child, target, depth + 1, progress, done_total, grand_total, err, err_cap);
    }
    closedir(d);
    return ok;
#else
    return false;
#endif
}

bool tf_sftp_upload(tf_sftp_conn *conn, const char *remote_dir,
                    const char *const *local_paths, int path_count,
                    tf_sftp_progress *progress, char *err, size_t err_cap) {
    if (!conn || !remote_dir || remote_dir[0] != '/' || !local_paths || path_count <= 0) return false;
    uint64_t total = 0;
    for (int i = 0; i < path_count; ++i) total += local_tree_size(local_paths[i], 0);
    if (progress) tf_sftp_progress_update(progress, "Uploading…", 0, total);

    lock_op(conn);
    sftp_client *cl = conn_ensure_client(conn, err, err_cap);
    bool ok = (cl != NULL);
    uint64_t done = 0;
    for (int i = 0; ok && i < path_count; ++i) {
        ok = upload_rec(cl, local_paths[i], remote_dir, 0, progress, &done, total, err, err_cap);
    }
    unlock_op(conn);
    return ok;
}

static bool download_file_raw(sftp_client *cl, const char *remote_path, uint64_t expected_size,
                              const char *local_path, tf_sftp_progress *progress,
                              bool *broken, char *err, size_t err_cap) {
    uint32_t id = ++cl->next_id;
    pkt_writer w = {0};
    bool ok = pw_u8(&w, FXP_OPEN) && pw_u32(&w, id) && pw_str(&w, remote_path) &&
              pw_u32(&w, FXF_READ) && pw_u32(&w, 0u);
    uint8_t pt = 0;
    uint8_t *body = NULL;
    size_t blen = 0;
    ok = ok && sftp_rpc(cl, &w, id, &pt, &body, &blen, broken, err, err_cap);
    free(w.data);
    if (!ok) return false;

    pkt_reader r = { body, blen, 5 };
    const uint8_t *hp = NULL;
    uint32_t hl = 0;
    if (pt != FXP_HANDLE || !pr_bytes(&r, &hp, &hl) || hl == 0 || hl > 256) {
        if (pt == FXP_STATUS) status_err_msg(&r, NULL, err, err_cap);
        free(body);
        return false;
    }
    uint8_t handle[256];
    memcpy(handle, hp, hl);
    free(body);

    FILE *f = fopen(local_path, "wb");
    if (!f) {
        sftp_close_handle(cl, handle, hl);
        set_err(err, err_cap, "Couldn’t create local download file");
        return false;
    }

    uint64_t off = 0;
    const char *base = path_basename(remote_path);
    while (ok) {
        id = ++cl->next_id;
        memset(&w, 0, sizeof w);
        ok = pw_u8(&w, FXP_READ) && pw_u32(&w, id) && pw_bytes(&w, handle, hl) &&
             pw_u64(&w, off) && pw_u32(&w, TF_SFTP_CHUNK_SIZE) &&
             sftp_rpc(cl, &w, id, &pt, &body, &blen, broken, err, err_cap);
        free(w.data);
        if (!ok) break;
        r = (pkt_reader){ body, blen, 5 };
        if (pt == FXP_STATUS) {
            uint32_t code = 0;
            status_err_msg(&r, &code, err, err_cap);
            free(body);
            if (code == FX_EOF) break;
            ok = false;
            break;
        } else if (pt == FXP_DATA) {
            const uint8_t *chunk = NULL;
            uint32_t clen = 0;
            if (!pr_bytes(&r, &chunk, &clen) || clen == 0) { free(body); break; }
            if (fwrite(chunk, 1, clen, f) != clen) {
                free(body);
                set_err(err, err_cap, "Error writing downloaded file");
                ok = false;
                break;
            }
            free(body);
            off += clen;
            if (progress) {
                char lbl[256];
                snprintf(lbl, sizeof lbl, "Downloading %s", base);
                tf_sftp_progress_update(progress, lbl, off, expected_size > off ? expected_size : off);
            }
        } else {
            free(body);
            set_err(err, err_cap, "Unexpected READ reply during download");
            ok = false;
            break;
        }
    }
    if (ok) {
        fflush(f);
#ifndef _WIN32
        fsync(fileno(f));
#endif
    }
    if (fclose(f) != 0) ok = false;
    sftp_close_handle(cl, handle, hl);
    return ok;
}

static bool download_dir_rec(sftp_client *cl, const char *remote_dir, const char *local_dir,
                             int depth, tf_sftp_progress *progress,
                             bool *broken, char *err, size_t err_cap) {
    if (depth >= TF_SFTP_MAX_DEPTH) { set_err(err, err_cap, "Remote directory nesting too deep"); return false; }
#ifdef _WIN32
    CreateDirectoryA(local_dir, NULL);
#else
    if (mkdir(local_dir, 0755) != 0 && errno != EEXIST) {
        set_err(err, err_cap, "Couldn’t create local folder");
        return false;
    }
#endif
    tf_sftp_listing list;
    if (!sftp_list_once(cl, remote_dir, &list, broken, err, err_cap)) return false;
    bool ok = true;
    for (int i = 0; ok && i < list.count; ++i) {
        const tf_sftp_entry *e = &list.entries[i];
        if (tf_sftp_entry_is_symlink(e)) continue;
        char rchild[1024], lchild[1024];
        if (!tf_sftp_child_path(remote_dir, e->name, rchild, sizeof rchild) ||
            snprintf(lchild, sizeof lchild, "%s/%s", local_dir, e->name) >= (int)sizeof lchild) {
            ok = false;
            break;
        }
        if (tf_sftp_entry_is_dir(e)) {
            ok = download_dir_rec(cl, rchild, lchild, depth + 1, progress, broken, err, err_cap);
        } else if (tf_sftp_entry_is_regular(e)) {
            ok = download_file_raw(cl, rchild, e->size, lchild, progress, broken, err, err_cap);
        }
    }
    tf_sftp_listing_free(&list);
    return ok;
}

bool tf_sftp_download_to(tf_sftp_conn *conn, const char *remote_path, const char *local_dest,
                         tf_sftp_progress *progress, char *err, size_t err_cap) {
    if (!conn || !remote_path || !local_dest || !local_dest[0]) return false;
    if (app_is_directory(local_dest)) {
        set_err(err, err_cap, "Refused to overwrite an existing local folder");
        return false;
    }
    lock_op(conn);
    bool ok = false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        sftp_client *cl = conn_ensure_client(conn, err, err_cap);
        if (!cl) break;
        sftp_attrs at;
        bool broken = false;
        if (!sftp_stat_impl(cl, remote_path, false, &at, NULL, &broken, err, err_cap)) {
            if (broken && !conn_cancelled(conn)) continue;
            break;
        }
        if ((at.permissions & 0170000u) == 0120000u) {
            set_err(err, err_cap, "Symbolic links are not downloaded; choose the link's target instead");
            break;
        }
        char uuid[37], staged[1200];
        if (!tf_uuid_v4(uuid) || snprintf(staged, sizeof staged, "%s.sftp-%s.part", local_dest, uuid) >= (int)sizeof staged) {
            set_err(err, err_cap, "Download destination path too long");
            break;
        }
        if ((at.permissions & 0170000u) == 0100000u) {
            ok = download_file_raw(cl, remote_path, at.size, staged, progress, &broken, err, err_cap);
            if (ok && rename(staged, local_dest) != 0) {
                ok = false;
                set_err(err, err_cap, "Couldn’t move downloaded file into place");
            }
            if (!ok) remove(staged);
        } else if ((at.permissions & 0170000u) == 0040000u) {
            ok = download_dir_rec(cl, remote_path, staged, 0, progress, &broken, err, err_cap);
            if (ok && rename(staged, local_dest) != 0) {
                ok = false;
                set_err(err, err_cap, "Couldn’t move downloaded folder into place");
            }
        } else {
            set_err(err, err_cap, "Unsupported remote file type for download");
            break;
        }
        if (ok || !broken || conn_cancelled(conn)) break;
    }
    unlock_op(conn);
    return ok;
}
