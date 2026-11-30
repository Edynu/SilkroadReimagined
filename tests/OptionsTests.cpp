#include <doctest/doctest.h>

#include <cstdio>

#include "sr/core/Options.h"
#include "frame/MemoryPlan.h"

using namespace sr::core;

TEST_CASE("options start as the original's defaults") {
    const Options o;
    CHECK(o.video.active == 0);
    CHECK(o.video.records[0][0] == 1); // middle quality
    CHECK(o.video.records[0][2] == 2); // scenery sight range 3
    CHECK(o.video.records[1] == o.video.records[0]);
    CHECK(o.video.SceneryDistance() == 3500.0f);
    CHECK(o.audio.bgm == 30);
    CHECK(AudioOptions::Defaults().bgm == 50);
    CHECK(o.sight == Sight::Free);
    CHECK(o.input.keys[0] == 'C');
    CHECK(o.input.keys[7] == 'M');
    CHECK(o.input.keys[8] == 9); // Tab
    CHECK(o.game.Get("ownName"));
    CHECK_FALSE(o.game.Get("hpWarning")); // warnings and the status windows start off ...
    CHECK(GameOptions::Reset().Get("hpWarning")); // ... the Default button turns them on
    CHECK_FALSE(GameOptions::Reset().Get("windowMode"));
    // The mouse: the right button turns the camera (method 1, the cursor free); no player's menu on a right click.
    CHECK(o.input.mouseMode == 0);
    CHECK(o.game.Get("cameraMethod1"));
    CHECK_FALSE(o.game.Get("cameraMethod2"));
    CHECK_FALSE(o.game.Get("actionShortcut"));
}

TEST_CASE("the camera's two rotation methods: one at a time") {
    GameOptions g = GameOptions::Initial();
    g.Set("cameraMethod2", true);
    CHECK(g.Get("cameraMethod2"));
    CHECK_FALSE(g.Get("cameraMethod1"));
    g.Set("cameraMethod2", false);
    CHECK(g.Get("cameraMethod1"));
    g.Set("cameraMethod1", false);
    CHECK(g.Get("cameraMethod2"));
    g.Set("actionShortcut", true); // the other rows stay as they are
    CHECK(g.Get("actionShortcut"));
    CHECK(g.Get("cameraMethod2"));
}

TEST_CASE("choosing a quality preset loads it; any other change makes the record custom") {
    VideoOptions v = VideoOptions::Defaults();
    REQUIRE(v.Change(0, 2)); // high
    CHECK(v.current()[0] == 2);
    CHECK(v.current()[2] == 4);
    CHECK(v.current()[4] == 1); // water reflection on
    // Editing one slot while a preset shows changes only that byte of the custom bank (the
    // original does not copy the preset into it): bloom off here, the rest as custom was.
    REQUIRE(v.Change(11, 0));
    CHECK(v.current()[0] == 4);
    CHECK(v.current()[11] == 0);
    CHECK(v.current()[2] == 2);
    REQUIRE(v.Change(0, 0)); // low preset: the custom bank is kept
    CHECK(v.current()[2] == 0);
    REQUIRE(v.Change(0, 4)); // back to custom: the kept bank
    CHECK(v.current()[11] == 0);
    CHECK(v.current()[2] == 2);
    CHECK_FALSE(v.Change(2, 5));  // out of range
    CHECK_FALSE(v.Change(14, 0)); // an unused slot
    CHECK_FALSE(v.Change(0, -1));
    v.ResetActive();
    CHECK(v.current() == VideoOptions::Defaults().current());
    // the other record was never touched
    CHECK(v.records[1] == VideoOptions::Defaults().records[1]);
}

TEST_CASE("a key is bound to one command; some keys are refused") {
    InputOptions in = InputOptions::Defaults();
    REQUIRE(in.Capture(0, 'I')); // the character window takes I from the inventory
    CHECK(in.keys[0] == 'I');
    CHECK(in.keys[1] == 0);
    CHECK_FALSE(in.Capture(0, 27));  // Esc
    CHECK_FALSE(in.Capture(0, 37));  // an arrow
    CHECK_FALSE(in.Capture(0, '5')); // the number row is the quickslots
    CHECK_FALSE(in.Capture(40, 'B'));
    CHECK(in.keys[0] == 'I');
    CHECK(InputOptions::KeyName(112) == "F1");
    CHECK(InputOptions::KeyName('C') == "C");
    CHECK(InputOptions::KeyName(9) == "Tab");
    CHECK(std::string(InputOptions::Label(0)) == "UIIT_STT_CHARACTER");
}

TEST_CASE("the audio curve") {
    CHECK(AudioOptions::Gain(0, false) == doctest::Approx(0.1f)); // -20 dB: the original never silences at 0
    CHECK(AudioOptions::Gain(100, true) == 0.0f);
    CHECK(AudioOptions::Gain(100, false) == doctest::Approx(1.0f));
    CHECK(AudioOptions::Gain(50, false) == doctest::Approx(0.3162f).epsilon(0.01)); // -10 dB
}

TEST_CASE("options survive a round trip through their file text; bad lines are ignored") {
    Options o;
    o.video.Change(0, 2);
    o.video.active = 1;
    o.video.displayWidth = 1280;
    o.video.displayHeight = 720;
    o.video.frameLimit = 120;
    o.video.windowMode = 1;
    o.video.antiAliasing = 1;
    o.video.anisotropy = 4;
    o.video.sunShadows = 2;
    o.video.lightEffects = 1;
    o.video.lensFlare = 2;
    o.video.bloom = 1;
    o.video.toneMapping = 2;
    o.video.ambientOcclusion = 2;
    o.video.foliageSway = 1;
    o.audio.bgm = 7;
    o.audio.muteEffects = true;
    o.sight = Sight::ThirdPerson;
    o.input.mouseMode = 1;
    o.input.Capture(3, 'B');
    o.game.Set("monsterNames", false);
    o.game.Set("hpWarning", true);
    o.game.beginnerMark = false;
    o.online.players = 120;
    o.online.monsters = 60;
    const Options back = Options::Parse(o.Serialize());
    CHECK(back.online.players == 120);
    CHECK(back.online.monsters == 60);
    CHECK(Options::Parse("online.players=5000\n").online.players == 0); // past the most: kept at the default
    // The Beta page's movement: Classic by default, Pathfinding kept, a word it does not know ignored.
    CHECK(Options{}.beta.movement == BetaOptions::Movement::Classic);
    Options moving;
    moving.beta.movement = BetaOptions::Movement::Pathfinding;
    CHECK(Options::Parse(moving.Serialize()).beta.movement == BetaOptions::Movement::Pathfinding);
    CHECK(Options::Parse("beta.movement=flying\n").beta.movement == BetaOptions::Movement::Classic);
    // The names over heads: the original's by default, ours kept.
    CHECK(!Options{}.beta.namesFar);
    Options far;
    far.beta.namesFar = true;
    CHECK(Options::Parse(far.Serialize()).beta.namesFar);
    CHECK(!Options::Parse("beta.names=everywhere\n").beta.namesFar);
    // The muffled sounds behind walls (ours): off by default, kept.
    CHECK(!Options{}.beta.soundOcclusion);
    Options muffled;
    muffled.beta.soundOcclusion = true;
    CHECK(Options::Parse(muffled.Serialize()).beta.soundOcclusion);
    // The extra quick bar: the original's defaults without the file (open, down, two lines, see-through, neither locked
    // nor fixed); its settings kept.
    const ExtraBarOptions bar0 = Options{}.extraBar;
    CHECK((bar0.open && bar0.vertical && bar0.twoLines && bar0.seeThrough && !bar0.locked && !bar0.fixed));
    Options barred;
    barred.extraBar = {false, false, false, false, true, true};
    const ExtraBarOptions bar1 = Options::Parse(barred.Serialize()).extraBar;
    CHECK((!bar1.open && !bar1.vertical && !bar1.twoLines && !bar1.seeThrough && bar1.locked && bar1.fixed));
    CHECK(back.video.active == 1);
    CHECK(back.video.records == o.video.records);
    CHECK(back.video.custom == o.video.custom);
    CHECK(back.video.displayWidth == 1280);
    CHECK(back.video.displayHeight == 720);
    CHECK(back.video.frameLimit == 120);
    CHECK(back.video.windowMode == 1);
    CHECK(back.video.antiAliasing == 1);
    CHECK(back.video.anisotropy == 4);
    CHECK(back.video.sunShadows == 2);
    CHECK(back.video.lightEffects == 1);
    CHECK(back.video.lensFlare == 2);
    CHECK(back.video.bloom == 1);
    CHECK(back.video.toneMapping == 2);
    CHECK(back.video.ambientOcclusion == 2);
    CHECK(back.video.foliageSway == 1);
    CHECK(Options::Parse("video.toneMapping=3\n").video.toneMapping == 0); // out of range: kept at the default
    CHECK(Options::Parse("video.lensFlare=0\n").video.lensFlare == 0);
    CHECK(back.video.AnisotropyLevel() == 16.0f);
    CHECK(Options::Parse("video.frameLimit=-1\n").video.frameLimit == -1); // unlimited
    CHECK(Options::Parse("video.frameLimit=144\n").video.frameLimit == 144);
    CHECK(Options::Parse("video.antiAliasing=4\n").video.antiAliasing == 4); // MSAA 8x
    CHECK(Options::Parse("video.antiAliasing=4\n").video.Samples() == 8u);
    CHECK(Options::Parse("video.antiAliasing=5\n").video.antiAliasing == 0);
    CHECK(back.video.Samples() == 1u); // FXAA renders one sample
    CHECK(back.audio.bgm == 7);
    CHECK(back.audio.muteEffects);
    CHECK(back.sight == Sight::ThirdPerson);
    CHECK(back.input.mouseMode == 1);
    CHECK(back.input.keys == o.input.keys);
    CHECK_FALSE(back.game.Get("monsterNames"));
    CHECK(back.game.Get("hpWarning"));
    CHECK_FALSE(back.game.beginnerMark);

    const Options bad = Options::Parse(
        "video.active=7\naudio.bgm=300\naudio.effects=abc\ncamera.sight=9\nvideo.display=1x1\nvideo.frameLimit=77\n"
        "input.keys=1,2,3\nvideo.record0=1,2,3\ngame.nothing=1\ngarbage\n# comment\n\nvideo.frameLimit=60\n");
    CHECK(bad.video.active == 0);
    CHECK(bad.audio.bgm == 30);
    CHECK(bad.audio.effects == 50);
    CHECK(bad.sight == Sight::Free);
    CHECK(bad.video.displayWidth == 0);
    CHECK(bad.video.frameLimit == 60); // the one good line still counts
    CHECK(bad.input.keys == InputOptions::Defaults().keys);
    CHECK(bad.video.records == VideoOptions::Defaults().records);

    // two commands on one key: the line is refused as a whole
    const Options clash = Options::Parse("input.keys=67,67,83,65,80,81,85,77,9,72,90,88,78,71,45,36,33,46,35,34,82,84,87,69,89,70,0,0,0,0,86,76,0,0\n");
    CHECK(clash.input.keys == InputOptions::Defaults().keys);
}

TEST_CASE("options load from and save to a file") {
    const std::string path = "sr_options_test.cfg";
    Options o;
    o.audio.environment = 12;
    REQUIRE(o.Save(path));
    Options loaded;
    REQUIRE(Options::Load(path, loaded));
    CHECK(loaded.audio.environment == 12);
    std::remove(path.c_str());
    CHECK_FALSE(Options::Load("no_such_options_file.cfg", loaded));
}

TEST_CASE("MemoryPlan: the video memory reserved by what the driver gives") {
    using sr::client::PlanMemory;
    constexpr std::uint64_t MiB = 1ull << 20;
    // Not known, and a large card: everything as before, the 8192 atlas.
    for (const std::uint64_t budget : {std::uint64_t{0}, 6144 * MiB, 15569 * MiB}) {
        const auto p = PlanMemory(budget);
        CHECK(p.geometryMib == 512);
        CHECK(p.skinMib == 256);
        CHECK(p.shadowAtlasMax == 8192);
    }
    // Under 6 GiB: the 4096 atlas at most (the user's threshold), the rest as large as fits.
    const auto medium = PlanMemory(6143 * MiB);
    CHECK(medium.shadowAtlasMax == 4096);
    CHECK(medium.geometryMib == 512);
    CHECK(medium.skinMib == 192);
    const auto small = PlanMemory(2048 * MiB);
    CHECK(small.shadowAtlasMax == 4096);
    CHECK(small.geometryMib == 384);
    CHECK(small.skinMib == 128);
    const auto smallest = PlanMemory(1536 * MiB);
    CHECK(smallest.shadowAtlasMax == 2048);
    CHECK(smallest.geometryMib == 256);
    CHECK(smallest.skinMib == 96);
    // What the smallest reserves beside the textures' 40 % stays within the budget with room for the draw lists and the
    // screen's targets (about 250 MiB).
    const std::uint64_t reserved = 1536 * 2 / 5 + smallest.geometryMib + smallest.skinMib + 2ull * 2048 * 2048 * 4 / MiB + 250;
    CHECK(reserved < 1536);
}
