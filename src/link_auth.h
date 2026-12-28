// Sign in with a browser on this console: the way Discord's desktop app takes over a login from the browser.
#pragma once
#include <stddef.h>
#include <stdint.h>

// One attempt: 0 with the user token in out, -1 with a note saying why. stop() ends it.
// user: the console's, who signs in. theirs: no sign-in of Dcord's own, the one the PS5's browser itself has is
// taken over, as up to 0.9.1. Signing out ends both.
int link_auth_login(char *out, size_t cap, int32_t user, int (*stop)(void), int theirs);
// Opens Discord in a browser for the running attempt, Dcord's own one if it is there, else the PS5's; the
// answer comes back by itself. -1 when no attempt runs. Any thread.
int link_auth_open(void);
// Whose account it is, before anything is saved: the browser may be signed in to someone else's. 0 when the
// person keeps it. Else the session is ended at Discord, -1 with a note.
int link_auth_confirm(const char *token, int32_t user, int (*stop)(void));
// Ends a session Discord made for Dcord that nobody keeps. Up to three tries; one when stop() says so.
void link_auth_end(const char *token, int (*stop)(void));
// Dcord quits: a sign-in that is not confirmed yet is ended first, for a few seconds at most.
void link_auth_quit(void);
int link_auth_answer(int keep); // the person's answer; -1 when nothing is asked. Any thread.
