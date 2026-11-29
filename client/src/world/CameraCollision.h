#pragma once

// The follow camera's collision with one placed model (the original's, docs/re/12-world.md 3 "Collision in 1.188"):
// the segment from -> to (scene space) taken into the model's space and met against its camera mesh's triangles
// (assets::CameraMesh: from either side). A share of the way is the same in both spaces, so the nearest of every model
// is kept in one `best`.

#include <algorithm>
#include <array>

#include <glm/glm.hpp>

#include "sr/assets/CameraMesh.h"

namespace sr::client {

// `world`: the instance's rows (row-major 3 x 4, the translation last in each). `best` (0..1) lowered when the
// model meets the segment nearer; true when it did.
inline bool CameraHitModel(const assets::CameraMesh& mesh, const std::array<float, 12>& world, const glm::vec3& from,
                           const glm::vec3& to, float& best) {
    if (mesh.Empty()) return false;
    const glm::mat4 m(glm::vec4(world[0], world[4], world[8], 0.0f), glm::vec4(world[1], world[5], world[9], 0.0f),
                      glm::vec4(world[2], world[6], world[10], 0.0f), glm::vec4(world[3], world[7], world[11], 1.0f));
    // Far from the segment: its box's sphere misses it.
    const assets::Bounds& b = mesh.box;
    const glm::vec3 lo(b.min[0], b.min[1], b.min[2]), hi(b.max[0], b.max[1], b.max[2]);
    const glm::vec3 centre(m * glm::vec4((lo + hi) * 0.5f, 1.0f));
    const float scale = std::max({glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2]))});
    const float radius = glm::length(hi - lo) * 0.5f * scale;
    const glm::vec3 d = to - from;
    const float along = glm::dot(d, d) > 1e-12f ? std::clamp(glm::dot(centre - from, d) / glm::dot(d, d), 0.0f, 1.0f) : 0.0f;
    if (glm::length(centre - (from + d * along)) > radius) return false;
    const glm::mat4 inverse = glm::inverse(m);
    const glm::vec3 a(inverse * glm::vec4(from, 1.0f)), e(inverse * glm::vec4(to, 1.0f));
    const float pa[3] = {a.x, a.y, a.z}, pe[3] = {e.x, e.y, e.z};
    return mesh.Segment(pa, pe, best);
}

} // namespace sr::client
