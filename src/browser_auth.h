#pragma once
#include <stddef.h>
#include <stdint.h>

// The ways to sign in. The browser that brings its answer back comes first (link_auth.h); the QR code of the
// Discord app, or the sign-in the PS5's browser itself has, once the person asked for it, until they are signed in.
enum { SIGN_IN_LINK, SIGN_IN_QR, SIGN_IN_THEIRS };
// "Use the PS5 browser's sign-in": off since 0.9.2, two programs on one sign-in. With 1 here, 1 in
// app/src/screens/signin.hpp too.
#define THEIRS_OFFERED 0
int browser_auth_next(void);         // the way for the next attempt; for the login thread
int browser_auth_choose(int way);    // this way from now on; -1 when not possible now

void browser_auth_allow(int allowed);
int browser_auth_active(void); // the sign-in page waits for someone, until the sign-in is saved
int browser_auth_pending(void); // another way was asked for: the running attempt ends
int browser_auth_open(const char *url, int32_t owner); // in the PS5's browser; -1 when it did not, or owner is not in front
// In Dcord's own sign-in browser, a title of its own: it gets the port and key of the link sign-in, and Dcord
// comes back on screen when it has closed. -1 when it is not there or did not work the last time.
int browser_auth_open_own(int port, const char *key, int32_t owner);
