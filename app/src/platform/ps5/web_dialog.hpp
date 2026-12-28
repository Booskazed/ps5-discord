// ps5-discord - A web page over the app, in the console's own dialog (Discord's captcha).
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <string>

namespace hui::ps5
{

class WebDialog
{
  public:
    // Shows the page over the app; false if the system refused (or one is still up).
    bool open(int user_id, const std::string &url);
    // Asks for the page to go. poll() says when it has.
    void close();
    // Advances the dialog; call once a frame while open. False once nothing is up.
    bool poll();

  private:
    bool open_ = false;
};

} // namespace hui::ps5
