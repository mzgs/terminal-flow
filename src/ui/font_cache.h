#ifndef TF_FONT_CACHE_H
#define TF_FONT_CACHE_H

#include <cui/cui.h>

enum { TF_FONT_CACHE_MAX = 32 };

typedef struct {
    char key[96];
    cui_font font;
} tf_font_entry;

typedef struct {
    tf_font_entry entries[TF_FONT_CACHE_MAX];
    int count;
} tf_font_cache;

/* Returns a loaded cui_font for (family, weight), loading the bundled TTF on demand
 * or falling back to CUI_FONT_MONO. */
cui_font tf_font_cache_get(tf_font_cache *cache, cui_ctx *ui, const char *family, int weight);

#endif /* TF_FONT_CACHE_H */
