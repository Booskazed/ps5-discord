// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "discord/request.hpp"
#include "screens/draw.hpp"

namespace screens
{
void request_pairing(std::vector<discord::Request> &requests, const std::string &user,
                     const std::string &pin = {});

class PairPin
{
  public:
    void reset();
    bool update(const hui::InputFrame &input, hui::ui::Feedback &feedback, const std::string &user,
                std::vector<discord::Request> &requests);
    void draw(const Ink &ink, DrawList &list, Rect card, bool sent) const;

  private:
    int pin_[8] = {};
    int pin_at_ = 0;
};
} // namespace screens
