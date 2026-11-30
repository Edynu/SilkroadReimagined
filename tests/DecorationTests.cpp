#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>

#include "sr/assets/Decorations.h"
#include "sr/assets/FileSystem.h"

using namespace sr::assets;

TEST_CASE("Decorations: a set's file read line by line") {
    std::vector<Decoration> out;
    std::string error;
    const char* text =
        "# region  x  y  z  yaw  model\r\n"
        "168,97  1043.200  12.000  811.500  1.570796  res\\etc\\x_mas\\x_mas_tree01.bsr\r\n"
        "\n"
        "   79,105\t-5.5 83.873 1317.36 0 res\\etc\\summer_event\\sum_event_pillar_one.bsr 1.25  # a comment\n"
        "135,92 1 2 3 -3.14159 compound\\struct\\etc\\x_mas\\x_mas_boxset01.cpd";
    REQUIRE(DecodeDecorations(text, out, error));
    REQUIRE(out.size() == 3);
    CHECK(out[0].regionId == ((97 << 8) | 168));
    CHECK(out[0].position[0] == doctest::Approx(1043.2f));
    CHECK(out[0].position[2] == doctest::Approx(811.5f));
    CHECK(out[0].yaw == doctest::Approx(1.570796f));
    CHECK(out[0].scale == 1.0f);
    CHECK(out[0].model == "res\\etc\\x_mas\\x_mas_tree01.bsr");
    CHECK(out[1].regionId == ((105 << 8) | 79));
    CHECK(out[1].position[0] == doctest::Approx(-5.5f));
    CHECK(out[1].scale == doctest::Approx(1.25f));
    CHECK(out[2].model == "compound\\struct\\etc\\x_mas\\x_mas_boxset01.cpd");

    for (const char* bad : {"168 97 1 2 3 0 a.bsr", "300,97 1 2 3 0 a.bsr", "168,97 1 2 x 0 a.bsr", "168,97 1 2 3 0",
                            "168,97 1 2 3 0 a.bsr 0", "168,97 1 2 3 0 a.bsr 1 extra", "168,97 1 2 3 nan a.bsr"}) {
        CAPTURE(bad);
        CHECK_FALSE(DecodeDecorations(bad, out, error));
        CHECK(out.empty());
        CHECK(error.starts_with("line 1:"));
    }
    CHECK(DecodeDecorations("", out, error));
    CHECK(out.empty());
}

TEST_CASE("Decorations: a set's name names its file, and nothing else") {
    CHECK(DecorationSetPath("christmas") == "reimagined\\events\\christmas\\decorations.txt");
    CHECK(DecorationSetPath("summer_2027") == "reimagined\\events\\summer_2027\\decorations.txt");
    CHECK(DecorationSetPath("").empty());
    CHECK(DecorationSetPath("Christmas").empty());
    CHECK(DecorationSetPath("..\\data").empty());
    CHECK(DecorationSetPath("a/b").empty());
    CHECK(DecorationSetPath(std::string(33, 'a')).empty());
}

// Our content's sets, when a developer's content folder is named (SR_CONTENT_DIR: the private repo's content\, a
// folder per pack): each decodes, and every model it names is in the game's archives or the packs.
TEST_CASE("Decorations: the content's sets decode and their models exist") {
    const char* game = std::getenv("SR_GAME_DIR");
    const char* content = std::getenv("SR_CONTENT_DIR");
    if (game == nullptr || content == nullptr) return;
    FileSystem fs;
    std::string error;
    REQUIRE_MESSAGE(MountGameArchives(fs, game, error), error);
    for (const auto& pack : std::filesystem::directory_iterator(content)) {
        if (pack.is_directory()) fs.Mount(std::make_unique<DirectorySource>(pack.path()), FileSystem::kContentPriority);
    }
    std::size_t sets = 0;
    for (const char* set : {"christmas"}) {
        const auto file = fs.Read(DecorationSetPath(set));
        if (!file) continue;
        ++sets;
        const auto bytes = file->Bytes();
        std::vector<Decoration> list;
        REQUIRE_MESSAGE(DecodeDecorations(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), list, error), error);
        CHECK(!list.empty());
        for (const Decoration& d : list) {
            CAPTURE(d.model);
            CHECK(fs.Exists(d.model));
        }
        MESSAGE(std::string(set) << ": " << list.size() << " decorations");
    }
    CHECK(sets > 0);
}
