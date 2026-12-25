/*
 * pp_updater.h — OTA update checker & verified package downloader
 *                for OpenPlatter (https://djpd.pl/openplatter/update.php).
 */
#ifndef PP_UPDATER_H
#define PP_UPDATER_H

#include "pp_types.h"

#define PP_UPDATE_URL "https://djpd.pl/openplatter/update.php"

/* Check update server via safe execvp(curl/wget) and parse JSON response */
int pp_updater_check(pp_app *app);

/* Download update archive into /data/openplatter/updates/ & verify SHA-256 */
int pp_updater_download(pp_app *app);

/* Compare dotted semantic versions (e.g. "1.0" vs "1.2"): returns >0 if b > a */
int pp_updater_version_cmp(const char *a, const char *b);

/* Pure JSON field extraction helper (also used in unit self-test) */
int pp_updater_parse_json(const char *json, pp_app *app);

#endif
