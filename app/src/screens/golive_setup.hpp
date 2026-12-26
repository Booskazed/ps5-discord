// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "discord/golive_setup.hpp"
#include "screens/pair_pin.hpp"

namespace screens
{
class GoLiveSetup
{
  public:
    enum class Action { none, back, close };
    explicit GoLiveSetup(const Ink &ink) : ink_(ink) {}
    void enter(const discord::Snapshot &s, bool restarted = false);
    Action update(const discord::Snapshot &s, const hui::InputFrame &input, hui::ui::Feedback &feedback,
                  std::vector<discord::Request> &requests);
    void draw(const discord::Snapshot &s, DrawList &list) const;
    bool waiting_restart() const { return page_ == discord::SetupPage::restart; }

  private:
    const Ink &ink_;
    discord::SetupPage page_ = discord::SetupPage::checking;
    bool show_restart_ = false;
    bool confirm_ = false, entering_pin_ = false;
    bool locked_ = false;
    int focus_ = 0;
    PairPin pin_;
    std::string target_;
    std::uint64_t pair_poll_ = 0;
    bool pair_sent_ = false;
    bool enable_sent_ = false, enabling_ = false;
};
} // namespace screens
