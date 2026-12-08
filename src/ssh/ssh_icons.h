#ifndef TF_SSH_ICONS_H
#define TF_SSH_ICONS_H

#include "appearance.h"
#include <cui/cui.h>

typedef struct {
    cui_texture textures[TF_SSH_ICON_COUNT];
    bool tried[TF_SSH_ICON_COUNT];
} tf_ssh_icon_cache;

/* Lazily loads the 64x64 RGBA PNG for an SSH icon ID (falling back to "linux"). Returns 0 if unavailable. */
cui_texture tf_ssh_icon_texture(tf_ssh_icon_cache *cache, cui_ctx *ui, const char *icon_id);

#endif /* TF_SSH_ICONS_H */
