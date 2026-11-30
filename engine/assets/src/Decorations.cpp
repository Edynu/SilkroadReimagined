#include "sr/assets/Decorations.h"

#include <charconv>
#include <cmath>
#include <format>

namespace sr::assets {

namespace {

std::string_view NextField(std::string_view& line) {
    std::size_t start = 0;
    while (start < line.size() && (line[start] == ' ' || line[start] == '\t')) ++start;
    std::size_t end = start;
    while (end < line.size() && line[end] != ' ' && line[end] != '\t') ++end;
    const std::string_view field = line.substr(start, end - start);
    line.remove_prefix(end);
    return field;
}

bool ParseFloat(std::string_view text, float& out) {
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc() && ptr == text.data() + text.size() && std::isfinite(out);
}

bool ParseInt(std::string_view text, int& out) {
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc() && ptr == text.data() + text.size();
}

} // namespace

std::string DecorationSetPath(std::string_view set) {
    if (set.empty() || set.size() > 32) return {};
    for (const char c : set) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return {};
    }
    return std::format("reimagined\\events\\{}\\decorations.txt", set);
}

bool DecodeDecorations(std::string_view text, std::vector<Decoration>& out, std::string& error) {
    out.clear();
    int number = 0;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        ++number;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (const std::size_t hash = line.find('#'); hash != std::string_view::npos) line = line.substr(0, hash);
        std::string_view rest = line;
        const std::string_view region = NextField(rest);
        if (region.empty()) continue;
        const auto fail = [&](std::string_view why) {
            error = std::format("line {}: {}", number, why);
            out.clear();
            return false;
        };
        const std::size_t comma = region.find(',');
        int rx = 0, ry = 0;
        if (comma == std::string_view::npos || !ParseInt(region.substr(0, comma), rx) || !ParseInt(region.substr(comma + 1), ry) ||
            rx < 0 || rx > 255 || ry < 0 || ry > 255) {
            return fail("the region is not x,y");
        }
        Decoration d;
        d.regionId = static_cast<std::uint16_t>((ry << 8) | rx);
        for (float& v : d.position) {
            if (!ParseFloat(NextField(rest), v)) return fail("a position that is not a number");
        }
        if (!ParseFloat(NextField(rest), d.yaw)) return fail("a yaw that is not a number");
        const std::string_view model = NextField(rest);
        if (model.empty()) return fail("no model");
        d.model.assign(model);
        if (const std::string_view scale = NextField(rest); !scale.empty()) {
            if (!ParseFloat(scale, d.scale) || d.scale <= 0.0f) return fail("a scale that is not a positive number");
        }
        if (!NextField(rest).empty()) return fail("more fields than region, x, y, z, yaw, model, scale");
        out.push_back(std::move(d));
    }
    return true;
}

} // namespace sr::assets
