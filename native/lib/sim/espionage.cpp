#include "espionage.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>

namespace neon::sim {

namespace {

uint64_t SplitMix64(uint64_t x) {
  x += 0x9E3779B97F4A7C15ULL;
  x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
  x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31U);
}

size_t OpIndex(CovertOpKind k) {
  return static_cast<size_t>(k);
}

size_t TierIndex(ContractorTier t) {
  return static_cast<size_t>(t);
}

int32_t GetTechTierForCategory(const FactionTechTiers& t, TechCategory cat) {
  switch (cat) {
    case TechCategory::Weapons:
      return t.weapons_tier;
    case TechCategory::Cyberware:
      return t.cyberware_tier;
    case TechCategory::Vehicles:
      return t.vehicles_tier;
    case TechCategory::Drugs:
      return t.drugs_tier;
    case TechCategory::Robotics:
      return t.robotics_tier;
  }
  return 1;
}

} // namespace

const char* CovertOpKindName(CovertOpKind kind) {
  switch (kind) {
    case CovertOpKind::Wiretap:
      return "wiretap";
    case CovertOpKind::SabotageNode:
      return "sabotage_node";
    case CovertOpKind::StealResearch:
      return "steal_research";
    case CovertOpKind::FomentUnrest:
      return "foment_unrest";
    case CovertOpKind::LeakScandal:
      return "leak_scandal";
    case CovertOpKind::AssassinatePolitician:
      return "assassinate_politician";
    case CovertOpKind::AssassinateLieutenant:
      return "assassinate_lieutenant";
    case CovertOpKind::AssassinateLeader:
      return "assassinate_leader";
    case CovertOpKind::ReconSweep:
      return "recon_sweep";
    case CovertOpKind::EliminateInformant:
      return "eliminate_informant";
  }
  return "wiretap";
}

const char* ContractorTierName(ContractorTier tier) {
  switch (tier) {
    case ContractorTier::Street:
      return "street";
    case ContractorTier::Pro:
      return "pro";
    case ContractorTier::Legend:
      return "legend";
  }
  return "pro";
}

EspionageTunables DefaultEspionageTunables() {
  return EspionageTunables{};
}

EspionageEngine::EspionageEngine(EspionageTunables tunables) : tunables_(std::move(tunables)) {}

EspionageState EspionageEngine::CreateInitialState(uint64_t rng_seed) const {
  EspionageState st;
  st.rng_seed = rng_seed;
  return st;
}

double EspionageEngine::NextUnitRandom(EspionageState& state) const {
  state.rng_counter += 1;
  const uint64_t h = SplitMix64(state.rng_seed ^ (state.rng_counter * 0x9E3779B97F4A7C15ULL));
  return static_cast<double>(h >> 11U) * (1.0 / 9007199254740992.0);
}

SpyNetworkState* EspionageEngine::FindOrCreateNetwork(
    EspionageState& state, int32_t owner_faction_id, int32_t target_faction_id) const {
  if (owner_faction_id <= 0 || target_faction_id <= 0 || owner_faction_id == target_faction_id) {
    return nullptr;
  }
  for (auto& n : state.networks) {
    if (n.owner_faction_id == owner_faction_id && n.target_faction_id == target_faction_id) {
      return &n;
    }
  }
  state.networks.push_back(SpyNetworkState{owner_faction_id, target_faction_id, 0.0, 0});
  return &state.networks.back();
}

const CovertOpRecord* EspionageEngine::FindOpConst(const EspionageState& state, int32_t op_id) {
  for (const auto& o : state.ops) {
    if (o.op_id == op_id) {
      return &o;
    }
  }
  return nullptr;
}

const WiretapRecord* EspionageEngine::FindWiretapConst(
    const EspionageState& state, int32_t wiretap_id) {
  for (const auto& w : state.wiretaps) {
    if (w.wiretap_id == wiretap_id) {
      return &w;
    }
  }
  return nullptr;
}

double EspionageEngine::GetNetworkPenetration(
    const EspionageState& state,
    int32_t owner_faction_id,
    int32_t target_faction_id) const {
  for (const auto& n : state.networks) {
    if (n.owner_faction_id == owner_faction_id && n.target_faction_id == target_faction_id) {
      return n.penetration;
    }
  }
  return 0.0;
}

SpyVisibilityTier EspionageEngine::GetVisibilityTier(
    const EspionageState& state,
    int32_t owner_faction_id,
    int32_t target_faction_id) const {
  const double p = GetNetworkPenetration(state, owner_faction_id, target_faction_id);
  if (p >= tunables_.full_visibility_threshold) {
    return SpyVisibilityTier::Full;
  }
  if (p >= tunables_.operational_visibility_threshold) {
    return SpyVisibilityTier::Operational;
  }
  return SpyVisibilityTier::None;
}

double EspionageEngine::ComputeCounterIntelRating(
    const EspionageState& state,
    int32_t target_faction_id,
    int32_t attacker_faction_id,
    const EspionageExternalContext& ctx) const {
  const auto en_it = ctx.faction_espionage_nodes.find(target_faction_id);
  const auto nr_it = ctx.faction_total_netrunners.find(target_faction_id);
  const int32_t esp_nodes = (en_it != ctx.faction_espionage_nodes.end()) ? en_it->second : 0;
  const int32_t netrunners = (nr_it != ctx.faction_total_netrunners.end()) ? nr_it->second : 0;

  double base = tunables_.counter_intel_base +
                static_cast<double>(esp_nodes) * tunables_.counter_intel_per_espionage_node +
                static_cast<double>(netrunners) * tunables_.counter_intel_per_netrunner;

  auto mods = BuildFactionBaseModifiers(target_faction_id);
  if (const auto mit = ctx.extra_modifiers.find(target_faction_id);
      mit != ctx.extra_modifiers.end()) {
    mods.insert(mods.end(), mit->second.begin(), mit->second.end());
  }
  double rating = EvaluateModifier(ModifierTarget::PillarEspionageOutput, base, mods, 5.0);

  // Add heightened alert bonus if attacker was recently caught.
  for (const auto& n : state.networks) {
    if (n.owner_faction_id == attacker_faction_id && n.target_faction_id == target_faction_id &&
        n.alert_hours_remaining > 0) {
      rating += tunables_.alert_counter_intel_bonus;
      break;
    }
  }
  return rating;
}

double EspionageEngine::ComputeOffenseRating(
    int32_t sponsor_faction_id,
    const EspionageExternalContext& ctx) const {
  const auto en_it = ctx.faction_espionage_nodes.find(sponsor_faction_id);
  const auto nr_it = ctx.faction_total_netrunners.find(sponsor_faction_id);
  const int32_t esp_nodes = (en_it != ctx.faction_espionage_nodes.end()) ? en_it->second : 0;
  const int32_t netrunners = (nr_it != ctx.faction_total_netrunners.end()) ? nr_it->second : 0;

  const double base = tunables_.counter_intel_base +
                      static_cast<double>(esp_nodes) * tunables_.counter_intel_per_espionage_node +
                      static_cast<double>(netrunners) * tunables_.counter_intel_per_netrunner;
  auto mods = BuildFactionBaseModifiers(sponsor_faction_id);
  if (const auto mit = ctx.extra_modifiers.find(sponsor_faction_id);
      mit != ctx.extra_modifiers.end()) {
    mods.insert(mods.end(), mit->second.begin(), mit->second.end());
  }
  return EvaluateModifier(ModifierTarget::PillarEspionageOutput, base, mods, 5.0);
}

int32_t EspionageEngine::ComputeMaxConcurrentOps(
    int32_t faction_id,
    const EspionageExternalContext& ctx) const {
  const auto en_it = ctx.faction_espionage_nodes.find(faction_id);
  const int32_t esp_nodes = (en_it != ctx.faction_espionage_nodes.end()) ? en_it->second : 0;
  return std::min(
      tunables_.concurrent_max_slots,
      tunables_.concurrent_base_slots + esp_nodes * tunables_.concurrent_per_espionage_node);
}

int32_t EspionageEngine::CountActiveOps(const EspionageState& state, int32_t faction_id) const {
  int32_t count = 0;
  for (const auto& o : state.ops) {
    if (o.sponsor_faction_id == faction_id && o.status == CovertOpStatus::Active) {
      ++count;
    }
  }
  return count;
}

OpOddsPreview EspionageEngine::PreviewOpOdds(
    const EspionageState& state,
    const CovertOpRequest& req,
    const EspionageExternalContext& ctx) const {
  const auto& spec = tunables_.op_specs[OpIndex(req.kind)];
  const auto& tier = tunables_.contractor_tiers[TierIndex(req.contractor_tier)];

  const double offense = ComputeOffenseRating(req.sponsor_faction_id, ctx);
  const double defense =
      (req.target_faction_id > 0)
          ? ComputeCounterIntelRating(state, req.target_faction_id, req.sponsor_faction_id, ctx)
          : tunables_.counter_intel_base;
  const double net_bonus =
      (req.target_faction_id > 0)
          ? (GetNetworkPenetration(state, req.sponsor_faction_id, req.target_faction_id) / 100.0) * 0.25
          : 0.0;

  const double delta = (offense - defense) / 200.0;
  OpOddsPreview out;
  out.intel_cost = spec.intel_cost;
  out.eddies_cost = req.in_world_player_contract
                        ? 0
                        : static_cast<int64_t>(
                              std::llround(static_cast<double>(spec.eddies_cost) * tier.cost_mul));
  const auto dmul_it = ctx.city_discovery_chance_mul.find(req.sponsor_faction_id);
  const double city_disc_mul =
      (dmul_it != ctx.city_discovery_chance_mul.end() && dmul_it->second > 0.0) ? dmul_it->second
                                                                                 : 1.0;
  out.success_chance = std::clamp(spec.base_success + tier.success_bonus + net_bonus + delta, 0.05, 0.95);
  out.discovery_chance =
      std::clamp((spec.base_discovery + tier.discovery_bonus - delta * 0.8) * city_disc_mul, 0.05, 0.95);
  return out;
}

void EspionageEngine::AdjustNetworkPenetration(
    EspionageState& state,
    int32_t owner_faction_id,
    int32_t target_faction_id,
    double delta) const {
  if (auto* net = FindOrCreateNetwork(state, owner_faction_id, target_faction_id); net != nullptr) {
    net->penetration = std::clamp(net->penetration + delta, 0.0, 100.0);
  }
}

LaunchOpResult EspionageEngine::LaunchCovertOp(
    EspionageState& state,
    const CovertOpRequest& req,
    const EspionageExternalContext& ctx,
    int32_t game_seconds) const {
  LaunchOpResult res;
  if (req.sponsor_faction_id <= 0) {
    res.error = "invalid sponsor_faction_id";
    return res;
  }
  if (req.kind != CovertOpKind::AssassinatePolitician &&
      (req.target_faction_id <= 0 || req.target_faction_id == req.sponsor_faction_id)) {
    res.error = "invalid target_faction_id";
    return res;
  }
  if (CountActiveOps(state, req.sponsor_faction_id) >=
      ComputeMaxConcurrentOps(req.sponsor_faction_id, ctx)) {
    res.error = "faction reached maximum concurrent covert operations";
    return res;
  }

  // Operation-specific prerequisites.
  if (req.kind == CovertOpKind::AssassinateLeader) {
    const double pen = GetNetworkPenetration(state, req.sponsor_faction_id, req.target_faction_id);
    if (pen < tunables_.leader_assassination_min_network) {
      res.error = "leader assassination requires spy network >= 75";
      return res;
    }
  } else if (req.kind == CovertOpKind::StealResearch) {
    const auto sit = ctx.faction_tech_tiers.find(req.sponsor_faction_id);
    const auto tit = ctx.faction_tech_tiers.find(req.target_faction_id);
    const int32_t s_tier =
        (sit != ctx.faction_tech_tiers.end()) ? GetTechTierForCategory(sit->second, req.target_tech_category) : 1;
    const int32_t t_tier =
        (tit != ctx.faction_tech_tiers.end()) ? GetTechTierForCategory(tit->second, req.target_tech_category) : 1;
    if (t_tier <= s_tier) {
      res.error = "target faction does not hold a higher tech tier in this category";
      return res;
    }
  } else if ((req.kind == CovertOpKind::Wiretap || req.kind == CovertOpKind::ReconSweep ||
              req.kind == CovertOpKind::EliminateInformant) &&
             req.target_node_id <= 0) {
    res.error = "operation requires a valid target_node_id";
    return res;
  }

  const auto odds = PreviewOpOdds(state, req, ctx);
  const auto iit = ctx.faction_intel.find(req.sponsor_faction_id);
  const auto eit = ctx.faction_eddies.find(req.sponsor_faction_id);
  const double avail_intel = (iit != ctx.faction_intel.end()) ? iit->second : 0.0;
  const int64_t avail_eddies = (eit != ctx.faction_eddies.end()) ? eit->second : 0;

  if (avail_intel < odds.intel_cost) {
    res.error = "insufficient intel";
    return res;
  }
  if (avail_eddies < odds.eddies_cost) {
    res.error = "insufficient eddies";
    return res;
  }

  CovertOpRecord op;
  op.op_id = state.next_op_id++;
  op.kind = req.kind;
  op.sponsor_faction_id = req.sponsor_faction_id;
  op.target_faction_id = req.target_faction_id;
  op.target_node_id = req.target_node_id;
  op.target_bloc_id = req.target_bloc_id;
  op.target_tech_category = req.target_tech_category;
  op.target_party = req.target_party;
  op.contractor_tier = req.contractor_tier;
  op.in_world_player_contract = req.in_world_player_contract;
  op.hours_remaining = tunables_.op_specs[OpIndex(req.kind)].duration_hours;
  op.status = CovertOpStatus::Active;

  state.ops.push_back(op);

  res.ok = true;
  res.op_id = op.op_id;
  res.intel_cost = odds.intel_cost;
  res.eddies_cost = odds.eddies_cost;
  res.events.push_back(EspionageEvent{
      EspionageEventType::OpLaunched,
      game_seconds,
      op.op_id,
      op.sponsor_faction_id,
      op.target_faction_id,
      static_cast<int64_t>(op.kind),
  });
  return res;
}

void EspionageEngine::ApplyOpOutcome(
    EspionageState& state,
    CovertOpRecord& op,
    bool succeeded,
    bool discovered,
    int32_t game_seconds,
    std::vector<EspionageEvent>& out_events) const {
  op.status = succeeded ? CovertOpStatus::Succeeded : CovertOpStatus::Failed;
  op.discovered = discovered;
  op.hours_remaining = 0;

  out_events.push_back(EspionageEvent{
      EspionageEventType::OpResolved,
      game_seconds,
      op.op_id,
      op.sponsor_faction_id,
      op.target_faction_id,
      (succeeded ? 1 : 0) | (discovered ? 2 : 0),
  });

  if (discovered && op.target_faction_id > 0) {
    if (auto* net = FindOrCreateNetwork(state, op.sponsor_faction_id, op.target_faction_id);
        net != nullptr) {
      net->penetration = std::max(0.0, net->penetration - tunables_.discovery_network_burn);
      net->alert_hours_remaining = tunables_.discovery_alert_hours;
    }
    out_events.push_back(EspionageEvent{
        EspionageEventType::OpDiscovered,
        game_seconds,
        op.sponsor_faction_id,
        op.target_faction_id,
        static_cast<int32_t>(op.kind),
        0,
    });
  }

  if (!succeeded) {
    return;
  }

  switch (op.kind) {
    case CovertOpKind::Wiretap: {
      WiretapRecord wt;
      wt.wiretap_id = state.next_wiretap_id++;
      wt.owner_faction_id = op.sponsor_faction_id;
      wt.target_faction_id = op.target_faction_id;
      wt.node_id = op.target_node_id;
      wt.active = true;
      wt.detected_by_target = false;
      state.wiretaps.push_back(wt);
      AdjustNetworkPenetration(state, op.sponsor_faction_id, op.target_faction_id, 12.0);
      out_events.push_back(EspionageEvent{
          EspionageEventType::WiretapPlanted,
          game_seconds,
          wt.wiretap_id,
          wt.owner_faction_id,
          wt.node_id,
          wt.target_faction_id,
      });
      break;
    }
    case CovertOpKind::SabotageNode: {
      out_events.push_back(EspionageEvent{
          EspionageEventType::NodeSabotaged,
          game_seconds,
          op.target_node_id,
          op.target_faction_id,
          tunables_.sabotage_disruption_hours,
          static_cast<int64_t>(std::llround(tunables_.sabotage_strength_damage * 10000.0)),
      });
      break;
    }
    case CovertOpKind::StealResearch: {
      out_events.push_back(EspionageEvent{
          EspionageEventType::ResearchStolen,
          game_seconds,
          op.sponsor_faction_id,
          op.target_faction_id,
          static_cast<int32_t>(op.target_tech_category),
          static_cast<int64_t>(std::llround(tunables_.steal_research_points * 100.0)),
      });
      break;
    }
    case CovertOpKind::FomentUnrest: {
      out_events.push_back(EspionageEvent{
          EspionageEventType::UnrestFomented,
          game_seconds,
          op.target_node_id,
          op.target_faction_id,
          op.target_bloc_id,
          static_cast<int64_t>(std::llround(tunables_.foment_node_loyalty_hit * 100.0)),
      });
      break;
    }
    case CovertOpKind::LeakScandal: {
      out_events.push_back(EspionageEvent{
          EspionageEventType::ScandalLeaked,
          game_seconds,
          op.target_faction_id,
          static_cast<int32_t>(op.target_party),
          tunables_.leak_scandal_market_shock_bp,
          static_cast<int64_t>(std::llround(tunables_.leak_scandal_city_hall_penalty * 100.0)),
      });
      break;
    }
    case CovertOpKind::AssassinatePolitician: {
      out_events.push_back(EspionageEvent{
          EspionageEventType::PoliticianHitExecuted,
          game_seconds,
          static_cast<int32_t>(op.target_party),
          op.sponsor_faction_id,
          discovered ? 1 : 0,
          0,
      });
      break;
    }
    case CovertOpKind::AssassinateLieutenant: {
      out_events.push_back(EspionageEvent{
          EspionageEventType::LieutenantHitExecuted,
          game_seconds,
          op.target_node_id,
          op.target_faction_id,
          op.target_bloc_id,
          0,
      });
      break;
    }
    case CovertOpKind::AssassinateLeader: {
      out_events.push_back(EspionageEvent{
          EspionageEventType::LeaderHitExecuted,
          game_seconds,
          op.target_faction_id,
          op.sponsor_faction_id,
          discovered ? 1 : 0,
          0,
      });
      break;
    }
    case CovertOpKind::ReconSweep: {
      AdjustNetworkPenetration(
          state, op.sponsor_faction_id, op.target_faction_id, tunables_.recon_network_gain);
      out_events.push_back(EspionageEvent{
          EspionageEventType::ReconCompleted,
          game_seconds,
          op.target_node_id,
          op.sponsor_faction_id,
          op.target_faction_id,
          static_cast<int64_t>(std::llround(tunables_.recon_network_gain * 100.0)),
      });
      break;
    }
    case CovertOpKind::EliminateInformant: {
      AdjustNetworkPenetration(
          state, op.sponsor_faction_id, op.target_faction_id, tunables_.informant_network_gain);
      out_events.push_back(EspionageEvent{
          EspionageEventType::InformantEliminated,
          game_seconds,
          op.target_node_id,
          op.target_faction_id,
          tunables_.informant_compromised_hours,
          static_cast<int64_t>(std::llround(tunables_.informant_strength_damage * 10000.0)),
      });
      break;
    }
  }
}

bool EspionageEngine::ResolveInWorldOp(
    EspionageState& state,
    int32_t op_id,
    bool succeeded,
    bool discovered,
    int32_t game_seconds,
    std::vector<EspionageEvent>& out_events) const {
  for (auto& op : state.ops) {
    if (op.op_id == op_id && op.status == CovertOpStatus::Active) {
      ApplyOpOutcome(state, op, succeeded, discovered, game_seconds, out_events);
      return true;
    }
  }
  return false;
}

bool EspionageEngine::SetOpInWorldPlayerContract(
    EspionageState& state,
    int32_t op_id,
    bool in_world) const {
  for (auto& op : state.ops) {
    if (op.op_id == op_id && op.status == CovertOpStatus::Active) {
      op.in_world_player_contract = in_world;
      return true;
    }
  }
  return false;
}

bool EspionageEngine::PurgeWiretap(
    EspionageState& state,
    int32_t wiretap_id,
    int32_t game_seconds,
    std::vector<EspionageEvent>& out_events) const {
  for (auto& w : state.wiretaps) {
    if (w.wiretap_id == wiretap_id && w.active) {
      w.active = false;
      out_events.push_back(EspionageEvent{
          EspionageEventType::WiretapPurged,
          game_seconds,
          w.wiretap_id,
          w.owner_faction_id,
          w.node_id,
          w.target_faction_id,
      });
      return true;
    }
  }
  return false;
}

void EspionageEngine::StepHour(
    EspionageState& state,
    int32_t game_seconds,
    const EspionageExternalContext& ctx,
    std::vector<EspionageEvent>& out_events) const {
  for (auto& n : state.networks) {
    if (n.alert_hours_remaining > 0) {
      n.alert_hours_remaining -= 1;
    }
  }

  for (auto& op : state.ops) {
    if (op.status != CovertOpStatus::Active || op.in_world_player_contract) {
      continue;
    }
    if (op.hours_remaining > 0) {
      op.hours_remaining -= 1;
    }
    if (op.hours_remaining == 0) {
      CovertOpRequest req;
      req.kind = op.kind;
      req.sponsor_faction_id = op.sponsor_faction_id;
      req.target_faction_id = op.target_faction_id;
      req.target_node_id = op.target_node_id;
      req.target_bloc_id = op.target_bloc_id;
      req.target_tech_category = op.target_tech_category;
      req.target_party = op.target_party;
      req.contractor_tier = op.contractor_tier;

      const auto odds = PreviewOpOdds(state, req, ctx);
      const bool succeeded = NextUnitRandom(state) < odds.success_chance;
      const bool discovered = NextUnitRandom(state) < odds.discovery_chance;
      ApplyOpOutcome(state, op, succeeded, discovered, game_seconds, out_events);
    }
  }
}

void EspionageEngine::StepDay(
    EspionageState& state,
    int32_t game_seconds,
    const EspionageExternalContext& ctx,
    std::vector<EspionageEvent>& out_events) const {
  std::unordered_set<uint64_t> active_tap_pairs;

  // 1. Persistent wiretaps: passive network gain + daily Counter-Intel sweep detection.
  for (auto& w : state.wiretaps) {
    if (!w.active) {
      continue;
    }
    const auto cit = ctx.node_controller.find(w.node_id);
    if (cit != ctx.node_controller.end() && cit->second != w.target_faction_id) {
      // Node changed hands -> wiretap becomes stale/inactive cleanly.
      w.active = false;
      continue;
    }

    AdjustNetworkPenetration(
        state, w.owner_faction_id, w.target_faction_id, tunables_.wiretap_daily_network_gain);
    const uint64_t key =
        (static_cast<uint64_t>(static_cast<uint32_t>(w.owner_faction_id)) << 32U) |
        static_cast<uint32_t>(w.target_faction_id);
    active_tap_pairs.insert(key);

    if (!w.detected_by_target) {
      const double ci = ComputeCounterIntelRating(state, w.target_faction_id, w.owner_faction_id, ctx);
      const double detect_chance =
          std::clamp(tunables_.wiretap_base_daily_detect_chance * (ci / 30.0), 0.01, 0.35);
      if (NextUnitRandom(state) < detect_chance) {
        w.detected_by_target = true;
        out_events.push_back(EspionageEvent{
            EspionageEventType::WiretapDetected,
            game_seconds,
            w.wiretap_id,
            w.owner_faction_id,
            w.node_id,
            w.target_faction_id,
        });
      }
    }
  }

  // 2. Gentle daily decay on idle spy networks (those without active wiretaps).
  for (auto& n : state.networks) {
    const uint64_t key =
        (static_cast<uint64_t>(static_cast<uint32_t>(n.owner_faction_id)) << 32U) |
        static_cast<uint32_t>(n.target_faction_id);
    if (active_tap_pairs.find(key) == active_tap_pairs.end() && n.penetration > 0.0) {
      n.penetration = std::max(0.0, n.penetration - tunables_.daily_idle_decay);
    }
  }
}

void EspionageEngine::StepWeek(
    EspionageState& state,
    int32_t game_seconds,
    std::vector<EspionageEvent>& out_events) const {
  std::unordered_map<int32_t, int32_t> active_ops;
  std::unordered_map<int32_t, int32_t> active_taps;
  std::unordered_set<int32_t> fids;

  for (const auto& o : state.ops) {
    if (o.status == CovertOpStatus::Active) {
      active_ops[o.sponsor_faction_id] += 1;
      fids.insert(o.sponsor_faction_id);
    }
  }
  for (const auto& w : state.wiretaps) {
    if (w.active) {
      active_taps[w.owner_faction_id] += 1;
      fids.insert(w.owner_faction_id);
    }
  }

  std::vector<int32_t> sorted(fids.begin(), fids.end());
  std::sort(sorted.begin(), sorted.end());
  for (int32_t fid : sorted) {
    out_events.push_back(EspionageEvent{
        EspionageEventType::WeeklyEspionageSummary,
        game_seconds,
        fid,
        active_ops[fid],
        active_taps[fid],
        0,
    });
  }
}

} // namespace neon::sim
