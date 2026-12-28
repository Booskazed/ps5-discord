// Discord's own hCaptcha, solved by the person signing in, on their phone or in the
// console's browser. Nothing here solves or skips it.
#pragma once
#include <stdint.h>

// Serves the check on the local network and shows its QR code until it is solved. Returns the
// solution (the caller frees it), or NULL when it could not be shown, timed out or stop() said so.
// round: 1; more when Discord did not take the answer before.
char *captcha_solve(const char *sitekey, const char *rqdata, int32_t user, int round,
                    int (*stop)(void *ctx), void *ctx);
// Opens the page in the PS5's browser as well, when the app could not show it; -1 when none is up.
int captcha_open(void);
// 1 when s is safe in a header, a page and a script: printable ASCII, no space, quote, < or backslash.
int captcha_safe(const char *s);
