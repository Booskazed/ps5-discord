// SPDX-License-Identifier: AGPL-3.0-or-later
// Client identity (src/props.c): the PS5 browser's and the old one, whose sign-in has which, and what is saved of it.
// X-Super-Properties and the gateway's IDENTIFY properties say the same.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cJSON.h>
#include <mbedtls/base64.h>

#include "../src/props.c"

static const char *str_field(const cJSON *p, const char *key)
{
    const char *value = cJSON_GetStringValue(cJSON_GetObjectItem(p, key));
    assert(value);
    return value;
}

static void describes(const char *agent, const char *os, const char *name, const char *version, int build)
{
    cJSON *p = props_create(agent);
    assert(p);
    assert(strcmp(str_field(p, "os"), os) == 0);
    assert(strcmp(str_field(p, "browser"), name) == 0);
    assert(strcmp(str_field(p, "browser_user_agent"), agent) == 0);
    assert(strcmp(str_field(p, "browser_version"), version) == 0);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(p, "client_build_number")) == build);
    char *header = props_header(agent);
    assert(header);
    unsigned char json[4096];
    size_t len = 0;
    assert(mbedtls_base64_decode(json, sizeof json - 1, &len, (const unsigned char *)header, strlen(header)) == 0);
    json[len] = 0;
    cJSON *decoded = cJSON_Parse((const char *)json);
    assert(decoded);
    assert(cJSON_Compare(decoded, p, 1));
    cJSON_Delete(decoded);
    free(header);
    cJSON_Delete(p);
}

static int is(const char *token, const char *want)
{
    char agent[AGENT_MAX];
    props_agent(token, agent);
    return strcmp(agent, want) == 0;
}

#define SAID "Mozilla/5.0 (PlayStation; PlayStation 5/9.60) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/14.0 Safari/605.1.15"

int main(void)
{
    char built[AGENT_MAX], agent[AGENT_MAX], note[PROPS_NOTE_MAX], bad[PROPS_NOTE_MAX];
    // Built from the console's version until its browser said its own.
    props_new_agent(built);
    assert(strstr(built, "PlayStation 5/13.60)"));
    props_console_version(0x09600000);
    props_new_agent(built);
    assert(strstr(built, "PlayStation 5/9.60)"));
    props_console_version(0);
    props_console_version(0x14420000);
    props_new_agent(built);
    assert(strstr(built, "PlayStation 5/14.42)"));
    describes(built, "", "Mozilla", "13.0", PS5_BUILD);
    describes(DCORD_AGENT, "Linux", "Chrome", DCORD_VERSION, DCORD_BUILD);
    describes(PS5_AGENT_START "1) x", "", "Mozilla", "", PS5_BUILD); // no version in it

    // Whose name: the sign-in's own; without one the old name, for whoever is signed in.
    props_account_agent(agent);
    assert(strcmp(agent, built) == 0); // nobody: one is being made
    props_name("one", built);
    assert(is("one", built) && is("two", DCORD_AGENT));
    props_account("two");
    props_account_agent(agent);
    assert(strcmp(agent, DCORD_AGENT) == 0);
    props_account("one");
    props_account_agent(agent);
    assert(strcmp(agent, built) == 0);
    props_note("one", note);
    assert(!strstr(note, "one") && strlen(note) == 17 + strlen(built));

    // The browser's own word counts from then on, for new ones only, and only a PS5 browser's.
    static const char *const others[] = {"", "curl/8", PS5_AGENT_START, "Mozilla/5.0 (X11; Linux x86_64)", (PS5_AGENT_START "9\r\nX: 1"),
                                         (PS5_AGENT_START "9\x80"), (" " SAID)};
    for (size_t i = 0; i < sizeof others / sizeof *others; i++)
        props_browser_said(others[i], strlen(others[i]));
    char huge[AGENT_MAX + 1] = PS5_AGENT_START;
    memset(huge + strlen(huge), 'a', AGENT_MAX - strlen(huge));
    props_browser_said(huge, AGENT_MAX);
    props_new_agent(agent);
    assert(strcmp(agent, built) == 0);
    props_browser_said(SAID "\r\nHost: x", strlen(SAID));
    props_new_agent(agent);
    assert(strcmp(agent, SAID) == 0 && is("one", built) && is("two", DCORD_AGENT));
    describes(SAID, "", "Mozilla", "14.0", PS5_BUILD);

    // Saved and read back at another start; the console has another version by then.
    props_name("one", NULL);
    assert(is("one", DCORD_AGENT));
    props_console_version(0x15000000);
    props_take_note("one", note);
    assert(is("one", built));
    // Missing, damaged, or another sign-in's: the old name.
    snprintf(bad, sizeof bad, "%s", note);
    bad[3] ^= 1;
    const char *const notes[] = {"", "x", bad, "0123456789abcdef", ("0123456789abcdef " SAID)};
    for (size_t i = 0; i < sizeof notes / sizeof *notes; i++) {
        props_take_note("one", note);
        props_take_note("one", notes[i]);
        assert(is("one", DCORD_AGENT));
    }
    props_take_note("two", note);
    assert(is("two", DCORD_AGENT));
    snprintf(bad, sizeof bad, "%.17scurl/8", note);
    props_take_note("one", bad);
    assert(is("one", DCORD_AGENT));
    // More people than there is room for: the latest are right.
    for (int i = 0; i < 20; i++) {
        char token[16];
        snprintf(token, sizeof token, "t%d", i);
        props_name(token, SAID);
        assert(is(token, SAID) && (i == 0 || is("t0", i < 8 ? SAID : DCORD_AGENT)));
    }
    puts("props: both names, whose is whose, the saved name passed");
    return 0;
}
