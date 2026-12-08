#include "automation.h"
#include "platform.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap > 0) snprintf(err, cap, "%s", msg ? msg : "");
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool form_decode(const char *src, size_t len, char *out, size_t cap) {
    size_t n = 0;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            if (i + 2 >= len) return false;
            int hi = hex_val(src[i + 1]);
            int lo = hex_val(src[i + 2]);
            if (hi < 0 || lo < 0) return false;
            c = (unsigned char)((hi << 4) | lo);
            i += 2;
        }
        if (c == 0) return false;
        if (n + 1 >= cap) return false;
        out[n++] = (char)c;
    }
    out[n] = '\0';
    return true;
}

static bool has_control_chars(const char *s, bool allow_whitespace_ctrl) {
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        unsigned char c = *p;
        if (c == 0x7f) return true;
        if (c < 0x20) {
            if (allow_whitespace_ctrl && (c == '\n' || c == '\r' || c == '\t')) continue;
            return true;
        }
    }
    return false;
}

static bool is_absolute_path(const char *p) {
    if (!p || !p[0]) return false;
#ifdef _WIN32
    return (isalpha((unsigned char)p[0]) && p[1] == ':' && (p[2] == '\\' || p[2] == '/')) ||
           (p[0] == '\\' && p[1] == '\\');
#else
    return p[0] == '/';
#endif
}

bool tf_automation_parse(const char *url, tf_auto_request *out, char *err, size_t err_cap) {
    if (!url || !out) return false;
    memset(out, 0, sizeof *out);

    /* Reject raw control characters or fragment (#). */
    for (const unsigned char *p = (const unsigned char *)url; *p; ++p) {
        if (*p < 0x20 || *p == 0x7f) {
            set_err(err, err_cap, "URL contains control characters");
            return false;
        }
        if (*p == '#') {
            set_err(err, err_cap, "URL fragments are not supported");
            return false;
        }
        if (*p == '%') {
            if (hex_val((char)p[1]) < 0 || hex_val((char)p[2]) < 0) {
                set_err(err, err_cap, "URL contains malformed percent escape");
                return false;
            }
        }
    }

    static const char prefix[] = "terminalflow://";
    for (size_t i = 0; i < sizeof(prefix) - 1; ++i) {
        if (tolower((unsigned char)url[i]) != prefix[i]) {
            set_err(err, err_cap, "Unsupported URL scheme (expected terminalflow://)");
            return false;
        }
    }
    const char *rest = url + sizeof(prefix) - 1;
    const char *qmark = strchr(rest, '?');
    size_t auth_path_len = qmark ? (size_t)(qmark - rest) : strlen(rest);

    /* Reject userinfo (@) or port (:). */
    for (size_t i = 0; i < auth_path_len; ++i) {
        if (rest[i] == '@' || rest[i] == ':') {
            set_err(err, err_cap, "URL cannot include credentials or port");
            return false;
        }
    }

    const char *slash = memchr(rest, '/', auth_path_len);
    size_t host_len = slash ? (size_t)(slash - rest) : auth_path_len;
    if (slash && (size_t)(slash - rest) + 1 < auth_path_len) {
        set_err(err, err_cap, "Unexpected URL path");
        return false;
    }

    bool is_activate = (host_len == 8 && strncmp(rest, "activate", 8) == 0);
    bool is_new_term = (host_len == 12 && strncmp(rest, "new-terminal", 12) == 0);
    if (!is_activate && !is_new_term) {
        set_err(err, err_cap, "Unknown terminalflow:// action");
        return false;
    }

    if (is_activate) {
        if (qmark && qmark[1] != '\0') {
            set_err(err, err_cap, "terminalflow://activate does not accept query parameters");
            return false;
        }
        out->kind = TF_AUTO_ACTIVATE;
        return true;
    }

    out->kind = TF_AUTO_NEW_TERMINAL;
    if (!qmark || qmark[1] == '\0') return true;

    bool seen_cwd = false, seen_title = false, seen_cmd = false;
    const char *p = qmark + 1;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t pair_len = amp ? (size_t)(amp - p) : strlen(p);
        if (pair_len > 0) {
            const char *eq = memchr(p, '=', pair_len);
            size_t klen = eq ? (size_t)(eq - p) : pair_len;
            const char *val = eq ? eq + 1 : "";
            size_t vlen = eq ? (pair_len - klen - 1) : 0;

            char key[32];
            if (klen == 0 || !form_decode(p, klen, key, sizeof key)) {
                set_err(err, err_cap, "Invalid query parameter name");
                return false;
            }
            if (strcmp(key, "cwd") == 0) {
                if (seen_cwd) { set_err(err, err_cap, "Duplicate cwd parameter"); return false; }
                seen_cwd = true;
                if (vlen > 0) {
                    if (!form_decode(val, vlen, out->cwd, sizeof out->cwd)) {
                        set_err(err, err_cap, "Invalid cwd parameter");
                        return false;
                    }
                    if (!is_absolute_path(out->cwd) || !app_is_directory(out->cwd)) {
                        set_err(err, err_cap, "cwd must be an existing absolute directory");
                        return false;
                    }
                }
            } else if (strcmp(key, "title") == 0) {
                if (seen_title) { set_err(err, err_cap, "Duplicate title parameter"); return false; }
                seen_title = true;
                if (vlen > 0) {
                    if (!form_decode(val, vlen, out->title, sizeof out->title) ||
                        has_control_chars(out->title, false)) {
                        set_err(err, err_cap, "Invalid title parameter");
                        return false;
                    }
                }
            } else if (strcmp(key, "command") == 0) {
                if (seen_cmd) { set_err(err, err_cap, "Duplicate command parameter"); return false; }
                seen_cmd = true;
                if (vlen > 0) {
                    if (!form_decode(val, vlen, out->command, sizeof out->command) ||
                        has_control_chars(out->command, true)) {
                        set_err(err, err_cap, "Invalid command parameter");
                        return false;
                    }
                }
            } else {
                set_err(err, err_cap, "Unknown query parameter");
                return false;
            }
        }
        if (!amp) break;
        p = amp + 1;
    }
    return true;
}
