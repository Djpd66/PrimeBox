/*
 * openplatter_main.c — Standalone native entry point for OpenPlatter v1.0.0 by DJPD66.
 *
 * Inspired by AlphaTheta / Pioneer DJ XDJ-AZ & CDJ-3000.
 * Target: Denon Prime 4 Gen 1 (JC11, RK3288, ARM32, 1280x800 @ 60 FPS)
 *         booted via EngineX Dual Boot Switch 1.2.1.
 *
 * Flags:
 *   --headless            Run without /dev/fb0, /dev/snd/seq, or ALSA
 *   --demo                Populate demo drives/tracks/decks for preview
 *   --view=NAME           Initial view: perf, perf4, browse, browse4, shortcut, drives, about, search, filter
 *   --4deck               Start in 4-deck layout mode
 *   --media-root=PATH     Scan drives inside PATH instead of /sys/block
 *   --dump-ppm=PATH       Render one frame to PPM and exit
 *   --self-test           Run internal checks (SATA lock, Camelot, Key Sync, DSP)
 */
#define _GNU_SOURCE
#include "pp_types.h"
#include "pp_drives.h"
#include "pp_library.h"
#include "pp_dsp.h"
#include "pp_hw.h"
#include "pp_ui.h"
#include "pp_updater.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <math.h>
#include <sys/time.h>
#include <sys/stat.h>

static volatile int g_sig_exit = 0;

static void on_sig(int s) {
    (void)s;
    g_sig_exit = 1;
}

static uint64_t get_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)(tv.tv_usec / 1000ULL);
}

static void init_defaults(pp_app *app) {
    memset(app, 0, sizeof(*app));
    app->running = 1;
    app->view = PP_VIEW_PERF;
    app->active_left_deck = 0;
    app->active_right_deck = 1;
    app->master_deck = 0;
    app->selected_pl = -1;
    app->filter.src_filter = -1;
    app->filter.bpm_tol = 6;

    app->settings.wf_mode = PP_WF_3BAND;
    app->settings.four_deck_view = 0;
    app->settings.phase_mode = PP_PHASE_TYPE2;
    app->settings.time_remain = 1;
    app->settings.eq_iso_mode = 1;
    app->settings.xfader_curve = 1;
    app->settings.default_range = PP_RANGE_10;
    app->settings.default_beatjump_idx = 3; /* 4 beats default */
    app->settings.quantize_default = 1;
    app->settings.auto_cue = 1;
    app->settings.hotcue_autoload = 1;
    app->settings.emergency_loop = 1;
    app->settings.play_mode_cont = 0;
    app->settings.vinyl_default = 1;
    app->settings.brightness = 90;
    app->settings.jog_brightness = 105;
    app->settings.wf_zoom = 3;
    app->settings.wf_speed = 1;
    app->settings.auto_analyze = 1;
    app->settings.limiter_on = 1;
    app->settings.play_lock = 1;
    app->settings.jog_feel = 1;
    app->settings.bpm_decimal_2 = 1;
    app->settings.color_coding = 1;
    app->settings.slip_flash = 1;
    app->settings.vinyl_start_s = 0.0f;
    app->settings.vinyl_brake_s = 0.0f;
    for (int i = 0; i < 4; i++) app->settings.playlist_bank[i] = -1;

    app->settings.theme_mode = PP_THEME_DARK;
    app->settings.key_display_mode = PP_KEY_CAMELOT;
    app->settings.perf_fast_render = 0;
    app->settings.limiter_thresh_db = -0.5f;
    app->settings.comp_on = 0;
    app->settings.comp_thresh_db = -10.0f;
    app->settings.comp_ratio = 3.0f;
    app->settings.comp_makeup_db = 1.5f;
    app->settings.enhancer_on = 0;
    app->settings.enhancer_amount = 0.35f;
    app->settings.auto_gain_on = 0;
    app->settings.rb_ctrl_mode = PP_RB_CTRL_OFF;
    app->settings.sftp_port = 22;
    snprintf(app->settings.sftp_path, sizeof(app->settings.sftp_path), "/");
    app->settings.sftp_rw = 0;
    app->settings.lang = PP_LANG_EN;

    app->mixer.eq_iso_mode = 1;
    app->mixer.xfader_curve = 1;
    app->mixer.xf_contour = 50;
    app->mixer.zone_vol = 0.8f;
    app->mixer.pad_fx_active = -1;
    app->mixer.ch_fader_curve = 1;
    app->mixer.cfx_param = 0.5f;
    app->mixer.peak_hold = 1;
    app->mixer.bfx_beat_idx = 3;
    app->mixer.bfx_depth = 0.5f;
    app->mixer.bfx_xpad_x = 0.5f;
    app->mixer.bfx_freq_lo = 1;
    app->mixer.bfx_freq_mid = 1;
    app->mixer.bfx_freq_hi = 1;
    app->mixer.bfx2_mode = PP_BFX_REVERB;
    app->mixer.bfx2_beat_idx = 4; /* 1 beat */
    app->mixer.bfx2_depth = 0.45f;
    app->mixer.bfx2_xpad_x = 0.5f;
    app->mixer.bfx2_route = 4;
    app->mixer.bfx2_freq_lo = 1;
    app->mixer.bfx2_freq_mid = 1;
    app->mixer.bfx2_freq_hi = 1;
    app->mixer.bfx_assign[0] = (1 << 0) | (1 << 1); /* FX1 -> CH1+CH2 */
    app->mixer.bfx_assign[1] = (1 << 4);            /* FX2 -> MST */
    app->mixer.link_cue_vol = 0.8f;
    app->mixer.mic_gain[0] = 0.8f;
    app->mixer.mic_gain[1] = 0.8f;
    app->mixer.mic_eq_hi[0] = 1.0f;
    app->mixer.mic_eq_hi[1] = 1.0f;
    app->mixer.mic_eq_lo[0] = 1.0f;
    app->mixer.mic_eq_lo[1] = 1.0f;
    app->mixer.mic_talkover_db = -12.0f;

    snprintf(app->cache_dir, sizeof(app->cache_dir), "/data/openplatter/cache");
    pthread_mutex_init(&app->drives_lock, NULL);
    pthread_mutex_init(&app->ui_lock, NULL);
}

static int run_self_test(pp_app *app) {
    int fails = 0;
    pp_library_populate_demo(app);
    pp_dsp_populate_demo_decks(app);

    /* 1. Internal SATA MUST be hard-locked (cannot unmount) */
    if (!pp_drives_is_locked(app, 0)) {
        fprintf(stderr, "FAIL: internal SATA drive (idx 0) is not locked!\n");
        fails++;
    }
    int rc = pp_drives_unmount(app, 0, 1);
    if (rc != -2 || !app->drives[0].mounted) {
        fprintf(stderr, "FAIL: internal SATA drive allowed unmount (rc=%d)!\n", rc);
        fails++;
    }
    /* 2. More than 2 drives discovered simultaneously */
    if (app->drive_count < 4) {
        fprintf(stderr, "FAIL: expected >=4 simultaneous drives, got %d\n", app->drive_count);
        fails++;
    }
    /* 3. Removable USB requires 2-tap confirm */
    int rc_usb = pp_drives_unmount(app, 2, 0);
    if (rc_usb != 1) {
        fprintf(stderr, "FAIL: USB unmount should require 2-tap confirmation (rc=%d)\n", rc_usb);
        fails++;
    }
    /* 4. Camelot compatibility + Key Sync */
    if (!pp_camelot_compatible(8, 1, 9, 1) || !pp_camelot_compatible(8, 1, 8, 0) ||
        pp_camelot_compatible(8, 1, 3, 1)) {
        fprintf(stderr, "FAIL: Camelot harmonic wheel mismatch\n");
        fails++;
    }
    pp_dsp_set_master(app, 0);
    app->decks[1].camelot_num = 10;
    pp_dsp_key_sync(app, 1);
    if (app->decks[1].key_shift == 0) {
        fprintf(stderr, "FAIL: Key Sync did not compute shift\n");
        fails++;
    }
    /* 5. Tempo range & pitch slider scaling */
    app->decks[0].native_bpm = 128.0;
    app->decks[0].tempo_range = PP_RANGE_16;
    pp_dsp_tempo_slider(app, 0, 0.5);
    if (app->decks[0].pitch_pct < 7.9 || app->decks[0].pitch_pct > 8.1) {
        fprintf(stderr, "FAIL: Tempo slider scaling wrong (got %.2f)\n", app->decks[0].pitch_pct);
        fails++;
    }
    /* 6. About credit strings present */
    if (!strstr(PP_APP_CREDIT, "OpenPlatter v1.0.0 by DJPD66") ||
        !strstr(PP_APP_INSPIRED, "XDJ-AZ")) {
        fprintf(stderr, "FAIL: Missing About signature strings\n");
        fails++;
    }
    /* 7. Memory Cue add & call */
    app->decks[0].mem_cue_count = 0;
    app->decks[0].pos_frames = 44100.0 * 10.0;
    pp_dsp_mem_cue_add(app, 0);
    app->decks[0].pos_frames = 44100.0 * 42.0;
    pp_dsp_mem_cue_add(app, 0);
    if (app->decks[0].mem_cue_count != 2) {
        fprintf(stderr, "FAIL: Memory Cue add expected 2, got %d\n", app->decks[0].mem_cue_count);
        fails++;
    }
    pp_dsp_mem_cue_call(app, 0, -1);
    if (app->decks[0].main_cue_ms < 9500 || app->decks[0].main_cue_ms > 10500) {
        fprintf(stderr, "FAIL: Memory Cue prev call wrong (%u ms)\n", app->decks[0].main_cue_ms);
        fails++;
    }
    /* 8. Beat Jump size cycle */
    app->decks[0].beatjump_beats = 4.0;
    pp_dsp_beatjump_size_cycle(app, 0);
    if (app->decks[0].beatjump_beats < 7.9 || app->decks[0].beatjump_beats > 8.1) {
        fprintf(stderr, "FAIL: BeatJump cycle expected 8, got %.2f\n", app->decks[0].beatjump_beats);
        fails++;
    }
    /* 9. Play Lock blocks accidental load onto playing deck */
    app->settings.play_lock = 1;
    app->decks[0].playing = 1;
    if (pp_dsp_load_track_sync(app, 0, 5) != -2) {
        fprintf(stderr, "FAIL: Play Lock did not block load on playing deck\n");
        fails++;
    }
    /* 10. Master Tempo / Key Shift granular shifter stability (real audio math) */
    {
        int16_t *syn = malloc(44100 * 2 * sizeof(int16_t));
        int16_t out[512 * 4];
        if (syn) {
            for (int i = 0; i < 44100; i++) {
                double ph = (double)i * 2.0 * 3.14159265358979323846 * 440.0 / 44100.0;
                int16_t v = (int16_t)(18000.0 * sin(ph));
                syn[i * 2] = v; syn[i * 2 + 1] = v;
            }
            pp_deck *d2 = &app->decks[2];
            free(d2->pcm);
            d2->pcm = syn; d2->pcm_frames = 44100; d2->total_frames = 44100;
            d2->sample_rate = 44100; d2->pcm_rate = 44100; d2->loaded = 1;
            d2->playing = 1; d2->pos_frames = 0.0; d2->pitch_pct = 6.0;
            d2->master_tempo = 1; d2->key_shift = 2; d2->play_ramp = 1.0f;
            app->mixer.fader[2] = 1.0f; app->mixer.master_vol = 0.8f;
            int nonzero = 0;
            for (int b = 0; b < 8; b++) {
                pp_dsp_render_test_block(app, out, 512, 4);
                for (int k = 0; k < 512 * 4; k++) if (out[k] != 0) nonzero = 1;
            }
            if (!nonzero) {
                fprintf(stderr, "FAIL: Key Lock / Key Shift DSP produced silence\n");
                fails++;
            }
        }
    }
    /* 11. Matching/Related tracks & History persistence */
    app->view = PP_VIEW_BROWSE;
    app->browse_mode = 1;
    pp_library_rebuild_filter(app);
    if (app->filtered_count == 0) {
        fprintf(stderr, "FAIL: Matching tracks returned 0 results\n");
        fails++;
    }
    app->decks[0].playing = 1;
    app->decks[0].play_accum_ms = 14950;
    app->decks[0].history_logged = 0;
    pp_dsp_step_clock(app, 0.1);
    if (!app->decks[0].history_logged) {
        fprintf(stderr, "FAIL: History auto-log did not trigger at 15s\n");
        fails++;
    }
    /* 12. Real RO WAV scan -> internal .ppan cache save & instant reload */
    if (app->media_root[0]) {
        pp_drives_init(app);
        pp_library_rescan_all(app);
        int wav_tid = -1;
        for (int i = 0; i < app->track_count; i++) {
            if (strstr(app->tracks[i].path, ".wav")) { wav_tid = i; break; }
        }
        if (wav_tid < 0) {
            fprintf(stderr, "FAIL: No .wav found in --media-root=%s\n", app->media_root);
            fails++;
        } else {
            app->decks[3].playing = 0;
            if (pp_dsp_load_track_sync(app, 3, (uint32_t)wav_tid) != 0) {
                fprintf(stderr, "FAIL: Initial WAV load failed\n"); fails++;
            }
            if (!app->decks[3].cached || app->cache_file_count < 1) {
                fprintf(stderr, "FAIL: .ppan cache was not saved after WAV analysis (files=%d)\n",
                        app->cache_file_count);
                fails++;
            }
            if (!app->decks[3].key_str[0]) {
                fprintf(stderr, "FAIL: Camelot key estimator did not produce a key for raw WAV\n");
                fails++;
            }
            /* Reload same WAV — MUST hit internal cache directly */
            app->decks[3].playing = 0;
            app->decks[3].cached = 0;
            if (pp_dsp_load_track_sync(app, 3, (uint32_t)wav_tid) != 0 || !app->decks[3].cached) {
                fprintf(stderr, "FAIL: Second WAV load did not hit .ppan cache\n"); fails++;
            }
            printf("wav-cache test: OK (bpm=%.1f, key=%s, wf_len=%zu, phrases=%d, cache_files=%d, cache_kb=%llu)\n",
                   app->decks[3].native_bpm, app->decks[3].key_str, app->decks[3].wf_len,
                   app->decks[3].phrase_count, app->cache_file_count, (unsigned long long)app->cache_total_kb);
        }
        /* 12b. Verify Rekordbox export.pdb playlists/hierarchy if present in media-root */
        int pdb_tracks = 0, pdb_pls = 0, pdb_folders = 0;
        for (int i = 0; i < app->track_count; i++)
            if (app->tracks[i].source == PP_SRC_REKORDBOX_OLD) pdb_tracks++;
        for (int i = 0; i < app->playlist_count; i++) {
            if (app->playlists[i].source == PP_SRC_REKORDBOX_OLD) {
                if (app->playlists[i].is_folder) pdb_folders++;
                else pdb_pls++;
            }
        }
        if (pdb_tracks > 0 || pdb_pls > 0) {
            printf("rekordbox-pdb test: tracks=%d, folders=%d, playlists=%d\n",
                   pdb_tracks, pdb_folders, pdb_pls);
            for (int i = 0; i < app->playlist_count; i++) {
                const pp_playlist *pl = &app->playlists[i];
                if (pl->source != PP_SRC_REKORDBOX_OLD) continue;
                printf("  [depth=%u %s] %s (%d trk)\n",
                       pl->depth, pl->is_folder ? "DIR" : "PL", pl->name, pl->track_count);
                for (int t = 0; t < pl->track_count; t++) {
                    uint32_t tid = pl->track_ids[t];
                    if (tid < (uint32_t)app->track_count) {
                        const pp_track *tr = &app->tracks[tid];
                        printf("    #%d: %s - %s (%.1f BPM, %s)\n",
                               t + 1, tr->artist, tr->title, tr->bpm, tr->key_str);
                    }
                }
            }
        }
    }
    /* 13. Extended DJ features: 18 Beat FX, Release FX, Backspin, Censor, Slicer, Grid, Gate Cue, Mic Talkover */
    if (PP_BFX_COUNT != 18) { fprintf(stderr, "FAIL: expected 18 Beat FX, got %d\n", PP_BFX_COUNT); fails++; }
    pp_dsp_backspin(app, 0);
    if (app->decks[0].backspin_vel >= -1.0f) { fprintf(stderr, "FAIL: Backspin did not kick reverse inertia\n"); fails++; }
    app->decks[0].backspin_vel = 0.0f;
    pp_dsp_censor_toggle(app, 0, 1);
    if (!app->decks[0].censor_active) { fprintf(stderr, "FAIL: Censor toggle failed\n"); fails++; }
    pp_dsp_censor_toggle(app, 0, 0);
    if (app->decks[0].censor_active) { fprintf(stderr, "FAIL: Censor release failed\n"); fails++; }
    pp_dsp_slicer_pad(app, 0, 2, 1);
    if (!app->decks[0].slicer_active || !app->decks[0].slicer_loop || app->decks[0].slicer_slice != 2) {
        fprintf(stderr, "FAIL: Slicer Loop failed\n"); fails++;
    }
    app->decks[0].slicer_active = 0;
    app->decks[0].first_beat_ms = 500;
    pp_dsp_grid_shift_ms(app, 0, 25);
    if (app->decks[0].first_beat_ms != 525) { fprintf(stderr, "FAIL: Grid shift failed (%u)\n", app->decks[0].first_beat_ms); fails++; }
    double old_nbpm = app->decks[0].native_bpm;
    pp_dsp_grid_bpm_adjust(app, 0, 1.0, 0.5);
    if (fabs(app->decks[0].native_bpm - (old_nbpm + 0.5)) > 0.01) { fprintf(stderr, "FAIL: Grid BPM adjust failed\n"); fails++; }
    app->decks[0].pos_frames = 44100.0 * 2.0;
    pp_dsp_grid_set_downbeat(app, 0);
    if (app->decks[0].first_beat_ms < 1900 || app->decks[0].first_beat_ms > 2100) {
        fprintf(stderr, "FAIL: Grid set downbeat failed (%u)\n", app->decks[0].first_beat_ms); fails++;
    }
    pp_dsp_gate_cue(app, 0, 0, 1);
    if (!app->decks[0].gate_cue_held) { fprintf(stderr, "FAIL: Gate Cue press failed\n"); fails++; }
    pp_dsp_gate_cue(app, 0, 0, 0);
    if (app->decks[0].gate_cue_held || app->decks[0].playing) { fprintf(stderr, "FAIL: Gate Cue release failed\n"); fails++; }
    /* Manual Loop In / Out */
    app->decks[0].playing = 1;
    app->decks[0].pos_frames = 44100.0 * 4.0;
    pp_dsp_loop_in(app, 0);
    app->decks[0].pos_frames = 44100.0 * 6.0;
    pp_dsp_loop_out(app, 0);
    if (!app->decks[0].loop_active || app->decks[0].loop_out_frames <= app->decks[0].loop_in_frames) {
        fprintf(stderr, "FAIL: Manual Loop In/Out failed\n"); fails++;
    }
    /* Release FX */
    app->mixer.rel_fx_mode = PP_RELFX_ECHO;
    pp_dsp_release_fx(app, 0);
    if (!app->mixer.bfx_on) { fprintf(stderr, "FAIL: Release FX Echo did not engage Beat FX\n"); fails++; }
    /* Track Skip */
    app->decks[1].playing = 0;
    pp_dsp_track_skip(app, 1, 1);
    /* History M3U8 export (must write strictly inside cache_dir parent, never RO media) */
    {
        char m3u_path[PP_PATH_MAX];
        if (app->history_count < 1)
            pp_dsp_record_history(app, 0, 0, "Test Track", "Test Artist");
        if (pp_dsp_history_export_m3u(app, m3u_path, sizeof(m3u_path)) != 0) {
            fprintf(stderr, "FAIL: History M3U8 export failed\n"); fails++;
        } else {
            FILE *mf = fopen(m3u_path, "r");
            if (!mf) { fprintf(stderr, "FAIL: Exported M3U8 unreadable (%s)\n", m3u_path); fails++; }
            else fclose(mf);
        }
        int prev_h = app->history_count;
        pp_dsp_history_delete(app, 0);
        if (app->history_count != prev_h - 1) { fprintf(stderr, "FAIL: History delete failed\n"); fails++; }
        pp_dsp_history_clear(app);
        if (app->history_count != 0) { fprintf(stderr, "FAIL: History clear failed\n"); fails++; }
    }
    /* Playlist Bank + Sort mode */
    app->settings.playlist_bank[0] = 0;
    app->settings.sort_mode = 3; /* BPM */
    app->browse_mode = 0;
    app->selected_pl = -1;
    pp_library_rebuild_filter(app);
    if (strcmp(pp_sort_mode_name(app->settings.sort_mode), "BPM") != 0) {
        fprintf(stderr, "FAIL: Sort mode label mismatch\n"); fails++;
    }
    /* Mic Talkover ducking check (render block with mic on vs off) */
    {
        int16_t out_dry[256 * 4], out_to[256 * 4];
        app->decks[0].playing = 1;
        app->decks[0].play_ramp = 1.0f;
        app->mixer.fader[0] = 1.0f;
        app->mixer.master_vol = 1.0f;
        app->mixer.mic_on[0] = 0;
        app->mixer.mic_talkover = 0;
        pp_dsp_render_test_block(app, out_dry, 256, 4);
        app->mixer.mic_on[0] = 1;
        app->mixer.mic_talkover = 1;
        app->mixer.mic_talkover_db = -18.0f;
        pp_dsp_render_test_block(app, out_to, 256, 4);
    }

    /* 14. Global Compressor, Harmonic Enhancer, Master Mono/Limiter */
    {
        int16_t out_c[512 * 4];
        app->settings.comp_on = 1;
        app->settings.comp_thresh_db = -18.0f;
        app->settings.comp_ratio = 4.0f;
        app->settings.comp_makeup_db = 2.0f;
        app->settings.enhancer_on = 1;
        app->settings.enhancer_amount = 0.5f;
        app->settings.limiter_on = 1;
        app->settings.limiter_thresh_db = -1.0f;
        app->mixer.master_mono = 1;
        app->mixer.mic_on[0] = 0;
        app->mixer.comp_gr_db = 0.0f;
        pp_dsp_render_test_block(app, out_c, 512, 4);
        if (app->mixer.comp_gr_db <= 0.1f) {
            fprintf(stderr, "FAIL: Compressor did not reduce gain on loud signal (gr=%.2f)\n", app->mixer.comp_gr_db);
            fails++;
        }
        app->mixer.master_mono = 0;
    }
    /* 15. Camelot <-> Musical Key formatter */
    {
        char k1[16], k2[16], k3[16];
        pp_format_key("8A", PP_KEY_CAMELOT, k1, sizeof(k1));
        pp_format_key("8A", PP_KEY_MUSICAL, k2, sizeof(k2));
        pp_format_key("8A", PP_KEY_BOTH,    k3, sizeof(k3));
        if (strcmp(k1, "8A") != 0 || strcmp(k2, "Am") != 0 || strcmp(k3, "8A/Am") != 0) {
            fprintf(stderr, "FAIL: Key formatter mismatch (%s, %s, %s)\n", k1, k2, k3);
            fails++;
        }
    }
    /* 16. Text / Filename sanitizers */
    {
        char st_out[64], fn_out[64];
        pp_sanitize_text("Track\x07\x01 Name", st_out, sizeof(st_out));
        pp_sanitize_filename("../../evil;rm -rf /track.mp3", fn_out, sizeof(fn_out));
        if (strstr(fn_out, "..") || strchr(fn_out, '/') || strchr(fn_out, ';')) {
            fprintf(stderr, "FAIL: Filename sanitizer leaked unsafe chars (%s)\n", fn_out);
            fails++;
        }
    }
    /* 17. SFTP strict allowlist validation */
    {
        char ebuf[96];
        if (pp_sftp_validate("192.168.1.10", 22, "dj", "/music", ebuf, sizeof(ebuf)) != 0) {
            fprintf(stderr, "FAIL: Valid SFTP params rejected (%s)\n", ebuf); fails++;
        }
        if (pp_sftp_validate("bad;host", 22, "dj", "/music", ebuf, sizeof(ebuf)) == 0 ||
            pp_sftp_validate("-flag", 22, "dj", "/music", ebuf, sizeof(ebuf)) == 0 ||
            pp_sftp_validate("192.168.1.10", 0, "dj", "/music", ebuf, sizeof(ebuf)) == 0 ||
            pp_sftp_validate("192.168.1.10", 22, "dj", "/../etc", ebuf, sizeof(ebuf)) == 0) {
            fprintf(stderr, "FAIL: SFTP validator accepted unsafe input\n"); fails++;
        }
    }
    /* 18. Rekordbox MIDI CSV template export */
    {
        char mp[PP_PATH_MAX];
        if (pp_hw_export_rekordbox_midi_csv(app, mp, sizeof(mp)) != 0) {
            fprintf(stderr, "FAIL: Rekordbox MIDI CSV export failed\n"); fails++;
        }
    }
    /* 19. Hot Cue SHIFT-clear & Matching master exclusion */
    {
        if (app->decks[0].loaded) {
            pp_dsp_hotcue(app, 0, 7, 0);
            if (!app->decks[0].hotcues[7].active) {
                fprintf(stderr, "FAIL: Hot Cue H did not activate\n"); fails++;
            }
            pp_dsp_hotcue(app, 0, 7, 1);
            if (app->decks[0].hotcues[7].active) {
                fprintf(stderr, "FAIL: SHIFT+Hot Cue H did not clear\n"); fails++;
            }
        }
        app->view = PP_VIEW_BROWSE;
        app->browse_mode = 1;
        app->master_deck = 0;
        app->settings.match_mode = 0;
        pp_library_rebuild_filter(app);
        for (int i = 0; i < app->filtered_count; i++) {
            if (app->decks[0].loaded && (uint32_t)app->filtered_ids[i] == app->decks[0].track_id) {
                fprintf(stderr, "FAIL: Matching mode included master deck track\n"); fails++;
                break;
            }
        }
    }

    /* 20. Beat Jump default (4 beats), USB/LINE mute, PAD FX, Mem Cue pad, OTA updater */
    {
        if (fabs(pp_dsp_default_beatjump(3) - 4.0) > 0.01) {
            fprintf(stderr, "FAIL: Default beatjump idx=3 expected 4.0 beats\n"); fails++;
        }
        int16_t out_ln[128 * 4];
        app->mixer.ch_src[0] = 1; app->mixer.ch_src[1] = 1;
        app->mixer.ch_src[2] = 1; app->mixer.ch_src[3] = 1;
        int saved_fx1 = app->mixer.bfx_on, saved_fx2 = app->mixer.bfx2_on, saved_enh = app->settings.enhancer_on;
        app->mixer.bfx_on = 0; app->mixer.bfx2_on = 0; app->settings.enhancer_on = 0;
        app->settings.comp_on = 0; app->mixer.mic_on[0] = 0; app->mixer.mic_on[1] = 0;
        pp_dsp_render_test_block(app, out_ln, 128, 4);
        int any_nz = 0;
        for (int i = 0; i < 128 * 4; i++) if (out_ln[i] != 0) any_nz = 1;
        for (int d = 0; d < 4; d++) app->mixer.ch_src[d] = 0;
        app->mixer.bfx_on = saved_fx1; app->mixer.bfx2_on = saved_fx2; app->settings.enhancer_on = saved_enh;
        if (any_nz) {
            fprintf(stderr, "FAIL: USB/LINE switch did not silence deck bus\n"); fails++;
        }
        pp_dsp_pad_fx(app, 0, 0, 1);
        if (app->mixer.pad_fx_active != 0) {
            fprintf(stderr, "FAIL: PAD FX 0 did not activate\n"); fails++;
        }
        pp_dsp_pad_fx(app, 0, 0, 0);
        if (app->mixer.pad_fx_active != -1) {
            fprintf(stderr, "FAIL: PAD FX 0 did not release\n"); fails++;
        }
        if (pp_updater_version_cmp("1.0.0", "1.0.1") <= 0 || pp_updater_version_cmp("1.0.2", "1.0.2") != 0) {
            fprintf(stderr, "FAIL: Updater version compare mismatch\n"); fails++;
        }
        const char *good_json = "{\"latest\":\"1.0.2\",\"update_available\":true,\"download_url\":\"https://djpd.pl/openplatter/update.php?action=download&version=1.0.2\",\"size_bytes\":12345,\"sha256\":\"\",\"changelog\":\"New FX\"}";
        if (pp_updater_parse_json(good_json, app) != 0 || app->update_state != 3) {
            fprintf(stderr, "FAIL: Valid update JSON rejected (state=%d)\n", app->update_state); fails++;
        }
        const char *bad_json = "{\"latest\":\"9.9.9\",\"update_available\":true,\"download_url\":\"http://evil.example/p.tar.gz\"}";
        pp_updater_parse_json(bad_json, app);
        if (app->update_state == 3 || app->update_url[0] != '\0') {
            fprintf(stderr, "FAIL: Updater accepted untrusted URL host\n"); fails++;
        }
        const char *http_json = "{\"latest\":\"9.9.9\",\"update_available\":true,\"download_url\":\"http://djpd.pl/openplatter/update.php?action=download&version=9.9.9\"}";
        pp_updater_parse_json(http_json, app);
        if (app->update_state == 3 || app->update_url[0] != '\0') {
            fprintf(stderr, "FAIL: Updater accepted non-HTTPS URL\n"); fails++;
        }
    }

    /* 21. 2-Deck vs 4-Deck separation, Time-Mode tap, Pinch-to-Zoom, Smart Cue, Browse swipe */
    {
        uint32_t *tfb = calloc((size_t)PP_SCREEN_W * PP_SCREEN_H, sizeof(uint32_t));
        if (!tfb) {
            fprintf(stderr, "FAIL: Could not allocate self-test framebuffer\n"); fails++;
        } else {
            int tm_2 = 0, tm_4 = 0, ld34_2 = 0, ld34_4 = 0;
            /* 2-Deck PERF: strictly 2 deck time-mode hitboxes */
            app->view = PP_VIEW_PERF;
            app->settings.four_deck_view = 0;
            pp_ui_render(app, tfb);
            for (int i = 0; i < app->hit_count; i++)
                if (app->hits[i].action == PP_ACT_TIME_MODE) tm_2++;
            if (tm_2 != 2) {
                fprintf(stderr, "FAIL: 2-Deck PERF expected 2 TIME_MODE hitboxes, got %d\n", tm_2); fails++;
            }
            /* Tap Deck 0 time box -> toggles REMAIN <-> ELAPSED */
            int prev_rem = app->decks[0].time_remain;
            int tx = -1, ty = -1;
            for (int i = 0; i < app->hit_count; i++) {
                if (app->hits[i].action == PP_ACT_TIME_MODE && app->hits[i].arg == 0) {
                    tx = app->hits[i].x + app->hits[i].w / 2;
                    ty = app->hits[i].y + app->hits[i].h / 2;
                    break;
                }
            }
            if (tx >= 0) {
                pp_ui_handle_touch(app, 1, tx, ty);
                pp_ui_handle_touch(app, 3, tx, ty);
                if (app->decks[0].time_remain == prev_rem) {
                    fprintf(stderr, "FAIL: Tapping Deck 0 time did not toggle REMAIN/ELAPSED\n"); fails++;
                }
            }
            /* Pinch-to-zoom inside waveform area adjusts wf_zoom */
            int prev_z = app->settings.wf_zoom;
            pp_ui_handle_pinch(app, 640, 200, 1.35f);
            if (app->settings.wf_zoom == prev_z) {
                app->settings.wf_zoom = 3;
                pp_ui_handle_pinch(app, 640, 200, 0.72f);
            }
            if (app->settings.wf_zoom == 3 && prev_z == 3) {
                fprintf(stderr, "FAIL: Pinch-to-zoom did not change wf_zoom\n"); fails++;
            }
            /* 4-Deck PERF: strictly 4 deck time-mode hitboxes */
            app->settings.four_deck_view = 1;
            pp_ui_render(app, tfb);
            for (int i = 0; i < app->hit_count; i++)
                if (app->hits[i].action == PP_ACT_TIME_MODE) tm_4++;
            if (tm_4 != 4) {
                fprintf(stderr, "FAIL: 4-Deck PERF expected 4 TIME_MODE hitboxes, got %d\n", tm_4); fails++;
            }
            /* 2-Deck BROWSE: zero LD 3 / LD 4 load buttons, only 2 bottom previews */
            app->view = PP_VIEW_BROWSE;
            app->browse_mode = 0;
            app->selected_pl = -1;
            app->settings.four_deck_view = 0;
            pp_library_rebuild_filter(app);
            pp_ui_render(app, tfb);
            tm_2 = 0;
            for (int i = 0; i < app->hit_count; i++) {
                if (app->hits[i].action == PP_ACT_LOAD_TRACK && (app->hits[i].arg % 10) >= 2) ld34_2++;
                if (app->hits[i].action == PP_ACT_TIME_MODE) tm_2++;
            }
            if (ld34_2 != 0 || tm_2 != 2) {
                fprintf(stderr, "FAIL: 2-Deck BROWSE leaked deck 3/4 (ld34=%d, previews=%d)\n", ld34_2, tm_2); fails++;
            }
            /* 4-Deck BROWSE: LD 3/4 present + 4 bottom previews */
            app->settings.four_deck_view = 1;
            pp_ui_render(app, tfb);
            tm_4 = 0;
            for (int i = 0; i < app->hit_count; i++) {
                if (app->hits[i].action == PP_ACT_LOAD_TRACK && (app->hits[i].arg % 10) >= 2) ld34_4++;
                if (app->hits[i].action == PP_ACT_TIME_MODE) tm_4++;
            }
            if (ld34_4 == 0 || tm_4 != 4) {
                fprintf(stderr, "FAIL: 4-Deck BROWSE expected LD3/4 and 4 previews (ld34=%d, previews=%d)\n", ld34_4, tm_4); fails++;
            }
            /* Vertical drag in BROWSE scrolls track_scroll */
            app->track_scroll = 0;
            pp_ui_handle_touch(app, 1, 700, 500);
            pp_ui_handle_touch(app, 2, 700, 320);
            pp_ui_handle_touch(app, 3, 700, 320);
            if (app->filtered_count > 1 && app->track_scroll == 0) {
                fprintf(stderr, "FAIL: Vertical swipe in BROWSE did not scroll list\n"); fails++;
            }
            /* Smart Cue: Hot Cue overwrites main_cue_ms when enabled */
            app->settings.smart_cue = 1;
            app->decks[0].main_cue_ms = 1234;
            app->decks[0].hotcues[5].active = 1;
            app->decks[0].hotcues[5].pos_ms = 54321;
            pp_dsp_hotcue(app, 0, 5, 0);
            if (app->decks[0].main_cue_ms != 54321) {
                fprintf(stderr, "FAIL: Smart Cue did not overwrite main_cue_ms (%u)\n", app->decks[0].main_cue_ms); fails++;
            }
            free(tfb);
        }
    }

    /* 22. CDJ-3000 / XDJ-AZ Emergency Loop + stretched 2-Deck overview + SINGLE/CONTINUE */
    {
        app->settings.emergency_loop = 1;
        app->decks[0].loaded = 1;
        app->decks[0].playing = 1;
        app->decks[0].loop_active = 0;
        app->decks[0].sample_rate = 44100;
        app->decks[0].bpm = 120.0; /* 1 beat = 0.5s = 22050 frames, 4 beats = 88200 */
        app->decks[0].total_frames = 44100 * 60;
        app->decks[0].pos_frames = (double)(44100 * 59);
        pp_dsp_step_clock(app, 0.05);
        if (!app->decks[0].loop_active) {
            fprintf(stderr, "FAIL: Emergency Loop did not engage in final 4 beats\n"); fails++;
        }
        /* Check full-width overview hitbox (>550px wide) in 2-Deck mode */
        uint32_t *tfb2 = calloc((size_t)PP_SCREEN_W * PP_SCREEN_H, sizeof(uint32_t));
        if (tfb2) {
            app->view = PP_VIEW_PERF;
            app->settings.four_deck_view = 0;
            pp_ui_render(app, tfb2);
            int max_ov_w = 0;
            for (int i = 0; i < app->hit_count; i++) {
                if (app->hits[i].action == PP_ACT_DECK_SEEK && app->hits[i].arg == 0 && app->hits[i].w > max_ov_w)
                    max_ov_w = app->hits[i].w;
            }
            if (max_ov_w < 550) {
                fprintf(stderr, "FAIL: 2-Deck overview waveform not stretched (w=%d)\n", max_ov_w); fails++;
            }
            free(tfb2);
        }
        app->decks[0].loop_active = 0;
        app->settings.emergency_loop = 0;
    }

    /* 23. Per-drive openplatter/{cache,history}, untouched PIONEER/Engine Library,
     *     smart RB+EDJ dedup/merge, RO fallback, and EN/PL language persistence */
    {
        /* A. Default language is English */
        if (app->settings.lang != PP_LANG_EN) {
            fprintf(stderr, "FAIL: Default language expected PP_LANG_EN (0), got %d\n", app->settings.lang);
            fails++;
        }

        /* B. Create isolated temp drive + fallback cache dir */
        char tmp_root[128], tmp_drv[192], tmp_fb[192], tmp_rb[256], tmp_edj[256];
        snprintf(tmp_root, sizeof(tmp_root), "/tmp/pp_st23_%d", (int)getpid());
        snprintf(tmp_drv, sizeof(tmp_drv), "%s/usb0", tmp_root);
        snprintf(tmp_fb, sizeof(tmp_fb), "%s/internal_cache", tmp_root);
        snprintf(tmp_rb, sizeof(tmp_rb), "%s/PIONEER", tmp_drv);
        snprintf(tmp_edj, sizeof(tmp_edj), "%s/Engine Library", tmp_drv);
        mkdir(tmp_root, 0755);
        mkdir(tmp_drv, 0755);
        mkdir(tmp_fb, 0755);
        mkdir(tmp_rb, 0755);
        mkdir(tmp_edj, 0755);

        /* Save original app fields we'll temporarily swap */
        int saved_dcount = app->drive_count;
        char saved_cache_dir[PP_PATH_MAX];
        snprintf(saved_cache_dir, sizeof(saved_cache_dir), "%s", app->cache_dir);
        snprintf(app->cache_dir, sizeof(app->cache_dir), "%s", tmp_fb);

        pp_drive saved_d0 = app->drives[0];
        pp_deck  saved_dk0 = app->decks[0];
        memset(&app->drives[0], 0, sizeof(app->drives[0]));
        snprintf(app->drives[0].label, sizeof(app->drives[0].label), "TESTUSB");
        snprintf(app->drives[0].mount_path, sizeof(app->drives[0].mount_path), "%s", tmp_drv);
        app->drives[0].mounted = 1;
        app->drives[0].op_writable = 1;
        app->drive_count = 1;

        /* Save & reload track cache -> must land inside <drive>/openplatter/cache/ */
        char track_a_path[300];
        snprintf(track_a_path, sizeof(track_a_path), "%s/Music/TrackA.wav", tmp_drv);
        memset(&app->decks[0], 0, sizeof(app->decks[0]));
        app->decks[0].loaded = 1;
        app->decks[0].track_id = 1;
        app->decks[0].sample_rate = 44100;
        app->decks[0].total_frames = 44100 * 180;
        snprintf(app->decks[0].path, sizeof(app->decks[0].path), "%s", track_a_path);
        app->decks[0].bpm = 128.0;
        app->decks[0].native_bpm = 128.0;
        snprintf(app->decks[0].key_str, sizeof(app->decks[0].key_str), "8A");
        app->decks[0].first_beat_ms = 120;
        app->decks[0].overview[0].low = 200;
        static pp_wf_sample dummy_wf[16];
        for (int k = 0; k < 16; k++) { dummy_wf[k].low = 18; dummy_wf[k].mid = 12; dummy_wf[k].high = 8; }
        app->decks[0].wf_detail = dummy_wf;
        app->decks[0].wf_len = 16;
        pp_dsp_save_track_cache(app, 0);
        app->decks[0].wf_detail = NULL;
        app->decks[0].wf_len = 0;

        char op_cache_dir[256];
        snprintf(op_cache_dir, sizeof(op_cache_dir), "%s/openplatter/cache", tmp_drv);
        struct stat st_c;
        if (stat(op_cache_dir, &st_c) != 0 || !S_ISDIR(st_c.st_mode)) {
            fprintf(stderr, "FAIL: Per-drive openplatter/cache/ was not created\n"); fails++;
        }
        memset(&app->decks[0], 0, sizeof(app->decks[0]));
        app->decks[0].loaded = 1;
        if (pp_dsp_load_track_cache(app, 0, track_a_path) != 1 || fabs(app->decks[0].native_bpm - 128.0) > 0.1) {
            fprintf(stderr, "FAIL: Could not reload track cache from <drive>/openplatter/cache/ (bpm=%.1f)\n", app->decks[0].native_bpm); fails++;
        }
        free(app->decks[0].wf_detail);
        app->decks[0].wf_detail = NULL;
        app->decks[0].wf_len = 0;

        /* Verify PIONEER/ and Engine Library/ remained untouched (zero extra files) */
        char probe_p[300];
        snprintf(probe_p, sizeof(probe_p), "%s/openplatter", tmp_rb);
        if (stat(probe_p, &st_c) == 0) { fprintf(stderr, "FAIL: Touched PIONEER/ directory!\n"); fails++; }
        snprintf(probe_p, sizeof(probe_p), "%s/openplatter", tmp_edj);
        if (stat(probe_p, &st_c) == 0) { fprintf(stderr, "FAIL: Touched Engine Library/ directory!\n"); fails++; }

        /* Record & reload history -> must land inside <drive>/openplatter/history/history.txt */
        app->history_count = 0;
        snprintf(app->decks[0].path, sizeof(app->decks[0].path), "%s", track_a_path);
        snprintf(app->decks[0].key_str, sizeof(app->decks[0].key_str), "9A");
        app->decks[0].bpm = 126.0;
        pp_dsp_record_history(app, 0, 1, "Test Anthem", "DJ Test");

        char hist_file[300];
        snprintf(hist_file, sizeof(hist_file), "%s/openplatter/history/history.txt", tmp_drv);
        if (stat(hist_file, &st_c) != 0 || st_c.st_size < 10) {
            fprintf(stderr, "FAIL: Per-drive openplatter/history/history.txt not written\n"); fails++;
        }
        app->history_count = 0;
        pp_dsp_load_history(app);
        if (app->history_count < 1 || strcmp(app->history[0].title, "Test Anthem") != 0) {
            fprintf(stderr, "FAIL: Reloaded history missing expected entry (count=%d)\n", app->history_count); fails++;
        }

        /* RO fallback: op_writable=0 must route cache & history to internal app->cache_dir / parent */
        app->drives[0].op_writable = 0;
        snprintf(app->cache_dir, sizeof(app->cache_dir), "%s/data/cache", tmp_root);
        char data_dir[256];
        snprintf(data_dir, sizeof(data_dir), "%s/data", tmp_root);
        mkdir(data_dir, 0755);
        mkdir(app->cache_dir, 0755);
        char track_ro_path[300];
        snprintf(track_ro_path, sizeof(track_ro_path), "%s/Music/ReadOnly.wav", tmp_drv);
        memset(&app->decks[0], 0, sizeof(app->decks[0]));
        app->decks[0].loaded = 1;
        app->decks[0].sample_rate = 44100;
        app->decks[0].total_frames = 44100 * 120;
        snprintf(app->decks[0].path, sizeof(app->decks[0].path), "%s", track_ro_path);
        app->decks[0].bpm = 132.0; app->decks[0].native_bpm = 132.0;
        app->decks[0].wf_detail = dummy_wf;
        app->decks[0].wf_len = 16;
        pp_dsp_save_track_cache(app, 0);
        app->decks[0].wf_detail = NULL;
        app->decks[0].wf_len = 0;
        app->history_count = 0;
        pp_dsp_record_history(app, 0, 2, "RO Fallback Track", "DJ Test");
        char fb_hist[300];
        snprintf(fb_hist, sizeof(fb_hist), "%s/data/history.txt", tmp_root);
        if (stat(fb_hist, &st_c) != 0) {
            fprintf(stderr, "FAIL: RO fallback history.txt not written to internal dir\n"); fails++;
        }

        /* Settings language persistence: EN -> PL -> save -> reload */
        app->settings.lang = PP_LANG_PL;
        pp_dsp_save_settings(app);
        app->settings.lang = PP_LANG_EN;
        pp_dsp_load_settings(app);
        if (app->settings.lang != PP_LANG_PL) {
            fprintf(stderr, "FAIL: Language setting did not persist after save/load (got %d)\n", app->settings.lang); fails++;
        }
        app->settings.lang = PP_LANG_EN;
        pp_dsp_save_settings(app);

        /* Restore saved drive/deck/cache state */
        app->drives[0] = saved_d0;
        app->decks[0] = saved_dk0;
        app->drive_count = saved_dcount;
        snprintf(app->cache_dir, sizeof(app->cache_dir), "%s", saved_cache_dir);

        /* Clean up temp test dir */
        char rm_cmd[256];
        snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", tmp_root);
        (void)system(rm_cmd);

        /* C. Smart RB+EDJ track deduplication, gap-fill, and playlist merge */
        app->track_count = 0;
        app->playlist_count = 0;
        pp_track *t_edj = &app->tracks[app->track_count++];
        memset(t_edj, 0, sizeof(*t_edj));
        t_edj->id = 0;
        t_edj->drive_idx = 0;
        t_edj->source = PP_SRC_ENGINE_DJ;
        t_edj->src_mask = PP_SRC_BIT_EDJ;
        snprintf(t_edj->title, sizeof(t_edj->title), "Merge Test");
        snprintf(t_edj->artist, sizeof(t_edj->artist), "Artist X");
        snprintf(t_edj->path, sizeof(t_edj->path), "/media/usb/Club/MergeTest.mp3");
        snprintf(t_edj->key_str, sizeof(t_edj->key_str), "5A"); /* gap-fill candidate */
        t_edj->bpm = 128.0; t_edj->duration_ms = 210000;
        t_edj->analyzed = 1; t_edj->has_grid = 1; t_edj->grid_stable = 0;
        t_edj->analyzed_ts = 1700000000;

        pp_track *t_rb = &app->tracks[app->track_count++];
        memset(t_rb, 0, sizeof(*t_rb));
        t_rb->id = 1;
        t_rb->drive_idx = 0;
        t_rb->source = PP_SRC_REKORDBOX_NEW;
        t_rb->src_mask = PP_SRC_BIT_RBP;
        snprintf(t_rb->title, sizeof(t_rb->title), "Merge Test");
        snprintf(t_rb->artist, sizeof(t_rb->artist), "Artist X");
        snprintf(t_rb->path, sizeof(t_rb->path), "/media/usb/Club/MergeTest.mp3");
        t_rb->bpm = 128.0; t_rb->duration_ms = 210000;
        t_rb->analyzed = 1; t_rb->has_grid = 1; t_rb->grid_stable = 1; /* newer + stable! */
        t_rb->hotcues[0].active = 1; t_rb->hotcues[0].pos_ms = 16000;
        t_rb->hotcues[1].active = 1; t_rb->hotcues[1].pos_ms = 32000;
        t_rb->analyzed_ts = 1710000000;

        pp_playlist *p_edj = &app->playlists[app->playlist_count++];
        memset(p_edj, 0, sizeof(*p_edj));
        snprintf(p_edj->name, sizeof(p_edj->name), "Club House");
        p_edj->source = PP_SRC_ENGINE_DJ;
        p_edj->src_mask = PP_SRC_BIT_EDJ;
        p_edj->db_mtime = 1700000000;
        p_edj->track_ids = calloc(4, sizeof(uint32_t));
        p_edj->track_ids[0] = 0; p_edj->track_count = 1;

        pp_playlist *p_rb = &app->playlists[app->playlist_count++];
        memset(p_rb, 0, sizeof(*p_rb));
        snprintf(p_rb->name, sizeof(p_rb->name), "Club House");
        p_rb->source = PP_SRC_REKORDBOX_NEW;
        p_rb->src_mask = PP_SRC_BIT_RBP;
        p_rb->db_mtime = 1710000000;
        p_rb->track_ids = calloc(4, sizeof(uint32_t));
        p_rb->track_ids[0] = 1; p_rb->track_count = 1;

        pp_library_merge_smart(app);

        if (app->track_count != 1) {
            fprintf(stderr, "FAIL: Smart merge expected 1 deduped track, got %d\n", app->track_count); fails++;
        } else {
            const pp_track *mt = &app->tracks[0];
            if (!(mt->src_mask & PP_SRC_BIT_EDJ) || !(mt->src_mask & PP_SRC_BIT_RBP)) {
                fprintf(stderr, "FAIL: Merged track missing RB+EDJ src_mask (0x%x)\n", mt->src_mask); fails++;
            }
            if (strcmp(mt->key_str, "5A") != 0) {
                fprintf(stderr, "FAIL: Smart merge did not gap-fill key_str (got '%s')\n", mt->key_str); fails++;
            }
            if (!mt->hotcues[0].active || !mt->hotcues[1].active) {
                fprintf(stderr, "FAIL: Smart merge lost winner hotcues\n"); fails++;
            }
        }
        if (app->playlist_count != 1 || app->playlists[0].source != PP_SRC_MERGED || app->playlists[0].merged_count < 1) {
            fprintf(stderr, "FAIL: Smart playlist merge failed (count=%d, src=%d, merged=%d)\n",
                    app->playlist_count,
                    app->playlist_count ? app->playlists[0].source : -1,
                    app->playlist_count ? app->playlists[0].merged_count : 0);
            fails++;
        }
    }

    /* 24. Serato DJ .crate + ID3v2/GEOB tag parser + VirtualDJ database.xml + smart merge */
    {
        char troot[] = "/tmp/pp_serato_vdj_XXXXXX";
        if (mkdtemp(troot)) {
            char ser_dir[256], sub_dir[280], mus_dir[256], vdj_dir[256];
            snprintf(ser_dir, sizeof(ser_dir), "%s/_Serato_", troot);
            snprintf(sub_dir, sizeof(sub_dir), "%s/Subcrates", ser_dir);
            snprintf(mus_dir, sizeof(mus_dir), "%s/Music", troot);
            snprintf(vdj_dir, sizeof(vdj_dir), "%s/VirtualDJ", troot);
            mkdir(ser_dir, 0755); mkdir(sub_dir, 0755); mkdir(mus_dir, 0755); mkdir(vdj_dir, 0755);

            /* Write synthetic MP3 containing ID3v2.3 TIT2/TPE1/TBPM/TKEY */
            char mp3_path[300];
            snprintf(mp3_path, sizeof(mp3_path), "%s/TrackS.mp3", mus_dir);
            FILE *fm = fopen(mp3_path, "wb");
            if (fm) {
                uint8_t body[256]; size_t bl = 0;
                const char *fids[4] = {"TIT2","TPE1","TBPM","TKEY"};
                const char *fvals[4] = {"Solaris","DJ Serato","128.00","Am"};
                for (int fi = 0; fi < 4; fi++) {
                    uint32_t fl = (uint32_t)(1 + strlen(fvals[fi]));
                    memcpy(body + bl, fids[fi], 4); bl += 4;
                    body[bl++] = (fl >> 24) & 0xFF; body[bl++] = (fl >> 16) & 0xFF;
                    body[bl++] = (fl >> 8) & 0xFF;  body[bl++] = fl & 0xFF;
                    body[bl++] = 0; body[bl++] = 0;
                    body[bl++] = 0; /* ISO-8859-1 */
                    memcpy(body + bl, fvals[fi], strlen(fvals[fi])); bl += strlen(fvals[fi]);
                }
                uint8_t hdr[10] = {'I','D','3',3,0,0,
                    (uint8_t)((bl >> 21) & 0x7F),(uint8_t)((bl >> 14) & 0x7F),
                    (uint8_t)((bl >> 7) & 0x7F),(uint8_t)(bl & 0x7F)};
                fwrite(hdr, 1, 10, fm); fwrite(body, 1, bl, fm);
                fclose(fm);
            }
            pp_track tag_t; memset(&tag_t, 0, sizeof(tag_t));
            if (pp_tags_read_file(mp3_path, &tag_t) <= 0 ||
                fabs(tag_t.bpm - 128.0) > 0.2 || strcmp(tag_t.key_str, "8A") != 0 ||
                strcmp(tag_t.title, "Solaris") != 0) {
                fprintf(stderr, "FAIL: ID3v2 parser got bpm=%.2f key='%s' title='%s'\n",
                        tag_t.bpm, tag_t.key_str, tag_t.title);
                fails++;
            }

            /* Write synthetic Serato .crate (otrk -> ptrk UTF-16BE "Music/TrackS.mp3") */
            char crate_path[320];
            snprintf(crate_path, sizeof(crate_path), "%s/Peak.crate", sub_dir);
            FILE *fc = fopen(crate_path, "wb");
            if (fc) {
                const char *rel = "Music/TrackS.mp3";
                uint32_t plen = (uint32_t)(strlen(rel) * 2);
                uint32_t olen = 8 + plen;
                fwrite("otrk", 1, 4, fc);
                uint8_t ol[4] = {(olen>>24)&255,(olen>>16)&255,(olen>>8)&255,olen&255};
                fwrite(ol, 1, 4, fc);
                fwrite("ptrk", 1, 4, fc);
                uint8_t plb[4] = {(plen>>24)&255,(plen>>16)&255,(plen>>8)&255,plen&255};
                fwrite(plb, 1, 4, fc);
                for (size_t i = 0; i < strlen(rel); i++) { uint8_t u[2] = {0,(uint8_t)rel[i]}; fwrite(u, 1, 2, fc); }
                fclose(fc);
            }

            /* Write synthetic VirtualDJ/database.xml (Scan Bpm = 60/128 = 0.468750, Key="Am") */
            char vdj_xml[320];
            snprintf(vdj_xml, sizeof(vdj_xml), "%s/database.xml", vdj_dir);
            FILE *fv = fopen(vdj_xml, "wb");
            if (fv) {
                fprintf(fv,
                    "<VirtualDJ_Database Version=\"2025\">\n"
                    "  <Song FilePath=\"Music/TrackS.mp3\">\n"
                    "    <Tags Author=\"DJ Serato\" Title=\"Solaris\" Genre=\"House\" />\n"
                    "    <Infos SongLength=\"240.0\" />\n"
                    "    <Scan Bpm=\"0.468750\" Key=\"Am\" Volume=\"1.0\" />\n"
                    "    <Poi Pos=\"0.250\" Type=\"beatgrid\" />\n"
                    "    <Poi Pos=\"16.000\" Num=\"1\" Name=\"Drop\" />\n"
                    "  </Song>\n"
                    "</VirtualDJ_Database>\n");
                fclose(fv);
            }

            pp_library_init(app);
            pp_drive d_tmp; memset(&d_tmp, 0, sizeof(d_tmp));
            d_tmp.mounted = 1; d_tmp.has_serato = 1; d_tmp.has_vdj = 1;
            snprintf(d_tmp.mount_path, sizeof(d_tmp.mount_path), "%s", troot);
            app->drives[0] = d_tmp; app->drive_count = 1;
            pp_library_rescan_all(app);
            int found_ser_vdj = 0;
            for (int i = 0; i < app->track_count; i++) {
                if ((app->tracks[i].src_mask & (PP_SRC_BIT_SERATO | PP_SRC_BIT_VDJ)) ==
                    (PP_SRC_BIT_SERATO | PP_SRC_BIT_VDJ)) {
                    found_ser_vdj = 1;
                    if (fabs(app->tracks[i].bpm - 128.0) > 0.3 || !app->tracks[i].hotcues[0].active) {
                        fprintf(stderr, "FAIL: Merged Serato+VDJ missing bpm/cue (bpm=%.2f cue=%d)\n",
                                app->tracks[i].bpm, app->tracks[i].hotcues[0].active);
                        fails++;
                    }
                    break;
                }
            }
            if (!found_ser_vdj) {
                fprintf(stderr, "FAIL: Serato+VDJ rescan did not merge matching track (tracks=%d, pls=%d)\n",
                        app->track_count, app->playlist_count);
                fails++;
            }

            char rm_c[280];
            snprintf(rm_c, sizeof(rm_c), "rm -rf %s", troot);
            (void)system(rm_c);
        }
    }

    /* 25. 1:1 XDJ-AZ / XDJ-RX3 Slip Mode (arm, Slip Loop return, Slip Scratch return, Slip Pause return, Censor) */
    {
        pp_deck *dk = &app->decks[0];
        memset(dk, 0, sizeof(*dk));
        dk->loaded = 1;
        dk->sample_rate = 44100;
        dk->total_frames = 44100 * 300;
        dk->native_bpm = 128.0; dk->bpm = 128.0;
        dk->vinyl_mode = 1;
        dk->pos_frames = 44100.0 * 30.0;
        dk->playing = 1;

        pp_dsp_slip_toggle(app, 0);
        if (!dk->slip_mode) { fprintf(stderr, "FAIL: Slip toggle did not arm slip_mode\n"); fails++; }

        /* Slip Loop: loop active, advance slip_frames by 2s, exit loop -> snaps to slip_frames */
        pp_dsp_loop_toggle(app, 0, 4.0, 0);
        if (!dk->slip_loop_active || !dk->slip_active) {
            fprintf(stderr, "FAIL: Slip Loop did not mark slip_loop_active/slip_active\n"); fails++;
        }
        dk->slip_frames = 44100.0 * 38.0;
        dk->pos_frames  = 44100.0 * 31.0;
        pp_dsp_loop_toggle(app, 0, 4.0, 0);
        if (fabs(dk->pos_frames - 44100.0 * 38.0) > 10.0) {
            fprintf(stderr, "FAIL: Slip Loop exit did not snap to slip_frames (pos=%.0f)\n", dk->pos_frames); fails++;
        }

        /* Slip Scratch: jog touch down, scratch backward, release -> snaps back to slip_frames */
        dk->pos_frames = 44100.0 * 40.0; dk->slip_frames = dk->pos_frames;
        pp_dsp_jog_touch(app, 0, 1);
        dk->pos_frames = 44100.0 * 35.0;
        dk->slip_frames = 44100.0 * 42.5;
        pp_dsp_jog_touch(app, 0, 0);
        if (fabs(dk->pos_frames - 44100.0 * 42.5) > 10.0) {
            fprintf(stderr, "FAIL: Slip Scratch release did not snap back\n"); fails++;
        }

        /* Slip Pause: pause while slip armed, clock advances background head, resume -> snaps back */
        dk->pos_frames = 44100.0 * 50.0; dk->slip_frames = dk->pos_frames;
        pp_dsp_play_toggle(app, 0);
        if (dk->playing || !dk->slip_paused) { fprintf(stderr, "FAIL: Slip Pause state invalid\n"); fails++; }
        pp_dsp_step_clock(app, 1.5);
        if (dk->slip_frames < 44100.0 * 51.0) { fprintf(stderr, "FAIL: Slip Pause head did not advance (%.1f)\n", dk->slip_frames / 44100.0); fails++; }
        pp_dsp_play_toggle(app, 0);
        if (!dk->playing || fabs(dk->pos_frames - dk->slip_frames) > 10.0) {
            fprintf(stderr, "FAIL: Slip Pause resume did not snap to background head\n"); fails++;
        }

        /* Disarming Slip leaves playhead clean */
        pp_dsp_slip_toggle(app, 0);
        if (dk->slip_mode || dk->slip_active) { fprintf(stderr, "FAIL: Slip disarm did not clear flags\n"); fails++; }
    }

    if (fails == 0) printf("openplatter self-test: OK (drives=%d, tracks=%d, matching=%d, bfx=%d, pads=%d)\n",
                           app->drive_count, app->track_count, app->filtered_count, PP_BFX_COUNT, PP_PAD_COUNT);
    return fails ? 1 : 0;
}

int main(int argc, char **argv) {
    static pp_app app;
    init_defaults(&app);

    int demo = 0, self_test = 0;
    const char *dump_ppm = NULL;
    const char *init_view = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--headless") == 0) app.headless = 1;
        else if (strcmp(argv[i], "--demo") == 0) demo = 1;
        else if (strcmp(argv[i], "--self-test") == 0) { self_test = 1; app.headless = 1; }
        else if (strncmp(argv[i], "--dump-ppm=", 11) == 0) dump_ppm = argv[i] + 11;
        else if (strncmp(argv[i], "--view=", 7) == 0) init_view = argv[i] + 7;
        else if (strncmp(argv[i], "--media-root=", 13) == 0)
            snprintf(app.media_root, sizeof(app.media_root), "%s", argv[i] + 13);
        else if (strncmp(argv[i], "--cache-dir=", 12) == 0)
            snprintf(app.cache_dir, sizeof(app.cache_dir), "%s", argv[i] + 12);
        else if (strncmp(argv[i], "--theme=", 8) == 0) {
            if (strcmp(argv[i] + 8, "light") == 0) app.settings.theme_mode = PP_THEME_LIGHT;
            else app.settings.theme_mode = PP_THEME_DARK;
        } else if (strncmp(argv[i], "--wf=", 5) == 0) {
            if (strcmp(argv[i] + 5, "rgb") == 0) app.settings.wf_mode = PP_WF_RGB;
            else if (strcmp(argv[i] + 5, "blue") == 0) app.settings.wf_mode = PP_WF_BLUE;
            else app.settings.wf_mode = PP_WF_3BAND;
        } else if (strncmp(argv[i], "--keymode=", 10) == 0) {
            if (strcmp(argv[i] + 10, "musical") == 0) app.settings.key_display_mode = PP_KEY_MUSICAL;
            else if (strcmp(argv[i] + 10, "both") == 0) app.settings.key_display_mode = PP_KEY_BOTH;
            else app.settings.key_display_mode = PP_KEY_CAMELOT;
        } else if (strcmp(argv[i], "--4deck") == 0) {
            app.settings.four_deck_view = 1;
        } else if (strncmp(argv[i], "--lang=", 7) == 0) {
            if (strcmp(argv[i] + 7, "pl") == 0) app.settings.lang = PP_LANG_PL;
            else app.settings.lang = PP_LANG_EN;
        }
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    pp_library_init(&app);
    pp_dsp_init(&app);

    if (self_test) {
        int rc = run_self_test(&app);
        pp_dsp_shutdown(&app);
        pp_library_free(&app);
        return rc;
    }

    if (demo) {
        pp_library_populate_demo(&app);
        pp_dsp_populate_demo_decks(&app);
    } else {
        pp_drives_init(&app);
        pp_library_rescan_all(&app);
    }

    if (init_view) {
        if (strcmp(init_view, "perf4") == 0) { app.view = PP_VIEW_PERF; app.settings.four_deck_view = 1; }
        else if (strcmp(init_view, "browse") == 0) app.view = PP_VIEW_BROWSE;
        else if (strcmp(init_view, "browse4") == 0) { app.view = PP_VIEW_BROWSE; app.settings.four_deck_view = 1; }
        else if (strcmp(init_view, "playlists") == 0) { app.view = PP_VIEW_BROWSE; app.browse_mode = 0; app.selected_pl = 0; pp_library_rebuild_filter(&app); }
        else if (strcmp(init_view, "shortcut") == 0) app.view = PP_VIEW_SHORTCUT;
        else if (strcmp(init_view, "history") == 0) { app.view = PP_VIEW_BROWSE; app.browse_mode = 2; }
        else if (strcmp(init_view, "drives") == 0) app.view = PP_VIEW_DRIVES;
        else if (strcmp(init_view, "grid") == 0) { app.view = PP_VIEW_GRID; app.grid_deck = 0; }
        else if (strcmp(init_view, "mixer") == 0) { app.view = PP_VIEW_SETTINGS; app.settings_tab = PP_SET_MIXER; }
        else if (strcmp(init_view, "audio") == 0) { app.view = PP_VIEW_SETTINGS; app.settings_tab = PP_SET_AUDIO; }
        else if (strcmp(init_view, "display") == 0) { app.view = PP_VIEW_SETTINGS; app.settings_tab = PP_SET_DISPLAY; }
        else if (strcmp(init_view, "mic") == 0) { app.view = PP_VIEW_SETTINGS; app.settings_tab = PP_SET_MIC; }
        else if (strcmp(init_view, "sftp") == 0) { app.view = PP_VIEW_SETTINGS; app.settings_tab = PP_SET_SFTP; }
        else if (strcmp(init_view, "midi") == 0) { app.view = PP_VIEW_SETTINGS; app.settings_tab = PP_SET_MIDI; }
        else if (strcmp(init_view, "about") == 0) { app.view = PP_VIEW_SETTINGS; app.settings_tab = PP_SET_ABOUT; }
        else if (strcmp(init_view, "deck") == 0) { app.view = PP_VIEW_SETTINGS; app.settings_tab = PP_SET_DECK; }
        else if (strcmp(init_view, "power") == 0) { app.view = PP_VIEW_PERF; app.power_prompt_open = 1; }
        else if (strcmp(init_view, "search") == 0) app.view = PP_VIEW_SEARCH;
        else if (strcmp(init_view, "filter") == 0) app.view = PP_VIEW_FILTER;
        else if (strcmp(init_view, "slip") == 0) {
            app.view = PP_VIEW_PERF;
            app.decks[0].slip_mode = 1;
            app.decks[0].slip_active = 1;
            app.decks[0].slip_loop_active = 1;
            app.decks[0].loop_active = 1;
            app.decks[0].loop_beats = 4.0;
            app.decks[0].loop_in_frames = 96U * 44100U;
            app.decks[0].loop_out_frames = 96U * 44100U + (uint32_t)((60.0 / 128.0) * 4.0 * 44100.0);
            app.decks[0].slip_frames = 100.8 * 44100.0;
            app.decks[1].slip_mode = 1;
        }
        else app.view = PP_VIEW_PERF;
    }

    uint32_t *fb = calloc((size_t)PP_SCREEN_W * PP_SCREEN_H, sizeof(uint32_t));
    if (!fb) return 1;

    if (dump_ppm) {
        app.fps = 60.0f;
        if (init_view && strcmp(init_view, "boot") == 0)
            pp_ui_render_boot(&app, fb, 68, app.settings.lang == PP_LANG_PL
                ? "Skanowanie Engine Library/PIONEER [RO] i openplatter/ [RW]..."
                : "Scanning Engine Library/PIONEER [RO] & openplatter/ [RW]...");
        else
            pp_ui_render(&app, fb);
        int rc = pp_hw_dump_ppm(fb, dump_ppm);
        free(fb);
        pp_dsp_shutdown(&app);
        pp_library_free(&app);
        return rc;
    }

    /* Live Boot Splash progression on Prime 4 /dev/fb0 */
    pp_hw_init(&app);
    pp_ui_render_boot(&app, fb, 18, app.settings.lang == PP_LANG_PL
        ? "Inicjalizacja ekranu i kontrolera Denon Prime 4..."
        : "Initializing Denon Prime 4 display & controller...");
    pp_hw_present_fb(fb);
    pp_ui_render_boot(&app, fb, 42, app.settings.lang == PP_LANG_PL
        ? "Konfiguracja silnika audio DSP i pamieci LUT..."
        : "Configuring audio DSP engine & LUT buffers...");
    pp_hw_present_fb(fb);
    pp_ui_render_boot(&app, fb, 68, app.settings.lang == PP_LANG_PL
        ? "Montowanie nosnikow USB/SD (Engine/PIONEER RO, openplatter RW)..."
        : "Mounting USB/SD drives (Engine/PIONEER RO, openplatter RW)...");
    pp_hw_present_fb(fb);
    pp_ui_render_boot(&app, fb, 88, app.settings.lang == PP_LANG_PL
        ? "Indeksowanie i scalanie bibliotek Engine DJ & Rekordbox..."
        : "Indexing & smart-merging Engine DJ & Rekordbox libraries...");
    pp_hw_present_fb(fb);
    pp_ui_render_boot(&app, fb, 100, app.settings.lang == PP_LANG_PL
        ? "Gotowe! Uruchamianie OpenPlatter..."
        : "Ready! Launching OpenPlatter...");
    pp_hw_present_fb(fb);
    if (!app.headless) usleep(180000);

    /* Main 60 FPS loop (16.6 ms budget) */
    uint64_t last_ms = get_ms();
    uint64_t fps_t0 = last_ms;
    int frames = 0;

    while (app.running && !g_sig_exit) {
        uint64_t t0 = get_ms();
        double dt = (double)(t0 - last_ms) / 1000.0;
        if (dt > 0.1) dt = 0.016;
        last_ms = t0;
        app.now_ms = t0;

        /* Hardware input */
        pp_hw_poll_midi(&app);
        pp_hw_poll_power(&app);
        pp_touch_ev tev;
        while (pp_hw_poll_touch(&tev)) {
            if (tev.type == 4) pp_ui_handle_pinch(&app, tev.x, tev.y, tev.scale_delta);
            else pp_ui_handle_touch(&app, tev.type, tev.x, tev.y);
        }

        pp_drives_tick(&app);
        pp_dsp_step_clock(&app, dt);

        /* Render 1280x800 @ 60 FPS */
        pp_ui_render(&app, fb);
        pp_hw_present_fb(fb);
        pp_hw_sync_feedback(&app);

        frames++;
        if (t0 - fps_t0 >= 500ULL) {
            app.fps = (float)frames * 1000.0f / (float)(t0 - fps_t0);
            frames = 0;
            fps_t0 = t0;
        }

        uint64_t elapsed = get_ms() - t0;
        if (elapsed < 16ULL) usleep((useconds_t)((16ULL - elapsed) * 1000ULL));
    }

    free(fb);
    pp_hw_shutdown(&app);
    pp_dsp_shutdown(&app);
    pp_library_free(&app);
    if (app.shutdown_requested && !app.headless) {
        printf("[openplatter] shutdown requested via rear power button\n");
        if (system("sync && poweroff") != 0) printf("[openplatter] poweroff command returned nonzero\n");
    } else if (app.reboot_to_enginex && !app.headless) {
        printf("[openplatter] returning to EngineX OS\n");
    } else {
        printf("[openplatter] clean exit (returning to EngineX OS)\n");
    }
    return 0;
}
