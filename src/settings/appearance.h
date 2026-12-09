#ifndef TF_APPEARANCE_H
#define TF_APPEARANCE_H

#include <cui/cui.h>
#include <cui/cui_vterm.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TF_SCHEME_COUNT = 12,
    TF_FONT_COUNT = 10,
    TF_FONT_WEIGHT_COUNT = 5,
    TF_SSH_ICON_COUNT = 47,
};

#define TF_DEFAULT_SCHEME "midnight-blue"
#define TF_DEFAULT_FONT_FAMILY "JetBrains Mono"
#define TF_DEFAULT_FONT_SIZE 14.0f
#define TF_FONT_SIZE_MIN 10.0f
#define TF_FONT_SIZE_MAX 32.0f
#define TF_DEFAULT_FONT_WEIGHT 400
#define TF_DEFAULT_LINE_HEIGHT 1.35f
#define TF_LINE_HEIGHT_MIN 1.0f
#define TF_LINE_HEIGHT_MAX 2.0f
#define TF_DEFAULT_CURSOR_WIDTH 2.0f
#define TF_CURSOR_WIDTH_MIN 1.0f
#define TF_CURSOR_WIDTH_MAX 6.0f
#define TF_DEFAULT_SSH_ICON "linux"

typedef enum {
    TF_CURSOR_BAR = 0,
    TF_CURSOR_BLOCK,
    TF_CURSOR_UNDERLINE,
    TF_CURSOR_COUNT
} tf_cursor_shape;

typedef struct {
    const char *id;
    const char *name;
    bool light;
    uint32_t background;
    uint32_t foreground;
    uint32_t cursor;
    uint32_t selection;
    float selection_alpha;
    uint32_t selection_foreground;
    uint32_t ansi[16];
} tf_color_scheme;

typedef struct {
    const char *family;
    const char *file_prefix; /* NULL for system font (Menlo) */
    uint16_t weights[TF_FONT_WEIGHT_COUNT];
    int weight_count;
} tf_font_spec;

typedef struct {
    char scheme[32];
    char font_family[64];
    float font_size;
    int font_weight;
    float line_height;
    tf_cursor_shape cursor_shape;
    bool cursor_blink;
    float cursor_width;
    char cursor_color[16];    /* empty = scheme default, or #RRGGBB / #RRGGBBAA */
    char selection_color[16]; /* empty = scheme default, or #RRGGBB / #RRGGBBAA */
} tf_terminal_appearance;

void tf_terminal_appearance_defaults(tf_terminal_appearance *out);
bool tf_terminal_appearance_validate(const tf_terminal_appearance *a, char *err, size_t err_cap);

const tf_color_scheme *tf_scheme_list(int *count);
const tf_color_scheme *tf_scheme_find(const char *id);
int tf_scheme_index(const char *id);

const tf_font_spec *tf_font_list(int *count);
const tf_font_spec *tf_font_find(const char *family);
bool tf_font_weight_valid(int weight);
/* Returns nearest bundled weight for a bundled font, or 0 for system/unknown fonts. */
int tf_font_best_bundled_weight(const tf_font_spec *spec, int requested_weight);

const char *tf_cursor_shape_name(tf_cursor_shape shape);
bool tf_cursor_shape_parse(const char *s, tf_cursor_shape *out);
cui_vterm_cursor_style tf_cursor_to_vterm(tf_cursor_shape shape);

/* Parses #RRGGBB or #RRGGBBAA. Returns false on invalid format. */
bool tf_hex_color_parse(const char *hex, cui_color *out);
void tf_hex_color_format(cui_color c, bool include_alpha, char out[16]);

/* Resolves the effective scheme matching the current light/dark mode. */
const tf_color_scheme *tf_effective_scheme(const char *scheme_id, bool dark_mode);

/* Applies a color scheme's palette to all CUI theme tokens (surfaces, text, borders, tones). */
void tf_scheme_apply_to_cui_theme(cui_theme *t, const tf_color_scheme *sc, cui_accent accent);

/* Builds a cui_vterm_theme from tf_terminal_appearance. */
cui_vterm_theme tf_appearance_to_vterm_theme(const tf_terminal_appearance *a);

/* Registry of all 47 bundled SSH icon IDs. */
const char *const *tf_ssh_icon_list(int *count);
const char *tf_ssh_icon_normalize(const char *id);

#endif /* TF_APPEARANCE_H */
