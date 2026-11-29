#include "sr/assets/CameraMesh.h"

#include <algorithm>
#include <cmath>

namespace sr::assets {

bool SegmentEntersBox(const float a[3], const float b[3], const Bounds& box, float& enter) {
    if (box.min[0] > box.max[0]) return false;
    float t0 = 0.0f, t1 = 1.0f;
    for (int k = 0; k < 3; ++k) {
        const float d = b[k] - a[k];
        if (std::fabs(d) < 1e-12f) {
            if (a[k] < box.min[k] || a[k] > box.max[k]) return false;
            continue;
        }
        float lo = (box.min[k] - a[k]) / d, hi = (box.max[k] - a[k]) / d;
        if (lo > hi) std::swap(lo, hi);
        t0 = std::max(t0, lo);
        t1 = std::min(t1, hi);
        if (t0 > t1) return false;
    }
    enter = t0;
    return true;
}

bool SegmentTriangle(const float a[3], const float d[3], const float* p, const float* q, const float* r, float& t) {
    const float e1[3] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]};
    const float e2[3] = {r[0] - p[0], r[1] - p[1], r[2] - p[2]};
    const float h[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
    const float det = e1[0] * h[0] + e1[1] * h[1] + e1[2] * h[2];
    if (std::fabs(det) < 1e-12f) return false; // along its plane (either side counts otherwise)
    const float inv = 1.0f / det;
    const float s[3] = {a[0] - p[0], a[1] - p[1], a[2] - p[2]};
    const float u = (s[0] * h[0] + s[1] * h[1] + s[2] * h[2]) * inv;
    // A hair over the edges, so a segment through the seam of two triangles never slips between them.
    constexpr float kEdge = 1e-5f;
    if (u < -kEdge || u > 1.0f + kEdge) return false;
    const float c[3] = {s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]};
    const float v = (d[0] * c[0] + d[1] * c[1] + d[2] * c[2]) * inv;
    if (v < -kEdge || u + v > 1.0f + kEdge) return false;
    t = (e2[0] * c[0] + e2[1] * c[1] + e2[2] * c[2]) * inv;
    return t >= 0.0f && t <= 1.0f;
}

bool CameraMesh::Segment(const float a[3], const float b[3], float& best) const {
    float enter = 0.0f;
    if (!SegmentEntersBox(a, b, box, enter) || enter >= best) return false;
    const float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    bool found = false;
    for (const Part& part : parts) {
        if (!SegmentEntersBox(a, b, part.box, enter) || enter >= best) continue;
        const std::uint32_t end = part.firstIndex + part.indexCount;
        const float* v = &positions[std::size_t{part.firstVertex} * 3];
        for (std::uint32_t i = part.firstIndex; i + 3 <= end; i += 3) {
            float t = 0.0f;
            if (!SegmentTriangle(a, d, v + std::size_t{indices[i]} * 3, v + std::size_t{indices[i + 1]} * 3, v + std::size_t{indices[i + 2]} * 3, t) ||
                t >= best) {
                continue;
            }
            best = t;
            found = true;
        }
    }
    return found;
}

CameraMesh BuildCameraMesh(const ModelData& model) {
    CameraMesh out;
    for (const ModelPart& part : model.parts) {
        const MeshData& mesh = part.mesh;
        if (!part.camera || mesh.vertices.empty() || mesh.indices.size() < 3) continue;
        CameraMesh::Part p;
        p.firstVertex = static_cast<std::uint32_t>(out.positions.size() / 3);
        p.firstIndex = static_cast<std::uint32_t>(out.indices.size());
        p.indexCount = static_cast<std::uint32_t>(mesh.indices.size() / 3 * 3);
        p.box = {{mesh.vertices[0].position[0], mesh.vertices[0].position[1], mesh.vertices[0].position[2]},
                 {mesh.vertices[0].position[0], mesh.vertices[0].position[1], mesh.vertices[0].position[2]}};
        out.positions.reserve(out.positions.size() + mesh.vertices.size() * 3);
        for (const MeshVertex& v : mesh.vertices) {
            for (int k = 0; k < 3; ++k) {
                out.positions.push_back(v.position[k]);
                p.box.min[k] = std::min(p.box.min[k], v.position[k]);
                p.box.max[k] = std::max(p.box.max[k], v.position[k]);
            }
        }
        out.indices.insert(out.indices.end(), mesh.indices.begin(), mesh.indices.begin() + p.indexCount);
        const bool first = out.box.min[0] > out.box.max[0];
        for (int k = 0; k < 3; ++k) {
            out.box.min[k] = first ? p.box.min[k] : std::min(out.box.min[k], p.box.min[k]);
            out.box.max[k] = first ? p.box.max[k] : std::max(out.box.max[k], p.box.max[k]);
        }
        out.parts.push_back(p);
    }
    return out;
}

} // namespace sr::assets
