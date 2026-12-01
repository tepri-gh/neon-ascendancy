#pragma once

#include <cstdint>
#include <vector>

#include "world_sim.hpp"

namespace neon::store {

inline constexpr uint16_t kWorldSimPayloadMagic = 0x4E57; // 'NW'
inline constexpr uint16_t kWorldSimPayloadFormatVersion = 2; // v2 adds C6 Special Tech Tree state (backward-compatible with v1)

// Deterministic little-endian CRC32-verified snapshot codec for full 7-pillar WorldSimState.
[[nodiscard]] std::vector<uint8_t> EncodeWorldSimSnapshot(const sim::WorldSimState& state);
[[nodiscard]] bool DecodeWorldSimSnapshot(
    const std::vector<uint8_t>& blob,
    sim::WorldSimState& out_state);

} // namespace neon::store
