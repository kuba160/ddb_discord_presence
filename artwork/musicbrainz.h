/*
    DeaDBeeF -- the music player
    Copyright (C) 2009-2021 Oleksiy Yakovenko and other contributors

    This software is provided 'as-is', without any express or implied
    warranty.  In no event will the authors be held liable for any damages
    arising from the use of this software.

    Permission is granted to anyone to use this software for any purpose,
    including commercial applications, and to alter it and redistribute it
    freely, subject to the following restrictions:

    1. The origin of this software must not be misrepresented; you must not
    claim that you wrote the original software. If you use this software
    in a product, an acknowledgment in the product documentation would be
    appreciated but is not required.

    2. Altered source versions must be plainly marked as such, and must not be
    misrepresented as being the original software.

    3. This notice may not be removed or altered from any source distribution.
*/

#ifndef __MUSICBRAINZ_H
#define __MUSICBRAINZ_H

// @c artist_tag contains the full track artist tag used to choose a matching release group.
int fetch_from_musicbrainz(const char *artist, const char *album,
                           const char *artist_tag, char *dest, const int dest_len);

// Returns the selected small cover URL for a MusicBrainz release or release-group MBID.
int fetch_from_coverartarchive(const char *entity, const char *mbid,
                               char *dest, const int dest_len);

#endif
