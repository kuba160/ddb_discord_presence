// Copyright (C) 2018-2022 Jakub Wasylków <kuba_160@protonmail.com>
// SPDX-FileCopyrightText: 2018-2023 Jakub Wasylków <kuba_160@protonmail.com>
//
// SPDX-License-Identifier: Zlib

#include "artwork/musicbrainz.h"
#include "discord_rpc.h"
#include <dispatch/dispatch.h>
#include <deadbeef/deadbeef.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

DB_misc_t plugin;
//#define trace(...) { deadbeef->log ( __VA_ARGS__); }
#define trace(...) \
    { deadbeef->log_detailed(&plugin.plugin, 0, __VA_ARGS__); }
#define trace_err(...) \
    { deadbeef->log(__VA_ARGS__); }

#define APPLICATION_ID "424928021309554698"
#define MAX_LEN 256
#define MUSICBRAINZ_ID_LEN 37
#define ARTIST_KEY_COUNT 4
#define ARTWORK_CACHE_SIZE 8

DB_functions_t *deadbeef;
char discord_enabled = 0;
int playback_resume = 0;
int playback_resume_status = 0;

static void
discordInit () {
    DiscordEventHandlers handlers;
    memset(&handlers, 0, sizeof(handlers));
    // handlers are not used in our case
    //handlers.ready = handleDiscordReady;
    //handlers.disconnected = handleDiscordDisconnected;
    //handlers.errored = handleDiscordError;
    //handlers.joinGame = handleDiscordJoin;
    //handlers.spectateGame = handleDiscordSpectate;
    //handlers.joinRequest = handleDiscordJoinRequest;
    Discord_Initialize(APPLICATION_ID, &handlers, 1, NULL);
}

static char *
nowplaying_format_string (char *script) {
    DB_playItem_t *nowplaying = deadbeef->streamer_get_playing_track();
    if (!nowplaying) {
        return NULL;
    }
    ddb_playlist_t *nowplaying_plt = deadbeef->plt_get_curr();
    char *code_script = deadbeef->tf_compile(script);
    ddb_tf_context_t context;
    {
        memset(&context, 0, sizeof(ddb_tf_context_t));
        context._size = sizeof(ddb_tf_context_t);
        context.it = nowplaying;
        context.plt = nowplaying_plt;
        context.iter = PL_MAIN;
    }
    char *out = malloc(MAX_LEN);
    if (out && code_script) {
        *out = 0;
        deadbeef->tf_eval(&context, code_script, out, MAX_LEN);
        trace("nowplaying_format_string: \"%s\"\n", out);
    }
    deadbeef->pl_item_unref(nowplaying);
    if (nowplaying_plt) {
        deadbeef->plt_unref(nowplaying_plt);
    }
    if (code_script) {
        deadbeef->tf_free(code_script);
    }
    return out;
}

static float
nowplaying_length () {
    DB_playItem_t *nowplaying = deadbeef->streamer_get_playing_track();
    if (nowplaying) {
        float item_length = deadbeef->pl_get_item_duration(nowplaying);
        deadbeef->pl_item_unref(nowplaying);
        return item_length;
    }
    return 0.0;
}

static inline bool
is_streaming () {
    DB_playItem_t *nowplaying = deadbeef->streamer_get_playing_track();
    if (nowplaying) {
        deadbeef->pl_lock();
        const char *fname = deadbeef->pl_find_meta(nowplaying, ":URI");
        bool result = !deadbeef->is_local_file(fname);
        deadbeef->pl_item_unref(nowplaying);
        deadbeef->pl_unlock();
        return result;
    }
    return false;
}

#define STATUS_PAUSED 1
#define STATUS_SONGCHANGED 2
#define STATUS_SEEKED 3

typedef struct {
    int playback_status;
    float song_len;
} presence_update_t;

static dispatch_queue_t presence_queue;
dispatch_queue_t sync_queue;

static struct {
    int valid;
    int found;
    char album[MAX_LEN];
    char album_artist[MAX_LEN];
    char release_id[MUSICBRAINZ_ID_LEN];
    char release_group_id[MUSICBRAINZ_ID_LEN];
    char image_url[MAX_LEN];
} artwork_cache[ARTWORK_CACHE_SIZE];
static size_t artwork_cache_next;

static int
is_musicbrainz_id (const char *id) {
    if (strlen(id) != MUSICBRAINZ_ID_LEN - 1 || strspn(id, "0123456789abcdefABCDEF-") != MUSICBRAINZ_ID_LEN - 1) {
        return 0;
    }
    return 1;
}

static void
get_musicbrainz_id (DB_playItem_t *track, const char *key, const char *alt_key,
                    char id[MUSICBRAINZ_ID_LEN]) {
    char value[MAX_LEN];
    id[0] = 0;
    const char *keys[] = {key, alt_key};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        value[0] = 0;
        deadbeef->pl_get_meta(track, keys[i], value, sizeof(value));
        value[sizeof(value) - 1] = 0;
        if (is_musicbrainz_id(value)) {
            memcpy(id, value, MUSICBRAINZ_ID_LEN);
            return;
        }
    }
}

static int
get_cached_artwork (const char *album, const char *artist_tag,
                    char artists[ARTIST_KEY_COUNT][MAX_LEN], const char *release_id,
                    const char *release_group_id, char *image_url) {
    const char *album_artist = artists[1][0] ? artists[1] : artist_tag;
    for (int i = 0; i < ARTWORK_CACHE_SIZE; ++i) {
        if (artwork_cache[i].valid && !strcmp(artwork_cache[i].album, album) &&
            !strcmp(artwork_cache[i].album_artist, album_artist) &&
            !strcmp(artwork_cache[i].release_id, release_id) &&
            !strcmp(artwork_cache[i].release_group_id, release_group_id)) {
            if (artwork_cache[i].found) {
                strcpy(image_url, artwork_cache[i].image_url);
            }
            return artwork_cache[i].found;
        }
    }

    int found = 0;
    if (release_id[0] &&
        fetch_from_coverartarchive("release", release_id, image_url, MAX_LEN) > 0) {
        found = 1;
    }
    if (!found && release_group_id[0] &&
        fetch_from_coverartarchive("release-group", release_group_id, image_url, MAX_LEN) > 0) {
        found = 1;
    }

    for (int i = 0; i < ARTIST_KEY_COUNT; ++i) {
        if (!found && artists[i][0]) {
            const char *lookup_artist_tag = artist_tag[0] ? artist_tag : artists[i];
            int ret = fetch_from_musicbrainz(artists[i], album, lookup_artist_tag, image_url, MAX_LEN);
            if (ret > 0) {
                found = 1;
                break;
            }
        }
    }

    size_t cache_index = artwork_cache_next;
    artwork_cache_next = (artwork_cache_next + 1) % ARTWORK_CACHE_SIZE;
    artwork_cache[cache_index].valid = 0;
    artwork_cache[cache_index].found = found;
    strcpy(artwork_cache[cache_index].album, album);
    strcpy(artwork_cache[cache_index].album_artist, album_artist);
    strcpy(artwork_cache[cache_index].release_id, release_id);
    strcpy(artwork_cache[cache_index].release_group_id, release_group_id);
    if (found) {
        strcpy(artwork_cache[cache_index].image_url, image_url);
    }
    artwork_cache[cache_index].valid = 1;
    return found;
}

static void
updateDiscordPresence (void *context) {
    presence_update_t *update = context;
    int playback_status = update->playback_status;
    float song_len = update->song_len;
    free(update);

    trace("updateDiscordPresence\n");
    // Arguments:
    //     playback_status: as above
    //     song_len: set only if playback_status=STATUS_SONGCHANGED

    // HACK, fix for playback resumption on start
    if (playback_resume && (playback_status == STATUS_SONGCHANGED || playback_status == STATUS_SEEKED)) {
        playback_resume--;
        if (playback_resume_status) {
            playback_status = STATUS_PAUSED;
            if (deadbeef->conf_get_int("discord_presence.hide_on_pause", 1)) {
                Discord_ClearPresence();
                return;
            }
        }
    }

    DB_playItem_t *nowplaying = deadbeef->streamer_get_playing_track();
    if (!nowplaying) {
        return;
    }

    DiscordRichPresence discordPresence;
    memset(&discordPresence, 0, sizeof(discordPresence));

    char script[MAX_LEN];

    // title_text
    char *title_text;
    deadbeef->conf_get_str("discord_presence.title_script", "%title%$if(%ispaused%,' ('paused')')", script, MAX_LEN);
    title_text = nowplaying_format_string(script);
    discordPresence.details = title_text;

    // state_text
    char *state_text;
    deadbeef->conf_get_str("discord_presence.state_script", "%artist%", script, MAX_LEN);
    state_text = nowplaying_format_string(script);
    discordPresence.state = nowplaying_format_string(script);

    // icon_text
    char *icon_text;
    deadbeef->conf_get_str("discord_presence.icon_script", "%album%", script, MAX_LEN);
    icon_text = nowplaying_format_string(script);
    discordPresence.largeImageText = icon_text;

    // HACK: disable timestamp if seeked but paused
    if (playback_status == STATUS_SEEKED) {
        if (deadbeef->get_output() &&
            deadbeef->get_output()->state() != DDB_PLAYBACK_STATE_PLAYING) {
            playback_status = STATUS_PAUSED;
            if (deadbeef->conf_get_int("discord_presence.hide_on_pause", 1)) {
                Discord_ClearPresence();
                free(title_text);
                free(state_text);
                free(icon_text);
                return;
            }
        }
    }

    // time played
    discordPresence.startTimestamp = 0;
    discordPresence.endTimestamp = 0;
    if (playback_status != STATUS_PAUSED && deadbeef->conf_get_int("discord_presence.end_timestamp2", 1) != 2) {
        // startTimestamp
        discordPresence.startTimestamp = time(0);
        if (playback_status != STATUS_SONGCHANGED) {
            discordPresence.startTimestamp -= (int)(nowplaying_length() * deadbeef->playback_get_pos() / 100);
        }

        // endTimestamp (calculate if needed)
        if (deadbeef->conf_get_int("discord_presence.end_timestamp2", 1) && !is_streaming()) {
            discordPresence.instance = 1;
            if (playback_status == STATUS_SONGCHANGED)
                discordPresence.endTimestamp = discordPresence.startTimestamp + (int)song_len;
            else
                discordPresence.endTimestamp = discordPresence.startTimestamp + (int)nowplaying_length();
        }
    }
    discordPresence.startTimestamp *= 1000;
    discordPresence.endTimestamp *= 1000;

    // misc
    discordPresence.largeImageKey = deadbeef->conf_get_int("discord_presence.default_icon", 1) ? "deadbeef" : "default";
    discordPresence.smallImageKey = 0;

    static const char *artist_keys[ARTIST_KEY_COUNT] = {"artist", "album artist", "composer", "performer"};
    char musicbrainz_link[MAX_LEN];
    if (deadbeef->conf_get_int("discord_presence.musicbrainz_cover", 1)) {
        char musicbrainz_album[MAX_LEN];
        *musicbrainz_album = 0;
        deadbeef->pl_get_meta(nowplaying, "album", musicbrainz_album, MAX_LEN);
        musicbrainz_album[MAX_LEN - 1] = 0;

        char musicbrainz_artists[ARTIST_KEY_COUNT][MAX_LEN] = {{0}};
        for (int i = 0; i < ARTIST_KEY_COUNT; ++i) {
            *musicbrainz_artists[i] = 0;
            deadbeef->pl_get_meta(nowplaying, artist_keys[i], musicbrainz_artists[i], MAX_LEN);
            musicbrainz_artists[i][MAX_LEN - 1] = 0;
        }

        char musicbrainz_release_id[MUSICBRAINZ_ID_LEN];
        char musicbrainz_release_group_id[MUSICBRAINZ_ID_LEN];
        get_musicbrainz_id(nowplaying, "MUSICBRAINZ_ALBUMID", "MusicBrainz Album Id",
                           musicbrainz_release_id);
        get_musicbrainz_id(nowplaying, "MUSICBRAINZ_RELEASEGROUPID",
                           "MusicBrainz Release Group Id", musicbrainz_release_group_id);

        if ((musicbrainz_album[0] || musicbrainz_release_id[0] ||
             musicbrainz_release_group_id[0]) &&
            get_cached_artwork(musicbrainz_album, musicbrainz_artists[0],
                               musicbrainz_artists, musicbrainz_release_id,
                               musicbrainz_release_group_id, musicbrainz_link)) {
            discordPresence.largeImageKey = musicbrainz_link;
        }
    }

    if (playback_status == STATUS_PAUSED) {
        if (deadbeef->conf_get_int("discord_presence.paused_icon", 1))
            discordPresence.smallImageKey = "paused_circle";
    }
    //discordPresence.partyId = 0;
    //discordPresence.matchSecret = 0;
    //discordPresence.joinSecret = 0;
    //discordPresence.spectateSecret = 0;
    discordPresence.activityType = DISCORD_ACTIVITY_LISTENING;

    Discord_UpdatePresence(&discordPresence);

    if (title_text)
        free(title_text);
    if (state_text)
        free(state_text);
    if (icon_text)
        free(icon_text);

    deadbeef->pl_item_unref(nowplaying);
}

static void
queue_presence_update (int ps, float slen) {
    if (!presence_queue) {
        return;
    }
    presence_update_t *update = malloc(sizeof(*update));
    if (!update) {
        return;
    }
    update->playback_status = ps;
    update->song_len = slen;
    dispatch_async(presence_queue, ^{
        updateDiscordPresence(update);
    });
}

static int
discord_presence_message (uint32_t id, uintptr_t ctx, uint32_t p1, uint32_t p2) {
    switch (id) {
        case DB_EV_CONFIGCHANGED:
            if (deadbeef->conf_get_int("discord_presence.enable", 1)) {
                if (!discord_enabled) {
                    discordInit();
                    discord_enabled = 1;
                }
            }
            else {
                if (discord_enabled) {
                    Discord_ClearPresence();
                    Discord_Shutdown();
                    discord_enabled = 0;
                }
            }
            break;
        case DB_EV_SONGCHANGED:
            if (discord_enabled) {
                // do not update if track changed to NULL
                if (((ddb_event_trackchange_t *)ctx)->to != 0) {
                    // DB_EV_SONGCHANGED is emited twice (bug? ignoring the first one)
                    // this has been fixed in commit d63a53bf70f09bc8534f6394580221c0af1babeb (2018-05-23)
                    //if ( ((ddb_event_trackchange_t *)ctx)->to != ((ddb_event_trackchange_t *)ctx)->from) {
                    float nextitem_length = deadbeef->pl_get_item_duration(((ddb_event_trackchange_t *)ctx)->to);
                    queue_presence_update(STATUS_SONGCHANGED, nextitem_length);
                    //}
                }
                else {
                    // update: change track if it changed to null as this happens when option "Stop after current track/album" is enabled
                    Discord_ClearPresence();
                }
            }
            break;
        case DB_EV_SEEKED:
            if (discord_enabled) {
                queue_presence_update(STATUS_SEEKED, 0);
            }
            break;
        case DB_EV_PAUSED:
            if (discord_enabled) {
                if (p1 && deadbeef->conf_get_int("discord_presence.hide_on_pause", 1)) {
                    Discord_ClearPresence();
                }
                else {
                    queue_presence_update(p1, 0);
                }
            }
            break;
        case DB_EV_STOP:
            if (discord_enabled) {
                Discord_ClearPresence();
            }
            break;
    }
    return 0;
}

static int
discord_presence_start () {
    sync_queue = dispatch_queue_create("discord_presence_artwork_sync", DISPATCH_QUEUE_SERIAL);
    presence_queue = dispatch_queue_create("discord_presence_updates", DISPATCH_QUEUE_SERIAL);
    int enable = deadbeef->conf_get_int("discord_presence.enable", 1);
    if (enable) {
        discordInit();
        discord_enabled = 1;
    }
    // HACK, determine if resuming track
    {
        int resume = deadbeef->conf_get_int("resume_last_session", 1);
        int plt = deadbeef->conf_get_int("resume.playlist", -1);
        int track = deadbeef->conf_get_int("resume.track", -1);
        float pos = deadbeef->conf_get_float("resume.position", -1);
        int paused = deadbeef->conf_get_int("resume.paused", 0);
        if (resume && plt >= 0 && track >= 0 && pos >= 0) {
            playback_resume = 3;
            playback_resume_status = paused;
        }
    }

    return 0;
}

static int
discord_presence_stop () {
    if (presence_queue) {
        dispatch_sync(presence_queue, ^{});
    }
    if (discord_enabled) {
        Discord_Shutdown();
        discord_enabled = 0;
    }
    if (presence_queue) {
        dispatch_release(presence_queue);
        presence_queue = NULL;
    }
    if (sync_queue) {
        dispatch_release(sync_queue);
        sync_queue = NULL;
    }
    return 0;
}

static const char settings_dlg[] =
    "property \"Enable\" checkbox discord_presence.enable 1;\n"
    "property \"Title format\" entry discord_presence.title_script \"%title%$if(%ispaused%,' ('paused')')\";\n"
    "property \"State format\" entry discord_presence.state_script \"%artist%\";\n"
    "property \"Display time\" select[3] discord_presence.end_timestamp2 1 \"Only elapsed time\" \"Full track time\" \"Don't display time\";\n"
    "property \"Icon text format\" entry discord_presence.icon_script \"%album%\";\n"
    "property \"Show paused icon\" checkbox discord_presence.paused_icon 1;\n"
    "property \"Hide presence on pause\" checkbox discord_presence.hide_on_pause 1;\n"
    "property \"Display cover from MusicBrainz\" checkbox discord_presence.musicbrainz_cover 1;\n"
    "property \"Use default deadbeef icon\" checkbox discord_presence.default_icon 1;\n";

DB_misc_t plugin = {
    .plugin.api_vmajor = 1,
    .plugin.api_vminor = 10,
    .plugin.type = DB_PLUGIN_MISC,
    .plugin.version_major = 1,
    .plugin.version_minor = 8,
    .plugin.id = "discord_presence",
    .plugin.name = "Discord Rich Presence Plugin",
    .plugin.descr = "Discord Rich Presence Plugin shows your current playing track on your Discord status.\n"
                    "It connects with Discord through Discord Rich Presence API, no further authentication is needed.\n"
                    "You can configure displayed information through plugin settings.\n"
                    "For more information about title formatting please visit:\n"
                    "https://github.com/DeaDBeeF-Player/deadbeef/wiki/Title-formatting-2.0",
    .plugin.copyright =
        "Discord Rich Presence Plugin for DeaDBeeF\n"
        "Copyright (C) 2018-2023 Jakub Wasylków <kuba_160@protonmail.com>\n"
        "\n"
        "This software is provided 'as-is', without any express or implied\n"
        "warranty.  In no event will the authors be held liable for any damages\n"
        "arising from the use of this software.\n"
        "\n"
        "Permission is granted to anyone to use this software for any purpose,\n"
        "including commercial applications, and to alter it and redistribute it\n"
        "freely, subject to the following restrictions:\n"
        "\n"
        "1. The origin of this software must not be misrepresented; you must not\n"
        " claim that you wrote the original software. If you use this software\n"
        " in a product, an acknowledgment in the product documentation would be\n"
        " appreciated but is not required.\n"
        "\n"
        "2. Altered source versions must be plainly marked as such, and must not be\n"
        " misrepresented as being the original software.\n"
        "\n"
        "3. This notice may not be removed or altered from any source distribution.\n",
    .plugin.website = "http://github.com/kuba160/ddb_discord_presence",
    .plugin.message = discord_presence_message,
    .plugin.start = discord_presence_start,
    .plugin.stop = discord_presence_stop,
    .plugin.configdialog = settings_dlg,
};

DB_plugin_t *
discord_presence_load (DB_functions_t *ddb) {
    deadbeef = ddb;
    return DB_PLUGIN(&plugin);
}
