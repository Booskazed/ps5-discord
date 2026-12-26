// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

struct BtHfpRetry
{
    int attempts = 0;
    bool failed = false;
    void failure(bool cancelled)
    {
        if (!cancelled) { ++attempts; failed = true; }
    }
    // It worked until another microphone was picked: coming back to it is no retry.
    void ended(bool link_up)
    {
        if (link_up && !failed) attempts = 0;
    }
};
