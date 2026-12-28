// ps5-discord - Before the account is ready: sign in, waiting, reconnecting.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "screens/draw.hpp"

namespace screens
{

// The third choice, the sign-in of the PS5's browser itself: off since 0.9.2 (THEIRS_OFFERED in src/browser_auth.h).
inline constexpr bool kTheirsOffered = false;
// The first page: the browser (0) or the QR code (1), and 2 when offered.
void draw_sign_in_choice(DrawList &list, const Ink &ink, const discord::Snapshot &snapshot, int focus);
// The QR sign-in (framework frame 01), from the core's login QR.
void draw_sign_in(DrawList &list, const Ink &ink, const discord::Snapshot &snapshot, float time);
// Starting or connecting, with the reason.
void draw_waiting(DrawList &list, const Ink &ink, const discord::Snapshot &snapshot, float time);
// Reconnecting (framework frame 12): one card over the dimmed screen that was up: what is
// wrong, the attempt, and Retry now / Settings (focus 0 or 1).
void draw_reconnecting(DrawList &list, const Ink &ink, const discord::Snapshot &snapshot, float time, int focus,
                       bool setup = false);

} // namespace screens
