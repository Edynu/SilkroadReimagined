#pragma once

// What the follow camera collides with in a model, as the original's camera does (docs/re/12-world.md 3,
// "Collision in 1.188"): every drawn triangle of the meshes whose camera switch is on (ResourceData::StopsCamera,
// on unless the resource says otherwise), met from either side. Model space, the bind pose (the original tests a
// mesh's own vertices, never an animated pose).

#include <cstddef>
#include <cstdint>
#include <vector>

#include "sr/assets/Model.h"

namespace sr::assets {

struct CameraMesh {
    struct Part {
        Bounds box;
        std::uint32_t firstVertex = 0;                // into `positions` (x 3)
        std::uint32_t firstIndex = 0, indexCount = 0; // into `indices`, each from `firstVertex` (a mesh's own, 16-bit)
    };
    std::vector<float> positions;       // x, y, z per vertex
    std::vector<std::uint16_t> indices; // triangles
    std::vector<Part> parts;
    Bounds box{{1.0f, 1.0f, 1.0f}, {-1.0f, -1.0f, -1.0f}}; // every part's; min above max: none

    bool Empty() const { return parts.empty(); }
    std::size_t Bytes() const { return positions.size() * sizeof(float) + indices.size() * sizeof(std::uint16_t) + parts.size() * sizeof(Part); }
    // The segment a -> b against the triangles: `best` (a share of the way, 0..1) lowered to the nearest crossing
    // before it; true when it was.
    bool Segment(const float a[3], const float b[3], float& best) const;
};

// The camera's triangles of a model: its parts whose switch is on; empty when none is.
CameraMesh BuildCameraMesh(const ModelData& model);

// The share of the way (0..1) at which the segment a -> b enters the box (0 when it starts inside); false when it
// misses it.
bool SegmentEntersBox(const float a[3], const float b[3], const Bounds& box, float& enter);
// The segment a -> b against the triangle p, q, r from either side: the share of the way where it crosses.
bool SegmentTriangle(const float a[3], const float d[3], const float* p, const float* q, const float* r, float& t);

} // namespace sr::assets
