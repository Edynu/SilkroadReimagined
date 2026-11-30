#pragma once

// GPU-driven drawing of the world's instances: a compute pass culls every
// instance's parts against the frustum and builds one draw list per bucket; the draw pass issues
// one indirect-count draw per bucket. The CPU's cost does not depend on how many instances there
// are. Skinned instances (C3d): their vertices come from the scene's SkinArena, shared by every
// view: the first culling of the frame to see a skinned instance lists its parts there, one
// compute pass skins them before any view draws, and the draws read them like static vertices.
// Render thread only.

#include <array>
#include <cstdint>
#include <span>
#include <string>

#include <glm/glm.hpp>

#include "sr/gfx/GeometryPool.h"
#include "sr/gfx/GpuScene.h"
#include "sr/gfx/MeshTable.h"
#include "sr/gfx/RenderGraph.h"
#include "sr/gfx/SkinArena.h"
#include "sr/rhi/Rhi.h"

namespace sr::gfx {

class WorldPass {
public:
    struct Limits {
        std::uint32_t maxDraws = 1u << 18;       // parts per bucket and frame
        // The draws write depth only (the sun's shadow maps, G1): `color` is ignored, DrawDepth draws.
        bool depthOnly = false;
        // Views culled at once (the shadow cascades): lists for each.
        std::uint32_t views = 1;
        // A depth pre-pass for its view (the scene's): DrawPrepass writes the solid and cut-out parts' depth alone, then
        // Draw (`afterPrepass`) shades them where the depth is theirs: every pixel once, by the nearest surface.
        bool prepass = false;
        // The pass's name in its graph passes' names (their GPU timers) and its usage report: "world: cull (name)".
        const char* name = "world";
    };
    static constexpr std::uint32_t kMaxViews = 4;
    // Draw lists for passes with these targets' formats.
    bool Init(rhi::Device& device, rhi::Format color, rhi::Format depth, const Limits& limits, std::string& error);
    void Shutdown();

    // The draw lists as graph resources: the draw pass reads `commands` and `counts` as indirect
    // arguments, `draws` and `arena` (the skin arena's vertices; 0 without one) from the vertex shader.
    struct Lists {
        RenderGraph::Resource commands = 0, counts = 0, draws = 0, jobs = 0, arena = 0;
    };
    // Adds the clearing and the culling of `scene`'s instances. `instances` and `meshes` are the
    // graph's imports of the scene's and the mesh table's buffers (written before, if at all).
    // `skins`: the scene's skin arena and this frame's resources of it (SkinArena::AddFrameStart); null (no palette
    // this frame): skinned instances draw in their bind pose.
    // Instances whose origin lies below `waterLevel` go to the lists drawn before the water;
    // the rest, and every skinned one (the entities), after it ("Water").
    Lists AddCulling(RenderGraph& graph, RenderGraph::Resource instances, RenderGraph::Resource meshes,
                     const GpuScene& scene, const MeshTable& table, const glm::mat4& viewProj, const SkinArena* skins,
                     const SkinArena::Resources& skinResources, float waterLevel);
    // Several views at once (Limits::views of them at most): each its own lists. `minRadius`: per
    // view, parts smaller than it are left out; skinned instances go to the first `skinnedViews`, static ones to the
    // first `staticViews`, except their swaying parts (kMaterialFoliage), which go to the views of `foliageViews`' bits.
    Lists AddCulling(RenderGraph& graph, RenderGraph::Resource instances, RenderGraph::Resource meshes, const GpuScene& scene,
                     const MeshTable& table, std::span<const glm::mat4> views, const SkinArena* skins,
                     const SkinArena::Resources& skinResources, float waterLevel, std::span<const float> minRadius = {},
                     std::uint32_t skinnedViews = 4, std::uint32_t staticViews = 4, std::uint32_t foliageViews = 0xFFFFFFFFu);
    // Inside the graphics pass that read the lists: one indirect draw per bucket of `phase`.
    // `frame`: the FrameConstants' address. `parts`: the solid buckets, the translucent one
    // (kBucketBlended, last), or both; the Modern water draws the translucent parts after itself.
    enum class Phase { BeforeWater, AfterWater };
    enum class Parts { All, Solid, Translucent };
    // `afterPrepass` (Limits::prepass, DrawPrepass drawn this frame): the solid and cut-out parts tested for their own
    // depth, none written: each pixel shaded once, by the surface the pre-pass left nearest.
    void Draw(rhi::CommandList& cmd, const glm::mat4& viewProj, const GeometryPool& pool, const GpuScene& scene,
              const MeshTable& table, std::uint64_t frame, Phase phase, Parts parts = Parts::All, bool afterPrepass = false) const;
    // The depth pre-pass (Limits::prepass), in a depth-only pass on the scene's depth: `phase`'s solid and cut-out lists,
    // their depth alone (the cut-out parts leave their holes). `frame`: the same FrameConstants as the scene's draws (the
    // swaying plants move alike).
    void DrawPrepass(rhi::CommandList& cmd, const glm::mat4& viewProj, const GeometryPool& pool, const GpuScene& scene,
                     const MeshTable& table, std::uint64_t frame, Phase phase) const;

    // A depth-only pass (Limits::depthOnly): `view`'s lists, both phases, from `viewProj`. `frame`:
    // the FrameConstants' address (the foliage's sway), 0 none.
    void DrawDepth(rhi::CommandList& cmd, const glm::mat4& viewProj, const GeometryPool& pool, const GpuScene& scene,
                   const MeshTable& table, std::uint64_t frame, std::uint32_t view = 0) const;

    // The modern water: parts of water material (kMaterialWater) culled into the translucent list,
    // drawn after the scene's copy so they reflect and refract it.
    void SetWaterBlended(bool on) { waterBlended_ = on; }
    // Levels of detail (ours): static parts smaller on screen than `minAngle` (radius / distance
    // from `eye`) are left out of the next cullings; 0: none.
    void SetSizeCulling(const glm::vec3& eye, float minAngle) {
        sizeCullEye_ = eye;
        sizeCullAngle_ = minAngle;
    }

    const Limits& GetLimits() const { return limits_; }

    // What its cullings asked for, from their counts read back a few frames late (frames: those read): the fullest
    // list's draws, also past the room (over it, parts were left out of the frame; the first frame over it logs a warning).
    struct Usage {
        std::uint64_t frames = 0;
        std::uint32_t drawsPeak = 0;
        std::uint64_t drawsOver = 0; // frames over the room
    };
    const Usage& GetUsage() const { return usage_; }
    // The GPU memory it reserved at Init.
    std::uint64_t ReservedBytes() const { return reservedBytes_; }
    const std::string& Name() const { return name_; }

private:
    // The counts of cullings whose frames are done, into usage_ (the render thread, before a culling).
    void CollectCounts();
    rhi::Device* device_ = nullptr;
    // The draws, a pipeline per list (MeshTable.h's buckets): back faces culled or two-sided, solid (never discarding) or
    // cut out, and translucent (blended, no depth writes). A depth-only pass has the first two alone (its two-sided lists
    // draw with them; translucent parts cast no shadow).
    rhi::PipelineHandle cull_;
    std::array<rhi::PipelineHandle, kBucketCount> pipelines_{};
    // With a depth pre-pass: its depth-only pipelines and the scene's after it (testing for equal depth), by bucket
    // (the translucent one has neither).
    std::array<rhi::PipelineHandle, kBucketCount> prepass_{};
    std::array<rhi::PipelineHandle, kBucketCount> equal_{};
    rhi::BufferHandle commands_, counts_, draws_;
    std::uint64_t arenaAddress_ = 0; // the skin arena's vertices the last culling's draws read (0: none)
    // The counts copied after each culling into a slot of a mapped ring, read once its frame is done.
    static constexpr std::uint32_t kReadbackSlots = 4;
    rhi::BufferHandle readback_;
    std::array<std::uint64_t, kReadbackSlots> readbackFrame_{}; // the frame that copies into it (0: free)
    Usage usage_;
    bool warnedDraws_ = false;
    std::uint64_t reservedBytes_ = 0;
    std::string name_;
    std::string clearName_, cullName_, countsName_; // the graph passes' names
    Limits limits_;
    bool waterBlended_ = false;
    glm::vec3 sizeCullEye_{0.0f};
    float sizeCullAngle_ = 0.0f;
};

} // namespace sr::gfx
