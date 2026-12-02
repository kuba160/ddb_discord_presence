// SPDX-License-Identifier: Zlib
//
// Album art lookup through the MusicBrainz Cover Art Archive (CAA).
// Uses the MusicBrainz IDs that tools like Picard write into the file tags,
// so no search API (and no API key) is needed.

#ifndef __MUSICBRAINZ_H
#define __MUSICBRAINZ_H

// Call once from plugin start/stop (wraps curl_global_init/cleanup).
void
musicbrainz_init (void);

void
musicbrainz_cleanup (void);

// Finds a front cover URL for the given MusicBrainz release id and/or
// release group id (either may be NULL or empty).
// The release is tried first, then the release group.
// On success the URL is written to dest (NUL terminated) and its length is
// returned. Returns -1 if no cover was found or the lookup failed.
int
fetch_from_musicbrainz (const char *release_mbid, const char *releasegroup_mbid, char *dest, const int dest_len);

#endif
