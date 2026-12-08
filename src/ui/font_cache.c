#include "font_cache.h"
#include "appearance.h"
#include "platform.h"
#include <stdio.h>
#include <string.h>

cui_font tf_font_cache_get(tf_font_cache *cache, cui_ctx *ui, const char *family, int weight) {
    if (!cache || !ui || !family || !family[0]) return CUI_FONT_MONO;
    /* JetBrains Mono 400 is already embedded as Better-C-UI's default CUI_FONT_MONO. */
    if (strcmp(family, "JetBrains Mono") == 0 && weight == 400) return CUI_FONT_MONO;

    const tf_font_spec *spec = tf_font_find(family);
    if (!spec || !spec->file_prefix) return CUI_FONT_MONO;

    int best_w = tf_font_best_bundled_weight(spec, weight);
    if (best_w <= 0) return CUI_FONT_MONO;

    char key[96];
    snprintf(key, sizeof key, "%s-%d", spec->file_prefix, best_w);
    for (int i = 0; i < cache->count; ++i) {
        if (strcmp(cache->entries[i].key, key) == 0) return cache->entries[i].font;
    }

    char rel[128], full[4096];
    snprintf(rel, sizeof rel, "fonts/%s-%d.ttf", spec->file_prefix, best_w);
    cui_font loaded = CUI_FONT_MONO;
    if (app_resource_path(rel, full, sizeof full)) {
        cui_font f = cui_font_load_file(ui, full);
        if (f > 0) loaded = f;
    }
    if (cache->count < TF_FONT_CACHE_MAX) {
        snprintf(cache->entries[cache->count].key, sizeof cache->entries[0].key, "%s", key);
        cache->entries[cache->count].font = loaded;
        cache->count++;
    }
    return loaded;
}
