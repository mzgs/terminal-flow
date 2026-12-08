#include "links.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

static bool starts_with_ci(const char *s, const char *prefix) {
    while (*prefix) {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return false;
        s++;
        prefix++;
    }
    return true;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool has_bad_ctrl(const char *s, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7f) return true;
    }
    return false;
}

static bool is_matching_close(char open, char close) {
    return (open == '(' && close == ')') ||
           (open == '[' && close == ']') ||
           (open == '{' && close == '}');
}

static size_t trim_unmatched_closers(const char *s, size_t len) {
    while (len > 0) {
        char last = s[len - 1];
        if (last != ')' && last != ']' && last != '}') break;
        char open = (last == ')') ? '(' : (last == ']') ? '[' : '{';
        int balance = 0;
        for (size_t i = 0; i < len; ++i) {
            if (s[i] == open) balance++;
            else if (is_matching_close(open, s[i])) balance--;
        }
        if (balance < 0) len--;
        else break;
    }
    return len;
}

static size_t strip_line_col_suffix(const char *s, size_t len) {
    /* Strip up to two trailing :digits suffixes (e.g. file.c:12:3). */
    for (int pass = 0; pass < 2; ++pass) {
        size_t i = len;
        while (i > 0 && isdigit((unsigned char)s[i - 1])) i--;
        if (i < len && i > 1 && s[i - 1] == ':') {
            len = i - 1;
        } else {
            break;
        }
    }
    return len;
}

static bool decode_file_uri(const char *uri, char *out, size_t cap) {
    if (!starts_with_ci(uri, "file://")) return false;
    const char *path = strchr(uri + 7, '/');
    if (!path) return false;
    size_t n = 0;
    for (const char *p = path; *p; ++p) {
        unsigned char c;
        if (*p == '%') {
            int hi = hex_nibble(p[1]);
            int lo = hi >= 0 ? hex_nibble(p[2]) : -1;
            if (hi < 0 || lo < 0) return false;
            c = (unsigned char)((hi << 4) | lo);
            p += 2;
        } else {
            c = (unsigned char)*p;
        }
        if (c < 0x20 || c == 0x7f || n + 1 >= cap) return false;
        out[n++] = (char)c;
    }
    if (n == 0) return false;
    out[n] = '\0';
    return true;
}

static bool looks_like_file_path(const char *s, size_t len) {
    if (len == 0 || has_bad_ctrl(s, len)) return false;
    if ((len == 1 && s[0] == '.') || (len == 2 && s[0] == '.' && s[1] == '.')) return false;
    bool has_sep = false, has_dot = false;
    for (size_t i = 0; i < len; ++i) {
        char c = s[i];
        if (c == '<' || c == '>' || c == '|' || c == '=' || c == '*' || c == '?') return false;
        if (c == '/' || c == '\\') has_sep = true;
        if (c == '.') has_dot = true;
    }
    /* Reject unknown URI schemes like javascript:foo or ftp://bar */
    const char *colon = memchr(s, ':', len);
    if (colon && colon > s + 1) {
        bool all_scheme = true;
        for (const char *p = s; p < colon; ++p) {
            if (!isalnum((unsigned char)*p) && *p != '+' && *p != '-' && *p != '.') {
                all_scheme = false;
                break;
            }
        }
        if (all_scheme && colon + 1 < s + len && (colon[1] == '/' || !has_sep)) return false;
    }
    return has_sep || has_dot;
}

bool tf_link_parse(const char *raw, tf_link_target *out) {
    if (!raw || !out) return false;
    memset(out, 0, sizeof *out);

    /* Trim leading/trailing whitespace */
    while (*raw && isspace((unsigned char)*raw)) raw++;
    size_t len = strlen(raw);
    while (len > 0 && isspace((unsigned char)raw[len - 1])) len--;
    if (len == 0) return false;

    /* Trim leading openers/quotes & trailing punctuation */
    while (len > 0 && (raw[0] == '\'' || raw[0] == '"' || raw[0] == '(' || raw[0] == '[' || raw[0] == '{' || raw[0] == '<')) {
        raw++;
        len--;
    }
    while (len > 0 && (raw[len - 1] == '.' || raw[len - 1] == ',' || raw[len - 1] == ';' ||
                       raw[len - 1] == ':' || raw[len - 1] == '\'' || raw[len - 1] == '"' || raw[len - 1] == '>')) {
        len--;
    }
    len = trim_unmatched_closers(raw, len);
    if (len == 0 || len >= sizeof out->target || has_bad_ctrl(raw, len)) return false;

    char buf[2048];
    memcpy(buf, raw, len);
    buf[len] = '\0';

    if (starts_with_ci(buf, "http://") || starts_with_ci(buf, "https://")) {
        const char *host = strstr(buf, "://") + 3;
        if (!*host || *host == '/' || isspace((unsigned char)*host)) return false;
        out->kind = TF_LINK_URL;
        memcpy(out->target, buf, len + 1);
        return true;
    }
    if (starts_with_ci(buf, "file://")) {
        if (!decode_file_uri(buf, out->target, sizeof out->target)) return false;
        out->kind = TF_LINK_FILE;
        return true;
    }

    size_t plen = strip_line_col_suffix(buf, len);
    if (plen == 0 || !looks_like_file_path(buf, plen)) return false;
    out->kind = TF_LINK_FILE;
    memcpy(out->target, buf, plen);
    out->target[plen] = '\0';
    return true;
}

bool tf_selected_path_clean(const char *raw, char *out, size_t out_cap) {
    if (!raw || !out || out_cap < 2) return false;
    while (*raw && isspace((unsigned char)*raw)) raw++;
    size_t len = strlen(raw);
    while (len > 0 && isspace((unsigned char)raw[len - 1])) len--;
    if (len == 0) return false;

    bool quoted = false;
    if (len >= 2 && ((raw[0] == '\'' && raw[len - 1] == '\'') || (raw[0] == '"' && raw[len - 1] == '"'))) {
        raw++;
        len -= 2;
        quoted = true;
    }
    /* Strip unquoted ls -F executable '*' suffix */
    if (!quoted && len > 1 && raw[len - 1] == '*') len--;
    if (len == 0 || len >= out_cap || has_bad_ctrl(raw, len)) return false;
    memcpy(out, raw, len);
    out[len] = '\0';
    return true;
}
