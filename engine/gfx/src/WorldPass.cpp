#include "sr/gfx/WorldPass.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "kCullComputeShader.spv.h"
#include "kWorldBlendedPixelShader.spv.h"
#include "kWorldCutoutPixelShader.spv.h"
#include "kWorldDepthPixelShader.spv.h"
#include "kWorldDepthOnlyVertexShader.spv.h"
#include "kWorldDepthVertexShader.spv.h"
#include "kWorldPixelShader.spv.h"
#include "kWorldVertexShader.spv.h"
#include "sr/core/Log.h"
#include "sr/core/Trace.h"

namespace sr::gfx {

namespace {

template <std::size_t N>
std::span<const std::byte> Spirv(const unsigned char (&code)[N]) {
    return {reinterpret_cast<const std::byte*>(code), N};
}

// The layout in Cull.hlsl.
struct CullConstants {
    float planes[6][4];
    std::uint32_t instanceCount = 0;
    std::uint32_t maxDraws = 0;
    std::uint32_t counts = 0; // storage index
    std::uint32_t maxJobs = 0; // the skin arena's (0: no skinning this frame)
    std::uint64_t instances = 0, meshes = 0, commands = 0, draws = 0;
    std::uint64_t jobs = 0;        // the skin arena's
    std::uint32_t skinStamp = 0;   // the skin arena's frame stamp
    float waterLevel = 0;
    std::uint32_t views = 1;
    std::uint32_t skinCounts = 0;  // the skin arena's counts (storage index: its job counter)
    std::uint32_t skinStamps = 0;  // the skin arena's stamps (storage index)
    std::uint32_t pad = 0;
    float morePlanes[3][6][4]{}; // views 1..3
    float minRadius[4]{};
    std::uint32_t skinnedViews = 4;
    std::uint32_t cutoutBucket = 0;
    std::uint32_t waterBlended = 0; // modern water: water parts into the translucent list
    std::uint32_t staticViews = 4;
    float eye[3]{};
    float minAngle = 0.0f;
    std::uint32_t foliageViews = 0xFFFFFFFFu; // the views a static instance's swaying parts go to (Cull.hlsl)
    std::uint32_t pad2 = 0;
    std::uint64_t skinBases = 0; // the skin arena's bases: each instance slot's first vertex (SkinArena::kNone: none)
};
static_assert(offsetof(CullConstants, cutoutBucket) == 484);
static_assert(offsetof(CullConstants, eye) == 496 && offsetof(CullConstants, minAngle) == 508);
static_assert(offsetof(CullConstants, foliageViews) == 512);
static_assert(offsetof(CullConstants, minRadius) == 464);
static_assert(offsetof(CullConstants, skinnedViews) == 480);
static_assert(offsetof(CullConstants, views) == 160);
static_assert(offsetof(CullConstants, morePlanes) == 176);
static_assert(offsetof(CullConstants, instanceCount) == 96);
static_assert(offsetof(CullConstants, instances) == 112);
static_assert(offsetof(CullConstants, draws) == 136);
static_assert(offsetof(CullConstants, skinStamp) == 152);
static_assert(offsetof(CullConstants, skinCounts) == 164 && offsetof(CullConstants, skinStamps) == 168);
static_assert(offsetof(CullConstants, skinBases) == 520);

struct DrawPush {
    glm::mat4 viewProj;
    std::uint64_t geometry = 0, instances = 0, meshes = 0, draws = 0, arena = 0, frame = 0;
};
static_assert(sizeof(DrawPush) <= 128);

// The counts buffer: a uint per list, view 0's from 0, views 1..3 from 64. Lists: bucket + phase * kBucketCount (Cull.hlsl).
constexpr std::uint32_t kLists = kBucketCount * 2; // a view's
// Where a view's list counts (Cull.hlsl CountOffset): view 0 at 0, views 1..3 from 64.
std::size_t CountOffset(std::uint32_t view, std::uint32_t list) { return view == 0 ? list * 4 : 64 + ((view - 1) * kLists + list) * 4; }
constexpr std::uint32_t kDrawRecordBytes = 16;
// The counts buffer's size (all of it is cleared and read back).
constexpr std::size_t kCountsBytes = 256;

// World-space frustum planes from a view-projection (depth 0..1): inside where dot(n, p) + d >= 0.
void FrustumPlanes(const glm::mat4& m, float out[6][4]) {
    const auto row = [&](int i) { return glm::vec4(m[0][i], m[1][i], m[2][i], m[3][i]); };
    const glm::vec4 planes[6] = {row(3) + row(0), row(3) - row(0), row(3) + row(1), row(3) - row(1), row(2), row(3) - row(2)};
    for (int p = 0; p < 6; ++p) {
        const float length = glm::length(glm::vec3(planes[p]));
        const glm::vec4 n = length > 0 ? planes[p] / length : planes[p];
        std::memcpy(out[p], &n[0], sizeof(float) * 4);
    }
}

} // namespace

bool WorldPass::Init(rhi::Device& device, rhi::Format color, rhi::Format depth, const Limits& limits, std::string& error) {
    device_ = &device;
    limits_ = limits;
    name_ = limits.name != nullptr ? limits.name : "world";
    limits_.name = nullptr; // the name lives in name_
    clearName_ = "world: clear lists (" + name_ + ")";
    cullName_ = "world: cull (" + name_ + ")";
    countsName_ = "world: counts read back (" + name_ + ")";
    usage_ = {};
    readbackFrame_.fill(0);
    warnedDraws_ = false;
    arenaAddress_ = 0;
    const std::uint32_t maxDraws = limits.maxDraws;
    rhi::ComputePipelineDesc cull;
    cull.shader = Spirv(kCullComputeShader);
    cull.entry = "CSMain";
    cull.debugName = "cull";
    cull_ = device.CreateComputePipeline(cull);

    rhi::GraphicsPipelineDesc draw;
    draw.vertexShader = Spirv(kWorldVertexShader);
    draw.fragmentShader = Spirv(kWorldPixelShader);
    draw.vertexEntry = "VSMain";
    draw.fragmentEntry = "PSMain";
    draw.depthTest = true;
    draw.depthWrite = true;
    draw.colorFormat = color;
    draw.depthFormat = depth;
    draw.debugName = "world";
    draw.cull = rhi::CullMode::Back; // as the terrain: the original culls counter-clockwise
    // The scene's views reversed (sr/gfx/Depth.h); the depth-only ones (the shadow maps, the audio cubes) standard.
    draw.reversedDepth = !limits.depthOnly;
    pipelines_.fill({});
    if (limits.depthOnly) {
        // Shadow casters: both sides (thin walls and roofs leave no light leaks), biased by slope. Solid parts without a
        // fragment shader, cut-out and fading ones with the one that leaves their holes; a two-sided list draws as its
        // one-sided twin; translucent parts cast no shadow.
        draw.vertexShader = Spirv(kWorldDepthOnlyVertexShader);
        draw.vertexEntry = "VSDepthOnly";
        draw.fragmentShader = {};
        draw.depthOnly = true;
        draw.colorFormat = rhi::Format::Unknown;
        draw.cull = rhi::CullMode::None;
        draw.depthBiasConstant = 1.0f;
        draw.depthBiasSlope = 1.75f;
        draw.debugName = "world (solid shadow casters)";
        pipelines_[kBucketCulled] = device.CreateGraphicsPipeline(draw);
        draw.vertexShader = Spirv(kWorldDepthVertexShader);
        draw.vertexEntry = "VSDepth";
        draw.fragmentShader = Spirv(kWorldDepthPixelShader);
        draw.fragmentEntry = "PSDepth";
        draw.debugName = "world (cut-out shadow casters)";
        pipelines_[kBucketCulledCutout] = device.CreateGraphicsPipeline(draw);
    } else {
        // Solid parts with the shader that never discards (the early depth test kept), cut-out ones with the one that does.
        pipelines_[kBucketCulled] = device.CreateGraphicsPipeline(draw);
        draw.fragmentShader = Spirv(kWorldCutoutPixelShader);
        draw.fragmentEntry = "PSCutout";
        draw.debugName = "world, cut out";
        pipelines_[kBucketCulledCutout] = device.CreateGraphicsPipeline(draw);
        draw.cull = rhi::CullMode::None;
        draw.debugName = "world, two-sided, cut out";
        pipelines_[kBucketTwoSidedCutout] = device.CreateGraphicsPipeline(draw);
        draw.fragmentShader = Spirv(kWorldPixelShader);
        draw.fragmentEntry = "PSMain";
        draw.debugName = "world, two-sided";
        pipelines_[kBucketTwoSided] = device.CreateGraphicsPipeline(draw);
        // Translucent parts: the shader writes premultiplied colour (each part's own blend factors
        // folded in) and drops the back faces of one-sided ones.
        draw.fragmentShader = Spirv(kWorldBlendedPixelShader);
        draw.fragmentEntry = "PSBlended";
        draw.blend = rhi::BlendMode::PremultipliedAlpha;
        draw.depthWrite = false;
        draw.debugName = "world, translucent";
        pipelines_[kBucketBlended] = device.CreateGraphicsPipeline(draw);
    }
    prepass_.fill({});
    equal_.fill({});
    if (limits.prepass && !limits.depthOnly) {
        // The pre-pass: the solid parts by the shadow casters' position-only shader (no fragment shader), the cut-out
        // ones by their pair (their holes left); the positions invariant, the very same as the scene's.
        rhi::GraphicsPipelineDesc pre;
        pre.vertexShader = Spirv(kWorldDepthOnlyVertexShader);
        pre.vertexEntry = "VSDepthOnly";
        pre.depthTest = true;
        pre.depthWrite = true;
        pre.reversedDepth = true;
        pre.depthOnly = true;
        pre.colorFormat = rhi::Format::Unknown;
        pre.depthFormat = depth;
        pre.cull = rhi::CullMode::Back;
        pre.debugName = "world: depth pre-pass";
        prepass_[kBucketCulled] = device.CreateGraphicsPipeline(pre);
        pre.cull = rhi::CullMode::None;
        pre.debugName = "world: depth pre-pass, two-sided";
        prepass_[kBucketTwoSided] = device.CreateGraphicsPipeline(pre);
        pre.vertexShader = Spirv(kWorldDepthVertexShader);
        pre.vertexEntry = "VSDepth";
        pre.fragmentShader = Spirv(kWorldDepthPixelShader);
        pre.fragmentEntry = "PSDepth";
        pre.debugName = "world: depth pre-pass, two-sided, cut out";
        prepass_[kBucketTwoSidedCutout] = device.CreateGraphicsPipeline(pre);
        pre.cull = rhi::CullMode::Back;
        pre.debugName = "world: depth pre-pass, cut out";
        prepass_[kBucketCulledCutout] = device.CreateGraphicsPipeline(pre);
        // After it: the scene's shaders where the depth is the part's own, none written (the cut-out parts still discard
        // their holes, against a surface the pre-pass left at the very same depth behind one).
        rhi::GraphicsPipelineDesc after;
        after.vertexShader = Spirv(kWorldVertexShader);
        after.vertexEntry = "VSMain";
        after.fragmentShader = Spirv(kWorldPixelShader);
        after.fragmentEntry = "PSMain";
        after.depthTest = true;
        after.depthWrite = false;
        after.depthEqual = true;
        after.reversedDepth = true;
        after.colorFormat = color;
        after.depthFormat = depth;
        after.cull = rhi::CullMode::Back;
        after.debugName = "world, after the pre-pass";
        equal_[kBucketCulled] = device.CreateGraphicsPipeline(after);
        after.cull = rhi::CullMode::None;
        after.debugName = "world, two-sided, after the pre-pass";
        equal_[kBucketTwoSided] = device.CreateGraphicsPipeline(after);
        after.fragmentShader = Spirv(kWorldCutoutPixelShader);
        after.fragmentEntry = "PSCutout";
        after.debugName = "world, two-sided, cut out, after the pre-pass";
        equal_[kBucketTwoSidedCutout] = device.CreateGraphicsPipeline(after);
        after.cull = rhi::CullMode::Back;
        after.debugName = "world, cut out, after the pre-pass";
        equal_[kBucketCulledCutout] = device.CreateGraphicsPipeline(after);
    }

    rhi::BufferDesc desc;
    desc.cpuVisible = false;
    desc.usage = rhi::BufferUsage::Indirect | rhi::BufferUsage::Storage;
    const std::size_t views = std::clamp<std::uint32_t>(limits.views, 1, kMaxViews);
    desc.size = views * kLists * maxDraws * sizeof(rhi::DrawIndexedIndirectCommand);
    desc.debugName = "draw commands";
    commands_ = device.CreateBuffer(desc);
    desc.size = kCountsBytes;
    desc.debugName = "draw counts";
    counts_ = device.CreateBuffer(desc);
    desc.usage = rhi::BufferUsage::Storage;
    desc.size = views * kLists * maxDraws * kDrawRecordBytes;
    desc.debugName = "draw records";
    draws_ = device.CreateBuffer(desc);
    rhi::BufferDesc readback;
    readback.size = std::size_t{kReadbackSlots} * kCountsBytes;
    readback.usage = rhi::BufferUsage::Storage;
    readback.cpuVisible = true;
    readback.readback = true; // the CPU reads it
    readback.debugName = "draw counts read back";
    readback_ = device.CreateBuffer(readback);
    const std::uint64_t lists = views * kLists * std::uint64_t{maxDraws};
    reservedBytes_ = lists * (sizeof(rhi::DrawIndexedIndirectCommand) + kDrawRecordBytes) + kCountsBytes * (1 + kReadbackSlots);
    bool pipelines = pipelines_[kBucketCulled] && pipelines_[kBucketCulledCutout];
    if (limits.prepass && !limits.depthOnly) {
        for (std::uint32_t b = 0; b < kBucketBlended; ++b) pipelines = pipelines && prepass_[b] && equal_[b];
    }
    if (!limits.depthOnly) pipelines = pipelines && pipelines_[kBucketTwoSided] && pipelines_[kBucketTwoSidedCutout] && pipelines_[kBucketBlended];
    if (!cull_ || !pipelines || !commands_ || !counts_ || !draws_ || !readback_ ||
        device.StorageIndex(counts_) == 0) {
        error = "cannot create the GPU-driven world pass";
        return false;
    }
    return true;
}

void WorldPass::Shutdown() {
    if (device_ == nullptr) return;
    device_->DestroyPipeline(cull_);
    for (auto* set : {&pipelines_, &prepass_, &equal_}) {
        for (rhi::PipelineHandle& pipeline : *set) {
            if (pipeline) device_->DestroyPipeline(pipeline);
            pipeline = {};
        }
    }
    device_->DestroyBuffer(commands_);
    device_->DestroyBuffer(counts_);
    device_->DestroyBuffer(draws_);
    device_->DestroyBuffer(readback_);
    device_ = nullptr;
}

void WorldPass::CollectCounts() {
    const auto* mapped = static_cast<const std::byte*>(device_->MappedMemory(readback_));
    if (mapped == nullptr) return;
    const std::uint64_t completed = device_->CompletedFrame();
    const std::uint32_t views = std::clamp<std::uint32_t>(limits_.views, 1, kMaxViews);
    for (std::uint32_t s = 0; s < kReadbackSlots; ++s) {
        if (readbackFrame_[s] == 0 || readbackFrame_[s] > completed) continue;
        const std::uint64_t frame = readbackFrame_[s];
        readbackFrame_[s] = 0;
        std::array<std::uint32_t, kCountsBytes / 4> counts{};
        std::memcpy(counts.data(), mapped + std::size_t{s} * kCountsBytes, kCountsBytes);
        std::uint32_t draws = 0;
        for (std::uint32_t v = 0; v < views; ++v) {
            for (std::uint32_t l = 0; l < kLists; ++l) draws = std::max(draws, counts[CountOffset(v, l) / 4]);
        }
        ++usage_.frames;
        usage_.drawsPeak = std::max(usage_.drawsPeak, draws);
        if (draws > limits_.maxDraws) {
            ++usage_.drawsOver;
            if (!warnedDraws_) {
                core::LogWarning("render: the {} pass wanted {} draws in one list in frame {}, room for {}: parts were left out", name_, draws,
                                 frame, limits_.maxDraws);
            }
            warnedDraws_ = true;
        }
    }
}

WorldPass::Lists WorldPass::AddCulling(RenderGraph& graph, RenderGraph::Resource instances, RenderGraph::Resource meshes,
                                       const GpuScene& scene, const MeshTable& table, const glm::mat4& viewProj, const SkinArena* skins,
                                       const SkinArena::Resources& skinResources, float waterLevel) {
    return AddCulling(graph, instances, meshes, scene, table, std::span<const glm::mat4>(&viewProj, 1), skins, skinResources, waterLevel);
}

WorldPass::Lists WorldPass::AddCulling(RenderGraph& graph, RenderGraph::Resource instances, RenderGraph::Resource meshes,
                                       const GpuScene& scene, const MeshTable& table, std::span<const glm::mat4> views, const SkinArena* skins,
                                       const SkinArena::Resources& skinResources, float waterLevel, std::span<const float> minRadius,
                                       std::uint32_t skinnedViews, std::uint32_t staticViews, std::uint32_t foliageViews) {
    CollectCounts();
    Lists lists;
    lists.commands = graph.ImportBuffer(commands_, "draw commands");
    lists.counts = graph.ImportBuffer(counts_, "draw counts");
    lists.draws = graph.ImportBuffer(draws_, "draw records");
    if (skins != nullptr) {
        lists.jobs = skinResources.jobs;
        lists.arena = skinResources.arena;
    }
    arenaAddress_ = skins != nullptr ? skins->ArenaAddress() : 0;
    graph.AddPass(clearName_.c_str(), PassKind::Transfer,
                  [&](RenderGraph::Builder& b) { b.Write(lists.counts, Use::TransferWrite); },
                  [this](rhi::CommandList& cmd, const RenderGraph&) { cmd.FillBuffer(counts_, 0, kCountsBytes, 0); });
    CullConstants constants;
    constants.views = static_cast<std::uint32_t>(std::clamp<std::size_t>(views.size(), 1, std::min<std::size_t>(limits_.views, kMaxViews)));
    FrustumPlanes(views[0], constants.planes);
    for (std::uint32_t v = 1; v < constants.views; ++v) FrustumPlanes(views[v], constants.morePlanes[v - 1]);
    for (std::size_t v = 0; v < minRadius.size() && v < 4; ++v) constants.minRadius[v] = minRadius[v];
    constants.skinnedViews = skinnedViews;
    constants.staticViews = staticViews;
    constants.foliageViews = foliageViews;
    std::memcpy(constants.eye, &sizeCullEye_[0], sizeof(constants.eye));
    constants.minAngle = sizeCullAngle_;
    constants.cutoutBucket = limits_.depthOnly ? 1u : 0u;
    constants.waterBlended = waterBlended_ && !limits_.depthOnly ? 1u : 0u;
    constants.instanceCount = scene.High();
    constants.maxDraws = limits_.maxDraws;
    constants.counts = device_->StorageIndex(counts_);
    if (skins != nullptr) {
        constants.maxJobs = skins->GetLimits().maxJobs;
        constants.jobs = skins->JobsAddress();
        constants.skinStamp = skins->Stamp();
        constants.skinCounts = skins->CountsIndex();
        constants.skinStamps = skins->StampsIndex();
        constants.skinBases = skins->BasesAddress();
    }
    constants.instances = scene.Address();
    constants.meshes = table.Address();
    constants.commands = device_->BufferAddress(commands_);
    constants.draws = device_->BufferAddress(draws_);
    constants.waterLevel = waterLevel;
    graph.AddPass(cullName_.c_str(), PassKind::Compute,
                  [&](RenderGraph::Builder& b) {
                      b.Read(instances, Use::ComputeRead)
                          .Read(meshes, Use::ComputeRead)
                          .Write(lists.counts, Use::ComputeWrite)
                          .Write(lists.commands, Use::ComputeWrite)
                          .Write(lists.draws, Use::ComputeWrite);
                      if (skins != nullptr) {
                          // The skin arena: the bases read, the stamps, the job counter and the jobs written (every culling
                          // of the frame in turn: a later one sees what an earlier one took).
                          b.Read(skinResources.bases, Use::ComputeRead)
                              .Write(skinResources.stamps, Use::ComputeWrite)
                              .Write(skinResources.counts, Use::ComputeWrite)
                              .Write(skinResources.jobs, Use::ComputeWrite);
                      }
                  },
                  [this, constants](rhi::CommandList& cmd, const RenderGraph&) {
                      SR_ZONE("render: cull");
                      if (constants.instanceCount == 0) return;
                      const rhi::TransientAllocation alloc = device_->AllocateTransient(sizeof(CullConstants), 16);
                      if (alloc.cpu == nullptr) return;
                      std::memcpy(alloc.cpu, &constants, sizeof(constants));
                      cmd.BindComputePipeline(cull_);
                      const std::uint64_t address = alloc.gpuAddress;
                      cmd.PushConstants(&address, sizeof(address));
                      cmd.Dispatch((constants.instanceCount + 63) / 64, 1, 1);
                  });
    // The counts as the culling left them, into this frame's slot of the read-back ring (its last copy not read
    // yet: none this frame). Its output is a mapped buffer the graph does not know: a side effect.
    const std::uint64_t frame = device_->RecordingFrame();
    const auto slot = static_cast<std::uint32_t>(frame % kReadbackSlots);
    if (readbackFrame_[slot] == 0) {
        readbackFrame_[slot] = frame;
        graph.AddPass(countsName_.c_str(), PassKind::Transfer, [&](RenderGraph::Builder& b) { b.Read(lists.counts, Use::TransferRead).SideEffect(); },
                      [this, slot](rhi::CommandList& cmd, const RenderGraph&) {
                          cmd.CopyBuffer(counts_, 0, readback_, std::size_t{slot} * kCountsBytes, kCountsBytes);
                      });
    }
    return lists;
}

void WorldPass::Draw(rhi::CommandList& cmd, const glm::mat4& viewProj, const GeometryPool& pool, const GpuScene& scene,
                     const MeshTable& table, std::uint64_t frame, Phase phase, Parts parts, bool afterPrepass) const {
    if (scene.High() == 0) return;
    cmd.BindIndexBuffer(pool.Buffer(), 0, false);
    DrawPush push;
    push.viewProj = viewProj;
    push.geometry = pool.Address();
    push.instances = scene.Address();
    push.meshes = table.Address();
    push.draws = device_->BufferAddress(draws_);
    push.arena = arenaAddress_;
    push.frame = frame;
    const std::uint32_t maxDraws = limits_.maxDraws;
    for (std::uint32_t bucket = 0; bucket < kBucketCount; ++bucket) {
        if (bucket == kBucketBlended ? parts == Parts::Solid : parts == Parts::Translucent) continue;
        if (!pipelines_[bucket]) continue;
        cmd.BindPipeline(afterPrepass && equal_[bucket] ? equal_[bucket] : pipelines_[bucket]);
        cmd.PushConstants(&push, sizeof(push));
        const std::uint32_t list = bucket + (phase == Phase::AfterWater ? kBucketCount : 0);
        cmd.DrawIndexedIndirectCount(commands_, std::size_t{list} * maxDraws * sizeof(rhi::DrawIndexedIndirectCommand), counts_,
                                     std::size_t{list} * 4, maxDraws);
    }
}

void WorldPass::DrawPrepass(rhi::CommandList& cmd, const glm::mat4& viewProj, const GeometryPool& pool, const GpuScene& scene,
                            const MeshTable& table, std::uint64_t frame, Phase phase) const {
    if (scene.High() == 0 || !prepass_[kBucketCulled]) return;
    cmd.BindIndexBuffer(pool.Buffer(), 0, false);
    DrawPush push;
    push.viewProj = viewProj;
    push.geometry = pool.Address();
    push.instances = scene.Address();
    push.meshes = table.Address();
    push.draws = device_->BufferAddress(draws_);
    push.arena = arenaAddress_;
    push.frame = frame;
    const std::uint32_t maxDraws = limits_.maxDraws;
    for (std::uint32_t bucket = 0; bucket < kBucketBlended; ++bucket) {
        cmd.BindPipeline(prepass_[bucket]);
        cmd.PushConstants(&push, sizeof(push));
        const std::uint32_t list = bucket + (phase == Phase::AfterWater ? kBucketCount : 0);
        cmd.DrawIndexedIndirectCount(commands_, std::size_t{list} * maxDraws * sizeof(rhi::DrawIndexedIndirectCommand), counts_,
                                     std::size_t{list} * 4, maxDraws);
    }
}

void WorldPass::DrawDepth(rhi::CommandList& cmd, const glm::mat4& viewProj, const GeometryPool& pool, const GpuScene& scene,
                          const MeshTable& table, std::uint64_t frame, std::uint32_t view) const {
    if (scene.High() == 0) return;
    cmd.BindIndexBuffer(pool.Buffer(), 0, false);
    DrawPush push;
    push.viewProj = viewProj;
    push.geometry = pool.Address();
    push.instances = scene.Address();
    push.meshes = table.Address();
    push.draws = device_->BufferAddress(draws_);
    push.arena = arenaAddress_;
    push.frame = frame;
    const std::uint32_t maxDraws = limits_.maxDraws;
    for (std::uint32_t list = 0; list < kLists; ++list) {
        // Shadow casters fill the culled lists alone (Cull.hlsl: they draw both sides anyway); translucent parts cast none.
        const std::uint32_t bucket = list % kBucketCount;
        if (bucket != kBucketCulled && bucket != kBucketCulledCutout) continue;
        cmd.BindPipeline(pipelines_[bucket]);
        cmd.PushConstants(&push, sizeof(push));
        const std::size_t at = std::size_t{view} * kLists + list;
        cmd.DrawIndexedIndirectCount(commands_, at * maxDraws * sizeof(rhi::DrawIndexedIndirectCommand), counts_, CountOffset(view, list),
                                     maxDraws);
    }
}

} // namespace sr::gfx
