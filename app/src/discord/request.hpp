// ps5-discord - What screens ask the client to do. The app passes these on to
// the core client (console) or applies them to the sample account (host).
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>

namespace discord
{

struct Request
{
    enum class Kind
    {
        browser_login, // take over the sign-in the PS5's browser itself has
        browser_cancel,
        link_login, // back from the QR code to browser login
        link_browser, // open the browser, which brings the answer back
        captcha_browser, // Discord's captcha page in the PS5's browser, when it cannot open over the app
        qr_login,   // sign in with the phone's Discord app
        login_keep, // login_confirm: yes, this account (content: its name)
        login_other,
        qr_restart,
        open_channel, // load history and subscribe to the guild
        load_older,   // the next page of history above what is loaded
        send,         // post content to channel_id, or a sticker (sticker_id) on its own
        react,        // add (or remove) emoji to message_id in channel_id: Unicode, or a server's name:id
        open_dm,      // find or create the DM with user_id (Snapshot::dm_by_user)
        prefetch,     // load history ahead of an open, without marking it read
        mark_read,    // message_id, the newest of channel_id, is on screen ("": it is not): read it
        edit,         // replace message_id's content (the account's own message)
        remove,       // delete message_id (the account's own message)
        load_sticker_packs, // Discord's own sticker packs, for the picker (Snapshot::sticker_packs)
        remoteplay_activate, // activate the managed local user (no arguments)
        remoteplay_enable, // turn on Remote Play for the activated user after restart
        remoteplay_pair, // pair Go Live's Remote Play for console user user_id ("" on screen): content = the PIN or ""
        remoteplay_unpair, // forget user_id's pairing
        remoteplay_use, // Go Live runs as console user user_id
        relay_pick, // enable in-game voice: content = output or input; core commits the preference
        overlay_reload, // restart the system UI and load the in-game overlay again
        bt, // the headset: content = power (on), scan, connect or forget (user_id = the address), disconnect
        voice_join,   // join a server voice channel: guild_id, channel_id
        voice_call,   // join or start a DM call: channel_id, join_only
        voice_answer, // join a DM's call that rings us: channel_id
        voice_decline,// stop ringing us in channel_id
        voice_leave,  // leave whatever we are in
        voice_dismiss,// forget a failed join or call that has been told; a call or join under way goes on
        voice_set,    // self mute and deafen: content = the one to change ("mute" or "deaf"), its value there
        voice_person, // local playback: user_id, value (0..200 percent), mute
        voice_output, // the call's audio while the app is on screen: tv, or the USB controller
        voice_broadcast, // Go Live on or off: on
        watch_open,      // show user_id's picture: content = "stream" or "camera"
        watch_close,     // and stop: as watch_open
        watch_listen,    // hear user_id's stream, and no other: on
        watch_volume,    // user_id's stream: value (0..200 percent)
        welcome_seen, // user_id: the console user; value: 1 the welcome or "What's new", 2 this version's system check
        set_pref,     // a console-side setting (Prefs): content = its key, value
        sign_out,     // end the session with Discord and forget it on the console
        quit,         // stop the core (no alerts or calls) and close the app
        recheck_health, // rerun system checks; console-side, independent of account
        reconnect,    // Retry now: the core ends its wait before the next attempt
        update_check, // ask the core to look for a new version: on = from Settings (force)
        update_start, // download and unpack the offered version
        update_apply, // swap the files in; the core answers 200 and the app closes itself
        update_restore, // the previous version back: as update_apply
    };
    Kind kind = Kind::open_channel;
    unsigned account = 0; // generation of the screen snapshot that created this request
    std::string me; // whose it is, "" when that was not known: submit() fills it in
    std::string guild_id; // empty for a DM
    std::string channel_id;
    std::string content;
    std::string reply_to; // message id this answers, or empty
    std::string message_id;
    std::string emoji;    // a Unicode emoji, for react
    std::string user_id;  // open_dm, voice_person, voice_watch
    std::string nonce;    // set by the client for send: matches the gateway's echo
    bool mute = false;    // voice_set, voice_person
    bool deaf = false;    // voice_set
    bool tv = false;      // voice_output
    bool on = false;      // voice_broadcast, voice_watch
    bool remove = false;  // react: take this account's reaction off
    std::string sticker_id;   // send: a sticker instead of text
    std::string sticker_name;
    int sticker_format = 1;
    int value = 0;        // set_pref, voice_person
    std::uint64_t person_seq = 0; // voice_person: match the press to its reply
    bool join_only = false; // voice_call from Live rooms must never start a call
};

} // namespace discord
