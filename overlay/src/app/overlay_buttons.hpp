// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace oui {
constexpr std::uint32_t open_buttons(int mode,std::uint32_t combo){
    combo&=0xfffffu;
    return mode==1&&combo&&(combo&(combo-1))?combo:0x100u;
}

// All recorded bits must remain down together for two full seconds. Adding a
// button expands the union and restarts the timer; releasing one restarts it.
// Selection presses are ignored until every button has first been released.
struct ButtonRecorder {
    bool armed=false,timing=false;
    std::uint32_t combo=0;
    std::uint64_t since=0;
    // 0 waiting, -1 Circle-alone cancellation, positive recorded mask.
    int poll(std::uint32_t held,std::uint64_t now){
        // The persisted preference is deliberately limited to 20 bits (Touchpad is 0x40000). Never
        // silently drop Touchpad or other high bits and save a different combo.
        if(held&~0xfffffu){combo=held;timing=false;return 0;}
        if(!armed){if(!held){armed=true;combo=0;}return 0;}
        if(!held){combo=0;timing=false;return 0;}
        const bool eligible=(held&(held-1))||held==0x40;
        if(!eligible){combo=held;timing=false;return 0;}
        if(!timing||held!=combo){combo=held;since=now;timing=true;return 0;}
        if(now-since<2000)return 0;
        return held==0x40?-1:int(combo);
    }
};
}
