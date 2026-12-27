// SPDX-License-Identifier: AGPL-3.0-or-later
// USB installer progress page (ui.c): a small HTTP server on 127.0.0.1:UI_PORT that the
// PS5 browser shows. main.c reports steps; the page polls /status and renders them.
#pragma once

#define UI_PORT 9060
#define UI_URL "http://127.0.0.1:9060/"

enum ui_step {
    UI_FIND,    // getting the package (ui_package_step names it)
    UI_APP,     // waiting for the Dcord app to close
    UI_CORE,    // stopping the running core
    UI_UNPACK,  // unpacking (with percent)
    UI_SWAP,    // replacing the installed app
    UI_START,   // starting and checking the new core
    UI_REGISTER,// registering the app
    UI_CLEANUP, // removing backup/staging
    UI_STEPS
};

enum ui_state { UI_WAITING, UI_RUNNING, UI_DONE, UI_FAILED, UI_SKIPPED };

// Starts the server thread. 0 on success; -1 with errno on failure. EADDRINUSE
// identifies an existing server; other startup errors stop installation.
int ui_start(void);
// The name of the first step. Before ui_start.
void ui_package_step(const char *name);
// Sets a step's state and a short user-facing detail (may be NULL). Thread-safe.
void ui_step(enum ui_step step, enum ui_state state, const char *detail);
// The bar under the steps: what runs ("Unpacking") and 0..100. NULL hides it.
void ui_progress(const char *what, unsigned percent);
// Appends one line to the log tail the page shows (last 40 lines kept).
void ui_log(const char *line);
// Marks the install finished: ok, a one-line headline, and what the user should do next.
void ui_finish(int ok, const char *headline, const char *next_step);
// The package step failed and nothing was changed: shows headline and next_step with a
// Try again button. 1 when it was pressed (the page is then as before), 0 when the page was
// closed or timeout_ms passed.
int ui_ask_retry(const char *button, const char *headline, const char *next_step, unsigned timeout_ms);
// After ui_finish: keeps serving until the page's Close button calls /close or timeout_ms
// passes, then stops the server. Returns when stopped.
void ui_wait_closed(unsigned timeout_ms);
