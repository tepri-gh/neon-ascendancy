#include "military.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace neon::sim {

namespace {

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

double CultureWeightForNodeType(NodeType type) {
  switch (type) {
    case NodeType::Economy:
      return 4.0;
    case NodeType::Espionage:
      return 3.0;
    case NodeType::Tech:
      return 2.0;
    case NodeType::Military:
      return 1.0;
  }
  return 1.0;
}

void EmitCasualties(
    int32_t faction_id, int32_t bloc_id, int32_t human_losses, int32_t robotics_losses,
    bool defending_other_bloc_node, int32_t game_seconds, std::vector<MilitaryEvent>& out_events) {
  out_events.push_back(MilitaryEvent{
      MilitaryEventType::CasualtiesSustained,
      game_seconds,
      faction_id,
      bloc_id,
      (robotics_losses << 1) | (defending_other_bloc_node ? 1 : 0),
      human_losses,
  });
}

void ResolveDepletedBattle(
    OffscreenBattle& battle, int32_t game_seconds, std::vector<MilitaryEvent>& out_events) {
  if (battle.attacker_troops > 0 && battle.defender_troops > 0) {
    return;
  }
  const bool attacker_won = battle.defender_troops <= 0;
  battle.status = attacker_won ? BattleStatus::AttackerWon : BattleStatus::DefenderWon;
  const bool player_present = battle.in_world_override;
  battle.in_world_override = false;
  out_events.push_back(MilitaryEvent{
      MilitaryEventType::BattleResolved,
      game_seconds,
      battle.battle_id,
      battle.target_node_id,
      attacker_won ? battle.attacker_faction_id : battle.defender_faction_id,
      attacker_won ? battle.attacker_troops : battle.defender_troops,
      player_present,
  });
}

} // namespace

int32_t FixedGarrisonHeadcountForSize(NodeSize size) {
  // Matches L22 / D1 fixed garrison sizes: small 8, medium 16, large 24, very_large 32.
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

MilitaryTunables DefaultMilitaryTunables() {
  return MilitaryTunables{};
}

MilitaryEngine::MilitaryEngine(MilitaryTunables tunables) : tunables_(std::move(tunables)) {}

MilitaryState MilitaryEngine::CreateInitialState(
    std::vector<BlocManpowerRuntime> initial_blocs) const {
  MilitaryState st;
  st.blocs = std::move(initial_blocs);
  for (auto& b : st.blocs) {
    b.reserve_manpower = std::max(0, b.reserve_manpower);
  }
  return st;
}

const BlocManpowerRuntime* MilitaryEngine::FindBlocConst(
    const MilitaryState& state, int32_t bloc_id) {
  for (const auto& b : state.blocs) {
    if (b.bloc_id == bloc_id) {
      return &b;
    }
  }
  return nullptr;
}

BlocManpowerRuntime* MilitaryEngine::FindBloc(MilitaryState& state, int32_t bloc_id) {
  for (auto& b : state.blocs) {
    if (b.bloc_id == bloc_id) {
      return &b;
    }
  }
  return nullptr;
}

const OffscreenBattle* MilitaryEngine::FindBattleConst(
    const MilitaryState& state, int32_t battle_id) {
  for (const auto& b : state.battles) {
    if (b.battle_id == battle_id) {
      return &b;
    }
  }
  return nullptr;
}

OffscreenBattle* MilitaryEngine::FindBattle(MilitaryState& state, int32_t battle_id) {
  for (auto& b : state.battles) {
    if (b.battle_id == battle_id) {
      return &b;
    }
  }
  return nullptr;
}

const OffscreenBattle* MilitaryEngine::FindActiveBattleAtNodeConst(
    const MilitaryState& state, int32_t node_id) {
  for (const auto& b : state.battles) {
    if (b.target_node_id == node_id && b.status == BattleStatus::Active) {
      return &b;
    }
  }
  return nullptr;
}

const MilitaryNodeSnapshot* MilitaryEngine::FindNodeSnapshot(
    const MilitaryExternalContext& ctx, int32_t node_id) const {
  for (const auto& n : ctx.nodes) {
    if (n.node_id == node_id) {
      return &n;
    }
  }
  return nullptr;
}

double MilitaryEngine::RoboticsSubstitutionShare(int32_t robotics_tier) const {
  const int32_t t = std::clamp(robotics_tier, 1, 5);
  return std::clamp(tunables_.robotics_substitution_share[static_cast<size_t>(t - 1)], 0.0, 0.8);
}

bool MilitaryEngine::HasActiveMaxTacEliteResponse(
    const MilitaryState& state,
    int32_t faction_id,
    const MilitaryExternalContext& ctx) const {
  for (const auto& b : state.blocs) {
    if (b.faction_id == faction_id && b.is_maxtac_elite &&
        ctx.refusing_bloc_ids.find(b.bloc_id) == ctx.refusing_bloc_ids.end()) {
      return true;
    }
  }
  return false;
}

int32_t MilitaryEngine::ComputeBlocReserveCap(
    const MilitaryState& state,
    int32_t bloc_id,
    const MilitaryExternalContext& ctx) const {
  const auto* bloc = FindBlocConst(state, bloc_id);
  if (bloc == nullptr) {
    return 0;
  }
  int32_t total_inf = 0;
  for (const auto& n : ctx.nodes) {
    if (n.controller_faction_id == bloc->faction_id && n.bloc_id == bloc_id) {
      total_inf += std::max(1, n.influence);
    }
  }
  return std::max(tunables_.min_bloc_reserve_cap, total_inf * tunables_.reserve_cap_per_node_influence);
}

int32_t MilitaryEngine::ComputeFactionActiveHumanManpower(
    const MilitaryState& state,
    int32_t faction_id,
    const MilitaryExternalContext& ctx) const {
  int32_t robotics_tier = 1;
  if (const auto tit = ctx.faction_fielded_tech.find(faction_id);
      tit != ctx.faction_fielded_tech.end()) {
    robotics_tier = tit->second.robotics_tier;
  }
  const double human_fraction = 1.0 - RoboticsSubstitutionShare(robotics_tier);

  int32_t standing_human = 0;
  for (const auto& n : ctx.nodes) {
    if (n.controller_faction_id != faction_id) {
      continue;
    }
    const double human_strength = std::clamp(
        std::clamp(n.strength, 0.0, 1.0) * human_fraction + n.human_strength_adjustment,
        0.0, 1.0);
    standing_human += static_cast<int32_t>(
        std::llround(FixedGarrisonHeadcountForSize(n.size) * human_strength));
  }

  int32_t reserve = 0;
  for (const auto& b : state.blocs) {
    if (b.faction_id == faction_id) {
      reserve += std::max(0, b.reserve_manpower);
    }
  }

  // Include active deployed assault squads still in the field (paid hourly until dead/returned).
  int32_t deployed = 0;
  for (const auto& bat : state.battles) {
    if (bat.status == BattleStatus::Active && bat.attacker_faction_id == faction_id) {
      const auto initial_humans = static_cast<int32_t>(
          std::llround(bat.attacker_initial_troops * human_fraction));
      deployed += std::max(0, initial_humans - bat.attacker_human_losses);
    }
  }

  return standing_human + reserve + deployed;
}

int32_t MilitaryEngine::ComputeFactionAvailableReserve(
    const MilitaryState& state,
    int32_t faction_id,
    const MilitaryExternalContext& ctx) const {
  int32_t total = 0;
  for (const auto& b : state.blocs) {
    if (b.faction_id == faction_id &&
        ctx.refusing_bloc_ids.find(b.bloc_id) == ctx.refusing_bloc_ids.end()) {
      total += std::max(0, b.reserve_manpower);
    }
  }
  return total;
}

DraftResult MilitaryEngine::DraftFromBloc(
    MilitaryState& state,
    int32_t bloc_id,
    int32_t requested_count,
    const MilitaryExternalContext& ctx,
    int32_t game_seconds,
    std::vector<MilitaryEvent>& out_events) const {
  DraftResult res;
  if (requested_count <= 0) {
    res.error = "requested_count must be positive";
    return res;
  }
  auto* bloc = FindBloc(state, bloc_id);
  if (bloc == nullptr) {
    res.error = "unknown bloc_id";
    return res;
  }
  if (ctx.refusing_bloc_ids.find(bloc_id) != ctx.refusing_bloc_ids.end()) {
    res.error = "bloc is refusing support and withholding manpower";
    return res;
  }
  if (bloc->reserve_manpower <= 0) {
    res.error = "bloc has no reserve manpower";
    return res;
  }

  const int32_t taken = std::min(requested_count, bloc->reserve_manpower);
  bloc->reserve_manpower -= taken;
  res.ok = true;
  res.drafted = taken;
  res.satisfaction_cost = static_cast<double>(taken) * tunables_.draft_satisfaction_cost_per_unit;

  out_events.push_back(MilitaryEvent{
      MilitaryEventType::BlocDrafted,
      game_seconds,
      bloc->faction_id,
      bloc_id,
      static_cast<int32_t>(std::llround(res.satisfaction_cost * 100.0)),
      taken,
  });
  return res;
}

double MilitaryEngine::ComputeUnitCombatRating(
    int32_t faction_id,
    NodeSize size,
    bool is_defender,
    bool defender_has_title,
    const MilitaryState& state,
    const MilitaryExternalContext& ctx,
    double attacker_intel_bonus,
    double defender_cover_penalty) const {
  FactionTechTiers tech;
  if (const auto tit = ctx.faction_fielded_tech.find(faction_id);
      tit != ctx.faction_fielded_tech.end()) {
    tech = tit->second;
  }
  const int32_t pl = ComputePowerLevel(tech.weapons_tier, tech.cyberware_tier, UnitRarity::Normal, size);
  double rating = static_cast<double>(pl);

  auto mods = BuildFactionBaseModifiers(faction_id);
  if (const auto mit = ctx.extra_modifiers.find(faction_id); mit != ctx.extra_modifiers.end()) {
    mods.insert(mods.end(), mit->second.begin(), mit->second.end());
  }
  rating = EvaluateModifier(ModifierTarget::PillarMilitaryStrength, rating, mods, 5.0);

  if (is_defender) {
    const double effective_cover = std::max(0.5, tunables_.defender_cover_bonus + defender_cover_penalty);
    rating *= effective_cover;
    rating = EvaluateModifier(ModifierTarget::NodeStrength, rating, mods, 5.0);
    if (!defender_has_title) {
      rating *= tunables_.untitled_defender_mul;
    }
    if (HasActiveMaxTacEliteResponse(state, faction_id, ctx)) {
      rating *= tunables_.maxtac_elite_response_bonus;
    }
  } else if (attacker_intel_bonus > 0.0) {
    rating *= (1.0 + attacker_intel_bonus);
  }
  return std::max(1.0, rating);
}

void MilitaryEngine::SplitAndEmitCasualties(
    int32_t faction_id,
    int32_t bloc_id,
    int32_t total_losses,
    bool defending_other_bloc_node,
    const MilitaryExternalContext& ctx,
    int32_t game_seconds,
    int32_t& out_human,
    int32_t& out_robotics,
    std::vector<MilitaryEvent>& out_events) const {
  out_human = 0;
  out_robotics = 0;
  if (total_losses <= 0) {
    return;
  }
  int32_t robotics_tier = 1;
  if (const auto tit = ctx.faction_fielded_tech.find(faction_id);
      tit != ctx.faction_fielded_tech.end()) {
    robotics_tier = tit->second.robotics_tier;
  }
  const double robo_share = RoboticsSubstitutionShare(robotics_tier);
  out_robotics = static_cast<int32_t>(std::llround(static_cast<double>(total_losses) * robo_share));
  out_robotics = std::clamp(out_robotics, 0, total_losses);
  out_human = total_losses - out_robotics;

  EmitCasualties(
      faction_id, bloc_id, out_human, out_robotics, defending_other_bloc_node, game_seconds,
      out_events);
}

int32_t MilitaryEngine::DrawFactionQrfTroops(
    MilitaryState& state,
    int32_t faction_id,
    int32_t preferred_bloc_id,
    int32_t requested,
    const MilitaryExternalContext& ctx) const {
  int32_t remaining = std::max(0, requested);
  int32_t drawn = 0;

  // Draw from the defending node's own bloc first, then other non-refusing blocs.
  if (preferred_bloc_id > 0 &&
      ctx.refusing_bloc_ids.find(preferred_bloc_id) == ctx.refusing_bloc_ids.end()) {
    if (auto* b = FindBloc(state, preferred_bloc_id); b != nullptr && b->faction_id == faction_id) {
      const int32_t take = std::min(remaining, b->reserve_manpower);
      b->reserve_manpower -= take;
      remaining -= take;
      drawn += take;
    }
  }
  for (auto& b : state.blocs) {
    if (remaining <= 0) {
      break;
    }
    if (b.faction_id != faction_id || b.bloc_id == preferred_bloc_id) {
      continue;
    }
    if (ctx.refusing_bloc_ids.find(b.bloc_id) != ctx.refusing_bloc_ids.end()) {
      continue;
    }
    const int32_t take = std::min(remaining, b.reserve_manpower);
    b.reserve_manpower -= take;
    remaining -= take;
    drawn += take;
  }
  return drawn;
}

LaunchAssaultResult MilitaryEngine::LaunchAssault(
    MilitaryState& state,
    int32_t attacker_faction_id,
    int32_t attacker_bloc_id,
    int32_t target_node_id,
    int32_t requested_troops,
    const MilitaryExternalContext& ctx,
    int32_t game_seconds) const {
  LaunchAssaultResult res;
  if (FindActiveBattleAtNodeConst(state, target_node_id) != nullptr) {
    res.error = "an active battle is already underway at target_node_id";
    return res;
  }
  const auto* node = FindNodeSnapshot(ctx, target_node_id);
  if (node == nullptr) {
    res.error = "unknown target_node_id";
    return res;
  }
  if (node->controller_faction_id == attacker_faction_id) {
    res.error = "attacker already controls target_node_id";
    return res;
  }

  const int32_t capped = std::clamp(requested_troops, 1, tunables_.max_assault_squad_size);
  auto* att_bloc = FindBloc(state, attacker_bloc_id);
  if (att_bloc == nullptr || att_bloc->faction_id != attacker_faction_id) {
    res.error = "unknown attacker_bloc_id";
    return res;
  }
  if (ctx.refusing_bloc_ids.find(attacker_bloc_id) != ctx.refusing_bloc_ids.end()) {
    res.error = "attacking bloc is refusing orders";
    return res;
  }
  if (att_bloc->reserve_manpower <= 0) {
    res.error = "attacking bloc has zero reserve manpower";
    return res;
  }

  const int32_t committed = std::min(capped, att_bloc->reserve_manpower);
  att_bloc->reserve_manpower -= committed;

  const int32_t def_headcount = std::max(
      1,
      static_cast<int32_t>(std::llround(
          static_cast<double>(FixedGarrisonHeadcountForSize(node->size)) *
          std::clamp(node->strength, 0.0, 1.0))));

  OffscreenBattle bat;
  bat.battle_id = state.next_battle_id++;
  bat.target_node_id = target_node_id;
  bat.attacker_faction_id = attacker_faction_id;
  bat.defender_faction_id = node->controller_faction_id;
  bat.attacker_bloc_id = attacker_bloc_id;
  bat.defender_bloc_id = node->bloc_id;
  bat.attacker_troops = committed;
  bat.defender_troops = def_headcount;
  bat.attacker_initial_troops = committed;
  bat.defender_initial_troops = def_headcount;
  bat.target_size = node->size;
  bat.is_hq_or_very_large = (node->is_hq || node->size == NodeSize::VeryLarge);
  bat.defender_has_title = (node->title_faction_id == node->controller_faction_id);
  bat.status = BattleStatus::Active;

  // Apply espionage-to-combat modifiers from attacker spy network and target node prep.
  const double spy_pen = ctx.GetSpyPenetration(attacker_faction_id, node->controller_faction_id);
  if (spy_pen >= 60.0) {
    bat.attacker_intel_bonus = tunables_.full_intel_combat_bonus;
  } else if (spy_pen >= 25.0) {
    bat.attacker_intel_bonus = tunables_.operational_intel_combat_bonus;
  }
  if (node->disruption_hours > 0) {
    bat.defender_qrf_suppressed = true;
  }
  if (node->intel_compromised_hours > 0) {
    bat.defender_cover_penalty = tunables_.compromised_defender_cover_penalty;
  }

  state.battles.push_back(bat);

  res.ok = true;
  res.battle_id = bat.battle_id;
  res.committed_troops = committed;
  res.events.push_back(MilitaryEvent{
      MilitaryEventType::AssaultLaunched,
      game_seconds,
      bat.battle_id,
      target_node_id,
      attacker_faction_id,
      committed,
  });
  return res;
}

bool MilitaryEngine::SetBattleInWorldOverride(
    MilitaryState& state, int32_t battle_id, bool in_world) const {
  auto* bat = FindBattle(state, battle_id);
  if (bat == nullptr || bat->status != BattleStatus::Active) {
    return false;
  }
  bat->in_world_override = in_world;
  return true;
}

bool MilitaryEngine::RecordGarrisonCasualty(
    MilitaryState& state,
    const GarrisonCasualtyReport& report,
    int32_t garrison_bloc_id,
    std::vector<MilitaryEvent>& out_events) const {
  const int32_t human_losses = report.is_robot ? 0 : 1;
  const int32_t robotics_losses = report.is_robot ? 1 : 0;
  const auto* active = FindActiveBattleAtNodeConst(state, report.node_id);
  if (active == nullptr) {
    EmitCasualties(
        report.faction_id, garrison_bloc_id, human_losses, robotics_losses, false,
        report.game_seconds, out_events);
    return true;
  }

  auto* battle = FindBattle(state, active->battle_id);
  const bool attacker = report.faction_id == battle->attacker_faction_id;
  if (!attacker && report.faction_id != battle->defender_faction_id) {
    return false;
  }
  auto& troops = attacker ? battle->attacker_troops : battle->defender_troops;
  if (troops <= 0) {
    return false;
  }
  --troops;
  auto& side_human_losses = attacker ? battle->attacker_human_losses : battle->defender_human_losses;
  auto& side_robotics_losses =
      attacker ? battle->attacker_robotics_losses : battle->defender_robotics_losses;
  side_human_losses += human_losses;
  side_robotics_losses += robotics_losses;

  EmitCasualties(
      report.faction_id, attacker ? battle->attacker_bloc_id : battle->defender_bloc_id,
      human_losses, robotics_losses, false, report.game_seconds, out_events);
  ResolveDepletedBattle(*battle, report.game_seconds, out_events);
  return true;
}

bool MilitaryEngine::AbortBattle(
    MilitaryState& state, int32_t battle_id, int32_t /*game_seconds*/,
    std::vector<MilitaryEvent>& /*out_events*/) const {
  auto* battle = FindBattle(state, battle_id);
  if (battle == nullptr || battle->status != BattleStatus::Active) {
    return false;
  }
  battle->status = BattleStatus::Aborted;
  battle->in_world_override = false;
  if (auto* bloc = FindBloc(state, battle->attacker_bloc_id); bloc != nullptr) {
    // These troops were already drafted. Recruitment caps apply to new recruits.
    bloc->reserve_manpower += battle->attacker_troops;
  }
  return true;
}

bool MilitaryEngine::RecordInWorldBattleCasualties(
    MilitaryState& state,
    int32_t battle_id,
    int32_t attacker_losses,
    int32_t defender_losses,
    const MilitaryExternalContext& ctx,
    int32_t game_seconds,
    std::vector<MilitaryEvent>& out_events) const {
  auto* bat = FindBattle(state, battle_id);
  if (bat == nullptr || bat->status != BattleStatus::Active) {
    return false;
  }

  const int32_t actual_att = std::clamp(attacker_losses, 0, bat->attacker_troops);
  const int32_t actual_def = std::clamp(defender_losses, 0, bat->defender_troops);
  bat->attacker_troops -= actual_att;
  bat->defender_troops -= actual_def;

  int32_t ah = 0, ar = 0, dh = 0, dr = 0;
  SplitAndEmitCasualties(
      bat->attacker_faction_id, bat->attacker_bloc_id, actual_att, false, ctx, game_seconds, ah, ar,
      out_events);
  SplitAndEmitCasualties(
      bat->defender_faction_id, bat->defender_bloc_id, actual_def, false, ctx, game_seconds, dh, dr,
      out_events);
  bat->attacker_human_losses += ah;
  bat->attacker_robotics_losses += ar;
  bat->defender_human_losses += dh;
  bat->defender_robotics_losses += dr;

  ResolveDepletedBattle(*bat, game_seconds, out_events);
  return true;
}

int32_t MilitaryEngine::RecordHustleEncounterAttrition(
    MilitaryState& state,
    int32_t faction_id,
    int32_t bloc_id,
    int32_t kills,
    const MilitaryExternalContext& ctx,
    int32_t game_seconds,
    std::vector<MilitaryEvent>& out_events) const {
  if (kills <= 0) {
    return 0;
  }
  int32_t drained = 0;
  if (auto* b = FindBloc(state, bloc_id); b != nullptr && b->faction_id == faction_id) {
    drained = std::min(kills, b->reserve_manpower);
    b->reserve_manpower -= drained;
  } else {
    int32_t rem = kills;
    for (auto& blk : state.blocs) {
      if (blk.faction_id == faction_id && rem > 0) {
        const int32_t take = std::min(rem, blk.reserve_manpower);
        blk.reserve_manpower -= take;
        rem -= take;
        drained += take;
      }
    }
  }
  int32_t h = 0, r = 0;
  SplitAndEmitCasualties(faction_id, bloc_id, kills, false, ctx, game_seconds, h, r, out_events);
  return drained;
}

void MilitaryEngine::StepHour(
    MilitaryState& state,
    int32_t game_seconds,
    const MilitaryExternalContext& ctx,
    std::vector<MilitaryEvent>& out_events) const {
  for (auto& bat : state.battles) {
    if (bat.status != BattleStatus::Active || bat.in_world_override) {
      continue;
    }

    bat.hours_elapsed += 1;
    const auto* node = FindNodeSnapshot(ctx, bat.target_node_id);

    // 1. QRF Reinforcements (adjacent friendly nodes vs HQ internal reserve waves).
    // Suppressed entirely when node is sabotaged/disrupted; delayed +1h under Full attacker intel.
    const int32_t qrf_delay =
        (bat.attacker_intel_bonus >= tunables_.full_intel_combat_bonus - 1e-6)
            ? tunables_.full_intel_qrf_delay_hours
            : 0;
    const int32_t first_wave_hour = tunables_.qrf_adjacent_trigger_hour + qrf_delay;
    const int32_t second_wave_hour = tunables_.qrf_hq_second_wave_hour + qrf_delay;
    if (!bat.defender_qrf_suppressed) {
      if (bat.is_hq_or_very_large) {
        const bool wave_due =
            (bat.qrf_waves_called == 0 && bat.hours_elapsed == first_wave_hour) ||
            (bat.qrf_waves_called == 1 && bat.hours_elapsed == second_wave_hour);
        if (wave_due && bat.qrf_waves_called < tunables_.qrf_hq_max_waves) {
          const int32_t wave = DrawFactionQrfTroops(
              state, bat.defender_faction_id, bat.defender_bloc_id,
              tunables_.qrf_hq_internal_wave_size, ctx);
          if (wave > 0) {
            bat.defender_troops += wave;
            bat.qrf_waves_called += 1;
            out_events.push_back(MilitaryEvent{
                MilitaryEventType::QrfDispatched,
                game_seconds,
                bat.battle_id,
                bat.target_node_id,
                bat.defender_faction_id,
                wave,
            });
          }
        }
      } else if (bat.qrf_waves_called == 0 &&
                 bat.hours_elapsed == first_wave_hour &&
                 node != nullptr && node->adjacent_friendly_nodes > 0) {
        const int32_t wave = DrawFactionQrfTroops(
            state, bat.defender_faction_id, bat.defender_bloc_id,
            tunables_.qrf_adjacent_wave_size, ctx);
        if (wave > 0) {
          bat.defender_troops += wave;
          bat.qrf_waves_called += 1;
          out_events.push_back(MilitaryEvent{
              MilitaryEventType::QrfDispatched,
              game_seconds,
              bat.battle_id,
              bat.target_node_id,
              bat.defender_faction_id,
              wave,
          });
        }
      }
    }

    // 2. Deterministic multi-hour combat exchange.
    const double att_unit = ComputeUnitCombatRating(
        bat.attacker_faction_id, bat.target_size, false, true, state, ctx,
        bat.attacker_intel_bonus, 0.0);
    const double def_unit = ComputeUnitCombatRating(
        bat.defender_faction_id, bat.target_size, true, bat.defender_has_title, state, ctx,
        0.0, bat.defender_cover_penalty);

    const double att_power = static_cast<double>(bat.attacker_troops) * att_unit;
    const double def_power = static_cast<double>(bat.defender_troops) * def_unit;
    const double ratio_att = att_power / std::max(1.0, def_power);
    const double ratio_def = def_power / std::max(1.0, att_power);

    int32_t def_losses = std::max(
        1,
        static_cast<int32_t>(std::llround(
            static_cast<double>(bat.defender_troops) * tunables_.hourly_casualty_rate *
            std::clamp(ratio_att, 0.35, 2.5))));
    int32_t att_losses = std::max(
        1,
        static_cast<int32_t>(std::llround(
            static_cast<double>(bat.attacker_troops) * tunables_.hourly_casualty_rate *
            std::clamp(ratio_def, 0.35, 2.5))));

    def_losses = std::min(def_losses, bat.defender_troops);
    att_losses = std::min(att_losses, bat.attacker_troops);

    bat.defender_troops -= def_losses;
    bat.attacker_troops -= att_losses;

    int32_t ah = 0, ar = 0, dh = 0, dr = 0;
    SplitAndEmitCasualties(
        bat.attacker_faction_id, bat.attacker_bloc_id, att_losses, false, ctx, game_seconds, ah, ar,
        out_events);
    SplitAndEmitCasualties(
        bat.defender_faction_id, bat.defender_bloc_id, def_losses, false, ctx, game_seconds, dh, dr,
        out_events);
    bat.attacker_human_losses += ah;
    bat.attacker_robotics_losses += ar;
    bat.defender_human_losses += dh;
    bat.defender_robotics_losses += dr;

    ResolveDepletedBattle(bat, game_seconds, out_events);
  }
}

void MilitaryEngine::StepDay(
    MilitaryState& state,
    int32_t /*game_seconds*/,
    const MilitaryExternalContext& ctx,
    std::vector<MilitaryEvent>& /*out_events*/) const {
  // Daily per-bloc manpower regeneration from military nodes + culture recruitment.
  for (auto& bloc : state.blocs) {
    const int32_t cap = ComputeBlocReserveCap(state, bloc.bloc_id, ctx);
    if (bloc.reserve_manpower >= cap) {
      continue;
    }

    double daily_regen = tunables_.base_daily_regen_per_bloc;
    for (const auto& n : ctx.nodes) {
      if (n.controller_faction_id != bloc.faction_id || n.bloc_id != bloc.bloc_id) {
        continue;
      }
      if (n.type == NodeType::Military) {
        daily_regen += tunables_.military_node_daily_regen[SizeIndex(n.size)];
      }
      daily_regen += CultureWeightForNodeType(n.type) * tunables_.culture_recruitment_factor;
    }

    auto mods = BuildFactionBaseModifiers(bloc.faction_id);
    if (const auto mit = ctx.extra_modifiers.find(bloc.faction_id);
        mit != ctx.extra_modifiers.end()) {
      mods.insert(mods.end(), mit->second.begin(), mit->second.end());
    }
    daily_regen = EvaluateModifier(ModifierTarget::BlocManpowerRegen, daily_regen, mods, 0.1);
    if (ctx.chokepoint_factions.find(bloc.faction_id) != ctx.chokepoint_factions.end()) {
      daily_regen *= tunables_.chokepoint_regen_mul;
    }

    bloc.regen_accumulator += daily_regen;
    const int32_t whole = static_cast<int32_t>(std::floor(bloc.regen_accumulator));
    if (whole > 0) {
      bloc.regen_accumulator -= static_cast<double>(whole);
      bloc.reserve_manpower = std::min(cap, bloc.reserve_manpower + whole);
    }
  }
}

} // namespace neon::sim
