/*
 * pp_types.h — Core types, constants, and 1:1 AlphaTheta XDJ-AZ / CDJ-3000
 *              visual palette for OpenPlatter v1.0.0 by DJPD66.
 *
 * Inspired by AlphaTheta / Pioneer DJ XDJ-AZ & CDJ-3000.
 * Target: Denon Prime 4 Gen 1 (JC11, RK3288, 1280x800, 4-deck standalone).
 */
#ifndef PP_TYPES_H
#define PP_TYPES_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <pthread.h>

#define PP_APP_NAME        "OpenPlatter"
#define PP_APP_VERSION     "1.0.0"
#define PP_APP_AUTHOR      "DJPD66"
#define PP_APP_CREDIT      "OpenPlatter v1.0.0 by DJPD66"
#define PP_APP_INSPIRED    "Inspirowane konsola Pioneer / AlphaTheta XDJ-AZ"
#define PP_APP_CDJ3000     "CDJ-3000: 3-Band WF, Touch Preview, Touch Cue, Key Sync, Phase Meter"

/* Logical screen resolution (matches Prime 4 Gen 1 10.1" rotated landscape) */
#define PP_SCREEN_W        1280
#define PP_SCREEN_H        800
#define PP_TARGET_FPS      60

/* Limits */
#define PP_MAX_DECKS       4
#define PP_MAX_DRIVES      16
#define PP_MAX_TRACKS      32768
#define PP_MAX_PLAYLISTS   512
#define PP_MAX_PL_TRACKS   4096
#define PP_MAX_HOTCUES     8
#define PP_MAX_PHRASES     64
#define PP_WF_OVERVIEW_PTS 400
#define PP_WF_MAX_SAMPLES  (150 * 60 * 30) /* 30 min fast ring/detail buffer @ 150 Hz */
#define PP_WF_RATE_HZ      150
#define PP_SAMPLER_SLOTS   8
#define PP_MAX_HISTORY     256
#define PP_PATH_MAX        512
#define PP_STR_MAX         128

/* =========================================================================
 * 1:1 AlphaTheta XDJ-AZ / Pioneer CDJ-3000 Color Palette (ARGB32 0xAARRGGBB)
 * ========================================================================= */
#define PP_COL_BG          0xFF06080Cu /* pure matte obsidian */
#define PP_COL_SURFACE     0xFF10141Cu /* elevated panel */
#define PP_COL_SURFACE2    0xFF171D28u /* active card / row alt */
#define PP_COL_SURFACE3    0xFF212938u /* button face */
#define PP_COL_BORDER      0xFF283244u /* hairline border */
#define PP_COL_BORDER_HI   0xFF42526Du /* focused border */

#define PP_COL_TEXT        0xFFF2F6FCu /* crisp primary white */
#define PP_COL_TEXT_DIM    0xFF93A1B8u /* secondary slate */
#define PP_COL_TEXT_MUTE   0xFF5E6B82u /* tertiary metadata */

/* Deck Identity Colors (XDJ-AZ 4-deck convention) */
#define PP_COL_DECK1       0xFF00B8FFu /* electric Pioneer cyan */
#define PP_COL_DECK2       0xFF2EE676u /* neon emerald green */
#define PP_COL_DECK3       0xFFFF9500u /* vibrant amber orange */
#define PP_COL_DECK4       0xFFD946EFu /* vivid violet magenta */

/* Functional Accents */
#define PP_COL_CYAN        0xFF00C2FFu
#define PP_COL_BLUE        0xFF1F6BFFu
#define PP_COL_GREEN       0xFF24D86Bu
#define PP_COL_AMBER       0xFFFF9900u
#define PP_COL_YELLOW      0xFFFFD026u
#define PP_COL_RED         0xFFFF3B4Eu
#define PP_COL_MAGENTA     0xFFE040FBu
#define PP_COL_WHITE       0xFFFFFFFFu
#define PP_COL_BLACK       0xFF000000u

/* CDJ-3000 / XDJ-AZ 3-Band Waveform Colors */
#define PP_COL_WF3_LOW     0xFF1B5EFFu /* deep royal blue (bass/kick) */
#define PP_COL_WF3_MID     0xFFFFB01Eu /* warm amber/gold (vocals/snare) */
#define PP_COL_WF3_HIGH    0xFFEBF5FFu /* bright ice-white (hi-hat/air) */

/* Phrase Structure Colors (Rekordbox PSSI / Auto-phrase analysis) */
#define PP_COL_PH_INTRO    0xFF2D6CE6u
#define PP_COL_PH_VERSE    0xFF16A085u
#define PP_COL_PH_BUILD    0xFFFF9500u
#define PP_COL_PH_DROP     0xFFFF3355u
#define PP_COL_PH_BREAK    0xFF8B5CF6u
#define PP_COL_PH_OUTRO    0xFF475569u

/* Sound Color FX & Beat FX Modes */
enum pp_cfx_mode {
    PP_CFX_FILTER = 0,
    PP_CFX_SPACE,
    PP_CFX_DUB_ECHO,
    PP_CFX_CRUSH,
    PP_CFX_SWEEP,
    PP_CFX_NOISE,
    PP_CFX_COUNT
};

static inline const char *pp_cfx_name(int m) {
    static const char *const n[PP_CFX_COUNT] = {
        "FILTER", "SPACE", "DUB ECHO", "CRUSH", "SWEEP", "NOISE"
    };
    return (m >= 0 && m < PP_CFX_COUNT) ? n[m] : "FILTER";
}

enum pp_bfx_mode {
    PP_BFX_DELAY = 0,
    PP_BFX_ECHO,
    PP_BFX_LOW_CUT_ECHO,
    PP_BFX_PINGPONG,
    PP_BFX_SPIRAL,
    PP_BFX_REVERB,
    PP_BFX_TRANS,
    PP_BFX_FILTER,
    PP_BFX_TRIPLET_FILTER,
    PP_BFX_FLANGER,
    PP_BFX_PHASER,
    PP_BFX_PITCH,
    PP_BFX_ROLL,
    PP_BFX_TRIPLET_ROLL,
    PP_BFX_HELIX,
    PP_BFX_MOBIUS,
    PP_BFX_VINYL_BRAKE,
    PP_BFX_BACKSPIN,
    PP_BFX_COUNT
};

static inline const char *pp_bfx_name(int m) {
    static const char *const n[PP_BFX_COUNT] = {
        "DELAY", "ECHO", "LO CUT ECHO", "PING PONG", "SPIRAL",
        "REVERB", "TRANS", "FILTER", "TRP FILTER",
        "FLANGER", "PHASER", "PITCH", "ROLL", "TRP ROLL",
        "HELIX", "MOBIUS", "VINYL BRAKE", "BACKSPIN"
    };
    return (m >= 0 && m < PP_BFX_COUNT) ? n[m] : "ECHO";
}

/* Release FX (XDJ-AZ / CDJ / DJM) */
enum pp_rel_fx_mode {
    PP_RELFX_VINYL_BRAKE = 0,
    PP_RELFX_ECHO,
    PP_RELFX_BACKSPIN,
    PP_RELFX_COUNT
};

static inline const char *pp_relfx_name(int m) {
    static const char *const n[PP_RELFX_COUNT] = {
        "VINYL BRK", "ECHO OUT", "BACKSPIN"
    };
    return (m >= 0 && m < PP_RELFX_COUNT) ? n[m] : "VINYL BRK";
}

/* GUI Views */
enum pp_view_mode {
    PP_VIEW_PERF = 0,     /* Main 2-deck / 4-deck stacked waveform view */
    PP_VIEW_BROWSE,       /* XDJ-AZ / CDJ-3000 library & folder browser */
    PP_VIEW_DRIVES,       /* Multi-drive mount/unmount manager + inspector (>2 drives!) */
    PP_VIEW_SETTINGS,     /* Menu / Utility / About */
    PP_VIEW_INFO,         /* Track Info popup/screen */
    PP_VIEW_SHORTCUT,     /* Quick XDJ-AZ Shortcut overlay */
    PP_VIEW_FILTER,       /* Track Filter overlay (BPM/Key/Rating/Source) */
    PP_VIEW_SEARCH,       /* Touch QWERTY Search overlay */
    PP_VIEW_TAGLIST,      /* Tag List view */
    PP_VIEW_GRID          /* On-device Beat Grid Editor overlay (CDJ-3000 / XDJ-AZ) */
};

enum pp_settings_tab {
    PP_SET_MIXER = 0,
    PP_SET_AUDIO,
    PP_SET_DISPLAY,
    PP_SET_DECK,
    PP_SET_MIC,
    PP_SET_SFTP,
    PP_SET_MIDI,
    PP_SET_DRIVES,
    PP_SET_ABOUT,
    PP_SET_TAB_COUNT
};

/* Theme & Key Display Modes */
enum pp_theme_mode {
    PP_THEME_DARK = 0,
    PP_THEME_LIGHT = 1
};

enum pp_lang_mode {
    PP_LANG_EN = 0, /* Default: English */
    PP_LANG_PL = 1  /* Polski */
};

enum pp_key_display_mode {
    PP_KEY_CAMELOT = 0, /* 8A */
    PP_KEY_MUSICAL = 1, /* Am */
    PP_KEY_BOTH    = 2  /* 8A/Am */
};

/* Rekordbox PC/Mac Controller Mode profiles */
enum pp_rb_ctrl_mode {
    PP_RB_CTRL_OFF = 0,
    PP_RB_CTRL_XDJ_RX3,
    PP_RB_CTRL_XDJ_XZ,
    PP_RB_CTRL_XDJ_AZ,
    PP_RB_CTRL_COUNT
};

static inline const char *pp_rb_ctrl_name(int m) {
    static const char *const n[PP_RB_CTRL_COUNT] = {
        "OFF", "XDJ-RX3", "XDJ-XZ", "XDJ-AZ"
    };
    return (m >= 0 && m < PP_RB_CTRL_COUNT) ? n[m] : "OFF";
}

/* Waveform Color Modes (XDJ-AZ & CDJ-3000) */
enum pp_wf_mode {
    PP_WF_3BAND = 0,
    PP_WF_RGB,
    PP_WF_BLUE
};

/* CDJ-3000 Phase Meter Modes */
enum pp_phase_mode {
    PP_PHASE_TYPE1 = 0, /* bar blocks */
    PP_PHASE_TYPE2 = 1  /* 4-beat diamond ticks */
};

/* Performance Pad Modes (XDJ-AZ + XDJ-RX3 + Prime 4) */
enum pp_pad_mode {
    PP_PAD_HOTCUE = 0,
    PP_PAD_GATE_CUE,      /* XDJ-RX3 Gate Cue: hold plays, release stops & snaps */
    PP_PAD_AUTO_LOOP,     /* Auto Loop (1/4 .. 32) */
    PP_PAD_LOOP_ROLL,     /* Momentary Slip Roll (1/8 .. 16) */
    PP_PAD_SLICER,        /* 8-beat phrase advancing Slicer */
    PP_PAD_SLICE_LOOP,    /* 8-beat phrase looping Slicer Loop */
    PP_PAD_BEATJUMP,
    PP_PAD_KEYSHIFT,
    PP_PAD_PAD_FX,        /* XDJ-RX3 8-slot instant Pad FX bank */
    PP_PAD_MEM_CUE,       /* Memory Cue 1..8 direct jump/clear */
    PP_PAD_SAMPLER,
    PP_PAD_STEMS,
    PP_PAD_COUNT
};

static inline const char *pp_pad_mode_name(int m) {
    static const char *const n[PP_PAD_COUNT] = {
        "HOT CUE", "GATE CUE", "AUTOLOOP", "LOOP ROLL",
        "SLICER", "SLICE LP", "BEAT JUMP", "KEY SHIFT",
        "PAD FX", "MEM CUE", "SAMPLER", "STEMS"
    };
    return (m >= 0 && m < PP_PAD_COUNT) ? n[m] : "HOT CUE";
}

/* Tempo Fader Ranges (XDJ-AZ) */
enum pp_tempo_range {
    PP_RANGE_6 = 0,
    PP_RANGE_10,
    PP_RANGE_16,
    PP_RANGE_WIDE,
    PP_RANGE_COUNT
};

static inline double pp_tempo_range_pct(int r) {
    switch (r) {
        case PP_RANGE_6:    return 6.0;
        case PP_RANGE_10:   return 10.0;
        case PP_RANGE_16:   return 16.0;
        case PP_RANGE_WIDE: return 100.0;
        default:            return 10.0;
    }
}

static inline const char *pp_tempo_range_label(int r) {
    switch (r) {
        case PP_RANGE_6:    return "+/-6";
        case PP_RANGE_10:   return "+/-10";
        case PP_RANGE_16:   return "+/-16";
        case PP_RANGE_WIDE: return "WIDE";
        default:            return "+/-10";
    }
}

/* Drive Types & Library Sources */
enum pp_drive_kind {
    PP_DRV_UNKNOWN = 0,
    PP_DRV_INTERNAL_SATA, /* Prime 4 internal 2.5" SSD/HDD — LOCKED! */
    PP_DRV_SD,            /* SD/SDHC/SDXC card slot */
    PP_DRV_USB,           /* Front/rear USB or USB hub drive */
    PP_DRV_SFTP           /* Remote SFTP mount (default Read-Only) */
};

enum pp_src_kind {
    PP_SRC_FOLDER = 0,
    PP_SRC_REKORDBOX_OLD, /* export.pdb (DeviceSQL) */
    PP_SRC_REKORDBOX_NEW, /* exportLibrary.db (Device Library Plus) */
    PP_SRC_ENGINE_DJ,     /* Engine Library/Database2/m.db */
    PP_SRC_MERGED,        /* Unified playlist merged across RB / Engine DJ / Serato / VDJ */
    PP_SRC_OPENPLATTER,   /* OpenPlatter native .ppan analysis */
    PP_SRC_SERATO,        /* Serato DJ (_Serato_/Subcrates/*.crate + GEOB ID3 tags) */
    PP_SRC_VIRTUALDJ      /* VirtualDJ (VirtualDJ/database.xml + ID3 tags) */
};

/* Bitmask tracking all contributing systems for a track or playlist */
#define PP_SRC_BIT_DIR    (1u << 0)
#define PP_SRC_BIT_RB     (1u << 1)
#define PP_SRC_BIT_RBP    (1u << 2)
#define PP_SRC_BIT_EDJ    (1u << 3)
#define PP_SRC_BIT_OP     (1u << 4)
#define PP_SRC_BIT_SERATO (1u << 5)
#define PP_SRC_BIT_VDJ    (1u << 6)

enum pp_phrase_kind {
    PP_PH_INTRO = 0,
    PP_PH_VERSE,
    PP_PH_BUILD,
    PP_PH_DROP,
    PP_PH_BREAK,
    PP_PH_OUTRO
};

static inline const char *pp_phrase_label(int k) {
    static const char *const n[6] = {
        "INTRO", "VERSE", "BUILD", "DROP", "BREAK", "OUTRO"
    };
    return (k >= 0 && k < 6) ? n[k] : "VERSE";
}

static inline uint32_t pp_phrase_color(int k) {
    switch (k) {
        case PP_PH_INTRO: return PP_COL_PH_INTRO;
        case PP_PH_VERSE: return PP_COL_PH_VERSE;
        case PP_PH_BUILD: return PP_COL_PH_BUILD;
        case PP_PH_DROP:  return PP_COL_PH_DROP;
        case PP_PH_BREAK: return PP_COL_PH_BREAK;
        case PP_PH_OUTRO: return PP_COL_PH_OUTRO;
        default:          return PP_COL_PH_VERSE;
    }
}

static inline uint32_t pp_deck_color(int d) {
    switch (d & 3) {
        case 0: return PP_COL_DECK1;
        case 1: return PP_COL_DECK2;
        case 2: return PP_COL_DECK3;
        default: return PP_COL_DECK4;
    }
}

static inline uint32_t pp_hotcue_color(int idx) {
    static const uint32_t cols[PP_MAX_HOTCUES] = {
        0xFF00E676u, /* A: green */
        0xFFFF9100u, /* B: orange */
        0xFFFF3B5Cu, /* C: red/pink */
        0xFF00B8FFu, /* D: cyan */
        0xFFD946EFu, /* E: purple */
        0xFFFFD600u, /* F: yellow */
        0xFF38BDF8u, /* G: sky blue */
        0xFFFF6D00u  /* H: deep orange */
    };
    return cols[idx & 7];
}

/* Phrase entry */
typedef struct {
    uint32_t start_ms;
    uint32_t end_ms;
    uint8_t  kind;     /* enum pp_phrase_kind */
    uint8_t  energy;   /* 0..100 */
} pp_phrase;

/* Hot cue / Memory cue / Loop */
typedef struct {
    uint8_t  active;
    uint8_t  is_loop;
    uint32_t pos_ms;
    uint32_t end_ms;
    uint32_t color;
    char     label[16];
} pp_cue;

/* 3-band waveform sample (packed 3 bytes @ 150 Hz) */
typedef struct {
    uint8_t low;  /* 0..31 */
    uint8_t mid;  /* 0..31 */
    uint8_t high; /* 0..31 */
} pp_wf_sample;

/* Storage Drive (Prime 4 supports Internal SATA + SD + multiple USB ports/hubs) */
typedef struct {
    char     dev_node[64];    /* e.g. /dev/sda1, /dev/mmcblk0p1, /dev/sdb1 */
    char     dev_name[32];    /* sda1, mmcblk0p1, sdb1 */
    char     label[48];       /* volume label or friendly name */
    char     mount_path[PP_PATH_MAX];
    char     fs_type[24];
    uint64_t total_mb;
    uint64_t free_mb;
    uint8_t  kind;            /* enum pp_drive_kind */
    uint8_t  mounted;
    uint8_t  locked;          /* ALWAYS 1 for PP_DRV_INTERNAL_SATA (cannot unmount!) */
    uint8_t  has_rb_old;      /* PIONEER/rekordbox/export.pdb */
    uint8_t  has_rb_new;      /* PIONEER/rekordbox/exportLibrary.db */
    uint8_t  has_rb_new_enc;  /* encrypted Device Library Plus detected */
    uint8_t  has_engine_dj;   /* Engine Library/Database2/m.db */
    uint8_t  has_serato;      /* _Serato_/Subcrates/*.crate */
    uint8_t  has_vdj;         /* VirtualDJ/database.xml */
    uint8_t  op_writable;     /* 1 = <mount>/openplatter/ writable, 0 = RO fallback */
    uint8_t  has_op_cache;    /* 1 = <mount>/openplatter/cache exists */
    uint8_t  has_op_history;  /* 1 = <mount>/openplatter/history exists */
    uint32_t op_cache_files;  /* count of .ppan files inside <mount>/openplatter/cache */
    uint8_t  eject_armed;     /* 2-tap unmount confirmation */
    uint64_t eject_arm_ms;
    int      track_count;
} pp_drive;

/* Track Metadata Record */
typedef struct {
    uint32_t id;
    char     title[PP_STR_MAX];
    char     artist[PP_STR_MAX];
    char     album[64];
    char     genre[48];
    char     key_str[12];     /* Camelot e.g. "8A" */
    char     path[PP_PATH_MAX];
    char     anlz_path[PP_PATH_MAX];
    double   bpm;
    uint32_t duration_ms;
    uint32_t first_beat_ms;
    uint32_t bitrate_kbps;
    uint32_t sample_rate;
    uint8_t  rating;          /* 0..5 */
    uint8_t  drive_idx;
    uint8_t  source;          /* enum pp_src_kind */
    uint8_t  analyzed;        /* 1 = waveform/bpm/phrases ready */
    uint8_t  cached;          /* 1 = loaded from .ppan cache (<drive>/openplatter/cache or fallback) */
    uint8_t  tagged;          /* 1 = in Tag List */
    uint8_t  played;          /* 1 = played in this session */
    uint8_t  has_preview;
    uint8_t  has_grid;        /* 1 = beatgrid / downbeat available */
    uint8_t  grid_stable;     /* 1 = stable BPM & valid grid */
    uint8_t  has_id3_tags;    /* 1 = BPM/key/meta imported from ID3v2/FLAC/Serato/VDJ tags */
    uint8_t  has_overview_tag;/* 1 = overview imported from Serato Overview / DB */
    float    autogain_db;     /* optional ReplayGain / Serato Autotags gain offset (dB) */
    uint8_t  src_mask;        /* bitmask of PP_SRC_BIT_* sources */
    uint8_t  quality_score;   /* 0..255 deterministic analysis quality score */
    uint32_t analyzed_ts;     /* unix mtime / timestamp of winning analysis */
    uint32_t rb_track_id;     /* original Rekordbox/Engine track ID */
    uint16_t year;
    pp_wf_sample overview[PP_WF_OVERVIEW_PTS]; /* fast browse preview */
    pp_cue   hotcues[PP_MAX_HOTCUES];
    pp_cue   mem_cues[PP_MAX_HOTCUES];
    int      mem_cue_count;
    uint32_t main_cue_ms;
} pp_track;

/* Playlist / Folder node */
typedef struct {
    char     name[64];
    int      parent_idx;      /* -1 = root */
    int      drive_idx;       /* -1 = virtual */
    uint8_t  is_folder;
    uint8_t  source;          /* enum pp_src_kind */
    uint8_t  src_mask;        /* bitmask of PP_SRC_BIT_* contributing systems */
    uint8_t  merged_count;    /* number of duplicate playlists merged here */
    uint8_t  depth;           /* hierarchy indent level */
    uint32_t db_mtime;        /* newest contributing DB timestamp */
    uint32_t rb_pl_id;        /* original DB playlist ID */
    uint32_t rb_parent_id;    /* original DB parent ID */
    uint32_t sort_order;
    int      track_count;
    uint32_t *track_ids;      /* indices into lib.tracks */
} pp_playlist;

/* Active Deck Runtime State (4 decks!) */
typedef struct {
    int      deck_idx;        /* 0..3 */
    int      loaded;
    int      loading;
    int      analyzing;
    float    analyze_progress; /* 0..1 */
    uint32_t track_id;
    char     title[PP_STR_MAX];
    char     artist[PP_STR_MAX];
    char     key_str[12];
    char     path[PP_PATH_MAX];
    int      camelot_num;     /* 1..12, 0 unknown */
    int      camelot_minor;   /* 1=A, 0=B */

    double   native_bpm;
    double   bpm;
    double   pitch_pct;       /* e.g. +2.34 */
    int      tempo_range;     /* enum pp_tempo_range */
    double   tempo_slider;    /* -1.0 .. +1.0 */
    int      master_tempo;    /* 1 = key lock / time-stretch */
    int      key_shift;       /* -12 .. +12 semitones */

    int      playing;
    int      cue_held;
    int      gate_cue;
    int      slip_mode;
    int      slip_paused;     /* 1 = paused while SLIP armed; background head keeps advancing */
    int      slip_active;     /* 1 = live playhead diverged from background slip head */
    int      vinyl_mode;
    int      quantize;
    int      sync_on;
    int      is_master;
    int      reverse;
    int      censor_active;   /* slip-reverse: plays backwards, slip advances forward */
    float    backspin_vel;    /* active reverse inertia spin-down (e.g. -8 -> 0) */
    int      jog_touched;
    float    jog_velocity;    /* instantaneous scratch rate */
    float    jog_angle;       /* radians for jog display & ring */
    float    pitch_bend;      /* temporary nudge -0.08..+0.08 */
    int      pitch_bend_btn;  /* -1, 0, +1 momentary button nudge */
    int      gate_cue_held;   /* XDJ-RX3 Gate Cue held pad */
    int      gate_cue_pad;
    int      grid_locked;     /* Beat Grid Editor lock */
    int      time_remain;     /* 1 = REMAIN (countdown), 0 = ELAPSED (forward) per-deck */

    uint32_t sample_rate;
    uint32_t total_frames;
    double   pos_frames;      /* live playback head */
    double   slip_frames;     /* background slip head */
    uint32_t first_beat_ms;
    uint32_t main_cue_ms;
    double   phase_pos;       /* 0.0..1.0 within beat */
    int      beat_in_bar;     /* 0..3 */

    /* Looping, Slicer & Beat Jump */
    int      loop_active;
    int      loop_in_set;     /* 1 = manual Loop In pressed, waiting for Out */
    int      slip_loop_active;
    uint32_t loop_in_frames;
    uint32_t loop_out_frames;
    double   loop_beats;      /* 0.125 .. 32 */
    double   beatjump_beats;  /* 0.5 .. 64 */
    int      slicer_active;   /* 1 = 8-beat phrase slicer running */
    int      slicer_loop;     /* 1 = looping slicer window */
    double   slicer_start_frames;
    int      slicer_slice;    /* 0..7 active slice */
    int      slicer_held_pad; /* -1 or 0..7 */

    /* Hot cues, Memory cues & pads */
    pp_cue   hotcues[PP_MAX_HOTCUES];
    pp_cue   mem_cues[PP_MAX_HOTCUES];
    int      mem_cue_count;
    int      pad_mode;        /* enum pp_pad_mode */
    int      cached;          /* 1 = analysis loaded from internal cache */
    float    play_ramp;       /* 0..1 vinyl start/brake speed ramp */
    uint64_t play_accum_ms;   /* continuous play time for History auto-log */
    int      history_logged;  /* 1 = current load already logged in History */

    /* Real-time Stems (EngineX-style live 4-band isolation) */
    int      stem_mute[4];    /* 0=Vocal, 1=Drums, 2=Bass, 3=Inst */
    float    stem_gain[4];    /* 0.0..1.0 */

    /* Phrases (Intro / Verse / Build / Drop / Breakdown / Outro) */
    pp_phrase phrases[PP_MAX_PHRASES];
    int       phrase_count;

    /* 3-band detail waveform @ 150 Hz + overview */
    pp_wf_sample *wf_detail;
    size_t        wf_len;
    size_t        wf_cap;
    pp_wf_sample  overview[PP_WF_OVERVIEW_PTS];

    /* Touch Cue (CDJ-3000 headphone scrub without interrupting Master) */
    int      touch_cue_active;
    double   touch_cue_ms;
    uint64_t touch_cue_until_ms;

    /* Live peak meter (0..1) */
    float    meter_l;
    float    meter_r;

    /* Decoded PCM audio buffer (interleaved stereo float32 or int16 for speed & low RAM) */
    int16_t *pcm;
    uint32_t pcm_frames;
    uint32_t pcm_cap;
    uint32_t pcm_rate;
    int      pcm_streaming;
    pthread_mutex_t lock;
} pp_deck;

/* 4-Channel Mixer + FX + Headphone Cue */
typedef struct {
    float trim[PP_MAX_DECKS];      /* 0..2.0, center 1.0 */
    float eq_hi[PP_MAX_DECKS];     /* 0..2.0, center 1.0 */
    float eq_mid[PP_MAX_DECKS];    /* 0..2.0, center 1.0 */
    float eq_lo[PP_MAX_DECKS];     /* 0..2.0, center 1.0 */
    float color[PP_MAX_DECKS];     /* -1..+1, center 0.0 */
    float fader[PP_MAX_DECKS];     /* 0..1.0 */
    uint8_t pfl[PP_MAX_DECKS];     /* headphone cue */
    uint8_t xf_assign[PP_MAX_DECKS]; /* 0=THRU, 1=A, 2=B */
    uint8_t ch_src[PP_MAX_DECKS];  /* Prime 4 Gen 1 switch: 0=USB/DECK, 1=LINE */
    int   eq_iso_mode;             /* 0=EQ, 1=ISOLATOR kill */

    float xfader;                  /* 0..1, center 0.5 */
    int   xfader_curve;            /* 0=SMOOTH, 1=MIX, 2=CUT */
    int   xf_contour;              /* 0..100 continuous Prime 4 X-Fader contour */
    int   fader_start_l;           /* 0=OFF, 1=ON left fader start */
    int   fader_start_r;           /* 0=OFF, 1=ON right fader start */
    int   ch_fader_curve;          /* 0=LINEAR, 1=EXP, 2=SHARP */
    float master_vol;              /* 0..1 */
    float master_att_db;           /* 0, -3, -6, -9, -12 */
    int   master_mono;             /* 0=STEREO, 1=MONO */
    int   zone_mode;               /* Prime 4 XLR ZONE: 0=BOOTH MIRROR, 1=MASTER, 2=DECK 4 */
    float zone_vol;                /* 0..1 */
    int   pad_fx_active;           /* -1 or 0..7 active XDJ-RX3 Pad FX */
    float cue_mix;                 /* 0=CUE .. 1=MST */
    float cue_gain;                /* 0..1 */
    float link_cue_vol;            /* 0..1 Touch Preview / Link Cue */
    int   split_cue;               /* 0 or 1 */
    int   hp_mono;                 /* 0=STEREO, 1=MONO */
    int   peak_hold;               /* 1=Peak Hold on meters */

    /* Dual Microphone (Prime 4 Gen 1 MIC 1 & MIC 2 + XDJ-AZ Utility) */
    int   mic_on[2];
    float mic_gain[2];             /* 0..1.5 */
    float mic_eq_hi[2];            /* 0..2.0 */
    float mic_eq_lo[2];            /* 0..2.0 */
    int   mic_talkover;            /* 0=OFF, 1=NORMAL, 2=ADVANCED */
    float mic_talkover_db;         /* -6, -12, -18, -24 */
    float mic_echo;                /* 0..1.0 */
    int   mic_fx_route;            /* 0=MIC1, 1=MIC2, 2=MIC1+2 */

    /* Sound Color FX */
    int   cfx_mode;                /* enum pp_cfx_mode */
    int   cfx_on;
    float cfx_param;               /* 0..1 resonance/time/depth */

    /* Beat FX 1 (Left FX Bank -> Left OLEDs on Prime 4 Gen 1) */
    int   bfx_mode;                /* enum pp_bfx_mode */
    int   bfx_on;
    int   bfx_route;               /* 0..3=CH1..4, 4=MST, 5=MIC */
    float bfx_depth;               /* 0..1 wet/dry */
    int   bfx_beat_idx;            /* index into 1/8, 1/4, 1/2, 3/4, 1, 2, 4, 8, 16 */
    int   bfx_freq_lo;             /* 1 = LOW band active */
    int   bfx_freq_mid;            /* 1 = MID band active */
    int   bfx_freq_hi;             /* 1 = HI band active */
    float bfx_xpad_x;              /* 0..1 touch X-Pad */
    int   bfx_xpad_active;
    /* Beat FX 2 (Right FX Bank -> Right OLEDs on Prime 4 Gen 1) */
    int   bfx2_mode;               /* enum pp_bfx_mode */
    int   bfx2_on;
    int   bfx2_route;              /* 0..3=CH1..4, 4=MST, 5=MIC */
    float bfx2_depth;              /* 0..1 wet/dry */
    int   bfx2_beat_idx;           /* index into 1/8..16 */
    int   bfx2_freq_lo;
    int   bfx2_freq_mid;
    int   bfx2_freq_hi;
    float bfx2_xpad_x;
    int   bfx2_xpad_active;
    /* Physical Prime 4 FX ASSIGN 1 & 2 bitmasks (bit0..3=CH1..4, bit4=MST) */
    int   bfx_assign[2];
    int   rel_fx_mode;             /* enum pp_rel_fx_mode */
    int   rel_fx_active;
    double tap_bpm;

    /* Live output meters */
    float master_meter_l;
    float master_meter_r;
    float master_peak_l;
    float master_peak_r;
    float comp_gr_db;              /* live compressor gain reduction dB */
    float ch_meter[PP_MAX_DECKS];
} pp_mixer;

/* Persistent User Settings (XDJ-AZ / CDJ-3000 / XDJ-RX3 Utility) */
typedef struct {
    int wf_mode;           /* enum pp_wf_mode */
    int four_deck_view;    /* 0 = 2-deck stacked, 1 = 4-deck stacked (XDJ-AZ v1.30!) */
    int phase_mode;        /* enum pp_phase_mode (CDJ-3000 Type 1 / Type 2) */
    int time_remain;       /* 1 = remain, 0 = elapsed */
    int eq_iso_mode;       /* 1 = ISO kill, 0 = EQ */
    int xfader_curve;      /* 0..2 */
    int ch_fader_curve;    /* 0..2 */
    int default_range;     /* enum pp_tempo_range */
    int default_beatjump_idx; /* 0..7 -> {0.5,1,2,4,8,16,32,64}, default 3 (4 beats) */
    int quantize_default;  /* 1 = on */
    int quantize_div;      /* 0=1/16, 1=1/8, 2=1/4, 3=1/2, 4=1 */
    int auto_cue;          /* 1 = on */
    int auto_cue_db;       /* 0=1stBeat, 1=-36, 2=-48, 3=-60, 4=-78 */
    int smart_cue;         /* XDJ-AZ Smart Cue: Hot Cue overwrites main Cue */
    int play_mode_cont;    /* 0=SINGLE (stop at end), 1=CONTINUE (auto-next track) */
    int hotcue_autoload;   /* 1=A.HOT CUE auto-loads saved hot cues on track load */
    int emergency_loop;    /* 1=CDJ-3000/AZ auto 4-beat loop near end of track */
    int vinyl_default;     /* 1 = on */
    int brightness;        /* 20..100 */
    int jog_brightness;    /* 10..100 */
    int wf_zoom;           /* 0..6 (0=widest, 6=closest) */
    int wf_speed;          /* 0=SLOW, 1=NORM, 2=FAST */
    int auto_analyze;      /* 1 = background analyze unanalyzed files */
    int limiter_on;        /* 1 = master peak limiter */
    int play_lock;         /* 1 = block accidental load onto playing deck (CDJ-3000) */
    int jog_feel;          /* 0=LIGHT, 1=NORMAL, 2=HEAVY */
    int sync_mode_beat;    /* 0=BPM SYNC, 1=BEAT SYNC */
    int slip_flash;        /* 1=flash slip button */
    int auto_standby;      /* 0=OFF, 1=ON */
    int bpm_decimal_2;     /* 0=1 dec, 1=2 dec (CDJ-3000) */
    int color_coding;      /* 1=Camelot color highlights */
    int match_mode;        /* 0=KEY+BPM, 1=KEY, 2=BPM, 3=GENRE */
    int sort_mode;         /* 0=DEF, 1=TITLE, 2=ARTIST, 3=BPM, 4=KEY, 5=RATING, 6=DUR */
    int playlist_bank[4];  /* XDJ-AZ / XDJ-RX3 4 quick-recall playlist bank slots (-1=empty) */
    float vinyl_start_s;   /* 0.0..2.0 s spin-up ramp */
    float vinyl_brake_s;   /* 0.0..2.5 s spin-down brake */

    /* New: Theme, Language, Key Notation, Audio Enhancer, Fast Render, Rekordbox MIDI Mode */
    int   theme_mode;          /* 0=DARK, 1=LIGHT */
    int   lang;                /* 0=ENGLISH (default), 1=POLSKI */
    int   key_display_mode;    /* 0=CAMELOT (8A), 1=MUSICAL (Am), 2=BOTH */
    int   perf_fast_render;    /* 0=HIGH QUALITY, 1=FAST 16-BIT STYLE */
    float limiter_thresh_db;   /* -6, -3, -1, 0 */
    int   comp_on;             /* Global Bus Compressor */
    float comp_thresh_db;      /* -24 .. -2 dB */
    float comp_ratio;          /* 1.5 .. 8.0 */
    float comp_makeup_db;      /* 0 .. +6 dB */
    int   enhancer_on;         /* Mixed In Key / Platinum Notes-style clarity enhancer */
    float enhancer_amount;     /* 0.0 .. 1.0 */
    int   auto_gain_on;        /* Gentle loudness leveling */
    int   rb_ctrl_mode;        /* enum pp_rb_ctrl_mode */
    int   rb_ctrl_active;      /* 1 = active MIDI bridge */

    /* Remote SFTP Mount Config (default Read-Only) */
    char  sftp_host[96];
    int   sftp_port;           /* default 22 */
    char  sftp_user[64];
    char  sftp_pass[64];       /* kept in memory only, never logged */
    char  sftp_path[192];      /* default "/" */
    int   sftp_rw;             /* 0=READ-ONLY (default), 1=READ-WRITE */
} pp_settings;

/* Detailed Play History Entry */
typedef struct {
    uint32_t track_id;
    char     title[PP_STR_MAX];
    char     artist[PP_STR_MAX];
    char     key_str[12];
    double   bpm;
    uint8_t  deck;          /* 0..3 */
    uint32_t duration_s;
    char     timestamp[12]; /* HH:MM */
} pp_history_entry;

/* Browse Track Filter (XDJ-AZ Track Filter) */
typedef struct {
    int   active;
    int   bpm_center;
    int   bpm_tol;         /* +/- BPM */
    int   key_match;       /* 1 = Camelot match master deck */
    int   min_rating;      /* 0..5 */
    int   src_filter;      /* -1=all, else enum pp_src_kind */
} pp_filter;

/* Interactive Touch Hitbox */
typedef struct {
    int x, y, w, h;
    int action;
    int arg;
} pp_hit;

#define PP_MAX_HITS 360

enum pp_hit_action {
    PP_ACT_NONE = 0,
    PP_ACT_VIEW,
    PP_ACT_TOGGLE_4DECK,
    PP_ACT_TOGGLE_WFMODE,
    PP_ACT_TOGGLE_PHASE,
    PP_ACT_ZOOM_IN,
    PP_ACT_ZOOM_OUT,
    PP_ACT_DECK_PLAY,
    PP_ACT_DECK_SYNC,
    PP_ACT_DECK_MASTER,
    PP_ACT_DECK_MT,
    PP_ACT_DECK_KEY_SYNC,
    PP_ACT_DECK_KEY_SHIFT,
    PP_ACT_DECK_RANGE,
    PP_ACT_DECK_SLIP,
    PP_ACT_DECK_QUANT,
    PP_ACT_DECK_LOOP_TOGGLE,
    PP_ACT_DECK_LOOP_HALF,
    PP_ACT_DECK_LOOP_DOUBLE,
    PP_ACT_DECK_HOTCUE,
    PP_ACT_DECK_PAD_MODE,
    PP_ACT_DECK_STEM_MUTE,
    PP_ACT_DECK_SEEK,
    PP_ACT_DECK_TOUCH_CUE,
    PP_ACT_DECK_BEATJUMP,
    PP_ACT_CFX_MODE,
    PP_ACT_CFX_TOGGLE,
    PP_ACT_BFX_MODE,
    PP_ACT_BFX_TOGGLE,
    PP_ACT_BFX_ROUTE,
    PP_ACT_BFX_BEAT_DEC,
    PP_ACT_BFX_BEAT_INC,
    PP_ACT_BFX_XPAD,
    PP_ACT_BFX2_MODE,
    PP_ACT_BFX2_TOGGLE,
    PP_ACT_BFX2_ROUTE,
    PP_ACT_BFX2_BEAT_DEC,
    PP_ACT_BFX2_BEAT_INC,
    PP_ACT_BFX2_XPAD,
    PP_ACT_BFX_ASSIGN,
    PP_ACT_SELECT_PL,
    PP_ACT_SELECT_TRACK,
    PP_ACT_PREVIEW_TRACK,
    PP_ACT_LOAD_TRACK,
    PP_ACT_TAG_TRACK,
    PP_ACT_DRIVE_MOUNT,
    PP_ACT_DRIVE_UNMOUNT,
    PP_ACT_DRIVE_BROWSE,
    PP_ACT_DRIVE_RESCAN,
    PP_ACT_SET_TAB,
    PP_ACT_SET_OPTION,
    PP_ACT_SEARCH_KEY,
    PP_ACT_FILTER_OPT,
    PP_ACT_CLOSE_OVERLAY,
    PP_ACT_EXIT_TO_ENGINEX,
    PP_ACT_SCROLL_UP,
    PP_ACT_SCROLL_DOWN,
    PP_ACT_MEM_CUE_ADD,
    PP_ACT_MEM_CUE_PREV,
    PP_ACT_MEM_CUE_NEXT,
    PP_ACT_BEATJUMP_SIZE,
    PP_ACT_BROWSE_MODE,
    PP_ACT_SET_RATING,
    PP_ACT_CLEAR_CACHE,
    /* Extended XDJ-AZ / CDJ-3000 / XDJ-RX3 / Prime 4 actions */
    PP_ACT_DECK_BACKSPIN,
    PP_ACT_DECK_CENSOR,
    PP_ACT_DECK_REVERSE,
    PP_ACT_DECK_VINYL,
    PP_ACT_DECK_TRACK_SKIP,
    PP_ACT_DECK_PITCH_BEND,
    PP_ACT_DECK_LOOP_IN,
    PP_ACT_DECK_LOOP_OUT,
    PP_ACT_DECK_RELOOP,
    PP_ACT_RELEASE_FX,
    PP_ACT_CFX_PARAM,
    PP_ACT_SHIFT_UI,
    PP_ACT_PL_BANK_OPEN,
    PP_ACT_PL_BANK_SET,
    PP_ACT_SORT_MODE,
    PP_ACT_MATCH_MODE,
    PP_ACT_CLEAR_TAGS,
    PP_ACT_HISTORY_DEL,
    PP_ACT_HISTORY_CLEAR,
    PP_ACT_HISTORY_EXPORT,
    PP_ACT_HISTORY_LOAD,
    PP_ACT_GRID_OPEN,
    PP_ACT_GRID_SET_ONE,
    PP_ACT_GRID_SHIFT,
    PP_ACT_GRID_BPM,
    PP_ACT_GRID_LOCK,
    PP_ACT_GRID_SAVE,
    PP_ACT_MIC_OPT,
    PP_ACT_DRIVE_INSPECT,
    PP_ACT_FAST_SEEK,
    PP_ACT_THEME_TOGGLE,
    PP_ACT_KEY_MODE_CYCLE,
    PP_ACT_BFX_FREQ,
    PP_ACT_MIXER_OPT,
    PP_ACT_AUDIO_OPT,
    PP_ACT_HP_OPT,
    PP_ACT_SFTP_FIELD,
    PP_ACT_SFTP_KEY,
    PP_ACT_SFTP_TOGGLE_RW,
    PP_ACT_SFTP_MOUNT,
    PP_ACT_SFTP_UNMOUNT,
    PP_ACT_RB_MODE,
    PP_ACT_RB_EXPORT_MAP,
    PP_ACT_POWER_CONFIRM,
    PP_ACT_POWER_REBOOT_EX,
    PP_ACT_POWER_CANCEL,
    PP_ACT_TOGGLE_PAD_BAR,
    PP_ACT_DECK_SAMPLER,
    PP_ACT_DECK_SLICER,
    PP_ACT_DECK_PAD_FX,
    PP_ACT_DECK_MEM_CUE_PAD,
    PP_ACT_XF_ASSIGN,
    PP_ACT_CH_SRC,
    PP_ACT_ZONE_OPT,
    PP_ACT_UPDATE_CHECK,
    PP_ACT_UPDATE_INSTALL,
    PP_ACT_TIME_MODE,
    PP_ACT_DECK_LOOP_ROLL,
    PP_ACT_LANG_SET
};

/* Global Application State */
typedef struct {
    volatile int running;
    int      view;             /* enum pp_view_mode */
    int      prev_view;
    int      settings_tab;     /* enum pp_settings_tab */
    int      active_left_deck; /* 0 or 2 */
    int      active_right_deck;/* 1 or 3 */
    int      master_deck;      /* 0..3 */

    pp_deck  decks[PP_MAX_DECKS];
    pp_mixer mixer;
    pp_settings settings;
    pp_filter filter;

    /* Drives (Prime 4 internal SATA + SD + multiple USBs) */
    pp_drive drives[PP_MAX_DRIVES];
    int      drive_count;
    pthread_mutex_t drives_lock;

    /* Unified Library (Engine DJ + Rekordbox Old + Rekordbox New + Folders) */
    pp_track    *tracks;
    int          track_count;
    int          track_cap;
    pp_playlist *playlists;
    int          playlist_count;
    int          playlist_cap;
    pthread_mutex_t lib_lock;

    /* Browse State */
    int      browse_mode;      /* 0=library, 1=matching/related, 2=history */
    int      selected_pl;      /* -1 = all tracks */
    int      pl_scroll;
    int      track_scroll;
    int      selected_row;
    int      filtered_ids[PP_MAX_TRACKS];
    int      filtered_count;
    char     search_query[64];

    /* Persistent Play History (stored in <drive>/openplatter/history/history.txt, fallback /data/openplatter/) */
    pp_history_entry history[PP_MAX_HISTORY];
    int      history_count;
    int      history_scroll;

    /* Interactive UI modifiers & inspector selection */
    int      shift_ui;
    int      pad_bar_open;
    int      selected_drive_detail;
    int      grid_deck;
    int      last_export_ok;
    char     last_export_path[PP_PATH_MAX];

    /* View transition animation (~140ms smooth blend/slide) */
    int      view_anim_from;
    uint64_t view_anim_start_ms;

    /* Rear Power Button state (short hold = EngineX, >=2s = shutdown confirm) */
    int      power_prompt_open;
    int      reboot_to_enginex;
    int      shutdown_requested;

    /* SFTP Mount status & on-screen field editor */
    int      sftp_mounted;
    int      sftp_edit_field; /* 0=host, 1=port, 2=user, 3=pass, 4=path */
    char     sftp_status[96];

    /* Touch Preview (CDJ-3000 headphone preview without loading a deck) */
    int      preview_active;
    uint32_t preview_track_id;
    float    preview_frac;
    uint64_t preview_until_ms;

    /* Hardware/UI state */
    char     toast[96];
    uint64_t toast_until_ms;
    float    fps;
    char     cache_dir[PP_PATH_MAX];
    char     media_root[PP_PATH_MAX]; /* optional test override */
    int      cache_file_count;
    uint64_t cache_total_kb;
    int      headless;
    int      hw_connected;
    int      audio_connected;
    uint64_t now_ms;

    /* Boot Splash Progress */
    int      boot_pct;
    char     boot_msg[96];

    /* OTA Updater (https://djpd.pl/openplatter/update.php) */
    int      update_state;       /* 0=idle, 1=checking, 2=up-to-date, 3=available, 4=downloaded, 5=error */
    char     update_latest[24];
    char     update_changelog[192];
    char     update_url[256];
    char     update_sha256[68];
    uint64_t update_size_bytes;
    char     update_status[128];

    /* Current frame hitboxes */
    pp_hit   hits[PP_MAX_HITS];
    int      hit_count;
    pthread_mutex_t ui_lock;
} pp_app;

#endif
