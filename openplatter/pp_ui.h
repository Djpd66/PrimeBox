/*
 * pp_ui.h — 1:1 AlphaTheta XDJ-AZ & Pioneer CDJ-3000 1280x800 @ 60 FPS GUI
 *           for OpenPlatter v1.0.0 by DJPD66.
 */
#ifndef PP_UI_H
#define PP_UI_H

#include "pp_types.h"

void pp_ui_render(pp_app *app, uint32_t *fb_1280x800);
void pp_ui_render_boot(const pp_app *app, uint32_t *fb_1280x800, int pct, const char *stage);
void pp_ui_handle_touch(pp_app *app, int type, int x, int y);
void pp_ui_handle_pinch(pp_app *app, int cx, int cy, float scale_delta);

#endif
