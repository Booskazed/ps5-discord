// ps5-discord - Before the account is ready: sign in with the phone (framework
// frame 01) and the waiting / reconnecting card (frame 12).
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "screens/signin.hpp"

#include <cmath>

#include "screens/style.hpp"
#include "ui/glyphs.hpp"
#include "core/i18n.hpp"

namespace screens
{

namespace
{

using namespace style;
namespace gfx = hui::gfx;
namespace ui = hui::ui;

} // namespace

void draw_sign_in(DrawList &list, const Ink &ink, const discord::Snapshot &s, float time)
{
    paint_page(list);
    const float left = 104.0f;
    const char *title = s.login_browser ? T("Finish signing in") : T("Sign in with your phone");
    ui::text(list, ink.fonts.display, title, left, 250.0f, fit_size(ink.fonts.display, title, 66.0f, 960.0f), kText);
    const char *qr_steps[] = {T("Open Discord on your phone"), T("Settings  ›  Scan QR Code"), T("Approve the login")};
    const char *browser_steps[] = {T("Sign in on Discord's website"), T("Complete any verification"), T("Close browser to return here")};
    const char *const *steps = s.login_browser ? browser_steps : qr_steps;
    for (int i = 0; i < 3; ++i)
    {
        const float cy = 370.0f + i * 128.0f;
        list.circle(left + 52.0f, cy, 52.0f, kRaised);
        ui::text(list, ink.fonts.semibold, std::to_string(i + 1), left + 52.0f, cy + 16.0f, 44.0f, kDim,
                 gfx::Align::center);
        ui::text(list, ink.fonts.semibold, steps[i], left + 150.0f, cy + 15.0f, 42.0f, kText);
    }
    if (!s.login_key_problem)
    {
        const Rect status{left, 742.0f, 940.0f, 108.0f};
        card(list, status, 22.0f);
        spinner(list, status.x + 66.0f, status.cy(), 26.0f, time);
        if (!s.login_note.empty() && !s.login_scanned)
            ui::paragraph(list, ink.fonts.regular, T(s.login_note), status.x + 120.0f, status.y + 34.0f, 22.0f,
                          status.w - 150.0f, 28.0f, s.login_browser ? kDim : kAccentInk, 3, gfx::Align::left);
        else
        {
            const char *line = s.login_scanned ? T("Scanned. Approve the login on your phone.") : T("Waiting for scan…");
            ui::text(list, ink.fonts.regular, line, status.x + 120.0f, status.cy() + 12.0f,
                     fit_size(ink.fonts.regular, line, 33.0f, status.w - 150.0f), kDim);
        }
    }
    if (!s.login_scanned) // mid-approval, Cross would throw the phone's login away
    {
        ui::text(list, ink.fonts.regular,
                 s.login_browser ? T("Closed the browser too soon? Open it again.") : T("Having trouble with the QR code?"),
                 left, 890.0f, 25.0f, kDim);
        const Rect alternative{left, 908.0f, 940.0f, 66.0f};
        list.rounded_rect(alternative, 18.0f, kAccent);
        ui::text(list, ink.fonts.semibold, s.login_browser ? T("Open Discord again") : T("Try browser login"),
                 alternative.cx(), alternative.y + 44.0f, 32.0f, kOnAccent, gfx::Align::center);
    }
    ui::text(list, ink.fonts.regular, T("Unofficial client  ·  sign in directly with Discord"), left, 1000.0f,
             25.0f, kFaint);

    // The QR card: the core's code, drawn module by module.
    const Rect card{1144.0f, 128.0f, 700.0f, 700.0f};
    list.rounded_rect(card, 28.0f, Color::rgb(0xffffff));
    const float c = 54.0f, w = 6.0f; // corner marks
    for (int k = 0; k < 4; ++k)
    {
        const float x = (k & 1) ? card.x + card.w - 40.0f - c : card.x + 40.0f;
        const float y = (k & 2) ? card.y + card.h - 40.0f - c : card.y + 40.0f;
        const float hx = (k & 1) ? x + c - w : x;
        const float vy = (k & 2) ? y + c - w : y;
        list.rounded_rect({x, vy, c, w}, w * 0.5f, kAccent);
        list.rounded_rect({hx, y, w, c}, w * 0.5f, kAccent);
    }
    const int n = s.login_qr_size;
    if (n > 0 && static_cast<int>(s.login_qr.size()) >= n * n && !s.login_scanned)
    {
        const float area = card.w - 150.0f;
        const float m = std::floor(area / n);
        const float ox = card.x + (card.w - m * n) * 0.5f;
        const float oy = card.y + (card.h - m * n) * 0.5f;
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
                if (s.login_qr[static_cast<std::size_t>(y * n + x)] == '1')
                    list.rounded_rect({ox + x * m, oy + y * m, m + 0.5f, m + 0.5f}, 0.0f, Color::rgb(0x111111));
    }
    else
    {
        if (s.login_key_problem)
            ui::paragraph(list, ink.fonts.regular, T(s.login_note), card.x + 70.0f, card.cy() - 60.0f,
                          30.0f, card.w - 140.0f, 40.0f, Color::rgb(0x111111), 5, gfx::Align::left);
        else
            spinner(list, card.cx(), card.cy(), 46.0f, time);
    }

    const ui::Hint browser_hints[] = {
        {ui::Button::cross, T("Open again")}, {ui::Button::square, T("Cancel")}, {ui::Button::circle, T("Back")}};
    const ui::Hint qr_hints[] = {{ui::Button::cross, T("Browser login")}, {ui::Button::circle, T("New QR")}};
    const ui::Hint *hints = s.login_browser ? browser_hints : s.login_scanned ? qr_hints + 1 : qr_hints;
    const int hint_count = s.login_browser ? 3 : s.login_scanned ? 1 : 2;
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    ui::draw_hints(list, ink.fonts, hint_glyphs(), hints, hint_count, 1920.0f - kMargin, true, layout);
}

void draw_waiting(DrawList &list, const Ink &ink, const discord::Snapshot &s, float time)
{
    paint_page(list);
    const Rect card{560.0f, 330.0f, 800.0f, 400.0f};
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.45f));
    list.rounded_rect(card, 28.0f, kRaised);
    spinner(list, card.cx(), card.y + 110.0f, 44.0f, time);
    const char *title = !s.waiting_title.empty()                                ? s.waiting_title.c_str()
                        : s.connection == discord::Connection::connecting   ? T("Connecting…")
                        : s.connection == discord::Connection::reconnecting ? T("Reconnecting…")
                                                                            : T("Starting…");
    ui::text(list, ink.fonts.display, title, card.cx(), card.y + 236.0f,
             fit_size(ink.fonts.display, title, 50.0f, card.w - 60.0f), kText, gfx::Align::center);
    // The core's note says why Discord cannot be reached (no network, DNS down).
    const std::string line = !s.status_message.empty() ? T(s.status_message)
                             : !s.login_note.empty()    ? T(s.login_note)
                             : s.connection == discord::Connection::reconnecting
                                 ? std::string(T("Lost connection to Discord. Trying again."))
                                 : std::string(T("Opening your Discord session."));
    ui::paragraph(list, ink.fonts.regular, line, card.cx(), card.y + 296.0f, 27.0f, card.w - 100.0f, 38.0f, kDim, 3,
                  gfx::Align::center);
}

void draw_reconnecting(DrawList &list, const Ink &ink, const discord::Snapshot &s, float time, int focus, bool setup)
{
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kScrim.with_alpha(0.74f));
    list.rounded_rect({0, 1000, 1920, 80}, 0.0f, kVeiled); // the screen's own hints do nothing now
    const Rect card{530.0f, 300.0f, 860.0f, 470.0f};
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 28.0f, kRaised);
    spinner(list, card.cx(), card.y + 100.0f, 44.0f, time);
    ui::text(list, ink.fonts.display, T("Reconnecting…"), card.cx(), card.y + 222.0f,
             fit_size(ink.fonts.display, T("Reconnecting…"), 50.0f, card.w - 60.0f), kText, gfx::Align::center);
    // One line of what is wrong, one quiet line of progress: nothing to read twice.
    std::string line = !s.status_message.empty() ? T(s.status_message)
                       : !s.login_note.empty()   ? T(s.login_note)
                                                 : std::string(T("Connection to Discord lost."));
    ui::text(list, ink.fonts.regular, fit(ink.fonts.regular, line, 28.0f, card.w - 100.0f), card.cx(),
             card.y + 278.0f, 28.0f, kText, gfx::Align::center);
    std::string muted = s.reconnect_attempt > 0 ? Tf("Attempt {0}", {std::to_string(s.reconnect_attempt)}) : std::string();
    if (s.voice.active())
        muted += (muted.empty() ? "" : " · ") + std::string(T("Your call will resume"));
    if (!muted.empty())
        ui::text(list, ink.fonts.regular, fit(ink.fonts.regular, muted, 23.0f, card.w - 100.0f), card.cx(),
                 card.y + 326.0f, 23.0f, kDim, gfx::Align::center);
    // The focused button is the accent one (accent marks focus only).
    const char *labels[] = {T("Retry now"), T("Settings")};
    // Setup may belong to the managed user, who cannot open account settings.
    for (int i = 0; i < (setup ? 1 : 2); ++i)
    {
        const Rect b{card.cx() - (setup ? 140.0f : 290.0f) + i * 300.0f, card.y + 370.0f, 280.0f, 66.0f};
        const bool on = i == focus;
        list.rounded_rect(b, 33.0f, on ? kAccent : kRaisedHigh);
        ui::text(list, ink.fonts.semibold, labels[i], b.cx(), b.cy() + 9.0f,
                 fit_size(ink.fonts.semibold, labels[i], 26.0f, b.w - 40.0f), on ? kOnAccent : kText,
                 gfx::Align::center);
        if (on)
            focus_outline(list, b, 33.0f, 1.0f);
    }
    const ui::Hint hints[] = {{ui::Button::cross, T("Select")},
                              {ui::Button::circle, s.voice.rp_dummy.in_front ? T("Close") : T("Back")}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    ui::draw_hints(list, ink.fonts, hint_glyphs(true), hints, setup ? 2 : 1, 1920.0f - kMargin, true, layout);
}

} // namespace screens
