// ps5-discord - Before sign-in: check the console and core.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "discord/health.hpp"
#include "screens/draw.hpp"

namespace screens
{

// The caller owns polling, rechecks and routing; this screen only reads its health.
// Left/Right choose a button; Up/Down scroll every row and its complete detail.
class SystemCheck
{
  public:
    enum class Action : std::uint8_t
    {
        none,
        recheck,
        proceed,
        setup, // open the Remote Play guide
    };

    explicit SystemCheck(const Ink &ink) : ink_(ink)
    {
    }
    void enter();
    // setup: Go Live needs Remote Play, so offer its guide beside Continue.
    Action update(const discord::Health &health, const hui::InputFrame &input, float dt,
                  hui::ui::Feedback &feedback, bool setup = false);
    // circle: what Circle does here.
    void draw(const discord::Health &health, DrawList &list, const char *circle = T("Quit"), bool setup = false) const;

  private:
    const Ink &ink_;
    int focus_ = 0; // 0 Check again, 1 Continue, 2 Set up Remote Play
    bool could_continue_ = false;
    float scroll_ = 0.0f;
    float time_ = 0.0f;
};

} // namespace screens
