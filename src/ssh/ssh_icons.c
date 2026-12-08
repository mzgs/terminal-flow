#include "ssh_icons.h"
#include "platform.h"
#include <stdio.h>
#include <string.h>

static int icon_index(const char *id) {
    int count = 0;
    const char *const *list = tf_ssh_icon_list(&count);
    const char *norm = tf_ssh_icon_normalize(id);
    for (int i = 0; i < count; ++i) {
        if (strcmp(list[i], norm) == 0) return i;
    }
    return 0;
}

cui_texture tf_ssh_icon_texture(tf_ssh_icon_cache *cache, cui_ctx *ui, const char *icon_id) {
    if (!cache || !ui) return 0;
    int idx = icon_index(icon_id);
    if (idx < 0 || idx >= TF_SSH_ICON_COUNT) idx = 0;
    if (!cache->tried[idx]) {
        cache->tried[idx] = true;
        int count = 0;
        const char *const *list = tf_ssh_icon_list(&count);
        char rel[128], full[4096];
        snprintf(rel, sizeof rel, "ssh-icons/%s.png", list[idx]);
        if (app_resource_path(rel, full, sizeof full)) {
            int w = 0, h = 0;
            cache->textures[idx] = cui_image_load(ui, full, &w, &h);
        }
    }
    return cache->textures[idx];
}
