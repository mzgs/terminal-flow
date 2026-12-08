#ifndef APP_SETTINGS_H
#define APP_SETTINGS_H

#include "appearance.h"
#include <cui/cui.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define APP_KEYBINDING_COMMAND_PALETTE "command_palette"

enum {
    WINDOW_WIDTH_MIN = 640,
    WINDOW_WIDTH_MAX = 4000,
    WINDOW_HEIGHT_MIN = 480,
    WINDOW_HEIGHT_MAX = 2400,
    APP_CONFLICT_NONE = -1,
    APP_CONFLICT_SETTINGS = -2,
    APP_MAX_KEYBINDINGS = 64,
    APP_KEYBINDING_ID_MAX = 64,
    APP_KEYBINDING_LABEL_MAX = 96,
    TF_MAX_JSON_BYTES = 16 * 1024 * 1024,
};

#define FONT_SCALE_MIN 0.85f
#define FONT_SCALE_MAX 1.35f

typedef enum {
    APP_THEME_SYSTEM = 0,
    APP_THEME_LIGHT,
    APP_THEME_DARK,
    APP_THEME_COUNT
} app_theme_mode;

typedef enum {
    TF_AUTH_PRIVATE_KEY = 0,
    TF_AUTH_PASSWORD,
} tf_ssh_auth;

typedef struct {
    char id[37];
    char name[128];
    char icon[48];
    char host[256];
    uint16_t port;
    char username[128];
    tf_ssh_auth authentication;
    char private_key[512];
    char remote_directory[512];
    char run_command[1024];
    char secret[512]; /* "enc-v1:..." encrypted password/passphrase, or empty */
} tf_ssh_profile;

typedef struct {
    char id[37];
    char name[128];
    char command[2048];
} tf_quick_command;

typedef struct {
    char id[APP_KEYBINDING_ID_MAX];
    char label[APP_KEYBINDING_LABEL_MAX];
    cui_key_combo combo;
    cui_key_combo default_combo;
} app_keybinding;

typedef struct {
    char id[APP_KEYBINDING_ID_MAX];
    cui_key_combo combo;
} app_deferred_keybinding;

typedef struct {
    /* Terminal startup & appearance preferences. */
    bool restore_session;
    char default_directory[1024];
    tf_terminal_appearance terminal;

    /* Saved SSH servers & quick commands (heap-allocated, owned by app_settings). */
    tf_ssh_profile *ssh_servers;
    int ssh_server_count;
    int ssh_server_cap;

    tf_quick_command *quick_commands;
    int quick_command_count;
    int quick_command_cap;

    /* App chrome appearance preferences. */
    struct {
        app_theme_mode theme_mode;
        cui_accent accent;
        float font_scale;
        bool reduced_motion;
    } appearance;

    /* Persisted window geometry and fullscreen state. */
    struct {
        bool has_pos;
        int x;
        int y;
        int width;
        int height;
        bool fullscreen;
    } window;

    /* Persisted update preferences. */
    struct {
        bool check_on_startup;
        int64_t last_checked;
    } updates;

    /* Configurable action keybindings (built-in + app-registered). */
    app_keybinding keybindings[APP_MAX_KEYBINDINGS];
    int keybinding_count;

    /* Internal: keybindings loaded from settings.json before actions register. */
    app_deferred_keybinding deferred_keybindings[APP_MAX_KEYBINDINGS];
    int deferred_keybinding_count;
    bool defer_unknown_keybindings;
} app_settings;

/* Lifecycle & deep copy (safe with dynamic ssh_servers / quick_commands arrays). */
void app_settings_init(app_settings *settings);
void app_settings_free(app_settings *settings);
bool app_settings_copy(app_settings *dst, const app_settings *src);

/* Validation helpers matching Rust TerminalFlow rules. */
void tf_ssh_profile_defaults(tf_ssh_profile *profile);
bool tf_ssh_profile_validate(const tf_ssh_profile *profile, char *err, size_t err_cap);
bool tf_quick_command_validate(const tf_quick_command *cmd, char *err, size_t err_cap);
bool app_settings_validate(const app_settings *settings, char *err, size_t err_cap);

/* SSH profile & quick command CRUD helpers. */
int app_settings_find_ssh(const app_settings *settings, const char *id);
bool app_settings_upsert_ssh(app_settings *settings, const tf_ssh_profile *profile);
bool app_settings_remove_ssh(app_settings *settings, const char *id);

int app_settings_find_quick_command(const app_settings *settings, const char *id);
bool app_settings_upsert_quick_command(app_settings *settings, const tf_quick_command *cmd);
bool app_settings_remove_quick_command(app_settings *settings, const char *id);

/* A NULL path uses the app's per-user settings.json. */
bool app_settings_load(app_settings *settings, const char *path);
/* Detailed load: distinguishes missing file (had_error = false) from corrupt/invalid file (had_error = true). */
bool app_settings_load_ex(app_settings *settings, const char *path,
                          bool *had_error, char *err, size_t err_cap);
bool app_settings_save(const app_settings *settings, const char *path);
/* Backup import/export compatible with Rust TerminalFlow settings.json backups. */
bool app_settings_import_backup(app_settings *settings, const char *path, char *err, size_t err_cap);
bool app_settings_export_backup(const app_settings *settings, const char *path, char *err, size_t err_cap);
bool app_settings_dir(char *out, size_t capacity, const char *path, bool create);

/* Register a keybinding (reusing any deferred combo loaded from settings.json).
 * Returns its index in settings->keybindings, or -1 on invalid input / full table. */
int app_settings_register_keybinding(app_settings *settings, const char *id,
                                     const char *label, cui_key_combo default_combo);
int app_settings_find_keybinding(const app_settings *settings, const char *id);
void app_settings_reset_keybindings(app_settings *settings);

/* Keybinding dispatch and conflict detection. */
bool app_keybinding_pressed(cui_ctx *ui, const app_settings *settings, int index);
/* Returns another conflicting keybinding index, APP_CONFLICT_SETTINGS if it
 * matches a reserved built-in shortcut, or APP_CONFLICT_NONE. */
int app_keybinding_conflict(const app_settings *settings, int index);

#endif
