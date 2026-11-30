#pragma once

// A decoration set (ours): models placed in the world while an event is on (the Christmas trees and wreaths of the
// towns), shown and taken away without a restart. Read from our content packs at
// reimagined\events\<set>\decorations.txt; one object a line (blank lines and lines from '#' skipped):
//
//   region  x  y  z  yaw  model [scale]
//   168,97  1043.200  12.000  811.500  1.570796  res\etc\x_mas\x_mas_tree01.bsr
//
// region "x,y"; x, y, z from that region's south-west corner (as the map's own placements); yaw in radians, turning
// +X toward +Z (as the map's); model a .bsr or .cpd path; scale 1 when left out. Never a map object's region and uid:
// a decoration is placed under keys of its own.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sr::assets {

struct Decoration {
    std::uint16_t regionId = 0; // (y << 8) | x
    float position[3]{};
    float yaw = 0.0f;
    float scale = 1.0f;
    std::string model;
};

// The set's file in the file system ("christmas" -> reimagined\events\christmas\decorations.txt); empty for a name
// that is not a plain lower-case word (letters, digits, '_' and '-').
std::string DecorationSetPath(std::string_view set);

// A whole file; false (and the line in `error`) at the first line that is not one of the above.
bool DecodeDecorations(std::string_view text, std::vector<Decoration>& out, std::string& error);

} // namespace sr::assets
