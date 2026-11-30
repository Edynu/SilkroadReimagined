#include "sr/gfx/SkinArena.h"

#include <algorithm>
#include <cstring>

#include "kSkinComputeShader.spv.h"
#include "sr/core/Log.h"
#include "sr/core/Trace.h"

namespace sr::gfx {

namespace {

template <std::size_t N>
std::span<const std::byte> Spirv(const unsigned char (&code)[N]) {
    return {reinterpret_cast<const std::byte*>(code), N};
}

// Skin.hlsl's constants.
struct SkinConstants {
    std::uint64_t jobs = 0, meshes = 0, instances = 0, geometry = 0, palette = 0, arena = 0;
    std::uint32_t maxJobs = 0;
    std::uint32_t pad = 0;
};
static_assert(offsetof(SkinConstants, maxJobs) == 48);

constexpr std::uint32_t kJobBytes = 16;
constexpr std::uint32_t kArenaVertexBytes = 32;
constexpr std::uint64_t kGranularity = 16; // vertices: ranges rounded up to it

} // namespace

bool SkinArena::Init(rhi::Device& device, const Limits& limits, std::string& error) {
    device_ = &device;
    limits_ = limits;
    name_ = limits.name != nullptr ? limits.name : "skinning";
    limits_.name = nullptr; // the name lives in name_
    startName_ = "skin: frame start (" + name_ + ")";
    skinName_ = "skin (" + name_ + ")";
    countsName_ = "skin: counts read back (" + name_ + ")";
    rhi::ComputePipelineDesc skin;
    skin.shader = Spirv(kSkinComputeShader);
    skin.entry = "CSMain";
    skin.debugName = "skin";
    skin_ = device.CreateComputePipeline(skin);

    rhi::BufferDesc desc;
    desc.usage = rhi::BufferUsage::Storage;
    desc.size = std::size_t{limits.instances} * 4;
    desc.debugName = "skin bases";
    basesBuffer_ = device.CreateBuffer(desc);
    desc.debugName = "skin stamps";
    stamps_ = device.CreateBuffer(desc);
    desc.size = std::size_t{limits.maxJobs} * kJobBytes;
    desc.debugName = "skinning jobs";
    jobs_ = device.CreateBuffer(desc);
    desc.size = std::size_t{limits.arenaVertices} * kArenaVertexBytes;
    desc.debugName = "skinned vertices";
    arena_ = device.CreateBuffer(desc);
    desc.usage = rhi::BufferUsage::Indirect | rhi::BufferUsage::Storage;
    desc.size = kCountsBytes;
    desc.debugName = "skinning counts";
    counts_ = device.CreateBuffer(desc);
    rhi::BufferDesc readback;
    readback.size = std::size_t{kReadbackSlots} * kCountsBytes;
    readback.usage = rhi::BufferUsage::Storage;
    readback.cpuVisible = true;
    readback.readback = true; // the CPU reads it
    readback.debugName = "skinning counts read back";
    readback_ = device.CreateBuffer(readback);
    if (!skin_ || !basesBuffer_ || !stamps_ || !jobs_ || !arena_ || !counts_ || !readback_ || device.StorageIndex(stamps_) == 0 ||
        device.StorageIndex(counts_) == 0) {
        error = "cannot create the skinning arena";
        return false;
    }
    basesAddress_ = device.BufferAddress(basesBuffer_);
    jobsAddress_ = device.BufferAddress(jobs_);
    arenaAddress_ = device.BufferAddress(arena_);
    stampsIndex_ = device.StorageIndex(stamps_);
    countsIndex_ = device.StorageIndex(counts_);
    bases_.assign(limits.instances, kNone);
    dirtyBegin_ = 0; // all of them, the first frame
    dirtyEnd_ = limits.instances;
    ranges_.Reset(limits.arenaVertices, kGranularity);
    pending_.clear();
    readbackFrame_.fill(0);
    stampsCleared_ = false;
    usage_ = {};
    reservedBytes_ = std::uint64_t{limits.instances} * 8 + std::uint64_t{limits.maxJobs} * kJobBytes +
                     std::uint64_t{limits.arenaVertices} * kArenaVertexBytes + kCountsBytes * (1 + kReadbackSlots);
    return true;
}

void SkinArena::Shutdown() {
    if (device_ == nullptr) return;
    device_->DestroyPipeline(skin_);
    for (rhi::BufferHandle b : {basesBuffer_, stamps_, jobs_, arena_, counts_, readback_}) device_->DestroyBuffer(b);
    bases_.clear();
    pending_.clear();
    device_ = nullptr;
}

bool SkinArena::Assign(std::uint32_t slot, std::uint32_t vertices) {
    if (slot >= bases_.size()) return false;
    if (bases_[slot] != kNone) Release(slot);
    const std::optional<std::uint64_t> offset = ranges_.Allocate(std::max<std::uint64_t>(vertices, 1));
    if (!offset) {
        ++usage_.failed;
        if (!warnedRoom_) {
            core::LogWarning("render: the {} arena has no room for {} more skinned vertices ({} of {} held): a character is not drawn "
                             "until some leave (--skin-arena-mib)",
                             name_, vertices, ranges_.Used(), ranges_.Capacity());
        }
        warnedRoom_ = true;
        return false;
    }
    bases_[slot] = static_cast<std::uint32_t>(*offset);
    dirtyBegin_ = std::min(dirtyBegin_, slot);
    dirtyEnd_ = std::max(dirtyEnd_, slot + 1);
    usage_.assignedPeak = std::max<std::uint64_t>(usage_.assignedPeak, ranges_.Used());
    return true;
}

void SkinArena::Release(std::uint32_t slot) {
    if (slot >= bases_.size() || bases_[slot] == kNone) return;
    pending_.push_back({bases_[slot], device_ != nullptr ? device_->RecordingFrame() : 0});
    bases_[slot] = kNone;
    dirtyBegin_ = std::min(dirtyBegin_, slot);
    dirtyEnd_ = std::max(dirtyEnd_, slot + 1);
}

void SkinArena::Collect() {
    const std::uint64_t done = device_->CompletedFrame();
    std::size_t kept = 0;
    for (const PendingFree& f : pending_) {
        if (f.frame <= done) {
            ranges_.Free(f.offset);
        } else {
            pending_[kept++] = f;
        }
    }
    pending_.resize(kept);
    // The job counts of frames that are done.
    const auto* mapped = static_cast<const std::byte*>(device_->MappedMemory(readback_));
    if (mapped == nullptr) return;
    for (std::uint32_t s = 0; s < kReadbackSlots; ++s) {
        if (readbackFrame_[s] == 0 || readbackFrame_[s] > done) continue;
        const std::uint64_t frame = readbackFrame_[s];
        readbackFrame_[s] = 0;
        std::uint32_t jobs = 0;
        std::memcpy(&jobs, mapped + std::size_t{s} * kCountsBytes, sizeof(jobs));
        ++usage_.frames;
        usage_.jobsPeak = std::max(usage_.jobsPeak, jobs);
        if (jobs > limits_.maxJobs) {
            ++usage_.jobsOver;
            if (!warnedJobs_) {
                core::LogWarning("render: the {} arena's cullings listed {} skinned parts in frame {}, room for {}: parts were left unposed", name_,
                                 jobs, frame, limits_.maxJobs);
            }
            warnedJobs_ = true;
        }
    }
}

SkinArena::Resources SkinArena::AddFrameStart(RenderGraph& graph) {
    Collect();
    stamp_ = static_cast<std::uint32_t>(device_->RecordingFrame());
    if (stamp_ == 0) stamp_ = 1; // 0 is what the stamps start as
    Resources r;
    r.bases = graph.ImportBuffer(basesBuffer_, "skin bases");
    r.stamps = graph.ImportBuffer(stamps_, "skin stamps");
    r.jobs = graph.ImportBuffer(jobs_, "skinning jobs");
    r.counts = graph.ImportBuffer(counts_, "skinning counts");
    r.arena = graph.ImportBuffer(arena_, "skinned vertices");
    graph.AddPass(startName_.c_str(), PassKind::Transfer,
                  [&](RenderGraph::Builder& b) {
                      b.Write(r.bases, Use::TransferWrite).Write(r.counts, Use::TransferWrite).Write(r.stamps, Use::TransferWrite);
                  },
                  [this](rhi::CommandList& cmd, const RenderGraph&) {
                      if (!stampsCleared_) cmd.FillBuffer(stamps_, 0, 0, 0); // no slot taken in any frame yet
                      stampsCleared_ = true;
                      if (dirtyBegin_ < dirtyEnd_) {
                          const auto bytes = std::as_bytes(std::span(bases_).subspan(dirtyBegin_, dirtyEnd_ - dirtyBegin_));
                          cmd.UpdateBuffer(basesBuffer_, std::size_t{dirtyBegin_} * 4, bytes);
                          dirtyBegin_ = 0xFFFFFFFFu;
                          dirtyEnd_ = 0;
                      }
                      cmd.FillBuffer(counts_, 0, 4, 0); // no jobs listed yet
                      cmd.FillBuffer(counts_, 4, 8, 1); // the dispatch's (jobs, 1, 1)
                  });
    return r;
}

void SkinArena::AddSkinning(RenderGraph& graph, const Resources& resources, RenderGraph::Resource instances, RenderGraph::Resource meshes,
                            RenderGraph::Resource geometry, RenderGraph::Resource paletteResource, rhi::BufferHandle palette,
                            const GeometryPool& pool, const GpuScene& scene, const MeshTable& table) {
    // The counts as the cullings left them, into this frame's slot of the read-back ring (its last copy not read yet: none
    // this frame); its output is a mapped buffer the graph does not know: a side effect.
    const std::uint64_t frame = device_->RecordingFrame();
    const auto slot = static_cast<std::uint32_t>(frame % kReadbackSlots);
    if (readbackFrame_[slot] == 0) {
        readbackFrame_[slot] = frame;
        graph.AddPass(countsName_.c_str(), PassKind::Transfer, [&](RenderGraph::Builder& b) { b.Read(resources.counts, Use::TransferRead).SideEffect(); },
                      [this, slot](rhi::CommandList& cmd, const RenderGraph&) {
                          cmd.CopyBuffer(counts_, 0, readback_, std::size_t{slot} * kCountsBytes, kCountsBytes);
                      });
    }
    SkinConstants constants;
    constants.jobs = jobsAddress_;
    constants.meshes = table.Address();
    constants.instances = scene.Address();
    constants.geometry = pool.Address();
    constants.palette = device_->BufferAddress(palette);
    constants.arena = arenaAddress_;
    constants.maxJobs = limits_.maxJobs;
    graph.AddPass(skinName_.c_str(), PassKind::Compute,
                  [&](RenderGraph::Builder& b) {
                      b.Read(resources.counts, Use::IndirectRead)
                          .Read(resources.jobs, Use::ComputeRead)
                          .Read(instances, Use::ComputeRead)
                          .Read(meshes, Use::ComputeRead)
                          .Read(geometry, Use::ComputeRead)
                          .Read(paletteResource, Use::ComputeRead)
                          .Write(resources.arena, Use::ComputeWrite);
                  },
                  [this, constants](rhi::CommandList& cmd, const RenderGraph&) {
                      SR_ZONE("render: skin");
                      if (constants.palette == 0) return;
                      const rhi::TransientAllocation alloc = device_->AllocateTransient(sizeof(SkinConstants), 16);
                      if (alloc.cpu == nullptr) return;
                      std::memcpy(alloc.cpu, &constants, sizeof(constants));
                      cmd.BindComputePipeline(skin_);
                      const std::uint64_t address = alloc.gpuAddress;
                      cmd.PushConstants(&address, sizeof(address));
                      cmd.DispatchIndirect(counts_, 0);
                  });
}

} // namespace sr::gfx
