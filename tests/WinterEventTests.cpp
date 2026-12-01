#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <random>
#include <set>
#include <string>
#include <thread>

#include "sr/assets/FileSystem.h"
#include "sr/assets/GameData.h"
#include "sr/assets/RegionInfo.h"
#include "sr/assets/Terrain.h"
#include "sr/core/Jobs.h"
#include "sr/game/WinterEvent.h"
#include "sr/server/Monsters.h"
#include "sr/server/World.h"

using namespace std::chrono_literals;
using namespace sr;
namespace proto = sr::game::proto;
namespace w = sr::game::winter;

TEST_CASE("The winter event: So-Ok's 35 prizes, their draw within 1 % over 100,000 draws, the rounds of one talk, Santa's places") {
    const auto prizes = w::Prizes();
    REQUIRE(prizes.size() == 35);
    float sum = 0, rare = 0;
    std::set<std::string_view> items;
    for (const game::SwapPrize& p : prizes) {
        sum += p.weight;
        if (p.weight < 1.0f) rare += p.weight;
        CHECK(p.count == 1);
        items.insert(p.item);
    }
    CHECK(items.size() == 35);
    CHECK(sum == doctest::Approx(100.0f).epsilon(0.0001));
    CHECK(rare == doctest::Approx(0.905f).epsilon(0.001)); // the Halloween avatars and the 11-degree A weapons
    CHECK(prizes.front().item == "ITEM_EVENT_AVATAR_M_NEWHALLOWEEN");
    CHECK(prizes.back().item == "ITEM_EVENT_COS_C_RUDOLPH");
    CHECK(game::DrawPrize(prizes, 0.0f) == 0);
    CHECK(game::DrawPrize(prizes, 100.0f) == 34);
    std::mt19937 random(9);
    std::array<int, 35> counts{};
    constexpr int kDraws = 100'000;
    for (int i = 0; i < kDraws; ++i) {
        const float r = float(std::uniform_int_distribution<int>(0, 32767)(random)) / 32767.0f * 100.0f;
        ++counts[game::DrawPrize(prizes, r)];
    }
    for (std::size_t i = 0; i < counts.size(); ++i) CHECK(std::abs(100.0 * counts[i] / kDraws - prizes[i].weight) < 1.0);

    // A round takes 10 snowflakes and (the pine rule) a pine and needs a free place; never a prize for a pine alone.
    CHECK(w::Rounds(25, 5, 10, true) == 2);
    CHECK(w::Rounds(25, 1, 10, true) == 1);
    CHECK(w::Rounds(25, 0, 10, true) == 0);
    CHECK(w::Rounds(9, 9, 10, true) == 0);
    CHECK(w::Rounds(25, 0, 10, false) == 2);
    CHECK(w::Rounds(100, 10, 3, true) == 3);
    CHECK(w::Rounds(100, 10, 0, true) == 0);

    CHECK(w::OffersPrizes("NPC_CH_EVENT_KISAENG1"));
    CHECK(w::OffersPrizes("NPC_CH_EVENT_SANTA_KISAENG1"));
    CHECK_FALSE(w::OffersPrizes("NPC_CH_SMITH"));
    REQUIRE(w::SantaPlaces().size() == 5);
    for (const w::Place& p : w::SantaPlaces()) {
        CAPTURE(p.town);
        CHECK(p.position.x >= 0.0f);
        CHECK(p.position.x < 1920.0f);
        CHECK(p.position.z >= 0.0f);
        CHECK(p.position.z < 1920.0f);
        CHECK(p.position.layer == 0);
    }
}

TEST_CASE("The winter event's snow: China with its bandits' stronghold, Hotan, Samarkand and Constantinople under it, Donwhang's own ground, the Taklamakan dry (game files)") {
    // Without the game files: Santa's towns alone.
    w::SnowMap bare;
    bare.Build({});
    for (const w::Place& p : w::SantaPlaces()) CHECK(bare.Covered(p.position.region));
    CHECK_FALSE(bare.Falling(assets::RegionId(160, 91)));

    const char* gameDir = std::getenv("SR_GAME_DIR");
    if (gameDir == nullptr) {
        MESSAGE("SR_GAME_DIR not set: skipped");
        return;
    }
    std::string error;
    assets::FileSystem fs;
    REQUIRE_MESSAGE(assets::MountGameArchives(fs, gameDir, error), error);
    const auto codes = assets::LoadRegionCodes(fs, error);
    REQUIRE_MESSAGE(!codes.empty(), error);
    CHECK(codes.at(assets::RegionId(168, 97)) == "RN_CH_JANGAN");
    w::SnowMap snow;
    snow.Build(codes);
    const auto covered = [&](int x, int y) { return snow.Covered(assets::RegionId(x, y)); };
    const auto falling = [&](int x, int y) { return snow.Falling(assets::RegionId(x, y)); };
    // Every town of Santa's but Donwhang lies under it; Donwhang has it falling on its own ground.
    for (const w::Place& p : w::SantaPlaces()) {
        CAPTURE(p.town);
        CHECK(snow.Falling(p.position.region));
        CHECK(snow.Covered(p.position.region) == (p.town != "Donwhang"));
    }
    CHECK(covered(160, 91));  // the Bandit's Mountain Stronghold (RN_CH_BANDITDEN)
    CHECK(covered(171, 92));  // the China Tomb
    CHECK(covered(165, 96));  // a field of no name between Jangan and the West Ferry: China's
    CHECK(covered(148, 92));  // the Black Robber Den (the Oasis Kingdom)
    CHECK(covered(77, 105));  // Constantinople
    CHECK(covered(72, 101));  // the Hill of Injustice (Europe)
    CHECK(covered(111, 105)); // the Hun post (Central Asia)
    CHECK_FALSE(covered(152, 99)); // Earth Ghost Canyon (West China): its own ground
    CHECK(falling(152, 99));
    CHECK_FALSE(falling(130, 99)); // the Taklamakan: neither
    CHECK_FALSE(falling(95, 102)); // Asia Minor: neither
    CHECK_FALSE(falling(188, 100)); // the Roc's peak: neither
}

TEST_CASE("The winter event's snowmen: half of the champions hatch as normal Snow Slaves by their own data, never a giant, never in an instance, none once off (game files)") {
    const char* gameDir = std::getenv("SR_GAME_DIR");
    if (gameDir == nullptr) {
        MESSAGE("SR_GAME_DIR not set: skipped");
        return;
    }
    std::string error;
    assets::FileSystem fs;
    REQUIRE_MESSAGE(assets::MountGameArchives(fs, gameDir, error), error);
    assets::CharacterTable characters;
    REQUIRE_MESSAGE(characters.Load(fs, error), error);
    const assets::ObjectRow* tiger = characters.Find(std::string_view("MOB_CH_TIGER"));
    const assets::ObjectRow* snowman = characters.Find(w::kSnowman);
    REQUIRE(tiger != nullptr);
    REQUIRE(snowman != nullptr);
    CHECK(snowman->level == 1);

    // Two nests of one tiger whose every hatch is a champion or a giant (champion% 101): one in the open world, one in an
    // instance (layer 7).
    const std::uint16_t region = assets::RegionId(168, 97);
    const auto nest = [&](float x, std::uint32_t layer) {
        server::MonsterNest n;
        n.refObjId = tiger->refObjId;
        n.position = {region, x, 0.0f, 1300.0f, layer};
        n.spawnRadius = 5;
        n.radius = 50;
        n.delayMin = n.delayMax = 0.05f;
        n.maxCount = 1;
        n.championPercent = 101;
        return n;
    };
    core::JobSystem jobs(2);
    server::WorldConfig config;
    server::World world(config, jobs, &fs);
    server::Monsters monsters(world, characters, nullptr, {nest(1200, 0), nest(400, 7)}, 23);
    monsters.SetHatchReplacements({{snowman->refObjId, w::kReplacedGrade, w::kSnowmanGrade, w::kSnowmanWeight}});
    std::vector<server::WorldMessage> out;
    auto clock = server::WorldClock::now();
    const auto pump = [&](const std::function<bool()>& until) {
        for (int i = 0; i < 2000; ++i) {
            world.Update(server::WorldClock::now(), out);
            clock = std::max(clock, server::WorldClock::now());
            server::Monsters::Events events;
            monsters.Update(clock, {}, events);
            out.clear();
            if (until()) return true;
            std::this_thread::sleep_for(2ms);
        }
        return false;
    };
    const auto at = [&](float x, std::uint32_t layer) {
        for (const std::uint32_t e : monsters.Near({region, x, 0, 1300, layer}, 100)) {
            if (monsters.Hp(e) > 0) return e;
        }
        return 0u;
    };
    server::WorldPlayer player;
    player.peer = 1;
    player.character = 77;
    player.position = {region, 800, 0, 1300};
    player.dropOnGround = true;
    const std::uint32_t me = world.Enter(player);
    struct Kill {
        std::uint32_t refObjId = 0;
        std::uint8_t rarity = 0;
        std::uint32_t hp = 0;
    };
    const auto kill = [&](float x, std::uint32_t layer) {
        std::uint32_t victim = 0;
        REQUIRE(pump([&] { return (victim = at(x, layer)) != 0; }));
        const std::uint32_t hp = monsters.Hp(victim);
        CHECK(monsters.RefOf(victim) != 0);
        const server::Monsters::Damaged d = monsters.Damage(victim, me, 2'000'000'000, clock);
        clock += std::chrono::milliseconds(1100);
        REQUIRE(d.killed);
        return Kill{d.refObjId, d.rarity, hp};
    };

    // The open world: champions half the time Snow Slaves (normal, the snowman's own health); giants never.
    int snowmen = 0, champions = 0, giants = 0;
    for (int i = 0; i < 120; ++i) {
        const Kill k = kill(1200, 0);
        if (k.refObjId == snowman->refObjId) {
            ++snowmen;
            CHECK((k.rarity & 0x0F) == 0);
            CHECK(k.hp == proto::MonsterMaxHp(snowman->maxHp, k.rarity));
        } else {
            CHECK(k.refObjId == tiger->refObjId);
            const int grade = k.rarity & 0x0F;
            CHECK((grade == 1 || grade == 4));
            (grade == 1 ? champions : giants) += 1;
        }
    }
    MESSAGE("120 hatches: ", snowmen, " Snow Slaves, ", champions, " champions, ", giants, " giants");
    // 86 in 101 a champion, half of them a snowman: about 51 of 120.
    CHECK(snowmen >= 30);
    CHECK(snowmen <= 75);
    CHECK(champions > 0);
    // An instance's nest: never one.
    for (int i = 0; i < 30; ++i) CHECK(kill(400, 7).refObjId == tiger->refObjId);
    // Off: none.
    monsters.SetHatchReplacements({});
    for (int i = 0; i < 40; ++i) CHECK(kill(1200, 0).refObjId == tiger->refObjId);
}
