#pragma once

// The winter event (the original's WINTER_EVENT_2009, under our world event "christmas", WorldEventProtocol.h): its
// snowmen, snowflakes and So-Ok's prizes, the rules both sides share. While the event is on:
// - half of the champion hatches in the open world come out as normal Snow Slaves (the hatch's replacement row);
// - a Snow Slave killed drops one snowflake on the original's 51 in 101;
// - Event So-Ok, and Santa So-Ok before each town's big tree (ours), offer the "Snow Flake Event": 10 snowflakes and
//   (the original's rule, a shard setting) 1 pine tree a prize drawn from the table, as many rounds as the bag allows.

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "sr/game/FlagWorld.h"
#include "sr/game/WorldProtocol.h"

namespace sr::game::winter {

// The world event this one runs under.
inline constexpr std::string_view kWorldEvent = "christmas";

// The snowman ("Snow Slave"): the hatch's replacement row (a champion, grade 1, becomes it as a normal monster, grade 0,
// at weight 50 of the weights' sum but at least 100: half the time).
inline constexpr std::string_view kSnowman = "MOB_EV_WINTER_SNOWMAN";
inline constexpr int kReplacedGrade = 1, kSnowmanGrade = 0;
inline constexpr float kSnowmanWeight = 50.0f;

// Its snowflake: one, when the original's rand() % 101 <= 50.
inline constexpr std::string_view kSnowflake = "ITEM_ETC_E091216_SNOWFLAKE";
inline constexpr int kSnowflakeRoll = 50;

// So-Ok's coded quest QEV_WINTER_EVENT_2009.
inline constexpr std::uint16_t kQuestId = 20000;
inline constexpr std::string_view kQuestCodename = "QEV_WINTER_EVENT_2009", kQuestTitle = "SN_QEV_SERVER_EVENT_QUEST_A";
inline constexpr std::string_view kPine = "ITEM_ETC_E091216_PINE";
inline constexpr int kFlakesAPrize = 10, kPinesAPrize = 1;
// Its talks: A greeting (rows B and Exit), B the swap's row, C given, D bag full, E too few.
inline constexpr std::string_view kTalkA = "SN_TALK_QEV_SERVER_EVENT_QUEST_A", kTalkB = "SN_TALK_QEV_SERVER_EVENT_QUEST_B",
                                  kTalkC = "SN_TALK_QEV_SERVER_EVENT_QUEST_C", kTalkD = "SN_TALK_QEV_SERVER_EVENT_QUEST_D",
                                  kTalkE = "SN_TALK_QEV_SERVER_EVENT_QUEST_E";

// The NPCs that offer it: Event So-Ok (the original's), Santa So-Ok (ours, while the event is on).
inline constexpr std::string_view kSantaSoOk = "NPC_CH_EVENT_SANTA_KISAENG1";
bool OffersPrizes(std::string_view npcCodename);

// The prize table (the original's, 35 rows; the weights sum to 100). Drawn with game::DrawPrize.
std::span<const SwapPrize> Prizes();

// How many prizes a player gets in one talk: a round takes 10 snowflakes and (`pines`) a pine and needs a free place in
// the bag for its prize; rounds while all three last. (The original's loop counts the snowflakes once, before its first
// round, so a pine alone still won a prize once they ran out; ours never.)
int Rounds(std::uint32_t snowflakes, std::uint32_t pines, int freePlaces, bool pineRule);

// Santa So-Ok's places (ours): before each town's big tree, facing the square.
struct Place {
    std::string_view town;
    proto::WorldPosition position;
    float yaw = 0; // 0: +z
};
std::span<const Place> SantaPlaces();

// Where the snow lies and falls while the event is on (ours, the plan's D5 as the user set it on 2026-12-01), by the
// map's lands: the land of a region is the prefix of its area key in regioncode.txt (RN_<land>_<place>,
// assets::LoadRegionCodes). China (CH: Jangan and its fields, the Bandit's Mountain Stronghold among them), the Oasis
// Kingdom (OA: Hotan and the Tarim basin; not the Taklamakan, TK), Central Asia (CA: Samarkand) and Europe (EU:
// Constantinople) lie under snow, and it falls there; West China (WC: Donwhang) keeps its own ground, the snow falling on
// it. A field of no name (xxx) is in the land most of its nearest named regions are in (the first ring around it that
// holds any, up to 3 regions out). Snowing at kSnowAmount.
inline constexpr std::uint8_t kSnowAmount = 96;
inline constexpr std::array<std::string_view, 4> kCoveredLands{"CH", "OA", "CA", "EU"};
inline constexpr std::array<std::string_view, 1> kFallingLands{"WC"};
class SnowMap {
public:
    // From regioncode.txt's areas (region -> key). Without any (the game files missing): the five towns of Santa's
    // places alone, covered.
    void Build(const std::unordered_map<std::uint16_t, std::string>& regionCodes);
    bool Covered(std::uint16_t region) const { return At(region) == kCovered; }
    bool Falling(std::uint16_t region) const { return At(region) != kNone; }

private:
    enum : std::uint8_t { kNone = 0, kFalls = 1, kCovered = 2 };
    std::uint8_t At(std::uint16_t region) const { return region < snow_.size() ? snow_[region] : kNone; }
    std::vector<std::uint8_t> snow_; // by region id, the open world's (y < 128)
};

// The server events (the missions; docs/re/81-winter-event.md section 8; the original's _RefServerEvent rows): the shard
// counts a mission's progress; at its goal it is completed (as often as the progress holds the goal, the rest kept) and
// its reward given after its delay. A goal of condition type 0 is set again at each completion from the players online:
// level x online + 100; one of type 1 is its fixed condition.
inline constexpr std::uint32_t kGaugeMission = 30001; // the snowflakes': its gauge by the minimap (ActivateClientUI)
inline constexpr int kExchangeNotification = 2, kKillNotification = 1; // the quest's two reports
std::uint32_t MissionGoal(int conditionType, int level, int condition, int online);
struct MissionStep {
    std::uint32_t completions = 0, progress = 0; // completed now, and the progress left
};
MissionStep CompleteMission(std::uint64_t progress, std::uint32_t goal);

} // namespace sr::game::winter
