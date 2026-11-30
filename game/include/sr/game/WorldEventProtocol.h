#pragma once

// The world's events (ours, messages 0x14A0-0x14BF): which of the shard's seasonal events are on (the Christmas event's
// decorations in the towns, ...). A game master switches one (/event NAME ON|OFF in the chat or the website's console);
// the shard keeps it (sr_world_events, so it survives a restart) and every game server follows it over the shard's bus.
// A player is told the events on at world entry, and everyone again when one is switched.

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "sr/game/Protocol.h"

namespace sr::game::proto {

// Server -> client: the events on now.
struct WorldEvents {
    static constexpr MessageId kId = 0x14A0;
    std::vector<std::string> active; // by name ("christmas"), sorted
    std::string started;             // the one just switched on (its start notice), else empty
    template <typename V>
    void Visit(V& v) {
        v("active", active, 16);
        v("started", started, 32);
    }
};

inline bool IsWorldEventMessage(MessageId id) { return id >= 0x14A0 && id < 0x14C0; }

// The events a game master can switch. A name is also its decorations' set in our content packs
// (reimagined\events\NAME\decorations.txt, sr/assets/Decorations.h).
inline constexpr std::array<std::string_view, 1> kWorldEventNames{"christmas"};
inline bool IsWorldEventName(std::string_view name) {
    return std::find(kWorldEventNames.begin(), kWorldEventNames.end(), name) != kWorldEventNames.end();
}

} // namespace sr::game::proto
