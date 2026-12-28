// SPDX-License-Identifier: AGPL-3.0-or-later
// In place of src/tls.c in a PS5 test build: the console behind an imitated provider block. Never in a release.
#include "blocked_network.h"
#include "../src/tls.c"

#ifdef __PROSPERO__
#undef sceNetResolverStartNtoaMultipleRecords
int sceNetResolverStartNtoaMultipleRecords(int rid, const char *host, resolver_info *info, int timeout, int retry,
                                           int flags);
int block_ntoa(int rid, const char *host, resolver_info *info, int timeout, int retry, int flags)
{
    return block_has_name(host, strlen(host)) // none: the caller asks getaddrinfo, which gives the false one
               ? -1 : sceNetResolverStartNtoaMultipleRecords(rid, host, info, timeout, retry, flags);
}
#endif
