#pragma once

// The video memory the client reserves at start, sized from what the driver gives this program (the performance plan's
// P11). A card with less gets smaller streaming pools and arenas and, under 6 GiB, the sun shadows' 4096 atlas at most:
// 8192 only where it fits beside the rest (the user's call, 2026-11-30). The texture reserve the device caps itself (at
// most 40 % of the budget). At Modern Ultra on a large card everything reserved comes to about 2.6 GiB.

#include <cstdint>

namespace sr::client {

struct MemoryPlan {
    std::uint64_t budgetMib = 0;         // what the driver gives (0: not known, sized as a large card)
    std::uint32_t geometryMib = 512;     // the geometry pool (a full pool makes a model wait, nothing fails)
    std::uint32_t skinMib = 256;         // the skinning arena (the game's most, 900 characters, need about 45)
    std::uint32_t shadowAtlasMax = 8192; // the sun shadows' atlas at most (High and Ultra's 8192: 512 MiB for the two)
    const char* tier = "large";
};

inline MemoryPlan PlanMemory(std::uint64_t budgetBytes) {
    MemoryPlan p;
    p.budgetMib = budgetBytes >> 20;
    if (p.budgetMib == 0 || p.budgetMib >= 6144) return p;
    p.shadowAtlasMax = 4096;
    if (p.budgetMib >= 3072) {
        p.skinMib = 192;
        p.tier = "medium";
        return p;
    }
    if (p.budgetMib >= 2048) {
        p.geometryMib = 384;
        p.skinMib = 128;
        p.tier = "small";
        return p;
    }
    p.geometryMib = 256;
    p.skinMib = 96;
    p.shadowAtlasMax = 2048;
    p.tier = "smallest";
    return p;
}

} // namespace sr::client
