// The name Dcord goes by at Discord: the User-Agent of every request and WebSocket, and the properties sent in
// IDENTIFY and, base64'd, as X-Super-Properties on REST.
// It belongs to the sign-in, not to the program. Discord may end a session that turns up under another name than the
// one it was made under, so each sign-in keeps its own: new ones have the PS5 browser's, those saved before 0.9.2 the
// old one. All functions are for any thread.
#pragma once
#include <cJSON.h>
#include <stddef.h>
#include <stdint.h>

// The old name, a web client on Linux (build 641004). Also for what has nothing to do with a sign-in: the health
// check, updates from GitHub.
#define DCORD_BUILD 641004
#define DCORD_VERSION "152.0.0.0"
#define DCORD_AGENT "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/" \
                    DCORD_VERSION " Safari/537.36"

// The PS5 browser's Discord web client, which reports os "" and browser "Mozilla".
// discord.com's build on 2026-12-28 (BUILD_NUMBER on /login).
#define PS5_BUILD 700817
#define PS5_AGENT_START "Mozilla/5.0 (PlayStation; PlayStation 5/"
// With the console's system version, as long as its browser has not said its own.
#define PS5_AGENT PS5_AGENT_START "%s) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/13.0 Safari/605.1.15"

#define AGENT_MAX 200                 // with the NUL
#define PROPS_NOTE_MAX (18 + AGENT_MAX)

// 0: new sign-ins of every kind have the old name again. Those already saved keep theirs.
#define NEW_SIGN_INS_AS_PS5 1
// What a sign-in made from now on is made and used under. The one place that decides it.
void props_new_agent(char out[AGENT_MAX]);
void props_console_version(uint32_t firmware); // 0x14420000, at the start; 0 is unknown
// What this console's browser sent as its User-Agent. Anything that is not a PS5 browser's is ignored.
void props_browser_said(const char *agent, size_t len);

void props_name(const char *token, const char *agent);    // the name of that sign-in; NULL: the old one
void props_agent(const char *token, char out[AGENT_MAX]); // one without a name has the old one
const char *props_short(const char *agent);               // for the log: "PS5" or "Linux"
// The sign-in that requests without a token count to. NULL: nobody is signed in, the next sign-in is being made.
void props_account(const char *token);
void props_account_agent(char out[AGENT_MAX]);

// What is saved beside a sign-in to know its name again: a checksum that ties the two together, and the name. No part
// of the sign-in. Missing, damaged or another sign-in's (0.9.1 saves none): the old name.
void props_note(const char *token, char out[PROPS_NOTE_MAX]);
void props_take_note(const char *token, const char *note);

cJSON *props_create(const char *agent);
// Base64 of the properties JSON for the X-Super-Properties header; caller frees.
char *props_header(const char *agent);
