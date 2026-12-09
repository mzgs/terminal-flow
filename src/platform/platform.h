#ifndef APP_PLATFORM_H
#define APP_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    APP_WINDOW_POS_MIN = -32768,
    APP_WINDOW_POS_MAX = 32768,
};

/* Platform system theme: 1 dark, 0 light, -1 unknown. */
int app_system_dark(void);

/* Human-readable OS and architecture summary (e.g. "macOS 15.3.1 (arm64)"). */
bool app_os_info(char *out, size_t capacity);

/* Native window helpers (backend is cui_app_backend(NULL)). */
bool app_window_is_normal(void *native_window, const char *backend);
bool app_window_get_pos(void *native_window, const char *backend, int *x, int *y);
bool app_window_get_bounds(void *native_window, const char *backend,
                           bool *fullscreen, bool *normal,
                           int *width, int *height,
                           bool *has_pos, int *x, int *y);
bool app_window_set_pos(void *native_window, const char *backend, int x, int y);
void app_window_center(void *native_window, const char *backend, int width, int height);
void app_window_apply_metadata(void *native_window, const char *backend);
void app_window_set_dark(void *native_window, const char *backend, bool dark);
void app_window_set_bg(void *native_window, const char *backend, uint8_t r, uint8_t g, uint8_t b);
void app_platform_shutdown(void);

typedef struct {
    void *user;
    void (*on_moved)(void *user);
    void (*on_closing)(void *user);
    bool (*on_should_close)(void *user);
    void (*on_theme_changed)(void *user);
} app_window_hooks;
void app_window_set_hooks(void *native_window, const char *backend, const app_window_hooks *hooks);

#ifdef __APPLE__
/* Resolve the default per-user macOS settings.json path. */
bool macos_settings_path(char *path, size_t capacity);
#endif

/* Callback polled by the updater before swapping installed files on disk. */
typedef bool (*app_updater_abort_fn)(void *user);

/* Resolve HTTP(S) redirects via HEAD and write the final URL. */
bool app_http_resolve_redirect(const char *url, char *final_url, size_t capacity,
                               app_updater_abort_fn should_abort, void *abort_user,
                               char *err, size_t err_cap);

/* True when the running installation can be updated in place. */
bool app_updater_can_self_update(void);

/* Download, extract, and atomically replace the running app on disk. */
bool app_updater_install_release(const char *repo, const char *tag,
                                 char *relaunch_path, size_t relaunch_cap,
                                 app_updater_abort_fn should_abort, void *abort_user,
                                 char *err, size_t err_cap);

#ifdef __APPLE__
/* Verify staged_bundle's code signature against installed_bundle's signing identity. */
bool macos_updater_verify_bundle_signature(const char *installed_bundle,
                                           const char *staged_bundle,
                                           bool *out_has_cert_identity,
                                           app_updater_abort_fn should_abort,
                                           void *abort_user,
                                           char *err, size_t err_cap);
#endif

/* OS directory, process, resource, window activation & URL-scheme helpers. */
bool app_home_dir(char *out, size_t capacity);
bool app_downloads_dir(char *out, size_t capacity);
bool app_expand_tilde(const char *path, char *out, size_t capacity);
bool app_is_directory(const char *path);
bool app_is_regular_file(const char *path);
bool app_process_cwd(int pid, char *out, size_t capacity);
bool app_process_exe_name(int pid, char *out, size_t capacity);
bool app_executable_path(char *out, size_t capacity);
/* Resolves a bundled asset relative path (e.g. "fonts/FiraCode-400.ttf" or "ssh-icons/docker.png"). */
bool app_resource_path(const char *rel, char *out, size_t capacity);
void app_activate_window(void *native_window, const char *backend);
void app_window_start_drag(void *native_window, const char *backend);
typedef enum {
    APP_FILE_OPEN = 0,
    APP_FILE_SAVE,
    APP_FILE_FOLDER,
} app_file_dialog_kind;

/* Native in-process file dialog on macOS (AppKit NSOpenPanel/NSSavePanel).
 * Sets *supported = false on platforms where the caller should fall back to cui_app_file_dialog. */
bool app_native_file_dialog(app_file_dialog_kind kind, const char *title,
                            const char *default_dir, const char *default_name,
                            const char *filter_ext, char *out, size_t capacity,
                            bool *supported);

void app_url_install_handler(void);
bool app_url_pop(char *out, size_t capacity);

#endif
