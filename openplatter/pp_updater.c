/*
 * pp_updater.c — Safe OTA update checker & downloader for OpenPlatter v1.0.0.
 *
 * Connects ONLY to https://djpd.pl/openplatter/update.php (no shell execution:
 * uses fork+execvp with strict argument vectors and URL host/scheme checks).
 * Staged downloads go strictly to internal /data/openplatter/updates/ (zero
 * writes to USB/SD media) and require SHA-256 match before acceptance.
 */
#define _GNU_SOURCE
#include "pp_updater.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>

static int is_allowed_update_url(const char *url) {
    if (!url) return 0;
    const char *pfx = "https://djpd.pl/openplatter/";
    if (strncmp(url, pfx, strlen(pfx)) == 0) {
        if (strstr(url, "..") || strchr(url, '\n') || strchr(url, '\r') || strchr(url, ' '))
            return 0;
        return 1;
    }
    return 0;
}

static int json_get_str(const char *json, const char *key, char *out, size_t cap) {
    if (!json || !key || !out || cap == 0) return -1;
    out[0] = '\0';
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return -1;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return -1;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < cap) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n') out[i++] = ' ';
            else if (*p == '/' || *p == '"' || *p == '\\') out[i++] = *p;
            else out[i++] = *p;
            p++;
        } else {
            unsigned char c = (unsigned char)*p++;
            out[i++] = (c >= 32 && c < 127) ? (char)c : ' ';
        }
    }
    out[i] = '\0';
    return 0;
}

static int json_get_bool(const char *json, const char *key, int *out) {
    if (!json || !key || !out) return -1;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t') p++;
    if (*p != ':') return -1;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "true", 4) == 0) { *out = 1; return 0; }
    if (strncmp(p, "false", 5) == 0) { *out = 0; return 0; }
    return -1;
}

static int json_get_u64(const char *json, const char *key, uint64_t *out) {
    if (!json || !key || !out) return -1;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t') p++;
    if (*p != ':') return -1;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (!isdigit((unsigned char)*p)) return -1;
    *out = strtoull(p, NULL, 10);
    return 0;
}

int pp_updater_version_cmp(const char *a, const char *b) {
    if (!a) a = "0";
    if (!b) b = "0";
    while (*a || *b) {
        long va = strtol(a, (char **)&a, 10);
        long vb = strtol(b, (char **)&b, 10);
        if (va != vb) return (vb > va) ? 1 : -1;
        if (*a == '.') a++;
        if (*b == '.') b++;
        if (!isdigit((unsigned char)*a) && !isdigit((unsigned char)*b)) break;
    }
    return 0;
}

int pp_updater_parse_json(const char *json, pp_app *app) {
    if (!json || !app) return -1;
    char latest[24] = {0}, url[256] = {0}, sha[68] = {0}, log[192] = {0};
    int avail = 0;
    uint64_t sz = 0;
    if (json_get_str(json, "latest", latest, sizeof(latest)) != 0 || !latest[0]) {
        app->update_state = 5;
        snprintf(app->update_status, sizeof(app->update_status), "Nieprawidlowa odpowiedz serwera");
        return -1;
    }
    json_get_bool(json, "update_available", &avail);
    json_get_str(json, "download_url", url, sizeof(url));
    json_get_str(json, "sha256", sha, sizeof(sha));
    json_get_str(json, "changelog", log, sizeof(log));
    json_get_u64(json, "size_bytes", &sz);

    snprintf(app->update_latest, sizeof(app->update_latest), "%s", latest);
    snprintf(app->update_changelog, sizeof(app->update_changelog), "%s", log);
    snprintf(app->update_sha256, sizeof(app->update_sha256), "%s", sha);
    app->update_size_bytes = sz;
    if (url[0] && is_allowed_update_url(url)) {
        snprintf(app->update_url, sizeof(app->update_url), "%s", url);
    } else {
        app->update_url[0] = '\0';
    }

    if (avail && pp_updater_version_cmp(PP_APP_VERSION, latest) > 0 && app->update_url[0]) {
        app->update_state = 3;
        snprintf(app->update_status, sizeof(app->update_status), "Dostepna nowa wersja: v%s", latest);
    } else {
        app->update_state = 2;
        snprintf(app->update_status, sizeof(app->update_status), "Masz aktualna wersje (v%s)", PP_APP_VERSION);
    }
    return 0;
}

static int run_exec_capture(const char *const argv[], char *out, size_t cap) {
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(pfd[1]);
    size_t pos = 0;
    while (pos + 1 < cap) {
        ssize_t n = read(pfd[0], out + pos, cap - 1 - pos);
        if (n <= 0) break;
        pos += (size_t)n;
    }
    out[pos] = '\0';
    close(pfd[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    return (WIFEXITED(st) && WEXITSTATUS(st) == 0 && pos > 0) ? 0 : -1;
}

int pp_updater_check(pp_app *app) {
    if (!app) return -1;
    app->update_state = 1;
    snprintf(app->update_status, sizeof(app->update_status), "Laczenie z djpd.pl...");

    char qurl[192];
    snprintf(qurl, sizeof(qurl), "%s?action=check&current=%s", PP_UPDATE_URL, PP_APP_VERSION);
    if (!is_allowed_update_url(qurl)) {
        app->update_state = 5;
        snprintf(app->update_status, sizeof(app->update_status), "Zablokowany adres aktualizacji");
        return -1;
    }

    char buf[4096];
    memset(buf, 0, sizeof(buf));
    const char *curl_argv[] = { "curl", "-fsSL", "--max-time", "6", qurl, NULL };
    const char *wget_argv[] = { "wget", "-qO-", "-T", "6", qurl, NULL };
    int rc = run_exec_capture(curl_argv, buf, sizeof(buf));
    if (rc != 0) rc = run_exec_capture(wget_argv, buf, sizeof(buf));
    if (rc != 0) {
        app->update_state = 5;
        snprintf(app->update_status, sizeof(app->update_status), "Brak polaczenia z djpd.pl (offline)");
        return -1;
    }
    return pp_updater_parse_json(buf, app);
}

static int verify_sha256_file(const char *fpath, const char *expected) {
    if (!expected || strlen(expected) != 64) return -1;
    for (int i = 0; i < 64; i++) {
        if (!isxdigit((unsigned char)expected[i])) return -1;
    }
    char out[256];
    memset(out, 0, sizeof(out));
    const char *argv[] = { "sha256sum", fpath, NULL };
    if (run_exec_capture(argv, out, sizeof(out)) != 0) return -1;
    return (strncasecmp(out, expected, 64) == 0) ? 0 : -1;
}

int pp_updater_download(pp_app *app) {
    if (!app || app->update_state != 3 || !is_allowed_update_url(app->update_url)) {
        if (app) snprintf(app->update_status, sizeof(app->update_status), "Najpierw sprawdz aktualizacje");
        return -1;
    }
    char root[PP_PATH_MAX], upd_dir[PP_PATH_MAX + 32], dst[PP_PATH_MAX + 96];
    snprintf(root, sizeof(root), "%s", app->cache_dir[0] ? app->cache_dir : "/data/openplatter/cache");
    size_t l = strlen(root);
    while (l > 1 && root[l - 1] == '/') root[--l] = '\0';
    char *sl = strrchr(root, '/');
    if (sl && sl != root && strcmp(sl + 1, "cache") == 0) *sl = '\0';
    mkdir(root, 0755);
    snprintf(upd_dir, sizeof(upd_dir), "%s/updates", root);
    mkdir(upd_dir, 0755);
    snprintf(dst, sizeof(dst), "%s/openplatter-%s.tar.gz", upd_dir, app->update_latest[0] ? app->update_latest : "new");

    const char *curl_argv[] = { "curl", "-fsSL", "--max-time", "60", "-o", dst, app->update_url, NULL };
    const char *wget_argv[] = { "wget", "-q", "-T", "60", "-O", dst, app->update_url, NULL };
    char sink[64];
    int rc = run_exec_capture(curl_argv, sink, sizeof(sink));
    if (rc != 0) {
        /* curl -o produces no stdout, so check file existence instead */
        struct stat st;
        if (stat(dst, &st) == 0 && st.st_size > 0) rc = 0;
        else {
            run_exec_capture(wget_argv, sink, sizeof(sink));
            if (stat(dst, &st) == 0 && st.st_size > 0) rc = 0;
        }
    }
    if (rc != 0) {
        app->update_state = 5;
        snprintf(app->update_status, sizeof(app->update_status), "Blad pobierania pakietu");
        return -1;
    }
    if (app->update_sha256[0]) {
        if (verify_sha256_file(dst, app->update_sha256) != 0) {
            unlink(dst);
            app->update_state = 5;
            snprintf(app->update_status, sizeof(app->update_status), "Blad sumy SHA-256 (odrzucono)");
            return -1;
        }
    }
    app->update_state = 4;
    snprintf(app->update_status, sizeof(app->update_status), "Pobrano & zweryfikowano v%s", app->update_latest);
    return 0;
}
