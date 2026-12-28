#include "remote_auth.h"
#include "json_num.h"
#include "captcha.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <cJSON.h>
#include <mbedtls/base64.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/sha256.h>

#include "http.h"
#include "log.h"
#include "props.h"
#include "status.h"
#include "ws.h"

#define REMOTE_AUTH_URL "wss://remote-auth-gateway.discord.gg/?v=2"
#define QR_PREFIX "https://discord.com/ra/"

static atomic_uint cancel_generation;
// Discord refused a sign-in although the person passed its check. Login thread only.
static bool refused;
static int32_t owner;       // the console user signing in
static int (*gone)(void);   // they went another way, left, or Dcord quits

// The failure note this file last set. A QR clears only that one, never a captcha or
// browser-login note someone set since.
static const char *net_note;

static void note_failure(const char *text)
{
    net_note = text;
    status_note(text);
}


void remote_auth_restart(void)
{
    atomic_fetch_add(&cancel_generation, 1);
}

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// Standard base64 into out; url=1 gives base64url without padding.
static int b64(char *out, size_t cap, const unsigned char *in, size_t len, int url)
{
    size_t olen;
    if (mbedtls_base64_encode((unsigned char *)out, cap, &olen, in, len) != 0)
        return -1;
    if (url) {
        for (char *p = out; *p; p++)
            *p = *p == '+' ? '-' : *p == '/' ? '_' : *p;
        while (olen > 0 && out[olen - 1] == '=')
            out[--olen] = 0;
    }
    return 0;
}

// RSA-OAEP-SHA256 decrypt of a base64 string. Returns plaintext length or -1.
static int decrypt_b64(mbedtls_pk_context *pk, const char *in, unsigned char *out, size_t cap)
{
    unsigned char ct[512];
    size_t ctlen, olen;
    if (!in || mbedtls_base64_decode(ct, sizeof ct, &ctlen, (const unsigned char *)in, strlen(in)) != 0)
        return -1;
    if (ctlen != mbedtls_pk_get_len(pk))
        return -1;
    if (mbedtls_rsa_rsaes_oaep_decrypt(mbedtls_pk_rsa(*pk), tls_random, NULL, NULL, 0, &olen, ct, out,
                                       cap) != 0)
        return -1;
    return (int)olen;
}

static int send_op(ws_conn *ws, const char *op, const char *key, const char *value)
{
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "op", op);
    if (key)
        cJSON_AddStringToObject(m, key, value);
    char *s = cJSON_PrintUnformatted(m);
    cJSON_Delete(m);
    int r = s ? ws_send(ws, WS_TEXT, s, strlen(s)) : -1;
    free(s);
    return r;
}

static int stopped(void *generation)
{
    return atomic_load(&cancel_generation) != *(unsigned *)generation || gone();
}

// Discord answered with its captcha: the person solves it, and the header lines that repeat
// the request with the solution come back (the caller frees them). NULL: a note says why.
static char *captcha_headers(const char *reply, int round, unsigned generation)
{
    cJSON *j = cJSON_Parse(reply);
    const char *service = cJSON_GetStringValue(cJSON_GetObjectItem(j, "captcha_service"));
    const char *sitekey = cJSON_GetStringValue(cJSON_GetObjectItem(j, "captcha_sitekey"));
    const char *rqdata = cJSON_GetStringValue(cJSON_GetObjectItem(j, "captcha_rqdata"));
    const char *names[] = {"X-Captcha-Rqtoken", "X-Captcha-Session-Id"};
    const char *values[] = {cJSON_GetStringValue(cJSON_GetObjectItem(j, "captcha_rqtoken")),
                            cJSON_GetStringValue(cJSON_GetObjectItem(j, "captcha_session_id"))};
    int usable = service && strcmp(service, "hcaptcha") == 0 && sitekey && *sitekey;
    for (int i = 0; i < 2; i++)
        usable = usable && (!values[i] || captcha_safe(values[i]));
    const int64_t begun = now_ms();
    char *solution = usable && !stopped(&generation) ? captcha_solve(sitekey, rqdata ? rqdata : "", owner, round, stopped, &generation) : NULL;
    char *headers = NULL;
    if (solution && !stopped(&generation)) {
        size_t cap = strlen(solution) + 128;
        for (int i = 0; i < 2; i++)
            cap += values[i] ? strlen(values[i]) : 0;
        headers = malloc(cap);
        if (!headers) {
            status_note("Couldn't finish QR sign-in.");
        } else {
            int n = snprintf(headers, cap, "X-Captcha-Key: %s\r\n", solution);
            for (int i = 0; i < 2; i++)
                if (values[i])
                    n += snprintf(headers + n, cap - (size_t)n, "%s: %s\r\n", names[i], values[i]);
        }
    } else if (!stopped(&generation)) // it fails at once or after minutes, nothing between
        status_note(now_ms() - begun > 60000 ? "The check timed out. Scan the QR code to try again."
                                             : "Couldn't show Discord's check. Try browser login instead.");
    free(solution);
    cJSON_Delete(j);
    return headers;
}

// Exchange the ticket for the encrypted token over REST.
static int redeem_ticket(mbedtls_pk_context *pk, const char *ticket, char *out, size_t cap, unsigned generation)
{
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "ticket", ticket);
    char *body = cJSON_PrintUnformatted(b);
    cJSON_Delete(b);
    http_response res = http_post_json("/users/@me/remote-auth/login", body, NULL);
    // Discord may want a captcha first, and another when it did not take the answer.
    int round = 0;
    for (; res.status == 400 && res.body && strstr(res.body, "\"captcha_key\""); round++) {
        LOG("remote auth: captcha asked, round %d", round + 1);
        status_note(round ? "Discord didn't accept the check. Try the new one."
                          : "Discord needs to check that you're human. To use your phone instead, connect it to the same network as your PS5 and scan the code with its camera.");
        char *headers = round < 3 ? captcha_headers(res.body, round + 1, generation) : NULL;
        free(res.body);
        res = (http_response){.status = -1};
        if (!headers) {
            if (round && !stopped(&generation)) { // an answer was already turned down
                refused = true;
                status_note("Discord didn't accept the check. Try browser login instead.");
            }
            free(body);
            return -1;
        }
        status_note(NULL);
        status_state("connecting");
        res = http_request_with("POST", "/users/@me/remote-auth/login", body, NULL, headers);
        free(headers);
    }
    free(body);
    int r = -1;
    cJSON *j = res.status == 200 ? cJSON_Parse(res.body) : NULL;
    if (!j) {
        // Discord's error number says why (20042: it no longer takes the ticket); no secret in it.
        cJSON *why = res.body ? cJSON_Parse(res.body) : NULL;
        LOG("remote auth: ticket redeem failed (HTTP %d, code %d, after %d checks)", res.status,
            (int)json_int(why, "code", 0), round);
        cJSON_Delete(why);
        // Refused although the check was solved: every new try makes Discord stricter.
        refused = round && res.status >= 400 && res.status < 500;
        status_note(refused
                        ? "Discord refused this sign-in. Wait a few hours before trying again. More tries now can make it harder to sign in."
                        : "Couldn't finish QR sign-in."); // stays on the next QR
    } else {
        unsigned char tok[256];
        int n = decrypt_b64(pk, cJSON_GetStringValue(cJSON_GetObjectItem(j, "encrypted_token")), tok,
                            sizeof tok - 1);
        if (n > 0 && (size_t)n < cap) {
            memcpy(out, tok, (size_t)n);
            out[n] = 0;
            r = 0;
        } else {
            LOG("remote auth: token decrypt failed");
            status_note("Couldn't finish QR sign-in."); // stays on the next QR
        }
        cJSON_Delete(j);
    }
    free(res.body);
    return r;
}

static int remote_auth_attempt(char *out, size_t cap, unsigned generation)
{
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    unsigned char der[600], *spki;
    char pub_b64[800], fingerprint[64];
    int spki_len, result = -1;

    LOG("remote auth: generating key");
    if (mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)) != 0 ||
        mbedtls_rsa_gen_key(mbedtls_pk_rsa(pk), tls_random, NULL, 2048, 65537) != 0 ||
        mbedtls_rsa_set_padding(mbedtls_pk_rsa(pk), MBEDTLS_RSA_PKCS_V21, MBEDTLS_MD_SHA256) != 0 ||
        (spki_len = mbedtls_pk_write_pubkey_der(&pk, der, sizeof der)) <= 0) {
        LOG("remote auth: key setup failed");
        note_failure("Couldn't prepare QR sign-in.");
        mbedtls_pk_free(&pk);
        return -1;
    }
    spki = der + sizeof der - spki_len; // pk_write_*_der writes at the end of the buffer
    unsigned char hash[32];
    mbedtls_sha256(spki, (size_t)spki_len, hash, 0);
    b64(pub_b64, sizeof pub_b64, spki, (size_t)spki_len, 0);
    b64(fingerprint, sizeof fingerprint, hash, sizeof hash, 1);

    ws_conn ws;
    char agent[AGENT_MAX];
    props_new_agent(agent);
    if (ws_open_cancel(&ws, REMOTE_AUTH_URL, agent, stopped, &generation) != 0) {
        if (atomic_load(&cancel_generation) == generation && !gone())
            note_failure(ws.tls.dns_failed ? "No internet connection." :
                         ws.tls.cert_date_invalid ? "Check the console's date and time." :
                         "Can't connect to Discord.");
        tls_close(&ws.tls);
        mbedtls_pk_free(&pk);
        return -1;
    }
    ws.tls.cancel = NULL; // open: from here the loop below looks, and ends it with a close message
    int64_t next_beat = 0, deadline = now_ms() + 30000; // until HELLO sets the real one
    char qr_url[128] = "";
    bool qr_shown = false;
    int interval = 0, acked = 1;
    char ticket[512] = "";
    for (;;) {
        if (atomic_load(&cancel_generation) != generation || gone())
            break;
        int64_t now = now_ms(), wake = next_beat && next_beat < deadline ? next_beat : deadline;
        if (now >= deadline) {
            LOG("remote auth: QR expired");
            break;
        }
        int wait_ms = (int)(wake - now);
        int r = ws_recv(&ws, wait_ms > 1000 ? 1000 : wait_ms);
        if (atomic_load(&cancel_generation) != generation)
            break;
        if (r == 0) {
            if (next_beat && now_ms() >= next_beat) {
                if (!acked) {
                    LOG("remote auth: heartbeat not acked");
                    break;
                }
                acked = 0;
                send_op(&ws, "heartbeat", NULL, NULL);
                next_beat += interval;
            }
            continue;
        }
        if (r != WS_TEXT) {
            LOG("remote auth: connection ended (%d)", r); // diagnostics: silent core exit 2026-12-02
            break; // closed or error; pending_login is handled before the server closes
        }

        cJSON *m = cJSON_Parse((const char *)ws.msg);
        const char *op = cJSON_GetStringValue(cJSON_GetObjectItem(m, "op"));
        if (!op) {
            cJSON_Delete(m);
            continue;
        }
        if (strcmp(op, "hello") == 0) {
            interval = (int)json_int(m, "heartbeat_interval", 0);
            deadline = now_ms() + (int64_t)json_int(m, "timeout_ms", 120000); // missing: Discord's 2 min
            next_beat = now_ms() + (int64_t)(interval * (rand() / (RAND_MAX + 1.0)));
            send_op(&ws, "init", "encoded_public_key", pub_b64);
        } else if (strcmp(op, "nonce_proof") == 0) {
            unsigned char nonce[256];
            char proof[400];
            int n = decrypt_b64(&pk, cJSON_GetStringValue(cJSON_GetObjectItem(m, "encrypted_nonce")),
                                nonce, sizeof nonce);
            if (n < 0 || b64(proof, sizeof proof, nonce, (size_t)n, 1) != 0) {
                LOG("remote auth: nonce decrypt failed");
                cJSON_Delete(m);
                break;
            }
            send_op(&ws, "nonce_proof", "nonce", proof);
        } else if (strcmp(op, "pending_remote_init") == 0) {
            const char *fp = cJSON_GetStringValue(cJSON_GetObjectItem(m, "fingerprint"));
            if (!fp || strcmp(fp, fingerprint) != 0) {
                LOG("remote auth: fingerprint mismatch");
                cJSON_Delete(m);
                break;
            }
            snprintf(qr_url, sizeof qr_url, QR_PREFIX "%s", fp);
            status_note_clear_if(net_note);
            status_qr(qr_url);
            status_state("login");
            if (!qr_shown) {
                LOG("remote auth: QR shown in the app");
                qr_shown = true;
            }
        } else if (strcmp(op, "pending_ticket") == 0) {
            // "id:discriminator:avatar:username"
            unsigned char user[512];
            int n = decrypt_b64(&pk, cJSON_GetStringValue(cJSON_GetObjectItem(m, "encrypted_user_payload")),
                                user, sizeof user - 1);
            if (n > 0) {
                user[n] = 0;
                const char *name = strrchr((char *)user, ':');
                LOG("remote auth: scanned by %s, approve on the phone", name ? name + 1 : "?");
            }
            status_qr(NULL);
            status_state("scanned");
        } else if (strcmp(op, "pending_login") == 0) {
            const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(m, "ticket"));
            snprintf(ticket, sizeof ticket, "%s", t ? t : "");
            cJSON_Delete(m);
            break;
        } else if (strcmp(op, "cancel") == 0) {
            LOG("remote auth: cancelled on the phone");
            cJSON_Delete(m);
            break;
        } else if (strcmp(op, "heartbeat_ack") == 0) {
            acked = 1;
        }
        cJSON_Delete(m);
    }
    ws_close(&ws, 1000);
    status_qr(NULL);

    if (atomic_load(&cancel_generation) == generation && !gone() && ticket[0] && redeem_ticket(&pk, ticket, out, cap, generation) == 0 &&
        atomic_load(&cancel_generation) == generation) {
        LOG("remote auth: logged in");
        status_note(NULL);
        result = 0;
    } else if (!qr_shown && !ticket[0] && atomic_load(&cancel_generation) == generation &&
               !gone()) {
        note_failure("Couldn't get a QR code from Discord.");
    }
    mbedtls_pk_free(&pk);
    return result;
}

unsigned remote_auth_restarts(void)
{
    return atomic_load(&cancel_generation);
}

int remote_auth_login(char *out, size_t cap, int32_t user, int (*stop)(void))
{
    owner = user;
    gone = stop;
    for (;;) {
        unsigned generation = atomic_load(&cancel_generation);
        refused = false;
        int result = remote_auth_attempt(out, cap, generation);
        // No new QR by itself then, each try makes Discord stricter: "New QR" on the pad asks for it.
        if (refused) {
            status_refused(1);
            status_state("login");
            while (!stopped(&generation))
                usleep(100000);
            status_refused(0);
        }
        if (atomic_load(&cancel_generation) == generation)
            return result;
        if (cap)
            out[0] = 0;
        status_qr(NULL);
        status_note(NULL);
        status_state("login");
        if (gone())
            return -1;
    }
}
