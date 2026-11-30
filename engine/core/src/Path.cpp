#include "sr/core/Path.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace sr::core {

std::filesystem::path ExecutableFolder() {
#ifdef _WIN32
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        if (n == 0) return {};
        if (n < path.size()) {
            path.resize(n);
            break;
        }
        path.resize(path.size() * 2);
    }
    return std::filesystem::path(path).parent_path();
#else
    std::error_code ec;
    const auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path() : self.parent_path();
#endif
}

std::string NormalizeAssetPath(std::string_view path) {
    std::string out;
    out.reserve(path.size());

    std::size_t segmentStart = 0;
    for (std::size_t i = 0; i <= path.size(); ++i) {
        const bool atEnd = i == path.size();
        const char c = atEnd ? '\\' : path[i];
        if (c != '\\' && c != '/') {
            continue;
        }

        std::string_view segment = path.substr(segmentStart, i - segmentStart);
        segmentStart = i + 1;
        if (segment.empty() || segment == ".") {
            continue;
        }

        if (!out.empty()) {
            out.push_back('\\');
        }
        for (char ch : segment) {
            out.push_back(ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch);
        }
    }
    return out;
}

} // namespace sr::core
