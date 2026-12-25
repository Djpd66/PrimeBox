/*
 * pp_library.h — Unified library loader for OpenPlatter v1.0.0 by DJPD66.
 *
 * Reads all major DJ database formats from ANY number of mounted drives:
 *   1) Engine DJ (Engine Library/Database2/m.db) via dlopen libsqlite3
 *   2) Rekordbox OLD (PIONEER/rekordbox/export.pdb) pure-C DeviceSQL parser
 *   3) Rekordbox NEW (PIONEER/rekordbox/exportLibrary.db) via dlopen libsqlite3
 *   4) Serato DJ (_Serato_/Subcrates/*.crate + GEOB ID3 tags) pure-C TLV reader
 *   5) VirtualDJ (VirtualDJ/database.xml + Playlists + ID3 tags) pure-C XML reader
 *   6) Raw folders (MP3, WAV, FLAC, AIFF, OGG, M4A) w/ ID3v2/Serato/VDJ tag scan
 */
#ifndef PP_LIBRARY_H
#define PP_LIBRARY_H

#include "pp_types.h"

void pp_library_init(pp_app *app);
void pp_library_free(pp_app *app);
void pp_library_rescan_all(pp_app *app);
void pp_library_rebuild_filter(pp_app *app);
void pp_library_toggle_tag(pp_app *app, uint32_t track_id);
void pp_library_clear_tags(pp_app *app);
void pp_library_set_rating(pp_app *app, uint32_t track_id, uint8_t rating);
void pp_library_mark_played(pp_app *app, uint32_t track_id);
int  pp_library_find_adjacent(pp_app *app, uint32_t cur_track_id, int dir);
void pp_library_populate_demo(pp_app *app); /* for --demo / screenshot preview */
int  pp_tags_read_file(const char *path, pp_track *tr); /* ID3v2 + Serato GEOB + FLAC tags (RO) */
int  pp_is_audio_ext(const char *name);
int  pp_parse_camelot(const char *key, int *num, int *minor);
int  pp_camelot_compatible(int n1, int m1, int n2, int m2);
const char *pp_source_badge(uint8_t src);
void pp_source_mask_badge(uint8_t mask, uint8_t fallback_src, char *out, size_t cap);
uint8_t pp_src_bit(uint8_t src);
int  pp_track_quality_score(const pp_track *t);
void pp_library_merge_smart(pp_app *app);
const char *pp_sort_mode_name(int mode);
const char *pp_match_mode_name(int mode);
void pp_format_key(const char *camelot_key, int mode, char *out, size_t cap);
void pp_sanitize_text(const char *src, char *dst, size_t cap);
void pp_sanitize_filename(const char *src, char *dst, size_t cap);

#endif
