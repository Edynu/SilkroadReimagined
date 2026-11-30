#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <string_view>

#include "TestPk2Writer.h"
#include "sr/assets/Pk2Archive.h"

using sr::assets::Pk2Archive;

namespace {

std::string AsString(std::span<const std::byte> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

} // namespace

TEST_CASE("Pk2Archive indexes nested folders and chained blocks") {
    const auto path = sr::test::TempPath("sample.pk2");
    sr::test::WriteSampleArchive(path);

    Pk2Archive archive;
    std::string error;
    REQUIRE_MESSAGE(archive.Open(path, error), error);

    CHECK(archive.KeyVerifiedByHeader());
    CHECK(archive.Files().size() == 4);
    CHECK(archive.FolderCount() == 2); // Res, Res\Char ("." and ".." are skipped)

    const auto* man = archive.Find("res/char/man.bsr");
    REQUIRE(man != nullptr);
    CHECK(man->path == "Res\\Char\\Man.BSR");
    CHECK(AsString(archive.Read(*man)) == "man-bsr");

    REQUIRE(archive.Find("ROOT2.TXT") != nullptr);
    CHECK(AsString(archive.Read(*archive.Find("ROOT2.TXT"))) == "root2");
    CHECK(AsString(archive.Read(*archive.Find("\\Res\\Extra.dat"))) == "extra");
    CHECK(archive.Find("res\\char") == nullptr); // folders are not files
    CHECK(archive.Find("missing.txt") == nullptr);
}

TEST_CASE("Pk2Archive rejects a wrong key") {
    const auto path = sr::test::TempPath("sample_wrong_key.pk2");
    sr::test::WriteSampleArchive(path);

    Pk2Archive archive;
    std::string error;
    CHECK_FALSE(archive.Open(path, error, "000000"));
    CHECK(error.find("key") != std::string::npos);
}

TEST_CASE("Pk2Archive opens archives made with another key") {
    const auto path = sr::test::TempPath("sample_other_key.pk2");
    sr::test::WriteSampleArchive(path, "abcdef");

    Pk2Archive archive;
    std::string error;
    REQUIRE_MESSAGE(archive.Open(path, error, "abcdef"), error);
    CHECK(archive.Files().size() == 4);
}

TEST_CASE("Pk2Archive rejects files that are not archives") {
    const auto path = sr::test::TempPath("not_an_archive.pk2");
    {
        std::ofstream os(path, std::ios::binary);
        os << std::string(4096, 'x');
    }
    Pk2Archive archive;
    std::string error;
    CHECK_FALSE(archive.Open(path, error));
    CHECK_FALSE(archive.Open(sr::test::TempPath("does_not_exist.pk2"), error));
}

TEST_CASE("WritePk2Archive writes what Pk2Archive reads back, the same bytes every time") {
    namespace fs = std::filesystem;
    const fs::path folder = sr::test::TempPath("pack_source");
    fs::remove_all(folder);
    // Nested folders, 25 files in one folder (a second block), an empty file, a 5 MiB one, names in mixed case.
    std::vector<sr::assets::Pk2Input> inputs;
    const auto put = [&](const std::string& path, const std::string& bytes) {
        const fs::path file = folder / fs::path(path).relative_path();
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << bytes;
        inputs.push_back({path, file});
    };
    for (int i = 0; i < 25; ++i) put("res\\etc\\x_mas\\Tree" + std::to_string(i) + ".bsr", "tree " + std::to_string(i));
    put("res\\etc\\empty.txt", "");
    put("prim/mesh/Big.bms", std::string(5u << 20, 'b'));
    put("reimagined\\events\\christmas\\decorations.txt", "168,97 1 2 3 0 res\\etc\\x_mas\\Tree0.bsr\n");

    const fs::path out = sr::test::TempPath("written.pk2");
    std::string error;
    REQUIRE_MESSAGE(sr::assets::WritePk2Archive(inputs, out, error), error);
    Pk2Archive archive;
    REQUIRE_MESSAGE(archive.Open(out, error), error);
    CHECK(archive.KeyVerifiedByHeader());
    CHECK(archive.Files().size() == inputs.size());
    CHECK(archive.FolderCount() == 8); // res, res\etc, res\etc\x_mas, prim, prim\mesh, reimagined, ...\events, ...\christmas
    for (const auto& input : inputs) {
        const auto* file = archive.Find(input.path);
        REQUIRE_MESSAGE(file != nullptr, input.path);
        std::ifstream in(input.file, std::ios::binary);
        const std::string expected((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(AsString(archive.Read(*file)) == expected);
    }
    CHECK(archive.Find("RES\\ETC\\X_MAS\\tree24.BSR") != nullptr); // found in any case
    // The same files make the same bytes (an unchanged pack is never downloaded again).
    const fs::path again = sr::test::TempPath("written_again.pk2");
    REQUIRE(sr::assets::WritePk2Archive(inputs, again, error));
    std::ifstream a(out, std::ios::binary), b(again, std::ios::binary);
    const std::string first((std::istreambuf_iterator<char>(a)), std::istreambuf_iterator<char>());
    const std::string second((std::istreambuf_iterator<char>(b)), std::istreambuf_iterator<char>());
    CHECK(first == second);
    // Refused: two files of one path in another case, a name over 80 characters.
    std::vector<sr::assets::Pk2Input> twice = inputs;
    twice.push_back({"RES\\etc\\EMPTY.TXT", inputs.front().file});
    CHECK_FALSE(sr::assets::WritePk2Archive(twice, sr::test::TempPath("twice.pk2"), error));
    std::vector<sr::assets::Pk2Input> longName{{std::string(81, 'n'), inputs.front().file}};
    CHECK_FALSE(sr::assets::WritePk2Archive(longName, sr::test::TempPath("long.pk2"), error));
    fs::remove_all(folder);
}
