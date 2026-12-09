#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "settings.h"
#include "aead_gcm.h"
#include "app_config.h"
#include "app_log.h"
#include "platform.h"
#include <yyjson.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0600
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#include <shlobj.h>
#include <wchar.h>
typedef wchar_t path_char;
/* shortcut: GetTempFileNameW uses MAX_PATH, switch to long-path-aware file creation if needed. */
enum { SETTINGS_PATH_CAP = MAX_PATH };
#else
#include <sys/stat.h>
#include <unistd.h>
typedef char path_char;
enum { SETTINGS_PATH_CAP = PATH_MAX };
#endif

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap > 0) snprintf(err, cap, "%s", msg ? msg : "");
}

static bool has_non_ws(const char *s) {
    if (!s) return false;
    while (*s) {
        if (!isspace((unsigned char)*s)) return true;
        s++;
    }
    return false;
}

/* ------------------------------------------------------------------------ */
/* Lifecycle & CRUD                                                         */
/* ------------------------------------------------------------------------ */

void app_settings_init(app_settings *s) {
    if (!s) return;
    memset(s, 0, sizeof *s);
    s->restore_session = true;
    tf_terminal_appearance_defaults(&s->terminal);
    s->appearance.theme_mode = APP_THEME_DARK;
    s->appearance.accent = CUI_ACCENT_NEUTRAL;
    s->appearance.font_scale = 1.0f;
    s->appearance.reduced_motion = false;
    s->window.width = 1000;
    s->window.height = 600;
    s->updates.check_on_startup = true;
}

void app_settings_free(app_settings *s) {
    if (!s) return;
    free(s->ssh_servers);
    free(s->quick_commands);
    s->ssh_servers = NULL;
    s->ssh_server_count = 0;
    s->ssh_server_cap = 0;
    s->quick_commands = NULL;
    s->quick_command_count = 0;
    s->quick_command_cap = 0;
}

bool app_settings_copy(app_settings *dst, const app_settings *src) {
    if (!dst || !src) return false;
    if (dst == src) return true;
    tf_ssh_profile *new_ssh = NULL;
    tf_quick_command *new_qc = NULL;
    if (src->ssh_server_count > 0) {
        new_ssh = (tf_ssh_profile *)malloc((size_t)src->ssh_server_count * sizeof(tf_ssh_profile));
        if (!new_ssh) return false;
        memcpy(new_ssh, src->ssh_servers, (size_t)src->ssh_server_count * sizeof(tf_ssh_profile));
    }
    if (src->quick_command_count > 0) {
        new_qc = (tf_quick_command *)malloc((size_t)src->quick_command_count * sizeof(tf_quick_command));
        if (!new_qc) {
            free(new_ssh);
            return false;
        }
        memcpy(new_qc, src->quick_commands, (size_t)src->quick_command_count * sizeof(tf_quick_command));
    }
    app_settings_free(dst);
    *dst = *src;
    dst->ssh_servers = new_ssh;
    dst->ssh_server_cap = src->ssh_server_count;
    dst->quick_commands = new_qc;
    dst->quick_command_cap = src->quick_command_count;
    return true;
}

void tf_ssh_profile_defaults(tf_ssh_profile *p) {
    if (!p) return;
    memset(p, 0, sizeof *p);
    tf_uuid_v4(p->id);
    snprintf(p->icon, sizeof p->icon, "%s", TF_DEFAULT_SSH_ICON);
    p->port = 22;
    snprintf(p->username, sizeof p->username, "%s", "root");
    p->authentication = TF_AUTH_PRIVATE_KEY;
}

static bool valid_ssh_host(const char *host) {
    if (!host || !host[0] || host[0] == '-') return false;
    for (const unsigned char *p = (const unsigned char *)host; *p; ++p) {
        unsigned char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == ':' || c == '-' || c == '_' || c == '%';
        if (!ok) return false;
    }
    return true;
}

static bool valid_ssh_user(const char *user) {
    if (!user || !user[0] || user[0] == '-') return false;
    for (const unsigned char *p = (const unsigned char *)user; *p; ++p) {
        unsigned char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool tf_ssh_profile_validate(const tf_ssh_profile *p, char *err, size_t err_cap) {
    if (!p) return false;
    if (!tf_uuid_valid(p->id)) {
        set_err(err, err_cap, "SSH profile has invalid UUID");
        return false;
    }
    if (!has_non_ws(p->name)) {
        set_err(err, err_cap, "SSH connection name cannot be empty");
        return false;
    }
    if (!valid_ssh_host(p->host)) {
        set_err(err, err_cap, "SSH host is invalid");
        return false;
    }
    if (p->port == 0) {
        set_err(err, err_cap, "SSH port must be between 1 and 65535");
        return false;
    }
    if (!valid_ssh_user(p->username)) {
        set_err(err, err_cap, "SSH username is invalid");
        return false;
    }
    if (p->authentication != TF_AUTH_PRIVATE_KEY && p->authentication != TF_AUTH_PASSWORD) {
        set_err(err, err_cap, "Invalid SSH authentication mode");
        return false;
    }
    if (strchr(p->remote_directory, '\n') || strchr(p->remote_directory, '\r')) {
        set_err(err, err_cap, "SSH remote directory cannot contain line breaks");
        return false;
    }
    return true;
}

bool tf_quick_command_validate(const tf_quick_command *cmd, char *err, size_t err_cap) {
    if (!cmd) return false;
    if (!tf_uuid_valid(cmd->id)) {
        set_err(err, err_cap, "Quick command has invalid UUID");
        return false;
    }
    if (!has_non_ws(cmd->name)) {
        set_err(err, err_cap, "Quick command title cannot be empty");
        return false;
    }
    if (!has_non_ws(cmd->command)) {
        set_err(err, err_cap, "Quick command text cannot be empty");
        return false;
    }
    return true;
}

bool app_settings_validate(const app_settings *s, char *err, size_t err_cap) {
    if (!s) return false;
    if (!tf_terminal_appearance_validate(&s->terminal, err, err_cap)) return false;

    for (int i = 0; i < s->ssh_server_count; ++i) {
        if (!tf_ssh_profile_validate(&s->ssh_servers[i], err, err_cap)) return false;
        for (int j = 0; j < i; ++j) {
            if (strcmp(s->ssh_servers[i].id, s->ssh_servers[j].id) == 0) {
                set_err(err, err_cap, "Duplicate SSH profile ID");
                return false;
            }
        }
    }
    for (int i = 0; i < s->quick_command_count; ++i) {
        if (!tf_quick_command_validate(&s->quick_commands[i], err, err_cap)) return false;
        for (int j = 0; j < i; ++j) {
            if (strcmp(s->quick_commands[i].id, s->quick_commands[j].id) == 0) {
                set_err(err, err_cap, "Duplicate quick command ID");
                return false;
            }
        }
        for (int j = 0; j < s->ssh_server_count; ++j) {
            if (strcmp(s->quick_commands[i].id, s->ssh_servers[j].id) == 0) {
                set_err(err, err_cap, "Duplicate ID between SSH profile and quick command");
                return false;
            }
        }
    }
    return true;
}

int app_settings_find_ssh(const app_settings *s, const char *id) {
    if (!s || !id || !id[0]) return -1;
    for (int i = 0; i < s->ssh_server_count; ++i) {
        if (strcmp(s->ssh_servers[i].id, id) == 0) return i;
    }
    return -1;
}

bool app_settings_upsert_ssh(app_settings *s, const tf_ssh_profile *profile) {
    if (!s || !profile) return false;
    int idx = app_settings_find_ssh(s, profile->id);
    if (idx >= 0) {
        s->ssh_servers[idx] = *profile;
        snprintf(s->ssh_servers[idx].icon, sizeof s->ssh_servers[idx].icon,
                 "%s", tf_ssh_icon_normalize(profile->icon));
        return true;
    }
    if (s->ssh_server_count >= s->ssh_server_cap) {
        int nc = s->ssh_server_cap ? s->ssh_server_cap * 2 : 8;
        tf_ssh_profile *np = (tf_ssh_profile *)realloc(s->ssh_servers, (size_t)nc * sizeof(tf_ssh_profile));
        if (!np) return false;
        s->ssh_servers = np;
        s->ssh_server_cap = nc;
    }
    s->ssh_servers[s->ssh_server_count] = *profile;
    snprintf(s->ssh_servers[s->ssh_server_count].icon, sizeof s->ssh_servers[0].icon,
             "%s", tf_ssh_icon_normalize(profile->icon));
    s->ssh_server_count++;
    return true;
}

bool app_settings_remove_ssh(app_settings *s, const char *id) {
    int idx = app_settings_find_ssh(s, id);
    if (idx < 0) return false;
    for (int i = idx; i + 1 < s->ssh_server_count; ++i) {
        s->ssh_servers[i] = s->ssh_servers[i + 1];
    }
    s->ssh_server_count--;
    return true;
}

int app_settings_find_quick_command(const app_settings *s, const char *id) {
    if (!s || !id || !id[0]) return -1;
    for (int i = 0; i < s->quick_command_count; ++i) {
        if (strcmp(s->quick_commands[i].id, id) == 0) return i;
    }
    return -1;
}

bool app_settings_upsert_quick_command(app_settings *s, const tf_quick_command *cmd) {
    if (!s || !cmd) return false;
    int idx = app_settings_find_quick_command(s, cmd->id);
    if (idx >= 0) {
        s->quick_commands[idx] = *cmd;
        return true;
    }
    if (s->quick_command_count >= s->quick_command_cap) {
        int nc = s->quick_command_cap ? s->quick_command_cap * 2 : 8;
        tf_quick_command *np = (tf_quick_command *)realloc(s->quick_commands, (size_t)nc * sizeof(tf_quick_command));
        if (!np) return false;
        s->quick_commands = np;
        s->quick_command_cap = nc;
    }
    s->quick_commands[s->quick_command_count++] = *cmd;
    return true;
}

bool app_settings_remove_quick_command(app_settings *s, const char *id) {
    int idx = app_settings_find_quick_command(s, id);
    if (idx < 0) return false;
    for (int i = idx; i + 1 < s->quick_command_count; ++i) {
        s->quick_commands[i] = s->quick_commands[i + 1];
    }
    s->quick_command_count--;
    return true;
}

/* ------------------------------------------------------------------------ */
/* Paths & filesystem helpers                                               */
/* ------------------------------------------------------------------------ */

static bool settings_path(path_char *path, const char *override) {
#ifdef _WIN32
    if (override) {
        if (!override[0]) return false;
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, override, -1, path, SETTINGS_PATH_CAP))
            return false;
        for (wchar_t *p = path; *p; ++p)
            if (*p == L'/') *p = L'\\';
        return true;
    }
    wchar_t name[SETTINGS_PATH_CAP];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, APP_NAME, -1, name, SETTINGS_PATH_CAP))
        return false;
    PWSTR base = NULL;
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_LocalAppData, KF_FLAG_CREATE, NULL, &base))) {
        CoTaskMemFree(base);
        return false;
    }
    int len = swprintf(path, SETTINGS_PATH_CAP, L"%ls\\%ls\\settings.json", base, name);
    CoTaskMemFree(base);
    return len >= 0 && len < SETTINGS_PATH_CAP;
#else
    if (override) {
        if (!override[0]) return false;
        int len = snprintf(path, SETTINGS_PATH_CAP, "%s", override);
        return len >= 0 && len < SETTINGS_PATH_CAP;
    }
#ifdef __APPLE__
    return macos_settings_path(path, SETTINGS_PATH_CAP);
#else
    const char *base = getenv("XDG_CONFIG_HOME");
    const char *suffix = "";
    if (!base || base[0] != '/') {
        base = getenv("HOME");
        suffix = "/.config";
    }
    if (!base || base[0] != '/') return false;
    int len = snprintf(path, SETTINGS_PATH_CAP, "%s%s/%s/settings.json", base, suffix, APP_NAME);
    return len >= 0 && len < SETTINGS_PATH_CAP;
#endif
#endif
}

#ifdef _WIN32
static bool is_directory(const wchar_t *path) {
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static bool create_directories(wchar_t *path) {
    DWORD attrs = GetFileAttributesW(path);
    if (attrs != INVALID_FILE_ATTRIBUTES) return (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (CreateDirectoryW(path, NULL)) return true;
    DWORD err = GetLastError();
    if (err == ERROR_ALREADY_EXISTS) return is_directory(path);
    if (err != ERROR_PATH_NOT_FOUND) return false;
    wchar_t *slash = wcsrchr(path, L'\\');
    if (!slash || slash == path || (slash == path + 2 && path[1] == L':')) return false;
    *slash = L'\0';
    bool parent = create_directories(path);
    *slash = L'\\';
    if (!parent) return false;
    if (CreateDirectoryW(path, NULL)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS && is_directory(path);
}
#else
static bool is_directory(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool create_directories(char *path) {
    if (mkdir(path, 0700) == 0) return true;
    if (errno == EEXIST) return is_directory(path);
    if (errno != ENOENT) return false;
    char *slash = strrchr(path, '/');
    if (!slash || slash == path) return false;
    *slash = '\0';
    bool parent = create_directories(path);
    *slash = '/';
    if (!parent) return false;
    if (mkdir(path, 0700) == 0) return true;
    return errno == EEXIST && is_directory(path);
}
#endif

static bool parent_directory(const path_char *path, path_char *dir, bool create) {
#ifdef _WIN32
    wcscpy(dir, path);
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (!slash) {
        wcscpy(dir, L".");
        return true;
    }
    if (slash == dir || (slash == dir + 2 && dir[1] == L':')) slash[1] = L'\0';
    else *slash = L'\0';
    return !create || create_directories(dir);
#else
    strcpy(dir, path);
    char *slash = strrchr(dir, '/');
    if (!slash) {
        strcpy(dir, ".");
        return true;
    }
    if (slash == dir) slash[1] = '\0';
    else *slash = '\0';
    return !create || (strcmp(dir, "/") == 0) || create_directories(dir);
#endif
}

bool app_settings_dir(char *out, size_t capacity, const char *override, bool create) {
    if (!out || capacity == 0) return false;
    out[0] = '\0';
    path_char path[SETTINGS_PATH_CAP];
    path_char dir[SETTINGS_PATH_CAP];
    if (!settings_path(path, override) || !parent_directory(path, dir, create)) return false;
#ifdef _WIN32
    int len = WideCharToMultiByte(CP_UTF8, 0, dir, -1, out, (int)capacity, NULL, NULL);
    return len > 0 && (size_t)len <= capacity;
#else
    int len = snprintf(out, capacity, "%s", dir);
    return len >= 0 && (size_t)len < capacity;
#endif
}

/* ------------------------------------------------------------------------ */
/* Keybindings                                                              */
/* ------------------------------------------------------------------------ */

int app_settings_find_keybinding(const app_settings *settings, const char *id) {
    if (!settings || !id || !id[0]) return -1;
    for (int i = 0; i < settings->keybinding_count; ++i) {
        if (strcmp(settings->keybindings[i].id, id) == 0) return i;
    }
    return -1;
}

static int find_deferred_keybinding(const app_settings *settings, const char *id) {
    if (!settings || !id || !id[0]) return -1;
    for (int i = 0; i < settings->deferred_keybinding_count; ++i) {
        if (strcmp(settings->deferred_keybindings[i].id, id) == 0) return i;
    }
    return -1;
}

int app_settings_register_keybinding(app_settings *settings, const char *id,
                                     const char *label, cui_key_combo default_combo) {
    if (!settings || !id || !id[0] || !label || !label[0]) return -1;
    size_t id_len = strlen(id);
    size_t label_len = strlen(label);
    if (id_len >= APP_KEYBINDING_ID_MAX || label_len >= APP_KEYBINDING_LABEL_MAX) return -1;
    if (default_combo.key == CUI_KEY_NONE) default_combo.mods = 0;

    int existing = app_settings_find_keybinding(settings, id);
    if (existing >= 0) {
        memcpy(settings->keybindings[existing].label, label, label_len + 1);
        settings->keybindings[existing].default_combo = default_combo;
        return existing;
    }
    if (settings->keybinding_count >= APP_MAX_KEYBINDINGS) return -1;

    cui_key_combo combo = default_combo;
    int deferred = find_deferred_keybinding(settings, id);
    if (deferred >= 0) {
        combo = settings->deferred_keybindings[deferred].combo;
        --settings->deferred_keybinding_count;
        if (deferred < settings->deferred_keybinding_count) {
            settings->deferred_keybindings[deferred] =
                settings->deferred_keybindings[settings->deferred_keybinding_count];
        }
    }

    int index = settings->keybinding_count++;
    app_keybinding *kb = &settings->keybindings[index];
    memcpy(kb->id, id, id_len + 1);
    memcpy(kb->label, label, label_len + 1);
    kb->combo = combo;
    kb->default_combo = default_combo;
    return index;
}

void app_settings_reset_keybindings(app_settings *settings) {
    if (!settings) return;
    for (int i = 0; i < settings->keybinding_count; ++i) {
        settings->keybindings[i].combo = settings->keybindings[i].default_combo;
    }
    settings->deferred_keybinding_count = 0;
}

bool app_keybinding_pressed(cui_ctx *ui, const app_settings *settings, int index) {
    if (!ui || !settings || index < 0 || index >= settings->keybinding_count) return false;
    if (cui_wants_keyboard(ui)) return false;
    cui_key_combo combo = settings->keybindings[index].combo;
    return combo.key != CUI_KEY_NONE && cui_shortcut(ui, combo.mods, combo.key);
}

static bool is_reserved_combo(cui_key_combo combo) {
    if (combo.key == CUI_KEY_COMMA && combo.mods == CUI_MOD_PRIMARY)
        return true;
#ifdef __APPLE__
    if (combo.key == CUI_KEY_F && combo.mods == (CUI_MOD_PRIMARY | CUI_MOD_CTRL))
        return true;
    if (combo.mods == CUI_MOD_PRIMARY &&
        (combo.key == CUI_KEY_Q || combo.key == CUI_KEY_W ||
         combo.key == CUI_KEY_M || combo.key == CUI_KEY_H))
        return true;
#else
    if (combo.key == CUI_KEY_Q && combo.mods == CUI_MOD_PRIMARY)
        return true;
    if (combo.key == CUI_KEY_F11 && combo.mods == 0)
        return true;
#endif
    return false;
}

int app_keybinding_conflict(const app_settings *settings, int index) {
    if (!settings || index < 0 || index >= settings->keybinding_count) return APP_CONFLICT_NONE;
    cui_key_combo combo = settings->keybindings[index].combo;
    if (combo.key == CUI_KEY_NONE) return APP_CONFLICT_NONE;
    if (is_reserved_combo(combo)) return APP_CONFLICT_SETTINGS;
    for (int i = 0; i < settings->keybinding_count; ++i) {
        if (i == index) continue;
        cui_key_combo other = settings->keybindings[i].combo;
        if (other.key == combo.key && other.mods == combo.mods) return i;
    }
    return APP_CONFLICT_NONE;
}

/* ------------------------------------------------------------------------ */
/* JSON helpers & atomic write                                              */
/* ------------------------------------------------------------------------ */

static bool write_settings(const path_char *path, yyjson_mut_doc *doc) {
    path_char temp[SETTINGS_PATH_CAP];
    path_char dir[SETTINGS_PATH_CAP];
    if (!parent_directory(path, dir, true)) return false;
#ifdef _WIN32
    if (!GetTempFileNameW(dir, L"cfg", 0, temp)) return false;
    FILE *file = _wfopen(temp, L"wb");
#else
    int len = snprintf(temp, sizeof temp, "%s.XXXXXX", path);
    if (len < 0 || (size_t)len >= sizeof temp) return false;
    int fd = mkstemp(temp);
    if (fd < 0) return false;
    fchmod(fd, 0600);
    FILE *file = fdopen(fd, "wb");
    if (!file) close(fd);
#endif
    bool written = file && yyjson_mut_write_fp(file, doc, YYJSON_WRITE_PRETTY_TWO_SPACES, NULL, NULL);
    if (file && written) {
        fflush(file);
#ifndef _WIN32
        fsync(fileno(file));
#endif
    }
    if (file && fclose(file) != 0) written = false;
#ifdef _WIN32
    if (written && MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(temp);
#else
    if (written && rename(temp, path) == 0) return true;
    unlink(temp);
#endif
    return false;
}

static char *read_file_capped(const path_char *path, size_t max_bytes, size_t *out_len, bool *not_found) {
    if (not_found) *not_found = false;
    if (out_len) *out_len = 0;
#ifdef _WIN32
    FILE *file = _wfopen(path, L"rb");
#else
    FILE *file = fopen(path, "rb");
#endif
    if (!file) {
        if (not_found && errno == ENOENT) *not_found = true;
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) == 0) {
        long sz = ftell(file);
        if (sz > (long)max_bytes) {
            fclose(file);
            return NULL;
        }
        rewind(file);
    }
    size_t cap = 4096, len = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) {
        fclose(file);
        return NULL;
    }
    for (;;) {
        if (len + 4096 > cap) {
            size_t nc = cap * 2;
            if (nc > max_bytes + 2) nc = max_bytes + 2;
            char *nb = (char *)realloc(buf, nc);
            if (!nb) {
                free(buf);
                fclose(file);
                return NULL;
            }
            buf = nb;
            cap = nc;
        }
        size_t want = cap - len - 1;
        size_t n = fread(buf + len, 1, want, file);
        len += n;
        if (len > max_bytes) {
            free(buf);
            fclose(file);
            return NULL;
        }
        if (n < want) {
            if (ferror(file)) {
                free(buf);
                fclose(file);
                return NULL;
            }
            break;
        }
    }
    fclose(file);
    buf[len] = '\0';
    if (out_len) *out_len = len;
    return buf;
}

static const struct {
    int bit;
    const char *name;
} mod_entries[] = {
    { CUI_MOD_SHIFT, "shift" },
    { CUI_MOD_CTRL, "ctrl" },
    { CUI_MOD_ALT, "alt" },
    { CUI_MOD_SUPER, "super" },
};

static const char *const theme_names[APP_THEME_COUNT] = {
    "system", "light", "dark",
};

static double json_number(yyjson_val *value) {
    return yyjson_is_num(value) ? yyjson_get_num(value) : NAN;
}

static const char *json_cstr(yyjson_val *value, size_t *out_len) {
    if (!yyjson_is_str(value)) return NULL;
    const char *text = yyjson_get_str(value);
    size_t len = yyjson_get_len(value);
    if (!text || memchr(text, '\0', len)) return NULL;
    if (out_len) *out_len = len;
    return text;
}

static bool json_int_in_range(yyjson_val *value, int min, int max, int *out) {
    double n = json_number(value);
    if (!(n >= min && n <= max && n == floor(n))) return false;
    *out = (int)n;
    return true;
}

static bool str_eq_ignore_case(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

static bool parse_theme_mode(yyjson_val *value, app_theme_mode *out) {
    const char *text = json_cstr(value, NULL);
    if (!text) return false;
    for (int i = 0; i < APP_THEME_COUNT; ++i) {
        if (str_eq_ignore_case(text, theme_names[i])) {
            *out = (app_theme_mode)i;
            return true;
        }
    }
    return false;
}

static bool parse_accent(yyjson_val *value, cui_accent *out) {
    const char *text = json_cstr(value, NULL);
    if (!text) return false;
    for (int i = 0; i < CUI_ACCENT_COUNT; ++i) {
        if (str_eq_ignore_case(text, cui_accent_name((cui_accent)i))) {
            *out = (cui_accent)i;
            return true;
        }
    }
    return false;
}

static bool parse_key(yyjson_val *value, cui_key *out) {
    size_t len = 0;
    const char *text = json_cstr(value, &len);
    if (!text) return false;
    if (len == 0) {
        *out = CUI_KEY_NONE;
        return true;
    }
    for (int k = 1; k < CUI_KEY_COUNT; ++k) {
        if (strcmp(cui_key_name((cui_key)k), text) == 0) {
            *out = (cui_key)k;
            return true;
        }
    }
    return false;
}

static bool parse_mods(yyjson_val *value, int *out) {
    const char *text = json_cstr(value, NULL);
    if (!text) return false;
    int bits = 0;
    const char *p = text;
    while (*p) {
        while (*p == ' ') ++p;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != ' ') ++p;
        size_t tok_len = (size_t)(p - start);
        int matched = 0;
        for (size_t i = 0; i < sizeof mod_entries / sizeof mod_entries[0]; ++i) {
            if (strlen(mod_entries[i].name) == tok_len &&
                memcmp(mod_entries[i].name, start, tok_len) == 0) {
                matched = mod_entries[i].bit;
                break;
            }
        }
        if (!matched) return false;
        bits |= matched;
    }
    *out = bits;
    return true;
}

static void format_mods(int mods, char *buf, size_t cap) {
    size_t used = 0;
    buf[0] = '\0';
    for (size_t i = 0; i < sizeof mod_entries / sizeof mod_entries[0]; ++i) {
        if (!(mods & mod_entries[i].bit)) continue;
        int n = snprintf(buf + used, cap - used, "%s%s", used ? " " : "", mod_entries[i].name);
        if (n > 0 && (size_t)n < cap - used) used += (size_t)n;
    }
}

static bool parse_u8_array(yyjson_val *arr, uint8_t *out, size_t max_len, size_t *out_len) {
    if (!yyjson_is_arr(arr)) return false;
    size_t n = yyjson_arr_size(arr);
    if (n > max_len) return false;
    size_t idx = 0, max = 0;
    yyjson_val *v = NULL;
    yyjson_arr_foreach(arr, idx, max, v) {
        int byte_val = 0;
        if (!json_int_in_range(v, 0, 255, &byte_val)) return false;
        out[idx] = (uint8_t)byte_val;
    }
    if (out_len) *out_len = n;
    return true;
}

static bool load_legacy_key_adjacent(const path_char *settings_filepath, uint8_t out_key[32]) {
    path_char dir[SETTINGS_PATH_CAP];
    if (!parent_directory(settings_filepath, dir, false)) return false;
    path_char key_path[SETTINGS_PATH_CAP];
#ifdef _WIN32
    int len = swprintf(key_path, SETTINGS_PATH_CAP, L"%ls\\credentials.key", dir);
    if (len < 0 || len >= SETTINGS_PATH_CAP) return false;
    FILE *f = _wfopen(key_path, L"rb");
#else
    int len = snprintf(key_path, SETTINGS_PATH_CAP, "%s/credentials.key", dir);
    if (len < 0 || len >= SETTINGS_PATH_CAP) return false;
    FILE *f = fopen(key_path, "rb");
#endif
    if (!f) return false;
    size_t n = fread(out_key, 1, 32, f);
    int extra = fgetc(f);
    fclose(f);
    return n == 32 && extra == EOF;
}

static bool parse_ssh_servers(yyjson_val *arr, const path_char *src_path,
                              app_settings *dst, bool *migrated_legacy,
                              char *err, size_t err_cap) {
    if (!yyjson_is_arr(arr)) {
        set_err(err, err_cap, "ssh_servers must be an array");
        return false;
    }
    free(dst->ssh_servers);
    dst->ssh_servers = NULL;
    dst->ssh_server_count = 0;
    dst->ssh_server_cap = 0;

    bool have_legacy_key = false;
    uint8_t legacy_key[32];

    size_t idx = 0, max = 0;
    yyjson_val *item = NULL;
    yyjson_arr_foreach(arr, idx, max, item) {
        if (!yyjson_is_obj(item)) {
            set_err(err, err_cap, "Invalid SSH server entry");
            return false;
        }
        tf_ssh_profile p;
        tf_ssh_profile_defaults(&p);

        const char *s = NULL;
        size_t slen = 0;
        if ((s = json_cstr(yyjson_obj_get(item, "id"), &slen)) != NULL && slen < sizeof p.id)
            memcpy(p.id, s, slen + 1);
        if ((s = json_cstr(yyjson_obj_get(item, "name"), &slen)) != NULL && slen < sizeof p.name)
            memcpy(p.name, s, slen + 1);
        if ((s = json_cstr(yyjson_obj_get(item, "icon"), &slen)) != NULL)
            snprintf(p.icon, sizeof p.icon, "%s", tf_ssh_icon_normalize(s));
        if ((s = json_cstr(yyjson_obj_get(item, "host"), &slen)) != NULL && slen < sizeof p.host)
            memcpy(p.host, s, slen + 1);
        yyjson_val *port_val = yyjson_obj_get(item, "port");
        if (port_val) {
            int pv = 0;
            if (!json_int_in_range(port_val, 1, 65535, &pv)) {
                set_err(err, err_cap, "Invalid SSH port");
                return false;
            }
            p.port = (uint16_t)pv;
        }
        if ((s = json_cstr(yyjson_obj_get(item, "username"), &slen)) != NULL && slen < sizeof p.username)
            memcpy(p.username, s, slen + 1);
        yyjson_val *auth_val = yyjson_obj_get(item, "authentication");
        if (auth_val) {
            const char *as = json_cstr(auth_val, NULL);
            if (!as) {
                set_err(err, err_cap, "Invalid SSH authentication value");
                return false;
            }
            if (strcmp(as, "password") == 0) p.authentication = TF_AUTH_PASSWORD;
            else if (strcmp(as, "privateKey") == 0) p.authentication = TF_AUTH_PRIVATE_KEY;
            else {
                set_err(err, err_cap, "Unknown SSH authentication mode");
                return false;
            }
        }
        if ((s = json_cstr(yyjson_obj_get(item, "private_key"), &slen)) != NULL && slen < sizeof p.private_key)
            memcpy(p.private_key, s, slen + 1);
        if ((s = json_cstr(yyjson_obj_get(item, "remote_directory"), &slen)) != NULL && slen < sizeof p.remote_directory)
            memcpy(p.remote_directory, s, slen + 1);
        if ((s = json_cstr(yyjson_obj_get(item, "run_command"), &slen)) != NULL && slen < sizeof p.run_command)
            memcpy(p.run_command, s, slen + 1);

        yyjson_val *sec_val = yyjson_obj_get(item, "password");
        if (!sec_val) sec_val = yyjson_obj_get(item, "secret");
        if (sec_val && !yyjson_is_null(sec_val)) {
            if (yyjson_is_str(sec_val)) {
                s = json_cstr(sec_val, &slen);
                if (!s || slen >= sizeof p.secret) {
                    set_err(err, err_cap, "Invalid saved SSH password");
                    return false;
                }
                memcpy(p.secret, s, slen + 1);
            } else if (yyjson_is_obj(sec_val) && src_path) {
                /* Legacy Rust { nonce: [u8;12], ciphertext: [...] } object using adjacent credentials.key. */
                if (!have_legacy_key) have_legacy_key = load_legacy_key_adjacent(src_path, legacy_key);
                uint8_t nonce[12], ct[1024];
                size_t nlen = 0, clen = 0;
                char plain[512];
                if (!have_legacy_key ||
                    !parse_u8_array(yyjson_obj_get(sec_val, "nonce"), nonce, sizeof nonce, &nlen) || nlen != 12 ||
                    !parse_u8_array(yyjson_obj_get(sec_val, "ciphertext"), ct, sizeof ct, &clen) ||
                    !tf_secret_decrypt_legacy(legacy_key, nonce, ct, clen, p.id, plain, sizeof plain) ||
                    !tf_secret_encrypt(p.id, plain, p.secret, sizeof p.secret)) {
                    set_err(err, err_cap, "Could not migrate legacy SSH password");
                    return false;
                }
                if (migrated_legacy) *migrated_legacy = true;
            }
        }
        if (!tf_ssh_profile_validate(&p, err, err_cap)) return false;
        if (!app_settings_upsert_ssh(dst, &p)) return false;
    }
    return true;
}

static bool parse_quick_commands(yyjson_val *arr, app_settings *dst, char *err, size_t err_cap) {
    if (!yyjson_is_arr(arr)) {
        set_err(err, err_cap, "quick_commands must be an array");
        return false;
    }
    free(dst->quick_commands);
    dst->quick_commands = NULL;
    dst->quick_command_count = 0;
    dst->quick_command_cap = 0;

    size_t idx = 0, max = 0;
    yyjson_val *item = NULL;
    yyjson_arr_foreach(arr, idx, max, item) {
        if (!yyjson_is_obj(item)) {
            set_err(err, err_cap, "Invalid quick command entry");
            return false;
        }
        tf_quick_command c;
        memset(&c, 0, sizeof c);
        const char *s = NULL;
        size_t slen = 0;
        if ((s = json_cstr(yyjson_obj_get(item, "id"), &slen)) != NULL && slen < sizeof c.id)
            memcpy(c.id, s, slen + 1);
        if ((s = json_cstr(yyjson_obj_get(item, "name"), &slen)) != NULL && slen < sizeof c.name)
            memcpy(c.name, s, slen + 1);
        if ((s = json_cstr(yyjson_obj_get(item, "command"), &slen)) != NULL && slen < sizeof c.command)
            memcpy(c.command, s, slen + 1);
        if (!tf_quick_command_validate(&c, err, err_cap)) return false;
        if (!app_settings_upsert_quick_command(dst, &c)) return false;
    }
    return true;
}

static bool load_settings_internal(app_settings *settings, const char *override,
                                   bool backup_mode, bool *had_error,
                                   char *err, size_t err_cap) {
    if (had_error) *had_error = false;
    set_err(err, err_cap, "");
    if (!settings) return false;
    path_char path[SETTINGS_PATH_CAP];
    if (!settings_path(path, override)) {
        set_err(err, err_cap, "Invalid settings file path");
        if (had_error) *had_error = true;
        return false;
    }
    bool not_found = false;
    size_t json_len = 0;
    char *raw = read_file_capped(path, TF_MAX_JSON_BYTES, &json_len, &not_found);
    if (!raw) {
        if (not_found && !backup_mode) return false;
        if (had_error) *had_error = true;
        set_err(err, err_cap, not_found ? "Settings file not found" : "Could not read settings file (or exceeds 16 MiB)");
        app_log_warn("Could not read settings.json");
        return false;
    }
    yyjson_doc *doc = yyjson_read(raw, json_len, YYJSON_READ_ALLOW_BOM);
    free(raw);
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        app_log_warn("Invalid settings.json: root is not a JSON object");
        yyjson_doc_free(doc);
        if (had_error) *had_error = true;
        set_err(err, err_cap, "Settings file is not a valid JSON object");
        return false;
    }

    if (backup_mode) {
        /* Rust backup validation: require font_family & font_size (or C settings sections). */
        bool has_rust = yyjson_obj_get(root, "font_family") && yyjson_obj_get(root, "font_size");
        bool has_c = yyjson_obj_get(root, "appearance") || yyjson_obj_get(root, "keybindings");
        if (!has_rust && !has_c) {
            yyjson_doc_free(doc);
            if (had_error) *had_error = true;
            set_err(err, err_cap, "File does not look like a TerminalFlow settings backup");
            return false;
        }
    }

    app_settings loaded;
    memset(&loaded, 0, sizeof loaded);
    if (!app_settings_copy(&loaded, settings)) {
        yyjson_doc_free(doc);
        if (had_error) *had_error = true;
        set_err(err, err_cap, "Out of memory loading settings");
        return false;
    }

    bool applied = false;
    bool strict_fail = false;
    bool migrated_legacy = false;
    size_t len = 0;
    const char *text = NULL;

    /* TerminalFlow top-level fields (compatible with Rust settings.json). */
    yyjson_val *v = yyjson_obj_get(root, "restore_session");
    if (yyjson_is_bool(v)) {
        loaded.restore_session = yyjson_get_bool(v);
        applied = true;
    }
    v = yyjson_obj_get(root, "default_directory");
    if (yyjson_is_null(v)) {
        loaded.default_directory[0] = '\0';
        applied = true;
    } else if ((text = json_cstr(v, &len)) != NULL && len < sizeof loaded.default_directory) {
        memcpy(loaded.default_directory, text, len + 1);
        applied = true;
    }
    if ((text = json_cstr(yyjson_obj_get(root, "font_family"), &len)) != NULL &&
        len < sizeof loaded.terminal.font_family) {
        memcpy(loaded.terminal.font_family, text, len + 1);
        applied = true;
    }
    v = yyjson_obj_get(root, "font_size");
    if (v) {
        double fs = json_number(v);
        if (isfinite(fs) && fs >= TF_FONT_SIZE_MIN && fs <= TF_FONT_SIZE_MAX) {
            loaded.terminal.font_size = (float)fs;
            applied = true;
        } else {
            strict_fail = true;
            set_err(err, err_cap, "Invalid font_size in settings");
        }
    }
    bool scheme_loaded = false;
    bool theme_loaded = false;
    if (!strict_fail && (text = json_cstr(yyjson_obj_get(root, "scheme"), &len)) != NULL &&
        len < sizeof loaded.terminal.scheme) {
        if (tf_scheme_find(text)) {
            memcpy(loaded.terminal.scheme, text, len + 1);
            applied = true;
            scheme_loaded = true;
        } else {
            strict_fail = true;
            set_err(err, err_cap, "Unknown color scheme in settings");
        }
    }
    v = yyjson_obj_get(root, "font_weight");
    if (!strict_fail && v) {
        int fw = 0;
        if (json_int_in_range(v, 100, 900, &fw) && tf_font_weight_valid(fw)) {
            loaded.terminal.font_weight = fw;
            applied = true;
        } else {
            strict_fail = true;
            set_err(err, err_cap, "Invalid font_weight in settings");
        }
    }
    v = yyjson_obj_get(root, "line_height");
    if (!strict_fail && v) {
        double lh = json_number(v);
        if (isfinite(lh) && lh >= TF_LINE_HEIGHT_MIN && lh <= TF_LINE_HEIGHT_MAX) {
            loaded.terminal.line_height = (float)lh;
            applied = true;
        } else {
            strict_fail = true;
            set_err(err, err_cap, "Invalid line_height in settings");
        }
    }
    v = yyjson_obj_get(root, "cursor_shape");
    if (!strict_fail && v) {
        tf_cursor_shape cs = TF_CURSOR_BAR;
        if (tf_cursor_shape_parse(json_cstr(v, NULL), &cs)) {
            loaded.terminal.cursor_shape = cs;
            applied = true;
        } else {
            strict_fail = true;
            set_err(err, err_cap, "Invalid cursor_shape in settings");
        }
    }
    v = yyjson_obj_get(root, "cursor_blink");
    if (!strict_fail && yyjson_is_bool(v)) {
        loaded.terminal.cursor_blink = yyjson_get_bool(v);
        applied = true;
    }
    v = yyjson_obj_get(root, "cursor_width");
    if (!strict_fail && v) {
        double cw = json_number(v);
        if (isfinite(cw) && cw >= TF_CURSOR_WIDTH_MIN && cw <= TF_CURSOR_WIDTH_MAX) {
            loaded.terminal.cursor_width = (float)cw;
            applied = true;
        } else {
            strict_fail = true;
            set_err(err, err_cap, "Invalid cursor_width in settings");
        }
    }
    v = yyjson_obj_get(root, "cursor_color");
    if (!strict_fail && v) {
        if (yyjson_is_null(v)) {
            loaded.terminal.cursor_color[0] = '\0';
            applied = true;
        } else if ((text = json_cstr(v, &len)) != NULL && len < sizeof loaded.terminal.cursor_color &&
                   (len == 0 || tf_hex_color_parse(text, NULL))) {
            memcpy(loaded.terminal.cursor_color, text, len + 1);
            applied = true;
        } else {
            strict_fail = true;
            set_err(err, err_cap, "Invalid cursor_color in settings");
        }
    }
    v = yyjson_obj_get(root, "selection_color");
    if (!strict_fail && v) {
        if (yyjson_is_null(v)) {
            loaded.terminal.selection_color[0] = '\0';
            applied = true;
        } else if ((text = json_cstr(v, &len)) != NULL && len < sizeof loaded.terminal.selection_color &&
                   (len == 0 || tf_hex_color_parse(text, NULL))) {
            memcpy(loaded.terminal.selection_color, text, len + 1);
            applied = true;
        } else {
            strict_fail = true;
            set_err(err, err_cap, "Invalid selection_color in settings");
        }
    }

    v = yyjson_obj_get(root, "ssh_servers");
    if (!strict_fail && v) {
        if (parse_ssh_servers(v, path, &loaded, &migrated_legacy, err, err_cap)) {
            applied = true;
        } else {
            strict_fail = true;
        }
    }
    v = yyjson_obj_get(root, "quick_commands");
    if (!strict_fail && v) {
        if (parse_quick_commands(v, &loaded, err, err_cap)) {
            applied = true;
        } else {
            strict_fail = true;
        }
    }

    /* App chrome sections (c-terminal native). */
    yyjson_val *appearance = yyjson_obj_get(root, "appearance");
    if (!strict_fail && yyjson_is_obj(appearance)) {
        if (parse_theme_mode(yyjson_obj_get(appearance, "theme"), &loaded.appearance.theme_mode)) {
            applied = true;
            theme_loaded = true;
        }
        if (parse_accent(yyjson_obj_get(appearance, "accent"), &loaded.appearance.accent))
            applied = true;
        double scale = json_number(yyjson_obj_get(appearance, "font_scale"));
        if (isfinite(scale) && scale >= FONT_SCALE_MIN - 1e-4 && scale <= FONT_SCALE_MAX + 1e-4) {
            if (scale < FONT_SCALE_MIN) scale = FONT_SCALE_MIN;
            if (scale > FONT_SCALE_MAX) scale = FONT_SCALE_MAX;
            loaded.appearance.font_scale = (float)scale;
            applied = true;
        }
        yyjson_val *reduced = yyjson_obj_get(appearance, "reduced_motion");
        if (yyjson_is_bool(reduced)) {
            loaded.appearance.reduced_motion = yyjson_get_bool(reduced);
            applied = true;
        }
    }
    if (!strict_fail && scheme_loaded && !theme_loaded) {
        const tf_color_scheme *sc = tf_scheme_find(loaded.terminal.scheme);
        if (sc) loaded.appearance.theme_mode = sc->light ? APP_THEME_LIGHT : APP_THEME_DARK;
    }

    yyjson_val *window = yyjson_obj_get(root, "window");
    if (!strict_fail && yyjson_is_obj(window)) {
        int wx = 0, wy = 0;
        if (json_int_in_range(yyjson_obj_get(window, "x"), APP_WINDOW_POS_MIN, APP_WINDOW_POS_MAX, &wx) &&
            json_int_in_range(yyjson_obj_get(window, "y"), APP_WINDOW_POS_MIN, APP_WINDOW_POS_MAX, &wy)) {
            loaded.window.has_pos = true;
            loaded.window.x = wx;
            loaded.window.y = wy;
            applied = true;
        }
        if (json_int_in_range(yyjson_obj_get(window, "width"), WINDOW_WIDTH_MIN, WINDOW_WIDTH_MAX, &loaded.window.width))
            applied = true;
        if (json_int_in_range(yyjson_obj_get(window, "height"), WINDOW_HEIGHT_MIN, WINDOW_HEIGHT_MAX, &loaded.window.height))
            applied = true;
        yyjson_val *fullscreen = yyjson_obj_get(window, "fullscreen");
        if (yyjson_is_bool(fullscreen)) {
            loaded.window.fullscreen = yyjson_get_bool(fullscreen);
            applied = true;
        }
    }

    yyjson_val *updates = yyjson_obj_get(root, "updates");
    if (!strict_fail && yyjson_is_obj(updates)) {
        yyjson_val *check_on_startup = yyjson_obj_get(updates, "check_on_startup");
        if (yyjson_is_bool(check_on_startup)) {
            loaded.updates.check_on_startup = yyjson_get_bool(check_on_startup);
            applied = true;
        }
        yyjson_val *last_checked = yyjson_obj_get(updates, "last_checked");
        if (yyjson_is_int(last_checked) &&
            (!yyjson_is_uint(last_checked) || yyjson_get_uint(last_checked) <= (uint64_t)INT64_MAX)) {
            int64_t ts = yyjson_get_sint(last_checked);
            if (ts >= 0) {
                loaded.updates.last_checked = ts;
                applied = true;
            }
        }
    }

    yyjson_val *keybindings = yyjson_obj_get(root, "keybindings");
    if (!strict_fail && yyjson_is_obj(keybindings)) {
        size_t idx = 0, max = 0;
        yyjson_val *key_val = NULL, *entry = NULL;
        yyjson_obj_foreach(keybindings, idx, max, key_val, entry) {
            size_t id_len = 0;
            const char *id = json_cstr(key_val, &id_len);
            if (!id || id_len == 0 || id_len >= APP_KEYBINDING_ID_MAX || !yyjson_is_obj(entry))
                continue;
            cui_key key = CUI_KEY_NONE;
            int mods = 0;
            yyjson_val *mods_val = yyjson_obj_get(entry, "mods");
            bool mods_ok = mods_val ? parse_mods(mods_val, &mods) : true;
            if (!parse_key(yyjson_obj_get(entry, "key"), &key) || !mods_ok ||
                (key == CUI_KEY_NONE && mods != 0)) {
                continue;
            }
            cui_key_combo combo = { mods, key };
            int existing = app_settings_find_keybinding(&loaded, id);
            if (existing >= 0) {
                loaded.keybindings[existing].combo = combo;
                applied = true;
            } else if (loaded.defer_unknown_keybindings) {
                int def_idx = find_deferred_keybinding(&loaded, id);
                if (def_idx >= 0) {
                    loaded.deferred_keybindings[def_idx].combo = combo;
                    applied = true;
                } else if (loaded.deferred_keybinding_count < APP_MAX_KEYBINDINGS) {
                    app_deferred_keybinding *def =
                        &loaded.deferred_keybindings[loaded.deferred_keybinding_count++];
                    memcpy(def->id, id, id_len + 1);
                    def->combo = combo;
                    applied = true;
                }
            }
        }
    }

    yyjson_doc_free(doc);

    if (strict_fail || !app_settings_validate(&loaded, err, err_cap)) {
        app_settings_free(&loaded);
        if (had_error) *had_error = true;
        return false;
    }
    if (!applied) {
        app_settings_free(&loaded);
        return false;
    }

    app_settings_free(settings);
    *settings = loaded;

    if (migrated_legacy && !backup_mode) {
        /* Persist migrated enc-v1 secrets before removing legacy credentials.key. */
        if (app_settings_save(settings, override)) {
            path_char dir[SETTINGS_PATH_CAP], key_path[SETTINGS_PATH_CAP];
            if (parent_directory(path, dir, false)) {
#ifdef _WIN32
                if (swprintf(key_path, SETTINGS_PATH_CAP, L"%ls\\credentials.key", dir) > 0)
                    DeleteFileW(key_path);
#else
                if (snprintf(key_path, SETTINGS_PATH_CAP, "%s/credentials.key", dir) > 0)
                    unlink(key_path);
#endif
            }
        }
    }
    return true;
}

bool app_settings_load_ex(app_settings *settings, const char *path,
                          bool *had_error, char *err, size_t err_cap) {
    return load_settings_internal(settings, path, false, had_error, err, err_cap);
}

bool app_settings_load(app_settings *settings, const char *path) {
    return load_settings_internal(settings, path, false, NULL, NULL, 0);
}

bool app_settings_import_backup(app_settings *settings, const char *path, char *err, size_t err_cap) {
    bool had_error = false;
    return load_settings_internal(settings, path, true, &had_error, err, err_cap);
}

bool app_settings_save(const app_settings *settings, const char *override) {
    if (!settings) return false;
    path_char path[SETTINGS_PATH_CAP];
    if (!settings_path(path, override)) return false;
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (!doc) return false;
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);

    bool ok = root != NULL &&
        yyjson_mut_obj_add_bool(doc, root, "restore_session", settings->restore_session);
    if (ok) {
        if (settings->default_directory[0])
            ok = yyjson_mut_obj_add_str(doc, root, "default_directory", settings->default_directory);
        else
            ok = yyjson_mut_obj_add_null(doc, root, "default_directory");
    }
    ok = ok &&
        yyjson_mut_obj_add_str(doc, root, "font_family", settings->terminal.font_family) &&
        yyjson_mut_obj_add_real(doc, root, "font_size",
                                round((double)settings->terminal.font_size * 100.0) / 100.0) &&
        yyjson_mut_obj_add_str(doc, root, "scheme", settings->terminal.scheme) &&
        yyjson_mut_obj_add_int(doc, root, "font_weight", settings->terminal.font_weight) &&
        yyjson_mut_obj_add_real(doc, root, "line_height",
                                round((double)settings->terminal.line_height * 100.0) / 100.0) &&
        yyjson_mut_obj_add_str(doc, root, "cursor_shape",
                               tf_cursor_shape_name(settings->terminal.cursor_shape)) &&
        yyjson_mut_obj_add_bool(doc, root, "cursor_blink", settings->terminal.cursor_blink) &&
        yyjson_mut_obj_add_real(doc, root, "cursor_width",
                                round((double)settings->terminal.cursor_width * 100.0) / 100.0);
    if (ok) {
        if (settings->terminal.cursor_color[0])
            ok = yyjson_mut_obj_add_str(doc, root, "cursor_color", settings->terminal.cursor_color);
        else
            ok = yyjson_mut_obj_add_null(doc, root, "cursor_color");
    }
    if (ok) {
        if (settings->terminal.selection_color[0])
            ok = yyjson_mut_obj_add_str(doc, root, "selection_color", settings->terminal.selection_color);
        else
            ok = yyjson_mut_obj_add_null(doc, root, "selection_color");
    }

    yyjson_mut_val *ssh_arr = ok ? yyjson_mut_arr(doc) : NULL;
    ok = ok && ssh_arr && yyjson_mut_obj_add_val(doc, root, "ssh_servers", ssh_arr);
    for (int i = 0; ok && i < settings->ssh_server_count; ++i) {
        const tf_ssh_profile *p = &settings->ssh_servers[i];
        yyjson_mut_val *obj = yyjson_mut_obj(doc);
        ok = obj &&
            yyjson_mut_obj_add_str(doc, obj, "id", p->id) &&
            yyjson_mut_obj_add_str(doc, obj, "name", p->name) &&
            yyjson_mut_obj_add_str(doc, obj, "icon", tf_ssh_icon_normalize(p->icon)) &&
            yyjson_mut_obj_add_str(doc, obj, "host", p->host) &&
            yyjson_mut_obj_add_int(doc, obj, "port", p->port) &&
            yyjson_mut_obj_add_str(doc, obj, "username", p->username) &&
            yyjson_mut_obj_add_str(doc, obj, "authentication",
                                   p->authentication == TF_AUTH_PASSWORD ? "password" : "privateKey");
        if (ok) {
            if (p->private_key[0])
                ok = yyjson_mut_obj_add_str(doc, obj, "private_key", p->private_key);
            else
                ok = yyjson_mut_obj_add_null(doc, obj, "private_key");
        }
        ok = ok &&
            yyjson_mut_obj_add_str(doc, obj, "remote_directory", p->remote_directory) &&
            yyjson_mut_obj_add_str(doc, obj, "run_command", p->run_command);
        if (ok) {
            if (p->secret[0])
                ok = yyjson_mut_obj_add_str(doc, obj, "password", p->secret);
            else
                ok = yyjson_mut_obj_add_null(doc, obj, "password");
        }
        ok = ok && yyjson_mut_arr_append(ssh_arr, obj);
    }

    yyjson_mut_val *qc_arr = ok ? yyjson_mut_arr(doc) : NULL;
    ok = ok && qc_arr && yyjson_mut_obj_add_val(doc, root, "quick_commands", qc_arr);
    for (int i = 0; ok && i < settings->quick_command_count; ++i) {
        const tf_quick_command *c = &settings->quick_commands[i];
        yyjson_mut_val *obj = yyjson_mut_obj(doc);
        ok = obj &&
            yyjson_mut_obj_add_str(doc, obj, "id", c->id) &&
            yyjson_mut_obj_add_str(doc, obj, "name", c->name) &&
            yyjson_mut_obj_add_str(doc, obj, "command", c->command) &&
            yyjson_mut_arr_append(qc_arr, obj);
    }

    const char *theme_name = (settings->appearance.theme_mode >= 0 &&
                              settings->appearance.theme_mode < APP_THEME_COUNT)
        ? theme_names[settings->appearance.theme_mode] : theme_names[APP_THEME_DARK];
    yyjson_mut_val *appearance = ok ? yyjson_mut_obj(doc) : NULL;
    ok = ok && appearance &&
        yyjson_mut_obj_add_str(doc, appearance, "theme", theme_name) &&
        yyjson_mut_obj_add_str(doc, appearance, "accent", cui_accent_name(settings->appearance.accent)) &&
        yyjson_mut_obj_add_real(doc, appearance, "font_scale",
                                round((double)settings->appearance.font_scale * 100.0) / 100.0) &&
        yyjson_mut_obj_add_bool(doc, appearance, "reduced_motion", settings->appearance.reduced_motion) &&
        yyjson_mut_obj_add_val(doc, root, "appearance", appearance);

    yyjson_mut_val *window = ok ? yyjson_mut_obj(doc) : NULL;
    ok = ok && window;
    if (ok && settings->window.has_pos) {
        ok = yyjson_mut_obj_add_int(doc, window, "x", settings->window.x) &&
             yyjson_mut_obj_add_int(doc, window, "y", settings->window.y);
    }
    ok = ok &&
        yyjson_mut_obj_add_int(doc, window, "width", settings->window.width) &&
        yyjson_mut_obj_add_int(doc, window, "height", settings->window.height) &&
        yyjson_mut_obj_add_bool(doc, window, "fullscreen", settings->window.fullscreen) &&
        yyjson_mut_obj_add_val(doc, root, "window", window);

    yyjson_mut_val *updates = ok ? yyjson_mut_obj(doc) : NULL;
    ok = ok && updates &&
        yyjson_mut_obj_add_bool(doc, updates, "check_on_startup", settings->updates.check_on_startup);
    if (ok && settings->updates.last_checked > 0) {
        ok = yyjson_mut_obj_add_sint(doc, updates, "last_checked", settings->updates.last_checked);
    }
    ok = ok && yyjson_mut_obj_add_val(doc, root, "updates", updates);

    yyjson_mut_val *keybindings = ok ? yyjson_mut_obj(doc) : NULL;
    ok = ok && keybindings && yyjson_mut_obj_add_val(doc, root, "keybindings", keybindings);
    for (int i = 0; ok && i < settings->keybinding_count; ++i) {
        cui_key_combo combo = settings->keybindings[i].combo;
        char mods_buf[32];
        format_mods(combo.mods, mods_buf, sizeof mods_buf);
        yyjson_mut_val *entry = yyjson_mut_obj(doc);
        ok = entry &&
             yyjson_mut_obj_add_str(doc, entry, "key", cui_key_name(combo.key)) &&
             yyjson_mut_obj_add_strcpy(doc, entry, "mods", mods_buf) &&
             yyjson_mut_obj_add_val(doc, keybindings, settings->keybindings[i].id, entry);
    }
    bool saved = ok && write_settings(path, doc);
    yyjson_mut_doc_free(doc);
    if (!saved) app_log_error("Could not save settings.json");
    return saved;
}

bool app_settings_export_backup(const app_settings *settings, const char *path, char *err, size_t err_cap) {
    if (!app_settings_validate(settings, err, err_cap)) return false;
    if (!app_settings_save(settings, path)) {
        set_err(err, err_cap, "Could not write settings backup file");
        return false;
    }
    return true;
}
