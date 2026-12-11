#pragma once

#include <cstdint>
#include <vector>

#include "world_sim.hpp"

namespace neon::store {

inline constexpr uint16_t kWorldSimPayloadMagic = 0x4E57; // 'NW'
// v3 adds the garrison human staffing adjustment.
// v4 adds affiliation timing/founder status, queued market order escrow, and the player market cash settlement ledger.
// v5 adds faction reputation and player-ordered battle tracking.
// v6 adds canonical political roster links, 4-lever election backing state, and active City Policies.
//    v6 also adds NCPD Criminal Bounty contract fields and hustle site cooldowns (P-06).
inline constexpr uint16_t kWorldSimPayloadFormatVersion = 6;

// Deterministic little-endian CRC32-verified snapshot codec for full 7-pillar WorldSimState.
[[nodiscard]] std::vector<uint8_t> EncodeWorldSimSnapshot(const sim::WorldSimState& state);
[[nodiscard]] bool DecodeWorldSimSnapshot(
    const std::vector<uint8_t>& blob,
    sim::WorldSimState& out_state);

} // namespace neon::store
