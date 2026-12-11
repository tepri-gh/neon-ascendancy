#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "world_sim.hpp"

namespace neon::sim {

class TransitLedger;

// Pure C++20 read/resolve layer for V's in-world objectives (Milestone 2).
// The live runner in Night City (ContractRunnerSystem.reds) asks this layer what V is
// doing, how each objective is won, and hands outcomes back. It never spawns or reads
// the game; geometry comes from the garrison anchors in the plugin.
// Zero OS, SQLite, RED4ext, or game-engine dependencies.

// How V wins an objective in the world.
enum class ObjectiveMode : uint8_t {
  Battle = 0,      // AssaultSupport / NodeDefense: fight at the node until the linked battle resolves.
  Infiltrate = 1,  // Wiretap / Sabotage / Data heist / Scandal leak / Unrest: reach the terminal, hold the upload.
  Eliminate = 2,   // Assassinations: kill the node's garrison boss.
  Deliver = 3,     // SupplyRun / black-market drop: reach the node's staging curb.
  Stabilize = 4,   // LoyaltyStabilize: hold the node calm with no combat.
  // P-06: NCPD Criminal Bounty encounter on a non-node hustle site (pinned ID = 5).
  Bounty = 5,
  EliminateInformant = 6,  // Kill the node's marked informant while on site; the boss lives.
};

// Where the objective waypoint sits at the node.
enum class ObjectiveAnchor : uint8_t {
  Area = 0,           // Node centre: defend it, calm it.
  BossSeat = 1,       // Interior boss seat: the target to kill.
  Staging = 2,        // Approach curb: assault staging, supply drop.
  Terminal = 3,       // A seeded terminal spot (GarrisonNodeAnchors::terminal_spots): uploads, wipes.
  InformantPost = 4,  // The informant's off-duty post (GarrisonNodeAnchors::informant_post).
  // P-06: Non-node scanner_hustle site anchor (pinned ID = 5).
  HustleSite = 5,
};

// The verdict of a contract's linked sim battle, from the employer's side.
enum class BattleVerdict : uint8_t {
  None = 0,         // No linked battle (or unknown id).
  Pending = 1,      // Battle still active.
  EmployerWon = 2,
  EmployerLost = 3,
  Aborted = 4,
};

// One live objective: an accepted contract (contract_id > 0, op_id = its linked op, if any) or
// a standalone in-world covert op the player's faction launched (contract_id = 0, op_id > 0).
struct PlayerObjective {
  int32_t contract_id = 0;
  int32_t op_id = 0;
  ObjectiveMode mode = ObjectiveMode::Infiltrate;
  ObjectiveAnchor anchor = ObjectiveAnchor::BossSeat;
  int32_t node_id = 0;  // Resolved objective node, 0 when the world has no node for it.
  int32_t site_id = 0;  // P-06: Non-node hustle site_id when mode == ObjectiveMode::Bounty.
  int32_t sponsor_faction_id = 0;
  int32_t target_faction_id = 0;
  int32_t linked_battle_id = 0;
  int64_t reward_eddies = 0;
  // ContractKind of the job (for a standalone op, the contract kind that op maps to). The
  // runner picks its subtype-specific HUD copy from this.
  ContractKind subtype = ContractKind::CovertSabotage;
};

// P-06: Result of completing an in-world NCPD Criminal Bounty encounter (Option B flow).
struct BountyCompletionResult {
  bool ok = false;
  int64_t total_eddies = 0;
  int64_t base_eddies = 0;
  int64_t clear_bonus_eddies = 0;
  int32_t street_cred_xp = 0;
  int32_t attrition_drained = 0;
  bool own_faction_penalty = false;
  double performance_bonus = 0.0;
  std::string error;
};

// Result of an in-world completion. wallet_eddies is what the caller credits to V's real
// wallet; the sim keeps no pending copy of it.
struct InWorldCompletion {
  bool ok = false;
  int64_t wallet_eddies = 0;
  double performance_bonus = 0.0;
  std::string error;
};

// Board and XP use the same rating. Node size comes from the authored target.
[[nodiscard]] int32_t ContractDifficulty(const DynamicContract& contract, NodeSize size);

[[nodiscard]] ObjectiveMode ObjectiveModeForContract(ContractKind kind);
[[nodiscard]] ObjectiveMode ObjectiveModeForOp(CovertOpKind kind);
[[nodiscard]] ObjectiveAnchor ObjectiveAnchorForContract(ContractKind kind);
[[nodiscard]] ObjectiveAnchor ObjectiveAnchorForOp(CovertOpKind kind);

// Terminal spots for a node, best first, from a 4-tier fallback: (a) terminal-like devices within
// area_radius_m + 30 m of the area centre, (b) work / netrunner / console / tablet workspots inside
// the area, (c) the node's 'work' garrison posts, (d) the boss seat. Never empty.
[[nodiscard]] std::vector<GarrisonPoint> ComputeTerminalSpots(
    const GarrisonNodeAnchors& node,
    const std::vector<GarrisonPoint>& terminal_devices,
    const std::vector<GarrisonPoint>& work_spots);

// Where the informant idles: an off-duty post at least 8 m from the boss seat, else any off-duty
// post, else any post at least 8 m from the boss seat, else the area centre.
[[nodiscard]] GarrisonPoint ComputeInformantPost(const GarrisonNodeAnchors& node);

// The waypoint for an objective anchor at a node, falling back to the area centre when the node
// lacks that anchor. seed (the contract or op id) spreads jobs across a node's terminal spots.
[[nodiscard]] GarrisonPoint ResolveObjectivePoint(
    const GarrisonNodeAnchors& node, ObjectiveAnchor anchor, int32_t seed);

// The node V must reach. Uses target_node_id when it exists; otherwise the target faction's
// HQ node, then any node it controls. 0 means the objective has no place in the world.
[[nodiscard]] int32_t ResolveObjectiveNode(
    const WorldSimEngine& sim,
    const WorldSimState& state,
    int32_t target_node_id,
    int32_t target_faction_id);

// Accepted contracts in board order, then standalone in-world ops sponsored by
// player_faction_id that no accepted contract owns.
[[nodiscard]] std::vector<PlayerObjective> CollectPlayerObjectives(
    const WorldSimEngine& sim, const WorldSimState& state, int32_t player_faction_id);

[[nodiscard]] BattleVerdict JudgeContractBattle(const WorldSimState& state, int32_t contract_id);

// Completes an accepted contract from V's in-world run. The reward goes straight to V's
// wallet (returned), not to the pending Hub payout, so it is never paid twice. A contract
// that is not Accepted is rejected with no payout.
InWorldCompletion CompleteContractInWorld(
    const WorldSimEngine& sim,
    WorldSimState& state,
    int32_t contract_id,
    bool succeeded,
    bool discovered,
    int32_t game_seconds,
    WorldSimStepResult& out_events);

// P-06: Completes an accepted NCPD Criminal Bounty encounter with Option B clear bonus,
// Street Cred XP metadata, 72h site cooldown, and RecordHustleEncounterAttrition.
BountyCompletionResult CompleteBountyInWorld(
    const WorldSimEngine& sim,
    WorldSimState& state,
    int32_t contract_id,
    bool succeeded,
    bool full_site_clear,
    int32_t kills,
    int32_t game_seconds,
    WorldSimStepResult& out_events);

// Resolves a standalone in-world covert op with V's outcome. Rejects ops an accepted contract
// owns (those resolve through CompleteContractInWorld) and ops not held for V.
InWorldCompletion ResolvePlayerCovertOp(
    const WorldSimEngine& sim,
    WorldSimState& state,
    int32_t op_id,
    bool succeeded,
    bool discovered,
    int32_t game_seconds,
    WorldSimStepResult& out_events);

// True when battle_id must keep in_world_override while no live slice is active:
// either an Accepted player contract is linked to it, or a player raid convoy for
// it is queued (pending_player_raid_battle_id) or active in transit_ledger.
[[nodiscard]] bool IsBattleProtectedFromStaleOverrideClear(
    const WorldSimState& state,
    int32_t battle_id,
    int32_t pending_player_raid_battle_id = 0,
    const TransitLedger* transit_ledger = nullptr);

// Clears stale in_world_override flags on battles when no live assault slice is
// running, preserving any active battle still protected by an Accepted player
// contract or an inbound player raid convoy. Returns true if any battle changed.
bool ClearStaleBattleInWorldOverrides(
    WorldSimState& state,
    int32_t pending_player_raid_battle_id = 0,
    const TransitLedger* transit_ledger = nullptr);

}  // namespace neon::sim
