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

// Server -> client: the server events' missions (the winter event's, game/WinterEvent.h) as the shard has them now: at
// entry every one, then each one that changed. `gauge` the one shown by the minimap (its count gauge).
struct ServerEventState {
    static constexpr MessageId kId = 0x14A1;
    struct Mission {
        std::uint32_t id = 0;
        std::uint32_t progress = 0, goal = 0;
        bool gauge = false;
        template <typename V>
        void Visit(V& v) {
            v("id", id);
            v("progress", progress);
            v("goal", goal);
            v("gauge", gauge);
        }
    };
    std::vector<Mission> missions;
    bool on = true; // false: the event over, the gauge gone
    template <typename V>
    void Visit(V& v) {
        v("missions", missions, 16);
        v("on", on);
    }
};

// Server -> client: a mission's news, worded by the client's texts (UIIT_MSG_SERVER_EVENT_*): Start "(%s) has been
// started.", End "(%s) has been ended." (the mission's name, SN_SERVER_EVENT_MISSION_<id>), Clear (a timed increase for
// everyone: its minutes and percent), Winner (the player who completed it, its minutes and percent), Recall (a summon
// begun: `previous` the mission whose completion made it).
enum class ServerEventNewsKind : std::uint8_t { Start = 1, End = 2, Clear = 3, Winner = 4, Recall = 5 };
struct ServerEventNews {
    static constexpr MessageId kId = 0x14A2;
    ServerEventNewsKind kind = ServerEventNewsKind::Start;
    std::uint32_t mission = 0, previous = 0;
    std::string name; // the winner
    std::uint16_t minutes = 0, percent = 0;
    template <typename V>
    void Visit(V& v) {
        v("kind", kind);
        v("mission", mission);
        v("previous", previous);
        v("name", name, 64);
        v("minutes", minutes);
        v("percent", percent);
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
