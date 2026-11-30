#pragma once

// One frame's skinning, shared by every view of a scene. Each skinned instance keeps a range of the vertex arena while
// it lives (Assign, Release). The views' cullings (WorldPass::AddCulling) list a skinned instance's parts once a frame:
// the first culling to see it in any of its views takes it (a stamp per instance slot), the others only draw it. One
// dispatch (AddSkinning) skins what was listed, after every culling and before any draw, and every view's draws read the
// same vertices: a character on screen and in the shadows is skinned once, not once a view. Render thread only.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "sr/core/RangeAllocator.h"
#include "sr/gfx/GeometryPool.h"
#include "sr/gfx/GpuScene.h"
#include "sr/gfx/MeshTable.h"
#include "sr/gfx/RenderGraph.h"
#include "sr/rhi/Rhi.h"

namespace sr::gfx {

class SkinArena {
public:
    struct Limits {
        std::uint32_t arenaVertices = 8u << 20; // every live skinned instance's vertices (32 bytes each), seen or not
        std::uint32_t maxJobs = 1u << 17;       // skinned parts a frame
        std::uint32_t instances = 1u << 18;     // the scene's instance slots (its GpuScene's capacity)
        const char* name = "skinning";
    };
    static constexpr std::uint32_t kNone = 0xFFFFFFFFu; // a slot without a range: nothing to skin, or no room

    bool Init(rhi::Device& device, const Limits& limits, std::string& error);
    void Shutdown();

    // A range for the slot's `vertices` skinned vertices (its model's boned parts, in order). False when the arena has no
    // room: the slot's boned parts are not drawn until a range is found (Assign again later).
    bool Assign(std::uint32_t slot, std::uint32_t vertices);
    // The slot's range back, once the frames that may read it are done.
    void Release(std::uint32_t slot);
    bool Assigned(std::uint32_t slot) const { return slot < bases_.size() && bases_[slot] != kNone; }

    // The frame's resources (imported by AddFrameStart).
    struct Resources {
        RenderGraph::Resource bases = 0, stamps = 0, jobs = 0, counts = 0, arena = 0;
    };
    // The frame's first pass: the deferred frees whose frames finished, the job counts read back, the bases changed since
    // the last frame uploaded, the job counter cleared; this frame's stamp taken.
    Resources AddFrameStart(RenderGraph& graph);
    // After every culling of the frame, before any draw that reads the arena: the listed parts skinned with `palette` (a
    // buffer the game wrote this frame; `paletteResource` its import).
    void AddSkinning(RenderGraph& graph, const Resources& resources, RenderGraph::Resource instances, RenderGraph::Resource meshes,
                     RenderGraph::Resource geometry, RenderGraph::Resource paletteResource, rhi::BufferHandle palette, const GeometryPool& pool,
                     const GpuScene& scene, const MeshTable& table);

    // What the cullings read and write (Cull.hlsl).
    std::uint64_t BasesAddress() const { return basesAddress_; }
    std::uint32_t StampsIndex() const { return stampsIndex_; } // bindless storage index (atomics)
    std::uint64_t JobsAddress() const { return jobsAddress_; }
    std::uint32_t CountsIndex() const { return countsIndex_; } // bindless storage index: the job counter at 0, the dispatch (jobs, 1, 1)
    std::uint64_t ArenaAddress() const { return arenaAddress_; }
    std::uint32_t Stamp() const { return stamp_; }             // this frame's (never 0)
    const Limits& GetLimits() const { return limits_; }

    // What the frames asked of it (the job counts read back a few frames late).
    struct Usage {
        std::uint64_t frames = 0;        // job counts read
        std::uint32_t jobsPeak = 0;      // parts listed in a frame (also past the room)
        std::uint64_t jobsOver = 0;      // frames over maxJobs (parts left unposed)
        std::uint64_t assignedPeak = 0;  // vertices held at once
        std::uint64_t failed = 0;        // Assign calls that found no room
    };
    const Usage& GetUsage() const { return usage_; }
    std::uint64_t AssignedVertices() const { return ranges_.Used(); }
    std::uint64_t ReservedBytes() const { return reservedBytes_; }
    const std::string& Name() const { return name_; }

private:
    void Collect();

    static constexpr std::uint32_t kReadbackSlots = 4;
    static constexpr std::size_t kCountsBytes = 16;
    rhi::Device* device_ = nullptr;
    Limits limits_;
    std::string name_, startName_, skinName_, countsName_;
    rhi::PipelineHandle skin_;
    rhi::BufferHandle basesBuffer_, stamps_, jobs_, counts_, arena_, readback_;
    std::uint64_t basesAddress_ = 0, jobsAddress_ = 0, arenaAddress_ = 0;
    std::uint32_t stampsIndex_ = 0, countsIndex_ = 0;
    std::vector<std::uint32_t> bases_; // each slot's first vertex in the arena (kNone: none)
    std::uint32_t dirtyBegin_ = 0xFFFFFFFFu, dirtyEnd_ = 0;
    core::RangeAllocator ranges_; // in vertices
    struct PendingFree {
        std::uint64_t offset = 0;
        std::uint64_t frame = 0;
    };
    std::vector<PendingFree> pending_;
    std::array<std::uint64_t, kReadbackSlots> readbackFrame_{};
    std::uint32_t stamp_ = 1;
    bool stampsCleared_ = false, warnedRoom_ = false, warnedJobs_ = false;
    Usage usage_;
    std::uint64_t reservedBytes_ = 0;
};

} // namespace sr::gfx
