// One-shot HTTPS requests to discord.com/api/v9.
#pragma once
#include <stddef.h>

typedef struct {
    int status;  // HTTP status, or -1 on transport failure
    char *body;  // NUL-terminated (binary bodies too: use body_len), caller frees
    size_t body_len;
} http_response;

// Request to path under /api/v9 (e.g. "/channels/1/messages?limit=50").
// json is the request body or NULL; token may be NULL.
http_response http_request(const char *method, const char *path, const char *json, const char *token);
// The same with more header lines ("Name: value\r\n" each) from a trusted or checked source.
http_response http_request_with(const char *method, const char *path, const char *json, const char *token,
                                const char *headers);
#define http_post_json(path, json, token) http_request("POST", path, json, token)

// For the log: how old the sign-in is that requests and the gateway use. now: made this moment, else the saved one.
void http_signed_in(int now);
const char *http_sign_in_age(char out[48]); // "12 s after the sign-in" or "with the saved sign-in"
int http_sign_in_refused(void); // 1 once: Discord refuses this sign-in for everything it is asked, for a while now
long long http_clock_off(void); // this PS5's clock minus Discord's in seconds; 0 also before the first answer
void http_check_clock(const char *head); // reads it from the head of a reply of discord.com
long long http_date(const char *head);      // the Date of a reply's head as Unix time, -1 without one

// GET https://host/path with no Discord headers (CDN images). Body may be binary.
http_response http_get(const char *host, const char *path);
// A whole HTTP/1.0 reply (len bytes, buf[len] == 0) into status and body; takes buf (freed
// when it is not a reply: status -1, no header end).
http_response http_parse_reply(char *buf, size_t len);

// GET an https URL, following up to 3 redirects to a host allowed(host) accepts, and hand
// the body to sink in pieces (sink returns 0 to stop). Refuses a body over limit bytes.
// Returns the final HTTP status, or -1 (transport, a refused redirect, the limit, sink), or
// HTTP_CUT: the connection ended before all of Content-Length came (sink has a part of it).
#define HTTP_CUT -2
typedef int (*http_sink)(void *user, const void *data, size_t len);
int http_get_url(const char *url, int (*allowed)(const char *host), unsigned long long limit, http_sink sink,
                 void *user);
// Splits https://host/path (host < 256, path < 3072 bytes). 0 on success.
int http_split_url(const char *url, char host[256], char path[3072]);
