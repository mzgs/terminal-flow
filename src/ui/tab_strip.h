#ifndef TF_TAB_STRIP_H
#define TF_TAB_STRIP_H

#include "workspace.h"

/* Draws the top workspace bar: title + tab count, scrollable reorderable tabs,
 * and right toolbar (+, reveal/SFTP, server menu). */
void tf_tab_strip_draw(tf_workspace *ws, cui_ctx *ui);

#endif /* TF_TAB_STRIP_H */
