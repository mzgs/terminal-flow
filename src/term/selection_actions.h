#ifndef TF_SELECTION_ACTIONS_H
#define TF_SELECTION_ACTIONS_H

#include <stdbool.h>
#include <stddef.h>

/* POSIX single-quote shell escaping: wraps in '...' and replaces ' with '\''. */
bool tf_shell_quote_posix(const char *s, char *out, size_t out_cap);

/* Build shell command to extract a supported archive (.tar*, .tgz, .tbz2, .txz, .gz, .bz2, .xz, .zip, .zst, .tzst).
 * Returns false if path is not a supported archive. */
bool tf_extract_archive_command(const char *path, bool is_unix, char *out, size_t out_cap);

/* Build shell command to run a Unix script (.sh or extensionless filename): chmod +x <q> && <q>.
 * Returns false if not runnable or not Unix. */
bool tf_run_script_command(const char *path, bool is_unix, char *out, size_t out_cap);

/* Build https://www.google.com/search?q=<encoded> URL for selected text. */
bool tf_google_search_url(const char *selection, char *out, size_t out_cap);

/* Resolve a selected path against cwd (handles ~/, absolute, and relative paths). */
bool tf_resolve_selected_path(const char *selection, const char *cwd, bool is_ssh,
                              char *out, size_t out_cap);

#endif /* TF_SELECTION_ACTIONS_H */
