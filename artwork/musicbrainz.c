// SPDX-License-Identifier: Zlib

#include "artwork/musicbrainz.h"
#include <curl/curl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define CAA_BASE "https://coverartarchive.org"
#define CAA_SIZE "front-500"
#define USER_AGENT "ddb_discord_presence/1.7 ( https://github.com/kuba160/ddb_discord_presence )"

#define CACHE_SIZE 32
#define KEY_LEN 96
#define URL_LEN 512

enum { PROBE_OK, PROBE_NOTFOUND, PROBE_ERROR };

typedef struct {
    char key[KEY_LEN];
    char url[URL_LEN]; // empty string = known miss
} cache_entry_t;

static cache_entry_t cache[CACHE_SIZE];
static int cache_next = 0;
static pthread_mutex_t cache_lock = PTHREAD_MUTEX_INITIALIZER;

void
musicbrainz_init (void) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

void
musicbrainz_cleanup (void) {
    curl_global_cleanup();
}

// MBIDs are UUIDs: 36 chars of hex digits and dashes.
// Validating keeps arbitrary tag contents out of the request URL.
static int
valid_mbid (const char *s) {
    if (!s || strlen(s) != 36) {
        return 0;
    }
    for (int i = 0; i < 36; i++) {
        char c = s[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') {
                return 0;
            }
        }
        else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
            return 0;
        }
    }
    return 1;
}

static int
cache_lookup (const char *key, char *out, size_t out_len) {
    int found = 0;
    pthread_mutex_lock(&cache_lock);
    for (int i = 0; i < CACHE_SIZE; i++) {
        if (cache[i].key[0] && !strcmp(cache[i].key, key)) {
            snprintf(out, out_len, "%s", cache[i].url);
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&cache_lock);
    return found;
}

static void
cache_store (const char *key, const char *url) {
    pthread_mutex_lock(&cache_lock);
    snprintf(cache[cache_next].key, KEY_LEN, "%s", key);
    snprintf(cache[cache_next].url, URL_LEN, "%s", url);
    cache_next = (cache_next + 1) % CACHE_SIZE;
    pthread_mutex_unlock(&cache_lock);
}

// HEAD request following redirects. On PROBE_OK, resolved holds the final
// image URL (or the original URL if the final one is too long for Discord).
static int
probe (const char *url, char *resolved, size_t resolved_len, size_t max_final_len) {
    CURL *c = curl_easy_init();
    if (!c) {
        return PROBE_ERROR;
    }
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 4L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 8L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);

    int result = PROBE_ERROR;
    if (curl_easy_perform(c) == CURLE_OK) {
        long code = 0;
        char *effective = NULL;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
        curl_easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &effective);
        if (code == 200) {
            const char *use = (effective && strlen(effective) < max_final_len) ? effective : url;
            snprintf(resolved, resolved_len, "%s", use);
            result = PROBE_OK;
        }
        else if (code == 404) {
            result = PROBE_NOTFOUND;
        }
    }
    curl_easy_cleanup(c);
    return result;
}

int
fetch_from_musicbrainz (const char *release_mbid, const char *releasegroup_mbid, char *dest, const int dest_len) {
    int have_release = valid_mbid(release_mbid);
    int have_rg = valid_mbid(releasegroup_mbid);
    if (!have_release && !have_rg) {
        return -1;
    }

    char key[KEY_LEN];
    snprintf(key, sizeof(key), "%s|%s", have_release ? release_mbid : "-", have_rg ? releasegroup_mbid : "-");

    char found[URL_LEN];
    if (cache_lookup(key, found, sizeof(found))) {
        if (!found[0] || (int)strlen(found) >= dest_len) {
            return -1;
        }
        strcpy(dest, found);
        return (int)strlen(found);
    }

    char url[128];
    char resolved[URL_LEN];
    int all_definitive = 1; // only cache misses that are real 404s, not network errors
    resolved[0] = 0;

    if (have_release) {
        snprintf(url, sizeof(url), CAA_BASE "/release/%s/" CAA_SIZE, release_mbid);
        int r = probe(url, resolved, sizeof(resolved), (size_t)dest_len);
        if (r == PROBE_ERROR) {
            all_definitive = 0;
        }
        if (r != PROBE_OK) {
            resolved[0] = 0;
        }
    }
    if (!resolved[0] && have_rg) {
        snprintf(url, sizeof(url), CAA_BASE "/release-group/%s/" CAA_SIZE, releasegroup_mbid);
        int r = probe(url, resolved, sizeof(resolved), (size_t)dest_len);
        if (r == PROBE_ERROR) {
            all_definitive = 0;
        }
        if (r != PROBE_OK) {
            resolved[0] = 0;
        }
    }

    if (resolved[0] && (int)strlen(resolved) < dest_len) {
        cache_store(key, resolved);
        strcpy(dest, resolved);
        return (int)strlen(resolved);
    }
    if (all_definitive) {
        cache_store(key, "");
    }
    return -1;
}
