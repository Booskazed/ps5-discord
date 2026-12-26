// SPDX-License-Identifier: AGPL-3.0-or-later
#include "screens/pair_pin.hpp"
#include "core/i18n.hpp"
#include "screens/style.hpp"
#include <algorithm>

namespace screens
{
using namespace style;
namespace gfx = hui::gfx;
namespace ui = hui::ui;
using hui::Action;
using hui::Direction;

void request_pairing(std::vector<discord::Request> &requests, const std::string &user, const std::string &pin)
{
    discord::Request r;
    r.kind = discord::Request::Kind::remoteplay_pair;
    r.user_id = user;
    r.content = pin;
    requests.push_back(r);
}

void PairPin::reset()
{
    std::fill(std::begin(pin_), std::end(pin_), -1);
    pin_at_ = 0;
}

bool PairPin::update(const hui::InputFrame &input, ui::Feedback &feedback, const std::string &user,
                     std::vector<discord::Request> &requests)
{
    for (char c : input.typed) // a hardware keyboard types the digits straight in
    {
        if (c >= '0' && c <= '9')
        {
            pin_[pin_at_] = c - '0';
            pin_at_ = std::min(7, pin_at_ + 1);
        }
        else if (c == '\b')
        {
            if (pin_[pin_at_] < 0 && pin_at_ > 0)
                --pin_at_;
            pin_[pin_at_] = -1;
        }
    }
    if (input.nav == Direction::up || input.nav == Direction::down)
    {
        const int step = input.nav == Direction::up ? 1 : 9;
        pin_[pin_at_] = pin_[pin_at_] < 0 ? 0 : (pin_[pin_at_] + step) % 10;
        feedback.play(hui::audio::Cue::slider);
    }
    if (input.nav == Direction::left || input.nav == Direction::right)
    {
        const int next = pin_at_ + (input.nav == Direction::right ? 1 : -1);
        if (next >= 0 && next < 8)
        {
            pin_at_ = next;
            feedback.play(hui::audio::Cue::focus);
        }
        else
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
    }
    if (input.is_pressed(Action::confirm))
    {
        std::string pin;
        for (int d : pin_)
            if (d >= 0)
                pin += static_cast<char>('0' + d);
        if (pin.size() == 8)
        {
            request_pairing(requests, user, pin);
            feedback.play(hui::audio::Cue::select);
            return true;
        }
        else
            feedback.play(hui::audio::Cue::error);
    }
    return false;
}

void PairPin::draw(const Ink &ink, DrawList &list, Rect card, bool sent) const
{
    const float left = card.x + 58.0f;
    ui::text(list, ink.fonts.regular, T("1. Open Settings > System > Remote Play > Link Device."), left,
             card.y + 150.0f, 26.0f, kDim);
    ui::text(list, ink.fonts.regular, T("2. Enter the 8-digit number. Use Up and Down to change a digit."), left,
             card.y + 190.0f, 26.0f, kDim);
    constexpr float kBox = 84.0f, kGap = 20.0f;
    const float x0 = card.cx() - (8 * kBox + 7 * kGap + 24.0f) * 0.5f;
    for (int i = 0; i < 8; ++i)
    {
        const float x = x0 + i * (kBox + kGap) + (i >= 4 ? 24.0f : 0.0f);
        const Rect b{x, card.y + 250.0f, kBox, 108.0f};
        list.rounded_rect(b, 16.0f, kRaisedHigh);
        if (pin_[i] >= 0)
            ui::text(list, ink.fonts.display, std::string(1, static_cast<char>('0' + pin_[i])), b.cx(),
                     b.y + 76.0f, 56.0f, kText, gfx::Align::center);
        if (i == pin_at_ && !sent)
            focus_outline(list, b, 16.0f, 1.0f);
    }
}

} // namespace screens
