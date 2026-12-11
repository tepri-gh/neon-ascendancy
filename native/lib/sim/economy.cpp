#include "economy.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace neon::sim {

namespace {

uint64_t PackFactionPair(int32_t a, int32_t b) {
  const uint32_t lo = static_cast<uint32_t>(std::min(a, b));
  const uint32_t hi = static_cast<uint32_t>(std::max(a, b));
  return (static_cast<uint64_t>(lo) << 32U) | static_cast<uint64_t>(hi);
}

size_t SizeIndex(NodeSize size) {
  switch (size) {
    case NodeSize::Small:
      return 0;
    case NodeSize::Medium:
      return 1;
    case NodeSize::Large:
      return 2;
    case NodeSize::VeryLarge:
      return 3;
  }
  return 0;
}

size_t TypeIndex(NodeType type) {
  switch (type) {
    case NodeType::Economy:
      return 0;
    case NodeType::Espionage:
      return 1;
    case NodeType::Tech:
      return 2;
    case NodeType::Military:
      return 3;
  }
  return 0;
}

size_t CategoryIndex(TechCategory cat) {
  switch (cat) {
    case TechCategory::Weapons:
      return 0;
    case TechCategory::Cyberware:
      return 1;
    case TechCategory::Vehicles:
      return 2;
    case TechCategory::Drugs:
      return 3;
    case TechCategory::Robotics:
      return 4;
  }
  return 0;
}

TechCategory CategoryFromIndex(size_t idx) {
  switch (idx) {
    case 0:
      return TechCategory::Weapons;
    case 1:
      return TechCategory::Cyberware;
    case 2:
      return TechCategory::Vehicles;
    case 3:
      return TechCategory::Drugs;
    case 4:
      return TechCategory::Robotics;
    default:
      return TechCategory::Weapons;
  }
}

size_t RelationIndex(RelationLevel rel) {
  switch (rel) {
    case RelationLevel::Hostile:
      return 0;
    case RelationLevel::Neutral:
      return 1;
    case RelationLevel::Friendly:
      return 2;
    case RelationLevel::Allied:
      return 3;
  }
  return 1;
}

size_t RankIndex(PlayerRank rank) {
  switch (rank) {
    case PlayerRank::None:
      return 0;
    case PlayerRank::Grunt:
      return 1;
    case PlayerRank::Enforcer:
      return 2;
    case PlayerRank::Lieutenant:
      return 3;
    case PlayerRank::SubLeader:
      return 4;
    case PlayerRank::Leader:
      return 5;
  }
  return 0;
}

int32_t ClampTier(int32_t tier) {
  return std::clamp(tier, kMinFactionFieldedTier, kMaxFactionFieldedTier);
}

int32_t DefaultStreamBaseForNodeType(NodeType type) {
  switch (type) {
    case NodeType::Economy:
      return 1200;
    case NodeType::Espionage:
      return 950;
    case NodeType::Tech:
      return 1050;
    case NodeType::Military:
      return 850;
  }
  return 1000;
}

int32_t DefaultManpowerForSize(NodeSize size) {
  switch (size) {
    case NodeSize::Small:
      return 8;
    case NodeSize::Medium:
      return 16;
    case NodeSize::Large:
      return 24;
    case NodeSize::VeryLarge:
      return 32;
  }
  return 8;
}

} // namespace

void EconomyExternalContext::SetRelation(int32_t faction_a, int32_t faction_b, RelationLevel level) {
  if (faction_a == faction_b) {
    return;
  }
  relations[PackFactionPair(faction_a, faction_b)] = level;
}

RelationLevel EconomyExternalContext::GetRelation(int32_t faction_a, int32_t faction_b) const {
  if (faction_a == faction_b) {
    return RelationLevel::Allied;
  }
  if (faction_a == kScavFactionId || faction_b == kScavFactionId) {
    return RelationLevel::Hostile;
  }
  const auto it = relations.find(PackFactionPair(faction_a, faction_b));
  if (it != relations.end()) {
    return it->second;
  }
  return RelationLevel::Neutral;
}

EconomyTunables DefaultEconomyTunables() {
  return EconomyTunables{};
}

std::vector<RevenueStreamDef> DefaultRevenueStreamDefs() {
  return {
      {"sex_work", 1100, Pillar::Culture, 1.0, std::nullopt},
      {"gambling", 1350, std::nullopt, 0.0, std::nullopt},
      {"drugs", 1200, Pillar::Technology, 0.5, TechCategory::Drugs},
      {"arms", 1150, Pillar::Military, 0.5, TechCategory::Weapons},
      {"cyberware", 1250, Pillar::Technology, 1.0, TechCategory::Cyberware},
      {"braindance", 1150, Pillar::Culture, 1.0, std::nullopt},
      {"protection", 950, Pillar::Politics, 0.5, std::nullopt},
      {"vehicles_chop", 1050, Pillar::Technology, 0.5, TechCategory::Vehicles},
      {"smuggling", 1200, Pillar::Espionage, 0.5, std::nullopt},
      {"fixer_brokerage", 1100, Pillar::Espionage, 1.0, std::nullopt},
      {"security_services", 1150, Pillar::Military, 1.0, TechCategory::Weapons},
      {"manufacturing", 1250, Pillar::Technology, 1.0, TechCategory::Weapons},
      {"rnd", 1000, Pillar::Technology, 2.0, TechCategory::Robotics},
      {"energy", 1350, Pillar::Technology, 0.5, std::nullopt},
      {"real_estate", 1300, Pillar::Politics, 1.0, std::nullopt},
      {"retail", 950, Pillar::Culture, 0.5, std::nullopt},
      {"food_drink", 900, Pillar::Culture, 1.0, std::nullopt},
      {"media", 1100, Pillar::Espionage, 1.0, std::nullopt},
      {"agriculture", 1050, Pillar::Technology, 0.5, TechCategory::Drugs},
      {"logistics", 1250, std::nullopt, 0.0, TechCategory::Vehicles},
      {"finance", 1500, Pillar::Politics, 1.0, std::nullopt},
      {"hospitality", 1150, Pillar::Culture, 1.0, std::nullopt},
      {"education", 850, Pillar::Technology, 1.0, std::nullopt},
      {"netrunning", 1050, Pillar::Espionage, 2.0, TechCategory::Robotics},
      {"information", 1100, Pillar::Espionage, 1.5, std::nullopt},
      {"mercenary", 1050, Pillar::Military, 1.0, std::nullopt},
      {"funeral", 900, Pillar::Culture, 1.0, std::nullopt},
  };
}

std::vector<BranchBudgetDef> DefaultBranchBudgetDefs() {
  return {
      {20, 60000, 25000, 120000, 0.50}, // Arasaka
      {21, 55000, 22000, 110000, 0.50}, // Militech
      {22, 38000, 15000, 75000, 0.50},  // Kang Tao
      {23, 32000, 12000, 65000, 0.45},  // Biotechnica
      {43, 35000, 14000, 70000, 0.45},  // Petrochem
      {50, 40000, 15000, 75000, 0.40},  // NCPD
  };
}

EconomyEngine::EconomyEngine(EconomyDefs defs) : defs_(std::move(defs)) {
  if (defs_.revenue_streams.empty()) {
    defs_.revenue_streams = DefaultRevenueStreamDefs();
  }
  if (defs_.branch_budgets.empty()) {
    defs_.branch_budgets = DefaultBranchBudgetDefs();
  }
  if (defs_.special_tech.tracks.empty()) {
    defs_.special_tech = DefaultSpecialTechDefs();
  }
  for (size_t i = 0; i < defs_.revenue_streams.size(); ++i) {
    stream_index_[defs_.revenue_streams[i].code] = i;
  }
  for (size_t i = 0; i < defs_.branch_budgets.size(); ++i) {
    branch_index_[defs_.branch_budgets[i].faction_id] = i;
  }
  for (size_t i = 0; i < defs_.nodes.size(); ++i) {
    node_index_[defs_.nodes[i].node_id] = i;
  }
}

const RevenueStreamDef* EconomyEngine::FindStreamDef(const std::string& code) const {
  const auto it = stream_index_.find(code);
  return (it != stream_index_.end()) ? &defs_.revenue_streams[it->second] : nullptr;
}

const BranchBudgetDef* EconomyEngine::FindBranchDef(int32_t faction_id) const {
  const auto it = branch_index_.find(faction_id);
  return (it != branch_index_.end()) ? &defs_.branch_budgets[it->second] : nullptr;
}

const EconomyNodeDef* EconomyEngine::FindNodeDef(int32_t node_id) const {
  const auto it = node_index_.find(node_id);
  return (it != node_index_.end()) ? &defs_.nodes[it->second] : nullptr;
}

const FactionEconomy* EconomyEngine::FindFactionConst(const EconomyState& state, int32_t faction_id) {
  for (const auto& f : state.factions) {
    if (f.faction_id == faction_id) {
      return &f;
    }
  }
  return nullptr;
}

FactionEconomy* EconomyEngine::FindFaction(EconomyState& state, int32_t faction_id) {
  for (auto& f : state.factions) {
    if (f.faction_id == faction_id) {
      return &f;
    }
  }
  return nullptr;
}

const NodeEconomyRuntime* EconomyEngine::FindNodeConst(const EconomyState& state, int32_t node_id) {
  for (const auto& n : state.nodes) {
    if (n.node_id == node_id) {
      return &n;
    }
  }
  return nullptr;
}

NodeEconomyRuntime* EconomyEngine::FindNode(EconomyState& state, int32_t node_id) {
  for (auto& n : state.nodes) {
    if (n.node_id == node_id) {
      return &n;
    }
  }
  return nullptr;
}

EconomyState EconomyEngine::CreateInitialState(
    int32_t start_game_seconds,
    const std::vector<int32_t>& faction_ids,
    const std::unordered_map<int32_t, FactionTechTiers>& starting_tech,
    const std::vector<NodeEconomyRuntime>& initial_nodes) const {
  EconomyState st;
  st.clock.last_processed_seconds = start_game_seconds;
  st.nodes = initial_nodes;
  for (auto& n : st.nodes) {
    n.netrunner_count = std::max(1, n.netrunner_count);
    n.garrison_strength = std::clamp(n.garrison_strength, 0.0, 1.0);
    n.loyalty = std::clamp(n.loyalty, 0.0, 100.0);
    n.loyalty_spending_eddies = std::max<int64_t>(0, n.loyalty_spending_eddies);
    n.disruption_hours = std::max(0, n.disruption_hours);
    n.intel_compromised_hours = std::max(0, n.intel_compromised_hours);
  }

  std::vector<int32_t> sorted_fids = faction_ids;
  std::sort(sorted_fids.begin(), sorted_fids.end());
  sorted_fids.erase(std::unique(sorted_fids.begin(), sorted_fids.end()), sorted_fids.end());

  st.factions.reserve(sorted_fids.size());
  for (int32_t fid : sorted_fids) {
    FactionEconomy fac;
    fac.faction_id = fid;

    const auto tech_it = starting_tech.find(fid);
    if (tech_it != starting_tech.end()) {
      fac.tech_tier[0] = ClampTier(tech_it->second.weapons_tier);
      fac.tech_tier[1] = ClampTier(tech_it->second.cyberware_tier);
      fac.tech_tier[2] = ClampTier(tech_it->second.vehicles_tier);
      fac.tech_tier[3] = ClampTier(tech_it->second.drugs_tier);
      fac.tech_tier[4] = ClampTier(tech_it->second.robotics_tier);
    }
    fac.fielded_tier = fac.tech_tier;
    if (const auto* sp_track = FindSpecialTrackForFaction(defs_.special_tech, fid);
        sp_track != nullptr) {
      fac.special_track_code = sp_track->track_code;
    }
    fac.special_tech_tier = 0;
    fac.special_funded_tier = 0;
    fac.special_research_progress = 0.0;
    fac.research_focus_special = false;
    fac.special_tech_unlocked = false;

    // Seed initial manpower and base daily intel from held nodes so day-0 operations are live.
    int32_t initial_manpower = 0;
    int32_t held_nodes = 0;
    double daily_base_intel = 0.0;
    for (const auto& n : st.nodes) {
      if (n.controller_faction_id == fid) {
        ++held_nodes;
        const auto* ndef = FindNodeDef(n.node_id);
        initial_manpower += (ndef != nullptr) ? DefaultManpowerForSize(ndef->size) : 12;
        double node_intel = static_cast<double>(std::max(1, n.netrunner_count)) *
                            defs_.tunables.intel_per_netrunner;
        if (ndef != nullptr) {
          const double size_mul = defs_.tunables.node_size_income_mul[SizeIndex(ndef->size)];
          if (ndef->type == NodeType::Espionage) {
            node_intel += defs_.tunables.espionage_base_daily_intel * size_mul;
          }
          for (const auto& sc : ndef->revenue_streams) {
            const auto* sdef = FindStreamDef(sc);
            if (sdef != nullptr && sdef->pillar_bonus.has_value() &&
                *sdef->pillar_bonus == Pillar::Espionage) {
              node_intel += sdef->pillar_points;
            }
          }
        }
        daily_base_intel += node_intel;
      }
    }
    fac.active_manpower = initial_manpower;
    fac.intel = std::clamp(20.0 + daily_base_intel * 2.0, 25.0, 75.0);

    // Seed starting materiel at each category's initial fielded tier (proportional to manpower).
    const int32_t base_stock = std::max(8, initial_manpower / 2);
    for (size_t c = 0; c < kTechCategoryCount; ++c) {
      const int32_t t = fac.tech_tier[c];
      if (c == CategoryIndex(TechCategory::Robotics) && t <= 1) {
        continue; // T1 robotics = no drones/mechs.
      }
      fac.materiel_stock[c][static_cast<size_t>(t - 1)] = base_stock;
    }

    // Seed branch budget for corporations / NCPD and 1 week of starting cash reserve.
    const auto* bdef = FindBranchDef(fid);
    if (bdef != nullptr) {
      fac.has_branch_budget = true;
      fac.current_weekly_subsidy = bdef->base_weekly_subsidy;
      fac.eddies = bdef->base_weekly_subsidy;
    } else {
      fac.eddies = std::max<int64_t>(10000, static_cast<int64_t>(held_nodes) * 5000);
    }

    st.factions.push_back(std::move(fac));
  }

  // Evaluate initial supply chokepoints silently on day 0.
  EconomyExternalContext empty_ctx;
  std::vector<EconomyEvent> ignored;
  RefreshSupplyChokepoints(st, empty_ctx, start_game_seconds, ignored);
  RecomputeFieldedTiers(st, empty_ctx, start_game_seconds, ignored);
  return st;
}

std::vector<ModifierEntry> EconomyEngine::ResolveFactionModifiers(
    int32_t faction_id,
    const EconomyExternalContext& ctx) const {
  auto mods = BuildFactionBaseModifiers(
      faction_id,
      defs_.tunables.arch_strength_mul,
      defs_.tunables.arch_weakness_mul,
      defs_.tunables.faction_strength_mul,
      defs_.tunables.faction_weakness_mul);
  const auto it = ctx.extra_modifiers.find(faction_id);
  if (it != ctx.extra_modifiers.end()) {
    mods.insert(mods.end(), it->second.begin(), it->second.end());
  }
  return mods;
}

int32_t EconomyEngine::CountActiveLogisticsNodes(
    const EconomyState& state,
    int32_t faction_id) const {
  int32_t count = 0;
  for (const auto& n : state.nodes) {
    if (n.controller_faction_id != faction_id || n.disruption_hours > 0) {
      continue;
    }
    const auto* ndef = FindNodeDef(n.node_id);
    if (ndef != nullptr && ndef->is_logistics) {
      ++count;
    }
  }
  return count;
}

bool EconomyEngine::HasActiveLogisticsAccessDeal(
    const EconomyState& state,
    int32_t faction_id,
    const EconomyExternalContext& ctx) const {
  for (const auto& d : state.deals) {
    if (d.state != DealState::Active || d.good_kind != DealGoodKind::LogisticsAccess ||
        d.buyer_faction_id != faction_id) {
      continue;
    }
    const RelationLevel rel = ctx.GetRelation(faction_id, d.seller_faction_id);
    if ((rel == RelationLevel::Friendly || rel == RelationLevel::Allied) &&
        CountActiveLogisticsNodes(state, d.seller_faction_id) > 0) {
      return true;
    }
  }
  return false;
}

double EconomyEngine::ComputeProductionDiscount(
    const EconomyState& state,
    int32_t faction_id,
    TechCategory category) const {
  int32_t matching_nodes = 0;
  for (const auto& n : state.nodes) {
    if (n.controller_faction_id != faction_id) {
      continue;
    }
    const auto* ndef = FindNodeDef(n.node_id);
    if (ndef == nullptr) {
      continue;
    }
    bool matches = false;
    for (const auto& sc : ndef->revenue_streams) {
      const auto* sdef = FindStreamDef(sc);
      if (sdef != nullptr && sdef->discount_category.has_value() &&
          *sdef->discount_category == category) {
        matches = true;
        break;
      }
    }
    if (matches) {
      ++matching_nodes;
    }
  }
  const double raw = static_cast<double>(matching_nodes) * defs_.tunables.production_node_discount_step;
  return std::min(defs_.tunables.production_node_discount_cap, raw);
}

int32_t EconomyEngine::ComputeAccessTier(
    const EconomyState& state,
    int32_t faction_id,
    TechCategory category,
    const EconomyExternalContext& ctx) const {
  const auto* fac = FindFactionConst(state, faction_id);
  if (fac == nullptr) {
    return 1;
  }
  const size_t c = CategoryIndex(category);
  const auto profile = GetFactionPillarProfile(faction_id);

  // Corporations have global off-map supply access up to their own tech tier.
  // Non-corps have self-access up to min(tech_tier, 3) unless lifted by alliances or trade deals.
  int32_t access = (profile.archetype == FactionArchetype::Corporation)
                       ? fac->tech_tier[c]
                       : std::min(fac->tech_tier[c], 3);

  // Military/diplomatic alliances unlock trade access up to the ally's tech tier
  // (e.g. Tyger Claws allied with Arasaka can field T5 weapons once researched/purchased).
  for (const auto& other : state.factions) {
    if (other.faction_id == faction_id) {
      continue;
    }
    const RelationLevel rel = ctx.GetRelation(faction_id, other.faction_id);
    if (rel == RelationLevel::Allied) {
      access = std::max(access, other.tech_tier[c]);
    } else if (rel == RelationLevel::Friendly) {
      access = std::max(access, std::min(4, other.tech_tier[c]));
    }
  }

  // Active recurring materiel deals explicitly grant access up to the contracted tier.
  for (const auto& d : state.deals) {
    if (d.state == DealState::Active && d.good_kind == DealGoodKind::Materiel &&
        d.buyer_faction_id == faction_id && d.good_category == category) {
      access = std::max(access, ClampTier(d.good_tier));
    }
  }

  return ClampTier(access);
}

int32_t EconomyEngine::ComputeFieldedTier(
    const EconomyState& state,
    int32_t faction_id,
    TechCategory category,
    const EconomyExternalContext& ctx) const {
  const auto* fac = FindFactionConst(state, faction_id);
  if (fac == nullptr) {
    return 1;
  }
  const int32_t tech = fac->tech_tier[CategoryIndex(category)];
  const int32_t access = ComputeAccessTier(state, faction_id, category, ctx);
  return ClampTier(std::min(tech, access));
}

int64_t EconomyEngine::ComputeMaterielUnitPrice(
    const EconomyState& state,
    int32_t buyer_faction_id,
    int32_t seller_faction_id,
    TechCategory category,
    int32_t tier,
    const EconomyExternalContext& ctx) const {
  const size_t c = CategoryIndex(category);
  const size_t t = static_cast<size_t>(ClampTier(tier) - 1);
  const int64_t base = defs_.tunables.materiel_unit_prices[c][t];
  if (base <= 0) {
    return 0;
  }

  const auto* buyer = FindFactionConst(state, buyer_faction_id);
  const auto mods = ResolveFactionModifiers(buyer_faction_id, ctx);

  const double discount = ComputeProductionDiscount(state, buyer_faction_id, category);
  const double chokepoint_mul = (buyer != nullptr && buyer->has_supply_chokepoint)
                                    ? defs_.tunables.chokepoint_materiel_cost_mul
                                    : 1.0;

  const RelationLevel rel =
      (seller_faction_id > 0) ? ctx.GetRelation(buyer_faction_id, seller_faction_id) : RelationLevel::Neutral;
  const double rel_mul = defs_.tunables.relation_price_mul[RelationIndex(rel)];
  double hostile_mul = 1.0;
  if (rel == RelationLevel::Hostile) {
    hostile_mul = EvaluateModifier(
        ModifierTarget::TradeHostilePenalty,
        defs_.tunables.hostile_trade_penalty_mul,
        mods,
        1.0);
  }

  const double cost_mod = EvaluateModifier(ModifierTarget::MaterielCostMul, 1.0, mods, 0.25);
  const double raw = static_cast<double>(base) * (1.0 - discount) * chokepoint_mul * rel_mul *
                     hostile_mul * cost_mod;
  return std::max<int64_t>(1, static_cast<int64_t>(std::llround(raw)));
}

int64_t EconomyEngine::ComputeDealPrice(
    const EconomyState& state,
    const DealRecord& deal,
    const EconomyExternalContext& ctx) const {
  const int32_t qty = std::max(1, deal.quantity);
  if (deal.good_kind == DealGoodKind::Materiel) {
    return ComputeMaterielUnitPrice(
               state,
               deal.buyer_faction_id,
               deal.seller_faction_id,
               deal.good_category,
               deal.good_tier,
               ctx) *
           static_cast<int64_t>(qty);
  }

  int64_t base = 0;
  switch (deal.good_kind) {
    case DealGoodKind::Intel:
      base = defs_.tunables.base_price_intel_per_unit * static_cast<int64_t>(qty);
      break;
    case DealGoodKind::Manpower:
      base = defs_.tunables.base_price_manpower_per_unit * static_cast<int64_t>(qty);
      break;
    case DealGoodKind::Protection:
      base = defs_.tunables.base_price_protection_weekly * static_cast<int64_t>(qty);
      break;
    case DealGoodKind::LogisticsAccess:
      base = defs_.tunables.base_price_logistics_access_weekly;
      break;
    case DealGoodKind::NodeTransfer: {
      const auto* ndef = FindNodeDef(deal.good_ref_id);
      const int32_t inf = (ndef != nullptr) ? ComputeNodeInfluence(ndef->size, ndef->is_hq) : 1;
      base = defs_.tunables.base_price_node_per_influence * static_cast<int64_t>(inf);
      break;
    }
    case DealGoodKind::TitleTransfer: {
      const auto* ndef = FindNodeDef(deal.good_ref_id);
      const int32_t inf = (ndef != nullptr) ? ComputeNodeInfluence(ndef->size, ndef->is_hq) : 1;
      base = defs_.tunables.base_price_title_per_influence * static_cast<int64_t>(inf);
      break;
    }
    case DealGoodKind::Materiel:
      break;
  }

  const auto mods = ResolveFactionModifiers(deal.buyer_faction_id, ctx);
  const RelationLevel rel = (deal.seller_faction_id > 0)
                                ? ctx.GetRelation(deal.buyer_faction_id, deal.seller_faction_id)
                                : RelationLevel::Neutral;
  const double rel_mul = defs_.tunables.relation_price_mul[RelationIndex(rel)];
  double hostile_mul = 1.0;
  if (rel == RelationLevel::Hostile) {
    hostile_mul = EvaluateModifier(
        ModifierTarget::TradeHostilePenalty,
        defs_.tunables.hostile_trade_penalty_mul,
        mods,
        1.0);
  }
  return std::max<int64_t>(1, static_cast<int64_t>(std::llround(static_cast<double>(base) * rel_mul * hostile_mul)));
}

int64_t EconomyEngine::ComputeNodeDailyIncome(
    const EconomyState& state,
    int32_t node_id,
    const EconomyExternalContext& ctx) const {
  const auto* node = FindNodeConst(state, node_id);
  const auto* ndef = FindNodeDef(node_id);
  if (node == nullptr || ndef == nullptr || node->controller_faction_id <= 0) {
    return 0;
  }

  double stream_sum = 0.0;
  for (const auto& sc : ndef->revenue_streams) {
    const auto* sdef = FindStreamDef(sc);
    if (sdef != nullptr) {
      stream_sum += static_cast<double>(sdef->base_eddies_per_day);
    }
  }
  if (stream_sum <= 0.0) {
    stream_sum = static_cast<double>(DefaultStreamBaseForNodeType(ndef->type));
  }

  const double size_mul = defs_.tunables.node_size_income_mul[SizeIndex(ndef->size)];
  const double multi_mul = ndef->is_multi_type ? defs_.tunables.node_multi_type_mul : 1.0;
  const bool has_title = (node->title_faction_id == node->controller_faction_id);
  const double title_mul =
      has_title ? defs_.tunables.titled_income_mul : defs_.tunables.untitled_income_mul;

  const double loyalty_norm = std::clamp(node->loyalty / 100.0, 0.0, 1.0);
  const double loyalty_mul = defs_.tunables.min_income_factor_at_zero_loyalty +
                             (1.0 - defs_.tunables.min_income_factor_at_zero_loyalty) * loyalty_norm;
  const double strength_mul = 0.4 + 0.6 * std::clamp(node->garrison_strength, 0.0, 1.0);
  const double disrupt_mul =
      (node->disruption_hours > 0) ? defs_.tunables.disrupted_income_mul : 1.0;

  double subdistrict_mul = 1.0;
  const auto sd_it = ctx.sub_district_holders.find(ndef->sub_district_id);
  if (sd_it != ctx.sub_district_holders.end() && sd_it->second == node->controller_faction_id) {
    subdistrict_mul = defs_.tunables.sub_district_hold_income_bonus;
  }

  const auto mods = ResolveFactionModifiers(node->controller_faction_id, ctx);
  const double econ_mod = EvaluateModifier(ModifierTarget::PillarEconomyOutput, 1.0, mods, 0.1);

  const double total = stream_sum * size_mul * multi_mul * title_mul * loyalty_mul * strength_mul *
                       disrupt_mul * subdistrict_mul * econ_mod;
  return std::max<int64_t>(0, static_cast<int64_t>(std::llround(total)));
}

int64_t EconomyEngine::ComputeFactionDailyNodeUpkeep(
    const EconomyState& state,
    int32_t faction_id,
    const EconomyExternalContext& ctx) const {
  double total = 0.0;
  for (const auto& n : state.nodes) {
    if (n.controller_faction_id != faction_id) {
      continue;
    }
    const auto* ndef = FindNodeDef(n.node_id);
    if (ndef == nullptr) {
      continue;
    }
    const bool has_title = (n.title_faction_id == faction_id);
    const double title_mul =
        has_title ? defs_.tunables.titled_upkeep_mul : defs_.tunables.untitled_upkeep_mul;
    total += static_cast<double>(defs_.tunables.daily_node_upkeep[SizeIndex(ndef->size)]) * title_mul;
    total += static_cast<double>(std::max<int64_t>(0, n.loyalty_spending_eddies));
  }
  const auto mods = ResolveFactionModifiers(faction_id, ctx);
  const double upkeep_mod = EvaluateModifier(ModifierTarget::EconomyUpkeepMul, 1.0, mods, 0.25);
  return std::max<int64_t>(0, static_cast<int64_t>(std::llround(total * upkeep_mod)));
}

double EconomyEngine::ComputeFactionHourlyManpowerUpkeep(
    const EconomyState& state,
    int32_t faction_id,
    const EconomyExternalContext& ctx) const {
  const auto* fac = FindFactionConst(state, faction_id);
  if (fac == nullptr || fac->active_manpower <= 0) {
    return 0.0;
  }
  const auto mods = ResolveFactionModifiers(faction_id, ctx);
  const double upkeep_mod = EvaluateModifier(ModifierTarget::EconomyUpkeepMul, 1.0, mods, 0.25);
  return static_cast<double>(fac->active_manpower) * defs_.tunables.hourly_manpower_upkeep * upkeep_mod;
}

const char* PlayerRankTitle(PlayerRank rank) {
  switch (rank) {
    case PlayerRank::None: return "Freelance";
    case PlayerRank::Grunt:
    case PlayerRank::Enforcer: return "Member";
    case PlayerRank::Lieutenant: return "Lieutenant";
    case PlayerRank::SubLeader: return "Captain";
    case PlayerRank::Leader: return "Boss";
  }
  return "Freelance";
}

int32_t NextPlayerRankReputation(PlayerRank rank) {
  switch (rank) {
    case PlayerRank::Grunt:
    case PlayerRank::Enforcer: return 20;
    case PlayerRank::Lieutenant: return 50;
    default: return 0;
  }
}

int32_t PlayerRankReputationFloor(PlayerRank rank) {
  switch (rank) {
    case PlayerRank::Lieutenant: return 20;
    case PlayerRank::SubLeader: return 50;
    default: return 0;
  }
}

int32_t ClampPersonalStanding(int32_t standing) {
  return std::clamp(standing, kMinPersonalStanding, kMaxPersonalStanding);
}

const char* PersonalStandingTierName(int32_t standing) {
  const int32_t s = ClampPersonalStanding(standing);
  if (s <= kHostileStandingThreshold) return "Hostile";
  if (s < 0) return "Cold";
  if (s < kMinEnlistStanding) return "Neutral";
  if (s < kTrustedStandingThreshold) return "Friendly";
  return "Trusted";
}

int64_t EconomyEngine::ComputeWeeklyPlayerSalary(const PlayerEmployment& emp) const {
  if (emp.faction_id <= 0 || emp.rank == PlayerRank::None) {
    return 0;
  }
  const auto& band = defs_.tunables.player_weekly_salary[RankIndex(emp.rank)];
  const double perf = std::clamp(emp.weekly_performance_score / 100.0, 0.0, 1.0);
  const int64_t bonus = static_cast<int64_t>(
      std::llround(static_cast<double>(band.max_performance_bonus) * perf));
  return band.base_weekly + bonus;
}

void EconomyEngine::ApplyDeficit(
    EconomyState& state,
    FactionEconomy& fac,
    int64_t required,
    int64_t shortfall,
    bool is_weekly,
    int32_t game_seconds,
    std::vector<EconomyEvent>& out_events) const {
  if (required <= 0 || shortfall <= 0) {
    return;
  }
  const double severity = std::clamp(
      static_cast<double>(shortfall) / static_cast<double>(required), 0.0, 1.0);
  fac.last_deficit_severity = std::max(fac.last_deficit_severity, severity);
  fac.week_deficit_events += 1;
  if (!is_weekly) {
    fac.consecutive_deficit_days += 1;
  }

  const double loyalty_drain =
      defs_.tunables.deficit_loyalty_drain_base *
      std::pow(severity, defs_.tunables.deficit_curve_exponent);
  for (auto& n : state.nodes) {
    if (n.controller_faction_id == fac.faction_id) {
      n.loyalty = std::max(0.0, n.loyalty - loyalty_drain);
    }
  }

  out_events.push_back(EconomyEvent{
      EconomyEventType::UpkeepDeficit,
      game_seconds,
      fac.faction_id,
      static_cast<int32_t>(std::llround(severity * 10000.0)),
      is_weekly ? 1 : 0,
      shortfall,
  });
}

void EconomyEngine::RefreshSupplyChokepoints(
    EconomyState& state,
    const EconomyExternalContext& ctx,
    int32_t game_seconds,
    std::vector<EconomyEvent>& out_events) const {
  for (auto& fac : state.factions) {
    const int32_t own_log = CountActiveLogisticsNodes(state, fac.faction_id);
    const bool has_deal = (own_log == 0) && HasActiveLogisticsAccessDeal(state, fac.faction_id, ctx);
    const bool chokepoint = (own_log == 0 && !has_deal);
    if (chokepoint != fac.has_supply_chokepoint) {
      fac.has_supply_chokepoint = chokepoint;
      out_events.push_back(EconomyEvent{
          EconomyEventType::SupplyChokepointChanged,
          game_seconds,
          fac.faction_id,
          chokepoint ? 1 : 0,
          0,
          0,
      });
    }
    for (auto& n : state.nodes) {
      if (n.controller_faction_id == fac.faction_id) {
        if (chokepoint) {
          n.supply_status = NodeSupplyStatus::Chokepoint;
        } else if (n.supply_status == NodeSupplyStatus::Chokepoint) {
          n.supply_status = NodeSupplyStatus::Supplied;
        }
      }
    }
  }
}

void EconomyEngine::RecomputeFieldedTiers(
    EconomyState& state,
    const EconomyExternalContext& ctx,
    int32_t game_seconds,
    std::vector<EconomyEvent>& out_events) const {
  for (auto& fac : state.factions) {
    for (size_t c = 0; c < kTechCategoryCount; ++c) {
      const TechCategory cat = CategoryFromIndex(c);
      const int32_t next_fielded = ComputeFieldedTier(state, fac.faction_id, cat, ctx);
      if (next_fielded != fac.fielded_tier[c]) {
        fac.fielded_tier[c] = next_fielded;
        out_events.push_back(EconomyEvent{
            EconomyEventType::FactionFieldedTierChanged,
            game_seconds,
            fac.faction_id,
            static_cast<int32_t>(cat),
            next_fielded,
            0,
        });
      }
    }
  }
}

void EconomyEngine::StepHour(
    EconomyState& state,
    int32_t game_seconds,
    const EconomyExternalContext& ctx,
    std::vector<EconomyEvent>& out_events) const {
  // 1. Hourly manpower/muscle upkeep accrual (paid in weekly lump sum;
  //    already-accrued hours for mid-week casualties pay out to families/spouses).
  for (auto& fac : state.factions) {
    fac.accrued_weekly_manpower_upkeep +=
        ComputeFactionHourlyManpowerUpkeep(state, fac.faction_id, ctx);
  }

  // 2. Node disruption & compromised-intel decay.
  for (auto& n : state.nodes) {
    if (n.disruption_hours > 0) {
      n.disruption_hours -= 1;
    }
    if (n.intel_compromised_hours > 0) {
      n.intel_compromised_hours -= 1;
    }
  }

  // 3. Periodic supply convoy dispatch requests from owned logistics hubs.
  const int32_t interval = std::max(1, defs_.tunables.convoy_dispatch_interval_hours);
  if ((state.clock.hour_index % interval) == 0) {
    for (const auto& fac : state.factions) {
      if (fac.has_supply_chokepoint) {
        continue;
      }
      int32_t origin_hub = 0;
      std::vector<int32_t> dest_candidates;
      for (const auto& n : state.nodes) {
        if (n.controller_faction_id != fac.faction_id) {
          continue;
        }
        const auto* ndef = FindNodeDef(n.node_id);
        if (ndef == nullptr) {
          continue;
        }
        if (ndef->is_logistics && n.disruption_hours == 0 && origin_hub == 0) {
          origin_hub = n.node_id;
        } else {
          dest_candidates.push_back(n.node_id);
        }
      }
      if (origin_hub > 0 && !dest_candidates.empty()) {
        const size_t pick =
            static_cast<size_t>((state.clock.hour_index / interval) + fac.faction_id) %
            dest_candidates.size();
        out_events.push_back(EconomyEvent{
            EconomyEventType::SupplyConvoyRequested,
            game_seconds,
            fac.faction_id,
            origin_hub,
            dest_candidates[pick],
            0,
        });
      }
    }
  }

  out_events.push_back(EconomyEvent{
      EconomyEventType::HourSettled,
      game_seconds,
      state.clock.hour_index,
      state.clock.day_index,
      state.clock.week_index,
      0,
  });
}

void EconomyEngine::StepDay(
    EconomyState& state,
    int32_t game_seconds,
    const EconomyExternalContext& ctx,
    std::vector<EconomyEvent>& out_events) const {
  // 1. Supply chokepoint check.
  RefreshSupplyChokepoints(state, ctx, game_seconds, out_events);

  // 2. Daily node income, pillar outputs, per-netrunner intel, and culture projection.
  std::unordered_map<int32_t, double> node_culture_output;
  node_culture_output.reserve(state.nodes.size());

  std::unordered_map<int32_t, int64_t> daily_eddies_by_faction;
  std::unordered_map<int32_t, double> daily_influence_by_faction;
  std::unordered_map<int32_t, double> daily_intel_by_faction;
  std::unordered_map<int32_t, double> daily_research_by_faction;

  for (const auto& n : state.nodes) {
    if (n.controller_faction_id <= 0) {
      continue;
    }
    const auto* ndef = FindNodeDef(n.node_id);
    if (ndef == nullptr) {
      continue;
    }
    const int32_t fid = n.controller_faction_id;
    const auto mods = ResolveFactionModifiers(fid, ctx);
    const double size_mul = defs_.tunables.node_size_income_mul[SizeIndex(ndef->size)];

    daily_eddies_by_faction[fid] += ComputeNodeDailyIncome(state, n.node_id, ctx);

    const double base_inf = static_cast<double>(ComputeNodeInfluence(ndef->size, ndef->is_hq));
    daily_influence_by_faction[fid] +=
        EvaluateModifier(ModifierTarget::PillarInfluenceOutput, base_inf, mods, 0.0);

    // Per-netrunner Intel bonus applies on every node (S6).
    double node_intel = static_cast<double>(std::max(1, n.netrunner_count)) *
                        defs_.tunables.intel_per_netrunner;
    double node_research = 0.0;
    if (ndef->type == NodeType::Espionage) {
      node_intel += defs_.tunables.espionage_base_daily_intel * size_mul;
    } else if (ndef->type == NodeType::Tech) {
      node_research += defs_.tunables.tech_base_daily_research * size_mul;
    }

    // Stream-specific minor pillar bonuses.
    for (const auto& sc : ndef->revenue_streams) {
      const auto* sdef = FindStreamDef(sc);
      if (sdef == nullptr || !sdef->pillar_bonus.has_value()) {
        continue;
      }
      if (*sdef->pillar_bonus == Pillar::Espionage) {
        node_intel += sdef->pillar_points;
      } else if (*sdef->pillar_bonus == Pillar::Technology) {
        node_research += sdef->pillar_points;
      } else if (*sdef->pillar_bonus == Pillar::Politics) {
        daily_influence_by_faction[fid] += sdef->pillar_points;
      }
    }

    daily_intel_by_faction[fid] +=
        EvaluateModifier(ModifierTarget::PillarEspionageOutput, node_intel, mods, 0.0);
    daily_research_by_faction[fid] +=
        EvaluateModifier(ModifierTarget::PillarTechSpeed, node_research, mods, 0.0);

    const double base_culture =
        defs_.tunables.culture_by_node_type[TypeIndex(ndef->type)] * size_mul;
    node_culture_output[n.node_id] =
        EvaluateModifier(ModifierTarget::PillarCultureOutput, base_culture, mods, 0.0);
  }

  // Credit income & settle daily node upkeep + loyalty spending.
  std::unordered_map<int32_t, double> daily_paid_ratio;
  daily_paid_ratio.reserve(state.factions.size());

  for (auto& fac : state.factions) {
    const int64_t inc = daily_eddies_by_faction[fac.faction_id];
    const double inf = daily_influence_by_faction[fac.faction_id];
    const double intel = daily_intel_by_faction[fac.faction_id];
    const double res = daily_research_by_faction[fac.faction_id];

    fac.eddies += inc;
    fac.influence += inf;
    fac.intel += intel;
    fac.research += res;
    fac.last_daily_income = inc;
    fac.week_gross_income += inc;

    out_events.push_back(EconomyEvent{
        EconomyEventType::IncomeSettled,
        game_seconds,
        fac.faction_id,
        static_cast<int32_t>(std::llround(inf * 100.0)),
        0,
        inc,
    });

    // 3. Daily node upkeep + discretionary loyalty spend.
    const int64_t upkeep = ComputeFactionDailyNodeUpkeep(state, fac.faction_id, ctx);
    fac.last_daily_upkeep = upkeep;
    if (fac.eddies >= upkeep) {
      fac.eddies -= upkeep;
      fac.week_upkeep_paid += upkeep;
      fac.last_deficit_severity = 0.0;
      fac.consecutive_deficit_days = 0;
      daily_paid_ratio[fac.faction_id] = 1.0;
    } else {
      const int64_t paid = fac.eddies;
      const int64_t shortfall = upkeep - paid;
      fac.eddies = 0; // Cash floor at 0 (deferred loan system hooks here later).
      fac.week_upkeep_paid += paid;
      daily_paid_ratio[fac.faction_id] =
          (upkeep > 0) ? std::clamp(static_cast<double>(paid) / static_cast<double>(upkeep), 0.0, 1.0)
                       : 1.0;
      ApplyDeficit(state, fac, upkeep, shortfall, false, game_seconds, out_events);
    }
  }

  // 4. Cultural pressure & node loyalty drift.
  for (auto& n : state.nodes) {
    if (n.controller_faction_id <= 0) {
      continue;
    }
    const auto* ndef = FindNodeDef(n.node_id);
    if (ndef == nullptr) {
      continue;
    }
    const int32_t ctrl = n.controller_faction_id;
    double own_pressure = node_culture_output[n.node_id];
    std::unordered_map<int32_t, double> rival_pressure;

    for (int32_t adj_id : ndef->adjacent_node_ids) {
      const auto* adj = FindNodeConst(state, adj_id);
      if (adj == nullptr || adj->controller_faction_id <= 0) {
        continue;
      }
      const double p = node_culture_output[adj_id];
      if (adj->controller_faction_id == ctrl) {
        own_pressure += p;
      } else {
        rival_pressure[adj->controller_faction_id] += p;
      }
    }

    int32_t strongest_rival = 0;
    double max_rival_p = 0.0;
    for (const auto& [rfid, rp] : rival_pressure) {
      if (rp > max_rival_p || (rp == max_rival_p && rfid < strongest_rival)) {
        max_rival_p = rp;
        strongest_rival = rfid;
      }
    }

    const auto mods = ResolveFactionModifiers(ctrl, ctx);
    const auto paid_it = daily_paid_ratio.find(ctrl);
    const double paid_ratio = (paid_it != daily_paid_ratio.end()) ? paid_it->second : 1.0;

    // Only actually funded loyalty spending grants cultural resistance.
    const double funded_spend = static_cast<double>(n.loyalty_spending_eddies) * paid_ratio;
    const double spend_resist = std::min(
        defs_.tunables.max_spending_resist,
        (funded_spend / 1000.0) * defs_.tunables.spending_resist_per_1000_eddies);
    const double base_resist =
        (std::clamp(n.garrison_strength, 0.0, 1.0) * defs_.tunables.garrison_resist_weight) +
        spend_resist;
    const double resist = EvaluateModifier(ModifierTarget::NodeLoyaltyResist, base_resist, mods, 0.0);

    const bool has_title = (n.title_faction_id == ctrl);
    const double max_loyalty = has_title ? 100.0 : defs_.tunables.untitled_max_loyalty;

    if (strongest_rival > 0 && max_rival_p > own_pressure + resist) {
      const double delta = (max_rival_p - (own_pressure + resist)) * defs_.tunables.pressure_drift_scale;
      n.loyalty = std::max(0.0, n.loyalty - delta);
      n.last_pushing_faction_id = strongest_rival;
    } else if (paid_ratio >= 1.0 && n.loyalty < max_loyalty) {
      n.loyalty = std::min(max_loyalty, n.loyalty + defs_.tunables.loyalty_recovery_per_day);
      if (n.loyalty >= defs_.tunables.low_loyalty_warning_threshold) {
        n.last_pushing_faction_id = 0;
      }
    } else if (n.loyalty > max_loyalty) {
      n.loyalty = std::max(max_loyalty, n.loyalty - 1.0);
    }

    if (const auto cit = ctx.city_daily_loyalty_delta.find(ctrl);
        cit != ctx.city_daily_loyalty_delta.end() && cit->second != 0.0) {
      n.loyalty = std::clamp(n.loyalty + cit->second, 0.0, max_loyalty);
    }

    if (n.loyalty <= 0.0) {
      const int32_t pusher = (n.last_pushing_faction_id > 0) ? n.last_pushing_faction_id : kScavFactionId;
      out_events.push_back(EconomyEvent{
          EconomyEventType::NodeLoyaltyCollapsed,
          game_seconds,
          n.node_id,
          ctrl,
          pusher,
          0,
      });
    } else if (n.loyalty < defs_.tunables.low_loyalty_warning_threshold) {
      out_events.push_back(EconomyEvent{
          EconomyEventType::NodeLoyaltyLow,
          game_seconds,
          n.node_id,
          ctrl,
          n.last_pushing_faction_id,
          static_cast<int64_t>(std::llround(n.loyalty * 100.0)),
      });
    }
  }

  // 5. Recompute access & fielded tiers.
  RecomputeFieldedTiers(state, ctx, game_seconds, out_events);

  // 6. Research progress on each faction's focus category (or Special Tech track).
  for (auto& fac : state.factions) {
    if (fac.research <= 0.0) {
      continue;
    }

    if (fac.research_focus_special) {
      const auto* track = FindSpecialTrackByCode(defs_.special_tech, fac.special_track_code);
      const int32_t next_tier = fac.special_tech_tier + 1;
      const auto* td = (track != nullptr && next_tier <= kMaxSpecialTechTier)
                           ? FindSpecialTier(*track, next_tier)
                           : nullptr;
      const bool prereq_ok =
          (td != nullptr) &&
          (fac.tech_tier[CategoryIndex(td->prereq_category)] >= td->prereq_tier);
      const bool funded_ok = (td != nullptr) && (fac.special_funded_tier >= next_tier);

      if (td != nullptr && prereq_ok && funded_ok) {
        const double spend = fac.research;
        fac.research = 0.0;
        fac.special_research_progress += spend;
        if (td->research_cost > 0.0 && fac.special_research_progress >= td->research_cost) {
          fac.special_research_progress -= td->research_cost;
          fac.special_tech_tier = next_tier;
          fac.special_tech_unlocked = true;
          // Auto-release focus back to standard categories until the next special tier is funded.
          if (fac.special_tech_tier >= kMaxSpecialTechTier ||
              fac.special_funded_tier <= fac.special_tech_tier) {
            fac.research_focus_special = false;
          }
          out_events.push_back(EconomyEvent{
              EconomyEventType::SpecialTechTierUnlocked,
              game_seconds,
              fac.faction_id,
              fac.special_tech_tier,
              static_cast<int32_t>(td->prereq_category),
              0,
          });
        }
        continue;
      }
      // If special focus cannot advance yet (unfunded or prereq unmet), fall back to core focus
      // without discarding the faction's daily research output.
      fac.research_focus_special = false;
    }

    const size_t c = CategoryIndex(fac.research_focus);
    if (fac.tech_tier[c] >= kMaxFactionFieldedTier) {
      continue;
    }
    const double spend = fac.research;
    fac.research = 0.0;
    fac.research_progress[c] += spend;

    while (fac.tech_tier[c] < kMaxFactionFieldedTier) {
      const double threshold = defs_.tunables.research_tier_costs[static_cast<size_t>(fac.tech_tier[c])];
      if (threshold <= 0.0 || fac.research_progress[c] < threshold) {
        break;
      }
      fac.research_progress[c] -= threshold;
      fac.tech_tier[c] += 1;
      out_events.push_back(EconomyEvent{
          EconomyEventType::TechTierUnlocked,
          game_seconds,
          fac.faction_id,
          static_cast<int32_t>(fac.research_focus),
          fac.tech_tier[c],
          0,
      });
    }
  }

  // Re-check fielded tiers if any tech unlocked today.
  RecomputeFieldedTiers(state, ctx, game_seconds, out_events);

  out_events.push_back(EconomyEvent{
      EconomyEventType::DaySettled,
      game_seconds,
      state.clock.day_index,
      state.clock.week_index,
      0,
      0,
  });
}

void EconomyEngine::StepWeek(
    EconomyState& state,
    int32_t game_seconds,
    const EconomyExternalContext& ctx,
    std::vector<EconomyEvent>& out_events) const {
  // 1. Corporate branch budgets: review 7-day performance & pay lump-sum weekly subsidy.
  for (auto& fac : state.factions) {
    if (!fac.has_branch_budget) {
      continue;
    }
    const auto* bdef = FindBranchDef(fac.faction_id);
    if (bdef == nullptr) {
      continue;
    }
    const int64_t net_profit = fac.week_gross_income - fac.week_upkeep_paid + fac.week_trade_net;
    const double profit_signal =
        std::clamp(static_cast<double>(net_profit) / defs_.tunables.branch_profit_norm_eddies, -1.0, 1.0) *
        25.0;
    const double raw_score = std::clamp(
        static_cast<double>(fac.week_nodes_gained) * defs_.tunables.branch_points_per_node_gained +
            static_cast<double>(fac.week_nodes_lost) * defs_.tunables.branch_points_per_node_lost +
            static_cast<double>(fac.week_convoy_losses) * defs_.tunables.branch_points_per_convoy_lost +
            profit_signal,
        -100.0,
        100.0);
    const double alpha = defs_.tunables.branch_perf_ema_alpha;
    fac.branch_performance_score =
        std::clamp((1.0 - alpha) * fac.branch_performance_score + alpha * raw_score, -100.0, 100.0);

    const double factor = 1.0 + (fac.branch_performance_score / 100.0) * bdef->sensitivity;
    const int64_t next_subsidy = std::clamp<int64_t>(
        static_cast<int64_t>(std::llround(static_cast<double>(bdef->base_weekly_subsidy) * factor)),
        bdef->min_subsidy,
        bdef->max_subsidy);

    fac.current_weekly_subsidy = next_subsidy;
    fac.eddies += next_subsidy;
    fac.week_subsidy_paid += next_subsidy;

    out_events.push_back(EconomyEvent{
        EconomyEventType::BranchBudgetReviewed,
        game_seconds,
        fac.faction_id,
        static_cast<int32_t>(std::llround(fac.branch_performance_score * 100.0)),
        0,
        next_subsidy,
    });
  }

  // 2. Weekly recurring deals settlement (in deterministic deal_id order).
  for (auto& d : state.deals) {
    if (d.cadence != DealCadence::Weekly ||
        (d.state != DealState::Active && d.state != DealState::SuspendedNonpayment)) {
      continue;
    }

    // LogisticsAccess deals automatically cancel if relation drops below Friendly or seller loses all hubs.
    if (d.good_kind == DealGoodKind::LogisticsAccess) {
      const RelationLevel rel = ctx.GetRelation(d.buyer_faction_id, d.seller_faction_id);
      if ((rel != RelationLevel::Friendly && rel != RelationLevel::Allied) ||
          CountActiveLogisticsNodes(state, d.seller_faction_id) == 0) {
        d.state = DealState::Cancelled;
        out_events.push_back(EconomyEvent{
            EconomyEventType::DealExpired,
            game_seconds,
            d.deal_id,
            d.buyer_faction_id,
            d.seller_faction_id,
            0,
        });
        continue;
      }
    }

    auto* buyer = FindFaction(state, d.buyer_faction_id);
    auto* seller = (d.seller_faction_id > 0) ? FindFaction(state, d.seller_faction_id) : nullptr;
    if (buyer == nullptr) {
      d.state = DealState::Cancelled;
      continue;
    }

    const int64_t due = (d.price_per_settlement > 0) ? d.price_per_settlement : ComputeDealPrice(state, d, ctx);
    if (buyer->eddies >= due) {
      buyer->eddies -= due;
      buyer->week_trade_net -= due;
      if (seller != nullptr) {
        seller->eddies += due;
        seller->week_trade_net += due;
      }
      d.state = DealState::Active;
      d.missed_payments = 0;

      // Deliver recurring good.
      if (d.good_kind == DealGoodKind::Materiel) {
        const size_t c = CategoryIndex(d.good_category);
        const size_t t = static_cast<size_t>(ClampTier(d.good_tier) - 1);
        buyer->materiel_stock[c][t] += std::max(1, d.quantity);
      } else if (d.good_kind == DealGoodKind::Intel) {
        buyer->intel += static_cast<double>(std::max(1, d.quantity));
      } else if (d.good_kind == DealGoodKind::Manpower) {
        buyer->active_manpower += std::max(1, d.quantity);
      }

      out_events.push_back(EconomyEvent{
          EconomyEventType::DealExecuted,
          game_seconds,
          d.deal_id,
          d.buyer_faction_id,
          d.seller_faction_id,
          due,
      });

      if (d.weeks_remaining > 0) {
        d.weeks_remaining -= 1;
        if (d.weeks_remaining == 0) {
          d.state = DealState::Completed;
          out_events.push_back(EconomyEvent{
              EconomyEventType::DealExpired,
              game_seconds,
              d.deal_id,
              d.buyer_faction_id,
              d.seller_faction_id,
              0,
          });
        }
      }
    } else {
      d.missed_payments += 1;
      if (d.missed_payments >= defs_.tunables.max_missed_weekly_payments_before_breach) {
        d.state = DealState::Breached;
        out_events.push_back(EconomyEvent{
            EconomyEventType::DealBreached,
            game_seconds,
            d.deal_id,
            d.buyer_faction_id,
            d.seller_faction_id,
            due,
        });
      } else {
        d.state = DealState::SuspendedNonpayment;
      }
    }
  }

  // 3. Weekly lump-sum manpower payroll settlement (accrued hourly; covers family payouts).
  //    Plus 4. Player weekly salary from employing faction treasury (no direct withdrawal).
  for (auto& fac : state.factions) {
    const int64_t payroll = static_cast<int64_t>(std::llround(fac.accrued_weekly_manpower_upkeep));
    fac.accrued_weekly_manpower_upkeep = 0.0;

    int64_t player_salary = 0;
    const bool employs_player =
        state.player.faction_id == fac.faction_id && state.player.rank != PlayerRank::None &&
        state.player.joined_game_seconds < game_seconds;
    if (employs_player) {
      player_salary = ComputeWeeklyPlayerSalary(state.player);
    }

    const int64_t total_weekly_due = payroll + player_salary;
    if (total_weekly_due > 0) {
      if (fac.eddies >= total_weekly_due) {
        fac.eddies -= total_weekly_due;
        fac.week_upkeep_paid += total_weekly_due;
        if (employs_player && player_salary > 0) {
          state.player.last_salary_paid = player_salary;
          state.player.pending_wallet_payout += player_salary;
          out_events.push_back(EconomyEvent{
              EconomyEventType::PlayerSalaryPaid,
              game_seconds,
              fac.faction_id,
              static_cast<int32_t>(state.player.rank),
              0,
              player_salary,
          });
        }
      } else {
        const int64_t available = fac.eddies;
        const int64_t shortfall = total_weekly_due - available;
        fac.eddies = 0;
        fac.week_upkeep_paid += available;

        // Pro-rate player salary payout from whatever cash the faction actually had.
        if (employs_player && player_salary > 0) {
          const int64_t partial_salary = static_cast<int64_t>(std::llround(
              static_cast<double>(player_salary) *
              (static_cast<double>(available) / static_cast<double>(total_weekly_due))));
          state.player.last_salary_paid = partial_salary;
          state.player.pending_wallet_payout += partial_salary;
          if (partial_salary > 0) {
            out_events.push_back(EconomyEvent{
                EconomyEventType::PlayerSalaryPaid,
                game_seconds,
                fac.faction_id,
                static_cast<int32_t>(state.player.rank),
                0,
                partial_salary,
            });
          }
        }
        ApplyDeficit(state, fac, total_weekly_due, shortfall, true, game_seconds, out_events);
      }
    }

    // 5. Record Weekly Economy Ledger entry & reset weekly counters.
    WeeklyLedgerEntry entry;
    entry.week_index = state.clock.week_index;
    entry.gross_income = fac.week_gross_income;
    entry.upkeep_paid = fac.week_upkeep_paid;
    entry.trade_net = fac.week_trade_net;
    entry.subsidy_paid = fac.week_subsidy_paid;
    entry.deficit_events = fac.week_deficit_events;
    entry.end_eddies = fac.eddies;
    fac.weekly_ledger.push_back(entry);
    if (fac.weekly_ledger.size() > kWeeklyLedgerMaxEntries) {
      fac.weekly_ledger.erase(fac.weekly_ledger.begin());
    }

    const int64_t net_cashflow =
        fac.week_gross_income + fac.week_subsidy_paid + fac.week_trade_net - fac.week_upkeep_paid;
    out_events.push_back(EconomyEvent{
        EconomyEventType::WeeklyLedgerRecorded,
        game_seconds,
        fac.faction_id,
        state.clock.week_index,
        fac.week_deficit_events,
        net_cashflow,
    });

    fac.week_gross_income = 0;
    fac.week_upkeep_paid = 0;
    fac.week_trade_net = 0;
    fac.week_subsidy_paid = 0;
    fac.week_deficit_events = 0;
    fac.week_nodes_gained = 0;
    fac.week_nodes_lost = 0;
    fac.week_convoy_losses = 0;
  }

  RefreshSupplyChokepoints(state, ctx, game_seconds, out_events);
  RecomputeFieldedTiers(state, ctx, game_seconds, out_events);

  out_events.push_back(EconomyEvent{
      EconomyEventType::WeekSettled,
      game_seconds,
      state.clock.week_index,
      0,
      0,
      0,
  });
}

EconomyStepResult EconomyEngine::AdvanceTime(
    EconomyState& state,
    int32_t current_game_seconds,
    const EconomyExternalContext& ctx,
    int32_t max_catchup_hours) const {
  EconomyStepResult out;
  const auto clk = AdvanceHierarchicalClock(state.clock, current_game_seconds, max_catchup_hours);
  out.hours_settled = clk.hours_settled;
  out.days_settled = clk.days_settled;
  out.weeks_settled = clk.weeks_settled;
  out.hours_skipped_over_cap = clk.hours_skipped_over_cap;

  for (const auto& tick : clk.ticks) {
    switch (tick.cadence) {
      case TickCadence::Hourly:
        StepHour(state, tick.game_seconds, ctx, out.events);
        break;
      case TickCadence::CityHallOpen:
        break; // Consumed by PoliticsEngine (06:00 AM claim re-filing unlock).
      case TickCadence::Daily:
        StepDay(state, tick.game_seconds, ctx, out.events);
        break;
      case TickCadence::Weekly:
        StepWeek(state, tick.game_seconds, ctx, out.events);
        break;
    }
  }
  return out;
}

EconomyActionResult EconomyEngine::BuyMateriel(
    EconomyState& state,
    int32_t buyer_faction_id,
    int32_t seller_faction_id,
    TechCategory category,
    int32_t tier,
    int32_t quantity,
    const EconomyExternalContext& ctx,
    int32_t game_seconds) const {
  EconomyActionResult res;
  if (quantity <= 0) {
    res.error = "quantity must be positive";
    return res;
  }
  if (tier < kMinFactionFieldedTier || tier > kMaxFactionFieldedTier) {
    res.error = "materiel tier out of range [1, 5]";
    return res;
  }
  if (category == TechCategory::Robotics && tier == 1) {
    res.error = "robotics tier 1 has no purchasable units";
    return res;
  }

  auto* buyer = FindFaction(state, buyer_faction_id);
  if (buyer == nullptr) {
    res.error = "unknown buyer_faction_id";
    return res;
  }
  const int32_t access = ComputeAccessTier(state, buyer_faction_id, category, ctx);
  if (tier > access) {
    res.error = "requested tier exceeds faction access tier";
    return res;
  }

  const int64_t unit_price =
      ComputeMaterielUnitPrice(state, buyer_faction_id, seller_faction_id, category, tier, ctx);
  const int64_t total_price = unit_price * static_cast<int64_t>(quantity);
  if (buyer->eddies < total_price) {
    res.error = "insufficient eddies in buyer treasury";
    return res;
  }

  buyer->eddies -= total_price;
  buyer->week_trade_net -= total_price;
  buyer->materiel_stock[CategoryIndex(category)][static_cast<size_t>(tier - 1)] += quantity;

  if (seller_faction_id > 0) {
    if (auto* seller = FindFaction(state, seller_faction_id); seller != nullptr) {
      seller->eddies += total_price;
      seller->week_trade_net += total_price;
    }
  }

  res.ok = true;
  res.eddies_transferred = total_price;
  res.events.push_back(EconomyEvent{
      EconomyEventType::DealExecuted,
      game_seconds,
      0,
      buyer_faction_id,
      seller_faction_id,
      total_price,
  });
  return res;
}

MaterielConsumptionResult EconomyEngine::ConsumeMaterielForReplacement(
    EconomyState& state,
    int32_t faction_id,
    TechCategory category,
    int32_t count,
    int32_t game_seconds,
    std::vector<EconomyEvent>& out_events) const {
  MaterielConsumptionResult res;
  res.requested = std::max(0, count);
  if (res.requested == 0) {
    return res;
  }

  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr) {
    res.completely_depleted = true;
    return res;
  }

  const size_t c = CategoryIndex(category);
  const int32_t cap_tier = ClampTier(fac->fielded_tier[c]);
  int32_t remaining = res.requested;
  int32_t top_used = 0;

  for (int32_t t = cap_tier; t >= 1 && remaining > 0; --t) {
    int32_t& stock = fac->materiel_stock[c][static_cast<size_t>(t - 1)];
    if (stock <= 0) {
      continue;
    }
    const int32_t take = std::min(stock, remaining);
    stock -= take;
    remaining -= take;
    res.consumed += take;
    if (top_used == 0) {
      top_used = t;
    }
    if (t < cap_tier) {
      res.fell_back_to_lower_tier = true;
    }
    if (stock == 0) {
      out_events.push_back(EconomyEvent{
          EconomyEventType::MaterielDepleted,
          game_seconds,
          faction_id,
          static_cast<int32_t>(category),
          t,
          0,
      });
    }
  }

  res.highest_tier_used = (top_used > 0) ? top_used : 1;
  res.completely_depleted = (remaining > 0);
  if (top_used < cap_tier && top_used > 0) {
    res.fell_back_to_lower_tier = true;
  }
  return res;
}

EconomyActionResult EconomyEngine::ExecuteOrActivateDeal(
    EconomyState& state,
    DealRecord proposal,
    const EconomyExternalContext& ctx,
    int32_t game_seconds) const {
  EconomyActionResult res;
  auto* buyer = FindFaction(state, proposal.buyer_faction_id);
  if (buyer == nullptr) {
    res.error = "unknown buyer_faction_id";
    return res;
  }
  if (proposal.buyer_faction_id == proposal.seller_faction_id) {
    res.error = "buyer and seller must differ";
    return res;
  }
  if (proposal.quantity <= 0) {
    res.error = "deal quantity must be positive";
    return res;
  }

  auto* seller =
      (proposal.seller_faction_id > 0) ? FindFaction(state, proposal.seller_faction_id) : nullptr;
  if (proposal.seller_faction_id > 0 && seller == nullptr) {
    res.error = "unknown seller_faction_id";
    return res;
  }

  // LogisticsAccess requires Friendly or Allied standing + seller holding >= 1 active logistics node.
  if (proposal.good_kind == DealGoodKind::LogisticsAccess) {
    const RelationLevel rel = ctx.GetRelation(proposal.buyer_faction_id, proposal.seller_faction_id);
    if (rel != RelationLevel::Friendly && rel != RelationLevel::Allied) {
      res.error = "logistics_access deal requires Friendly or Allied relation";
      return res;
    }
    if (CountActiveLogisticsNodes(state, proposal.seller_faction_id) == 0) {
      res.error = "seller has no active logistics nodes";
      return res;
    }
  }

  // Node/Title transfers must be OneOff and seller must hold what it sells.
  if (proposal.good_kind == DealGoodKind::NodeTransfer ||
      proposal.good_kind == DealGoodKind::TitleTransfer) {
    if (proposal.cadence != DealCadence::OneOff) {
      res.error = "node/title transfers must be one-off deals";
      return res;
    }
    const auto* node = FindNodeConst(state, proposal.good_ref_id);
    if (node == nullptr) {
      res.error = "unknown node_id in transfer deal";
      return res;
    }
    if (proposal.good_kind == DealGoodKind::NodeTransfer &&
        node->controller_faction_id != proposal.seller_faction_id) {
      res.error = "seller does not control the node";
      return res;
    }
    if (proposal.good_kind == DealGoodKind::TitleTransfer &&
        node->title_faction_id != proposal.seller_faction_id) {
      res.error = "seller does not hold title to the node";
      return res;
    }
  }

  if (proposal.price_per_settlement <= 0) {
    proposal.price_per_settlement = ComputeDealPrice(state, proposal, ctx);
  }
  proposal.deal_id = state.next_deal_id++;
  proposal.created_day = state.clock.day_index;

  if (proposal.cadence == DealCadence::OneOff) {
    if (buyer->eddies < proposal.price_per_settlement) {
      res.error = "buyer cannot afford one-off deal";
      return res;
    }
    buyer->eddies -= proposal.price_per_settlement;
    buyer->week_trade_net -= proposal.price_per_settlement;
    if (seller != nullptr) {
      seller->eddies += proposal.price_per_settlement;
      seller->week_trade_net += proposal.price_per_settlement;
    }

    switch (proposal.good_kind) {
      case DealGoodKind::Materiel: {
        const size_t c = CategoryIndex(proposal.good_category);
        const size_t t = static_cast<size_t>(ClampTier(proposal.good_tier) - 1);
        buyer->materiel_stock[c][t] += proposal.quantity;
        break;
      }
      case DealGoodKind::Intel:
        buyer->intel += static_cast<double>(proposal.quantity);
        break;
      case DealGoodKind::Manpower:
        buyer->active_manpower += proposal.quantity;
        break;
      case DealGoodKind::NodeTransfer: {
        if (auto* node = FindNode(state, proposal.good_ref_id); node != nullptr) {
          node->controller_faction_id = proposal.buyer_faction_id;
          node->disruption_hours = 0; // Peaceful transfer causes no raid disruption.
        }
        break;
      }
      case DealGoodKind::TitleTransfer: {
        if (auto* node = FindNode(state, proposal.good_ref_id); node != nullptr) {
          node->title_faction_id = proposal.buyer_faction_id;
        }
        break;
      }
      case DealGoodKind::Protection:
      case DealGoodKind::LogisticsAccess:
        break;
    }

    proposal.state = DealState::Completed;
    state.deals.push_back(proposal);

    res.ok = true;
    res.deal_id = proposal.deal_id;
    res.eddies_transferred = proposal.price_per_settlement;
    res.events.push_back(EconomyEvent{
        EconomyEventType::DealExecuted,
        game_seconds,
        proposal.deal_id,
        proposal.buyer_faction_id,
        proposal.seller_faction_id,
        proposal.price_per_settlement,
    });
    RefreshSupplyChokepoints(state, ctx, game_seconds, res.events);
    RecomputeFieldedTiers(state, ctx, game_seconds, res.events);
    return res;
  }

  // Weekly recurring deal: activates immediately; settles each Weekly tick.
  proposal.state = DealState::Active;
  proposal.weeks_remaining = std::max(1, proposal.weeks_remaining);
  state.deals.push_back(proposal);

  res.ok = true;
  res.deal_id = proposal.deal_id;
  RefreshSupplyChokepoints(state, ctx, game_seconds, res.events);
  RecomputeFieldedTiers(state, ctx, game_seconds, res.events);
  return res;
}

bool EconomyEngine::CancelDeal(
    EconomyState& state,
    int32_t deal_id,
    int32_t game_seconds,
    std::vector<EconomyEvent>& out_events) const {
  for (auto& d : state.deals) {
    if (d.deal_id == deal_id &&
        (d.state == DealState::Active || d.state == DealState::SuspendedNonpayment)) {
      d.state = DealState::Cancelled;
      out_events.push_back(EconomyEvent{
          EconomyEventType::DealExpired,
          game_seconds,
          d.deal_id,
          d.buyer_faction_id,
          d.seller_faction_id,
          0,
      });
      return true;
    }
  }
  return false;
}

bool EconomyEngine::SetNodeLoyaltySpending(
    EconomyState& state,
    int32_t node_id,
    int64_t daily_eddies) const {
  auto* n = FindNode(state, node_id);
  if (n == nullptr || daily_eddies < 0) {
    return false;
  }
  n->loyalty_spending_eddies = daily_eddies;
  return true;
}

bool EconomyEngine::SetResearchFocus(
    EconomyState& state,
    int32_t faction_id,
    TechCategory category) const {
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr) {
    return false;
  }
  fac->research_focus = category;
  fac->research_focus_special = false;
  return true;
}

SpecialTechActionResult EconomyEngine::AssignPlayerSpecialTechTrack(
    EconomyState& state,
    int32_t faction_id,
    std::string_view track_code) const {
  SpecialTechActionResult res;
  if (faction_id <= 0 || faction_id == kScavFactionId) {
    res.error = "Faction is not eligible for a special tech track";
    return res;
  }
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr) {
    res.error = "Unknown faction";
    return res;
  }
  if (!fac->special_track_code.empty()) {
    res.error = "Special tech track is already locked for this organization";
    return res;
  }
  const auto* track = FindSpecialTrackByCode(defs_.special_tech, track_code);
  if (track == nullptr || !track->player_selectable) {
    res.error = "Track is not a curated player-organization special track";
    return res;
  }
  fac->special_track_code = track->track_code;
  fac->special_tech_tier = 0;
  fac->special_funded_tier = 0;
  fac->special_research_progress = 0.0;
  fac->research_focus_special = false;
  fac->special_tech_unlocked = false;
  res.ok = true;
  return res;
}

bool EconomyEngine::SetResearchFocusSpecial(
    EconomyState& state,
    int32_t faction_id,
    bool focus_special) const {
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr) {
    return false;
  }
  if (!focus_special) {
    fac->research_focus_special = false;
    return true;
  }
  if (faction_id == kScavFactionId || fac->special_track_code.empty()) {
    return false;
  }
  const int32_t next_tier = fac->special_tech_tier + 1;
  if (next_tier > kMaxSpecialTechTier) {
    return false;
  }
  const auto* track = FindSpecialTrackByCode(defs_.special_tech, fac->special_track_code);
  const auto* td = (track != nullptr) ? FindSpecialTier(*track, next_tier) : nullptr;
  if (td == nullptr) {
    return false;
  }
  if (fac->tech_tier[CategoryIndex(td->prereq_category)] < td->prereq_tier) {
    return false;
  }
  if (fac->special_funded_tier < next_tier) {
    return false;
  }
  fac->research_focus_special = true;
  return true;
}

bool EconomyEngine::CanFundNextSpecialTechTier(
    const EconomyState& state,
    int32_t faction_id,
    std::string* out_error) const {
  auto fail = [&](const char* msg) {
    if (out_error != nullptr) *out_error = msg;
    return false;
  };
  if (faction_id <= 0 || faction_id == kScavFactionId) {
    return fail("Scavs and unaligned factions have no special tech tree");
  }
  const auto* fac = FindFactionConst(state, faction_id);
  if (fac == nullptr) {
    return fail("Unknown faction");
  }
  if (fac->special_track_code.empty()) {
    return fail("No special tech track assigned");
  }
  if (fac->special_tech_tier >= kMaxSpecialTechTier) {
    return fail("Special tech track already maxed at Tier 3");
  }
  const int32_t next_tier = fac->special_tech_tier + 1;
  if (fac->special_funded_tier >= next_tier) {
    return fail("Next special tech tier is already funded and researching");
  }
  const auto* track = FindSpecialTrackByCode(defs_.special_tech, fac->special_track_code);
  const auto* td = (track != nullptr) ? FindSpecialTier(*track, next_tier) : nullptr;
  if (td == nullptr) {
    return fail("Special tech tier definition missing");
  }
  if (fac->tech_tier[CategoryIndex(td->prereq_category)] < td->prereq_tier) {
    if (out_error != nullptr) {
      *out_error = std::string("Requires ") + TechCategoryDisplayName(td->prereq_category) +
                   " Tier " + std::to_string(td->prereq_tier);
    }
    return false;
  }
  if (fac->eddies < td->eddies_cost) {
    if (out_error != nullptr) {
      *out_error = "Insufficient Eddies (need " + std::to_string(td->eddies_cost) + " E$)";
    }
    return false;
  }
  return true;
}

SpecialTechActionResult EconomyEngine::FundNextSpecialTechTier(
    EconomyState& state,
    int32_t faction_id,
    int32_t game_seconds,
    std::vector<EconomyEvent>& out_events) const {
  SpecialTechActionResult res;
  if (!CanFundNextSpecialTechTier(state, faction_id, &res.error)) {
    return res;
  }
  auto* fac = FindFaction(state, faction_id);
  const int32_t next_tier = fac->special_tech_tier + 1;
  const auto* track = FindSpecialTrackByCode(defs_.special_tech, fac->special_track_code);
  const auto* td = FindSpecialTier(*track, next_tier);

  fac->eddies -= td->eddies_cost;
  fac->special_funded_tier = next_tier;
  fac->research_focus_special = true;

  out_events.push_back(EconomyEvent{
      EconomyEventType::SpecialTechFunded,
      game_seconds,
      faction_id,
      next_tier,
      static_cast<int32_t>(td->prereq_category),
      td->eddies_cost,
  });

  res.ok = true;
  res.tier = next_tier;
  res.eddies_spent = td->eddies_cost;
  res.capability_tag = td->capability_tag;
  return res;
}

std::vector<ModifierEntry> EconomyEngine::BuildSpecialTechModifiersForFaction(
    const EconomyState& state,
    int32_t faction_id) const {
  const auto* fac = FindFactionConst(state, faction_id);
  if (fac == nullptr || fac->special_tech_tier <= 0 || fac->special_track_code.empty()) {
    return {};
  }
  return CollectUnlockedSpecialModifiers(
      defs_.special_tech, fac->special_track_code, fac->special_tech_tier);
}

bool EconomyEngine::HasSpecialCapability(
    const EconomyState& state,
    int32_t faction_id,
    std::string_view capability_tag) const {
  const auto* fac = FindFactionConst(state, faction_id);
  if (fac == nullptr || fac->special_tech_tier <= 0 || fac->special_track_code.empty()) {
    return false;
  }
  return HasUnlockedSpecialCapability(
      defs_.special_tech, fac->special_track_code, fac->special_tech_tier, capability_tag);
}

std::vector<std::string> EconomyEngine::GetUnlockedSpecialCapabilities(
    const EconomyState& state,
    int32_t faction_id) const {
  const auto* fac = FindFactionConst(state, faction_id);
  if (fac == nullptr || fac->special_tech_tier <= 0 || fac->special_track_code.empty()) {
    return {};
  }
  return CollectUnlockedSpecialCapabilities(
      defs_.special_tech, fac->special_track_code, fac->special_tech_tier);
}

void EconomyEngine::SetPlayerEmployment(
    EconomyState& state,
    int32_t faction_id,
    PlayerRank rank) const {
  faction_id = std::max(0, faction_id);
  if (state.player.faction_id != faction_id) {
    state.player.joined_game_seconds = -1;
    state.player.last_salary_paid = 0;
    state.player.faction_reputation = 0;
    state.player.weekly_performance_score = PlayerEmployment{}.weekly_performance_score;
  }
  state.player.faction_id = faction_id;
  state.player.rank = (state.player.faction_id == 0) ? PlayerRank::None : rank;
}

void EconomyEngine::SetPlayerWeeklyPerformance(
    EconomyState& state,
    double performance_score) const {
  state.player.weekly_performance_score = std::clamp(performance_score, 0.0, 100.0);
}

int64_t EconomyEngine::DrainPendingPlayerWalletPayout(EconomyState& state) const {
  const int64_t payout = state.player.pending_wallet_payout;
  state.player.pending_wallet_payout = 0;
  return payout;
}

void EconomyEngine::OnNodeCaptured(
    EconomyState& state,
    int32_t node_id,
    int32_t old_faction_id,
    int32_t new_faction_id,
    const EconomyExternalContext& ctx,
    int32_t game_seconds,
    std::vector<EconomyEvent>& out_events) const {
  if (auto* n = FindNode(state, node_id); n != nullptr) {
    n->controller_faction_id = new_faction_id;
    n->loyalty = defs_.tunables.capture_initial_loyalty;
    n->loyalty_spending_eddies = 0;
    n->disruption_hours = defs_.tunables.capture_disruption_hours;
    n->intel_compromised_hours = 0;
    n->last_pushing_faction_id = 0;
  }
  if (auto* old_f = FindFaction(state, old_faction_id); old_f != nullptr) {
    old_f->week_nodes_lost += 1;
  }
  if (auto* new_f = FindFaction(state, new_faction_id); new_f != nullptr) {
    new_f->week_nodes_gained += 1;
  }
  RefreshSupplyChokepoints(state, ctx, game_seconds, out_events);
}

void EconomyEngine::OnConvoyArrived(
    EconomyState& state,
    int32_t faction_id,
    int32_t dest_node_id) const {
  auto* n = FindNode(state, dest_node_id);
  if (n != nullptr && n->controller_faction_id == faction_id &&
      n->supply_status == NodeSupplyStatus::Delayed) {
    n->supply_status = NodeSupplyStatus::Supplied;
  }
}

void EconomyEngine::OnConvoyIntercepted(
    EconomyState& state,
    int32_t faction_id,
    int32_t dest_node_id,
    TechCategory lost_category,
    int32_t lost_tier,
    int32_t lost_quantity,
    int32_t game_seconds,
    std::vector<EconomyEvent>& out_events) const {
  if (auto* fac = FindFaction(state, faction_id); fac != nullptr) {
    fac->week_convoy_losses += 1;
    if (lost_quantity > 0) {
      const size_t c = CategoryIndex(lost_category);
      const size_t t = static_cast<size_t>(ClampTier(lost_tier) - 1);
      int32_t& stock = fac->materiel_stock[c][t];
      stock = std::max(0, stock - lost_quantity);
      if (stock == 0) {
        out_events.push_back(EconomyEvent{
            EconomyEventType::MaterielDepleted,
            game_seconds,
            faction_id,
            static_cast<int32_t>(lost_category),
            ClampTier(lost_tier),
            0,
        });
      }
    }
  }
  if (auto* n = FindNode(state, dest_node_id); n != nullptr && n->controller_faction_id == faction_id) {
    n->disruption_hours =
        std::max(n->disruption_hours, defs_.tunables.convoy_intercept_disruption_hours);
    if (n->supply_status == NodeSupplyStatus::Supplied) {
      n->supply_status = NodeSupplyStatus::Delayed;
    }
  }
}

void EconomyEngine::OnLieutenantKilled(
    EconomyState& state,
    int32_t faction_id,
    bool is_hq_leader,
    int32_t game_seconds,
    std::vector<EconomyEvent>& out_events) const {
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr) {
    return;
  }
  const int64_t cost = is_hq_leader ? defs_.tunables.hq_leader_replacement_cost
                                    : defs_.tunables.lieutenant_replacement_cost;
  out_events.push_back(EconomyEvent{
      EconomyEventType::ReplacementCostCharged,
      game_seconds,
      faction_id,
      is_hq_leader ? 1 : 0,
      0,
      cost,
  });

  if (fac->eddies >= cost) {
    fac->eddies -= cost;
    fac->week_upkeep_paid += cost;
  } else {
    const int64_t paid = fac->eddies;
    const int64_t shortfall = cost - paid;
    fac->eddies = 0;
    fac->week_upkeep_paid += paid;
    ApplyDeficit(state, *fac, cost, shortfall, false, game_seconds, out_events);
  }
}

} // namespace neon::sim
