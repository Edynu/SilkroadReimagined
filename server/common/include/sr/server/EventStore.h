#pragma once

// The PvP events' records. The connection's search
// path names the shard's schema.
//
// - The shard's queue of an event (ours, sr_event_entries; the original's queue was its shard manager's): a row per
//   registered character, written by the player's game server, read and emptied by the server hosting the matches at
//   the play's start. Where the character registered from is its way home.
// - So-Ok's Subscription Card (the original's _FlagWorld_EventParticipants and _AddFlagEventParticipant): a row per
//   account, its uses counted.
// - The world's seasonal events (ours, sr_world_events): which are on.

#include <cstdint>
#include <string>
#include <vector>

#include "sr/server/Database.h"

namespace sr::server {

// The events of sr_event_entries.
enum class EventKind : std::int16_t { FlagWorld = 1, Arena = 2 };

struct EventEntryRow {
    EventKind event = EventKind::FlagWorld;
    std::int64_t character = 0;
    std::string name;
    int level = 1;              // the highest level reached
    std::uint16_t server = 0;   // the game server it registered on
    std::uint16_t region = 0;   // where it registered from: its way home
    float x = 0, y = 0, z = 0;
    std::int64_t registered = 0; // Unix milliseconds
    std::int32_t mode = 0, kind = 0; // the arena's mode and map kind (0 for the flag world)
    std::int64_t group = 0;          // the arena's party or guild (0: alone)
};

// Made or replaced (one row per event and character).
bool SaveEventEntry(Database& db, const EventEntryRow& row, std::string& error);
bool DeleteEventEntry(Database& db, EventKind event, std::int64_t character, std::string& error);
// Every row of the event, then none (one transaction).
bool TakeEventEntries(Database& db, EventKind event, std::vector<EventEntryRow>& out, std::string& error);
bool LoadEventEntries(Database& db, EventKind event, std::vector<EventEntryRow>& out, std::string& error);

// The card's use (_AddFlagEventParticipant @JID): the account's row counted up, made the first time.
bool AddFlagEventParticipant(Database& db, std::int64_t jid, std::string& error);
// Its count (0: no row).
int FlagEventParticipantCount(Database& db, std::int64_t jid);

// The world's seasonal events (ours, sr_world_events; sr/game/WorldEventProtocol.h): the names of those on, sorted.
bool LoadWorldEvents(Database& db, std::vector<std::string>& active, std::string& error);
// One switched on or off (its row made the first time), and by whom.
bool SetWorldEvent(Database& db, const std::string& name, bool active, const std::string& by, std::string& error);

// The server events' missions (game/WinterEvent.h; docs/re/81-winter-event.md section 8): the original's reference
// (_RefServerEvent, its rewards _RefServerEventReward, _RefServerEventReward_ExpUPForPlayers, _RefServerEventReward_
// SpawnMonster; none when the database has no such tables) and its state (_ServerEvent).
struct ServerEventRef {
    std::uint32_t id = 0;
    int detectingType = 0;           // 0 a coded quest's reports, 1 another mission's completions
    std::uint32_t detectingTarget = 0;
    int notification = 0;            // which of the quest's reports it counts
    int conditionType = 0, conditionLevel = 0, condition = 0;
    int rewardTarget = 0;            // 1 everyone, 2 the one whose report completed it
    int delaySeconds = 0;            // GiveRewardDelayTime
    bool gauge = false;              // ActivateClientUI
    struct Reward {
        std::uint32_t rewardId = 0, refId = 0;
        int rewardClass = 0;         // 1 a timed increase for everyone, 2 a skill on the target, 3 a monster at a place
        bool master = false;
        int applySeconds = 0, expRatio = 0, spRatio = 0; // class 1
        std::uint16_t region = 0;                        // class 3
        float x = 0, y = 0, z = 0;
    };
    std::vector<Reward> rewards;
};
bool LoadServerEventRefs(Database& db, std::vector<ServerEventRef>& out, std::string& error);
struct ServerEventRow {
    std::uint32_t id = 0, completions = 0, goal = 0, progress = 0;
};
bool LoadServerEvents(Database& db, std::vector<ServerEventRow>& out, std::string& error);
bool SaveServerEvent(Database& db, const ServerEventRow& row, std::string& error);
// `amount` more progress on a mission, under its row's lock: its completions taken out (as often as the progress holds
// the goal, the rest kept) and, when one is, its goal set again from `online` (game::winter::MissionGoal). `completed`
// the completions now.
bool AddServerEventProgress(Database& db, const ServerEventRef& ref, std::uint32_t amount, int online, ServerEventRow& after,
                            std::uint32_t& completed, std::string& error);
// The players online in the shard (their sessions).
int OnlinePlayers(Database& db);
// The running timed increase (a class-1 reward): its end in Unix seconds; none: ends 0.
struct ServerEventBonus {
    std::uint32_t rewardId = 0, mission = 0;
    int expRatio = 0, spRatio = 0;
    std::int64_t ends = 0;
};
bool SaveServerEventBonus(Database& db, const ServerEventBonus& bonus, std::string& error);
bool LoadServerEventBonus(Database& db, std::vector<ServerEventBonus>& out, std::string& error);

} // namespace sr::server
