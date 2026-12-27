// SPDX-License-Identifier: AGPL-3.0-or-later
// Online installer: a release's package from the project's GitHub page (online.c).
#pragma once

#include <stdint.h>

#include "../../src/update.h"

enum online_result {
    ONLINE_OK,
    ONLINE_NETWORK,   // GitHub cannot be reached
    ONLINE_CLOCK,     // its certificate is not valid at the console's date
    ONLINE_NOT_READY, // no such file there, or GitHub refuses for now
    ONLINE_SIGNATURE, // update.txt is not signed by the project's keys, or not usable
    ONLINE_SPACE,     // not enough room on the drive
    ONLINE_STOPPED,   // the download ended early
    ONLINE_CHECKSUM,  // the zip is not the one update.txt names
    ONLINE_WRITE,     // the file could not be saved
};

// Reads update.txt of the newest release (version NULL) or of that version, checks its
// signature, and downloads the zip it names to the file `to`, checking size and SHA-256. A new
// file, removed again unless ONLINE_OK. found (may be NULL) hears the release before the
// download, progress (may be NULL) the bytes. m: the release, valid after ONLINE_OK.
enum online_result online_get(const char *version, const char *to, update_manifest *m,
                              void (*found)(const update_manifest *m),
                              void (*progress)(uint64_t done, uint64_t total));

// The same from a file descriptor: the offline installer's package, which comes after the
// program itself on the connection elfldr hands over as stdin. m says what it must be.
// ONLINE_STOPPED: it did not come, or not all of it.
enum online_result online_read(int fd, const char *to, const update_manifest *m,
                               void (*progress)(uint64_t done, uint64_t total));
