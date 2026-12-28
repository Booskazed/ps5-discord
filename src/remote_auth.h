// QR login (remote auth v2, docs/remote-auth.md). The QR code is shown in the app.
#pragma once
#include <stddef.h>
#include <stdint.h>

// One login attempt. 0 with the user token in out, -1 on failure, timeout or cancel.
// user: the console user signing in; stop: they went another way, left, or Dcord quits.
int remote_auth_login(char *out, size_t cap, int32_t user, int (*stop)(void));

// Invalidate the active Discord QR attempt; the login loop creates a fresh QR.
void remote_auth_restart(void);
unsigned remote_auth_restarts(void); // how often so far
