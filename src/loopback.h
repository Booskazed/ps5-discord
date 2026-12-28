// Discord's page answers its desktop app at http://127.0.0.1:<port>/rpc?... on the same machine.
// This waits there for a browser on this console; the network cannot reach the port.
#pragma once

#define LOOPBACK_TARGET_MAX 8192 // the longest "/rpc?..." that is read

// ready() gets the port once. take() gets each "/rpc?..." that comes: NULL ends the wait and the browser gets
// done (HTML), a reason goes back with a 400, an address (https://...) sends it there and the wait goes on. The text is a secret: never log it. stop() is asked several times
// a second. 0 when take() took one, -1 when stop() said so, -2 when no port was free.
int loopback_wait(void (*ready)(int port, void *ctx), const char *(*take)(const char *target, void *ctx), const char *done,
                  int (*stop)(void *ctx), void *ctx);
