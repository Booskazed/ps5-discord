// ps5-discord - What the screens show: one immutable snapshot of the account.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Filled from the core's control API on the console (/api/chat, /api/events,
// /api/messages) and from discord/sample.cpp in host snapshots. Screens only
// read it; changes arrive as a new snapshot.

#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "discord/health.hpp"

namespace discord
{

inline float mic_display_level(float raw, int mic_gain)
{
    return std::clamp(raw * static_cast<float>(mic_gain) / 5.0f, 0.0f, 1.0f);
}

enum class Presence : std::uint8_t
{
    online,
    idle,
    dnd,
    offline,
};

// Placeholder artwork shipped with the app: Discord gives voice rooms no art
// and many users and servers no image, so each gets a themed scene by index.
using ArtIndex = int;

struct User
{
    std::string id;
    std::string name; // display name
    std::string avatar_url; // empty: themed placeholder with the initial
    ArtIndex art = 0;
    Presence presence = Presence::offline;
    std::string activity;   // "Playing a game", empty when none
    std::string voice_room; // room name when in voice, else empty
    bool speaking = false;
    bool muted = false;
    bool is_friend = false; // on the friends list (others are kept so names and faces resolve)
};

struct Room // a voice channel
{
    std::string id;
    std::string guild_id;
    std::string guild_name;
    std::string name;
    ArtIndex art = 0;
    std::vector<std::string> member_ids; // first few, for avatar stacks
    int member_count = 0;
};

enum class ChannelKind : std::uint8_t
{
    text,
    announcement,
    voice,
};

struct Channel
{
    std::string id;
    std::string name;
    ChannelKind kind = ChannelKind::text;
    std::string topic;
    int unread = 0;          // mentions of you, shown as a count
    bool has_unread = false; // newer messages than you have read, shown as a dot
    bool mentioned = false;
    bool can_send = true; // false: read-only for this account (announcements, rules)
    std::string category; // the category it sits under, empty at the top
    std::int64_t last_ms = 0; // when its newest message was sent
};

// A sticker sent in a message. format: 1 PNG, 2 APNG, 3 Lottie, 4 GIF.
struct Sticker
{
    std::string id;
    std::string name;
    int format = 1;
    bool available = true; // a server's: false when it lost the boost level it needs
};

struct StickerPack // one of Discord's own (GET /sticker-packs)
{
    std::string id;
    std::string name;
    std::vector<Sticker> stickers;
};

// Where its picture comes from: Lottie as JSON (drawn by ThorVG), GIF animated, the
// rest as a still from the media proxy.
inline std::string sticker_url(const Sticker &s)
{
    if (s.format == 3)
        return "https://cdn.discordapp.com/stickers/" + s.id + ".json";
    return "https://media.discordapp.net/stickers/" + s.id + (s.format == 4 ? ".gif" : ".png") + "?size=160";
}
inline constexpr int kStickerPixels = 128; // how large a Lottie sticker is rendered (drawn at 160)

// A server's own emoji, for the picker. Without Nitro only the server's own (and none
// animated) can be sent there.
struct GuildEmoji
{
    std::string id;
    std::string name;
    bool animated = false;
    bool available = true; // false: the server lost the boost level it needs
};

struct Guild
{
    std::string id;
    std::string name;
    std::string icon_url;
    std::string banner_url; // the server's banner or invite splash, when it has one
    ArtIndex art = 0;
    std::vector<Channel> channels;
    std::vector<Room> rooms;
    int online = 0;
    int members = 0;
    int unread = 0;
    std::vector<GuildEmoji> emojis;
    std::vector<Sticker> stickers;
};

struct Conversation // a row in Recent conversations
{
    std::string channel_id;
    std::string guild_id; // empty for a DM
    std::string title;    // "#general" or the person's name
    std::string preview;  // "Mira: lobby up at 9"
    std::string user_id;  // the DM's other person, for the avatar
    std::int64_t time_ms = 0;
    int unread = 0;
    bool mention = false;
    int type = 0; // 1 = DM, 3 = group DM
    std::vector<std::string> recipient_ids = {}; // other people, in stable avatar order
};

struct Attachment
{
    std::string name; // "screenshot.png"
    std::string url;  // a small preview through the media proxy; empty in samples
    std::string full_url; // a screen-sized copy, for viewing it full screen
    std::string size_text; // "1.8 MB"
    bool image = false;
    ArtIndex art = 0; // stand-in thumbnail while the image loads (and in samples)
};


struct Reaction
{
    std::string emoji; // the Unicode emoji, or ":name:" for a server's own
    std::string emoji_id; // a server emoji's id, empty for Unicode
    int count = 0;
    bool me = false; // this account reacted
};

// An emoji in a message's text, a server's (id) or a Unicode one (no id, name is the
// emoji itself). The text holds kEmojiMark (an em space, about an emoji wide) where each
// one goes, in order.
// ponytail: an em space someone typed reads as an emoji slot; nobody types one.
inline constexpr const char *kEmojiMark = "\xE2\x80\x83";
struct Emoji
{
    std::string id;
    std::string name;
};

struct Message
{
    std::string id;
    std::string channel_id;
    std::string author_id;
    std::string author_name; // as sent, for authors not in the friends list
    std::string author_avatar_url; // likewise: their picture, or Discord's default
    std::string content;
    std::string raw; // as Discord has it, with links, mentions and formatting: what an edit starts from
    const char *notice = nullptr; // content is this text of ours, translated, with
    std::string notice_with;      // this in it
    std::int64_t time_ms = 0;
    bool mentions_me = false;
    bool edited = false;
    bool pending = false; // sent from this console, not yet echoed by the gateway
    bool failed = false;  // Discord refused it (shown as not sent)
    std::string nonce;    // pending messages: what the echo will carry
    std::string reply_author; // the message this one answers, when it is a reply
    std::string reply_text;
    std::vector<Attachment> attachments;
    std::vector<Reaction> reactions;
    std::vector<Emoji> emojis; // server emoji in content, in order
    std::vector<Sticker> stickers;
};

struct Mention
{
    std::string message_id;
    std::string channel_id;
    std::string author_id;
    std::string context; // "@you in #game-night · Night Shift"
    std::int64_t time_ms = 0;
    bool unread = true;
    User author; // as the message carried it, for authors outside the friends list
    Message message = {}; // all of it: pictures, emoji, what it answers
};

// The text with each server emoji as :name: (previews, toasts), or as Discord's
// <:name:id> markup (raw: to edit the message); Unicode emoji as themselves.
inline std::string plain_text(const Message &m, bool raw = false)
{
    std::string out = m.content;
    std::size_t at = 0;
    for (const Emoji &e : m.emojis)
    {
        at = out.find(kEmojiMark, at);
        if (at == std::string::npos)
            break;
        const std::string shown = e.id.empty() ? e.name // a Unicode emoji is itself
                                  : raw        ? "<:" + e.name + ":" + e.id + ">"
                                               : ":" + e.name + ":";
        out.replace(at, 3, shown);
        at += shown.size();
    }
    return out;
}

// The core's voice state (GET /api/voice).
enum class VoiceState : std::uint8_t
{
    idle,
    joining,
    connecting,
    securing,
    connected,
    error,
};

// The account's own voice connection: state and self mute from /api/voice,
// names and member count worked out from the chat tree.
// A console user and their Remote Play pairing for Go Live.
struct RemotePlayUser
{
    std::string id; // the console's user id, hex
    std::string name;
    bool account = false;   // has a PSN account id (Remote Play needs one)
    bool paired = false;
    bool on_screen = false; // the user signed in on screen
    std::string console;    // the paired console's name
    std::int64_t since = 0; // when it was paired, unix seconds
    bool dummy = false;     // managed dcord-live-dummy local user
};

struct RemotePlayDummy
{
    bool exists = false;
    bool activated = false; // has a non-zero NP account id
    bool paired = false;
    bool in_use = false;    // selected for Remote Play or currently live
    bool active = false;    // dummy Remote Play session is live right now
    std::string id;         // hex console uid, empty if missing
    bool restart_needed = false;
    bool in_front = false;  // the dummy is the user on screen
    bool loaded = false;    // the core reported dummy status, even if the user is missing
    std::string remote_play = {}; // "on", "off", or empty if unknown
};

enum class Activation
{
    idle,
    running,        // queued or activating
    restore_failed, // the previous settings could not be restored
    failed,         // activation failed, previous settings restored
    error,          // other refusal or transport failure
};

struct AudioRoute
{
    int choice = 0;
    std::string effective = "app";
    bool fallback = false;
};

struct UsbAudioDevice
{
    int vid = 0, pid = 0;
    std::string name;
    bool play = false, record = false, ps5 = false, active = false;
    std::string reason;
    bool active_out = false, active_in = false;
};

struct Voice
{
    VoiceState state = VoiceState::idle;
    std::string channel_id;   // the room or DM call we are in; empty when idle
    std::string guild_id;     // empty for a DM call
    std::string room_name;    // "Raid Night", or the other person's name in a DM call
    std::string guild_name;
    int member_count = 0;
    bool muted = false;
    bool system_mute = false;
    bool deafened = false;
    int ping_ms = 0;           // voice gateway heartbeat, 0 when unknown
    bool secure = false;       // the DAVE session is up
    std::int64_t since_ms = 0; // when it became connected (epoch ms), 0 otherwise
    std::string error;         // a sentence, when state is error
    std::set<std::string> speaking; // user ids heard lately, us included while we send
    float mic_level = 0.0f;    // our own mic, 0..1 (the console's meter; host: sample)
    std::string controller;       // the USB controller as the call's audio: "off", "on", "missing"
    bool output_tv = true;        // legacy TV/controller route flag; saved pick is in prefs
    std::string echo_removal_state;  // the same
    std::string noise_removal_state; // on, paused, off (gave up for this call), empty: not working now
    std::string effective_owner = "app"; // app, bluetooth, usb_headset, controller, remote_play
    bool controller_available = false; // USB cable or active controller PCM path
    AudioRoute speaker, microphone;
    std::vector<UsbAudioDevice> usb_devices;
    struct Watch // somebody else's Go Live, asked for last
    {
        std::string state = "off"; // "off", "starting", "live", "error"
        std::string user, error;   // whose, and why it stopped
    } watch, watch_cameras[2];    // and people's cameras, in the core's order
    bool cameras = false;         // the core can show friends' cameras
    std::string broadcast;        // Go Live: "off", "starting", "live", "error"
    std::string broadcast_error;  // why it stopped, when it did
    std::string replug;           // before Go Live: "ok", "replug" or "unknown" (bc_controller)
    std::string encoder;          // encoder check display state; empty means not tested
    std::string encoder_h265;     // firmware-scoped H.265 proof or last attempt
    bool encoder_present = false; // older cores omit encoder diagnostics
    bool encoder_failed = false;  // retained result while a manual retest runs
    std::string backend;          // how Go Live runs (or would): "wireless" or "remote_play"
    bool paired = false;          // Go Live's Remote Play pairing with the console exists
    std::string pair_state;       // "idle", "pairing", "paired", "need_pin", "error"
    std::string pair_error;
    std::string pair_console;     // the paired console's name, the console user, and when (unix s)
    std::string pair_user;
    std::int64_t pair_since = 0;
    std::vector<RemotePlayUser> rp_users;
    std::string rp_use; // the user Go Live runs as, "" when nobody is paired
    std::string broadcast_notice; // prompt while a dummy Remote Play session is live
    RemotePlayDummy rp_dummy;

    bool active() const
    {
        return state != VoiceState::idle;
    }
    bool dm() const // a DM call: no guild
    {
        return active() && guild_id.empty();
    }
};

// Local playback, independent of the other person's own microphone.
struct PersonAudio
{
    int volume = 100;
    bool muted = false;
};

// Someone in a voice channel (or a DM call).
struct VoiceSeat
{
    std::string user_id;
    bool muted = false;
    bool deafened = false;
    bool speaking = false; // the core heard them in the last ~300 ms (Voice::speaking)
    bool streaming = false; // Go Live on
    bool camera = false;
};

// A stream or camera of somebody in the call that the user chose to see (watching.hpp fills them).
struct WatchPicture
{
    enum class State
    {
        opening,
        playing,
        ended, // by them, or it cannot be shown (error); stays a moment, so that nobody wonders
    };
    std::string user_id;
    bool camera = false;
    State state = State::opening;
    std::uint32_t texture = 0; // none until the first picture
    float aspect = 16.0f / 9.0f;
    bool heard = false; // one at a time
    int volume = 60;    // 0..200 percent, apart from the person's voice
    std::string error = {}; // why it ended, a sentence; empty: they stopped
};

// A DM call going on, or ringing (the chat tree's "calls").
struct Call
{
    std::string channel_id; // the DM
    std::string peer_id;    // the other person in the DM, empty if unknown
    std::vector<std::string> ringing; // user ids the call still rings
    std::int64_t time_ms = 0; // from the call message
};

enum class Connection : std::uint8_t
{
    starting,
    signing_in, // QR on screen
    connecting,
    ready,
    reconnecting,
};

// A live message worth a banner, as the core judged it (Discord's mutes and levels,
// then Prefs): a DM, a mention, or a server message.
struct Notice
{
    std::uint64_t seq = 0; // grows with each notice; 0 = none yet
    std::string guild_id;  // empty for a DM
    std::string channel_id;
    std::string title;     // who wrote: "Abhi2nd"
    std::string place;     // "Raid Night · #general"; empty for a DM
    std::string text;
    User author;
    int kind = 0;          // 1 a server message, 2 a mention of you, 3 a DM
    bool for_me = false;   // a DM or a mention of you
    bool quiet = false;    // in the quiet hours: no sound
};

// The Bluetooth headset on a USB adapter (/api/voice "bt"; src/headset.h).
struct Bluetooth
{
    struct Device
    {
        std::string addr, name;
        bool paired = false;
    };
    bool enabled = false; // Settings' switch
    bool on = false;      // the adapter runs
    std::string state;    // off idle scanning connecting connected; "" = no Bluetooth in this core
    std::string message;  // for the user when it starts with a capital
    std::string adapter;
    std::string name, addr; // the connected headset, empty when none
    std::string route;      // airpods (its own mic), a2dp, hands-free
    std::string mic;        // off on failed mSBC CVSD
    bool airpods = false;   // Apple's mic stream: Call mode's High quality
    int delay_ms = -1;      // what the headset says it adds, -1 when it does not say
    std::vector<Device> devices; // paired first, then found by the last search
    std::string connecting_addr; // optional known target (host fixtures); live requests track it in Settings
};

// The settings kept by the core (its /api/voice "prefs"), so they outlast the app.
struct Prefs
{
    int user = -1; // the console user they belong to; -1 between two users, -2 from a core that does not say
    int stream_volume = 60; // 0..200 percent: the sound of a stream we watch
    int golive_quality = 0; // 0 720p30, 1 720p60, 2 1080p30, 3 1080p60
    int golive_method = 0; // 0 automatic (default), 1 prefer Remote Play
    int golive_h265 = 0; // experimental SDR HEVC, requires encoder proof
    int golive_rp_hevc = 1; // Remote Play HEVC, on by default
    int golive_bitrate = 0; // 0 recommended for the quality, n: n + 1 Mbit/s
    int mic_gain = 5;       // 0..10, 5 = as captured
    int mic_sensitivity = 5; // 0..10, higher picks up quieter speech
    int call_volume = 5;    // 0..10, the voices heard: 5 = as received
    int headset_volume = 10; // 0 = mute; 1..10 = (step - 10) * 4 dB
    bool voice_chat_audio = false; // TV / Controller voices play as PS5 chat audio
    int call_game_audio = 1; // 0 off, 1 lowered while people talk, 2 full (Bluetooth)
    int call_big_picture = 0; // several pictures in a call: streams first, who is talking, by hand
    bool controller_audio = false; // Automatically use USB controller mic/speaker in calls.
    bool echo_removal = false;      // takes the call's sound out of the microphone
    bool has_echo_removal = false;  // an older core refuses the setting
    bool noise_removal = false;     // takes noise out of the microphone
    bool has_noise_removal = false; // an older core refuses the setting
    bool cleaning_notice = true;    // this user has been told that the microphone is cleaned
    bool mute_tv = true;   // TV silent while a Bluetooth or USB-audio headset has the game sound
    int speaker = 0, microphone = 0; // Automatic, TV / Controller, USB controller, Bluetooth, USB audio
    int usb_headset = 0; // Automatic, Always, Manual, Off
    int usb_headset_vid = 0, usb_headset_pid = 0; // Settings Manual device
    int usb_out_vid = 0, usb_out_pid = 0, usb_in_vid = 0, usb_in_pid = 0;
    bool notify_dm = true;
    int notify_server = 1;     // 0 off, 1 as set in Discord, 2 every message
    bool notify_system = true; // PS5 alerts while the app is not on screen
    bool notify_live = false;  // ... also while Go Live is on
    int quiet_hours = 0;       // 0 off, else a preset (screens/settings.cpp kQuiet)
    bool share_game = true;    // Discord shows the game in front on this console
    int game_cover_source = 0; // asked first for its cover: 0 Discord, 1 the patch sites
    bool has_game_cover_source = false; // an older core refuses the setting
    bool bt_handsfree = false; // the headset's hands-free link for calls, even on AirPods
    bool overlay = true;      // the in-game overlay (overlay/, in the system UI)
    int overlay_glance = 1;    // its talking card: 0 off, 1 while someone talks, 2 always
    int overlay_pos = 0;       // legacy position, retained for older overlays
    int overlay_pill_corner = 1; // the live badge: 0 top middle, 1 bottom middle
    int overlay_card_corner = 1; // the speaker card: the corners, the middle of the left, right, top, bottom
    bool overlay_menu = true;  // the menu the overlay button opens; the rest of the overlay stays
    bool has_overlay_menu = true; // false: an older core, which refuses the setting
    int overlay_open = 0;      // 0 hold Options, 1 custom buttons
    int overlay_combo = 0;     // ShellUI GamePadButtons mask
    int overlay_hold = 3;      // opening gesture: 0.3 s + this many tenths
    bool overlay_load_on_start = true; // not loaded when Discord starts: reload the home screen by itself
    bool control_center = true; // the menu in the PS5's Control Center
    int overlay_card_style = 0;   // Full, Compact, Avatar only
    int overlay_card_opacity = 0; // 100%, 75%, 50%, 25%, None
    int theme = 0; // src/themes.h id
    bool has_theme = true;        // false: an older core, which refuses the setting
    int app_settings = 0; // app_settings.hpp, only as the core has saved it; 0 none yet
    bool has_app_settings = false; // false: an older core, which refuses the setting
    int language = 0;             // src/languages.h: 0 follows the console
    bool has_language = true;     // false: an older core, which refuses the setting

    void set(const std::string &key, int value) // a set_pref request, applied here
    {
        if (key == "stream_volume")
            stream_volume = value;
        else if (key == "golive_quality")
            golive_quality = value;
        else if (key == "golive_method")
            golive_method = value;
        else if (key == "golive_h265")
            golive_h265 = value;
        else if (key == "golive_rp_hevc")
            golive_rp_hevc = value;
        else if (key == "golive_bitrate")
            golive_bitrate = value;
        else if (key == "mic_gain")
            mic_gain = value;
        else if (key == "mic_sensitivity")
            mic_sensitivity = value;
        else if (key == "call_volume")
            call_volume = value;
        else if (key == "headset_volume")
            headset_volume = value;
        else if (key == "voice_chat_audio")
            voice_chat_audio = value != 0;
        else if (key == "call_game_audio")
            call_game_audio = value;
        else if (key == "call_big_picture")
            call_big_picture = value;
        else if (key == "controller_audio")
            controller_audio = value != 0;
        else if (key == "echo_removal")
            echo_removal = value != 0;
        else if (key == "noise_removal")
            noise_removal = value != 0;
        else if (key == "cleaning_notice")
            cleaning_notice = value != 0;
        else if (key == "mute_tv")
            mute_tv = value != 0;
        else if (key == "speaker")
            speaker = value;
        else if (key == "microphone")
            microphone = value;
        else if (key == "usb_headset")
            usb_headset = value;
        else if (key == "usb_headset_vid")
            usb_headset_vid = value;
        else if (key == "usb_out_vid")
            usb_out_vid = value;
        else if (key == "usb_out_pid")
            usb_out_pid = value;
        else if (key == "usb_in_vid")
            usb_in_vid = value;
        else if (key == "usb_in_pid")
            usb_in_pid = value;
        else if (key == "usb_headset_pid")
            usb_headset_pid = value;
        else if (key == "notify_dm")
            notify_dm = value != 0;
        else if (key == "notify_server")
            notify_server = value;
        else if (key == "notify_system")
            notify_system = value != 0;
        else if (key == "notify_live")
            notify_live = value != 0;
        else if (key == "quiet_hours")
            quiet_hours = value;
        else if (key == "share_game")
            share_game = value != 0;
        else if (key == "game_cover_source")
            game_cover_source = value;
        else if (key == "bt_handsfree")
            bt_handsfree = value != 0;
        else if (key == "overlay")
            overlay = value != 0;
        else if (key == "overlay_glance")
            overlay_glance = value;
        else if (key == "overlay_pill_corner")
            overlay_pill_corner = value;
        else if (key == "overlay_card_corner")
            overlay_card_corner = value;
        else if (key == "overlay_pos")
            overlay_pos = value;
        else if (key == "overlay_menu")
            overlay_menu = value != 0;
        else if (key == "overlay_open")
            overlay_open = value;
        else if (key == "overlay_combo")
            overlay_combo = value;
        else if (key == "overlay_hold")
            overlay_hold = value;
        else if (key == "overlay_load_on_start")
            overlay_load_on_start = value != 0;
        else if (key == "control_center")
            control_center = value != 0;
        else if (key == "overlay_card_style")
            overlay_card_style = value;
        else if (key == "overlay_card_opacity")
            overlay_card_opacity = value;
        else if (key == "theme")
            theme = value;
        else if (key == "language")
            language = value;
    }
};

// The core's self-update (/api/state "update"); state "" = an older core, no update UI.
struct Update
{
    std::string state; // none checking available downloading unpacking ready applying restoring failed
    std::string version, installed, notes, error;
    std::string check_error; // why the last check found nothing
    std::string previous;    // the version Settings can go back to
    std::int64_t done = 0, total = 0; // bytes
    bool operator==(const Update &) const = default;
};

enum class AudioOutputStartup : std::uint8_t
{
    unknown,
    started,
    failed,
};

inline constexpr std::size_t kLiveMessages = 50; // a server's, in Snapshot::live and on its page

struct Snapshot
{
    std::vector<WatchPicture> watching; // in the order they were opened
    int watch_limit = 0;                // how many at once; 0: this core cannot show any, so nothing offers it
    int watch_each[2] = {0, 0};         // how many streams, and how many cameras; 0: only the limit counts
    unsigned account = 0; // client generation, changes whenever account data is reset
    std::int32_t console_user = -1; // core's effective console owner; never the managed dummy
    std::uint32_t console_generation = 0;
    Connection connection = Connection::starting;
    Health health;
    AudioOutputStartup audio_output_startup = AudioOutputStartup::unknown;
    bool in_background = false; // the PS5 home screen is in front; not its menus, keyboard or our overlay
    unsigned mic_input_failures = 0; // consecutive local capture failures, not core route failures
    std::string core_error; // known launcher, core API or app-key failure; empty during normal progress
    bool session_unsaved = false;
    bool reinstall_needed = false; // registered title differs from the installed package
    std::string status_message; // why we are starting or reconnecting, for the user
    std::string waiting_title;  // the waiting card's title when it is not the connection's
    // While signing in: the core's login QR, row-major '1' = dark module.
    std::string login_qr;
    int login_qr_size = 0;
    bool login_scanned = false; // waiting for approval on the phone
    bool login_key_problem = false;
    bool login_link = false;       // browser login, or nothing picked yet
    bool login_theirs = false;     // the core waits for the sign-in the PS5's browser itself has
    bool login_returning = false;  // the app was closed for Dcord's own browser and is back in the same sign-in
    bool login_link_ready = false; // and the core waits: a browser may open
    bool login_confirm = false; // the core asks if login_name's account is the right one
    std::string login_name;
    std::string login_captcha;  // the address of Discord's captcha page, also in the QR; empty: none asked
    bool login_refused = false; // Discord refused; the core waits for "New QR" or the browser login
    bool login_browser = false; // browser login/import attempt is active
    std::string login_note;     // why the last sign-in failed, from the core
    std::int64_t now_ms = 0; // for "12m ago"
    int reconnect_attempt = 0;  // the core's tries since the session dropped; 0 while it is up
    int utc_offset_minutes = 0; // the console's time zone, for clock times
    User me;
    std::vector<User> friends; // everyone the Home rows can show
    std::vector<Room> live_rooms;
    std::vector<Conversation> recent;
    std::vector<Guild> guilds;
    std::vector<Mention> mentions;
    // Loaded history by channel id, oldest first (DM channels included). Shared,
    // copy on write: handing the UI a snapshot copies pointers, not every message.
    std::map<std::string, std::shared_ptr<std::vector<Message>>> messages;
    // The newest messages (kLiveMessages) of each server from channels not in messages, by server id,
    // oldest first: only what came in while the app ran. Shared like messages.
    std::map<std::string, std::shared_ptr<std::vector<Message>>> live;
    std::set<std::string> no_access; // channels Discord refused to read (403)
    std::set<std::string> load_failed; // history that did not load (network, core); retried on open
    std::set<std::string> history_start; // channels loaded back to their first message
    std::map<std::string, unsigned> loads; // how often a channel's newest page came, or did not load
    std::map<std::string, std::string> dm_by_user; // one-to-one DM channel by the other person's id
    bool nitro = false;          // the account has Nitro: any server's emoji, animated too
    std::vector<StickerPack> sticker_packs; // Discord's own, once asked for
    std::vector<Notice> notices; // the latest few, oldest first
    std::string sign_out_error;  // the last sign out failed, and why
    Prefs prefs;
    // Who is in front: "new", "upgrade", or "" (seen it all, or an older core). Only once prefs_loaded.
    std::string welcome;
    int welcome_user = -1;      // the console user these two are about
    bool welcome_check = false; // this version's system check is still to be shown
    bool prefs_loaded = false; // the core has read this user's settings; until then prefs are defaults
    Update update;
    Voice voice;
    Activation activation = Activation::idle;
    std::string activation_error = {};
    bool remoteplay_enabling = false;
    Bluetooth bt;
    struct BtConnectReply
    {
        std::uint64_t seq = 0;
        std::string addr;
        bool accepted = false;
        std::uint64_t voice_seq = 0;
    } bt_connect;
    std::uint64_t voice_seq = 0;
    std::map<std::string, PersonAudio> people; // saved overrides by Discord user id
    std::uint64_t person_reply = 0;  // last completed voice_person, including failures
    std::uint64_t person_failed = 0; // keep failures visible across later replies
    std::string person_failed_id;
    bool overlay_relay = false;
    struct RelayPick
    {
        std::uint64_t seq = 0;
        std::string dir, result; // output/input; pending/ok/failed; empty before first pick
    } overlay_pick;
    std::uint64_t relay_pick_reply = 0;
    std::uint64_t watch_refusals = 0; // counts up when a stream or camera was not opened
    std::string watch_refused;        // why the last one was not
    std::string relay_pick_error; // request could not reach the core
    std::string overlay_state; // off starting running stopped reloading outdated; "" = an older core
    std::map<std::string, std::vector<VoiceSeat>> seats; // by channel id: rooms and DM calls
    std::vector<Call> calls;
    int friends_online = 0;
    int unread_total = 0;
    int mention_count = 0; // unread mentions
};

// Recent keeps every group DM, including those beyond the ordinary eight.
inline const Conversation *find_group(const Snapshot &s, const std::string &channel)
{
    for (const Conversation &c : s.recent)
        if (c.type == 3 && c.channel_id == channel)
            return &c;
    return nullptr;
}

inline const Call *call_in(const Snapshot &s, const std::string &channel)
{
    for (const Call &call : s.calls)
        if (call.channel_id == channel)
            return &call;
    return nullptr;
}

const User *find_user(const Snapshot &snapshot, const std::string &id);
// A list to change (Snapshot::messages, Snapshot::live): a fresh copy, so snapshots already handed out stay as they were.
inline std::vector<Message> &edit_list(std::shared_ptr<std::vector<Message>> &slot)
{
    slot = slot ? std::make_shared<std::vector<Message>>(*slot) : std::make_shared<std::vector<Message>>();
    return *slot;
}
inline std::vector<Message> &edit_messages(Snapshot &s, const std::string &channel_id) // a channel's loaded history
{
    return edit_list(s.messages[channel_id]);
}
const Guild *find_guild(const Snapshot &snapshot, const std::string &id);
// The DM call that rings us (we are in the ring's list), or nullptr.
const Call *ringing_call(const Snapshot &snapshot);

} // namespace discord
