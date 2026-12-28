// ps5-discord - The app, hosted by the kit's shell as its only design.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Owns the screen stack and routes input to the visible screen. Its tour()
// walks every screen so `make host-snapshots` photographs the whole app for
// comparison with the design framework's comps.

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "app/concept.hpp"
#include "discord/audio_health.hpp"
#include "discord/golive_health.hpp"
#include "screens/app_settings.hpp"
#include "screens/draw.hpp"
#include "screens/chat.hpp"
#include "screens/home.hpp"
#include "screens/server.hpp"
#include "screens/signin.hpp"
#include "screens/system_check.hpp"
#include "screens/golive_setup.hpp"
#include "screens/style.hpp"
#include "screens/settings.hpp"
#include "screens/theme_preview.hpp"
#include "screens/update.hpp"
#include "screens/voice.hpp"
#include "screens/welcome.hpp"
#include "ui/components/toast.hpp"
#include "core/i18n.hpp"

namespace screens
{

namespace
{
constexpr float kCardWaitSeconds = 10.0f; // for the app's settings to be with the core
constexpr const char *kReinstallTitle = TN("One more step to finish the update");
constexpr const char *kReinstallBody =
    TN("The app's name has changed. To fully migrate everything, the PS5 needs to add the app again:\n"
    "1. Press OK. The app closes.\n"
    "2. On the home screen, highlight the app, press Options, then Delete.\n"
    "3. ShadowMount adds it back with the new name. Your sign-in and settings are kept.\n"
    "If it doesn't come back, run ShadowMount again.");

using hui::Action;
using hui::Direction;
using hui::action_bit;
namespace app = hui::app;

constexpr const char *kTechniques[] = {
    "TV Media Rows: rows you glide through, one coral focus",
    "Springs for focus and scrolling",
};

app::ConceptInfo kInfo{ // accent follows the theme (wear_theme)
    "Dcord",
    "Dcord",
    "Dcord on the TV",
    "src/screens/app.cpp",
    hui::audio::SoundSet::glass,
    style::kAccent,
    kTechniques,
};

// Screen names in captures follow the framework's frame numbers.
constexpr app::TourStep kTour[] = {
    {0.9f, 0, Direction::none, "home"},
    // Settings (frame 11): each section first previews its rows beside the full
    // section list, then shows the icon rail and focused row's help. Captures
    // happen before a TourStep's input, so keep capture steps input-free.
    {0.4f, action_bit(Action::menu)},
    {0.8f, 0, Direction::none, "settings"},
    {0.6f, 0, Direction::none, "settings-account"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-account-help"},
    {0.4f, 0, Direction::down}, // Sign out, after the focusable Account row.
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "settings-signout"},
    {0.4f, action_bit(Action::back)}, // dismiss confirmation
    {0.4f, action_bit(Action::back)}, // return to sections

    {0.4f, 0, Direction::down}, // Voice
    {0.6f, 0, Direction::none, "settings-voice"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-voice-help"},
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // Headsets
    {0.6f, 0, Direction::none, "settings-headsets"},
    {0.4f, 0, Direction::right},
    {0.4f, 0, Direction::down}, // Bluetooth: show the adapter/status line.
    {0.6f, 0, Direction::none, "settings-headsets-help"},
    // USB headset: Automatic -> Always -> Manual, then its device picker.
    {0.4f, 0, Direction::up},
    {0.4f, 0, Direction::right},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-usb-manual"},
    {0.4f, 0, Direction::down},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "settings-usb-devices"},
    {0.4f, action_bit(Action::back)},
    {0.4f, 0, Direction::up},
    {0.4f, 0, Direction::left}, // Manual -> Always -> Automatic
    {0.4f, 0, Direction::left},
    {0.4f, 0, Direction::down}, // Bluetooth
    {0.4f, 0, Direction::down}, // Bluetooth headset
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "settings-headset-devices"},
    {0.4f, action_bit(Action::west)},
    {0.6f, 0, Direction::none, "settings-headset-scanning"},
    {0.6f, 0, Direction::none, "settings-headset-found"},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "settings-headset-connecting"},
    {0.6f, 0, Direction::none, "settings-headset-dialog-connected"},
    {0.4f, action_bit(Action::back)},
    {0.6f, 0, Direction::none, "settings-headsets-connected"},
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // Go Live
    {0.6f, 0, Direction::none, "settings-go-live"},
    {0.4f, 0, Direction::right},
    {0.4f, 0, Direction::down}, // Bitrate: show the quality's recommended bitrate status.
    {0.6f, 0, Direction::none, "settings-go-live-help"},
    {0.4f, 0, Direction::up}, // Stream quality
    {0.4f, 0, Direction::right}, // quality confirmation; no Remote Play rows
    {0.6f, 0, Direction::none, "settings-quality"},
    {0.4f, action_bit(Action::confirm)},
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // Overlay
    {0.6f, 0, Direction::none, "settings-overlay"},
    {0.4f, 0, Direction::right}, // Overlay row: show the live loading state.
    {0.6f, 0, Direction::none, "settings-overlay-help"},
    {0.4f, 0, Direction::down}, // Overlay menu
    {0.4f, 0, Direction::down}, // Overlay button
    {0.4f, 0, Direction::down}, // Button hold time
    {0.4f, 0, Direction::down}, // Control Center menu
    {0.4f, 0, Direction::down}, // Speaker card
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "settings-overlay-dropdown"},
    {0.4f, action_bit(Action::back)}, // close without changing the speaker card
    {0.4f, 0, Direction::down}, // Card style
    {0.4f, 0, Direction::down}, // Background opacity
    {0.4f, 0, Direction::down}, // Speaker card position
    {0.4f, 0, Direction::down}, // Live badge position
    {0.4f, 0, Direction::down}, // Load when Dcord starts
    {0.4f, 0, Direction::down}, // Reload overlay
    {0.6f, 0, Direction::none, "settings-overlay-scrolled"},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "settings-overlay-reload"},
    {0.4f, action_bit(Action::back)},
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // Notifications
    {0.6f, 0, Direction::none, "settings-notifications"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-notifications-help"},
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // Sounds and controls
    {0.6f, 0, Direction::none, "settings-sounds-and-controls"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-sounds-and-controls-help"},
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // Privacy
    {0.6f, 0, Direction::none, "settings-privacy"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-privacy-help"},
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // Appearance
    {0.6f, 0, Direction::none, "settings-appearance"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-theme"},
    {0.4f, 0, Direction::up}, // the preview: Servers, one server, then on to the channel
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-theme-servers"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-theme-server"},
    {0.4f, 0, Direction::right},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-theme-dm"},
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // About
    {0.6f, 0, Direction::none, "settings-about"},
    {0.4f, 0, Direction::right},
    {0.4f, 0, Direction::down}, // Updates, after the focusable Version row.
    {0.6f, 0, Direction::none, "settings-about-help"},
    {0.4f, action_bit(Action::back)}, // rows -> sections
    {0.4f, action_bit(Action::back)}, // sections -> Home
    {0.6f, 0, Direction::none, "home-after-settings"},
    {0.4f, action_bit(Action::back)},
    {0.6f, 0, Direction::none, "home-quit"},
    {0.4f, action_bit(Action::back)},
    {0.5f, 0, Direction::right},
    {0.6f, 0, Direction::right, "home-rooms-scroll"},
    {0.5f, 0, Direction::down},
    {0.6f, 0, Direction::none, "home-recent"},
    {0.5f, 0, Direction::up},
    {0.4f, 0, Direction::up},
    {0.6f, 0, Direction::none, "home-friends"},
    {0.4f, action_bit(Action::page_next)},
    {0.8f, 0, Direction::none, "tab-friends"},
    {0.4f, 0, Direction::down},
    {0.6f, 0, Direction::none, "tab-friends-scrolled"},
    {0.4f, action_bit(Action::page_next)},
    {0.8f, 0, Direction::none, "tab-servers"},
    // Night Shift (focused on the servers tab): joined to its raid room, the room, then back out.
    {0.4f, action_bit(Action::confirm)},
    {0.9f, 0, Direction::none, "voice-server"},
    {0.4f, 0, Direction::up},
    {0.6f, 0, Direction::none, "voice-server-room"},
    {0.4f, 0, Direction::up}, // the cards on its banner
    {0.6f, 0, Direction::none, "voice-server-now"},
    {0.4f, 0, Direction::left},
    {0.4f, action_bit(Action::confirm)},
    {0.9f, 0, Direction::none, "voice-room"},
    {0.4f, 0, Direction::right},
    {0.4f, 0, Direction::right},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "voice-audio"},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "voice-audio-input"},
    {0.4f, action_bit(Action::back)},
    {0.4f, 0, Direction::down},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "voice-audio-output"},
    {0.4f, action_bit(Action::back)},
    {0.4f, action_bit(Action::back)},
    {0.4f, 0, Direction::right},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "voice-live"},
    {0.4f, action_bit(Action::confirm)}, // stop the hardware stream; no replug dialog to dismiss
    {0.4f, action_bit(Action::back)}, // voice room -> server
    {0.4f, action_bit(Action::back)}, // server -> server tab
    {0.6f, 0, Direction::none, "tab-servers-back"},
    {0.4f, action_bit(Action::page_next)},
    {0.8f, 0, Direction::none, "tab-mentions"},
    {0.4f, action_bit(Action::page_next)},
    {0.6f, 0, Direction::none, "home-again"},
    // Into #general from Recent conversations.
    {0.4f, 0, Direction::down},
    {0.3f, 0, Direction::left},
    {0.3f, 0, Direction::left},
    {0.3f, 0, Direction::left},
    {0.5f, action_bit(Action::confirm)},
    {0.9f, 0, Direction::none, "chat"},
    // Ana's screenshot: its menu has View image first, which opens it full screen.
    {0.4f, 0, Direction::up},
    {0.4f, 0, Direction::up},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "chat-image-actions"},
    {0.4f, action_bit(Action::confirm)},
    {0.8f, 0, Direction::none, "chat-image"},
    {0.4f, action_bit(Action::back)},
    {0.4f, 0, Direction::up},
    {0.7f, 0, Direction::none, "chat-focus"},
    {0.4f, action_bit(Action::confirm)},
    {0.7f, 0, Direction::none, "chat-actions"},
    // React opens the picker; R1 jumps a category; Circle comes back to the menu.
    {0.4f, 0, Direction::down},
    {0.4f, action_bit(Action::confirm)},
    {0.7f, 0, Direction::none, "chat-picker"},
    {0.4f, action_bit(Action::page_next)},
    {0.4f, 0, Direction::down},
    {0.7f, 0, Direction::none, "chat-picker-next"},
    {0.4f, action_bit(Action::back)},
    // L3: emoji into the message bar, two of them; Circle is done, R2 sends.
    {0.4f, action_bit(Action::back)},
    {0.4f, action_bit(Action::l3)},
    {0.4f, action_bit(Action::confirm)},
    {0.3f, 0, Direction::right},
    {0.4f, action_bit(Action::confirm)},
    {0.7f, 0, Direction::none, "chat-emoji"},
    {0.4f, action_bit(Action::back)},
    {0.6f, 0, Direction::none, "chat-draft"},
    {0.4f, action_bit(Action::jump_next)},
    {0.8f, 0, Direction::none, "chat-sent"},
    // The app's keyboard: R1 opens the picker, Square its stickers.
    {0.4f, action_bit(Action::north)},
    {0.4f, action_bit(Action::page_next)},
    {0.7f, 0, Direction::none, "chat-keys-emoji"},
    {0.4f, action_bit(Action::west)},
    {0.7f, 0, Direction::none, "chat-keys-stickers"},
    {0.4f, action_bit(Action::back)},
    {0.4f, action_bit(Action::back)},
    {0.5f, action_bit(Action::page_next)},
    {0.8f, 0, Direction::none, "chat-next-channel"},
    // Options: the channel list (the raid room's dock under it), then closed again.
    {0.4f, action_bit(Action::menu)},
    {0.7f, 0, Direction::none, "chat-channels"},
    {0.3f, 0, Direction::down},
    {0.3f, 0, Direction::down},
    {0.3f, 0, Direction::down},
    {0.6f, 0, Direction::none, "chat-channels-dock"},
    {0.4f, action_bit(Action::menu)},
    {0.5f, action_bit(Action::back)},
    // The DM with Theo.
    {0.5f, 0, Direction::right},
    {0.3f, 0, Direction::right},
    {0.5f, action_bit(Action::confirm)},
    {0.9f, 0, Direction::none, "dm"},
    // The reply with five reactions: its menu lists them to toggle.
    {0.4f, 0, Direction::up},
    {0.4f, 0, Direction::up},
    {0.4f, 0, Direction::up},
    {0.4f, 0, Direction::up},
    {0.4f, action_bit(Action::confirm)},
    {0.7f, 0, Direction::none, "dm-actions"},
    {0.4f, action_bit(Action::back)},
    // Square calls Theo: the room rings them, then Circle goes back to the DM.
    {0.4f, action_bit(Action::west)},
    {0.9f, 0, Direction::none, "voice-dm-calling"},
    {0.4f, action_bit(Action::back)},
    {0.8f, 0, Direction::none, "voice-chat-dock"},
    {0.5f, action_bit(Action::back)},
    {0.6f, 0, Direction::none, "home-return"},
    // Theo rings in; Circle declines it.
    {0.9f, 0, Direction::none, "voice-incoming"},
    {0.4f, action_bit(Action::back)},
    {0.6f, 0, Direction::none, "home-declined"},
    // The connection fails: the pill on home, then the room, with the failure.
    {0.9f, 0, Direction::none, "voice-error"},
    {0.4f, action_bit(Action::west)},
    {0.9f, 0, Direction::none, "voice-error-room"},
    {0.4f, action_bit(Action::back)},
};

class DiscordApp final : public app::Concept
{
  public:
    explicit DiscordApp(app::Context &context)
        : context_(context), ink_{context.fonts, context.art}, home_(ink_), server_(ink_), chat_(ink_), voice_(ink_),
          settings_(ink_), preview_(ink_), welcome_(ink_, settings_.themes()), update_(ink_), system_check_(ink_), setup_(ink_)
    {
    }

    const app::ConceptInfo &info() const override
    {
        return kInfo;
    }

    void enter() override
    {
        home_.enter();
    }

    void update(const hui::InputFrame &raw, float dt, app::Feedback &feedback) override
    {
        hui::InputFrame input = raw;
        const bool away = context_.snapshot.in_background;
        arrival_ = was_away_ && !away ? kArrivalSeconds : std::max(0.0f, arrival_ - dt);
        was_away_ = away;
        if (away)
        {
            quitting_ = false; // a question left open could be answered by the way back in
            settings_.drop_question();
        }
        // The Go Live user's setup screen may need Cross to go back, wherever the PS5 says it is.
        const bool still_held = ignored_ && raw.is_held(Action::confirm) && !raw.is_pressed(Action::confirm);
        ignored_ = false;
        if (still_held || arrival_ > 0.0f || (away && !context_.snapshot.voice.rp_dummy.in_front))
            ignore_confirm(input);
        toasts_.style.reduced_motion = context_.settings.reduced_motion;
        seen_message_.clear();
        update_screen(input, dt, feedback);
        // Nobody may be there when no button was pressed for a while: the PS5 dims its screen, a TV can be off.
        idle_ = raw.pressed || raw.nav != Direction::none || !raw.typed.empty() ? 0.0f : idle_ + dt;
        if (away || idle_ > kIdleSeconds || route_ != Route::chat || chat_.channel() != seen_channel_ ||
            !joining_.empty() || leaving_ || overlay_prompt_) // left or covered in this frame
            seen_message_.clear();
        if (seen_message_ != seen_sent_)
        {
            seen_sent_ = seen_message_;
            discord::Request seen;
            seen.kind = discord::Request::Kind::mark_read;
            seen.channel_id = seen_channel_;
            seen.message_id = seen_message_;
            submit(seen);
        }
        wear_theme(dt);
        preview_.update(route_ == Route::settings ? settings_.preview() : welcoming() ? welcome_.preview() : std::nullopt, dt);
        toasts_.update(dt, feedback);
    }

  private:
    // Until this user's settings are read the last theme stays: no flash of the default.
    void wear_theme(float dt)
    {
        const discord::Snapshot &s = context_.snapshot;
        if (s.prefs_loaded)
        {
            style::set_theme(settings_.theme(s.prefs.theme, route_ == Route::settings || welcoming(), dt));
            style::remember_theme(theme_ = s.prefs.theme);
        }
        kInfo.accent = style::kAccent;
        toasts_.style.theme = style::widget_theme();
    }

    // Whether the core has the app's own settings on disk: the PS5 wipes the app's storage with its
    // icon. The app's file always wins; only without one the number of the user in front is taken.
    bool keep_app_settings(float dt)
    {
        const discord::Snapshot &s = context_.snapshot;
        if (!s.prefs_loaded)
            return false;
        if (!s.prefs.has_app_settings)
            return true;
        hui::Settings &own = context_.settings;
        const int kept = s.prefs.app_settings, fresh = pack_app_settings({}, kTextLevelDefault);
        // Not once something was changed here: the number may be an earlier step of the same slider.
        if (!own.stored && !taken_ && kept && pack_app_settings(own, kTextLevelDefault) == fresh)
        {
            taken_ = true;
            int level = Chat::text_level();
            unpack_app_settings(kept, &own, &level);
            if (!Chat::text_level_stored()) // it has a file of its own
                Chat::set_text_level(level);
            context_.settings_changed = true; // applied and written to the app's file
        }
        const int mine = pack_app_settings(own, Chat::text_level());
        if (sent_ == kept)
            sent_ = 0;
        if (!sent_ && (mine == kept || (!kept && mine == fresh)))
            return true;
        keep_wait_ -= dt;
        if (keep_wait_ <= 0.0f)
        {
            keep_wait_ = 2.0f; // a slider in motion, or a core that could not save: again then
            discord::Request request;
            request.kind = discord::Request::Kind::set_pref;
            request.content = "app_settings";
            request.value = sent_ = mine;
            taken_ = true;
            submit(request);
        }
        return false;
    }

    // A page that has just appeared ignores confirm for a moment: the press may have been meant for
    // the PS5's icon or the page before.
    void hold_confirm(hui::InputFrame &input)
    {
        arrival_ = kArrivalSeconds;
        ignore_confirm(input);
    }

    // Ignored until it is let go: held on, it would still repeat a key.
    void ignore_confirm(hui::InputFrame &input)
    {
        ignored_ |= input.is_held(Action::confirm);
        input.pressed &= ~action_bit(Action::confirm);
        input.held &= ~action_bit(Action::confirm);
    }

    void update_screen(hui::InputFrame &input, float dt, app::Feedback &feedback)
    {
        if (route_ != Route::server)
            server_.away();
        if (route_ != Route::home)
            home_.enter();
        time_ += dt;
        // No settings yet, or none that can be saved: the card comes all the same, or the update stays half done.
        card_wait_ = context_.snapshot.reinstall_needed ? card_wait_ + dt : 0.0f;
        app_settings_kept_ = keep_app_settings(dt) || card_wait_ >= kCardWaitSeconds;
        if (update_captcha(input, dt))
            return; // the page over the app has the controller
        if (account_ != context_.snapshot.account)
        {
            banners_.clear(); // the previous account's banners must not stay up while the keyboard closes
            manual_system_ = false;
            health_required_ = false;
            overlay_health_ = headset_health_ = {};
            mic_warning_channel_.clear();
            system_from_ = Route::home;
            if (!chat_.reset_account())
                return; // retry next frame, before accepting any new-account input
            account_ = context_.snapshot.account;
            save_warning_shown_ = false;
            settings_.forget_theme();
            style::set_theme(theme_); // not the one that was only being looked at
            route_ = voice_from_ = settings_from_ = Route::home;
            about_page_ = false;
            joining_.clear();
            join_error_.clear();
            leaving_ = join_seen_ = false;
            voice_wait_ = 0.0f;
            waiting_dm_.clear();
            dismissed_ring_.clear();
            cued_ring_.clear();
            banners_.clear();
            quitting_ = overlay_prompt_ = reached_ready_ = false; // a new account must reach ready itself
            way_chosen_ = want_browser_ = false; // another person chooses again
            way_focus_ = 0;
            fade_.snap(0.0f);
        }
        const bool setup = update_setup(input, feedback);
        if (cleaning_toast_ && (setup || context_.snapshot.in_background || context_.snapshot.prefs.user != cleaning_told_))
        {
            toasts_.dismiss(std::exchange(cleaning_toast_, 0));
            cleaning_told_ = -3; // hardly seen: once more
        }
        if (setup) return;
        if (context_.snapshot.connection == discord::Connection::ready && context_.snapshot.session_unsaved &&
            !save_warning_shown_)
        {
            save_warning_shown_ = true;
            toasts_.push(hui::ui::StatusKind::warning, T("Sign-in worked but couldn't be saved."),
                         T("You'll need to sign in again next time."), 7.0f);
        }
        const auto &snapshot = context_.snapshot;
        overlay_health_.update(discord::audio_overlay_problem(snapshot), dt);
        headset_health_.update(discord::audio_headset_problem(snapshot), dt);
        // Only while connected: joining or failing still carries the last call's count.
        const bool in_call = snapshot.voice.state == discord::VoiceState::connected &&
                             !snapshot.voice.channel_id.empty();
        // A reconnect of the same call keeps the latch; leaving, failing or switching ends it.
        if (!snapshot.voice.active() || snapshot.voice.state == discord::VoiceState::error ||
            mic_warning_channel_ != snapshot.voice.channel_id)
            mic_warning_channel_.clear();
        if (in_call && mic_warning_channel_.empty() && snapshot.mic_input_failures >= 3 &&
            !snapshot.voice.muted && !snapshot.voice.system_mute && !snapshot.voice.deafened)
        {
            mic_warning_channel_ = snapshot.voice.channel_id;
            toasts_.push(hui::ui::StatusKind::warning, T("Microphone not working"),
                         T("Dcord could not open the microphone. Choose another input or restart Dcord."), 7.0f);
        }
        // Once for each PS5 user, in the first call in which the microphone is really cleaned. It counts as told after
        // two of its ten seconds in front: main.cpp notices only every 0.1 s that the PS5 home screen has come up.
        const bool noise = snapshot.voice.noise_removal_state == "on";
        const bool echo = snapshot.voice.echo_removal_state == "on";
        const float left = toasts_.remaining(cleaning_toast_); // below 0 while others are shown first
        if (cleaning_toast_ && left >= 0.0f && left <= 0.8f)
        {
            cleaning_toast_ = 0;
            discord::Request told;
            told.kind = discord::Request::Kind::set_pref;
            told.content = "cleaning_notice";
            told.value = 1;
            submit(told);
        }
        if (in_call && !snapshot.in_background && (noise || echo) && snapshot.prefs_loaded && !snapshot.prefs.cleaning_notice &&
            snapshot.connection == discord::Connection::ready && cleaning_told_ != snapshot.prefs.user)
        {
            cleaning_told_ = snapshot.prefs.user;
            cleaning_toast_ = toasts_.push(hui::ui::StatusKind::info,
                         noise && echo ? T("Noise and echo removal are on") : echo ? T("Echo removal is on") : T("Noise removal is on"),
                         noise && echo ? T("These are still experimental. You can turn them off in Settings, under Voice.") :
                         T("This is still experimental. You can turn it off in Settings, under Voice."), 10.0f);
        }
        const discord::Health health = system_health();
        const auto toast_warning = [](const discord::HealthCheck &row) {
            return row.status == discord::HealthStatus::warn &&
                   row.id != "overlay" && row.id != "headset" && row.id != "golive";
        };
        if (!health_warning_shown_ &&
            (snapshot.connection == discord::Connection::connecting ||
             snapshot.connection == discord::Connection::ready) &&
            !discord::blocks(health) && !discord::checks_running(health) &&
            std::any_of(health.checks.begin(), health.checks.end(), toast_warning))
        {
            health_warning_shown_ = true;
            auto warning = std::find_if(health.checks.begin(), health.checks.end(),
                [&](const discord::HealthCheck &row) {
                    return toast_warning(row) && !row.detail.empty();
                });
            if (warning == health.checks.end())
                warning = std::find_if(health.checks.begin(), health.checks.end(),
                    toast_warning);
            toasts_.push(hui::ui::StatusKind::warning, T("Something may not work right."),
                         T(warning->detail.empty() ? discord::health_check_title(warning->id) : warning->detail), 7.0f);
        }
        // Leaving sign-in any other way (signed in elsewhere, account switch) drops the
        // requirement; the exit below then fades out like any other.
        const bool signing_in = snapshot.connection == discord::Connection::signing_in;
        if (snapshot.prefs_loaded && snapshot.welcome_user != welcome_user_) // another PS5 user, signed in or not
        {
            welcome_user_ = snapshot.welcome_user;
            welcome_.reset();
            about_page_ = false;
            settings_.forget_theme();
            welcomed_ = version_check_ = version_checked_ = returned_ = false;
        }
        const bool returning = signing_in && snapshot.login_returning;
        if (returning && !returned_) // both were answered before the browser opened
            welcomed_ = health_acknowledged_ = true;
        returned_ = returning;
        const bool new_here = snapshot.prefs_loaded && snapshot.welcome == "new";
        const bool hello = signing_in && new_here && !welcomed_; // the check comes after it
        const bool check_due = snapshot.prefs_loaded && snapshot.welcome_check && !version_checked_;
        health_required_ = signing_in && !hello && (!health_acknowledged_ || check_due);
        // Never over a signed-in session: there a core error or block cannot be current.
        // A reconnect after Discord was ready keeps its own card (Retry now, Settings): a block
        // there may be left over from startup, since a finished run is not repeated without a
        // press. "Reconnecting" alone is no proof: a core that answered once can drop before ready.
        if (snapshot.connection == discord::Connection::ready)
        {
            if (!reached_ready_) // Home appears now
                hold_confirm(input);
            reached_ready_ = true;
        }
        else if (snapshot.connection != discord::Connection::reconnecting)
            reached_ready_ = false;
        const bool show_health = health_required_ ||
                                 (snapshot.connection != discord::Connection::ready &&
                                  (!snapshot.core_error.empty() ||
                                   (!(snapshot.connection == discord::Connection::reconnecting && reached_ready_) &&
                                    snapshot.health.valid && discord::blocks(snapshot.health))));
        if (route_ != Route::system_check)
            manual_system_ = version_check_ = false;
        bool opened = false; // a page came up by itself: this frame's press was for the screen before
        if (hello && !show_health)
        {
            if (welcome_.page() != Welcome::Page::hello)
            {
                welcome_.open(Welcome::Page::hello);
                hold_confirm(input);
                opened = true;
                fade_.snap(0.0f);
            }
            route_ = system_from_ = Route::home;
        }
        else if (!hello && welcome_.page() == Welcome::Page::hello)
            welcome_.close(); // only now: the system check or the sign-in is up
        // A real startup fault takes ownership; sign-out without a fault leaves diagnostics.
        if (manual_system_ && show_health)
            manual_system_ = false;
        else if (manual_system_ && snapshot.connection != discord::Connection::ready &&
                 snapshot.connection != discord::Connection::reconnecting)
        {
            manual_system_ = false;
            route_ = system_from_ = Route::home;
            fade_.snap(0.0f);
        }
        // A state poll can clear and re-set an error between two publishes: leave only once
        // the screen has had no reason to stay for a moment, so it never flashes.
        system_idle_ = show_health ? 0.0f : system_idle_ + dt;
        if (show_health && route_ != Route::system_check)
        {
            system_from_ = route_;
            quitting_ = false;
            route_ = Route::system_check;
            system_check_.enter();
            if (new_here)
                hold_confirm(input); // a double press on Get started must not skip the check
            opened = true;
            fade_.snap(0.0f);
        }
        else if (!show_health && !manual_system_ && route_ == Route::system_check &&
                 (system_idle_ >= 0.3f || snapshot.connection == discord::Connection::ready))
        {
            quitting_ = false; // its input lives on this screen: never leave the card up without it
            route_ = return_from_system();
            fade_.snap(0.0f);
        }
        // VoiceRoom is entered only for an active call (or after joining), never
        // as an idle preview. Also covers calls ended while Settings was open.
        if (!context_.snapshot.voice.active())
        {
            if (route_ == Route::voice)
            {
                route_ = voice_from_;
                opened = true; // this press was meant for the call
                fade_.snap(0.0f);
            }
            if (settings_from_ == Route::voice)
                settings_from_ = voice_from_ == Route::settings ? Route::home : voice_from_;
        }
        if (context_.snapshot.connection != discord::Connection::signing_in)
            way_chosen_ = want_browser_ = false; // the next sign-in starts with the choice
        if (!context_.snapshot.login_confirm)
            asked_whose_ = false;
        // Registration repair takes precedence over Home, login, calls and other dialogs.
        // No Back dismissal; reuse the normal core-then-app quit request exactly once.
        const bool card = context_.snapshot.reinstall_needed && app_settings_kept_; // it asks to delete the icon
        if (card && !card_up_)
            hold_confirm(input);
        card_up_ = card;
        if (card)
        {
            if (input.is_pressed(Action::confirm) && !reinstall_quitting_)
            {
                reinstall_quitting_ = true;
                discord::Request request;
                request.kind = discord::Request::Kind::quit;
                submit(request);
                feedback.play(hui::audio::Cue::select);
            }
            return;
        }
        reinstall_quitting_ = false;
        browser_cooldown_ = std::max(0.0f, browser_cooldown_ - dt);
        std::vector<discord::Request> requests;
        const discord::Call *ring = discord::ringing_call(context_.snapshot);
        // Home is in front and nothing waits for an answer: the time for this version's system
        // check, then for the pages of a new install or an update.
        if (snapshot.connection == discord::Connection::ready && snapshot.prefs_loaded && route_ == Route::home && !ring &&
            joining_.empty() && !leaving_ && !quitting_ && !overlay_prompt_ && !snapshot.reinstall_needed)
        {
            if (check_due)
            {
                system_from_ = Route::home;
                route_ = Route::system_check;
                manual_system_ = version_check_ = true;
                system_check_.enter();
                hold_confirm(input);
                opened = true;
                fade_.snap(0.0f);
            }
            else if (!snapshot.welcome.empty() && !welcome_.seen() && welcome_.page() == Welcome::Page::none)
            {
                welcome_.open(new_here ? Welcome::Page::theme : Welcome::Page::news);
                about_page_ = false;
                hold_confirm(input);
                opened = true;
                fade_.snap(0.0f);
            }
        }
        if (!ring) // the ring is over: the next one, even for the same DM, is news again
        {
            dismissed_ring_.clear();
            cued_ring_.clear();
        }
        const bool reconnecting = context_.snapshot.connection == discord::Connection::reconnecting;
        if (reconnecting && route_ != Route::system_check && route_ != Route::settings)
            quitting_ = false; // the Reconnecting card takes the input: never leave Quit up without it
        // Asked after a call started with the overlay not loaded (the call connects anyway).
        if (overlay_prompt_)
        {
            if (context_.snapshot.connection == discord::Connection::ready)
                update_voice_wait(hui::InputFrame{}, dt, feedback, requests);
            if (input.is_pressed(Action::confirm))
            {
                discord::Request r;
                r.kind = discord::Request::Kind::overlay_reload;
                requests.push_back(r);
                feedback.play(hui::audio::Cue::select);
                overlay_prompt_ = false;
            }
            else if (input.is_pressed(Action::back))
            {
                feedback.play(hui::audio::Cue::modal_close);
                overlay_prompt_ = false;
            }
            fade_.target = 1.0f;
            fade_.update(dt, 16.0f);
            for (const discord::Request &request : requests)
                submit(request);
            return;
        }
        if (opened)
        {
            if (welcoming())
                update_welcome({}, dt, feedback, requests);
            else if (route_ == Route::system_check)
                update_system_check(health, {}, dt, feedback);
        }
        // The update card takes the input over any screen (not over a ring or the sign-in), but waits
        // for the end of the welcome pages, also while one has opened a setting.
        else if (update_.update(context_.snapshot, input, feedback, requests,
                           context_.snapshot.connection == discord::Connection::ready && !ring &&
                               welcome_.page() == Welcome::Page::none && !version_check_))
        {
        }
        else if (route_ == Route::system_check && !quitting_ && input.is_pressed(Action::back) && back_to_welcome())
        {
            welcomed_ = false; // back to the welcome, which comes up next frame
            feedback.play(hui::audio::Cue::back);
        }
        else if (forced_system() && (quitting_ || input.is_pressed(Action::back)))
        {
            // Circle: quit, as on Home ("Restart Dcord" needs a way out of this screen).
            if (!quitting_)
            {
                quitting_ = true;
                feedback.play(hui::audio::Cue::modal_open);
            }
            else
                answer_quit(input, feedback, requests);
        }
        else if (forced_system())
            update_system_check(health, input, dt, feedback);
        else if (reconnecting && route_ != Route::settings && route_ != Route::system_check)
        {
            // The Reconnecting card: Left and Right pick Retry now or Settings.
            if ((input.nav == Direction::left && reconnect_focus_ == 1) ||
                (input.nav == Direction::right && reconnect_focus_ == 0))
            {
                reconnect_focus_ ^= 1;
                feedback.play(hui::audio::Cue::focus);
            }
            if (input.is_pressed(Action::confirm) && reconnect_focus_ == 1)
                open_settings(feedback);
            else if (input.is_pressed(Action::confirm) && browser_cooldown_ == 0.0f)
            {
                discord::Request r;
                r.kind = discord::Request::Kind::reconnect;
                requests.push_back(r);
                browser_cooldown_ = 3.0f;
                feedback.play(hui::audio::Cue::select);
            }
        }
        else if (hello && !show_health)
        {
            if (quitting_)
                answer_quit(input, feedback, requests);
            else
                update_welcome(input, dt, feedback, requests);
        }
        else if (context_.snapshot.connection != discord::Connection::ready && !reconnecting)
        {
            const auto &s = context_.snapshot;
            if (s.connection == discord::Connection::signing_in)
                route_ = Route::home; // signed out: the next account starts at Home
            if (quitting_)
                answer_quit(input, feedback, requests);
            else if (s.connection == discord::Connection::signing_in && input.is_pressed(Action::north))
            {
                quitting_ = true; // Triangle on every sign-in page: Settings are out of reach there
                feedback.play(hui::audio::Cue::modal_open);
            }
            else if (s.connection == discord::Connection::signing_in &&
                     (browser_cooldown_ == 0.0f || (s.login_confirm && !asked_whose_))) // the question has a pause of its own
                update_sign_in(s, input, feedback, requests);
        }
        else if (update_voice_wait(input, dt, feedback, requests))
        {
        }
        else if (ring && ring->channel_id != dismissed_ring_)
        {
            // An incoming call takes the input: Cross answers, Circle declines. A press in the frame it
            // came over the Quit card was for that card.
            const bool over_quit = quitting_;
            quitting_ = false;
            if (cued_ring_ != ring->channel_id)
            {
                cued_ring_ = ring->channel_id;
                feedback.play(hui::audio::Cue::notify);
            }
            if (over_quit)
                ;
            else if (input.is_pressed(Action::confirm))
            {
                discord::Request r;
                r.kind = discord::Request::Kind::voice_answer;
                r.channel_id = ring->channel_id;
                requests.push_back(r);
                dismissed_ring_ = ring->channel_id;
                await_voice(context_.snapshot, ring->channel_id, true); // like a live room: nothing to join once it ended
                feedback.play(hui::audio::Cue::select);
            }
            else if (input.is_pressed(Action::back))
            {
                discord::Request r;
                r.kind = discord::Request::Kind::voice_decline;
                r.channel_id = ring->channel_id;
                requests.push_back(r);
                dismissed_ring_ = ring->channel_id;
                feedback.play(hui::audio::Cue::back);
            }
        }
        else if (welcoming())
        {
            const Welcome::Page page = welcome_.page();
            update_welcome(input, dt, feedback, requests);
            if (welcome_.page() != page && welcome_.page() != Welcome::Page::none)
                fade_.snap(0.0f);
            else if (welcome_.page() == Welcome::Page::none && about_page_)
            {
                // Back to the row in About, but "Go to Home" means it.
                if (page != Welcome::Page::start || input.is_pressed(Action::back))
                {
                    settings_.open_at(9,
                                      page == Welcome::Page::start   ? "getting_started"
                                      : page == Welcome::Page::notes ? "release_notes"
                                                                     : "whats_new",
                                      false);
                    route_ = Route::settings;
                    fade_.snap(0.0f);
                }
                about_page_ = false;
            }
        }
        else if (route_ == Route::system_check) // manual: rings and call progress take input first
        {
            if (input.is_pressed(Action::back))
            {
                // Circle always leads out; a check that found a fault comes back next time.
                if (version_check_ && !discord::blocks(health) && !discord::checks_running(health))
                    check_seen();
                version_checked_ |= version_check_;
                manual_system_ = false;
                route_ = return_from_system();
                fade_.snap(0.0f);
                feedback.play(hui::audio::Cue::back);
            }
            else
                update_system_check(health, input, dt, feedback);
        }
        else if (route_ == Route::settings)
        {
            bool changed = false;
            if (!settings_.update(context_.snapshot, input, dt, feedback, requests, context_.settings, changed))
            {
                route_ = about_page_ ? Route::home : settings_from_; // to the page whose card opened this setting
                fade_.snap(0.0f);
            }
            context_.settings_changed |= changed;
            if (settings_.take_update_dialog())
            {
                welcome_.close(); // asked for: it does not wait for the page this setting came from
                about_page_ = false;
                update_.open();
            }
            if (const auto pages = settings_.take_pages(); pages != SettingsScreen::Pages::none)
            {
                welcome_.close(); // not back to the news it may have come from
                welcome_.open(pages == SettingsScreen::Pages::news    ? Welcome::Page::news
                              : pages == SettingsScreen::Pages::notes ? Welcome::Page::notes
                                                                      : Welcome::Page::start);
                about_page_ = true;
                route_ = Route::home;
                fade_.snap(0.0f);
            }
            if (settings_.take_setup())
                open_setup();
            if (settings_.take_system_check())
            {
                system_from_ = Route::settings;
                version_check_ = false;
                route_ = Route::system_check;
                manual_system_ = true; // opening reads the current result; only Check again reruns it
                system_check_.enter();
                fade_.snap(0.0f);
            }
        }
        else if (quitting_)
            answer_quit(input, feedback, requests);
        else if (route_ == Route::home && input.is_pressed(Action::back)) // Circle on Home: quit?
        {
            quitting_ = true;
            feedback.play(hui::audio::Cue::modal_open);
        }
        else if (route_ == Route::home && input.is_pressed(Action::menu)) // Options: settings
            open_settings(feedback);
        else if (route_ == Route::home)
        {
            home_.update(context_.snapshot, input, dt, feedback);
            std::optional<HomeOpen> open = home_.take_open();
            if (open && open->join)
            {
                join_voice(context_.snapshot, open->guild_id, open->channel_id, requests);
                open.reset();
            }
            if (open && open->channel_id.empty() && !open->user_id.empty())
            {
                // No DM with them yet: ask for one and open it when it arrives.
                discord::Request r;
                r.kind = discord::Request::Kind::open_dm;
                r.user_id = open->user_id;
                requests.push_back(r);
                waiting_dm_ = open->user_id;
                open.reset();
            }
            if (!open && !waiting_dm_.empty())
                if (const auto dm = context_.snapshot.dm_by_user.find(waiting_dm_);
                    dm != context_.snapshot.dm_by_user.end())
                {
                    open = HomeOpen{"", dm->second, waiting_dm_};
                    waiting_dm_.clear();
                }
            if (open && open->channel_id.empty())
            {
                server_.open(open->guild_id);
                route_ = Route::server;
                fade_.snap(0.0f);
            }
            else if (open)
            {
                chat_.open(context_.snapshot, open->guild_id, open->channel_id, requests, open->message_id);
                route_ = Route::chat;
                from_server_ = false;
                fade_.snap(0.0f);
            }
        }
        else if (route_ == Route::server)
        {
            if (!server_.update(context_.snapshot, input, dt, feedback))
            {
                route_ = Route::home;
                fade_.snap(0.0f);
            }
            else if (const std::optional<std::string> channel = server_.take_open())
            {
                chat_.open(context_.snapshot, server_.guild(), *channel, requests, server_.message());
                route_ = Route::chat;
                from_server_ = true;
                fade_.snap(0.0f);
            }
            else if (const std::optional<std::string> room = server_.take_room())
            {
                join_voice(context_.snapshot, server_.guild(), *room, requests);
            }
        }
        else if (route_ == Route::voice)
        {
            if (!voice_.update(context_.snapshot, input, dt, feedback, requests))
            {
                const bool left = std::any_of(requests.begin(), requests.end(), [](const discord::Request &r) {
                    return r.kind == discord::Request::Kind::voice_leave;
                });
                if (left) // stay until the call is over
                {
                    leaving_ = true;
                    voice_wait_ = 0.0f;
                }
                else
                {
                    route_ = voice_from_;
                    fade_.snap(0.0f);
                }
            }
            else if (voice_.take_setup())
                open_setup();
        }
        else
        {
            const bool stay = chat_.update(context_.snapshot, input, dt, feedback, requests);
            if (stay) // only here: whatever covers the chat takes the input before it
            {
                seen_channel_ = chat_.channel();
                seen_message_ = chat_.newest_seen(context_.snapshot);
            }
            if (chat_.take_voice()) // Square: call the DM, or open the room in use
            {
                const std::string channel = chat_.channel();
                const discord::Voice &v = context_.snapshot.voice;
                if (chat_.dm())
                {
                    join_voice(context_.snapshot, {}, channel, requests, true);
                    feedback.play(hui::audio::Cue::select);
                }
                else if (v.active())
                {
                    open_voice(v.channel_id);
                    feedback.play(hui::audio::Cue::open);
                }
            }
            else if (!stay)
            {
                route_ = from_server_ ? Route::server : Route::home; // Back returns where the chat was opened from
                fade_.snap(0.0f);
            }
        }
        // Leave from the chat's call dock too: the spinner until the call is over.
        if (joining_.empty() && !leaving_ &&
            std::any_of(requests.begin(), requests.end(),
                        [](const discord::Request &r) { return r.kind == discord::Request::Kind::voice_leave; }))
        {
            leaving_ = true;
            voice_wait_ = 0.0f;
        }
        const bool waiting = !joining_.empty() || leaving_;
        // Square on the home and server pages: back to the voice room you are in.
        if (!waiting && !welcoming() && input.is_pressed(Action::west) && context_.snapshot.voice.active() &&
            (route_ == Route::home || route_ == Route::server) &&
            context_.snapshot.connection == discord::Connection::ready)
        {
            open_voice(context_.snapshot.voice.channel_id);
            feedback.play(hui::audio::Cue::open);
        }
        // Touchpad: the newest banner's chat.
        if (!forced_system() && !welcoming() && !waiting && input.is_pressed(Action::touch) && !banners_.empty() &&
            context_.snapshot.connection == discord::Connection::ready)
        {
            const discord::Notice n = banners_.front().notice;
            banners_.erase(banners_.begin());
            chat_.open(context_.snapshot, n.guild_id, n.channel_id, requests);
            route_ = Route::chat;
            from_server_ = false;
            fade_.snap(0.0f);
            feedback.play(hui::audio::Cue::open);
        }
        update_banners(dt, feedback);
        fade_.target = 1.0f;
        fade_.update(dt, 16.0f);
        // A call starting with the overlay on in Settings but not loaded: offer to load it,
        // once per app run. The call connects meanwhile.
        const auto &snap = context_.snapshot;
        if (!overlay_asked_ && snap.prefs.overlay && snap.overlay_state == "stopped" &&
            std::any_of(requests.begin(), requests.end(), [](const discord::Request &r) {
                return r.kind == discord::Request::Kind::voice_join || r.kind == discord::Request::Kind::voice_call ||
                       r.kind == discord::Request::Kind::voice_answer;
            }))
        {
            overlay_prompt_ = overlay_asked_ = true;
            feedback.play(hui::audio::Cue::modal_open);
        }
        for (const discord::Request &request : requests)
            submit(request);
    }

  public:
    void draw(app::Frame &frame) const override
    {
        frame.backdrop.mode = hui::gfx::BackdropMode::none;
        // A short fade in on every screen change.
        style::paint_page(frame.scene);
        if (context_.snapshot.reinstall_needed && app_settings_kept_)
        {
            confirm_card(frame.scene, ink_, T(kReinstallTitle), T(kReinstallBody), T("OK"), nullptr);
            draw_toasts(frame);
            return;
        }
        if (setup_open_)
        {
            setup_.draw(context_.snapshot, frame.scene);
            if (setup_reconnecting())
                draw_reconnecting(frame.scene, ink_, context_.snapshot, time_, 0, true);
            return;
        }
        frame.scene.push_opacity(std::clamp(fade_.value, 0.0f, 1.0f));
        const bool reconnecting = context_.snapshot.connection == discord::Connection::reconnecting;
        if (route_ == Route::system_check)
            system_check_.draw(system_health(), frame.scene, version_check_ ? T("Continue") : manual_system_ || back_to_welcome() ? T("Back") : T("Quit"),
                               setup_offered());
        else if (welcoming())
        {
            welcome_.draw(context_.snapshot, frame.scene);
            if (const auto view = welcome_.preview())
                preview_.draw(*view, frame.scene);
        }
        else if (context_.snapshot.connection == discord::Connection::signing_in)
            choosing_way() ? draw_sign_in_choice(frame.scene, ink_, context_.snapshot, way_focus_)
                           : draw_sign_in(frame.scene, ink_, context_.snapshot, time_);
        else if (context_.snapshot.connection != discord::Connection::ready && !reconnecting)
            draw_waiting(frame.scene, ink_, context_.snapshot, time_);
        else if (route_ == Route::home)
            home_.draw(context_.snapshot, frame.scene);
        else if (route_ == Route::server)
            server_.draw(context_.snapshot, frame.scene);
        else if (route_ == Route::voice)
            voice_.draw(context_.snapshot, frame.scene);
        else if (route_ == Route::settings)
        {
            settings_.draw(context_.snapshot, context_.settings, frame.scene);
            if (const auto view = settings_.preview())
                preview_.draw(*view, frame.scene);
        }
        else if (account_ == context_.snapshot.account) // a pending reset keeps the old account's chat off screen
            chat_.draw(context_.snapshot, frame.scene);
        frame.scene.pop_opacity();
        if (reconnecting && route_ != Route::settings && route_ != Route::system_check) // over the screen that was up, dimmed
            draw_reconnecting(frame.scene, ink_, context_.snapshot, time_, reconnect_focus_);
        const discord::Call *ring = discord::ringing_call(context_.snapshot);
        if (!forced_system() && ring && ring->channel_id != dismissed_ring_)
            draw_incoming(frame.scene, ink_, context_.snapshot, *ring);
        if (quitting_)
            confirm_card(frame.scene, ink_, T("Quit Dcord?"), T(kQuitText), T("Quit"));
        if (!forced_system() && context_.snapshot.connection == discord::Connection::ready &&
            (leaving_ || !joining_.empty()))
        {
            const std::string room = room_title(context_.snapshot, joining_);
            if (leaving_)
                busy_card(frame.scene, ink_, T("Leaving the call"), "", nullptr, time_);
            else if (!join_error_.empty())
                busy_card(frame.scene, ink_, Tf("Couldn't join {0}", {room}), join_error_, T("Close"), time_);
            else
                busy_card(frame.scene, ink_, Tf("Joining {0}", {room}), "", T("Cancel"), time_);
        }
        // Asked here too: update_banners does not run under the overlay question.
        for (int i = welcoming() || banners_hidden() ? -1 : static_cast<int>(banners_.size()) - 1; i >= 0; --i)
            draw_banner(frame.scene, banners_[i]);
        if (overlay_prompt_)
            confirm_card(frame.scene, ink_, T("Load the in-game overlay?"),
                         T("The PS5 home screen restarts to load it. Your call stays connected and open games keep "
                           "running; reopen this app from the home screen."),
                         T("Load"), T("Not now"));
        else if (context_.snapshot.connection == discord::Connection::ready && !ring &&
                 welcome_.page() == Welcome::Page::none && !version_check_) // also in the frame that opens one
            update_.draw(context_.snapshot, frame.scene);
        draw_toasts(frame);
    }

    std::span<const app::TourStep> tour() const override
    {
        return kTour;
    }

  private:
    enum class Route
    {
        system_check,
        home,
        server,
        chat,
        voice,
        settings,
    };
    app::Context &context_;
    Ink ink_;
    Home home_;
    Server server_;
    Chat chat_;
    VoiceRoom voice_;
    SettingsScreen settings_;
    ThemePreview preview_;
    Welcome welcome_;
    bool welcomed_ = false;        // the hello page was answered this run
    bool returned_ = false;        // login_returning was taken into account
    int welcome_user_ = -1; // whom these are about
    bool version_check_ = false;   // the system check is up because this version is new here
    bool version_checked_ = false; // and was answered
    UpdateDialog update_;
    SystemCheck system_check_;
    GoLiveSetup setup_;
    bool setup_open_ = false; // overlay keeps the caller's route and focus, including on resume
    bool restart_seen_ = false;
    bool setup_interrupted_ = false;
    bool health_acknowledged_ = false; // once per app run, including account switches
    bool health_required_ = false;
    bool manual_system_ = false;
    bool health_warning_shown_ = false;
    struct HealthSettle
    {
        std::string problem;
        float seconds = 0.0f;
        void update(const std::string &raw, float dt)
        {
            // A different problem must earn its own uninterrupted ten seconds.
            seconds = raw.empty() || raw != problem ? 0.0f : seconds + std::max(0.0f, dt);
            problem = raw;
        }
        bool settled() const { return !problem.empty() && seconds >= 10.0f; }
    };
    HealthSettle overlay_health_, headset_health_;
    std::string mic_warning_channel_;
    int cleaning_told_ = -3; // the user who gets or got that notice since the app opened
    int cleaning_toast_ = 0; // that notice, until it has been seen long enough
    Route system_from_ = Route::home;
    int theme_ = style::theme_id(); // the saved one, last read
    float system_idle_ = 0.0f; // seconds the system check has had no reason to stay
    hui::ui::ToastStack toasts_;
    bool quit_toast_shown_ = false;
    bool save_warning_shown_ = false;
    unsigned account_ = 0;
    Route route_ = Route::home;
    std::string seen_channel_, seen_message_, seen_sent_; // the open chat's newest message, on screen; as last reported
    float idle_ = 0.0f; // seconds without a button
    static constexpr float kIdleSeconds = 300.0f;
    Route settings_from_ = Route::home; // the screen Circle returns to from settings
    bool about_page_ = false; // the open welcome page came from Settings and leads back; settings_from_ stays as it was
    Route voice_from_ = Route::home; // the screen Circle returns to from the voice room
    std::string dismissed_ring_;     // a ring answered or declined: hidden until it ends
    std::string cued_ring_;          // the ring whose chime has played
    bool from_server_ = false; // the open chat came from a server's page
    bool reached_ready_ = false; // Discord was ready since the last sign-in or first connect
    // Confirm is ignored this long after Dcord comes back from the PS5 home screen, and after Home
    // first appears: a second press on the PS5's icon would otherwise answer or join something.
    static constexpr float kArrivalSeconds = 0.5f;
    float arrival_ = 0.0f;
    bool was_away_ = false;
    bool ignored_ = false; // the confirm held now was ignored
    bool quitting_ = false;    // the Quit question is up (Circle on Home)
    bool reinstall_quitting_ = false;
    bool card_up_ = false, app_settings_kept_ = false, taken_ = false; // keep_app_settings
    int sent_ = 0; // a number the core has not reported yet, 0 none
    float keep_wait_ = 0.0f, card_wait_ = 0.0f;
    bool overlay_prompt_ = false; // "Load the in-game overlay?" is up
    bool overlay_asked_ = false;  // asked once per app run
    float browser_cooldown_ = 0.0f;
    // The choice: Left and Right, Cross takes one. Browser: Cross opens it again, Circle goes back to the choice.
    // QR code: Cross goes to the browser, Square makes a new code, Circle goes back. Whose account: Cross keeps it,
    // Square refuses.
    void update_sign_in(const discord::Snapshot &s, const hui::InputFrame &input, hui::app::Feedback &feedback,
                        std::vector<discord::Request> &requests)
    {
        using hui::Action;
        using Kind = discord::Request::Kind;
        const bool cross = input.is_pressed(Action::confirm), square = input.is_pressed(Action::west),
                   back = input.is_pressed(Action::back);
        const auto ask = [&](Kind kind) {
            discord::Request request;
            request.kind = kind;
            request.content = s.login_name; // the account an answer is about
            requests.push_back(request);
            // Another way: the page is there at once, and asked twice it is the same.
            browser_cooldown_ = kind == Kind::browser_login || kind == Kind::link_login ? 0.5f : 3.0f;
        };
        bool heard = cross;
        if (s.login_confirm && !asked_whose_)
        {
            asked_whose_ = true;
            browser_cooldown_ = 0.8f; // a press meant for the page before is not an answer
            return;
        }
        if (s.login_confirm)
        {
            if (cross || square)
                ask(cross ? Kind::login_keep : Kind::login_other);
            heard = cross || square;
            way_chosen_ = false; // for the next account
        }
        else if (choosing_way())
        {
            // 0 and 1 side by side, 2 below them.
            const int to = way_focus_ == 2                             ? (input.nav == hui::Direction::up ? 0 : 2)
                           : kTheirsOffered && input.nav == hui::Direction::down ? 2
                           : input.nav == hui::Direction::left         ? 0
                           : input.nav == hui::Direction::right        ? 1
                                                                       : way_focus_;
            if (to != way_focus_)
            {
                way_focus_ = to;
                feedback.play(hui::audio::Cue::focus);
            }
            if (cross)
            {
                way_chosen_ = want_browser_ = way_focus_ != 1;
                want_theirs_ = way_focus_ == 2;
                if (!want_browser_) // the choice stays up until the core shows the code
                    ask(Kind::qr_login);
                else if (want_theirs_ || s.login_theirs)
                    ask(want_theirs_ ? Kind::browser_login : Kind::link_login);
            }
            else if (s.login_theirs) // gone back from it: the core must not go on reading the browser's sign-in
                ask(Kind::link_login);
        }
        else if (s.login_link)
        {
            want_browser_ |= cross;
            heard = cross || back;
            if (cross && s.login_theirs != want_theirs_) // the core did not hear it the first time
                ask(want_theirs_ ? Kind::browser_login : Kind::link_login);
            if (back)
                way_chosen_ = want_browser_ = false;
        }
        else if (s.login_browser) // the login of older versions
        {
            heard = cross || square || back;
            if (heard)
                ask(cross ? Kind::browser_login : Kind::browser_cancel);
        }
        else
        {
            heard = s.login_scanned ? back : cross || square || back; // mid-approval, only a new code
            if (cross && !captcha_shown_.empty()) // the check again, in the PS5's browser when it cannot open here
            {
                if (!context_.art.web_open(captcha_shown_))
                    ask(Kind::captcha_browser);
                feedback.play(hui::audio::Cue::select);
                return;
            }
            if (heard)
                ask(s.login_scanned || square ? Kind::qr_restart : Kind::link_login);
            if (heard && !s.login_scanned && !square)
            {
                way_chosen_ = want_browser_ = cross;
                way_focus_ = 0;
                want_theirs_ = false;
            }
        }
        if (heard)
            feedback.play(hui::audio::Cue::select);
        // Not in the same breath as a change of way: what the core said until now is about the one before.
        if (want_browser_ && s.login_link_ready && s.login_theirs == want_theirs_ && browser_cooldown_ == 0.0f)
        {
            want_browser_ = false;
            ask(Kind::link_browser);
        }
    }

    // Signed out, and neither the browser nor the QR code is picked yet.
    bool choosing_way() const { return !way_chosen_ && context_.snapshot.login_link; }
    bool way_chosen_ = false, want_browser_ = false; // want: opens as soon as the core waits for its answer
    bool want_theirs_ = false;                       // ... for the sign-in the browser itself has
    bool asked_whose_ = false;                       // the account question is up
    int way_focus_ = 0;                              // 0 the browser, 1 the QR code, 2 the browser's own sign-in
    std::string waiting_dm_; // a friend whose new DM is being made, opened when it lands
    // A call being joined or left: a spinner until the core says it is done, so the voice room
    // opens only once connected and Leave goes back only once out of the call.
    std::string joining_;          // the room or DM call being joined
    std::string join_error_;       // why it failed, shown until Circle
    bool leaving_ = false;
    bool joining_live_group_ = false;
    bool join_seen_ = false;       // the core showed this join under way (joining, connecting, securing)
    int reconnect_focus_ = 0;      // the Reconnecting card: 0 Retry now, 1 Settings
    float voice_wait_ = 0.0f;      // seconds since the join or leave was asked for
    // Banners at the top right, newest on top: DMs and mentions, and every server message
    // when that is on (Settings › Notifications). A message from a channel already shown
    // joins its banner (the count on the avatar) instead of stacking another.
    static constexpr float kBannerSeconds = 5.0f;
    static constexpr std::size_t kBannerMax = 4;
    struct Banner
    {
        discord::Notice notice;
        float time = 0.0f;
        float slot = -1.0f; // where it is drawn, easing to its place in the stack
        int count = 1;
    };
    std::vector<Banner> banners_;   // newest first
    std::uint64_t notice_seen_ = 0; // notices only come from live messages, so any new one is news

    bool setup_reconnecting() const
    {
        const auto &s = context_.snapshot;
        return !s.core_error.empty() || s.connection == discord::Connection::reconnecting;
    }

    void open_setup()
    {
        setup_open_ = true;
        setup_interrupted_ = false;
        setup_.enter(context_.snapshot, restart_seen_);
        if (setup_.waiting_restart()) context_.settings.golive_restart = true;
    }

    // Discord's captcha opens over the app by itself, once for each one asked, and goes when it
    // is answered or no longer wanted. True while it has the controller, until the buttons
    // that closed it are let go.
    bool update_captcha(const hui::InputFrame &input, float dt)
    {
        const auto &art = context_.art;
        const auto &s = context_.snapshot;
        if (!art.web_open || !art.web_poll || !art.web_close)
            return false;
        const std::string url = s.connection == discord::Connection::signing_in ? s.login_captcha : "";
        if (url != captcha_shown_)
        {
            art.web_close();
            if (!art.web_poll() && !s.in_background) // the last page first, and only with the app in front
            {
                captcha_shown_ = url;
                if (!url.empty())
                    art.web_open(url);
            }
        }
        // The pad comes back a little after the page has gone, with its button still down.
        if (art.web_poll() || (captcha_quiet_ > 0.0f && (input.held || input.pressed)))
            captcha_quiet_ = kArrivalSeconds;
        else
            captcha_quiet_ = std::max(0.0f, captcha_quiet_ - dt);
        return captcha_quiet_ > 0.0f;
    }
    float captcha_quiet_ = 0.0f;
    std::string captcha_shown_;

    bool update_setup(const hui::InputFrame &input, app::Feedback &feedback)
    {
        const auto &s = context_.snapshot;
        if (s.reinstall_needed) return false;
        const auto &d = s.voice.rp_dummy;
        bool resume = false;
        // Kept until the user shows as activated: the first lookups after a restart can fail.
        if (d.loaded && d.exists && d.activated && !d.restart_needed && context_.settings.golive_restart)
        {
            context_.settings.golive_restart = false;
            restart_seen_ = true;
            resume = !discord::golive_remote_play_ready(s);
        }
        if (!setup_open_)
        {
            if (!d.in_front && !resume) return false;
            open_setup();
            return true; // no input from the preceding screen
        }
        if (context_.close_requested) return true;
        if (setup_reconnecting())
        {
            setup_interrupted_ = true;
            if (input.is_pressed(Action::back))
            {
                if (d.in_front) context_.close_requested = true;
                else setup_open_ = false;
            }
            else if (input.is_pressed(Action::confirm))
            {
                discord::Request request;
                request.kind = discord::Request::Kind::reconnect;
                submit(request);
            }
            return true;
        }
        std::vector<discord::Request> requests;
        const hui::InputFrame idle{};
        const auto action = setup_.update(s, setup_interrupted_ ? idle : input, feedback, requests);
        setup_interrupted_ = false;
        for (const auto &request : requests) submit(request);
        if (setup_.waiting_restart()) context_.settings.golive_restart = true;
        if (action == GoLiveSetup::Action::close) context_.close_requested = true;
        if (action == GoLiveSetup::Action::back) setup_open_ = false;
        return true;
    }

    // A welcome page is in front: only over Home, or before the sign-in.
    bool welcoming() const
    {
        const auto connection = context_.snapshot.connection;
        return welcome_.page() != Welcome::Page::none && route_ == Route::home &&
               context_.snapshot.prefs_loaded && // not between two PS5 users
               (connection == discord::Connection::ready || connection == discord::Connection::reconnecting ||
                (connection == discord::Connection::signing_in && welcome_.page() == Welcome::Page::hello));
    }

    void update_welcome(const hui::InputFrame &input, float dt, app::Feedback &feedback, std::vector<discord::Request> &requests)
    {
        switch (welcome_.update(context_.snapshot, input, dt, context_.settings.reduced_motion, feedback, requests))
        {
        case Welcome::Event::started:
            welcomed_ = true; // the page stays up until the next one is there
            break;
        case Welcome::Event::quit:
            quitting_ = true;
            break;
        case Welcome::Event::setting: // Back from Settings returns to the page
            open_settings(feedback);
            settings_.open_at(welcome_.setting().section, welcome_.setting().id);
            break;
        case Welcome::Event::mentions: // the page is over, also when About opened it
            home_.show(HomeTab::mentions);
            about_page_ = false;
            fade_.snap(0.0f);
            break;
        case Welcome::Event::none: break;
        }
    }

    // Circle on a new install's system check, unless a fault holds it here.
    bool back_to_welcome() const
    {
        const discord::Snapshot &s = context_.snapshot;
        return !manual_system_ && welcomed_ && s.prefs_loaded && s.welcome == "new" &&
               s.connection == discord::Connection::signing_in && !discord::blocks(system_health());
    }

    void check_seen()
    {
        discord::Request request;
        request.kind = discord::Request::Kind::welcome_seen;
        request.value = 2;
        submit(request);
    }

    // The Quit question: Cross quits, Circle stays.
    void answer_quit(const hui::InputFrame &input, app::Feedback &feedback, std::vector<discord::Request> &requests)
    {
        if (input.is_pressed(Action::confirm))
        {
            discord::Request r;
            r.kind = discord::Request::Kind::quit;
            requests.push_back(r);
            feedback.play(hui::audio::Cue::select);
            quitting_ = false;
        }
        else if (input.is_pressed(Action::back))
        {
            quitting_ = false;
            feedback.play(hui::audio::Cue::modal_close);
        }
    }

    bool forced_system() const { return route_ == Route::system_check && !manual_system_; }

    void update_system_check(const discord::Health &health, const hui::InputFrame &input,
                             float dt, app::Feedback &feedback)
    {
        const auto action = system_check_.update(health, input, dt, feedback, setup_offered());
        if (action == SystemCheck::Action::recheck)
        {
            discord::Request request;
            request.kind = discord::Request::Kind::recheck_health;
            submit(request);
        }
        else if (action == SystemCheck::Action::setup)
            open_setup(); // over this screen; Back returns here
        else if (action == SystemCheck::Action::proceed)
        {
            if (context_.snapshot.welcome_check)
            {
                check_seen();
                version_checked_ = true;
            }
            if (!manual_system_)
            {
                health_acknowledged_ = true;
                health_required_ = false;
            }
            manual_system_ = false;
            route_ = return_from_system();
            fade_.snap(0.0f);
        }
    }

    Route return_from_system()
    {
        const auto &snapshot = context_.snapshot;
        const auto valid = [&](Route route) {
            if (route == Route::system_check)
                return false;
            if (route == Route::voice)
                return snapshot.voice.active();
            if (route == Route::server)
                return std::any_of(snapshot.guilds.begin(), snapshot.guilds.end(),
                    [&](const discord::Guild &guild) { return guild.id == server_.guild(); });
            if (route == Route::chat)
            {
                if (snapshot.no_access.count(chat_.channel()))
                    return false;
                if (chat_.dm())
                    return std::any_of(snapshot.recent.begin(), snapshot.recent.end(),
                        [&](const discord::Conversation &dm) { return dm.channel_id == chat_.channel(); });
                for (const auto &guild : snapshot.guilds)
                    for (const auto &channel : guild.channels)
                        if (channel.id == chat_.channel() && channel.kind != discord::ChannelKind::voice)
                            return true;
                return false;
            }
            return true;
        };
        // Settings and voice have their own Back routes; sanitize those too.
        if (!valid(voice_from_))
            voice_from_ = Route::home;
        if (!valid(settings_from_))
            settings_from_ = Route::home;
        return valid(system_from_) ? system_from_ : Route::home;
    }

    bool setup_offered() const
    {
        const auto &s = context_.snapshot;
        return !discord::golive_health(s).empty() && discord::golive_remote_play_offered(s) &&
               !discord::golive_remote_play_ready(s);
    }

    discord::Health system_health() const
    {
        const auto &snapshot = context_.snapshot;
        discord::Health health = snapshot.health;
        // A state-level startup failure must remain visible even if /api/health answers.
        health.checks.insert(health.checks.begin(), discord::core_health_check(
            snapshot.health.valid, snapshot.core_error));
        const auto audio = discord::audio_health(snapshot, overlay_health_.settled(), headset_health_.settled());
        health.checks.insert(health.checks.end(), audio.begin(), audio.end());
        const auto golive = discord::golive_health(snapshot);
        health.checks.insert(health.checks.end(), golive.begin(), golive.end());
        // Problems first, or the new rows hide below the fold; the rest keep their order.
        std::stable_sort(health.checks.begin(), health.checks.end(), [](const auto &l, const auto &r) {
            const auto rank = [](discord::HealthStatus status) {
                return status == discord::HealthStatus::block ? 0 : status == discord::HealthStatus::warn ? 1 : 2;
            };
            return rank(l.status) < rank(r.status);
        });
        return health;
    }

    void submit(const discord::Request &request)
    {
        if (request.kind == discord::Request::Kind::quit && !quit_toast_shown_)
        {
            quit_toast_shown_ = true;
            toasts_.push(hui::ui::StatusKind::info, T("Quitting Dcord"), T("This takes a few seconds."));
        }
        discord::Request owned = request;
        owned.account = context_.snapshot.account;
        if (owned.kind == discord::Request::Kind::welcome_seen) // for whoever saw it, also after a switch
            owned.user_id = std::to_string(context_.snapshot.welcome_user);
        if (owned.kind == discord::Request::Kind::set_pref && context_.snapshot.prefs.user >= -1)
            owned.user_id = std::to_string(context_.snapshot.prefs.user);
        context_.submit(owned);
    }

    void draw_toasts(app::Frame &frame) const
    {
        hui::ui::Canvas canvas{frame.overlay, context_.fonts};
        toasts_.draw(canvas);
    }

    // Viewers see the screen and "Notifications while streaming" is off.
    bool banners_hidden() const
    {
        const std::string &live = context_.snapshot.voice.broadcast;
        return (live == "starting" || live == "live") && !context_.snapshot.prefs.notify_live;
    }

    void update_banners(float dt, app::Feedback &feedback)
    {
        // The core sends no new ones during a stream (chat_set_private); this takes down those from just before.
        const bool hidden = banners_hidden();
        for (const discord::Notice &n : context_.snapshot.notices)
        {
            if (n.seq <= notice_seen_)
                continue;
            notice_seen_ = n.seq;
            const bool here = route_ == Route::chat && chat_.channel() == n.channel_id;
            if (here || hidden || context_.snapshot.connection != discord::Connection::ready)
                continue;
            Banner b;
            b.notice = n;
            for (auto it = banners_.begin(); it != banners_.end(); ++it)
                if (it->notice.channel_id == n.channel_id)
                {
                    b.slot = it->slot;
                    b.count = it->count + 1;
                    b.notice.for_me = n.for_me || it->notice.for_me;
                    banners_.erase(it);
                    break;
                }
            banners_.insert(banners_.begin(), b);
            if (banners_.size() > kBannerMax)
                banners_.pop_back();
            // Each kind its own chime: a DM, a mention a little higher, server chatter low and
            // soft. None in the quiet hours.
            // ponytail: one chime per message; a busy server with every message on is noisy,
            // rate-limit the soft chime if that bites.
            if (!n.quiet)
                feedback.play(hui::audio::Cue::notify, n.kind == 3 ? 1.0f : n.kind == 2 ? 1.2f : 0.85f, 0.0f,
                              n.kind == 1 ? 0.35f : 1.0f);
        }
        const float ease = context_.settings.reduced_motion ? 1.0f : std::min(1.0f, dt * 14.0f);
        for (std::size_t i = 0; i < banners_.size(); ++i)
        {
            banners_[i].time += dt;
            banners_[i].slot += (static_cast<float>(i) - banners_[i].slot) * ease;
        }
        std::erase_if(banners_, [hidden](const Banner &b) { return hidden || b.time >= kBannerSeconds; });
    }

    // Who wrote and where on the first line, the start of what on the second.
    void draw_banner(DrawList &list, const Banner &b) const
    {
        constexpr float kW = 660.0f, kH = 108.0f, kGap = 12.0f;
        const discord::Notice &n = b.notice;
        const float in = std::min(1.0f, b.time * 5.0f);
        const float out = std::min(1.0f, (kBannerSeconds - b.time) * 4.0f);
        const float t = std::clamp(std::min(in, out), 0.0f, 1.0f);
        const Rect r{1920.0f - style::kMargin - kW, 24.0f + b.slot * (kH + kGap), kW, kH};
        list.push_opacity(t);
        list.shadow(r, 22.0f, 40.0f, Color::rgb(0, 0.5f));
        list.rounded_rect(r, 22.0f, style::kRaisedHigh);
        list.rounded_rect({r.x, r.y + 18.0f, 4.0f, r.h - 36.0f}, 2.0f, n.for_me ? style::kAccent : style::kLine);
        avatar(list, ink_, n.author, r.x + 64.0f, r.cy(), 36.0f, false);
        if (b.count > 1)
            count_badge(list, ink_, b.count, r.x + 104.0f, r.cy() + 26.0f, 30.0f);
        const bool newest = &b == &banners_.front(); // the touchpad opens it
        const float text_x = r.x + 120.0f, text_w = r.w - 148.0f;
        const std::string title = fit(ink_.fonts.semibold, n.title, 25.0f, text_w * 0.5f);
        hui::ui::text(list, ink_.fonts.semibold, title, text_x, r.y + 46.0f, 25.0f, style::kText);
        const float title_w = ink_.fonts.semibold.measure(title, 25.0f) + 20.0f;
        const std::string place = n.place.empty() ? T("Direct message") : n.place;
        hui::ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, place, 21.0f, text_w - title_w),
                      r.x + r.w - 28.0f, r.y + 45.0f, 21.0f, style::kFaint, hui::gfx::Align::right);
        hui::ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, n.text, 23.0f, text_w - (newest ? 110.0f : 0.0f)),
                      text_x, r.y + 82.0f, 23.0f, style::kDim);
        if (newest)
        {
            const hui::ui::Hint open[] = {{hui::ui::Button::touchpad, T("Open")}};
            hui::ui::HintLayout layout;
            layout.size = 26.0f;
            layout.text_size = 19.0f;
            layout.cy = r.y + 75.0f;
            hui::ui::draw_hints(list, ink_.fonts, hint_glyphs(), open, 1, r.x + r.w - 28.0f, true, layout);
        }
        list.pop_opacity();
    }
    // Settings, reached from the current screen (Circle returns there).
    void open_settings(app::Feedback &feedback)
    {
        settings_.open();
        // A call opened from Settings leads back there: then Settings keeps its own way back, or Circle
        // would go round between the two.
        if (route_ == Route::voice && voice_from_ == Route::settings)
            about_page_ = false;
        else if (route_ != Route::settings && !(about_page_ && route_ == Route::home))
        {
            settings_from_ = route_;
            about_page_ = false; // ponytail: one way back is kept; the page under this screen then closes to Home
        }
        route_ = Route::settings;
        fade_.snap(0.0f);
        feedback.play(hui::audio::Cue::open);
    }
    // The voice room for channel, reached from the current screen (Circle returns there).
    void open_voice(const std::string &channel)
    {
        voice_.open(channel);
        if (route_ != Route::voice)
        {
            const Route from = manual_system_ && !version_check_ && route_ == Route::system_check ? Route::settings
                               : version_check_                                                     ? Route::home
                                                                                                    : route_;
            if (from != Route::settings || settings_from_ != Route::voice) // Settings was opened from the call
                voice_from_ = from;
        }
        route_ = Route::voice;
        fade_.snap(0.0f);
    }
    // The voice room for channel once we are connected to it; a spinner until then.
    void await_voice(const discord::Snapshot &s, const std::string &channel, bool live_group = false)
    {
        if (s.voice.state == discord::VoiceState::connected && s.voice.channel_id == channel)
        {
            open_voice(channel);
            return;
        }
        joining_ = channel;
        joining_live_group_ = live_group;
        join_error_.clear();
        join_seen_ = false;
        leaving_ = false;
        voice_wait_ = 0.0f;
    }
    void join_voice(const discord::Snapshot &s, const std::string &guild, const std::string &channel,
                    std::vector<discord::Request> &requests, bool allow_start = false)
    {
        if (request_voice(s, guild, channel, requests, allow_start))
            await_voice(s, channel, guild.empty() && !allow_start);
    }
    // While a join or leave is under way it has the input. Returns false when nothing is.
    bool update_voice_wait(const hui::InputFrame &input, float dt, app::Feedback &feedback,
                           std::vector<discord::Request> &requests)
    {
        if (joining_.empty() && !leaving_)
            return false;
        const discord::Voice &v = context_.snapshot.voice;
        voice_wait_ += dt;
        // The core's answer lands on a later voice poll, which waits behind whatever the client
        // is fetching (a DM's history): until the core shows this join under way, the state on
        // screen is the old one and says nothing about it.
        const bool under_way = v.state == discord::VoiceState::joining ||
                               v.state == discord::VoiceState::connecting || v.state == discord::VoiceState::securing;
        join_seen_ |= under_way;
        const bool settled = voice_wait_ > 1.5f;
        if (settled && !join_seen_ && joining_live_group_ && !joining_.empty() && join_error_.empty() &&
            live_join_ended(context_.snapshot, joining_))
        {
            joining_.clear(); // the call ended while the request was queued
            return true;
        }
        if (!joining_.empty() && v.state == discord::VoiceState::connected && v.channel_id == joining_)
        {
            open_voice(joining_); // connected, even after a failure was shown: the call is up
            joining_.clear();
            join_error_.clear();
            feedback.play(hui::audio::Cue::open);
        }
        else if (!join_error_.empty())
        {
            if (input.is_pressed(Action::back) || input.is_pressed(Action::confirm))
            {
                // The card said why: do not keep the core's failure on show as "Voice lost".
                if (v.state == discord::VoiceState::error)
                {
                    discord::Request r;
                    r.kind = discord::Request::Kind::voice_dismiss;
                    requests.push_back(r);
                }
                joining_.clear();
                join_error_.clear();
                feedback.play(hui::audio::Cue::modal_close);
            }
        }
        else if (!joining_.empty())
        {
            if (join_seen_ && v.state == discord::VoiceState::connected && v.channel_id != joining_)
            {
                // A switch Discord refused: the core stayed in the call we were in.
                join_error_ = Tf("Discord did not confirm that channel. You are still in {0}.",
                                 {room_title(context_.snapshot, v.channel_id)});
                feedback.play(hui::audio::Cue::error);
            }
            else if ((v.state == discord::VoiceState::error && (join_seen_ || voice_wait_ > 8.0f)) ||
                     (v.state == discord::VoiceState::idle && join_seen_) || voice_wait_ > 30.0f)
            {
                join_error_ = v.state == discord::VoiceState::error && !v.error.empty()
                                  ? v.error
                                  : T("The call did not connect. Try again in a moment.");
                if (v.active() && v.channel_id == joining_) // timed out half-way: do not leave it hanging
                {
                    discord::Request r;
                    r.kind = discord::Request::Kind::voice_leave;
                    requests.push_back(r);
                }
                feedback.play(hui::audio::Cue::error);
            }
            else if (input.is_pressed(Action::back)) // changed our mind: leave what was started
            {
                discord::Request r;
                r.kind = discord::Request::Kind::voice_leave;
                requests.push_back(r);
                joining_.clear();
                leaving_ = true;
                voice_wait_ = 0.0f;
                feedback.play(hui::audio::Cue::back);
            }
        }
        else if ((settled && !v.active()) || voice_wait_ > 10.0f)
        {
            leaving_ = false;
            if (route_ == Route::voice)
            {
                route_ = voice_from_;
                fade_.snap(0.0f);
            }
        }
        return true;
    }
    hui::tween::Spring fade_;
    float time_ = 0.0f;
};

} // namespace

} // namespace screens

namespace hui::app
{

namespace
{
std::unique_ptr<Concept> make_app(Context &context)
{
    return std::make_unique<screens::DiscordApp>(context);
}
constexpr ConceptFactory kRegistry[] = {make_app};
} // namespace

std::span<const ConceptFactory> concept_registry()
{
    return kRegistry;
}

} // namespace hui::app
