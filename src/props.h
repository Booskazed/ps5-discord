// Client identity sent in IDENTIFY and, base64'd, as X-Super-Properties on REST.
// Discord ends a session when requests present a different client identity than the
// one the token was issued to. Match the PS5 browser's Discord web client, which
// reports os "" and browser "Mozilla".
#pragma once
#include <cJSON.h>

// Current discord.com web build (GLOBAL_ENV.BUILD_NUMBER on /login; bump with it).
#define CLIENT_BUILD 700817
// PS5 browser: "Mozilla/5.0 (PlayStation; PlayStation 5/<system software>) AppleWebKit/605.1.15
// (KHTML, like Gecko) Version/<Safari version> Safari/605.1.15".
#define BROWSER_VERSION "13.0"
#define USER_AGENT "Mozilla/5.0 (PlayStation; PlayStation 5/13.60) AppleWebKit/605.1.15 " \
                   "(KHTML, like Gecko) Version/" BROWSER_VERSION " Safari/605.1.15"

cJSON *props_create(void);
// Base64 of the properties JSON for the X-Super-Properties header; caller frees.
char *props_header(void);
