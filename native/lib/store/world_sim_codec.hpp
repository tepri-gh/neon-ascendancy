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
//    v6 also adds NCPD Criminal Bounty contract fields and hustle site cooldowns (P-06),
//    and faction AI campaigns, fixer gigs/cooldowns, compromised nodes and battle intel modifiers.
// v7 adds hybrid personal standing (faction/bloc/fixer standing + fixer abandonment lockouts)
//    and DynamicContract::sponsor_bloc_id.
// v8 adds player org customization (visual style, swatch color, emblem, doctrine, 7-day grace,
//    organic sub-bloc milestones) and personal City Hall favor, led_bloc_id, and daily caps.
inline constexpr uint16_t kWorldSimPayloadFormatVersion = 8;

// The oldest format the encoder can still write. Older formats exist so save-compat tests can
// build a real v5 save instead of cutting bytes out of a v6 one (which broke as soon as another
// feature added a v6 field).
inline constexpr uint16_t kWorldSimOldestWritableFormatVersion = 5;

// Deterministic little-endian CRC32-verified snapshot codec for full 7-pillar WorldSimState.
// `format_version` writes an older format (kWorldSimOldestWritableFormatVersion..current), leaving
// out the fields that format doesn't carry; any other value returns an empty blob.
[[nodiscard]] std::vector<uint8_t> EncodeWorldSimSnapshot(
    const sim::WorldSimState& state,
    uint16_t format_version = kWorldSimPayloadFormatVersion);
[[nodiscard]] bool DecodeWorldSimSnapshot(
    const std::vector<uint8_t>& blob,
    sim::WorldSimState& out_state);

} // namespace neon::store
