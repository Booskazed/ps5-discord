#include "props.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>

#define SUM_LEN 16

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char version[8] = "13.60"; // the console's, until told
static char browser[AGENT_MAX]; // as this console's browser sent it, "" not yet
// The last few sign-ins that are not under the old name: a request of the account of before is still under its own.
static struct {
    char sum[SUM_LEN + 1], agent[AGENT_MAX];
} named[8];
static unsigned next_named;
static char account[SUM_LEN + 1]; // "" nobody

static void checksum(const char *token, char out[SUM_LEN + 1])
{
    unsigned char hash[32] = {0};
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    mbedtls_sha256_update(&c, (const unsigned char *)"dcord name", 10);
    mbedtls_sha256_update(&c, (const unsigned char *)token, strlen(token));
    mbedtls_sha256_finish(&c, hash);
    mbedtls_sha256_free(&c);
    for (int i = 0; i < SUM_LEN / 2; i++)
        snprintf(out + 2 * i, 3, "%02x", hash[i]);
}

// It goes into request heads: printable ASCII only, so nothing can add a line to them.
static int is_ps5(const char *agent, size_t len)
{
    if (len >= AGENT_MAX || len <= strlen(PS5_AGENT_START) || strncmp(agent, PS5_AGENT_START, strlen(PS5_AGENT_START)) != 0)
        return 0;
    for (size_t i = 0; i < len; i++)
        if (agent[i] < ' ' || agent[i] > '~')
            return 0;
    return 1;
}

void props_console_version(uint32_t firmware)
{
    if (!firmware)
        return;
    pthread_mutex_lock(&lock);
    snprintf(version, sizeof version, "%x.%02x", (unsigned)(firmware >> 24), (unsigned)(firmware >> 16 & 0xff));
    pthread_mutex_unlock(&lock);
}

void props_browser_said(const char *agent, size_t len)
{
    if (!is_ps5(agent, len))
        return;
    pthread_mutex_lock(&lock);
    snprintf(browser, sizeof browser, "%.*s", (int)len, agent);
    pthread_mutex_unlock(&lock);
}

void props_new_agent(char out[AGENT_MAX])
{
    if (!NEW_SIGN_INS_AS_PS5) {
        snprintf(out, AGENT_MAX, "%s", DCORD_AGENT);
        return;
    }
    pthread_mutex_lock(&lock);
    if (*browser)
        snprintf(out, AGENT_MAX, "%s", browser);
    else
        snprintf(out, AGENT_MAX, PS5_AGENT, version);
    pthread_mutex_unlock(&lock);
}

static void name_sum(const char *sum, const char *agent)
{
    pthread_mutex_lock(&lock);
    size_t at = 0;
    while (at < sizeof named / sizeof *named && strcmp(named[at].sum, sum) != 0)
        at++;
    if (at == sizeof named / sizeof *named && agent)
        at = next_named++ % at;
    if (at < sizeof named / sizeof *named) {
        snprintf(named[at].sum, sizeof named[at].sum, "%s", agent ? sum : "");
        snprintf(named[at].agent, sizeof named[at].agent, "%s", agent ? agent : "");
    }
    pthread_mutex_unlock(&lock);
}

void props_name(const char *token, const char *agent)
{
    char sum[SUM_LEN + 1];
    checksum(token, sum);
    name_sum(sum, agent);
}

static void agent_of(const char *sum, char out[AGENT_MAX])
{
    snprintf(out, AGENT_MAX, "%s", DCORD_AGENT);
    pthread_mutex_lock(&lock);
    for (size_t i = 0; i < sizeof named / sizeof *named; i++)
        if (named[i].agent[0] && strcmp(named[i].sum, sum) == 0)
            snprintf(out, AGENT_MAX, "%s", named[i].agent);
    pthread_mutex_unlock(&lock);
}

void props_agent(const char *token, char out[AGENT_MAX])
{
    char sum[SUM_LEN + 1];
    checksum(token, sum);
    agent_of(sum, out);
}

void props_account(const char *token)
{
    char sum[SUM_LEN + 1] = "";
    if (token)
        checksum(token, sum);
    pthread_mutex_lock(&lock);
    memcpy(account, sum, sizeof account);
    pthread_mutex_unlock(&lock);
}

void props_account_agent(char out[AGENT_MAX])
{
    char sum[SUM_LEN + 1];
    pthread_mutex_lock(&lock);
    memcpy(sum, account, sizeof sum);
    pthread_mutex_unlock(&lock);
    if (*sum)
        agent_of(sum, out);
    else
        props_new_agent(out);
}

void props_note(const char *token, char out[PROPS_NOTE_MAX])
{
    char sum[SUM_LEN + 1], agent[AGENT_MAX];
    checksum(token, sum);
    agent_of(sum, agent);
    snprintf(out, PROPS_NOTE_MAX, "%s %s", sum, agent);
}

// The name stays as it was saved when the console gets another system version: it is the one Discord knows.
void props_take_note(const char *token, const char *note)
{
    char sum[SUM_LEN + 1];
    checksum(token, sum);
    const int ours = strncmp(note, sum, SUM_LEN) == 0 && note[SUM_LEN] == ' ' &&
                     is_ps5(note + SUM_LEN + 1, strlen(note + SUM_LEN + 1));
    name_sum(sum, ours ? note + SUM_LEN + 1 : NULL);
}

static int as_ps5(const char *agent) { return strncmp(agent, PS5_AGENT_START, strlen(PS5_AGENT_START)) == 0; }
const char *props_short(const char *agent) { return as_ps5(agent) ? "PS5" : "Linux"; }

cJSON *props_create(const char *agent)
{
    const int ps5 = as_ps5(agent);
    char number[16] = DCORD_VERSION;
    if (ps5) {
        const char *at = strstr(agent, "Version/");
        const char *digits = at ? at + strlen("Version/") : "";
        snprintf(number, sizeof number, "%.*s", (int)strspn(digits, "0123456789."), digits);
    }
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "os", ps5 ? "" : "Linux");
    cJSON_AddStringToObject(p, "browser", ps5 ? "Mozilla" : "Chrome");
    cJSON_AddStringToObject(p, "device", "");
    cJSON_AddStringToObject(p, "system_locale", "en-US");
    cJSON_AddFalseToObject(p, "has_client_mods");
    cJSON_AddStringToObject(p, "browser_user_agent", agent);
    cJSON_AddStringToObject(p, "browser_version", number);
    cJSON_AddStringToObject(p, "os_version", "");
    cJSON_AddStringToObject(p, "referrer", "");
    cJSON_AddStringToObject(p, "referring_domain", "");
    cJSON_AddStringToObject(p, "release_channel", "stable");
    cJSON_AddNumberToObject(p, "client_build_number", ps5 ? PS5_BUILD : DCORD_BUILD);
    cJSON_AddNullToObject(p, "client_event_source");
    return p;
}

char *props_header(const char *agent)
{
    cJSON *p = props_create(agent);
    char *json = cJSON_PrintUnformatted(p);
    cJSON_Delete(p);
    if (!json)
        return NULL;
    size_t len = strlen(json), cap = 4 * (len / 3 + 1) + 1, olen;
    char *out = malloc(cap);
    if (out && mbedtls_base64_encode((unsigned char *)out, cap, &olen, (unsigned char *)json, len) != 0) {
        free(out);
        out = NULL;
    }
    free(json);
    return out;
}
