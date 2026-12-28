// SPDX-License-Identifier: AGPL-3.0-or-later
// Client identity (src/props.c): REST X-Super-Properties and gateway IDENTIFY properties
// must match the PS5 browser's Discord web client, and the header must encode the same JSON.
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

int main(void)
{
    cJSON *p = props_create();
    assert(p);
    assert(strcmp(str_field(p, "os"), "") == 0);
    assert(strcmp(str_field(p, "browser"), "Mozilla") == 0);
    assert(strcmp(str_field(p, "browser_user_agent"), USER_AGENT) == 0);
    assert(strcmp(str_field(p, "browser_version"), BROWSER_VERSION) == 0);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(p, "client_build_number")) == CLIENT_BUILD);
    assert(strstr(USER_AGENT, "PlayStation 5/") != NULL);
    assert(strstr(USER_AGENT, "Chrome/") == NULL);

    char *header = props_header();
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
    puts("props: ok");
    return 0;
}
