// Your Discord status, saved for the whole account: the other devices follow it.
// Discord keeps it in the account's settings (settings-proto 1, a protobuf). Those hold much more
// and are private: nothing of them is logged or kept.
#pragma once
#include <stdint.h>
#include "http.h"

#define ACCOUNT_STATUS_PATH "/users/@me/settings-proto/1"

typedef enum {
    ACCOUNT_STATUS_SAVED,
    ACCOUNT_STATUS_DROPPED,    // a newer pick or another account: nothing to say about this one
    ACCOUNT_STATUS_FAILED,     // nothing was changed
    ACCOUNT_STATUS_UNCONFIRMED // sent, but the account was not seen with it
} account_status_result;

// One request to ACCOUNT_STATUS_PATH; json is the body or NULL. Status 0: stop, not sent.
typedef http_response (*account_status_request)(void *ctx, const char *method, const char *json);

typedef struct {
    const char *status; // online, idle, dnd or invisible, a static string; NULL: none, or not readable
    int timed;          // it ends by itself
    uint32_t version;   // of the settings it came with, higher with every change; 0: not told
} account_status;

// Reads the settings, changes only the status and sends that one group back. Blocks.
// *saved: only with ACCOUNT_STATUS_SAVED, what the account has now.
account_status_result account_status_save(const char *status, account_status_request ask, void *ctx, account_status *saved);

// online, idle, dnd or invisible as a static string; NULL for anything else.
const char *account_status_known(const char *status);

// The status in settings from Discord (base64).
account_status account_status_read(const char *settings);
