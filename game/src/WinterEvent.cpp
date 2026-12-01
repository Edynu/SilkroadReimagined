#include "sr/game/WinterEvent.h"

#include <algorithm>
#include <cstdlib>

namespace sr::game::winter {

namespace {

constexpr std::uint16_t Region(int x, int y) { return std::uint16_t((y << 8) | x); }

// The original's table (the winter quest's set-up in the game server; codenames, counts and float weights as it has
// them). The Halloween avatars and the 11-degree A weapons are its rare rows (0.905 % in all).
constexpr std::array<SwapPrize, 35> kPrizes{{
    {"ITEM_EVENT_AVATAR_M_NEWHALLOWEEN", 1, 0.05f},
    {"ITEM_EVENT_AVATAR_M_NEWHALLOWEEN_ATTACH", 1, 0.045f},
    {"ITEM_EVENT_AVATAR_M_NEWHALLOWEEN_HAT", 1, 0.045f},
    {"ITEM_EVENT_AVATAR_W_NEWHALLOWEEN", 1, 0.045f},
    {"ITEM_EVENT_AVATAR_W_NEWHALLOWEEN_ATTACH", 1, 0.045f},
    {"ITEM_EVENT_AVATAR_W_NEWHALLOWEEN_HAT", 1, 0.045f},
    {"ITEM_EU_AXE_11_A", 1, 0.045f},
    {"ITEM_EU_CROSSBOW_11_A", 1, 0.045f},
    {"ITEM_EU_DAGGER_11_A", 1, 0.045f},
    {"ITEM_EU_DARKSTAFF_11_A", 1, 0.045f},
    {"ITEM_EU_HARP_11_A", 1, 0.045f},
    {"ITEM_EU_STAFF_11_A", 1, 0.045f},
    {"ITEM_EU_SWORD_11_A", 1, 0.045f},
    {"ITEM_EU_TSTAFF_11_A", 1, 0.045f},
    {"ITEM_EU_TSWORD_11_A", 1, 0.045f},
    {"ITEM_CH_BLADE_11_A", 1, 0.045f},
    {"ITEM_CH_BOW_11_A", 1, 0.045f},
    {"ITEM_CH_SPEAR_11_A", 1, 0.045f},
    {"ITEM_CH_SWORD_11_A", 1, 0.045f},
    {"ITEM_CH_TBLADE_11_A", 1, 0.045f},
    {"ITEM_EVENT_BALLOON_A_EDENP_DMG_ABS", 1, 5.0f},
    {"ITEM_EVENT_BALLOON_A_EDENP_DMG_UP", 1, 5.0f},
    {"ITEM_EVENT_BALLOON_B_EDENP_INT", 1, 5.0f},
    {"ITEM_EVENT_BALLOON_B_EDENP_STR", 1, 5.0f},
    {"ITEM_EVENT_DAMAGE_ABS_20P_SCROLL", 1, 5.0f},
    {"ITEM_EVENT_DAMAGE_INC_20P_SCROLL", 1, 5.0f},
    {"ITEM_EVENT_GLOBAL_CHATTING", 1, 5.0f},
    {"ITEM_EVENT_REVERSE_RETURN_SCROLL", 1, 4.095f},
    {"ITEM_EVENT_RETURN_SCROLL_HIGH_SPEED", 1, 15.0f},
    {"ITEM_EVENT_REPAIR_HAMMER", 1, 15.0f},
    {"ITEM_EVENT_COS_C_SCARABAEUS_SCROLL", 1, 6.0f},
    {"ITEM_EVENT_COS_C_WILDPIG_SCROLL", 1, 6.0f},
    {"ITEM_EVENT_COS_C_OSTRICH_SCROLL", 1, 6.0f},
    {"ITEM_EVENT_COS_C_PEGASUS_SCROLL", 1, 6.0f},
    {"ITEM_EVENT_COS_C_RUDOLPH", 1, 6.0f},
}};

// Ours: 110 before each town's big iSRO tree (our decorations' x_mas_tree01), on the way to the town's Event So-Ok,
// facing that way (her nests in Tab_RefNest, tactics 1105).
constexpr std::array<Place, 5> kSanta{{
    {"Jangan", {Region(168, 97), 1198.2f, -33.2f, 770.0f}, -0.853f},
    {"Donwhang", {Region(153, 102), 896.9f, -106.7f, 1097.7f}, 0.075f},
    {"Hotan", {Region(135, 92), 1316.9f, 244.0f, 325.5f}, -1.334f},
    {"Constantinople", {Region(79, 105), 1064.9f, 81.5f, 1083.6f}, -1.330f},
    {"Samarkand", {Region(107, 106), 1627.3f, 179.1f, 1590.2f}, 1.312f},
}};

constexpr int kOpenWorld = 128 * 256; // the open world's region ids (y < 128)
constexpr int kFillReach = 3;          // a nameless field takes a land this many regions out at most

} // namespace

void SnowMap::Build(const std::unordered_map<std::uint16_t, std::string>& regionCodes) {
    snow_.assign(kOpenWorld, kNone);
    const auto snowOf = [](std::string_view land) {
        if (std::find(kCoveredLands.begin(), kCoveredLands.end(), land) != kCoveredLands.end()) return std::uint8_t(kCovered);
        if (std::find(kFallingLands.begin(), kFallingLands.end(), land) != kFallingLands.end()) return std::uint8_t(kFalls);
        return std::uint8_t(kNone);
    };
    // Each named region's land (an index into `lands`, in their names' order, so a tie goes the same way on every side;
    // -1 none).
    const auto landOf = [](const std::string& key) -> std::string {
        const std::size_t end = key.starts_with("RN_") ? key.find('_', 3) : std::string::npos;
        return end == std::string::npos ? std::string() : key.substr(3, end - 3);
    };
    std::vector<std::string> lands;
    for (const auto& [region, key] : regionCodes) {
        if (const std::string name = landOf(key); region < kOpenWorld && !name.empty()) lands.push_back(name);
    }
    std::sort(lands.begin(), lands.end());
    lands.erase(std::unique(lands.begin(), lands.end()), lands.end());
    std::vector<int> land(kOpenWorld, -1);
    for (const auto& [region, key] : regionCodes) {
        const std::string name = landOf(key);
        if (region >= kOpenWorld || name.empty()) continue;
        land[region] = int(std::lower_bound(lands.begin(), lands.end(), name) - lands.begin());
    }
    if (lands.empty()) {
        for (const Place& p : kSanta) snow_[p.position.region] = kCovered;
        return;
    }
    std::vector<int> count(lands.size());
    for (int region = 0; region < kOpenWorld; ++region) {
        int found = land[region];
        const int x = region & 0xFF, y = region >> 8;
        for (int d = 1; found < 0 && d <= kFillReach; ++d) {
            std::fill(count.begin(), count.end(), 0);
            for (int dy = -d; dy <= d; ++dy) {
                for (int dx = -d; dx <= d; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != d) continue;
                    const int nx = x + dx, ny = y + dy;
                    if (nx < 0 || nx > 255 || ny < 0 || ny >= 128) continue;
                    if (const int l = land[(ny << 8) | nx]; l >= 0) ++count[std::size_t(l)];
                }
            }
            const auto most = std::max_element(count.begin(), count.end());
            if (*most > 0) found = int(most - count.begin());
        }
        if (found >= 0) snow_[std::size_t(region)] = snowOf(lands[std::size_t(found)]);
    }
}

std::uint32_t MissionGoal(int conditionType, int level, int condition, int online) {
    if (conditionType != 0) return std::uint32_t(std::max(1, condition));
    return std::uint32_t(std::max(0, level) * std::max(0, online) + 100);
}

MissionStep CompleteMission(std::uint64_t progress, std::uint32_t goal) {
    if (goal == 0) return {0, std::uint32_t(std::min<std::uint64_t>(progress, 0xFFFFFFFFu))};
    return {std::uint32_t(progress / goal), std::uint32_t(progress % goal)};
}

bool OffersPrizes(std::string_view npcCodename) { return npcCodename == flag::kSoOk || npcCodename == kSantaSoOk; }

std::span<const SwapPrize> Prizes() { return kPrizes; }

int Rounds(std::uint32_t snowflakes, std::uint32_t pines, int freePlaces, bool pineRule) {
    int rounds = int(snowflakes / std::uint32_t(kFlakesAPrize));
    if (pineRule) rounds = std::min(rounds, int(pines / std::uint32_t(kPinesAPrize)));
    return std::max(0, std::min(rounds, freePlaces));
}

std::span<const Place> SantaPlaces() { return kSanta; }

} // namespace sr::game::winter
