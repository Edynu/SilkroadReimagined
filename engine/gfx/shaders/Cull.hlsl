// GPU culling: one thread per instance. Each part of a visible instance whose
// bounding sphere touches the frustum is appended to its bucket's draw list: an indirect command
// (VkDrawIndexedIndirectCommand, 20 bytes) and a draw record (instance, mesh, skinned base), at
// the same slot; the command's first instance is that slot, so the vertex shader finds the record.
// A skinned instance holds a range of the scene's skin arena (gfx::SkinArena: its base per instance
// slot), its parts with bones one after another in it. The first culling of the frame (of any view)
// to see one takes it (a stamp per slot, the frame's) and lists every part with bones as a skinning
// job (instance, mesh, arena base); one skinning pass (Skin.hlsl) runs them all before any view
// draws, and every view's draw records point into the same vertices.
// The lists come in two phases, as the original draws ("Water"): what stands below
// the water level, and every skinned instance (the entities), draws before the water, the rest
// after it: a character wading shows under the surface through the water, tinted by it (the
// original's, the user's screenshot 2026-11-21). A list is bucket + phase * 5 (buckets: culled
// solid, culled cut-out, two-sided solid, two-sided cut-out, translucent; gfx/MeshTable.h): a part's
// from its material (two-sided, blended, alpha-tested) and its instance (fading: cut out).
// Several views (the sun's shadow cascades) are culled in one pass: a part goes to each view's
// lists it touches (list + view * 10). The counts of view 0 are at 0, those of views 1..3 at
// 64 + ((view - 1) * 10 + list) * 4.

[[vk::binding(2, 0)]] RWByteAddressBuffer gBuffers[];

struct PushData {
    uint64_t constants; // CullConstants, below
};
[[vk::push_constant]] PushData pc;

// CullConstants (in transient memory):
//   float4 planes[6]       0   world-space frustum planes (inside: dot(n, p) + d >= 0)
//   uint instanceCount     96  instances [0, count) are walked
//   uint maxDraws          100 slots per bucket
//   uint counts            104 storage index of the counts: one uint per list
//   uint maxJobs           108 the skin arena's jobs (0: no palettes this frame, skinned parts draw unposed)
//   uint64 instances       112 GpuScene records (64 bytes)
//   uint64 meshes          120 MeshTable records (64 bytes)
//   uint64 commands        128 buckets x maxDraws commands
//   uint64 draws           136 buckets x maxDraws records (uint4)
//   uint64 jobs            144 the skin arena's jobs (uint4)
//   uint skinStamp         152 the skin arena's frame stamp
//   float waterLevel       156 instances whose origin is below it draw before the water
//   uint views             160 the views culled (1..4); the planes of views 1..3 from 176 (96 bytes each)
//   uint skinCounts        164 storage index of the skin arena's counts: its job counter at 0
//   uint skinStamps        168 storage index of the skin arena's stamps (a uint per instance slot)
//   float minRadius[4]     464 a part smaller than this leaves the view (a shadow cascade's specks)
//   uint skinnedViews      480 skinned instances go to views below this only (the near cascades)
//   float3 eye, minAngle   496 static parts whose radius / distance from the eye is below minAngle
//                              are left out (a few pixels on screen: ours, levels of detail)
//   uint staticViews       492 static instances go to views below this only (shadow casters)
//   uint foliageViews      512 a bit per view a static instance's foliage parts (kMaterialFoliage: they sway) go to,
//                              in place of staticViews: the sun's shadows draw them every frame into the near
//                              cascades and keep them out of the cached ones there (a cached sway would stand still)
//   uint64 skinBases       520 the skin arena's bases: an instance slot's first vertex (0xFFFFFFFF: none, or no room)
//   uint shadowCasters     484 1: shadow casters, translucent parts left out (they cast no shadow; the solid
//                              ones draw without a fragment shader, the cut-out ones with the one that cuts)
//   uint waterBlended      488 1: the modern water's pools (kMaterialWater) go to the translucent list
static const uint kNotSkinned = 0xFFFFFFFFu;
static const uint kBuckets = 5; // MeshTable's kBucketCount
static const uint kBucketTwoSided = 2;
static const uint kBucketBlended = 4;
static const uint kInstanceSkinned = 1;
static const uint kVertexSkinned = 2;
static const uint kMaterialAlphaTest = 1;
static const uint kMaterialTwoSided = 4;
static const uint kMaterialFoliage = 8;
static const uint kMaterialBlended = 16;
static const uint kMaterialWater = 64;
static const uint kListsPerView = kBuckets * 2;
static const float kEntityPoseMargin = 20.0; // world units (a character stands about 18 tall)

uint CountOffset(uint view, uint list) { return view == 0 ? list * 4 : 64 + ((view - 1) * kListsPerView + list) * 4; }

// The first culling of the frame to see instance `instance` lists its parts with bones (in order, each after the last in
// its range from `skinBase`) as skinning jobs; the others find the slot stamped and leave it.
void ClaimSkinning(uint64_t c, uint instance, uint meshBase, uint meshCount, uint skinBase) {
    const uint stamp = vk::RawBufferLoad<uint>(c + 152, 4);
    uint previous;
    gBuffers[NonUniformResourceIndex(vk::RawBufferLoad<uint>(c + 168, 4))].InterlockedExchange(instance * 4, stamp, previous);
    if (previous == stamp) return;
    const uint64_t meshes = vk::RawBufferLoad<uint64_t>(c + 120, 8);
    uint parts = 0;
    for (uint j = 0; j < meshCount; ++j) {
        if ((vk::RawBufferLoad<uint>(meshes + uint64_t(meshBase + j) * 64 + 12, 4) & kVertexSkinned) != 0) ++parts;
    }
    uint first;
    gBuffers[NonUniformResourceIndex(vk::RawBufferLoad<uint>(c + 164, 4))].InterlockedAdd(0, parts, first);
    const uint maxJobs = vk::RawBufferLoad<uint>(c + 108, 4);
    const uint64_t jobs = vk::RawBufferLoad<uint64_t>(c + 144, 8);
    uint offset = 0, k = 0;
    for (uint j = 0; j < meshCount; ++j) {
        const uint64_t m = meshes + uint64_t(meshBase + j) * 64;
        if ((vk::RawBufferLoad<uint>(m + 12, 4) & kVertexSkinned) == 0) continue;
        if (first + k < maxJobs) vk::RawBufferStore<uint4>(jobs + uint64_t(first + k) * 16, uint4(instance, meshBase + j, skinBase + offset, 0), 16);
        offset += vk::RawBufferLoad<uint>(m + 28, 4);
        ++k;
    }
}

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    const uint64_t c = pc.constants;
    if (id.x >= vk::RawBufferLoad<uint>(c + 96, 4)) return;
    const uint64_t record = vk::RawBufferLoad<uint64_t>(c + 112, 8) + uint64_t(id.x) * 64;
    const uint meshCount = vk::RawBufferLoad<uint>(record + 60, 4);
    if (meshCount == 0) return; // a free slot, or a model not resident yet
    const uint meshBase = vk::RawBufferLoad<uint>(record + 56, 4);
    const uint maxJobs = vk::RawBufferLoad<uint>(c + 108, 4);
    // An entity: skinned by the frame's palette. Posed this frame: its range of the skin arena (none: no room in it, its
    // parts with bones are not drawn).
    const bool entity = (vk::RawBufferLoad<uint>(record + 52, 4) & kInstanceSkinned) != 0;
    const bool posing = entity && maxJobs != 0;
    const uint skinBase = posing ? vk::RawBufferLoad<uint>(vk::RawBufferLoad<uint64_t>(c + 520, 8) + uint64_t(id.x) * 4, 4) : kNotSkinned;
    const bool skinned = posing && skinBase != kNotSkinned;
    const float4 r0 = vk::RawBufferLoad<float4>(record, 16);
    const float4 r1 = vk::RawBufferLoad<float4>(record + 16, 16);
    const float4 r2 = vk::RawBufferLoad<float4>(record + 32, 16);
    // The largest axis scale, for the radius; animation reaches beyond the bind pose's sphere.
    float scale = max(length(float3(r0.x, r1.x, r2.x)), max(length(float3(r0.y, r1.y, r2.y)), length(float3(r0.z, r1.z, r2.z))));
    if (posing) scale *= 1.5;

    const uint views = clamp(vk::RawBufferLoad<uint>(c + 160, 4), 1u, 4u);
    const uint maxDraws = vk::RawBufferLoad<uint>(c + 100, 4);
    const uint counts = vk::RawBufferLoad<uint>(c + 104, 4);
    const uint64_t meshes = vk::RawBufferLoad<uint64_t>(c + 120, 8);
    const uint64_t commands = vk::RawBufferLoad<uint64_t>(c + 128, 8);
    const uint64_t draws = vk::RawBufferLoad<uint64_t>(c + 136, 8);
    const uint phase = (!entity && r1.w >= vk::RawBufferLoad<float>(c + 156, 4)) ? 1 : 0;

    const bool shadowCasters = vk::RawBufferLoad<uint>(c + 484, 4) != 0;
    // An entity is seen or not as a whole: the sphere round all its parts' spheres, and a margin for the poses that carry a
    // part far from where its bind pose holds it (a flying pet's body lifted above its wings' reach, a shield raised by the
    // arm). Tested part by part, such a part's sphere left a close view while the part itself was still on the screen.
    float3 entityCentre = float3(0.0, 0.0, 0.0);
    float entityRadius = 0.0;
    if (entity) {
        float3 low = float3(1e30, 1e30, 1e30), high = float3(-1e30, -1e30, -1e30);
        for (uint i = 0; i < meshCount; ++i) {
            const float4 s = vk::RawBufferLoad<float4>(meshes + uint64_t(meshBase + i) * 64 + 32, 16);
            const float3 at = float3(dot(r0.xyz, s.xyz) + r0.w, dot(r1.xyz, s.xyz) + r1.w, dot(r2.xyz, s.xyz) + r2.w);
            low = min(low, at - s.w * scale);
            high = max(high, at + s.w * scale);
        }
        entityCentre = (low + high) * 0.5;
        entityRadius = length(high - low) * 0.5 + kEntityPoseMargin;
    }
    uint offset = 0; // the next part with bones' vertices from the instance's base
    bool claimed = false;
    for (uint i = 0; i < meshCount; ++i) {
        const uint mesh = meshBase + i;
        const uint64_t m = meshes + uint64_t(mesh) * 64;
        const bool boned = (vk::RawBufferLoad<uint>(m + 12, 4) & kVertexSkinned) != 0;
        const uint partBase = skinned && boned ? skinBase + offset : kNotSkinned;
        if (skinned && boned) offset += vk::RawBufferLoad<uint>(m + 28, 4); // before any part is left out: every view counts alike
        if (posing && !skinned && boned) continue; // no room in the arena for it
        const uint material = vk::RawBufferLoad<uint>(m + 20, 4);
        if (shadowCasters && (material & kMaterialBlended) != 0) continue;
        const float4 sphere = vk::RawBufferLoad<float4>(m + 32, 16);
        const float3 centre = entity ? entityCentre : float3(dot(r0.xyz, sphere.xyz) + r0.w, dot(r1.xyz, sphere.xyz) + r1.w, dot(r2.xyz, sphere.xyz) + r2.w);
        const float radius = entity ? entityRadius : sphere.w * scale;
        const float minAngle = vk::RawBufferLoad<float>(c + 508, 4);
        if (minAngle > 0.0 && !entity && radius < minAngle * length(centre - vk::RawBufferLoad<float3>(c + 496, 4))) continue;
        uint seen = 0; // a bit per view whose frustum the part touches
        const uint skinnedViews = vk::RawBufferLoad<uint>(c + 480, 4);
        const bool foliage = !entity && (material & kMaterialFoliage) != 0;
        const uint foliageViews = vk::RawBufferLoad<uint>(c + 512, 4);
        for (uint v = 0; v < views; ++v) {
            if (radius < vk::RawBufferLoad<float>(c + 464 + v * 4, 4)) continue;
            if (entity && v >= skinnedViews) continue;
            if (foliage) {
                if (((foliageViews >> v) & 1u) == 0) continue;
            } else if (!entity && v >= vk::RawBufferLoad<uint>(c + 492, 4)) {
                continue;
            }
            const uint64_t planes = c + (v == 0 ? 0 : 176 + (v - 1) * 96);
            bool visible = true;
            for (uint p = 0; p < 6; ++p) {
                const float4 plane = vk::RawBufferLoad<float4>(planes + p * 16, 16);
                if (dot(plane.xyz, centre) + plane.w < -radius) visible = false;
            }
            if (visible) seen |= 1u << v;
        }
        if (seen == 0) continue;
        // Seen in this frame: its parts skinned (once a frame, whichever view sees it first).
        if (skinned && !claimed) {
            claimed = true;
            ClaimSkinning(c, id.x, meshBase, meshCount, skinBase);
        }

        // Its list: translucent (blended; the modern water's pools after the scene's copy, flag at 488), else culled or
        // two-sided, cut out (an alpha-tested material, a fading instance) or solid.
        const bool blended = (material & kMaterialBlended) != 0 ||
                             (!shadowCasters && vk::RawBufferLoad<uint>(c + 488, 4) != 0 && (material & kMaterialWater) != 0);
        const bool cutout = (material & kMaterialAlphaTest) != 0 || ((vk::RawBufferLoad<uint>(record + 52, 4) >> 8) & 0xFF) != 0;
        // (Shadow casters draw both sides alike: the culled lists alone, two draws a view rather than four.)
        const uint sides = (material & kMaterialTwoSided) != 0 && !shadowCasters ? kBucketTwoSided : 0;
        const uint kind = blended ? kBucketBlended : sides + (cutout ? 1 : 0);
        const uint bucket = kind + phase * kBuckets;
        for (uint v = 0; v < views; ++v) {
        if ((seen & (1u << v)) == 0) continue;
        const uint list = bucket + v * kListsPerView;
        uint slot;
        gBuffers[NonUniformResourceIndex(counts)].InterlockedAdd(CountOffset(v, bucket), 1, slot);
        if (slot >= maxDraws) continue; // full: the draw reads at most maxDraws
        const uint drawIndex = list * maxDraws + slot;
        const uint64_t command = commands + uint64_t(drawIndex) * 20;
        vk::RawBufferStore<uint>(command, vk::RawBufferLoad<uint>(m + 4, 4), 4);      // index count
        vk::RawBufferStore<uint>(command + 4, 1u, 4);                                  // instances
        vk::RawBufferStore<uint>(command + 8, vk::RawBufferLoad<uint>(m, 4), 4);      // first index
        vk::RawBufferStore<uint>(command + 12, 0u, 4);                                 // vertex offset
        vk::RawBufferStore<uint>(command + 16, drawIndex, 4);                          // first instance: the record
        vk::RawBufferStore<uint4>(draws + uint64_t(drawIndex) * 16, uint4(id.x, mesh, partBase, 0), 16);
        }
    }
}
