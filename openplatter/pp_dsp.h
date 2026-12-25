/*
 * pp_dsp.h — 4-deck audio engine, fast analyzer, Color FX, Beat FX, Stems & ALSA
 *            output for OpenPlatter v1.0.0 by DJPD66.
 */
#ifndef PP_DSP_H
#define PP_DSP_H

#include "pp_types.h"

int  pp_dsp_init(pp_app *app);
void pp_dsp_shutdown(pp_app *app);

/* Load track asynchronously onto deck 0..3 (decodes + fast 3-band analyze + cache) */
int  pp_dsp_load_track(pp_app *app, int deck_idx, uint32_t track_id);
int  pp_dsp_load_track_sync(pp_app *app, int deck_idx, uint32_t track_id);
void pp_dsp_populate_demo_decks(pp_app *app);

/* Persistent storage: <drive>/openplatter/{cache,history} (keeps Engine Library/ & PIONEER/ untouched!)
 * Gracefully falls back to /data/openplatter/ if a drive is physically locked/RO or no media mounted. */
int  pp_dsp_save_track_cache(pp_app *app, int deck_idx);
int  pp_dsp_load_track_cache(pp_app *app, int deck_idx, const char *path);
void pp_dsp_refresh_cache_stats(pp_app *app);
int  pp_dsp_clear_cache(pp_app *app);
void pp_dsp_load_settings(pp_app *app);
void pp_dsp_save_settings(pp_app *app);
void pp_dsp_load_history(pp_app *app);
void pp_dsp_record_history(pp_app *app, int deck_idx, uint32_t track_id, const char *title, const char *artist);
void pp_dsp_history_delete(pp_app *app, int idx);
void pp_dsp_history_clear(pp_app *app);
int  pp_dsp_history_export_m3u(pp_app *app, char *out_path, size_t cap);

/* Deck transport & CDJ-3000 / XDJ-AZ / XDJ-RX3 controls */
void pp_dsp_play_toggle(pp_app *app, int deck_idx);
void pp_dsp_cue_press(pp_app *app, int deck_idx, int down);
void pp_dsp_seek_frac(pp_app *app, int deck_idx, double frac);
void pp_dsp_sync_toggle(pp_app *app, int deck_idx);
void pp_dsp_set_master(pp_app *app, int deck_idx);
void pp_dsp_key_sync(pp_app *app, int deck_idx);
void pp_dsp_key_shift(pp_app *app, int deck_idx, int delta);
void pp_dsp_tempo_slider(pp_app *app, int deck_idx, double slider_m1_p1);
void pp_dsp_tempo_range_cycle(pp_app *app, int deck_idx);
void pp_dsp_loop_toggle(pp_app *app, int deck_idx, double beats, int slip);
void pp_dsp_loop_in(pp_app *app, int deck_idx);
void pp_dsp_loop_out(pp_app *app, int deck_idx);
void pp_dsp_reloop(pp_app *app, int deck_idx);
void pp_dsp_loop_scale(pp_app *app, int deck_idx, double factor);
void pp_dsp_beatjump(pp_app *app, int deck_idx, double beats);
void pp_dsp_beatjump_size_cycle(pp_app *app, int deck_idx);
void pp_dsp_hotcue(pp_app *app, int deck_idx, int pad_idx, int clear);
void pp_dsp_gate_cue(pp_app *app, int deck_idx, int pad_idx, int down);
void pp_dsp_slicer_pad(pp_app *app, int deck_idx, int pad_idx, int loop_mode);
void pp_dsp_pad_fx(pp_app *app, int deck_idx, int pad_idx, int down);
void pp_dsp_mem_cue_pad(pp_app *app, int deck_idx, int pad_idx, int clear);
double pp_dsp_default_beatjump(int idx);
void pp_dsp_backspin(pp_app *app, int deck_idx);
void pp_dsp_censor_toggle(pp_app *app, int deck_idx, int down);
void pp_dsp_reverse_toggle(pp_app *app, int deck_idx);
void pp_dsp_track_skip(pp_app *app, int deck_idx, int dir);
void pp_dsp_pitch_bend_btn(pp_app *app, int deck_idx, int dir);
void pp_dsp_release_fx(pp_app *app, int deck_idx);
void pp_dsp_mem_cue_add(pp_app *app, int deck_idx);
void pp_dsp_mem_cue_call(pp_app *app, int deck_idx, int dir);
void pp_dsp_slip_toggle(pp_app *app, int deck_idx);
void pp_dsp_jog(pp_app *app, int deck_idx, float delta_ticks, int touched);
void pp_dsp_jog_touch(pp_app *app, int deck_idx, int down);
void pp_dsp_jog_fast_seek(pp_app *app, int deck_idx, float delta_ticks);
void pp_dsp_grid_set_downbeat(pp_app *app, int deck_idx);
void pp_dsp_grid_shift_ms(pp_app *app, int deck_idx, int delta_ms);
void pp_dsp_grid_bpm_adjust(pp_app *app, int deck_idx, double factor, double delta);
void pp_dsp_trigger_touch_cue(pp_app *app, int deck_idx, double frac);
void pp_dsp_trigger_touch_preview(pp_app *app, uint32_t track_id, double frac);
void pp_dsp_sampler_trigger(pp_app *app, int slot);

/* Render one audio block (used by ALSA thread & host self-tests) */
void pp_dsp_render_test_block(pp_app *app, int16_t *out, int frames, int out_ch);

/* Advance deck physics cleanly in headless/no-ALSA mode */
void pp_dsp_step_clock(pp_app *app, double dt_sec);

#endif
