#include "sr/assets/Pk2Archive.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstring>
#include <fstream>
#include <optional>
#include <unordered_set>
#include <utility>

#include "sr/assets/Blowfish.h"
#include "sr/core/Path.h"

static_assert(std::endian::native == std::endian::little, "PK2 parsing assumes a little-endian host");

namespace sr::assets {

namespace {

constexpr std::size_t kHeaderSize = 256;
constexpr std::size_t kEntrySize = 128;
constexpr std::size_t kEntriesPerBlock = 20;
constexpr std::size_t kBlockSize = kEntrySize * kEntriesPerBlock;
constexpr std::uint64_t kRootOffset = kHeaderSize;
constexpr std::uint32_t kVersion = 0x01000002;

constexpr std::uint8_t kTypeEmpty = 0;
constexpr std::uint8_t kTypeFolder = 1;
constexpr std::uint8_t kTypeFile = 2;

// The ASCII key is XORed with this before it becomes the Blowfish key.
constexpr std::array<std::uint8_t, 10> kKeyMask = {0x03, 0xF8, 0xE4, 0x44, 0x88, 0x99, 0x3F, 0x64, 0xFE, 0x35};

// header.verify holds this string encrypted with the archive key. Only the
// first three bytes are reliable in shipped archives.
constexpr char kVerifyPlain[16] = "Joymax Pak File";
constexpr std::size_t kVerifyBytes = 3;

template <typename T>
T Load(const std::byte* p) {
    T value;
    std::memcpy(&value, p, sizeof(T));
    return value;
}

struct RawEntry {
    std::uint8_t type;
    std::string_view name;
    std::int64_t position;
    std::uint32_t size;
    std::int64_t nextChain;
};

// Parses one 128-byte entry. Returns nullopt (with `error` set) when the bytes
// cannot be a valid entry, which is also how a wrong key shows up.
std::optional<RawEntry> ParseEntry(const std::byte* p, std::string& error) {
    RawEntry e{};
    e.type = static_cast<std::uint8_t>(p[0]);
    e.position = Load<std::int64_t>(p + 106);
    e.size = Load<std::uint32_t>(p + 114);
    e.nextChain = Load<std::int64_t>(p + 118);
    if (e.type == kTypeEmpty) {
        return e;
    }
    if (e.type != kTypeFolder && e.type != kTypeFile) {
        error = "unknown entry type " + std::to_string(e.type);
        return std::nullopt;
    }
    if (p[126] != std::byte{0} || p[127] != std::byte{0}) {
        error = "entry padding is not zero (wrong key or corrupt block)";
        return std::nullopt;
    }
    const char* name = reinterpret_cast<const char*>(p + 1);
    const std::size_t len = strnlen(name, 81);
    if (len == 0 || len == 81) {
        error = "entry name is empty or unterminated";
        return std::nullopt;
    }
    e.name = std::string_view(name, len);
    for (unsigned char c : e.name) {
        if (c < 0x20) {
            error = "entry name contains control characters";
            return std::nullopt;
        }
    }
    if (e.position < 0) {
        error = "negative entry position";
        return std::nullopt;
    }
    return e;
}

} // namespace

bool Pk2Archive::Open(const std::filesystem::path& path, std::string& error, std::string_view asciiKey) {
    *this = Pk2Archive{};
    path_ = path;

    if (!mapping_.Open(path, error)) {
        return false;
    }
    const std::span<const std::byte> bytes = mapping_.Data();
    if (bytes.size() < kHeaderSize + kBlockSize) {
        error = "file is too small to be a PK2 archive";
        return false;
    }

    const std::byte* header = bytes.data();
    const std::uint32_t version = Load<std::uint32_t>(header + 30);
    if (version != kVersion) {
        error = "unsupported PK2 version";
        return false;
    }
    const bool encrypted = header[34] != std::byte{0};

    std::optional<Blowfish> cipher;
    if (encrypted) {
        if (asciiKey.empty() || asciiKey.size() > kKeyMask.size()) {
            error = "PK2 key must be 1..10 characters";
            return false;
        }
        std::array<std::uint8_t, kKeyMask.size()> key{};
        for (std::size_t i = 0; i < asciiKey.size(); ++i) {
            key[i] = static_cast<std::uint8_t>(asciiKey[i]) ^ kKeyMask[i];
        }
        cipher.emplace(std::span<const std::uint8_t>(key.data(), asciiKey.size()));

        std::array<std::byte, sizeof(kVerifyPlain)> verify{};
        std::memcpy(verify.data(), kVerifyPlain, verify.size());
        cipher->EncryptBlocks(verify);
        // A mismatch is not fatal on its own (some clients ship a dirty verify
        // field); a wrong key is still caught by the root block's padding check.
        keyVerifiedByHeader_ = std::memcmp(verify.data(), header + 35, kVerifyBytes) == 0;
    }

    // Walk the directory tree. Every block belongs to exactly one directory,
    // so a block seen twice means the chain is cyclic or corrupt.
    struct Pending {
        std::uint64_t block;
        std::string prefix;
    };
    std::vector<Pending> stack{{kRootOffset, {}}};
    std::unordered_set<std::uint64_t> visited;
    std::array<std::byte, kBlockSize> block{};

    while (!stack.empty()) {
        Pending dir = std::move(stack.back());
        stack.pop_back();

        for (std::uint64_t offset = dir.block; offset != 0;) {
            if (offset > bytes.size() - kBlockSize) {
                error = "directory block offset is out of range";
                return false;
            }
            if (!visited.insert(offset).second) {
                error = "directory chain is cyclic";
                return false;
            }
            std::memcpy(block.data(), bytes.data() + offset, kBlockSize);
            if (cipher) {
                cipher->DecryptBlocks(block);
            }

            std::int64_t nextChain = 0;
            for (std::size_t i = 0; i < kEntriesPerBlock; ++i) {
                std::string entryError;
                const auto entry = ParseEntry(block.data() + i * kEntrySize, entryError);
                if (!entry) {
                    error = entryError + (encrypted ? " - is the key right?" : "");
                    return false;
                }
                if (i + 1 == kEntriesPerBlock) {
                    nextChain = entry->nextChain;
                }
                if (entry->type == kTypeEmpty || entry->name == "." || entry->name == "..") {
                    continue;
                }

                std::string fullPath = dir.prefix.empty() ? std::string(entry->name)
                                                          : dir.prefix + '\\' + std::string(entry->name);
                if (entry->type == kTypeFolder) {
                    ++folderCount_;
                    stack.push_back({static_cast<std::uint64_t>(entry->position), std::move(fullPath)});
                    continue;
                }

                const auto position = static_cast<std::uint64_t>(entry->position);
                if (position > bytes.size() || entry->size > bytes.size() - position) {
                    error = "file data lies outside the archive: " + fullPath;
                    return false;
                }
                const auto [it, inserted] =
                    index_.try_emplace(core::NormalizeAssetPath(fullPath), static_cast<std::uint32_t>(files_.size()));
                if (inserted) {
                    files_.push_back({std::move(fullPath), position, entry->size});
                }
            }
            if (nextChain < 0) {
                error = "negative directory chain offset";
                return false;
            }
            offset = static_cast<std::uint64_t>(nextChain);
        }
    }

    return true;
}

const Pk2Archive::File* Pk2Archive::Find(std::string_view path) const {
    const auto it = index_.find(core::NormalizeAssetPath(path));
    return it == index_.end() ? nullptr : &files_[it->second];
}

std::span<const std::byte> Pk2Archive::Read(const File& file) const {
    return mapping_.Data().subspan(static_cast<std::size_t>(file.offset), file.size);
}

namespace {

// The header's signature, as the original archives carry it (their tools look for it).
constexpr char kSignature[] = "JoyMax File Manager!\n";

std::string LowerName(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool ValidName(std::string_view name, std::string& error) {
    if (name.empty() || name == "." || name == "..") {
        error = "a path holds an empty, \".\" or \"..\" part";
        return false;
    }
    if (name.size() > 80) {
        error = "a name is longer than 80 characters: " + std::string(name);
        return false;
    }
    for (const unsigned char c : name) {
        if (c < 0x20) {
            error = "a name holds a control character: " + std::string(name);
            return false;
        }
    }
    return true;
}

struct WriteFolder {
    std::string name;
    std::size_t parent = 0;
    std::vector<std::size_t> folders;                          // children (indices into the tree)
    std::vector<std::pair<std::string, std::size_t>> files;    // name, input index
    std::unordered_map<std::string, std::size_t> folderByName; // lower-case
    std::unordered_set<std::string> fileNames;                 // lower-case
    std::uint64_t offset = 0;                                  // its first block
    std::size_t blocks = 1;
};

void PutEntry(std::byte* p, std::uint8_t type, std::string_view name, std::int64_t position, std::uint32_t size) {
    p[0] = std::byte{type};
    std::memcpy(p + 1, name.data(), name.size()); // the rest stays zero: the terminator, the times, the padding
    std::memcpy(p + 106, &position, sizeof(position));
    std::memcpy(p + 114, &size, sizeof(size));
}

} // namespace

bool WritePk2Archive(std::span<const Pk2Input> files, const std::filesystem::path& out, std::string& error, std::string_view asciiKey) {
    if (asciiKey.empty() || asciiKey.size() > kKeyMask.size()) {
        error = "PK2 key must be 1..10 characters";
        return false;
    }
    // The tree of folders, each file in its own.
    std::vector<WriteFolder> tree(1);
    std::vector<std::uint64_t> sizes(files.size(), 0);
    for (std::size_t i = 0; i < files.size(); ++i) {
        std::vector<std::string_view> parts;
        std::string_view rest = files[i].path;
        for (;;) {
            const std::size_t cut = rest.find_first_of("\\/");
            if (const std::string_view part = rest.substr(0, cut); !part.empty()) parts.push_back(part);
            if (cut == std::string_view::npos) break;
            rest = rest.substr(cut + 1);
        }
        if (parts.empty()) {
            error = "a file has no path";
            return false;
        }
        std::size_t at = 0;
        for (std::size_t k = 0; k + 1 < parts.size(); ++k) {
            if (!ValidName(parts[k], error)) return false;
            const std::string key = LowerName(parts[k]);
            if (tree[at].fileNames.contains(key)) {
                error = "a file and a folder of one name: " + files[i].path;
                return false;
            }
            const auto found = tree[at].folderByName.find(key);
            if (found != tree[at].folderByName.end()) {
                at = found->second;
                continue;
            }
            const std::size_t made = tree.size();
            WriteFolder child;
            child.name = std::string(parts[k]);
            child.parent = at;
            tree.push_back(std::move(child));
            tree[at].folderByName.emplace(key, made);
            tree[at].folders.push_back(made);
            at = made;
        }
        const std::string_view name = parts.back();
        if (!ValidName(name, error)) return false;
        const std::string key = LowerName(name);
        if (tree[at].folderByName.contains(key) || !tree[at].fileNames.insert(key).second) {
            error = "two files of one path (or a file and a folder): " + files[i].path;
            return false;
        }
        tree[at].files.emplace_back(std::string(name), i);
        std::error_code ec;
        sizes[i] = std::filesystem::file_size(files[i].file, ec);
        if (ec) {
            error = "cannot read " + files[i].file.string() + ": " + ec.message();
            return false;
        }
        if (sizes[i] > 0xFFFFFFFFull) {
            error = "a file over 4 GiB: " + files[i].path;
            return false;
        }
    }
    // Each folder's entries in name order; the folders' blocks one after another from the root, the files' data after.
    const auto byName = [](const std::string& a, const std::string& b) { return LowerName(a) < LowerName(b); };
    for (WriteFolder& f : tree) {
        std::sort(f.folders.begin(), f.folders.end(), [&](std::size_t a, std::size_t b) { return byName(tree[a].name, tree[b].name); });
        std::sort(f.files.begin(), f.files.end(), [&](const auto& a, const auto& b) { return byName(a.first, b.first); });
        const std::size_t entries = 2 + f.folders.size() + f.files.size();
        f.blocks = (entries + kEntriesPerBlock - 1) / kEntriesPerBlock;
    }
    std::vector<std::size_t> order{0};
    for (std::size_t k = 0; k < order.size(); ++k) {
        for (const std::size_t child : tree[order[k]].folders) order.push_back(child);
    }
    std::uint64_t cursor = kRootOffset;
    for (const std::size_t f : order) {
        tree[f].offset = cursor;
        cursor += std::uint64_t{tree[f].blocks} * kBlockSize;
    }
    std::vector<std::uint64_t> positions(files.size(), 0);
    for (const std::size_t f : order) {
        for (const auto& [name, input] : tree[f].files) {
            positions[input] = cursor;
            cursor += sizes[input];
        }
    }

    std::array<std::uint8_t, kKeyMask.size()> key{};
    for (std::size_t i = 0; i < asciiKey.size(); ++i) key[i] = static_cast<std::uint8_t>(asciiKey[i]) ^ kKeyMask[i];
    const Blowfish cipher(std::span<const std::uint8_t>(key.data(), asciiKey.size()));

    std::filesystem::path temp = out;
    temp += ".writing";
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    if (!file) {
        error = "cannot write " + temp.string();
        return false;
    }
    // The header: the signature, the version, encrypted, the verify field (the plain text encrypted with the key).
    std::array<std::byte, kHeaderSize> header{};
    std::memcpy(header.data(), kSignature, sizeof(kSignature) - 1);
    std::memcpy(header.data() + 30, &kVersion, sizeof(kVersion));
    header[34] = std::byte{1};
    std::array<std::byte, sizeof(kVerifyPlain)> verify{};
    std::memcpy(verify.data(), kVerifyPlain, verify.size());
    cipher.EncryptBlocks(verify);
    std::memcpy(header.data() + 35, verify.data(), verify.size());
    file.write(reinterpret_cast<const char*>(header.data()), std::streamsize(header.size()));
    // The folders' blocks: ".", "..", the folders, the files; each block's last entry chains to the next block.
    std::vector<std::byte> blocks;
    for (const std::size_t f : order) {
        const WriteFolder& folder = tree[f];
        blocks.assign(folder.blocks * kBlockSize, std::byte{0});
        std::size_t slot = 0;
        const auto next = [&]() { return blocks.data() + (slot++) * kEntrySize; };
        PutEntry(next(), kTypeFolder, ".", std::int64_t(folder.offset), 0);
        PutEntry(next(), kTypeFolder, "..", std::int64_t(tree[folder.parent].offset), 0);
        for (const std::size_t child : folder.folders) PutEntry(next(), kTypeFolder, tree[child].name, std::int64_t(tree[child].offset), 0);
        for (const auto& [name, input] : folder.files) PutEntry(next(), kTypeFile, name, std::int64_t(positions[input]), std::uint32_t(sizes[input]));
        for (std::size_t b = 0; b + 1 < folder.blocks; ++b) {
            const std::int64_t chain = std::int64_t(folder.offset + (b + 1) * kBlockSize);
            std::memcpy(blocks.data() + b * kBlockSize + (kEntriesPerBlock - 1) * kEntrySize + 118, &chain, sizeof(chain));
        }
        for (std::size_t b = 0; b < folder.blocks; ++b) cipher.EncryptBlocks(std::span<std::byte>(blocks.data() + b * kBlockSize, kBlockSize));
        file.write(reinterpret_cast<const char*>(blocks.data()), std::streamsize(blocks.size()));
    }
    // The files' bytes, as they are.
    std::vector<char> chunk(1 << 20);
    for (const std::size_t f : order) {
        for (const auto& [name, input] : tree[f].files) {
            std::ifstream in(files[input].file, std::ios::binary);
            std::uint64_t left = sizes[input];
            while (left > 0 && in) {
                const std::size_t want = std::size_t(std::min<std::uint64_t>(left, chunk.size()));
                in.read(chunk.data(), std::streamsize(want));
                const std::size_t got = std::size_t(in.gcount());
                file.write(chunk.data(), std::streamsize(got));
                left -= got;
                if (got < want) break;
            }
            if (left != 0) {
                file.close();
                std::error_code ec;
                std::filesystem::remove(temp, ec);
                error = "cannot read all of " + files[input].file.string() + " (changed while writing?)";
                return false;
            }
        }
    }
    file.close();
    if (!file) {
        error = "cannot write " + temp.string();
        return false;
    }
    std::error_code ec;
    std::filesystem::rename(temp, out, ec);
    if (ec) {
        error = "cannot put " + out.string() + " in place: " + ec.message();
        return false;
    }
    return true;
}

} // namespace sr::assets
