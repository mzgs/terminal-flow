#include "appearance.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const tf_color_scheme k_schemes[TF_SCHEME_COUNT] = {
    {
        .id = "midnight-blue", .name = "Midnight Blue", .light = false,
        .background = 0x000000, .foreground = 0xf5f5f5, .cursor = 0xf5f5f5,
        .selection = 0xffffff, .selection_alpha = 0.18f, .selection_foreground = 0xf5f5f5,
        .ansi = {
            0x000000, 0xff7b72, 0x8fe388, 0xe6c15a, 0x7aa2f7, 0xc792ea, 0x63d3ff, 0xf5f5f5,
            0x4c566a, 0xff8e8e, 0x98f5a7, 0xffe08a, 0x8db0ff, 0xd6a3ff, 0x7de3ff, 0xffffff
        }
    },
    {
        .id = "rose-pine", .name = "Rose Pine", .light = false,
        .background = 0x191724, .foreground = 0xe0def4, .cursor = 0xe0def4,
        .selection = 0xc4a7e7, .selection_alpha = 0.20f, .selection_foreground = 0xe0def4,
        .ansi = {
            0x26233a, 0xeb6f92, 0x31748f, 0xf6c177, 0x9ccfd8, 0xc4a7e7, 0x9ccfd8, 0xe0def4,
            0x6e6a86, 0xeb6f92, 0x31748f, 0xf6c177, 0xc4a7e7, 0xebbcba, 0x9ccfd8, 0xe0def4
        }
    },
    {
        .id = "dracula", .name = "Dracula", .light = false,
        .background = 0x282a36, .foreground = 0xf8f8f2, .cursor = 0xf8f8f2,
        .selection = 0xbd93f9, .selection_alpha = 0.28f, .selection_foreground = 0xf8f8f2,
        .ansi = {
            0x21222c, 0xff5555, 0x50fa7b, 0xf1fa8c, 0xbd93f9, 0xff79c6, 0x8be9fd, 0xf8f8f2,
            0x6272a4, 0xff6e6e, 0x69ff94, 0xffffa5, 0xd6acff, 0xff92df, 0xa4ffff, 0xffffff
        }
    },
    {
        .id = "solarized-dark", .name = "Solarized Dark", .light = false,
        .background = 0x002b36, .foreground = 0x839496, .cursor = 0x839496,
        .selection = 0x268bd2, .selection_alpha = 0.28f, .selection_foreground = 0x839496,
        .ansi = {
            0x073642, 0xdc322f, 0x859900, 0xb58900, 0x268bd2, 0xd33682, 0x2aa198, 0xeee8d5,
            0x002b36, 0xcb4b16, 0x586e75, 0x657b83, 0x839496, 0x6c71c4, 0x93a1a1, 0xfdf6e3
        }
    },
    {
        .id = "nord", .name = "Nord", .light = false,
        .background = 0x2e3440, .foreground = 0xd8dee9, .cursor = 0xd8dee9,
        .selection = 0x81a1c1, .selection_alpha = 0.28f, .selection_foreground = 0xd8dee9,
        .ansi = {
            0x3b4252, 0xbf616a, 0xa3be8c, 0xebcb8b, 0x81a1c1, 0xb48ead, 0x88c0d0, 0xe5e9f0,
            0x4c566a, 0xbf616a, 0xa3be8c, 0xebcb8b, 0x81a1c1, 0xb48ead, 0x8fbcbb, 0xeceff4
        }
    },
    {
        .id = "gruvbox-dark", .name = "Gruvbox Dark", .light = false,
        .background = 0x282828, .foreground = 0xebdbb2, .cursor = 0xebdbb2,
        .selection = 0x458588, .selection_alpha = 0.28f, .selection_foreground = 0xebdbb2,
        .ansi = {
            0x282828, 0xcc241d, 0x98971a, 0xd79921, 0x458588, 0xb16286, 0x689d6a, 0xa89984,
            0x928374, 0xfb4934, 0xb8bb26, 0xfabd2f, 0x83a598, 0xd3869b, 0x8ec07c, 0xebdbb2
        }
    },
    {
        .id = "tokyo-night", .name = "Tokyo Night", .light = false,
        .background = 0x1a1b26, .foreground = 0xc0caf5, .cursor = 0xc0caf5,
        .selection = 0x7aa2f7, .selection_alpha = 0.28f, .selection_foreground = 0xc0caf5,
        .ansi = {
            0x15161e, 0xf7768e, 0x9ece6a, 0xe0af68, 0x7aa2f7, 0xbb9af7, 0x7dcfff, 0xa9b1d6,
            0x414868, 0xf7768e, 0x9ece6a, 0xe0af68, 0x7aa2f7, 0xbb9af7, 0x7dcfff, 0xc0caf5
        }
    },
    {
        .id = "tomorrow-night", .name = "Tomorrow Night", .light = false,
        .background = 0x1d1f21, .foreground = 0xc5c8c6, .cursor = 0xc5c8c6,
        .selection = 0x373b41, .selection_alpha = 1.00f, .selection_foreground = 0xc5c8c6,
        .ansi = {
            0x000000, 0xcc6666, 0xb5bd68, 0xf0c674, 0x81a2be, 0xb294bb, 0x8abeb7, 0xffffff,
            0x000000, 0xcc6666, 0xb5bd68, 0xf0c674, 0x81a2be, 0xb294bb, 0x8abeb7, 0xffffff
        }
    },
    {
        .id = "catppuccin-mocha", .name = "Catppuccin Mocha", .light = false,
        .background = 0x1e1e2e, .foreground = 0xcdd6f4, .cursor = 0xcdd6f4,
        .selection = 0x89b4fa, .selection_alpha = 0.28f, .selection_foreground = 0xcdd6f4,
        .ansi = {
            0x45475a, 0xf38ba8, 0xa6e3a1, 0xf9e2af, 0x89b4fa, 0xf5c2e7, 0x94e2d5, 0xbac2de,
            0x585b70, 0xf38ba8, 0xa6e3a1, 0xf9e2af, 0x89b4fa, 0xf5c2e7, 0x94e2d5, 0xa6adc8
        }
    },
    {
        .id = "one-dark", .name = "One Dark", .light = false,
        .background = 0x1e2127, .foreground = 0xabb2bf, .cursor = 0x5c6370,
        .selection = 0x3a3f4b, .selection_alpha = 1.00f, .selection_foreground = 0xabb2bf,
        .ansi = {
            0x1e2127, 0xe06c75, 0x98c379, 0xd19a66, 0x61afef, 0xc678dd, 0x56b6c2, 0xabb2bf,
            0x5c6370, 0xe06c75, 0x98c379, 0xd19a66, 0x61afef, 0xc678dd, 0x56b6c2, 0xffffff
        }
    },
    {
        .id = "one-light", .name = "One Light", .light = true,
        .background = 0xf9f9f9, .foreground = 0x383a42, .cursor = 0x383a42,
        .selection = 0x3a3f4b, .selection_alpha = 1.00f, .selection_foreground = 0xffffff,
        .ansi = {
            0x000000, 0xe45649, 0x50a14f, 0x986801, 0x4078f2, 0xa626a4, 0x0184bc, 0xa0a1a7,
            0x383a42, 0xe45649, 0x50a14f, 0x986801, 0x4078f2, 0xa626a4, 0x0184bc, 0xffffff
        }
    },
    {
        .id = "monokai", .name = "Monokai", .light = false,
        .background = 0x272822, .foreground = 0xf8f8f2, .cursor = 0xf8f8f2,
        .selection = 0x66d9ef, .selection_alpha = 0.28f, .selection_foreground = 0xf8f8f2,
        .ansi = {
            0x272822, 0xf92672, 0xa6e22e, 0xf4bf75, 0x66d9ef, 0xae81ff, 0xa1efe4, 0xf8f8f2,
            0x75715e, 0xf92672, 0xa6e22e, 0xf4bf75, 0x66d9ef, 0xae81ff, 0xa1efe4, 0xf9f8f5
        }
    }
};

static const tf_font_spec k_fonts[TF_FONT_COUNT] = {
    { "JetBrains Mono", "JetBrainsMono", { 300, 400, 500, 600, 700 }, 5 },
    { "Fira Code",      "FiraCode",      { 300, 400, 500, 600, 700 }, 5 },
    { "Cascadia Code",  "CascadiaCode",  { 300, 400, 600, 700, 0   }, 4 },
    { "Hack",           "Hack",          { 400, 700, 0,   0,   0   }, 2 },
    { "Source Code Pro","SourceCodePro", { 300, 400, 500, 600, 700 }, 5 },
    { "Inconsolata",    "Inconsolata",   { 300, 400, 500, 600, 700 }, 5 },
    { "IBM Plex Mono",  "IBMPlexMono",   { 300, 400, 500, 600, 700 }, 5 },
    { "Ubuntu Mono",    "UbuntuMono",    { 400, 700, 0,   0,   0   }, 2 },
    { "DejaVu Sans Mono","DejaVuSansMono",{ 400, 700, 0,  0,   0   }, 2 },
    { "Menlo",          NULL,            { 400, 700, 0,   0,   0   }, 0 },
};

static const char *const k_ssh_icons[TF_SSH_ICON_COUNT] = {
    "linux", "almalinux", "alpine-linux", "amazon-rds", "amazon-s3", "amazon-web-services",
    "apache", "caddy", "centos", "cloudflare", "coolify", "db-ui", "debian", "digitalocean",
    "diskover", "docker", "drivebase", "elasticsearch", "fedora", "grafana", "hetzner",
    "kubernetes", "linuxserver-io", "mariadb", "mongodb", "mysql", "nginx",
    "nginx-proxy-manager", "opensearch", "openvpn", "portainer", "postgresql", "prometheus",
    "proxmox", "pterodactyl", "rabbitmq", "redis", "rocky-linux", "shellhub", "traefik",
    "truenas-scale", "ubuntu", "unraid", "visual-db", "vmware-esx", "windows-terminal",
    "wireguard"
};

static const char *const k_cursor_names[TF_CURSOR_COUNT] = {
    "bar", "block", "underline"
};

static cui_color rgb_u32(uint32_t hex, uint8_t a) {
    cui_color c = {
        (uint8_t)((hex >> 16) & 0xffu),
        (uint8_t)((hex >> 8) & 0xffu),
        (uint8_t)(hex & 0xffu),
        a
    };
    return c;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void tf_terminal_appearance_defaults(tf_terminal_appearance *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    snprintf(out->scheme, sizeof out->scheme, "%s", TF_DEFAULT_SCHEME);
    snprintf(out->font_family, sizeof out->font_family, "%s", TF_DEFAULT_FONT_FAMILY);
    out->font_size = TF_DEFAULT_FONT_SIZE;
    out->font_weight = TF_DEFAULT_FONT_WEIGHT;
    out->line_height = TF_DEFAULT_LINE_HEIGHT;
    out->cursor_shape = TF_CURSOR_BAR;
    out->cursor_blink = true;
    out->cursor_width = TF_DEFAULT_CURSOR_WIDTH;
    out->cursor_color[0] = '\0';
    out->selection_color[0] = '\0';
}

static bool has_non_ws(const char *s) {
    if (!s) return false;
    while (*s) {
        if (!isspace((unsigned char)*s)) return true;
        s++;
    }
    return false;
}

bool tf_terminal_appearance_validate(const tf_terminal_appearance *a, char *err, size_t err_cap) {
    if (!a) return false;
    if (!tf_scheme_find(a->scheme)) {
        if (err && err_cap) snprintf(err, err_cap, "Unknown color scheme '%s'", a->scheme);
        return false;
    }
    if (!has_non_ws(a->font_family)) {
        if (err && err_cap) snprintf(err, err_cap, "Font family cannot be empty");
        return false;
    }
    if (!isfinite(a->font_size) || a->font_size < TF_FONT_SIZE_MIN || a->font_size > TF_FONT_SIZE_MAX) {
        if (err && err_cap) snprintf(err, err_cap, "Font size must be between 10 and 32");
        return false;
    }
    if (!tf_font_weight_valid(a->font_weight)) {
        if (err && err_cap) snprintf(err, err_cap, "Font weight must be 300, 400, 500, 600, or 700");
        return false;
    }
    if (!isfinite(a->line_height) || a->line_height < TF_LINE_HEIGHT_MIN || a->line_height > TF_LINE_HEIGHT_MAX) {
        if (err && err_cap) snprintf(err, err_cap, "Line height must be between 1.0 and 2.0");
        return false;
    }
    if (a->cursor_shape < 0 || a->cursor_shape >= TF_CURSOR_COUNT) {
        if (err && err_cap) snprintf(err, err_cap, "Invalid cursor style");
        return false;
    }
    if (!isfinite(a->cursor_width) || a->cursor_width < TF_CURSOR_WIDTH_MIN || a->cursor_width > TF_CURSOR_WIDTH_MAX) {
        if (err && err_cap) snprintf(err, err_cap, "Cursor width must be between 1 and 6 px");
        return false;
    }
    cui_color tmp;
    if (a->cursor_color[0] && !tf_hex_color_parse(a->cursor_color, &tmp)) {
        if (err && err_cap) snprintf(err, err_cap, "Cursor color must be #RRGGBB or #RRGGBBAA");
        return false;
    }
    if (a->selection_color[0] && !tf_hex_color_parse(a->selection_color, &tmp)) {
        if (err && err_cap) snprintf(err, err_cap, "Selection color must be #RRGGBB or #RRGGBBAA");
        return false;
    }
    return true;
}

const tf_color_scheme *tf_scheme_list(int *count) {
    if (count) *count = TF_SCHEME_COUNT;
    return k_schemes;
}

const tf_color_scheme *tf_scheme_find(const char *id) {
    int idx = tf_scheme_index(id);
    return idx >= 0 ? &k_schemes[idx] : NULL;
}

int tf_scheme_index(const char *id) {
    if (!id || !*id) return -1;
    for (int i = 0; i < TF_SCHEME_COUNT; ++i) {
        if (strcmp(k_schemes[i].id, id) == 0) return i;
    }
    return -1;
}

const tf_font_spec *tf_font_list(int *count) {
    if (count) *count = TF_FONT_COUNT;
    return k_fonts;
}

const tf_font_spec *tf_font_find(const char *family) {
    if (!family || !*family) return NULL;
    for (int i = 0; i < TF_FONT_COUNT; ++i) {
        if (strcmp(k_fonts[i].family, family) == 0) return &k_fonts[i];
    }
    return NULL;
}

bool tf_font_weight_valid(int weight) {
    return weight == 300 || weight == 400 || weight == 500 || weight == 600 || weight == 700;
}

int tf_font_best_bundled_weight(const tf_font_spec *spec, int requested_weight) {
    if (!spec || !spec->file_prefix || spec->weight_count <= 0) return 0;
    int best = spec->weights[0];
    int best_dist = abs(best - requested_weight);
    for (int i = 1; i < spec->weight_count; ++i) {
        int w = spec->weights[i];
        int d = abs(w - requested_weight);
        if (d < best_dist) {
            best = w;
            best_dist = d;
        }
    }
    return best;
}

const char *tf_cursor_shape_name(tf_cursor_shape shape) {
    if (shape < 0 || shape >= TF_CURSOR_COUNT) return k_cursor_names[TF_CURSOR_BAR];
    return k_cursor_names[shape];
}

bool tf_cursor_shape_parse(const char *s, tf_cursor_shape *out) {
    if (!s || !out) return false;
    for (int i = 0; i < TF_CURSOR_COUNT; ++i) {
        if (strcmp(s, k_cursor_names[i]) == 0) {
            *out = (tf_cursor_shape)i;
            return true;
        }
    }
    return false;
}

cui_vterm_cursor_style tf_cursor_to_vterm(tf_cursor_shape shape) {
    switch (shape) {
    case TF_CURSOR_BLOCK:     return CUI_VTERM_CURSOR_BLOCK;
    case TF_CURSOR_UNDERLINE: return CUI_VTERM_CURSOR_UNDERLINE;
    case TF_CURSOR_BAR:
    default:                  return CUI_VTERM_CURSOR_BAR;
    }
}

bool tf_hex_color_parse(const char *hex, cui_color *out) {
    if (!hex || hex[0] != '#') return false;
    size_t len = strlen(hex);
    if (len != 7 && len != 9) return false;
    uint8_t vals[4] = { 0, 0, 0, 255 };
    int pairs = (len == 9) ? 4 : 3;
    for (int i = 0; i < pairs; ++i) {
        int hi = hex_nibble(hex[1 + i * 2]);
        int lo = hex_nibble(hex[2 + i * 2]);
        if (hi < 0 || lo < 0) return false;
        vals[i] = (uint8_t)((hi << 4) | lo);
    }
    if (out) {
        out->r = vals[0];
        out->g = vals[1];
        out->b = vals[2];
        out->a = vals[3];
    }
    return true;
}

void tf_hex_color_format(cui_color c, bool include_alpha, char out[16]) {
    if (!out) return;
    if (include_alpha && c.a < 255) {
        snprintf(out, 16, "#%02x%02x%02x%02x", c.r, c.g, c.b, c.a);
    } else {
        snprintf(out, 16, "#%02x%02x%02x", c.r, c.g, c.b);
    }
}

const tf_color_scheme *tf_effective_scheme(const char *scheme_id, bool dark_mode) {
    const tf_color_scheme *sc = tf_scheme_find(scheme_id);
    if (!sc) sc = &k_schemes[0];
    if (dark_mode && sc->light) {
        const tf_color_scheme *def = tf_scheme_find(TF_DEFAULT_SCHEME);
        return def ? def : &k_schemes[0];
    }
    if (!dark_mode && !sc->light) {
        const tf_color_scheme *lt = tf_scheme_find("one-light");
        if (lt) return lt;
    }
    return sc;
}

void tf_scheme_apply_to_cui_theme(cui_theme *t, const tf_color_scheme *sc, cui_accent accent) {
    if (!t || !sc) return;
    cui_color *c = t->colors;
    cui_color bg = rgb_u32(sc->background, 255);
    cui_color fg = rgb_u32(sc->foreground, 255);
    bool light = sc->light;

    c[CUI_TOKEN_BACKGROUND] = bg;
    c[CUI_TOKEN_FOREGROUND] = fg;

    if (light) {
        c[CUI_TOKEN_SURFACE]             = cui_mix(bg, fg, 0.035f);
        c[CUI_TOKEN_SURFACE_RAISED]      = (cui_color){ 255, 255, 255, 255 };
        c[CUI_TOKEN_SURFACE_MUTED]       = cui_mix(bg, fg, 0.065f);
        c[CUI_TOKEN_TEXT_SECONDARY]      = cui_mix(fg, bg, 0.30f);
        c[CUI_TOKEN_TEXT_MUTED]          = cui_mix(fg, bg, 0.46f);
        c[CUI_TOKEN_BORDER]              = cui_mix(bg, fg, 0.14f);
        c[CUI_TOKEN_BORDER_SUBTLE]       = cui_mix(bg, fg, 0.08f);
        c[CUI_TOKEN_BORDER_STRONG]       = cui_mix(bg, fg, 0.35f);
        c[CUI_TOKEN_CONTROL_TRACK]       = cui_mix(bg, fg, 0.15f);
        c[CUI_TOKEN_CONTROL_TRACK_HOVER] = cui_mix(bg, fg, 0.21f);
        c[CUI_TOKEN_CONTROL_THUMB]       = (cui_color){ 255, 255, 255, 255 };
        c[CUI_TOKEN_HOVER]               = cui_alpha(fg, 0.06f);
        c[CUI_TOKEN_ACTIVE]              = cui_alpha(fg, 0.10f);
        c[CUI_TOKEN_SCRIM]               = (cui_color){ 10, 10, 12, 82 };
    } else {
        /* Pure-black schemes (e.g. midnight-blue) step through their dim slate so surfaces separate cleanly. */
        bool near_black = ((int)bg.r + (int)bg.g + (int)bg.b) < 24;
        if (near_black) {
            cui_color tint = rgb_u32(sc->ansi[8], 255);
            c[CUI_TOKEN_SURFACE]             = cui_mix(bg, tint, 0.24f);
            c[CUI_TOKEN_SURFACE_RAISED]      = cui_mix(bg, tint, 0.36f);
            c[CUI_TOKEN_SURFACE_MUTED]       = cui_mix(bg, tint, 0.44f);
            c[CUI_TOKEN_BORDER]              = cui_mix(bg, tint, 0.56f);
            c[CUI_TOKEN_BORDER_SUBTLE]       = cui_mix(bg, tint, 0.44f);
            c[CUI_TOKEN_BORDER_STRONG]       = cui_mix(bg, fg, 0.36f);
            c[CUI_TOKEN_CONTROL_TRACK]       = cui_mix(bg, tint, 0.58f);
            c[CUI_TOKEN_CONTROL_TRACK_HOVER] = cui_mix(bg, tint, 0.68f);
        } else {
            c[CUI_TOKEN_SURFACE]             = cui_mix(bg, fg, 0.065f);
            c[CUI_TOKEN_SURFACE_RAISED]      = cui_mix(bg, fg, 0.12f);
            c[CUI_TOKEN_SURFACE_MUTED]       = cui_mix(bg, fg, 0.16f);
            c[CUI_TOKEN_BORDER]              = cui_mix(bg, fg, 0.20f);
            c[CUI_TOKEN_BORDER_SUBTLE]       = cui_mix(bg, fg, 0.12f);
            c[CUI_TOKEN_BORDER_STRONG]       = cui_mix(bg, fg, 0.40f);
            c[CUI_TOKEN_CONTROL_TRACK]       = cui_mix(bg, fg, 0.22f);
            c[CUI_TOKEN_CONTROL_TRACK_HOVER] = cui_mix(bg, fg, 0.30f);
        }
        c[CUI_TOKEN_TEXT_SECONDARY]      = cui_mix(fg, bg, 0.22f);
        c[CUI_TOKEN_TEXT_MUTED]          = cui_mix(fg, bg, 0.34f);
        c[CUI_TOKEN_CONTROL_THUMB]       = fg;
        c[CUI_TOKEN_HOVER]               = cui_alpha(fg, 0.07f);
        c[CUI_TOKEN_ACTIVE]              = cui_alpha(fg, 0.12f);
        c[CUI_TOKEN_SCRIM]               = (cui_color){ 0, 0, 0, 145 };
    }

    c[CUI_TOKEN_DANGER]  = rgb_u32(sc->ansi[1], 255);
    c[CUI_TOKEN_SUCCESS] = rgb_u32(sc->ansi[2], 255);
    c[CUI_TOKEN_WARNING] = rgb_u32(sc->ansi[3], 255);
    c[CUI_TOKEN_INFO]    = rgb_u32(sc->ansi[4], 255);

    t->tone_rose   = c[CUI_TOKEN_DANGER];
    t->tone_green  = c[CUI_TOKEN_SUCCESS];
    t->tone_amber  = c[CUI_TOKEN_WARNING];
    t->tone_sky    = c[CUI_TOKEN_INFO];
    t->tone_violet = rgb_u32(sc->ansi[5], 255);
    t->tone_teal   = rgb_u32(sc->ansi[6], 255);
    t->tone_orchid = rgb_u32(sc->ansi[13], 255);

    c[CUI_TOKEN_SERIES_1] = rgb_u32(sc->ansi[4], 255);
    c[CUI_TOKEN_SERIES_2] = rgb_u32(sc->ansi[3], 255);
    c[CUI_TOKEN_SERIES_3] = rgb_u32(sc->ansi[2], 255);
    c[CUI_TOKEN_SERIES_4] = rgb_u32(sc->ansi[5], 255);
    c[CUI_TOKEN_SERIES_5] = rgb_u32(sc->ansi[6], 255);
    c[CUI_TOKEN_SERIES_6] = rgb_u32(sc->ansi[1], 255);

    if (accent == CUI_ACCENT_NEUTRAL) {
        c[CUI_TOKEN_ACCENT]            = cui_mix(fg, bg, light ? 0.14f : 0.12f);
        c[CUI_TOKEN_ACCENT_STRONG]     = fg;
        c[CUI_TOKEN_ACCENT_SUBTLE]     = cui_alpha(fg, light ? 0.10f : 0.14f);
        c[CUI_TOKEN_ACCENT_FOREGROUND] = bg;
        c[CUI_TOKEN_CONTROL_ON]        = cui_mix(fg, bg, light ? 0.08f : 0.06f);
        c[CUI_TOKEN_CONTROL_GLYPH]     = bg;
        c[CUI_TOKEN_CONTROL_THUMB_ON]  = bg;
        c[CUI_TOKEN_FOCUS_RING]        = cui_alpha(rgb_u32(sc->ansi[4], 255), 0.85f);
    } else {
        c[CUI_TOKEN_FOCUS_RING] = cui_mix(c[CUI_TOKEN_ACCENT], bg, light ? 0.45f : 0.35f);
    }
}

cui_vterm_theme tf_appearance_to_vterm_theme(const tf_terminal_appearance *a) {
    const tf_color_scheme *sc = (a ? tf_scheme_find(a->scheme) : NULL);
    if (!sc) sc = &k_schemes[0];

    cui_vterm_theme th;
    memset(&th, 0, sizeof th);
    th.bg = rgb_u32(sc->background, 255);
    th.fg = rgb_u32(sc->foreground, 255);
    th.cursor = rgb_u32(sc->cursor, 255);
    th.cursor_text = th.bg;
    uint8_t sel_a = (uint8_t)lroundf(sc->selection_alpha * 255.0f);
    th.selection = rgb_u32(sc->selection, sel_a);
    th.match = cui_alpha(rgb_u32(sc->ansi[3], 255), 0.30f);
    th.match_current = cui_alpha(rgb_u32(sc->ansi[4], 255), 0.70f);
    th.link_hover = rgb_u32(sc->ansi[4], 255);
    for (int i = 0; i < 16; ++i) th.palette[i] = rgb_u32(sc->ansi[i], 255);

    if (a && a->cursor_color[0]) {
        cui_color custom;
        if (tf_hex_color_parse(a->cursor_color, &custom)) th.cursor = custom;
    }
    if (a && a->selection_color[0]) {
        cui_color custom;
        if (tf_hex_color_parse(a->selection_color, &custom)) th.selection = custom;
    }
    return th;
}

const char *const *tf_ssh_icon_list(int *count) {
    if (count) *count = TF_SSH_ICON_COUNT;
    return k_ssh_icons;
}

const char *tf_ssh_icon_normalize(const char *id) {
    if (!id || !*id) return TF_DEFAULT_SSH_ICON;
    for (int i = 0; i < TF_SSH_ICON_COUNT; ++i) {
        if (strcmp(k_ssh_icons[i], id) == 0) return k_ssh_icons[i];
    }
    return TF_DEFAULT_SSH_ICON;
}
