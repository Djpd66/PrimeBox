/*
 * pp_hw.h — Native Denon Prime 4 Gen 1 (JC11) hardware layer for OpenPlatter.
 *
 * Drives directly without emulation:
 *   - /dev/fb0 (1280x800 landscape or auto-rotated 800x1280 portrait, 32/16-bit)
 *   - /dev/input/event* capacitive multi-touch
 *   - /dev/snd/seq (controls, faders, EQ, ColorFX, BeatFX, jogs, pads, RGB LEDs,
 *     Left/Right Jog Wheel LCD displays, and 8 FX OLED mini-screens)
 */
#ifndef PP_HW_H
#define PP_HW_H

#include "pp_types.h"

typedef struct {
    int type; /* 0=none, 1=down, 2=move, 3=up, 4=pinch */
    int x, y;
    float scale_delta; /* >1.0 spread (zoom in), <1.0 pinch (zoom out) */
} pp_touch_ev;

int  pp_hw_init(pp_app *app);
void pp_hw_shutdown(pp_app *app);
void pp_hw_present_fb(const uint32_t *argb_1280x800);
int  pp_hw_poll_touch(pp_touch_ev *ev);
void pp_hw_poll_midi(pp_app *app);
void pp_hw_poll_power(pp_app *app); /* Rear power button: short=EngineX, >=2s=shutdown prompt */
void pp_hw_sync_feedback(pp_app *app); /* LEDs, 8 FX OLEDs, Jog Wheel LCDs */
int  pp_hw_export_rekordbox_midi_csv(pp_app *app, char *out_path, size_t cap);
int  pp_hw_dump_ppm(const uint32_t *argb_1280x800, const char *path);

#endif
