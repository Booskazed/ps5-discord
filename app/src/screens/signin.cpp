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

// The browser may be signed in to someone else's account: nothing is saved before the answer.
void draw_account_question(DrawList &list, const Ink &ink, const discord::Snapshot &s)
{
    const Rect box{510.0f, 270.0f, 900.0f, 480.0f};
    list.shadow(box, 28.0f, 50.0f, Color::rgb(0, 0.45f));
    list.rounded_rect(box, 28.0f, kRaised);
    const char *title = T("Is this your account?"), *keep = T("Continue"), *other = T("Use another account");
    ui::text(list, ink.fonts.regular, title, box.cx(), box.y + 90.0f,
             fit_size(ink.fonts.regular, title, 34.0f, box.w - 100.0f), kDim, gfx::Align::center);
    const std::size_t at = s.login_name.rfind(" @"); // the display name, then the username that is theirs alone
    const std::string name = s.login_name.substr(0, at), own = at == std::string::npos ? "" : s.login_name.substr(at + 1);
    ui::text(list, ink.fonts.display, fit(ink.fonts.display, name, 58.0f, box.w - 100.0f), box.cx(), box.y + 172.0f, 58.0f,
             kText, gfx::Align::center);
    ui::text(list, ink.fonts.semibold, fit(ink.fonts.semibold, own, 30.0f, box.w - 100.0f), box.cx(), box.y + 218.0f, 30.0f,
             kDim, gfx::Align::center);
    ui::paragraph(list, ink.fonts.regular, T("Dcord will use this Discord account for this PS5 user."), box.cx(),
                  box.y + 272.0f, 27.0f, box.w - 120.0f, 38.0f, kDim, 3, gfx::Align::center);
    const Rect button{box.x + 60.0f, box.y + 370.0f, box.w - 120.0f, 66.0f};
    list.rounded_rect(button, 18.0f, kAccent);
    ui::text(list, ink.fonts.semibold, keep, button.cx(), button.y + 44.0f, 32.0f, kOnAccent, gfx::Align::center);
    const ui::Hint hints[] = {{ui::Button::cross, keep}, {ui::Button::square, other}, {ui::Button::triangle, T("Quit")}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    ui::draw_hints(list, ink.fonts, hint_glyphs(), hints, 3, 1920.0f - kMargin, true, layout);
}

// A browser window with a sign-in form.
void browser_picture(DrawList &list, float cx, float cy, Color line, Color accent)
{
    const Rect w{cx - 190.0f, cy - 120.0f, 380.0f, 240.0f};
    list.bordered_rect(w, 22.0f, kGround, 5.0f, line);
    list.rounded_rect({w.x, w.y + 48.0f, w.w, 5.0f}, 0.0f, line);
    for (int i = 0; i < 3; ++i)
        list.circle(w.x + 30.0f + i * 22.0f, w.y + 26.0f, 6.5f, line);
    list.rounded_rect({w.x + 104.0f, w.y + 15.0f, w.w - 130.0f, 22.0f}, 11.0f, line.with_alpha(0.45f));
    for (int i = 0; i < 2; ++i)
        list.rounded_rect({cx - 110.0f, w.y + 78.0f + i * 44.0f, 220.0f, 30.0f}, 9.0f, line.with_alpha(0.45f));
    list.rounded_rect({cx - 110.0f, w.y + 172.0f, 220.0f, 34.0f}, 9.0f, accent);
}

// The three corners and some modules of a QR code: a sign for one, not a code to scan.
void qr_picture(DrawList &list, float cx, float cy, Color line, Color accent)
{
    const float m = 11.0f, x = cx - 10.5f * m, y = cy - 10.5f * m;
    for (int k = 0; k < 3; ++k)
    {
        const float ox = x + (k == 1 ? 14 : 0) * m, oy = y + (k == 2 ? 14 : 0) * m;
        list.bordered_rect({ox, oy, 7 * m, 7 * m}, 12.0f, kGround.with_alpha(0.0f), m, line);
        list.rounded_rect({ox + 2 * m, oy + 2 * m, 3 * m, 3 * m}, 6.0f, accent);
    }
    for (int r = 0; r < 21; ++r)
        for (int c = 0; c < 21; ++c)
            if (((r > 7 && c > 7) || (r > 7 && r < 13) || (c > 7 && c < 13)) && (r * 7 + c * 11 + r * c) % 5 < 2)
                list.rounded_rect({x + c * m, y + r * m, m - 1.0f, m - 1.0f}, 2.0f, line);
}

// Behind the browser: seen while it opens, and when it was closed without a sign-in.
void draw_browser_wait(DrawList &list, const Ink &ink, const discord::Snapshot &s, float time)
{
    const Rect box{460.0f, 170.0f, 1000.0f, 700.0f};
    card(list, box, 32.0f);
    browser_picture(list, box.cx(), box.y + 180.0f, kText, kAccent);
    const char *title = T("Finish signing in"), *open = T("Open Discord again");
    const float size = fit_size(ink.fonts.display, title, 54.0f, box.w - 220.0f);
    ui::text(list, ink.fonts.display, title, box.cx(), box.y + 390.0f, size, kText, gfx::Align::center);
    spinner(list, box.cx() - ink.fonts.display.measure(title, size) * 0.5f - 50.0f, box.y + 372.0f, 20.0f, time);
    ui::paragraph(list, ink.fonts.regular, s.login_note.empty() ? T("Closed the browser too soon? Open it again.") : T(s.login_note),
                  box.cx(), box.y + 450.0f, 29.0f, box.w - 160.0f, 40.0f, kDim, 3, gfx::Align::center);
    const Rect button{box.x + 60.0f, box.y + 580.0f, box.w - 120.0f, 70.0f};
    list.rounded_rect(button, 18.0f, kAccent);
    ui::text(list, ink.fonts.semibold, open, button.cx(), button.y + 46.0f, 32.0f, kOnAccent, gfx::Align::center);
    const ui::Hint hints[] = {
        {ui::Button::cross, T("Open again")}, {ui::Button::triangle, T("Quit")}, {ui::Button::circle, T("Back")}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    ui::draw_hints(list, ink.fonts, hint_glyphs(), hints, 3, 1920.0f - kMargin, true, layout);
}

} // namespace

void draw_sign_in_choice(DrawList &list, const Ink &ink, const discord::Snapshot &s, int focus)
{
    paint_page(list);
    const float left = 104.0f, gap = 48.0f, w = (1920.0f - 2 * left - gap) * 0.5f;
    ui::text(list, ink.fonts.display, T("Sign in to Discord"), left, 146.0f, 66.0f, kText);
    // The refusal or network problem of the last try.
    if (!s.login_note.empty())
        ui::text(list, ink.fonts.regular, T(s.login_note), left, 196.0f,
                 fit_size(ink.fonts.regular, T(s.login_note), 28.0f, 1920.0f - 2 * left), kAccentInk);
    const char *titles[] = {T("Browser login"), T("Scan a QR code")};
    const char *texts[] = {T("Type your email and password on Discord's website, here on your TV."),
                           T("Scan with the Discord app on your phone, then approve. No typing needed.")};
    for (int i = 0; i < 2; ++i)
    {
        const bool on = i == focus;
        const Rect r{left + i * (w + gap), 232.0f, w, 612.0f};
        card(list, r, 32.0f, on ? kRaisedHigh : kRaised);
        (i ? qr_picture : browser_picture)(list, r.cx(), r.y + 200.0f, on ? kText : kDim, kAccent);
        ui::text(list, ink.fonts.display, titles[i], r.cx(), r.y + 434.0f, fit_size(ink.fonts.display, titles[i], 54.0f, w - 80.0f),
                 kText, gfx::Align::center);
        ui::paragraph(list, ink.fonts.regular, texts[i], r.cx(), r.y + 490.0f, 30.0f, w - 140.0f, 42.0f, kDim, 3,
                      gfx::Align::center);
        if (i == 0)
        {
            const char *best = T("Recommended");
            const float tw = ink.fonts.semibold.measure(best, 24.0f) + 44.0f;
            const Rect pill{r.x + r.w - tw - 28.0f, r.y + 28.0f, tw, 46.0f};
            list.rounded_rect(pill, 23.0f, kAccent);
            ui::text(list, ink.fonts.semibold, best, pill.cx(), pill.cy() + 9.0f, 24.0f, kOnAccent, gfx::Align::center);
        }
        if (on)
            focus_outline(list, r, 32.0f, 1.0f);
    }
    // For whom the first way does not last: the sign-in of the browser itself, as in older versions.
    if constexpr (kTheirsOffered)
    {
        const char *other = T("Use the PS5 browser's sign-in");
        const Rect small{left, 872.0f, ink.fonts.semibold.measure(other, 25.0f) + 56.0f, 52.0f};
        list.rounded_rect(small, 16.0f, focus == 2 ? kRaisedHigh : kRaised);
        ui::text(list, ink.fonts.semibold, other, small.cx(), small.cy() + 9.0f, 25.0f, focus == 2 ? kText : kDim, gfx::Align::center);
        if (focus == 2)
        {
            focus_outline(list, small, 16.0f, 1.0f);
            const char *both = T("Signing out of Discord in Dcord also signs you out in the PS5 browser, and the other way round.");
            ui::text(list, ink.fonts.regular, both, left, 962.0f, fit_size(ink.fonts.regular, both, 24.0f, 1920.0f - 2 * left), kDim);
        }
    }
    ui::text(list, ink.fonts.regular, T("Unofficial client  ·  sign in directly with Discord"), left, 1010.0f, 25.0f, kFaint);
    const ui::Hint hints[] = {{ui::Button::cross, T("Select")}, {ui::Button::triangle, T("Quit")}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    ui::draw_hints(list, ink.fonts, hint_glyphs(), hints, 2, 1920.0f - kMargin, true, layout);
}

void draw_sign_in(DrawList &list, const Ink &ink, const discord::Snapshot &s, float time)
{
    paint_page(list);
    if (s.login_confirm)
        return draw_account_question(list, ink, s);
    if ((s.login_browser || s.login_link) && !s.login_key_problem)
        return draw_browser_wait(list, ink, s, time);
    const float left = 104.0f;
    const bool captcha = !s.login_captcha.empty();
    // The sign-in stopped: the reason takes the code's place.
    const bool stopped = s.login_key_problem || s.login_refused;
    const char *title = captcha ? T("One more check") : T("Sign in with your phone");
    ui::text(list, ink.fonts.display, title, left, 250.0f, fit_size(ink.fonts.display, title, 66.0f, 960.0f), kText);
    const char *qr_steps[] = {T("Open Discord on your phone"), T("Settings  ›  Scan QR Code"), T("Approve the login")};
    const char *captcha_steps[] = {T("Open the check"), T("Complete the check"),
                                   T("Dcord signs you in automatically")};
    const char *const *steps = captcha ? captcha_steps : qr_steps;
    for (int i = 0; i < 3; ++i)
    {
        const float cy = 370.0f + i * 128.0f;
        list.circle(left + 52.0f, cy, 52.0f, kRaised);
        ui::text(list, ink.fonts.semibold, std::to_string(i + 1), left + 52.0f, cy + 16.0f, 44.0f, kDim,
                 gfx::Align::center);
        ui::text(list, ink.fonts.semibold, steps[i], left + 150.0f, cy + 15.0f,
                 fit_size(ink.fonts.semibold, steps[i], 42.0f, 850.0f), kText);
    }
    if (!stopped)
    {
        const Rect status{left, 742.0f, 940.0f, 108.0f};
        card(list, status, 22.0f);
        spinner(list, status.x + 66.0f, status.cy(), 26.0f, time);
        if (!s.login_note.empty() && !s.login_scanned)
            ui::paragraph(list, ink.fonts.regular, T(s.login_note), status.x + 120.0f, status.y + 34.0f, 22.0f,
                          status.w - 150.0f, 28.0f, captcha ? kDim : kAccentInk, 3, gfx::Align::left);
        else
        {
            const char *line = s.login_scanned ? T("Scanned. Approve the login on your phone.")
                                               : T("Waiting for scan…");
            ui::text(list, ink.fonts.regular, line, status.x + 120.0f, status.cy() + 12.0f,
                     fit_size(ink.fonts.regular, line, 33.0f, status.w - 150.0f), kDim);
        }
    }
    if (!s.login_scanned) // mid-approval, Cross would throw the phone's login away
    {
        ui::text(list, ink.fonts.regular,
                 captcha ? T("Closed the check too soon?") : T("Having trouble with the QR code?"),
                 left, 890.0f, 25.0f, kDim);
        const Rect alternative{left, 908.0f, 940.0f, 66.0f};
        list.rounded_rect(alternative, 18.0f, kAccent);
        ui::text(list, ink.fonts.semibold, captcha ? T("Open the check") : T("Try browser login"),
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
        if (stopped)
            ui::paragraph(list, ink.fonts.regular, T(s.login_note), card.x + 70.0f, card.cy() - 60.0f,
                          30.0f, card.w - 140.0f, 40.0f, Color::rgb(0x111111), 5, gfx::Align::left);
        else
            spinner(list, card.cx(), card.cy(), 46.0f, time);
    }

    const ui::Hint qr_hints[] = {
        {ui::Button::cross, captcha ? T("Open check") : T("Browser login")}, {ui::Button::square, T("New QR")}, {ui::Button::triangle, T("Quit")},
        {ui::Button::circle, T("Back")}};
    const ui::Hint scanned_hint[] = {{ui::Button::triangle, T("Quit")}, {ui::Button::circle, T("New QR")}};
    const ui::Hint *hints = s.login_scanned ? scanned_hint : qr_hints;
    const int hint_count = s.login_scanned ? 2 : 4;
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
