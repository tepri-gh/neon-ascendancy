#include "world_sim.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <unordered_set>
#include <utility>

#include "contract_runner.hpp"

namespace neon::sim {
namespace {

constexpr int32_t kContractReputation = 10;
constexpr int32_t kCovertOpReputation = 10;
constexpr int32_t kBattleVictoryReputation = 15;
// P-06: standing lost when V clears an NCPD warrant on their own gang.
constexpr int32_t kOwnFactionBountyReputationPenalty = 5;
constexpr int32_t kBreakingShockBasisPoints = 500;

std::string FactionName(const WorldSimState& state, int32_t faction_id) {
  const auto* faction = PoliticsEngine::FindFactionConst(state.politics, faction_id);
  if (faction == nullptr) {
    return faction_id <= 0 ? "Unaffiliated" : "Faction " + std::to_string(faction_id);
  }
  return faction->display_name.empty() ? faction->original_display_name : faction->display_name;
}

std::string BlocName(const WorldSimState& state, int32_t bloc_id) {
  const auto* bloc = PoliticsEngine::FindBlocConst(state.politics, bloc_id);
  if (bloc == nullptr || bloc->display_name.empty()) {
    return "Bloc #" + std::to_string(bloc_id);
  }
  return bloc->display_name;
}

bool FactionCanPayEddies(const WorldSimState& state, int32_t faction_id, int64_t amount) {
  if (amount <= 0) {
    return true;
  }
  const auto* faction = EconomyEngine::FindFactionConst(state.economy, faction_id);
  return faction != nullptr && faction->eddies >= amount;
}

void TransferFactionEddies(
    WorldSimState& state, int32_t from_faction_id, int32_t to_faction_id, int64_t amount) {
  if (amount <= 0) {
    return;
  }
  if (auto* from = EconomyEngine::FindFaction(state.economy, from_faction_id); from != nullptr) {
    from->eddies = std::max<int64_t>(0, from->eddies - amount);
  }
  if (auto* to = EconomyEngine::FindFaction(state.economy, to_faction_id); to != nullptr) {
    to->eddies += amount;
  }
}

int32_t AdjustStanding(
    std::unordered_map<int32_t, int32_t>& table, int32_t key, int32_t delta) {
  const auto it = table.find(key);
  const int32_t before = (it != table.end()) ? it->second : 0;
  const int32_t after = ClampPersonalStanding(before + delta);
  table[key] = after;
  return after - before;
}

std::string FormatSignedDelta(int32_t delta) {
  return (delta >= 0 ? "+" : "") + std::to_string(delta);
}

bool IsPlayerFaction(const WorldSimState& state, int32_t faction_id) {
  return faction_id > 0 && state.economy.player.faction_id == faction_id;
}

} // namespace

namespace {
constexpr int32_t kMinimumInitialBlocReserve = 12;
}

WorldSimEngine::WorldSimEngine(WorldSimDefs defs)
    : highest_world_faction_id_(defs.highest_world_faction_id),
      hustle_sites_(std::move(defs.hustle_sites)),
      economy_(std::move(defs.economy)),
      territory_(std::move(defs.territory)),
      politics_(std::move(defs.politics)),
      military_(std::move(defs.military)),
      espionage_(std::move(defs.espionage)),
      market_(std::move(defs.market)),
      ai_(std::move(defs.ai)) {}

const HustleSiteDef* WorldSimEngine::FindHustleSite(int32_t site_id) const {
  for (const auto& hs : hustle_sites_) {
    if (hs.site_id == site_id) {
      return &hs;
    }
  }
  return nullptr;
}

WorldSimState WorldSimEngine::CreateInitialState(
    uint64_t rng_seed,
    int32_t start_game_seconds,
    std::vector<FactionPolitics> initial_factions,
    std::vector<BlocRuntime> initial_blocs,
    std::vector<PairRelationState> initial_relations,
    const std::unordered_map<int32_t, FactionTechTiers>& starting_tech,
    const std::vector<GarrisonNodeAnchors>& garrison_anchors,
    std::vector<PactRecord> initial_pacts) const {
  WorldSimState st;
  st.clock.last_processed_seconds = start_game_seconds;

  std::vector<int32_t> faction_ids;
  faction_ids.reserve(initial_factions.size());
  for (const auto& f : initial_factions) {
    faction_ids.push_back(f.faction_id);
  }

  st.territory = territory_.CreateInitialState(start_game_seconds);
  st.politics = politics_.CreateInitialState(
      rng_seed,
      std::move(initial_factions),
      std::move(initial_blocs),
      std::move(initial_relations),
      std::move(initial_pacts));

  // Assign each territory node to its controller's leading bloc if unassigned.
  std::unordered_map<int32_t, int32_t> default_bloc_by_faction;
  for (const auto& f : st.politics.factions) {
    if (f.leading_bloc_id > 0) {
      default_bloc_by_faction[f.faction_id] = f.leading_bloc_id;
    }
  }
  for (const auto& b : st.politics.blocs) {
    if (default_bloc_by_faction.find(b.faction_id) == default_bloc_by_faction.end()) {
      default_bloc_by_faction[b.faction_id] = b.bloc_id;
    }
  }
  for (auto& tn : st.territory.nodes) {
    if (tn.bloc_id == 0) {
      if (const auto bit = default_bloc_by_faction.find(tn.controller_faction_id);
          bit != default_bloc_by_faction.end()) {
        tn.bloc_id = bit->second;
      }
    }
  }

  // Build mirrored EconomyNodeRuntime list from TerritoryState.
  std::vector<NodeEconomyRuntime> econ_nodes;
  econ_nodes.reserve(st.territory.nodes.size());
  for (const auto& tn : st.territory.nodes) {
    const auto* tdef = territory_.FindNodeDef(tn.node_id);
    NodeEconomyRuntime en;
    en.node_id = tn.node_id;
    en.controller_faction_id = tn.controller_faction_id;
    en.title_faction_id = tn.title_faction_id;
    en.garrison_strength = tn.strength;
    en.loyalty = economy_.Defs().tunables.initial_loyalty;
    if (tdef != nullptr) {
      en.netrunner_count = (tdef->size == NodeSize::VeryLarge) ? 3
                           : (tdef->size == NodeSize::Large ? 2 : 1);
    }
    econ_nodes.push_back(en);
  }
  st.economy = economy_.CreateInitialState(start_game_seconds, faction_ids, starting_tech, econ_nodes);

  // Build per-bloc Military manpower pools proportional to initial held influence.
  std::vector<BlocManpowerRuntime> mil_blocs;
  mil_blocs.reserve(st.politics.blocs.size());
  for (const auto& b : st.politics.blocs) {
    const int32_t bloc_inf = territory_.ComputeBlocInfluence(st.territory, b.faction_id, b.bloc_id);
    BlocManpowerRuntime bm;
    bm.bloc_id = b.bloc_id;
    bm.faction_id = b.faction_id;
    bm.reserve_manpower = std::max(kMinimumInitialBlocReserve, bloc_inf * 4);
    bm.is_maxtac_elite =
        (std::find(b.traits.begin(), b.traits.end(), "elite_response") != b.traits.end());
    mil_blocs.push_back(bm);
  }
  st.military = military_.CreateInitialState(std::move(mil_blocs));
  st.espionage = espionage_.CreateInitialState(rng_seed ^ 0x455350494FULL);
  st.market = market_.CreateInitialState(rng_seed ^ 0x4D41524B4554ULL);
  st.ai = ai_.CreateInitialState(rng_seed ^ 0x464143544149ULL);

  if (!garrison_anchors.empty()) {
    st.people.SeedFromGarrisonNodes(garrison_anchors);
  }
  const auto seeded_pol = st.people.SeedPoliticians();
  st.politics.city_hall.mayor_person_id = seeded_pol.mayor_person_id;
  st.politics.city_hall.deputy_mayor_person_id = seeded_pol.deputy_mayor_person_id;
  st.politics.city_hall.party_candidate_person_ids = seeded_pol.party_candidate_person_ids;

  // Initial active manpower sync for Economy.
  const auto mctx = BuildMilitaryContext(st);
  SyncActiveManpowerToEconomy(st, mctx);
  SeedInitialWorldActivity(st, start_game_seconds);

  // P-06: Day-0 rotating NCPD Criminal Bounties so freelance V has immediate contracts (idempotent:
  // the rotation only tops up to 4-6 offers if the Day-0 board refresh already ran it).
  if (!hustle_sites_.empty()) {
    std::vector<MissionEvent> init_bounty_events;
    ai_.RefreshBountyBoard(st.ai, BuildFactionAiSnapshot(st), start_game_seconds, init_bounty_events);
  }
  return st;
}

void WorldSimEngine::SeedInitialWorldActivity(WorldSimState& state, int32_t game_seconds) const {
  if (!state.autonomous_ai_enabled) {
    return;
  }
  WorldSimStepResult discarded;
  std::vector<AiActionIntent> intents;
  std::vector<MissionEvent> mie;
  ai_.SeedInitialActivity(state.ai, BuildFactionAiSnapshot(state), game_seconds, intents, mie);
  ExecuteAiIntents(state, intents, game_seconds, discarded);
  ai_.RefreshMissionBoard(state.ai, BuildFactionAiSnapshot(state), game_seconds, mie,
                          /*include_upkeep_jobs=*/false);
}

bool WorldSimEngine::IsFactionJoinable(const WorldSimState& state, int32_t faction_id) {
  if (faction_id <= 0 || faction_id == kScavFactionId) return false;
  const auto* faction = PoliticsEngine::FindFactionConst(state.politics, faction_id);
  if (faction == nullptr || faction->kind != FactionKind::Territorial ||
      EconomyEngine::FindFactionConst(state.economy, faction_id) == nullptr) {
    return false;
  }
  if (std::any_of(state.territory.nodes.begin(), state.territory.nodes.end(), [faction_id](const auto& node) {
        return node.controller_faction_id == faction_id;
      })) {
    return true;
  }
  const auto* reserves = MilitaryEngine::FindBlocConst(state.military, faction->leading_bloc_id);
  return faction->player_founded && reserves != nullptr && reserves->reserve_manpower > 0;
}

PlayerAffiliationResult WorldSimEngine::JoinFaction(
    WorldSimState& state, int32_t faction_id, int32_t game_seconds) const {
  if (state.economy.player.faction_id > 0) {
    return {{}, "Resign from your current faction first."};
  }
  if (!IsFactionJoinable(state, faction_id)) {
    return {{}, "This faction is not recruiting."};
  }
  const int32_t standing = state.economy.player.GetFactionStanding(faction_id);
  if (standing < kMinEnlistStanding) {
    return {{},
            "Requires Friendly standing (" + std::to_string(standing) + "/" +
                std::to_string(kMinEnlistStanding) + ") with " + FactionName(state, faction_id) +
                " — complete contracts for them first."};
  }
  economy_.SetPlayerEmployment(state.economy, faction_id, PlayerRank::Grunt);
  state.economy.player.led_bloc_id = 0;
  state.economy.player.joined_game_seconds = game_seconds;
  return {{SimEventType::FactionJoined, game_seconds, faction_id}, {}};
}

PlayerAffiliationResult WorldSimEngine::LeaveFaction(WorldSimState& state, int32_t game_seconds) const {
  const int32_t faction_id = state.economy.player.faction_id;
  if (faction_id <= 0) {
    return {{}, "You are already freelance."};
  }
  // Player leadership is derived from employment. PersonLedger seats belong to NPCs.
  economy_.SetPlayerEmployment(state.economy, 0, PlayerRank::None);
  state.economy.player.led_bloc_id = 0;
  return {{SimEventType::FactionLeft, game_seconds, faction_id}, {}};
}

bool WorldSimEngine::IsValidDoctrineKey(std::string_view key) {
  return key == "street_muscle" || key == "netrunner_cell" ||
         key == "chrome_syndicate" || key == "black_ops_sec";
}

bool WorldSimEngine::IsValidEmblemKey(std::string_view key) {
  return key == "na_emblem_viper" || key == "na_emblem_crown" ||
         key == "na_emblem_skull" || key == "na_emblem_bolt" ||
         key == "na_emblem_hex" || key == "na_emblem_eye" ||
         key == "na_emblem_blade" || key == "na_emblem_shield" ||
         key == "na_emblem_phoenix" || key == "na_emblem_tower";
}

int32_t WorldSimEngine::ResolvePlayerLedBlocId(const WorldSimState& state) {
  const auto& player = state.economy.player;
  if (player.faction_id <= 0 || player.rank != PlayerRank::SubLeader) {
    return 0;
  }
  const auto* pf = PoliticsEngine::FindFactionConst(state.politics, player.faction_id);
  if (pf == nullptr) return 0;
  // Keep bound bloc if it still belongs to this faction.
  if (player.led_bloc_id > 0) {
    if (const auto* b = PoliticsEngine::FindBlocConst(state.politics, player.led_bloc_id);
        b != nullptr && b->faction_id == player.faction_id) {
      return b->bloc_id;
    }
  }
  // Prefer highest-standing non-leading bloc in the faction (with >=1 node preferred),
  // falling back to any non-leading bloc, or leading bloc in a single-bloc faction.
  std::unordered_map<int32_t, int32_t> nodes_by_bloc;
  for (const auto& tn : state.territory.nodes) {
    if (tn.controller_faction_id == player.faction_id && tn.bloc_id > 0) {
      nodes_by_bloc[tn.bloc_id] += 1;
    }
  }
  int32_t best_id = 0;
  int32_t best_score = std::numeric_limits<int32_t>::min();
  for (const auto& b : state.politics.blocs) {
    if (b.faction_id != player.faction_id) continue;
    const bool is_leading = (b.bloc_id == pf->leading_bloc_id);
    const int32_t ncnt = nodes_by_bloc[b.bloc_id];
    const int32_t standing = player.GetBlocStanding(b.bloc_id);
    const int32_t score = (is_leading ? 0 : 10000) + (ncnt > 0 ? 1000 : 0) + standing * 10 - b.bloc_id;
    if (score > best_score) {
      best_score = score;
      best_id = b.bloc_id;
    }
  }
  return best_id;
}

PlayerAffiliationResult WorldSimEngine::FoundPlayerOrg(
    WorldSimState& state,
    std::string display_name,
    bool is_corporation,
    int32_t home_node_id,
    std::string_view tech_track_code,
    int32_t game_seconds,
    int64_t player_real_eddies) const {
  if (home_node_id != 0) {
    return {{}, "Founding starts without territory. Claim a node after founding."};
  }
  PlayerOrgFoundingOptions opts;
  opts.display_name = std::move(display_name);
  opts.is_corporation = is_corporation;
  opts.target_node_id = 0;
  opts.tech_track_code = std::string(tech_track_code);
  opts.player_street_cred = PlayerOrgMinStreetCred(is_corporation);
  opts.player_real_eddies = player_real_eddies;
  // Legacy callers pre-dating City Hall personal favor meet the charter floor.
  const size_t mp = static_cast<size_t>(state.politics.city_hall.seated_party);
  const double saved_favor = state.economy.player.personal_party_favor[mp];
  if (is_corporation && saved_favor < kMinCorpCharterCityHallFavor) {
    state.economy.player.personal_party_favor[mp] = kMinCorpCharterCityHallFavor;
  }
  const auto res = FoundPlayerOrgWithOptions(state, opts, game_seconds, nullptr);
  if (!res.Ok()) {
    state.economy.player.personal_party_favor[mp] = saved_favor;
  }
  return res;
}

PlayerAffiliationResult WorldSimEngine::FoundPlayerOrgWithOptions(
    WorldSimState& state,
    const PlayerOrgFoundingOptions& opts,
    int32_t game_seconds,
    WorldSimStepResult* out_events) const {
  if (state.economy.player.faction_id > 0) {
    return {{}, "Resign from your current faction first."};
  }
  std::string display_name = opts.display_name;
  const auto first = display_name.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return {{}, "Enter an organization name."};
  const auto last = display_name.find_last_not_of(" \t\r\n");
  display_name = display_name.substr(first, last - first + 1);

  const int32_t min_sc = PlayerOrgMinStreetCred(opts.is_corporation);
  if (opts.player_street_cred < min_sc) {
    return {{},
            opts.is_corporation
                ? "Requires Street Cred > 20 to incorporate."
                : "Requires Street Cred > 10 to found a gang."};
  }

  const size_t seated_party_idx = std::min<size_t>(
      2U, static_cast<size_t>(state.politics.city_hall.seated_party));
  if (opts.is_corporation &&
      state.economy.player.personal_party_favor[seated_party_idx] + 1e-6 <
          kMinCorpCharterCityHallFavor) {
    return {{}, "City Hall charter requires >= 30 personal favor with the seated Mayor's party."};
  }

  const int64_t base_fee = PlayerOrgFoundingFee(opts.is_corporation);
  const bool do_buyout = opts.is_corporation && opts.corp_hq_buyout && opts.target_node_id > 0;
  const int64_t total_cost = base_fee + (do_buyout ? kCorpHqBuyoutFee : 0);
  if (opts.player_real_eddies < total_cost) {
    return {{}, "You cannot afford the founding capital."};
  }

  // Validate target HQ node when specified.
  int32_t target_prev_owner = 0;
  if (opts.target_node_id > 0) {
    const auto* ndef = territory_.FindNodeDef(opts.target_node_id);
    const auto* tnode = TerritoryEngine::FindNodeConst(state.territory, opts.target_node_id);
    if (ndef == nullptr || tnode == nullptr) {
      return {{}, "Unknown target HQ node."};
    }
    if (ndef->is_hq) {
      return {{}, "Cannot target a faction's main HQ for initial founding."};
    }
    if (tnode->contested_by_faction_id > 0) {
      return {{}, "Target node is already under active assault."};
    }
    target_prev_owner = tnode->controller_faction_id;
    if (do_buyout && target_prev_owner == kScavFactionId) {
      return {{}, "Cannot peacefully buy out a Scavenger den; launch a hostile takeover."};
    }
    if (do_buyout && target_prev_owner > 0 &&
        state.economy.player.GetFactionStanding(target_prev_owner) <= -25) {
      return {{}, "Hostile faction refuses a peaceful corporate buyout; launch a takeover."};
    }
  }

  // Keep the Phase 1 ID and all world.db IDs reserved even when they are absent from this snapshot.
  int32_t last_faction_id = std::max(kPlayerFactionIdBase, highest_world_faction_id_);
  for (const auto& faction : state.politics.factions) {
    last_faction_id = std::max(last_faction_id, faction.faction_id);
  }
  int32_t last_bloc_id = 0;
  for (const auto& bloc : state.politics.blocs) last_bloc_id = std::max(last_bloc_id, bloc.bloc_id);
  if (last_faction_id == std::numeric_limits<int32_t>::max() ||
      last_bloc_id == std::numeric_limits<int32_t>::max()) {
    return {{}, "No organization slots remain."};
  }
  const int32_t faction_id = last_faction_id + 1;
  const int32_t bloc_id = last_bloc_id + 1;

  std::string tech_track_code = opts.tech_track_code;
  auto founded = economy_.CreateInitialState(game_seconds, {faction_id}, {}, {});
  if (tech_track_code.empty()) {
    const auto tracks = ListPlayerSelectableSpecialTracks(economy_.Defs().special_tech);
    if (!tracks.empty()) tech_track_code = tracks.front()->track_code;
  }
  const auto tech = economy_.AssignPlayerSpecialTechTrack(founded, faction_id, tech_track_code);
  if (!tech.ok) return {{}, tech.error};

  if (opts.is_corporation) {
    MarketTicker ticker;
    std::string sym;
    for (char ch : opts.ticker_override) {
      if (std::isalnum(static_cast<unsigned char>(ch))) {
        sym.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
      }
    }
    if (sym.size() < 2U || sym.size() > 5U ||
        MarketEngine::FindTickerConst(state.market, sym) != nullptr) {
      sym = "V" + std::to_string(faction_id);
    }
    ticker.symbol = std::move(sym);
    ticker.display_name = display_name;
    ticker.linked_faction_id = faction_id;
    ticker.kind = TickerKind::PlayerCorp;
    if (!market_.RegisterTicker(state.market, std::move(ticker))) {
      return {{}, "The exchange could not register this corporation."};
    }
  }

  const std::string doctrine = IsValidDoctrineKey(opts.doctrine_key)
                                   ? opts.doctrine_key
                                   : (opts.is_corporation ? "black_ops_sec" : "street_muscle");
  const std::string style = IsValidVisualStyleKey(opts.visual_style_key)
                                ? opts.visual_style_key
                                : (opts.is_corporation ? "Militech" : "Afterlife");
  const std::string emblem = IsValidEmblemKey(opts.emblem_key)
                                 ? opts.emblem_key
                                 : (opts.is_corporation ? "na_emblem_tower" : "na_emblem_viper");
  const uint32_t color_rgba = opts.custom_color_rgba != 0U ? opts.custom_color_rgba : 0x00F0FFFFU;

  // Capital is paid by V and administered through the regular faction treasury.
  auto& fe = founded.factions.front();
  fe.eddies = base_fee;
  if (doctrine == "chrome_syndicate") {
    fe.eddies += 25000;
  } else if (doctrine == "netrunner_cell") {
    fe.intel += 35.0;
  } else if (doctrine == "black_ops_sec") {
    fe.materiel_stock[0][0] += 20;
    fe.materiel_stock[1][0] += 20;
  }
  state.economy.factions.push_back(std::move(fe));

  FactionPolitics faction;
  faction.faction_id = faction_id;
  faction.archetype = opts.is_corporation ? FactionArchetype::Corporation : FactionArchetype::Syndicate;
  faction.display_name = std::move(display_name);
  faction.original_display_name = faction.display_name;
  faction.government = DefaultGovernmentForArchetype(faction.archetype);
  faction.leading_bloc_id = bloc_id;
  faction.player_founded = true;
  faction.visual_style_key = style;
  faction.custom_color_rgba = color_rgba;
  faction.emblem_key = emblem;
  faction.doctrine_key = doctrine;
  faction.founding_grace_until_seconds = game_seconds + kFoundingGraceDays * kSecondsPerDay;
  faction.sub_bloc_milestones_unlocked = 0;
  if (doctrine == "netrunner_cell") {
    faction.political_influence += 15.0;
  }
  faction.party_favor = politics_.ComputeBaselinePartyFavor(faction_id, faction.archetype);
  for (size_t i = 0; i < 3U; ++i) {
    faction.party_favor[i] = std::max(faction.party_favor[i], state.economy.player.personal_party_favor[i]);
  }
  for (const auto& other : state.politics.factions) {
    if (other.faction_id <= 0) continue;
    const auto level = other.faction_id == kScavFactionId ? RelationLevel::Hostile : RelationLevel::Neutral;
    state.politics.relations.push_back({other.faction_id, faction_id, level});
  }
  state.politics.factions.push_back(std::move(faction));

  BlocRuntime bloc;
  bloc.bloc_id = bloc_id;
  bloc.faction_id = faction_id;
  bloc.display_name = opts.is_corporation ? "Executive Core" : "Founding Crew";
  bloc.demand = 40.0;
  bloc.satisfaction = 82.0;
  state.politics.blocs.push_back(std::move(bloc));

  BlocManpowerRuntime reserves;
  reserves.bloc_id = bloc_id;
  reserves.faction_id = faction_id;
  reserves.reserve_manpower = kMinimumInitialBlocReserve;
  if (doctrine == "street_muscle") {
    reserves.reserve_manpower += 12;
  } else if (doctrine == "black_ops_sec") {
    reserves.reserve_manpower += 8;
  }
  state.military.blocs.push_back(reserves);
  economy_.SetPlayerEmployment(state.economy, faction_id, PlayerRank::Leader);
  state.economy.player.joined_game_seconds = game_seconds;
  state.economy.player.led_bloc_id = bloc_id;

  SyncActiveManpowerToEconomy(state, BuildMilitaryContext(state));

  int32_t takeover_battle_id = 0;
  WorldSimStepResult local_events;
  auto& ev_sink = out_events != nullptr ? *out_events : local_events;
  if (opts.target_node_id > 0) {
    if (do_buyout) {
      if (auto* prev_ef = EconomyEngine::FindFaction(state.economy, target_prev_owner);
          prev_ef != nullptr) {
        prev_ef->eddies += kCorpHqBuyoutFee;
      }
      std::vector<TerritoryEvent> te;
      territory_.ResolveCapture(
          state.territory, opts.target_node_id, faction_id, true,
          CaptureReason::PurchaseDeal, game_seconds, te, bloc_id);
      RouteTerritoryEvents(state, te, BuildEconomyContext(state), ev_sink);
      if (doctrine == "chrome_syndicate") {
        if (auto* en = EconomyEngine::FindNode(state.economy, opts.target_node_id); en != nullptr) {
          en->loyalty = std::clamp(en->loyalty + 10.0, 0.0, 100.0);
        }
      }
      state.hud_notices.Push({
          "HQ CHARTER ACQUIRED — " + FactionName(state, faction_id) + " (7d grace active)",
          HudPriority::High, false, opts.target_node_id,
      });
    } else {
      // Hostile Founding HQ Takeover Op: launch live player-ordered assault on target node!
      const auto assault = LaunchNodeAssault(
          state, faction_id, bloc_id, opts.target_node_id, 10, game_seconds, ev_sink, true);
      if (assault.ok) {
        takeover_battle_id = assault.battle_id;
        military_.SetBattleInWorldOverride(state.military, takeover_battle_id, true);
        if (target_prev_owner > 0 && target_prev_owner != faction_id) {
          const auto pctx = BuildPoliticsContext(state);
          (void)politics_.DeclareWar(
              state.politics, faction_id, target_prev_owner,
              {WarGoal{opts.target_node_id, faction_id}}, false, pctx, game_seconds);
        }
        state.hud_notices.Push({
            "FOUNDING HQ TAKEOVER LAUNCHED — seize your first stronghold",
            HudPriority::High, false, opts.target_node_id,
        });
      }
    }
  }

  return {{SimEventType::OrgFounded, game_seconds, faction_id, opts.target_node_id, total_cost},
          {},
          takeover_battle_id,
          total_cost};
}

bool WorldSimEngine::CustomizePlayerOrgIdentity(
    WorldSimState& state,
    std::string_view visual_style_key,
    uint32_t custom_color_rgba,
    std::string_view emblem_key,
    std::string& out_error) const {
  const auto& player = state.economy.player;
  if (player.faction_id <= 0 || player.rank != PlayerRank::Leader) {
    out_error = "Only the Boss of a player-founded organization can customize its identity.";
    return false;
  }
  auto* pf = PoliticsEngine::FindFaction(state.politics, player.faction_id);
  if (pf == nullptr || !pf->player_founded) {
    out_error = "Only player-founded organizations can be customized.";
    return false;
  }
  if (!visual_style_key.empty()) {
    if (!IsValidVisualStyleKey(visual_style_key)) {
      out_error = "Unknown visual style.";
      return false;
    }
    pf->visual_style_key = std::string(visual_style_key);
  }
  if (custom_color_rgba != 0U) {
    pf->custom_color_rgba = custom_color_rgba;
  }
  if (!emblem_key.empty()) {
    if (!IsValidEmblemKey(emblem_key)) {
      out_error = "Unknown emblem.";
      return false;
    }
    pf->emblem_key = std::string(emblem_key);
  }
  return true;
}

PersonalLobbyResult WorldSimEngine::PersonalLobbyCityHall(
    WorldSimState& state,
    CityParty party,
    int64_t eddies_amount,
    int64_t player_real_eddies,
    int32_t game_seconds) const {
  PersonalLobbyResult res;
  if (eddies_amount < kPersonalLobbyChunkEddies) {
    res.error = "Minimum personal donation is E$ 10,000.";
    return res;
  }
  if (player_real_eddies < eddies_amount) {
    res.error = "Not enough eddies in V's wallet.";
    return res;
  }
  const int32_t day = std::max(0, game_seconds / kSecondsPerDay);
  auto& player = state.economy.player;
  if (player.personal_lobby_day != day) {
    player.personal_lobby_day = day;
    player.personal_lobby_daily_gain = 0.0;
  }
  const double remaining = std::max(0.0, kPersonalLobbyDailyCap - player.personal_lobby_daily_gain);
  if (remaining <= 1e-6) {
    res.error = "Daily City Hall personal lobbying cap reached (+8 favor/day). Try again tomorrow.";
    return res;
  }
  const size_t pi = std::min<size_t>(2U, static_cast<size_t>(party));
  const double chunks = static_cast<double>(eddies_amount) / static_cast<double>(kPersonalLobbyChunkEddies);
  // Diminishing returns above 50 favor; base +4.0 per 10k chunk, clamped by daily cap.
  const double dim = 1.0 / (1.0 + std::max(0.0, player.personal_party_favor[pi] - 40.0) / 40.0);
  const double gain = std::min(remaining, std::max(1.0, 4.0 * chunks * dim));
  player.personal_party_favor[pi] = std::clamp(player.personal_party_favor[pi] + gain, 0.0, 100.0);
  player.personal_lobby_daily_gain += gain;

  res.ok = true;
  res.favor_gained = gain;
  res.total_party_favor = player.personal_party_favor[pi];
  res.remaining_daily_cap = std::max(0.0, kPersonalLobbyDailyCap - player.personal_lobby_daily_gain);
  res.eddies_spent = eddies_amount;
  return res;
}

CapitalInjectionResult WorldSimEngine::InjectPersonalCapital(
    WorldSimState& state,
    int64_t eddies_amount,
    int64_t player_real_eddies,
    int32_t game_seconds,
    WorldSimStepResult* out_events) const {
  CapitalInjectionResult res;
  auto& player = state.economy.player;
  if (player.faction_id <= 0) {
    res.error = "Join or found a faction before injecting capital.";
    return res;
  }
  if (player.rank != PlayerRank::Leader && player.rank != PlayerRank::SubLeader) {
    res.error = "Only a Boss or Captain (Bloc Leader) can inject personal capital.";
    return res;
  }
  if (eddies_amount < 5000) {
    res.error = "Minimum capital injection is E$ 5,000.";
    return res;
  }
  if (player_real_eddies < eddies_amount) {
    res.error = "Not enough eddies in V's wallet.";
    return res;
  }
  auto* ef = EconomyEngine::FindFaction(state.economy, player.faction_id);
  if (ef == nullptr) {
    res.error = "Faction treasury not found.";
    return res;
  }

  ef->eddies += eddies_amount;
  res.ok = true;
  res.eddies_injected = eddies_amount;
  res.new_treasury = ef->eddies;

  // When V is a Captain / Bloc Leader inside another faction, funding the treasury
  // strengthens V's led bloc and earns bounded standing & satisfaction.
  if (player.rank == PlayerRank::SubLeader) {
    const int32_t bid = ResolvePlayerLedBlocId(state);
    player.led_bloc_id = bid;
    const int32_t scale = static_cast<int32_t>(std::clamp<int64_t>(eddies_amount / 10000, 1, 5));
    const int32_t day = std::max(0, game_seconds / kSecondsPerDay);
    if (player.capital_inject_day != day) {
      player.capital_inject_day = day;
      player.capital_inject_daily_rep = 0;
    }
    const int32_t rep_room = std::max(0, 4 - player.capital_inject_daily_rep);
    const int32_t rep_gain = std::min(rep_room, scale);
    if (bid > 0) {
      res.bloc_standing_delta = scale * 2;
      player.bloc_standing[bid] = ClampPersonalStanding(player.GetBlocStanding(bid) + res.bloc_standing_delta);
      if (auto* bloc = PoliticsEngine::FindBloc(state.politics, bid); bloc != nullptr) {
        res.bloc_satisfaction_delta = std::min(5.0, 1.5 * static_cast<double>(scale));
        bloc->satisfaction = std::clamp(bloc->satisfaction + res.bloc_satisfaction_delta, 0.0, 100.0);
      }
    }
    if (rep_gain > 0) {
      player.capital_inject_daily_rep += rep_gain;
      res.rank_reputation_delta = rep_gain;
      WorldSimStepResult local_ev;
      AwardPlayerReputation(state, player.faction_id, rep_gain, game_seconds,
                            out_events != nullptr ? *out_events : local_ev);
    }
    res.message = "Injected E$ " + std::to_string(eddies_amount) + " into treasury (+" +
                  std::to_string(res.bloc_standing_delta) + " bloc standing)";
  } else {
    res.message = "Injected E$ " + std::to_string(eddies_amount) + " into organization treasury";
  }
  return res;
}

PlayerAffiliationResult WorldSimEngine::SecedePlayerBloc(
    WorldSimState& state,
    const PlayerOrgFoundingOptions& opts,
    int32_t game_seconds,
    WorldSimStepResult* out_events) const {
  const auto& player = state.economy.player;
  const int32_t parent_fid = player.faction_id;
  if (parent_fid <= 0 || player.rank != PlayerRank::SubLeader) {
    return {{}, "Only a Captain (Bloc Leader) inside an existing faction can secede."};
  }
  const auto* parent_pf = PoliticsEngine::FindFactionConst(state.politics, parent_fid);
  if (parent_pf == nullptr) {
    return {{}, "Parent faction not found."};
  }
  if (parent_pf->player_founded) {
    return {{}, "Cannot secede from your own player-founded organization."};
  }
  const int32_t led_bid = ResolvePlayerLedBlocId(state);
  const auto* led_bloc = PoliticsEngine::FindBlocConst(state.politics, led_bid);
  if (led_bloc == nullptr || led_bloc->faction_id != parent_fid) {
    return {{}, "No internal bloc is bound to your command."};
  }

  // Gather non-HQ nodes belonging to V's led bloc (must take at least 1 node to splinter).
  std::vector<int32_t> splinter_nodes;
  for (const auto& tn : state.territory.nodes) {
    if (tn.controller_faction_id != parent_fid) continue;
    const auto* ndef = territory_.FindNodeDef(tn.node_id);
    if (ndef != nullptr && ndef->is_hq) continue;
    if (tn.bloc_id == led_bid) {
      splinter_nodes.push_back(tn.node_id);
    }
  }
  if (splinter_nodes.empty()) {
    // Fallback: if led bloc only holds HQ or 0 nodes, seize 1 non-HQ node of parent faction if parent has >=2 nodes.
    for (const auto& tn : state.territory.nodes) {
      if (tn.controller_faction_id != parent_fid) continue;
      const auto* ndef = territory_.FindNodeDef(tn.node_id);
      if (ndef != nullptr && !ndef->is_hq) {
        splinter_nodes.push_back(tn.node_id);
        break;
      }
    }
  }
  if (splinter_nodes.empty()) {
    return {{}, "Your bloc holds no non-HQ territory to secede with."};
  }

  std::string display_name = opts.display_name;
  const auto first = display_name.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) {
    display_name = led_bloc->display_name;
  } else {
    const auto last = display_name.find_last_not_of(" \t\r\n");
    display_name = display_name.substr(first, last - first + 1);
  }

  int32_t last_faction_id = std::max(kPlayerFactionIdBase, highest_world_faction_id_);
  for (const auto& f : state.politics.factions) last_faction_id = std::max(last_faction_id, f.faction_id);
  int32_t last_bloc_id = 0;
  for (const auto& b : state.politics.blocs) last_bloc_id = std::max(last_bloc_id, b.bloc_id);
  const int32_t new_fid = last_faction_id + 1;
  const int32_t new_bid = last_bloc_id + 1;

  const bool is_corp = opts.is_corporation || parent_pf->archetype == FactionArchetype::Corporation;
  auto founded = economy_.CreateInitialState(game_seconds, {new_fid}, {}, {});
  std::string tech_track = opts.tech_track_code;
  if (tech_track.empty()) {
    const auto tracks = ListPlayerSelectableSpecialTracks(economy_.Defs().special_tech);
    if (!tracks.empty()) tech_track = tracks.front()->track_code;
  }
  const auto tech = economy_.AssignPlayerSpecialTechTrack(founded, new_fid, tech_track);
  if (!tech.ok) return {{}, tech.error};

  if (is_corp) {
    MarketTicker ticker;
    std::string sym;
    for (char ch : opts.ticker_override) {
      if (std::isalnum(static_cast<unsigned char>(ch))) {
        sym.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
      }
    }
    if (sym.size() < 2U || sym.size() > 5U ||
        MarketEngine::FindTickerConst(state.market, sym) != nullptr) {
      sym = "V" + std::to_string(new_fid);
    }
    ticker.symbol = std::move(sym);
    ticker.display_name = display_name;
    ticker.linked_faction_id = new_fid;
    ticker.kind = TickerKind::PlayerCorp;
    if (!market_.RegisterTicker(state.market, std::move(ticker))) {
      return {{}, "Exchange could not register splinter corporation."};
    }
  }

  // Transfer proportional treasury share (15%..35%) from parent faction.
  int64_t treasury_share = 25000;
  if (auto* parent_ef = EconomyEngine::FindFaction(state.economy, parent_fid); parent_ef != nullptr) {
    const int32_t total_parent_nodes = std::max(1, territory_.CountFactionNodes(state.territory, parent_fid));
    const double ratio = std::clamp(
        static_cast<double>(splinter_nodes.size()) / static_cast<double>(total_parent_nodes), 0.15, 0.35);
    const int64_t cut = static_cast<int64_t>(std::llround(static_cast<double>(parent_ef->eddies) * ratio));
    const int64_t actual = std::min(parent_ef->eddies, std::max<int64_t>(0, cut));
    parent_ef->eddies -= actual;
    treasury_share = std::max<int64_t>(15000, actual);
  }
  founded.factions.front().eddies = treasury_share;
  state.economy.factions.push_back(std::move(founded.factions.front()));

  // Transfer bloc reserve manpower.
  int32_t taken_manpower = kMinimumInitialBlocReserve;
  if (auto* parent_bm = MilitaryEngine::FindBloc(state.military, led_bid); parent_bm != nullptr) {
    taken_manpower = std::max(kMinimumInitialBlocReserve, parent_bm->reserve_manpower);
    parent_bm->reserve_manpower = 0;
  }

  const std::string doctrine = IsValidDoctrineKey(opts.doctrine_key)
                                   ? opts.doctrine_key
                                   : (is_corp ? "black_ops_sec" : "street_muscle");
  const std::string style = IsValidVisualStyleKey(opts.visual_style_key)
                                ? opts.visual_style_key
                                : ResolveFactionTemplateKey(parent_fid);
  const std::string emblem = IsValidEmblemKey(opts.emblem_key)
                                 ? opts.emblem_key
                                 : (is_corp ? "na_emblem_tower" : "na_emblem_blade");
  const uint32_t color_rgba = opts.custom_color_rgba != 0U ? opts.custom_color_rgba : 0xFF3D7FFFU;

  FactionPolitics nf;
  nf.faction_id = new_fid;
  nf.archetype = is_corp ? FactionArchetype::Corporation : FactionArchetype::Syndicate;
  nf.display_name = std::move(display_name);
  nf.original_display_name = nf.display_name;
  nf.government = DefaultGovernmentForArchetype(nf.archetype);
  nf.leading_bloc_id = new_bid;
  nf.player_founded = true;
  nf.visual_style_key = style;
  nf.custom_color_rgba = color_rgba;
  nf.emblem_key = emblem;
  nf.doctrine_key = doctrine;
  nf.founding_grace_until_seconds = game_seconds + kFoundingGraceDays * kSecondsPerDay;
  nf.party_favor = politics_.ComputeBaselinePartyFavor(new_fid, nf.archetype);
  for (size_t i = 0; i < 3U; ++i) {
    nf.party_favor[i] = std::max(nf.party_favor[i], state.economy.player.personal_party_favor[i]);
  }
  for (const auto& other : state.politics.factions) {
    if (other.faction_id <= 0) continue;
    const auto level = (other.faction_id == parent_fid || other.faction_id == kScavFactionId)
                           ? RelationLevel::Hostile
                           : RelationLevel::Neutral;
    state.politics.relations.push_back({other.faction_id, new_fid, level});
  }
  state.politics.factions.push_back(std::move(nf));

  BlocRuntime bloc;
  bloc.bloc_id = new_bid;
  bloc.faction_id = new_fid;
  bloc.display_name = is_corp ? "Splinter Directorate" : "Splinter Core";
  bloc.demand = 40.0;
  bloc.satisfaction = 85.0;
  state.politics.blocs.push_back(std::move(bloc));

  BlocManpowerRuntime reserves;
  reserves.bloc_id = new_bid;
  reserves.faction_id = new_fid;
  reserves.reserve_manpower = taken_manpower;
  state.military.blocs.push_back(reserves);

  // Remove seceded bloc from parent faction if parent has another bloc.
  int32_t parent_bloc_count = 0;
  for (const auto& b : state.politics.blocs) {
    if (b.faction_id == parent_fid) ++parent_bloc_count;
  }
  if (parent_bloc_count > 1 && led_bid != parent_pf->leading_bloc_id) {
    state.politics.blocs.erase(
        std::remove_if(state.politics.blocs.begin(), state.politics.blocs.end(),
                       [&](const BlocRuntime& b) { return b.bloc_id == led_bid; }),
        state.politics.blocs.end());
    state.military.blocs.erase(
        std::remove_if(state.military.blocs.begin(), state.military.blocs.end(),
                       [&](const BlocManpowerRuntime& b) { return b.bloc_id == led_bid; }),
        state.military.blocs.end());
  }

  // Flip all splinter nodes cleanly to the new faction.
  WorldSimStepResult local_events;
  auto& ev_sink = out_events != nullptr ? *out_events : local_events;
  std::vector<TerritoryEvent> te;
  for (int32_t nid : splinter_nodes) {
    territory_.ResolveCapture(
        state.territory, nid, new_fid, true, CaptureReason::RevoltFlip, game_seconds, te, new_bid);
  }
  RouteTerritoryEvents(state, te, BuildEconomyContext(state), ev_sink);

  // Promote V to Leader of the splinter faction & declare war with parent faction!
  economy_.SetPlayerEmployment(state.economy, new_fid, PlayerRank::Leader);
  state.economy.player.joined_game_seconds = game_seconds;
  state.economy.player.led_bloc_id = new_bid;
  state.economy.player.faction_standing[parent_fid] = ClampPersonalStanding(
      state.economy.player.GetFactionStanding(parent_fid) - 60);

  const auto pctx = BuildPoliticsContext(state);
  std::vector<WarGoal> goals;
  goals.push_back({splinter_nodes.front(), parent_fid});
  (void)politics_.DeclareWar(state.politics, parent_fid, new_fid, std::move(goals), false, pctx, game_seconds);

  SyncActiveManpowerToEconomy(state, BuildMilitaryContext(state));
  CheckPlayerOrgOrganicSubBlocs(state, new_fid, game_seconds, ev_sink);
  state.hud_notices.Push({
      "SECESSION DECLARED — " + FactionName(state, new_fid) + " splits from " + FactionName(state, parent_fid),
      HudPriority::High, false, splinter_nodes.front(),
  });
  return {{SimEventType::OrgFounded, game_seconds, new_fid, splinter_nodes.front(), treasury_share}, {}, 0, 0};
}

void WorldSimEngine::CheckPlayerOrgOrganicSubBlocs(
    WorldSimState& state,
    int32_t faction_id,
    int32_t game_seconds,
    WorldSimStepResult& out) const {
  auto* pf = PoliticsEngine::FindFaction(state.politics, faction_id);
  if (pf == nullptr || !pf->player_founded) return;

  std::vector<int32_t> held_nodes;
  for (const auto& tn : state.territory.nodes) {
    if (tn.controller_faction_id == faction_id) {
      held_nodes.push_back(tn.node_id);
    }
  }
  const int32_t ncnt = static_cast<int32_t>(held_nodes.size());
  static constexpr std::array<int32_t, 3> kThresholds = {2, 4, 8};
  static constexpr std::array<const char*, 3> kGangNames = {
      "Street Lieutenants", "Turf Enforcers", "Syndicate Council"};
  static constexpr std::array<const char*, 3> kCorpNames = {
      "Operations Division", "Security Directorate", "Board of Directors"};
  const bool is_corp = (pf->archetype == FactionArchetype::Corporation);

  for (size_t i = 0; i < kThresholds.size(); ++i) {
    const int32_t bit = 1 << static_cast<int32_t>(i);
    if ((pf->sub_bloc_milestones_unlocked & bit) != 0 || ncnt < kThresholds[i]) {
      continue;
    }
    pf->sub_bloc_milestones_unlocked |= bit;
    int32_t last_bid = 0;
    for (const auto& b : state.politics.blocs) last_bid = std::max(last_bid, b.bloc_id);
    const int32_t new_bid = last_bid + 1;

    BlocRuntime nb;
    nb.bloc_id = new_bid;
    nb.faction_id = faction_id;
    nb.display_name = is_corp ? kCorpNames[i] : kGangNames[i];
    nb.demand = 18.0 + 4.0 * static_cast<double>(i);
    nb.severity = 1.05 + 0.05 * static_cast<double>(i);
    nb.base_daily_influence = 1.0;
    nb.satisfaction = 76.0;
    state.politics.blocs.push_back(nb);

    // Assign 1 non-HQ node currently on leading_bloc_id to the new sub-bloc if Core Crew keeps >=50%.
    int32_t assigned_node = 0;
    const int32_t total_inf = territory_.ComputeFactionInfluence(state.territory, faction_id);
    const int32_t lead_inf = territory_.ComputeBlocInfluence(state.territory, faction_id, pf->leading_bloc_id);
    for (int32_t nid : held_nodes) {
      const auto* tn = TerritoryEngine::FindNodeConst(state.territory, nid);
      const auto* ndef = territory_.FindNodeDef(nid);
      if (tn == nullptr || ndef == nullptr || ndef->is_hq || tn->bloc_id != pf->leading_bloc_id) {
        continue;
      }
      const int32_t ninf = ComputeNodeInfluence(ndef->size, ndef->is_hq);
      if ((lead_inf - ninf) * 2 >= total_inf) {
        std::vector<TerritoryEvent> be;
        territory_.AssignBloc(state.territory, nid, new_bid, game_seconds, be);
        for (const auto& x : be) out.territory_events.push_back(x);
        assigned_node = nid;
        break;
      }
    }

    BlocManpowerRuntime bm;
    bm.bloc_id = new_bid;
    bm.faction_id = faction_id;
    const int32_t new_inf = territory_.ComputeBlocInfluence(state.territory, faction_id, new_bid);
    bm.reserve_manpower = std::max(12, new_inf * 4);
    state.military.blocs.push_back(bm);

    state.hud_notices.Push({
        "NEW INTERNAL BLOC FORMED — " + nb.display_name + " (" + std::to_string(ncnt) + " nodes)",
        HudPriority::High, false, assigned_node,
    });
  }
}

std::vector<ModifierEntry> WorldSimEngine::BuildCombinedFactionModifiers(
    const WorldSimState& state,
    int32_t faction_id) const {
  auto mods = politics_.BuildEffectiveModifiersForFaction(state.politics, faction_id);
  const auto sp = economy_.BuildSpecialTechModifiersForFaction(state.economy, faction_id);
  mods.insert(mods.end(), sp.begin(), sp.end());
  if (const auto* pf = PoliticsEngine::FindFactionConst(state.politics, faction_id);
      pf != nullptr && pf->player_founded && !pf->doctrine_key.empty()) {
    if (pf->doctrine_key == "street_muscle") {
      mods.push_back({ModifierTarget::PillarMilitaryStrength, ModifierOp::Mul, 0.12});
      mods.push_back({ModifierTarget::BlocManpowerRegen, ModifierOp::Mul, 0.15});
      mods.push_back({ModifierTarget::PillarEspionageOutput, ModifierOp::Mul, -0.08});
    } else if (pf->doctrine_key == "netrunner_cell") {
      mods.push_back({ModifierTarget::PillarEspionageOutput, ModifierOp::Mul, 0.15});
      mods.push_back({ModifierTarget::PillarTechSpeed, ModifierOp::Mul, 0.10});
      mods.push_back({ModifierTarget::PillarMilitaryStrength, ModifierOp::Mul, -0.08});
    } else if (pf->doctrine_key == "chrome_syndicate") {
      mods.push_back({ModifierTarget::PillarEconomyOutput, ModifierOp::Mul, 0.12});
      mods.push_back({ModifierTarget::PillarInfluenceOutput, ModifierOp::Mul, 0.12});
      mods.push_back({ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 0.08});
    } else if (pf->doctrine_key == "black_ops_sec") {
      mods.push_back({ModifierTarget::NodeStrength, ModifierOp::Mul, 0.12});
      mods.push_back({ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, -0.10});
      mods.push_back({ModifierTarget::PillarCultureOutput, ModifierOp::Mul, -0.08});
    }
  }
  return mods;
}

EconomyExternalContext WorldSimEngine::BuildEconomyContext(const WorldSimState& state) const {
  EconomyExternalContext ctx;
  for (const auto& r : state.politics.relations) {
    ctx.SetRelation(r.faction_a, r.faction_b, r.level);
  }
  for (const auto& f : state.politics.factions) {
    ctx.extra_modifiers[f.faction_id] = BuildCombinedFactionModifiers(state, f.faction_id);
    ctx.city_daily_loyalty_delta[f.faction_id] =
        politics_.ComputeCityDailyLoyaltyDelta(state.politics, f.faction_id);
  }
  ctx.sub_district_holders = territory_.ComputeAllSubDistrictHolders(state.territory);
  return ctx;
}

TerritoryExternalContext WorldSimEngine::BuildTerritoryContext(const WorldSimState& state) const {
  TerritoryExternalContext ctx;
  for (const auto& f : state.politics.factions) {
    const int32_t hq_nid = state.people.ResolveActingHqNode(f.faction_id);
    if (hq_nid > 0) {
      ctx.acting_hq_by_faction[f.faction_id] = hq_nid;
    }
  }
  for (const auto& ef : state.economy.factions) {
    if (ef.has_supply_chokepoint) {
      ctx.chokepoint_factions.insert(ef.faction_id);
    }
  }
  for (const auto& p : state.politics.pacts) {
    if (p.active) {
      ctx.AddNonAggressionPact(p.faction_a, p.faction_b);
    }
  }
  for (const auto& en : state.economy.nodes) {
    ctx.node_loyalty[en.node_id] = en.loyalty;
  }
  return ctx;
}

PoliticsExternalContext WorldSimEngine::BuildPoliticsContext(const WorldSimState& state) const {
  PoliticsExternalContext ctx;
  std::unordered_map<int32_t, std::unordered_set<int32_t>> nbr_sets;

  for (const auto& tn : state.territory.nodes) {
    ctx.node_controller[tn.node_id] = tn.controller_faction_id;
    ctx.node_title[tn.node_id] = tn.title_faction_id;
    ctx.node_bloc[tn.node_id] = tn.bloc_id;
    if (const auto* ndef = territory_.FindNodeDef(tn.node_id); ndef != nullptr) {
      ctx.node_influence[tn.node_id] = ndef->influence;
      ctx.node_size[tn.node_id] = ndef->size;
    }
    for (int32_t adj_id : territory_.Neighbors(tn.node_id)) {
      const auto* adj = TerritoryEngine::FindNodeConst(state.territory, adj_id);
      if (adj != nullptr && adj->controller_faction_id != tn.controller_faction_id) {
        nbr_sets[tn.controller_faction_id].insert(adj->controller_faction_id);
      }
    }
  }

  for (auto& [fid, s] : nbr_sets) {
    std::vector<int32_t> v(s.begin(), s.end());
    std::sort(v.begin(), v.end());
    ctx.faction_neighbors[fid] = std::move(v);
  }
  ctx.sub_district_holders = territory_.ComputeAllSubDistrictHolders(state.territory);
  return ctx;
}

MilitaryExternalContext WorldSimEngine::BuildMilitaryContext(const WorldSimState& state) const {
  MilitaryExternalContext ctx;
  ctx.nodes.reserve(state.territory.nodes.size());

  for (const auto& tn : state.territory.nodes) {
    const auto* ndef = territory_.FindNodeDef(tn.node_id);
    if (ndef == nullptr) {
      continue;
    }
    int32_t friendly_adj = 0;
    for (int32_t adj_id : territory_.Neighbors(tn.node_id)) {
      const auto* adj = TerritoryEngine::FindNodeConst(state.territory, adj_id);
      if (adj != nullptr && adj->controller_faction_id == tn.controller_faction_id) {
        ++friendly_adj;
      }
    }
    MilitaryNodeSnapshot snap;
    snap.node_id = tn.node_id;
    snap.controller_faction_id = tn.controller_faction_id;
    snap.title_faction_id = tn.title_faction_id;
    snap.bloc_id = tn.bloc_id;
    snap.size = ndef->size;
    snap.type = ndef->type;
    snap.is_hq = ndef->is_hq || (state.people.ResolveActingHqNode(tn.controller_faction_id) == tn.node_id);
    snap.strength = tn.strength;
    snap.human_strength_adjustment = tn.human_strength_adjustment;
    snap.influence = ndef->influence;
    snap.adjacent_friendly_nodes = friendly_adj;
    if (const auto* en = EconomyEngine::FindNodeConst(state.economy, tn.node_id); en != nullptr) {
      snap.disruption_hours = en->disruption_hours;
      snap.intel_compromised_hours = en->intel_compromised_hours;
    }
    ctx.nodes.push_back(snap);
  }
  for (const auto& net : state.espionage.networks) {
    ctx.SetSpyPenetration(net.owner_faction_id, net.target_faction_id, net.penetration);
  }

  for (const auto& b : state.politics.blocs) {
    if (b.IsWithholdingSupport()) {
      ctx.refusing_bloc_ids.insert(b.bloc_id);
    }
  }
  for (const auto& ef : state.economy.factions) {
    if (ef.has_supply_chokepoint) {
      ctx.chokepoint_factions.insert(ef.faction_id);
    }
    ctx.faction_fielded_tech[ef.faction_id] = FactionTechTiers{
        ef.fielded_tier[0],
        ef.fielded_tier[1],
        ef.fielded_tier[2],
        ef.fielded_tier[3],
        ef.fielded_tier[4],
    };
  }
  for (const auto& f : state.politics.factions) {
    ctx.extra_modifiers[f.faction_id] = BuildCombinedFactionModifiers(state, f.faction_id);
  }
  return ctx;
}

EspionageExternalContext WorldSimEngine::BuildEspionageContext(const WorldSimState& state) const {
  EspionageExternalContext ctx;
  for (const auto& ef : state.economy.factions) {
    ctx.faction_intel[ef.faction_id] = ef.intel;
    ctx.faction_eddies[ef.faction_id] = ef.eddies;
    ctx.faction_tech_tiers[ef.faction_id] = FactionTechTiers{
        ef.tech_tier[0], ef.tech_tier[1], ef.tech_tier[2], ef.tech_tier[3], ef.tech_tier[4]};
  }
  for (const auto& tn : state.territory.nodes) {
    ctx.node_controller[tn.node_id] = tn.controller_faction_id;
    const auto* ndef = territory_.FindNodeDef(tn.node_id);
    if (ndef != nullptr) {
      if (ndef->type == NodeType::Espionage) {
        ctx.faction_espionage_nodes[tn.controller_faction_id] += 1;
      }
      ctx.node_wiretap_eligible[tn.node_id] =
          ndef->is_meeting_spot || (ndef->type == NodeType::Espionage);
    }
    if (const auto* en = EconomyEngine::FindNodeConst(state.economy, tn.node_id); en != nullptr) {
      ctx.faction_total_netrunners[tn.controller_faction_id] += std::max(1, en->netrunner_count);
    }
  }
  for (const auto& f : state.politics.factions) {
    ctx.extra_modifiers[f.faction_id] = BuildCombinedFactionModifiers(state, f.faction_id);
    ctx.city_discovery_chance_mul[f.faction_id] =
        politics_.ComputeCityEspionageDiscoveryMul(state.politics, f.faction_id);
  }
  return ctx;
}

bool WorldSimEngine::IsMarketTraderEligible(
    const WorldSimState& state, int32_t trader_id) const {
  if (trader_id == kPlayerTraderId) {
    return true;
  }
  if (trader_id < 0 || trader_id == kMarketScavFactionId) {
    return false;
  }
  // Factions without a registered faction record or ticker (including Scavs and
  // civil-war dissident factions) cannot trade stocks.
  if (PoliticsEngine::FindFactionConst(state.politics, trader_id) == nullptr) {
    return false;
  }
  if (MarketEngine::FindTickerByFactionConst(state.market, trader_id) == nullptr) {
    return false;
  }
  return true;
}

MarketExternalContext WorldSimEngine::BuildMarketContext(const WorldSimState& state) const {
  // V's cash lives in the real game wallet; queued player orders fill from their own escrow.
  MarketExternalContext ctx;
  ctx.ineligible_traders.insert(kMarketScavFactionId);

  for (const auto& ef : state.economy.factions) {
    ctx.trader_cash[ef.faction_id] = ef.eddies;
    if (!ef.weekly_ledger.empty()) {
      const auto& last = ef.weekly_ledger.back();
      ctx.faction_weekly_net_cashflow[ef.faction_id] =
          last.gross_income + last.trade_net + last.subsidy_paid - last.upkeep_paid;
    }
    if (!IsMarketTraderEligible(state, ef.faction_id)) {
      ctx.ineligible_traders.insert(ef.faction_id);
    }
  }

  for (const auto& pf : state.politics.factions) {
    if (pf.civil_war_active || pf.leadership_state == LeadershipState::InternalWar) {
      ctx.ineligible_traders.insert(pf.faction_id);
    }
  }

  for (const auto& tn : state.territory.nodes) {
    if (const auto* ndef = territory_.FindNodeDef(tn.node_id); ndef != nullptr) {
      ctx.faction_influence[tn.controller_faction_id] += ndef->influence;
    }
  }

  ctx.weekly_city_casualties = state.weekly_city_casualties;
  ctx.weekly_espionage_events = state.weekly_espionage_events;
  return ctx;
}

FactionAiWorldSnapshot WorldSimEngine::BuildFactionAiSnapshot(const WorldSimState& state) const {
  FactionAiWorldSnapshot snap;
  snap.player_faction_id = state.economy.player.faction_id;
  snap.mayor_vacant = state.politics.city_hall.mayor_vacant;
  snap.days_until_election = std::max(0, state.politics.city_hall.days_until_next_election);
  snap.has_player_pos = state.has_player_pos;
  snap.player_x = state.player_x;
  snap.player_y = state.player_y;
  snap.player_z = state.player_z;
  snap.player_faction_standing = state.economy.player.faction_standing;
  snap.player_fixer_lockout_until = state.economy.player.fixer_lockout_until_seconds;

  const auto spctx = BuildEspionageContext(state);
  const auto pctx = BuildPoliticsContext(state);

  std::unordered_map<int32_t, int32_t> node_counts;
  for (const auto& tn : state.territory.nodes) {
    node_counts[tn.controller_faction_id] += 1;
  }

  std::unordered_map<int32_t, std::vector<int32_t>> blocs_by_faction;
  for (const auto& b : state.politics.blocs) {
    blocs_by_faction[b.faction_id].push_back(b.bloc_id);
  }
  for (auto& [_, bids] : blocs_by_faction) {
    std::sort(bids.begin(), bids.end());
    bids.erase(std::unique(bids.begin(), bids.end()), bids.end());
  }

  snap.factions.reserve(state.politics.factions.size());
  for (const auto& pf : state.politics.factions) {
    AiFactionSnapshot af;
    af.faction_id = pf.faction_id;
    af.archetype = pf.archetype;
    af.display_name = pf.display_name;
    af.is_player_controlled =
        (state.economy.player.faction_id == pf.faction_id &&
         state.economy.player.rank == PlayerRank::Leader);
    af.is_scav = (pf.faction_id == kAiScavFactionId);
    af.civil_war_active = pf.civil_war_active;
    af.civil_war_hours_elapsed = pf.civil_war_hours_elapsed;
    af.leadership_state = pf.leadership_state;
    af.leading_bloc_id = pf.leading_bloc_id;
    if (const auto bit = blocs_by_faction.find(pf.faction_id); bit != blocs_by_faction.end()) {
      af.bloc_ids = bit->second;
    }
    if (const auto* bm = MilitaryEngine::FindBlocConst(state.military, pf.leading_bloc_id);
        bm != nullptr) {
      af.leading_bloc_reserve_manpower = bm->reserve_manpower;
    }
    if (const auto* ef = EconomyEngine::FindFactionConst(state.economy, pf.faction_id);
        ef != nullptr) {
      af.eddies = ef->eddies;
      af.intel = ef->intel;
      af.has_supply_chokepoint = ef->has_supply_chokepoint;
      af.tech_tiers = FactionTechTiers{
          ef->tech_tier[0], ef->tech_tier[1], ef->tech_tier[2], ef->tech_tier[3], ef->tech_tier[4]};
      af.special_tech_tier = ef->special_tech_tier;
      af.research_focus_special = ef->research_focus_special;
      af.can_fund_special_tech = economy_.CanFundNextSpecialTechTier(state.economy, pf.faction_id);
    }
    af.political_influence = pf.political_influence;
    af.at_external_war = politics_.HasAnyActiveExternalWar(state.politics, pf.faction_id);
    af.node_count = node_counts[pf.faction_id];
    af.active_covert_ops = espionage_.CountActiveOps(state.espionage, pf.faction_id);
    af.max_covert_ops = espionage_.ComputeMaxConcurrentOps(pf.faction_id, spctx);
    af.preferred_party = PreferredCityParty(pf.faction_id, pf.archetype);
    af.founding_grace_until_seconds = pf.founding_grace_until_seconds;
    snap.factions.push_back(std::move(af));
  }

  std::unordered_set<int32_t> claiming_nodes;
  for (const auto& cl : state.politics.claims) {
    if (cl.status == ClaimStatus::Coring) {
      claiming_nodes.insert(cl.node_id);
    }
  }

  snap.nodes.reserve(state.territory.nodes.size());
  for (const auto& tn : state.territory.nodes) {
    const auto* ndef = territory_.FindNodeDef(tn.node_id);
    const auto* en = EconomyEngine::FindNodeConst(state.economy, tn.node_id);
    AiNodeSnapshot an;
    an.node_id = tn.node_id;
    an.code = (ndef != nullptr) ? ndef->code : ("node_" + std::to_string(tn.node_id));
    if (ndef != nullptr) {
      if (const auto* sd = territory_.FindSubDistrictDef(ndef->sub_district_id); sd != nullptr) {
        an.district_id = sd->district_id;
      }
    }
    an.controller_faction_id = tn.controller_faction_id;
    if (const auto* cf = EconomyEngine::FindFactionConst(state.economy, tn.controller_faction_id);
        cf != nullptr) {
      an.controller_tech_tier = *std::max_element(cf->tech_tier.begin(), cf->tech_tier.end());
    }
    an.title_faction_id = tn.title_faction_id;
    an.bloc_id = tn.bloc_id;
    if (ndef != nullptr) {
      an.size = ndef->size;
      an.type = ndef->type;
      an.is_hq = ndef->is_hq;
      an.is_wiretap_eligible = ndef->is_meeting_spot || (ndef->type == NodeType::Espionage);
    }
    if (en != nullptr) {
      an.loyalty = en->loyalty;
      an.loyalty_spending_eddies = en->loyalty_spending_eddies;
      an.disruption_hours = en->disruption_hours;
      an.intel_compromised_hours = en->intel_compromised_hours;
    }
    an.contested_by_faction_id = tn.contested_by_faction_id;
    an.has_active_claim = (claiming_nodes.find(tn.node_id) != claiming_nodes.end());
    an.adjacent_node_ids = territory_.Neighbors(tn.node_id);
    snap.nodes.push_back(std::move(an));
  }

  for (const auto& bat : state.military.battles) {
    snap.battle_statuses[bat.battle_id] = bat.status;
    if (bat.status == BattleStatus::Active) {
      snap.battles.push_back(AiBattleSnapshot{
          bat.battle_id, bat.attacker_faction_id, bat.defender_faction_id, bat.target_node_id, true,
          bat.attacker_bloc_id, bat.defender_bloc_id});
      if (const auto* ndef = territory_.FindNodeDef(bat.target_node_id); ndef != nullptr) {
        snap.active_battle_sub_territories.insert(ndef->sub_district_id);
      }
    }
  }

  // P-06: Populate eligible non-node hustle sites with criminal gang allowlist resolution.
  if (!hustle_sites_.empty()) {
    snap.hustle_sites.reserve(hustle_sites_.size());
    for (const auto& hs : hustle_sites_) {
      AiHustleSiteSnapshot ahs;
      ahs.site_id = hs.site_id;
      ahs.code = hs.code;
      ahs.district_id = hs.district_id;
      ahs.district_name = hs.district_name;
      ahs.sub_territory_id = hs.sub_territory_id;
      ahs.sub_territory_name = hs.sub_territory_name;
      ahs.anchor_x = hs.anchor_x;
      ahs.anchor_y = hs.anchor_y;
      ahs.anchor_z = hs.anchor_z;
      ahs.radius_m = hs.radius_m;
      ahs.criminal_faction_id =
          ResolveBountyCriminalFaction(hs.default_faction_id, hs.initial_owner_faction_id);
      ahs.spot_count = static_cast<int32_t>(hs.spots.size());
      snap.hustle_sites.push_back(std::move(ahs));
    }
  }

  for (const auto& w : state.politics.wars) {
    if (w.active) {
      snap.wars.push_back(AiWarSnapshot{
          w.war_id,
          w.attacker_faction_id,
          w.defender_faction_id,
          politics_.MustSueForPeace(state.politics, w.attacker_faction_id, pctx),
          politics_.MustSueForPeace(state.politics, w.defender_faction_id, pctx),
      });
    }
  }

  for (const auto& op : state.espionage.ops) {
    snap.op_statuses[op.op_id] = op.status;
    if (op.status == CovertOpStatus::Active) {
      snap.active_ops.push_back(AiActiveOpSnapshot{
          op.op_id, op.sponsor_faction_id, op.target_faction_id, op.target_node_id, op.kind, true,
          op.hours_remaining, op.in_world_player_contract});
    }
  }
  for (const auto& net : state.espionage.networks) {
    snap.spy_penetration[FactionAiWorldSnapshot::DirectedPairKey(
        net.owner_faction_id, net.target_faction_id)] = net.penetration;
  }

  for (const auto& p : state.politics.pacts) {
    if (p.active) {
      snap.active_pacts.insert(FactionAiWorldSnapshot::PairKey(p.faction_a, p.faction_b));
    }
  }
  for (const auto& r : state.politics.relations) {
    snap.relations[FactionAiWorldSnapshot::PairKey(r.faction_a, r.faction_b)] = r.level;
  }

  return snap;
}

void WorldSimEngine::SyncNodeStatesToEconomy(WorldSimState& state) const {
  for (const auto& tn : state.territory.nodes) {
    if (auto* en = EconomyEngine::FindNode(state.economy, tn.node_id); en != nullptr) {
      en->controller_faction_id = tn.controller_faction_id;
      en->title_faction_id = tn.title_faction_id;
      en->garrison_strength = tn.strength;
    }
  }
}

void WorldSimEngine::SyncActiveManpowerToEconomy(
    WorldSimState& state, const MilitaryExternalContext& mctx) const {
  for (auto& ef : state.economy.factions) {
    ef.active_manpower = military_.ComputeFactionActiveHumanManpower(state.military, ef.faction_id, mctx);
  }
}

void WorldSimEngine::AwardPlayerReputation(
    WorldSimState& state, int32_t faction_id, int32_t points, int32_t game_seconds,
    WorldSimStepResult& out) const {
  auto& player = state.economy.player;
  if (!IsPlayerFaction(state, faction_id) || NextPlayerRankReputation(player.rank) == 0) {
    return;
  }
  player.faction_reputation += points;
  for (int32_t required = NextPlayerRankReputation(player.rank);
       required > 0 && player.faction_reputation >= required;
       required = NextPlayerRankReputation(player.rank)) {
    const auto old_salary = economy_.ComputeWeeklyPlayerSalary(player);
    player.rank = player.rank < PlayerRank::Lieutenant ? PlayerRank::Lieutenant
                                                       : PlayerRank::SubLeader;
    if (player.rank == PlayerRank::SubLeader) {
      player.led_bloc_id = ResolvePlayerLedBlocId(state);
    }
    const auto raise = economy_.ComputeWeeklyPlayerSalary(player) - old_salary;
    out.economy_events.push_back({
        EconomyEventType::PlayerPromoted, game_seconds, faction_id,
        static_cast<int32_t>(player.rank), player.faction_reputation, raise,
    });
    state.hud_notices.Push({
        std::string("PROMOTED TO ") + PlayerRankTitle(player.rank) + " — " +
            FactionName(state, faction_id) + " | +" + std::to_string(raise) + " eb/week",
        HudPriority::High,
    });
  }
}

void WorldSimEngine::RouteEconomyEvents(
    WorldSimState& state,
    const std::vector<EconomyEvent>& events,
    WorldSimStepResult& out) const {
  for (const auto& e : events) {
    out.economy_events.push_back(e);
    switch (e.type) {
      case EconomyEventType::PlayerSalaryPaid:
        if (e.amount > 0) {
          state.hud_notices.Push({
              "WEEKLY SALARY: +" + std::to_string(e.amount) + " eb. Claim in the Hub.",
              HudPriority::High,
          });
        }
        break;
      case EconomyEventType::IncomeSettled: {
        // Mirror daily node Political Influence into PoliticsState.
        if (auto* pf = PoliticsEngine::FindFaction(state.politics, e.primary_id); pf != nullptr) {
          pf->political_influence += static_cast<double>(e.secondary_id) / 100.0;
        }
        break;
      }
      case EconomyEventType::UpkeepDeficit: {
        const double severity = static_cast<double>(e.secondary_id) / 10000.0;
        std::vector<PoliticsEvent> pe;
        politics_.OnUpkeepDeficit(state.politics, e.primary_id, severity, e.game_seconds, pe);
        RoutePoliticsEvents(state, pe, out);
        break;
      }
      case EconomyEventType::NodeLoyaltyCollapsed: {
        std::vector<TerritoryEvent> te;
        territory_.TriggerLoyaltyRevolt(state.territory, e.primary_id, e.tertiary_id, e.game_seconds, te);
        for (const auto& x : te) {
          out.territory_events.push_back(x);
        }
        break;
      }
      case EconomyEventType::SpecialTechTierUnlocked: {
        const int32_t fid = e.primary_id;
        const int32_t tier = e.secondary_id;
        const auto* ef = EconomyEngine::FindFactionConst(state.economy, fid);
        const auto* pf = PoliticsEngine::FindFactionConst(state.politics, fid);
        const auto* track = (ef != nullptr)
                                ? FindSpecialTrackByCode(economy_.SpecialTech(), ef->special_track_code)
                                : nullptr;
        const auto* td = (track != nullptr) ? FindSpecialTier(*track, tier) : nullptr;
        const std::string fname =
            (pf != nullptr && !pf->display_name.empty()) ? pf->display_name : "Night City Faction";
        const std::string tname = (td != nullptr) ? td->display_name : "Classified Program";
        const int32_t shock_bp = (tier >= 3) ? 650 : ((tier == 2) ? 420 : 280);
        std::vector<MarketEvent> mke;
        market_.ApplyFactionShock(
            state.market,
            fid,
            shock_bp,
            NewsCategory::CorporateEarnings,
            fname + " unveils " + tname + " (Special Tier " + std::to_string(tier) + ")",
            (td != nullptr && !td->description.empty())
                ? td->description
                : (fname + " completed a signature special technology milestone."),
            e.game_seconds,
            mke);
        for (const auto& x : mke) {
          out.market_events.push_back(x);
        }
        break;
      }
      default:
        break;
    }
  }
}

void WorldSimEngine::RouteTerritoryEvents(
    WorldSimState& state,
    const std::vector<TerritoryEvent>& events,
    const EconomyExternalContext& ectx,
    WorldSimStepResult& out) const {
  for (const auto& e : events) {
    out.territory_events.push_back(e);
    if (e.type == TerritoryEventType::NodeContested && IsPlayerFaction(state, e.secondary_id)) {
      state.hud_notices.Push({
          "UNDER ATTACK BY " + FactionName(state, e.tertiary_id),
          HudPriority::High, true, e.primary_id,
      });
    }
    if (e.type == TerritoryEventType::NodeControllerChanged) {
      if (IsPlayerFaction(state, e.tertiary_id)) {
        state.hud_notices.Push({"TERRITORY CAPTURED", HudPriority::High, false, e.primary_id});
      } else if (IsPlayerFaction(state, e.secondary_id)) {
        state.hud_notices.Push({
            "TERRITORY LOST TO " + FactionName(state, e.tertiary_id),
            HudPriority::High, true, e.primary_id,
        });
      } else if (const auto* node = territory_.FindNodeDef(e.primary_id);
                 node != nullptr && (node->is_hq || node->size >= NodeSize::Large)) {
        state.hud_notices.Push({
            "N54 TERRITORY WATCH: " + FactionName(state, e.tertiary_id) + " takes control",
            HudPriority::Ambient, false, e.primary_id,
        });
      }
      const int32_t node_id = e.primary_id;
      const int32_t old_fid = e.secondary_id;
      const int32_t new_fid = e.tertiary_id;

      // 1. Notify Economy (disruption, loyalty reset, corp weekly gain/loss counters, chokepoints).
      std::vector<EconomyEvent> ee;
      economy_.OnNodeCaptured(state.economy, node_id, old_fid, new_fid, ectx, e.game_seconds, ee);

      // 2. Notify PersonLedger (seated bosses die; pooled/hiding replacements re-seat).
      const auto cap_people = state.people.OnNodeCaptured(node_id, old_fid, new_fid);
      for (int32_t killed_pid : cap_people.killed_person_ids) {
        const auto* pr = state.people.Find(killed_pid);
        const bool is_leader = (pr != nullptr && pr->role == PersonRole::Leader);
        economy_.OnLieutenantKilled(state.economy, old_fid, is_leader, e.game_seconds, ee);
      }
      for (int32_t killed_pol_id : cap_people.killed_politician_ids) {
        auto& ch = state.politics.city_hall;
        if (ch.deputy_mayor_person_id == killed_pol_id) {
          ch.deputy_mayor_person_id = 0;
          ch.deputy_mayor_display_name = DefaultDeputyNameForParty(
              ch.seated_party, ch.mayor_display_name, ch.deputy_mayor_display_name);
        }
        for (size_t pi = 0; pi < 3U; ++pi) {
          if (state.politics.city_hall.party_candidate_person_ids[pi] == killed_pol_id) {
            const auto assn = politics_.AssassinatePolitician(
                state.politics, static_cast<CityParty>(pi), new_fid, 1.0, e.game_seconds);
            RoutePoliticsEvents(state, assn.events, out);
            break;
          }
        }
      }

      // 3. Notify Politics (losing bloc satisfaction hit).
      if (const auto* tn = TerritoryEngine::FindNodeConst(state.territory, node_id); tn != nullptr) {
        // Assign captured node to new controller's leading bloc if none specified.
        if (tn->bloc_id == 0) {
          if (const auto* nf = PoliticsEngine::FindFactionConst(state.politics, new_fid);
              nf != nullptr && nf->leading_bloc_id > 0) {
            std::vector<TerritoryEvent> be;
            territory_.AssignBloc(state.territory, node_id, nf->leading_bloc_id, e.game_seconds, be);
            for (const auto& x : be) {
              out.territory_events.push_back(x);
            }
          }
        }
        CheckPlayerOrgOrganicSubBlocs(state, new_fid, e.game_seconds, out);
      }
      // Hit old controller's blocs on node loss.
      for (const auto& b : state.politics.blocs) {
        if (b.faction_id == old_fid) {
          politics_.OnBlocNodeLost(state.politics, old_fid, b.bloc_id);
          if (!cap_people.killed_person_ids.empty()) {
            politics_.OnBlocLieutenantKilled(state.politics, old_fid, b.bloc_id);
          }
          break;
        }
      }

      RouteEconomyEvents(state, ee, out);

      // 4. Notify Stock Market & News Feed of territorial shift.
      const auto* ndef = territory_.FindNodeDef(node_id);
      const bool is_hq = (ndef != nullptr && ndef->is_hq);
      const std::string node_label = (ndef != nullptr && !ndef->code.empty())
                                         ? ndef->code
                                         : ("Sector #" + std::to_string(node_id));
      const auto* old_pf = PoliticsEngine::FindFactionConst(state.politics, old_fid);
      const auto* new_pf = PoliticsEngine::FindFactionConst(state.politics, new_fid);
      const std::string old_name =
          (old_pf != nullptr && !old_pf->display_name.empty()) ? old_pf->display_name : "Rival Faction";
      const std::string new_name =
          (new_pf != nullptr && !new_pf->display_name.empty()) ? new_pf->display_name : "Unknown Forces";

      std::vector<MarketEvent> mke;
      const int32_t lose_bp =
          is_hq ? market_.Tunables().shock_hq_lost_bp : market_.Tunables().shock_node_lost_bp;
      market_.ApplyFactionShock(
          state.market,
          old_fid,
          lose_bp,
          NewsCategory::NightCityConflict,
          is_hq ? (old_name + " Headquarters Falls in " + node_label)
                : (new_name + " Seizes " + node_label + " From " + old_name),
          "Street skirmishes reshape Night City supply lines as " + new_name +
              " asserts control over " + node_label + ".",
          e.game_seconds,
          mke);
      market_.ApplyFactionShock(
          state.market,
          new_fid,
          market_.Tunables().shock_node_captured_bp,
          NewsCategory::NightCityConflict,
          "",
          "",
          e.game_seconds,
          mke);
      RouteMarketEvents(state, mke, out);
    } else if (e.type == TerritoryEventType::NodeTitleChanged) {
      if (auto* en = EconomyEngine::FindNode(state.economy, e.primary_id); en != nullptr) {
        en->title_faction_id = e.tertiary_id;
      }
    }
  }
}

void WorldSimEngine::RouteMilitaryEvents(
    WorldSimState& state,
    const std::vector<MilitaryEvent>& events,
    const EconomyExternalContext& ectx,
    WorldSimStepResult& out,
    bool use_defender_survivor_strength) const {
  for (const auto& e : events) {
    out.military_events.push_back(e);
    switch (e.type) {
      case MilitaryEventType::BlocDrafted: {
        if (auto* b = PoliticsEngine::FindBloc(state.politics, e.secondary_id); b != nullptr) {
          const double cost = static_cast<double>(e.tertiary_id) / 100.0;
          b->satisfaction = std::clamp(b->satisfaction - cost, 0.0, 100.0);
        }
        break;
      }
      case MilitaryEventType::CasualtiesSustained: {
        const int32_t fid = e.primary_id;
        const int32_t bloc_id = e.secondary_id;
        const int32_t human_losses = static_cast<int32_t>(e.amount);
        const int32_t robo_losses = e.tertiary_id >> 1;
        const bool other_bloc = (e.tertiary_id & 1) != 0;

        std::vector<EconomyEvent> ee;
        if (human_losses > 0) {
          state.weekly_city_casualties += human_losses;
          economy_.ConsumeMaterielForReplacement(
              state.economy, fid, TechCategory::Weapons, human_losses, e.game_seconds, ee);
          economy_.ConsumeMaterielForReplacement(
              state.economy, fid, TechCategory::Cyberware, std::max(1, human_losses / 2),
              e.game_seconds, ee);
          politics_.OnBlocManpowerLost(state.politics, bloc_id, human_losses, other_bloc);
        }
        if (robo_losses > 0) {
          economy_.ConsumeMaterielForReplacement(
              state.economy, fid, TechCategory::Robotics, robo_losses, e.game_seconds, ee);
        }
        RouteEconomyEvents(state, ee, out);
        break;
      }
      case MilitaryEventType::BattleResolved: {
        const auto* bat = MilitaryEngine::FindBattleConst(state.military, e.primary_id);
        if (bat == nullptr) {
          break;
        }
        std::vector<TerritoryEvent> te;
        if (bat->status == BattleStatus::AttackerWon) {
          territory_.ResolveCapture(
              state.territory,
              bat->target_node_id,
              bat->attacker_faction_id,
              false, // Assault takes physical control untitled; title comes via coring or peace.
              CaptureReason::Assault,
              e.game_seconds,
              te,
              bat->attacker_bloc_id);
        } else if (bat->status == BattleStatus::DefenderWon) {
          territory_.ClearContest(state.territory, bat->target_node_id);
          if (use_defender_survivor_strength) {
            const double max_hc = static_cast<double>(FixedGarrisonHeadcountForSize(bat->target_size));
            const double rem_ratio = std::clamp(bat->defender_troops / max_hc, 0.1, 1.0);
            if (const auto* tn = TerritoryEngine::FindNodeConst(state.territory, bat->target_node_id);
                tn != nullptr) {
              territory_.ApplyGarrisonDamage(state.territory, tn->node_id, rem_ratio - tn->strength);
            }
          }
        }
        RouteTerritoryEvents(state, te, ectx, out);
        const bool ordered_by_player = bat->player_ordered && bat->status == BattleStatus::AttackerWon;
        if ((e.player_present || ordered_by_player) && IsPlayerFaction(state, e.tertiary_id)) {
          const bool covered_by_contract = std::ranges::any_of(state.ai.contracts, [&](const auto& contract) {
            return contract.linked_battle_id == bat->battle_id && contract.sponsor_faction_id == e.tertiary_id &&
                contract.status == ContractStatus::Accepted;
          });
          if (!covered_by_contract) {
            AwardPlayerReputation(state, e.tertiary_id, kBattleVictoryReputation, e.game_seconds, out);
          }
        }
        break;
      }
      default:
        break;
    }
  }
}

void WorldSimEngine::QueuePoliticsNotice(WorldSimState& state, const PoliticsEvent& e) {
  const bool own_faction = IsPlayerFaction(state, e.primary_id);
  switch (e.type) {
    case PoliticsEventType::WarDeclared:
    case PoliticsEventType::WarPeaceSettled: {
      const auto war = std::ranges::find(state.politics.wars, e.primary_id, &WarRecord::war_id);
      const int32_t player = state.economy.player.faction_id;
      const bool player_at_war = IsPlayerFaction(state, e.secondary_id) ||
          IsPlayerFaction(state, e.tertiary_id) ||
          (player > 0 && war != state.politics.wars.end() &&
           (std::ranges::find(war->attacker_allies, player) != war->attacker_allies.end() ||
            std::ranges::find(war->defender_allies, player) != war->defender_allies.end()));
      const bool declared = e.type == PoliticsEventType::WarDeclared;
      const std::string summary = declared
          ? FactionName(state, e.secondary_id) + " declares war on " + FactionName(state, e.tertiary_id)
          : FactionName(state, e.secondary_id) + " and " + FactionName(state, e.tertiary_id) + " sign peace";
      state.hud_notices.Push({
          player_at_war ? summary : "N54 BREAKING: " + summary,
          player_at_war ? HudPriority::High : HudPriority::Breaking,
          player_at_war && declared,
      });
      break;
    }
    case PoliticsEventType::CivilWarStarted:
      state.hud_notices.Push({
          "CIVIL WAR: " + FactionName(state, e.primary_id),
          own_faction ? HudPriority::High : HudPriority::Breaking, own_faction,
      });
      break;
    case PoliticsEventType::CivilWarResolved: {
      const auto* bloc = PoliticsEngine::FindBlocConst(state.politics, e.tertiary_id);
      const auto faction = FactionName(state, e.primary_id);
      state.hud_notices.Push({
          bloc == nullptr ? "CIVIL WAR ENDED: " + faction
                          : "CIVIL WAR ENDED: " + bloc->display_name + " leads " + faction,
          own_faction ? HudPriority::High : HudPriority::Breaking,
      });
      break;
    }
    case PoliticsEventType::LeadershipStateChanged:
      if (e.tertiary_id == static_cast<int32_t>(LeadershipState::InternalWar)) {
        const auto* faction = PoliticsEngine::FindFactionConst(state.politics, e.primary_id);
        if (faction != nullptr && !faction->civil_war_active) {
          state.hud_notices.Push({
              "LEADERSHIP CRISIS: " + FactionName(state, e.primary_id),
              own_faction ? HudPriority::High : HudPriority::Ambient, own_faction,
          });
        }
      }
      break;
    case PoliticsEventType::RelationChanged: {
      const auto allied = static_cast<int32_t>(RelationLevel::Allied);
      if (e.tertiary_id == allied || e.amount == allied) {
        const bool formed = e.tertiary_id == allied;
        state.hud_notices.Push({
            std::string(formed ? "ALLIANCE FORMED: " : "ALLIANCE COLLAPSED: ") +
                FactionName(state, e.primary_id) + " / " + FactionName(state, e.secondary_id),
            HudPriority::Breaking,
        });
      }
      break;
    }
    case PoliticsEventType::MayoralElectionHeld: {
      const auto winner = static_cast<CityParty>(std::clamp(e.primary_id, 0, 2));
      const std::string mayor = state.politics.city_hall.mayor_display_name.empty()
                                    ? std::string(CityPartyDisplayName(winner))
                                    : state.politics.city_hall.mayor_display_name;
      state.hud_notices.Push({
          "CITY HALL ELECTION: " + mayor + " (" + CityPartyDisplayName(winner) + ") wins Mayoralty",
          HudPriority::Breaking,
      });
      break;
    }
    default:
      break;
  }
}

void WorldSimEngine::RoutePoliticsEvents(
    WorldSimState& state,
    const std::vector<PoliticsEvent>& events,
    WorldSimStepResult& out) const {
  for (const auto& e : events) {
    out.politics_events.push_back(e);
    QueuePoliticsNotice(state, e);
    if (e.type == PoliticsEventType::ClaimCompleted) {
      std::vector<TerritoryEvent> te;
      territory_.TransferTitle(state.territory, e.primary_id, e.secondary_id, e.game_seconds, te);
      const auto ectx = BuildEconomyContext(state);
      RouteTerritoryEvents(state, te, ectx, out);
    } else if (e.type == PoliticsEventType::CivilWarStarted) {
      const auto* pf = PoliticsEngine::FindFactionConst(state.politics, e.primary_id);
      const std::string fname = (pf != nullptr && !pf->original_display_name.empty())
                                    ? pf->original_display_name
                                    : "Night City Faction";
      std::vector<MarketEvent> mke;
      market_.ApplyFactionShock(
          state.market,
          e.primary_id,
          market_.Tunables().shock_civil_war_started_bp,
          NewsCategory::NightCityConflict,
          "Internal Split Erupts Inside " + fname,
          "Loyalists and Dissenters clash over leadership control; affiliated holdings tumble.",
          e.game_seconds,
          mke);
      RouteMarketEvents(state, mke, out);
    } else if (e.type == PoliticsEventType::MayoralElectionHeld) {
      const auto winner = static_cast<CityParty>(std::clamp(e.primary_id, 0, 2));
      std::vector<MarketEvent> mke;
      if (winner == CityParty::ProCorp) {
        for (const auto& t : state.market.tickers) {
          if (t.kind == TickerKind::Megacorp) {
            market_.ApplyTickerShock(
                state.market, t.symbol, market_.Tunables().shock_pro_corp_mayor_boost_bp,
                NewsCategory::CityHallPolitics, "", "", e.game_seconds, mke);
          }
        }
        market_.ApplyTickerShock(
            state.market,
            "NGTCP",
            200,
            NewsCategory::CityHallPolitics,
            "Pro-Corporate Slate Wins Night City Mayoral Election",
            "Megacorp shares rally on deregulation pledges and NCPD security funding.",
            e.game_seconds,
            mke);
      } else if (winner == CityParty::ProGang) {
        for (const auto& t : state.market.tickers) {
          if (t.kind == TickerKind::Megacorp) {
            market_.ApplyTickerShock(
                state.market, t.symbol, market_.Tunables().shock_pro_gang_mayor_drop_bp,
                NewsCategory::CityHallPolitics, "", "", e.game_seconds, mke);
          }
        }
        market_.PublishNews(
            state.market,
            NewsCategory::CityHallPolitics,
            "NGTCP",
            0,
            "Anti-Corporate Populist Wins City Hall",
            "Corporate equities slide as street coalitions gain regulatory leverage.",
            market_.Tunables().shock_pro_gang_mayor_drop_bp,
            e.game_seconds,
            mke);
      } else {
        market_.ApplyTickerShock(
            state.market,
            "NGTCP",
            150,
            NewsCategory::CityHallPolitics,
            "Federalist Candidate Secures Night City Mayoralty",
            "City Hall vows municipal independence from both megacorps and street syndicates.",
            e.game_seconds,
            mke);
      }
      RouteMarketEvents(state, mke, out);
    } else if (e.type == PoliticsEventType::PoliticianAssassinated) {
      const size_t pidx = static_cast<size_t>(std::clamp(e.primary_id, 0, 2));
      const bool was_mayor = (e.amount != 0);
      // Sync PersonLedger: if the replacement candidate does not yet have a PersonRecord, seed one.
      if (state.politics.city_hall.party_candidate_person_ids[pidx] == 0) {
        state.politics.city_hall.party_candidate_person_ids[pidx] = state.people.AddPolitician(
            state.politics.city_hall.party_candidates[pidx], "", false,
            PoliticianCampaignVenues(pidx));
      }
      std::vector<MarketEvent> mke;
      market_.ApplyTickerShock(
          state.market,
          "NGTCP",
          was_mayor ? -300 : -120,
          NewsCategory::CityHallPolitics,
          was_mayor ? "BREAKING: Night City Mayor Assassinated; Emergency Election Called"
                    : "City Hall Council Figure Killed in Targeted Hit",
          was_mayor ? "Claims frozen at City Hall as Night City prepares for a 7-day special election."
                    : "Security tightened around Corpo Plaza following political assassination.",
          e.game_seconds,
          mke);
      RouteMarketEvents(state, mke, out);
    } else if (e.type == PoliticsEventType::DistrictMobilized) {
      const int32_t fid = e.primary_id;
      const int32_t sdid = e.secondary_id;
      const double bonus = politics_.Defs().tunables.mobilization_loyalty_bonus;
      for (auto& en : state.economy.nodes) {
        if (en.controller_faction_id != fid) continue;
        const auto* tdef = territory_.FindNodeDef(en.node_id);
        if (tdef != nullptr && tdef->sub_district_id == sdid) {
          const double cap = (en.title_faction_id == fid)
                                 ? 100.0
                                 : economy_.Defs().tunables.untitled_max_loyalty;
          en.loyalty = std::clamp(en.loyalty + bonus, 0.0, cap);
        }
      }
    } else if (e.type == PoliticsEventType::CityPolicyEnacted ||
               e.type == PoliticsEventType::CityPolicyRepealed) {
      const auto* def = politics_.FindCityPolicyDefByIndex(e.primary_id);
      if (def != nullptr) {
        const bool enacted = (e.type == PoliticsEventType::CityPolicyEnacted);
        const bool expired = (!enacted && e.tertiary_id == 1);
        const int32_t shock_bp = enacted ? def->market_shock_bp : -(def->market_shock_bp / 2);
        const std::string sponsor =
            (e.secondary_id > 0) ? FactionName(state, e.secondary_id) : "Mayor's Office";
        std::vector<MarketEvent> mke;
        if (shock_bp != 0 && !expired) {
          for (const auto& t : state.market.tickers) {
            if ((def->shock_megacorps && t.kind == TickerKind::Megacorp) ||
                (def->shock_gang_fronts && t.kind == TickerKind::GangFront)) {
              market_.ApplyTickerShock(
                  state.market, t.symbol, shock_bp, NewsCategory::CityHallPolitics, "", "",
                  e.game_seconds, mke);
            }
          }
        }
        if (enacted) {
          state.hud_notices.Push({
              "CITY HALL DECREE: " + def->display_name + " enacted (" + sponsor + ")",
              HudPriority::Breaking,
          });
        } else {
          state.hud_notices.Push({
              (expired ? "CITY POLICY EXPIRED: " : "CITY POLICY REPEALED: ") + def->display_name,
              expired ? HudPriority::Ambient : HudPriority::Breaking,
          });
        }
        const std::string headline =
            enacted ? ("City Hall Enacts " + def->display_name)
                    : (expired ? ("City Hall Policy Expires: " + def->display_name)
                               : ("City Hall Repeals " + def->display_name));
        const std::string summary =
            enacted ? (sponsor + " secured passage of " + def->display_name + ". " + def->summary)
                    : (expired ? (def->display_name + " has reached the end of its statutory term.")
                               : (sponsor + " lobbied City Hall to overturn " + def->display_name + "."));
        market_.PublishNews(
            state.market,
            NewsCategory::CityHallPolitics,
            "NGTCP",
            e.secondary_id,
            headline,
            summary,
            expired ? 0 : shock_bp,
            e.game_seconds,
            mke);
        RouteMarketEvents(state, mke, out);
      }
    }
  }
}

void WorldSimEngine::RouteEspionageEvents(
    WorldSimState& state,
    const std::vector<EspionageEvent>& events,
    WorldSimStepResult& out) const {
  for (const auto& e : events) {
    out.espionage_events.push_back(e);
    switch (e.type) {
      case EspionageEventType::OpDiscovered: {
        const RelationLevel cur = politics_.GetRelation(state.politics, e.primary_id, e.secondary_id);
        const RelationLevel next =
            (cur == RelationLevel::Allied) ? RelationLevel::Friendly
                                           : (cur == RelationLevel::Friendly ? RelationLevel::Neutral
                                                                             : RelationLevel::Hostile);
        std::vector<PoliticsEvent> pe;
        politics_.SetRelation(state.politics, e.primary_id, e.secondary_id, next, e.game_seconds, pe);
        if (auto* sf = PoliticsEngine::FindFaction(state.politics, e.primary_id); sf != nullptr) {
          sf->coalition_heat += 15.0;
        }
        // Lever 4 backlash: a discovered smear hurts the sponsor's own endorsed party.
        if (static_cast<CovertOpKind>(e.tertiary_id) == CovertOpKind::LeakScandal) {
          politics_.ApplySmearBacklash(state.politics, e.primary_id);
        }
        RoutePoliticsEvents(state, pe, out);
        break;
      }
      case EspionageEventType::OpResolved: {
        state.weekly_espionage_events += 1;
        const auto* op = EspionageEngine::FindOpConst(state.espionage, e.primary_id);
        if (op != nullptr && op->in_world_player_contract && op->status == CovertOpStatus::Succeeded) {
          AwardPlayerReputation(state, op->sponsor_faction_id, kCovertOpReputation, e.game_seconds, out);
        }
        break;
      }
      case EspionageEventType::NodeSabotaged: {
        if (auto* en = EconomyEngine::FindNode(state.economy, e.primary_id); en != nullptr) {
          en->disruption_hours = std::max(en->disruption_hours, e.tertiary_id);
        }
        const double dmg = static_cast<double>(e.amount) / 10000.0;
        territory_.ApplyGarrisonDamage(state.territory, e.primary_id, dmg);
        std::vector<MarketEvent> mke;
        market_.ApplyFactionShock(
            state.market,
            e.secondary_id,
            market_.Tunables().shock_node_sabotaged_bp,
            NewsCategory::EspionageLeak,
            "Explosions Disrupt Night City Commercial Operations",
            "Suspected industrial sabotage halts facility output for 48 hours.",
            e.game_seconds,
            mke);
        RouteMarketEvents(state, mke, out);
        break;
      }
      case EspionageEventType::InformantEliminated: {
        // Informant down: defenders lose cover (-0.10 while compromised), strength and loyalty.
        if (auto* en = EconomyEngine::FindNode(state.economy, e.primary_id); en != nullptr) {
          en->intel_compromised_hours = std::max(en->intel_compromised_hours, e.tertiary_id);
          en->loyalty = std::clamp(en->loyalty + espionage_.Tunables().informant_loyalty_hit, 0.0, 100.0);
        }
        territory_.ApplyGarrisonDamage(state.territory, e.primary_id, static_cast<double>(e.amount) / 10000.0);
        break;
      }
      case EspionageEventType::ResearchStolen: {
        if (auto* ef = EconomyEngine::FindFaction(state.economy, e.primary_id); ef != nullptr) {
          const size_t cat_idx = static_cast<size_t>(std::clamp(e.tertiary_id, 0, 4));
          ef->research_progress[cat_idx] += static_cast<double>(e.amount) / 100.0;
        }
        std::vector<MarketEvent> mke;
        market_.ApplyFactionShock(
            state.market,
            e.secondary_id,
            market_.Tunables().shock_research_stolen_victim_bp,
            NewsCategory::EspionageLeak,
            "Proprietary R&D Schematics Exfiltrated in Data Heist",
            "Analysts slash near-term tech margins after unconfirmed corporate vault breach.",
            e.game_seconds,
            mke);
        market_.ApplyFactionShock(
            state.market,
            e.primary_id,
            market_.Tunables().shock_research_stolen_thief_bp,
            NewsCategory::EspionageLeak,
            "",
            "",
            e.game_seconds,
            mke);
        RouteMarketEvents(state, mke, out);
        break;
      }
      case EspionageEventType::UnrestFomented: {
        if (auto* en = EconomyEngine::FindNode(state.economy, e.primary_id); en != nullptr) {
          en->loyalty = std::clamp(en->loyalty + static_cast<double>(e.amount) / 100.0, 0.0, 100.0);
        }
        if (auto* blk = PoliticsEngine::FindBloc(state.politics, e.tertiary_id); blk != nullptr) {
          blk->satisfaction = std::clamp(
              blk->satisfaction + espionage_.Tunables().foment_bloc_satisfaction_hit, 0.0, 100.0);
        }
        break;
      }
      case EspionageEventType::ScandalLeaked: {
        const size_t pidx = static_cast<size_t>(std::clamp(e.secondary_id, 0, 2));
        politics_.ApplyScandalLeak(
            state.politics, static_cast<CityParty>(pidx), static_cast<double>(e.amount) / 100.0);
        const auto* pf = PoliticsEngine::FindFactionConst(state.politics, e.primary_id);
        const std::string fname = (pf != nullptr && !pf->display_name.empty())
                                      ? pf->display_name
                                      : "Night City Syndicate";
        std::vector<MarketEvent> mke;
        market_.ApplyFactionShock(
            state.market,
            e.primary_id,
            e.tertiary_id, // shock_bp (e.g. -800 = -8%)
            NewsCategory::EspionageLeak,
            "LEAKED DOSSIER: " + fname + " Implicated in City Hall Scandal",
            "Bombshell NET leak triggers immediate sell-off across linked Night City equities.",
            e.game_seconds,
            mke);
        RouteMarketEvents(state, mke, out);
        break;
      }
      case EspionageEventType::PoliticianHitExecuted: {
        const auto party = static_cast<CityParty>(std::clamp(e.primary_id, 0, 2));
        const int32_t target_pid =
            state.politics.city_hall.party_candidate_person_ids[static_cast<size_t>(party)];
        if (target_pid > 0) {
          state.people.MarkDead(target_pid);
        }
        const double disc = (e.tertiary_id != 0) ? 1.0 : 0.0;
        const auto res = politics_.AssassinatePolitician(
            state.politics, party, e.secondary_id, disc, e.game_seconds);
        RoutePoliticsEvents(state, res.events, out);
        break;
      }
      case EspionageEventType::LieutenantHitExecuted: {
        std::vector<EconomyEvent> ee;
        economy_.OnLieutenantKilled(state.economy, e.secondary_id, false, e.game_seconds, ee);
        RouteEconomyEvents(state, ee, out);
        politics_.OnBlocLieutenantKilled(state.politics, e.secondary_id, e.tertiary_id);
        break;
      }
      case EspionageEventType::LeaderHitExecuted: {
        if (auto* pf = PoliticsEngine::FindFaction(state.politics, e.primary_id); pf != nullptr) {
          if (pf->leader_person_id > 0) {
            state.people.MarkDead(pf->leader_person_id);
          }
          pf->leader_person_id = 0; // Triggers succession / InternalWar on next politics check.
          if (!pf->civil_war_active) {
            std::vector<PoliticsEvent> pe;
            const LeadershipState old_ls = pf->leadership_state;
            pf->leadership_state = LeadershipState::InternalWar;
            if (old_ls != LeadershipState::InternalWar) {
              pe.push_back(PoliticsEvent{
                  PoliticsEventType::LeadershipStateChanged,
                  e.game_seconds,
                  pf->faction_id,
                  static_cast<int32_t>(old_ls),
                  static_cast<int32_t>(LeadershipState::InternalWar),
                  0,
              });
            }
            RoutePoliticsEvents(state, pe, out);
          }
        }
        std::vector<EconomyEvent> ee;
        economy_.OnLieutenantKilled(state.economy, e.primary_id, true, e.game_seconds, ee);
        RouteEconomyEvents(state, ee, out);
        {
          const auto* pf = PoliticsEngine::FindFactionConst(state.politics, e.primary_id);
          const std::string fname = (pf != nullptr && !pf->display_name.empty())
                                        ? pf->display_name
                                        : "Faction";
          std::vector<MarketEvent> mke;
          market_.ApplyFactionShock(
              state.market,
              e.primary_id,
              market_.Tunables().shock_leader_assassinated_bp,
              NewsCategory::NightCityConflict,
              "FLASH: Leadership Assassination Shakes " + fname,
              "Succession vacuum sends shockwaves through NCSE trading desks.",
              e.game_seconds,
              mke);
          RouteMarketEvents(state, mke, out);
        }
        break;
      }
      default:
        break;
    }
  }
}

void WorldSimEngine::RouteMarketEvents(
    WorldSimState& state,
    const std::vector<MarketEvent>& events,
    WorldSimStepResult& out,
    bool player_cash_settled_by_caller) const {
  for (const auto& e : events) {
    out.market_events.push_back(e);
    if (e.type == MarketEventType::NewsPublished &&
        (std::abs(e.tertiary_id) >= kBreakingShockBasisPoints ||
         e.secondary_id == static_cast<int32_t>(NewsCategory::CityHallPolitics))) {
      const auto news = std::ranges::find(state.market.news_feed, e.primary_id, &NewsItem::news_id);
      if (news != state.market.news_feed.end()) {
        state.hud_notices.Push({"N54 BREAKING: " + news->headline, HudPriority::Ambient});
      }
    } else if (e.type == MarketEventType::TickerShockApplied &&
               std::abs(e.tertiary_id) >= kBreakingShockBasisPoints) {
      // ApplyTickerShock emits the headline afterwards when one is available.
      state.hud_notices.Push({
          "NCSE MARKET SHOCK: " + e.symbol + " (" + std::to_string(e.tertiary_id) + " bp)",
          HudPriority::Ambient,
      });
    }
    // Apply liquid cash settlements for trades, escrow, margin-call refunds, and dividends.
    // Note: ShortBorrowFeeCharged is already deducted from posted_collateral inside StepWeek.
    const bool escrow = e.type == MarketEventType::OrderQueued ||
                        e.type == MarketEventType::EscrowReleased;
    const bool trade = e.type == MarketEventType::OrderFilled ||
                       e.type == MarketEventType::ShortMarginCalled ||
                       e.type == MarketEventType::DividendPaid;
    if ((!escrow && !trade) || e.amount == 0) {
      continue;
    }
    const int32_t tid = e.primary_id;
    if (tid == kPlayerTraderId) {
      // Market open releases escrow before debiting the fill, so the ledger never goes negative.
      if (!player_cash_settled_by_caller) {
        state.market.player_pending_cash_settlement += e.amount;
      }
    } else if (auto* ef = EconomyEngine::FindFaction(state.economy, tid); ef != nullptr) {
      ef->eddies = std::max<int64_t>(0, ef->eddies + e.amount);
      if (trade) {
        ef->week_trade_net += e.amount;
      }
    }
  }
}

void WorldSimEngine::RouteMissionEvents(
    WorldSimState& state,
    const std::vector<MissionEvent>& events,
    WorldSimStepResult& out) const {
  for (const auto& e : events) {
    out.mission_events.push_back(e);
    // When a player contract expires (48h hold window) or cancels, hand any linked op/battle
    // cleanly back to off-screen simulation so the sponsoring faction never deadlocks!
    if (e.type == MissionEventType::ContractExpired ||
        e.type == MissionEventType::ContractCancelled) {
      if (e.secondary_id > 0) {
        espionage_.SetOpInWorldPlayerContract(state.espionage, e.secondary_id, false);
      }
      if (e.tertiary_id > 0) {
        military_.SetBattleInWorldOverride(state.military, e.tertiary_id, false);
      }
    }
  }
}

void WorldSimEngine::ExecuteAiIntents(
    WorldSimState& state,
    const std::vector<AiActionIntent>& intents,
    int32_t game_seconds,
    WorldSimStepResult& out) const {
  for (const auto& intent : intents) {
    switch (intent.kind) {
      case AiActionKind::SetLoyaltySpending: {
        economy_.SetNodeLoyaltySpending(state.economy, intent.node_id, intent.amount);
        break;
      }
      case AiActionKind::SetResearchFocus: {
        economy_.SetResearchFocus(state.economy, intent.faction_id, intent.tech_category);
        break;
      }
      case AiActionKind::FileClaim: {
        const auto res = FileNodeClaim(state, intent.faction_id, intent.node_id, game_seconds);
        RoutePoliticsEvents(state, res.events, out);
        break;
      }
      case AiActionKind::LobbyCityHall: {
        auto* ef = EconomyEngine::FindFaction(state.economy, intent.faction_id);
        const int64_t spend = (ef != nullptr && ef->eddies >= 10000) ? 5000 : 0;
        if (politics_.IsCampaignSeason(state.politics)) {
          if (state.politics.city_hall.election_endorsers.find(intent.faction_id) ==
              state.politics.city_hall.election_endorsers.end()) {
            (void)SetElectionEndorsement(state, intent.faction_id, intent.party, game_seconds, out);
          }
          (void)DonateToCampaign(state, intent.faction_id, intent.party, spend, 10.0, game_seconds, out);
          const auto holders = territory_.ComputeAllSubDistrictHolders(state.territory);
          for (const auto& [sdid, holder] : holders) {
            if (holder == intent.faction_id &&
                state.politics.city_hall.mobilized_sub_districts.find(sdid) ==
                    state.politics.city_hall.mobilized_sub_districts.end()) {
              (void)MobilizeDistrictVoters(state, intent.faction_id, sdid, intent.party, game_seconds, out);
              break;
            }
          }
        } else if (politics_.LobbyParty(state.politics, intent.faction_id, intent.party, spend, 10.0)) {
          if (ef != nullptr && spend > 0) {
            ef->eddies = std::max<int64_t>(0, ef->eddies - spend);
            ef->week_upkeep_paid += spend;
          }
        }
        break;
      }
      case AiActionKind::LaunchEspionageOp: {
        CovertOpRequest req;
        req.kind = intent.covert_op_kind;
        req.sponsor_faction_id = intent.faction_id;
        req.target_faction_id = intent.target_faction_id;
        req.target_node_id = intent.node_id;
        req.target_tech_category = intent.tech_category;
        req.target_party = intent.party;
        req.contractor_tier = intent.contractor_tier;
        const auto res = LaunchCovertOp(state, req, game_seconds, out);
        if (res.ok && intent.campaign_id > 0) {
          FactionAiEngine::LinkCampaignOp(state.ai, intent.campaign_id, res.op_id);
        }
        break;
      }
      case AiActionKind::LaunchAssault: {
        const auto res = LaunchNodeAssault(
            state, intent.faction_id, intent.bloc_id, intent.node_id, intent.amount,
            game_seconds, out);
        if (res.ok && intent.campaign_id > 0) {
          FactionAiEngine::LinkCampaignBattle(state.ai, intent.campaign_id, res.battle_id, game_seconds);
        }
        break;
      }
      case AiActionKind::SettlePeace: {
        (void)SettleWarPeace(state, intent.war_id, intent.faction_id, game_seconds, out);
        break;
      }
      case AiActionKind::FundSpecialTech: {
        (void)FundNextSpecialTechTier(state, intent.faction_id, game_seconds, out);
        break;
      }
    }
  }
}

WorldSimStepResult WorldSimEngine::AdvanceTime(
    WorldSimState& state,
    int32_t current_game_seconds,
    int32_t max_catchup_hours) const {
  WorldSimStepResult out;
  const auto clk = AdvanceHierarchicalClock(state.clock, current_game_seconds, max_catchup_hours);
  state.economy.clock = state.clock;
  out.hours_settled = clk.hours_settled;
  out.city_hall_opens_settled = clk.city_hall_opens_settled;
  out.days_settled = clk.days_settled;
  out.weeks_settled = clk.weeks_settled;
  out.hours_skipped_over_cap = clk.hours_skipped_over_cap;

  for (const auto& tick : clk.ticks) {
    switch (tick.cadence) {
      case TickCadence::Hourly: {
        SyncNodeStatesToEconomy(state);
        const auto mctx = BuildMilitaryContext(state);
        SyncActiveManpowerToEconomy(state, mctx);

        const auto ectx = BuildEconomyContext(state);
        std::vector<EconomyEvent> ee;
        economy_.StepHour(state.economy, tick.game_seconds, ectx, ee);
        RouteEconomyEvents(state, ee, out);

        const auto tctx = BuildTerritoryContext(state);
        std::vector<TerritoryEvent> te;
        territory_.StepHour(state.territory, tick.game_seconds, tctx, te);
        RouteTerritoryEvents(state, te, ectx, out);

        std::vector<MilitaryEvent> me;
        military_.StepHour(state.military, tick.game_seconds, mctx, me);
        RouteMilitaryEvents(state, me, ectx, out);

        std::vector<PoliticsEvent> pe;
        politics_.StepHour(state.politics, tick.game_seconds, pe);
        RoutePoliticsEvents(state, pe, out);

        const auto spctx = BuildEspionageContext(state);
        std::vector<EspionageEvent> spe;
        espionage_.StepHour(state.espionage, tick.game_seconds, spctx, spe);
        RouteEspionageEvents(state, spe, out);

        std::vector<MarketEvent> mke;
        market_.StepHour(state.market, tick.game_seconds, mke);
        RouteMarketEvents(state, mke, out);

        {
          const auto aisnap = BuildFactionAiSnapshot(state);
          std::vector<MissionEvent> mie;
          ai_.StepHour(state.ai, aisnap, tick.game_seconds, mie);
          RouteMissionEvents(state, mie, out);
        }
        break;
      }

      case TickCadence::CityHallOpen: {
        std::vector<PoliticsEvent> pe;
        politics_.StepCityHallOpen(state.politics, tick.game_seconds, pe);
        RoutePoliticsEvents(state, pe, out);
        break;
      }

      case TickCadence::Daily: {
        SyncNodeStatesToEconomy(state);
        const auto ectx = BuildEconomyContext(state);
        std::vector<EconomyEvent> ee;
        economy_.StepDay(state.economy, tick.game_seconds, ectx, ee);
        RouteEconomyEvents(state, ee, out);

        std::vector<TerritoryEvent> te;
        territory_.StepDay(state.territory, tick.game_seconds, te);
        RouteTerritoryEvents(state, te, ectx, out);
        for (const auto& pf : state.politics.factions) {
          if (pf.player_founded) {
            CheckPlayerOrgOrganicSubBlocs(state, pf.faction_id, tick.game_seconds, out);
          }
        }

        const auto pctx = BuildPoliticsContext(state);
        std::vector<PoliticsEvent> pe;
        politics_.StepDay(state.politics, tick.game_seconds, pctx, pe);
        RoutePoliticsEvents(state, pe, out);

        const auto mctx = BuildMilitaryContext(state);
        std::vector<MilitaryEvent> me;
        military_.StepDay(state.military, tick.game_seconds, mctx, me);
        RouteMilitaryEvents(state, me, ectx, out);

        const auto spctx = BuildEspionageContext(state);
        std::vector<EspionageEvent> spe;
        espionage_.StepDay(state.espionage, tick.game_seconds, spctx, spe);
        RouteEspionageEvents(state, spe, out);

        const auto mkctx = BuildMarketContext(state);
        std::vector<MarketEvent> mke;
        market_.StepDay(state.market, tick.game_seconds, mkctx, mke);
        RouteMarketEvents(state, mke, out);

        if (state.autonomous_ai_enabled) {
          const auto aisnap = BuildFactionAiSnapshot(state);
          std::vector<AiActionIntent> intents;
          std::vector<MissionEvent> mie;
          ai_.StepDay(state.ai, aisnap, tick.game_seconds, intents, mie);
          ExecuteAiIntents(state, intents, tick.game_seconds, out);
          // Board after intents so today's new ops and battles are offered today, not tomorrow.
          ai_.RefreshMissionBoard(state.ai, BuildFactionAiSnapshot(state), tick.game_seconds, mie);
          RouteMissionEvents(state, mie, out);
        }
        break;
      }

      case TickCadence::Weekly: {
        SyncNodeStatesToEconomy(state);
        const auto ectx = BuildEconomyContext(state);
        std::vector<EconomyEvent> ee;
        economy_.StepWeek(state.economy, tick.game_seconds, ectx, ee);
        RouteEconomyEvents(state, ee, out);

        std::vector<TerritoryEvent> te;
        territory_.StepWeek(state.territory, tick.game_seconds, te);
        std::unordered_map<int32_t, int32_t> weekly_deltas;
        for (const auto& ev : te) {
          if (ev.type == TerritoryEventType::WeeklyTerritorySummary) {
            weekly_deltas[ev.primary_id] = static_cast<int32_t>(ev.amount);
          }
        }
        RouteTerritoryEvents(state, te, ectx, out);

        const auto pctx = BuildPoliticsContext(state);
        std::vector<PoliticsEvent> pe;
        politics_.StepWeek(state.politics, tick.game_seconds, pctx, weekly_deltas, pe);
        RoutePoliticsEvents(state, pe, out);

        std::vector<EspionageEvent> spe;
        espionage_.StepWeek(state.espionage, tick.game_seconds, spe);
        RouteEspionageEvents(state, spe, out);

        const auto mkctx = BuildMarketContext(state);
        std::vector<MarketEvent> mke;
        market_.StepWeek(state.market, tick.game_seconds, mkctx, mke);
        RouteMarketEvents(state, mke, out);
        state.weekly_city_casualties = 0;
        state.weekly_espionage_events = 0;

        if (state.autonomous_ai_enabled) {
          const auto aisnap = BuildFactionAiSnapshot(state);
          std::vector<AiActionIntent> intents;
          std::vector<MissionEvent> mie;
          ai_.StepWeek(state.ai, aisnap, tick.game_seconds, intents, mie);
          ExecuteAiIntents(state, intents, tick.game_seconds, out);
          RouteMissionEvents(state, mie, out);
        }
        break;
      }
    }
  }

  return out;
}

WorldAssaultResult WorldSimEngine::LaunchNodeAssault(
    WorldSimState& state,
    int32_t attacker_faction_id,
    int32_t attacker_bloc_id,
    int32_t target_node_id,
    int32_t requested_troops,
    int32_t game_seconds,
    WorldSimStepResult& out_events,
    bool player_ordered) const {
  WorldAssaultResult res;
  const auto tctx = BuildTerritoryContext(state);
  const auto check = territory_.CanAttackNode(state.territory, attacker_faction_id, target_node_id, tctx);
  res.attack_check = check.reason;
  if (!check.Allowed()) {
    res.error = AttackCheckReasonName(check.reason);
    return res;
  }

  const auto mctx = BuildMilitaryContext(state);
  const auto mil = military_.LaunchAssault(
      state.military, attacker_faction_id, attacker_bloc_id, target_node_id, requested_troops, mctx,
      game_seconds);
  if (!mil.ok) {
    res.error = mil.error;
    return res;
  }

  if (player_ordered && IsPlayerFaction(state, attacker_faction_id)) {
    MilitaryEngine::FindBattle(state.military, mil.battle_id)->player_ordered = true;
  }
  std::vector<TerritoryEvent> te;
  territory_.StartContest(state.territory, attacker_faction_id, target_node_id, tctx, game_seconds, te);
  const auto ectx = BuildEconomyContext(state);
  RouteTerritoryEvents(state, te, ectx, out_events);
  RouteMilitaryEvents(state, mil.events, ectx, out_events);

  res.ok = true;
  res.battle_id = mil.battle_id;
  return res;
}

GarrisonCasualtyResult WorldSimEngine::RecordGarrisonCasualty(
    WorldSimState& state,
    const GarrisonCasualtyReport& report,
    WorldSimStepResult& out_events) const {
  GarrisonCasualtyResult result;
  auto* node = TerritoryEngine::FindNode(state.territory, report.node_id);
  const auto* def = territory_.FindNodeDef(report.node_id);
  if (node == nullptr || def == nullptr) {
    result.error = "unknown node_id";
    return result;
  }

  const auto* battle = MilitaryEngine::FindActiveBattleAtNodeConst(state.military, report.node_id);
  const bool standing_defender = report.faction_id == node->controller_faction_id &&
      (battle == nullptr || report.faction_id == battle->defender_faction_id);
  if (report.faction_id <= 0 || (battle == nullptr && !standing_defender)) {
    result.error = "faction_id does not match the node garrison";
    return result;
  }

  std::vector<MilitaryEvent> events;
  if (!military_.RecordGarrisonCasualty(state.military, report, node->bloc_id, events)) {
    result.error = "faction_id has no troops in the active battle";
    return result;
  }

  if (standing_defender) {
    const auto* faction = EconomyEngine::FindFactionConst(state.economy, report.faction_id);
    const auto robotics = static_cast<size_t>(TechCategory::Robotics);
    const int32_t tier = faction != nullptr ? faction->fielded_tier[robotics] : 1;
    territory_.ApplyGarrisonCasualty(
        *node, 1.0 / FixedGarrisonHeadcountForSize(def->size),
        1.0 - military_.RoboticsSubstitutionShare(tier), report.is_robot);
  }

  // Live defender losses already reduced the node's strength individually.
  RouteMilitaryEvents(state, events, BuildEconomyContext(state), out_events, false);
  SyncNodeStatesToEconomy(state);
  SyncActiveManpowerToEconomy(state, BuildMilitaryContext(state));

  result.ok = true;
  result.node_strength_after = node->strength;
  if (battle != nullptr) {
    result.battle_id = battle->battle_id;
    result.remaining_attackers = battle->attacker_troops;
    result.remaining_defenders = battle->defender_troops;
    result.battle_resolved = battle->status != BattleStatus::Active;
    if (result.battle_resolved) {
      result.winner_faction_id = battle->status == BattleStatus::AttackerWon
          ? battle->attacker_faction_id : battle->defender_faction_id;
    }
  }
  return result;
}

bool WorldSimEngine::AbortBattle(
    WorldSimState& state,
    int32_t battle_id,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  const auto* battle = MilitaryEngine::FindBattleConst(state.military, battle_id);
  if (!military_.AbortBattle(state.military, battle_id, game_seconds, out_events.military_events)) {
    return false;
  }
  if (const auto* node = TerritoryEngine::FindNodeConst(state.territory, battle->target_node_id);
      node != nullptr && node->contested_by_faction_id == battle->attacker_faction_id) {
    territory_.ClearContest(state.territory, node->node_id);
  }
  SyncActiveManpowerToEconomy(state, BuildMilitaryContext(state));
  return true;
}

ClaimFilingResult WorldSimEngine::FileNodeClaim(
    WorldSimState& state,
    int32_t faction_id,
    int32_t node_id,
    int32_t game_seconds) const {
  const auto pctx = BuildPoliticsContext(state);
  return politics_.FileNodeClaim(state.politics, faction_id, node_id, pctx, game_seconds);
}

PoliticsActionResult WorldSimEngine::SetElectionEndorsement(
    WorldSimState& state,
    int32_t faction_id,
    CityParty party,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  const auto res = politics_.SetElectionEndorsement(state.politics, faction_id, party, game_seconds);
  if (res.ok) {
    RoutePoliticsEvents(state, res.events, out_events);
  }
  return res;
}

PoliticsActionResult WorldSimEngine::DonateToCampaign(
    WorldSimState& state,
    int32_t faction_id,
    CityParty party,
    int64_t eddies_spent,
    double influence_spent,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  auto* ef = EconomyEngine::FindFaction(state.economy, faction_id);
  if (eddies_spent > 0 && (ef == nullptr || ef->eddies < eddies_spent)) {
    return PoliticsActionResult{false, "insufficient treasury funds", 0, {}};
  }
  const auto res = politics_.DonateToCampaign(
      state.politics, faction_id, party, eddies_spent, influence_spent, game_seconds);
  if (res.ok) {
    if (ef != nullptr && eddies_spent > 0) {
      ef->eddies = std::max<int64_t>(0, ef->eddies - eddies_spent);
      ef->week_upkeep_paid += eddies_spent;
    }
    RoutePoliticsEvents(state, res.events, out_events);
  }
  return res;
}

PoliticsActionResult WorldSimEngine::MobilizeDistrictVoters(
    WorldSimState& state,
    int32_t faction_id,
    int32_t sub_district_id,
    CityParty party,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  const int64_t cost = politics_.Defs().tunables.mobilization_eddies_cost;
  auto* ef = EconomyEngine::FindFaction(state.economy, faction_id);
  if (ef == nullptr || ef->eddies < cost) {
    return PoliticsActionResult{false, "insufficient treasury funds for mobilization", 0, {}};
  }
  const auto pctx = BuildPoliticsContext(state);
  const auto res = politics_.MobilizeDistrictVoters(
      state.politics, faction_id, sub_district_id, party, pctx, game_seconds);
  if (res.ok) {
    ef->eddies = std::max<int64_t>(0, ef->eddies - cost);
    ef->week_upkeep_paid += cost;
    RoutePoliticsEvents(state, res.events, out_events);
  }
  return res;
}

PoliticsActionResult WorldSimEngine::EnactCityPolicyByLobby(
    WorldSimState& state,
    int32_t faction_id,
    const std::string& policy_code,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  const auto* def = politics_.FindCityPolicyDef(policy_code);
  if (def == nullptr) {
    return PoliticsActionResult{false, "unknown city policy code", 0, {}};
  }
  auto* ef = EconomyEngine::FindFaction(state.economy, faction_id);
  if (ef == nullptr || ef->eddies < def->lobby_eddies_cost) {
    return PoliticsActionResult{false, "insufficient treasury funds to lobby city policy", 0, {}};
  }
  const auto res =
      politics_.EnactCityPolicyByLobby(state.politics, faction_id, policy_code, game_seconds);
  if (res.ok) {
    ef->eddies = std::max<int64_t>(0, ef->eddies - def->lobby_eddies_cost);
    ef->week_upkeep_paid += def->lobby_eddies_cost;
    RoutePoliticsEvents(state, res.events, out_events);
  }
  return res;
}

PoliticsActionResult WorldSimEngine::RepealCityPolicyByLobby(
    WorldSimState& state,
    int32_t faction_id,
    const std::string& policy_code,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  const int64_t cost = politics_.Defs().tunables.city_policy_repeal_eddies_cost;
  auto* ef = EconomyEngine::FindFaction(state.economy, faction_id);
  if (ef == nullptr || ef->eddies < cost) {
    return PoliticsActionResult{false, "insufficient treasury funds to repeal city policy", 0, {}};
  }
  const auto res =
      politics_.RepealCityPolicyByLobby(state.politics, faction_id, policy_code, game_seconds);
  if (res.ok) {
    ef->eddies = std::max<int64_t>(0, ef->eddies - cost);
    ef->week_upkeep_paid += cost;
    RoutePoliticsEvents(state, res.events, out_events);
  }
  return res;
}

PeaceSettlementPlan WorldSimEngine::SettleWarPeace(
    WorldSimState& state,
    int32_t war_id,
    int32_t winner_faction_id,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  const auto pctx = BuildPoliticsContext(state);
  std::vector<PoliticsEvent> pe;
  const auto plan =
      politics_.ComputeAndSettlePeace(state.politics, war_id, winner_faction_id, pctx, game_seconds, pe);
  RoutePoliticsEvents(state, pe, out_events);

  const auto ectx = BuildEconomyContext(state);
  std::vector<TerritoryEvent> te;
  for (int32_t nid : plan.title_transfer_nodes) {
    territory_.TransferTitle(state.territory, nid, plan.winner_faction_id, game_seconds, te);
  }
  for (int32_t nid : plan.reverted_nodes) {
    territory_.ResolveCapture(
        state.territory, nid, plan.loser_faction_id, false, CaptureReason::PeaceSettlement,
        game_seconds, te);
  }
  RouteTerritoryEvents(state, te, ectx, out_events);
  SyncNodeStatesToEconomy(state);
  return plan;
}

DiplomacyActionResult WorldSimEngine::ProposeNonAggressionPact(
    WorldSimState& state,
    int32_t proposer_faction_id,
    int32_t target_faction_id,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  const auto pctx = BuildPoliticsContext(state);
  const auto& tunables = politics_.Defs().tunables;
  const bool rival = politics_.AreRivals(state.politics, proposer_faction_id, target_faction_id);
  const bool hostile = politics_.GetRelation(
                           state.politics, proposer_faction_id, target_faction_id) ==
      RelationLevel::Hostile;
  const bool sweeten = hostile || rival;
  const double influence_offer =
      sweeten ? tunables.diplomacy_hostile_pact_gift_influence : 0.0;
  const int64_t eddies_offer =
      sweeten ? tunables.diplomacy_hostile_pact_gift_eddies : 0;

  if (sweeten) {
    const auto* proposer =
        PoliticsEngine::FindFactionConst(state.politics, proposer_faction_id);
    if (proposer != nullptr && proposer->political_influence < influence_offer) {
      DiplomacyActionResult res;
      res.error = "Not enough political influence for the " +
          std::to_string(std::lround(influence_offer)) + "-point goodwill offer.";
      return res;
    }
  }
  if (!FactionCanPayEddies(state, proposer_faction_id, eddies_offer)) {
    DiplomacyActionResult res;
    res.error = "Not enough faction treasury for the E$ " + std::to_string(eddies_offer) +
        " goodwill offer.";
    return res;
  }

  auto res = politics_.ProposeNonAggressionPact(
      state.politics, proposer_faction_id, target_faction_id, influence_offer, eddies_offer,
      pctx, game_seconds);
  if (!res.ok || !res.accepted) {
    return res;
  }
  TransferFactionEddies(state, proposer_faction_id, target_faction_id, res.eddies_cost);
  RoutePoliticsEvents(state, res.events, out_events);
  return res;
}

DiplomacyActionResult WorldSimEngine::ProposePeace(
    WorldSimState& state,
    int32_t proposer_faction_id,
    int32_t target_faction_id,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  const auto pctx = BuildPoliticsContext(state);
  const auto& tunables = politics_.Defs().tunables;

  // A war-exhausted target accepts a white peace; a target still confident needs reparations.
  auto res = politics_.ProposePeace(
      state.politics, proposer_faction_id, target_faction_id, 0, pctx, game_seconds);
  if (!res.ok || res.accepted) {
    if (res.ok && res.accepted) {
      RoutePoliticsEvents(state, res.events, out_events);
    }
    return res;
  }

  const int64_t reparations = tunables.diplomacy_peace_reparations_eddies;
  if (!FactionCanPayEddies(state, proposer_faction_id, reparations)) {
    res.refusal += " (reparations of E$ " + std::to_string(reparations) +
        " could change their mind, but the treasury cannot cover it)";
    return res;
  }
  res = politics_.ProposePeace(
      state.politics, proposer_faction_id, target_faction_id, reparations, pctx, game_seconds);
  if (!res.ok || !res.accepted) {
    return res;
  }
  TransferFactionEddies(state, proposer_faction_id, target_faction_id, res.eddies_cost);
  RoutePoliticsEvents(state, res.events, out_events);
  return res;
}

DiplomacyActionResult WorldSimEngine::ProposeAlliance(
    WorldSimState& state,
    int32_t proposer_faction_id,
    int32_t target_faction_id,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  const auto pctx = BuildPoliticsContext(state);
  auto res = politics_.ProposeAlliance(
      state.politics, proposer_faction_id, target_faction_id, pctx, game_seconds);
  if (res.ok && res.accepted) {
    RoutePoliticsEvents(state, res.events, out_events);
  }
  return res;
}

LaunchOpResult WorldSimEngine::LaunchCovertOp(
    WorldSimState& state,
    const CovertOpRequest& req,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  const auto spctx = BuildEspionageContext(state);
  auto res = espionage_.LaunchCovertOp(state.espionage, req, spctx, game_seconds);
  if (!res.ok) {
    return res;
  }
  if (auto* ef = EconomyEngine::FindFaction(state.economy, req.sponsor_faction_id); ef != nullptr) {
    ef->intel = std::max(0.0, ef->intel - res.intel_cost);
    ef->eddies = std::max<int64_t>(0, ef->eddies - res.eddies_cost);
    ef->week_upkeep_paid += res.eddies_cost;
  }
  RouteEspionageEvents(state, res.events, out_events);
  return res;
}

bool WorldSimEngine::ResolveInWorldCovertOp(
    WorldSimState& state,
    int32_t op_id,
    bool succeeded,
    bool discovered,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  std::vector<EspionageEvent> spe;
  if (!espionage_.ResolveInWorldOp(state.espionage, op_id, succeeded, discovered, game_seconds, spe)) {
    return false;
  }
  RouteEspionageEvents(state, spe, out_events);
  return true;
}

PlaceOrderResult WorldSimEngine::PlaceMarketOrder(
    WorldSimState& state,
    int32_t trader_id,
    const std::string& symbol,
    OrderSide side,
    int32_t shares,
    int32_t game_seconds,
    WorldSimStepResult& out_events,
    int64_t player_wallet_eddies) const {
  const bool ineligible = !IsMarketTraderEligible(state, trader_id);
  int64_t avail_cash = 0;
  if (trader_id == kPlayerTraderId) {
    avail_cash = std::max<int64_t>(0, player_wallet_eddies);
  } else if (const auto* ef = EconomyEngine::FindFactionConst(state.economy, trader_id);
             ef != nullptr) {
    avail_cash = ef->eddies;
  }

  auto res = market_.PlaceOrder(
      state.market, trader_id, symbol, side, shares, avail_cash, ineligible, game_seconds);
  if (res.ok) {
    RouteMarketEvents(state, res.events, out_events, trader_id == kPlayerTraderId);
  }
  return res;
}

int64_t WorldSimEngine::DrainPlayerMarketSettlement(WorldSimState& state) const {
  const int64_t amount = state.market.player_pending_cash_settlement;
  state.market.player_pending_cash_settlement = 0;
  return amount;
}

ContractActionResult WorldSimEngine::AcceptContract(
    WorldSimState& state,
    int32_t contract_id,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  if (const auto* c_pre = FactionAiEngine::FindContractConst(state.ai, contract_id);
      c_pre != nullptr && c_pre->status == ContractStatus::Offered) {
    if (c_pre->sponsor_faction_id > 0 &&
        state.economy.player.faction_id != c_pre->sponsor_faction_id) {
      const int32_t standing =
          state.economy.player.GetFactionStanding(c_pre->sponsor_faction_id);
      if (standing <= kHostileStandingThreshold) {
        ContractActionResult blocked;
        blocked.contract_id = contract_id;
        blocked.error = FactionName(state, c_pre->sponsor_faction_id) +
                        " is Hostile (" + std::to_string(standing) +
                        ") and refuses to offer you contracts.";
        return blocked;
      }
    }
    if (c_pre->fixer_id > 0) {
      const int32_t until = state.economy.player.GetFixerLockoutUntil(c_pre->fixer_id);
      if (until > game_seconds) {
        const int32_t hrs =
            std::max(1, (until - game_seconds + kSecondsPerHour - 1) / kSecondsPerHour);
        ContractActionResult blocked;
        blocked.contract_id = contract_id;
        blocked.error = std::string(FixerDisplayNameById(c_pre->fixer_id)) +
                        " has locked you out for " + std::to_string(hrs) +
                        "h after abandoning a gig.";
        return blocked;
      }
    }
  }

  auto res = ai_.AcceptContract(state.ai, contract_id, game_seconds);
  if (!res.ok) {
    return res;
  }

  auto* c = FactionAiEngine::FindContract(state.ai, contract_id);
  if (c != nullptr) {
    // Bind faction covert contracts to a real in_world_player_contract CovertOpRecord. Fixer
    // gigs (sponsor 0) have no op: they resolve on the board alone.
    const auto op_kind = CovertOpForContractKind(c->kind);
    if (op_kind.has_value() && c->linked_op_id == 0 && c->sponsor_faction_id > 0) {
      CovertOpRequest req;
      req.kind = *op_kind;
      req.sponsor_faction_id = c->sponsor_faction_id;
      req.target_faction_id = c->target_faction_id;
      req.target_node_id = c->target_node_id;
      req.target_tech_category = c->target_tech_category;
      req.target_party = c->target_party;
      req.in_world_player_contract = true;
      const auto op_res = LaunchCovertOp(state, req, game_seconds, out_events);
      if (op_res.ok) {
        c->linked_op_id = op_res.op_id;
        FactionAiEngine::LinkCampaignOp(state.ai, c->campaign_id, op_res.op_id);
      }
    } else if (c->linked_op_id > 0) {
      espionage_.SetOpInWorldPlayerContract(state.espionage, c->linked_op_id, true);
    }

    if (c->linked_battle_id > 0) {
      military_.SetBattleInWorldOverride(state.military, c->linked_battle_id, true);
    }
  }

  RouteMissionEvents(state, res.events, out_events);
  return res;
}

ContractActionResult WorldSimEngine::CompleteContract(
    WorldSimState& state,
    int32_t contract_id,
    bool succeeded,
    bool discovered,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  // Capture contract fields before status flips.
  const auto* c_pre = FactionAiEngine::FindContractConst(state.ai, contract_id);
  if (c_pre == nullptr) {
    ContractActionResult bad;
    bad.error = "unknown contract_id";
    return bad;
  }
  const DynamicContract snap = *c_pre;

  auto res = ai_.CompleteContract(state.ai, contract_id, succeeded, game_seconds, discovered);
  if (!res.ok) {
    return res;
  }

  // Payout & faction performance score on success.
  if (succeeded) {
    state.economy.player.pending_wallet_payout += res.reward_eddies;
    if (auto* sf = EconomyEngine::FindFaction(state.economy, snap.sponsor_faction_id);
        sf != nullptr) {
      sf->eddies = std::max<int64_t>(0, sf->eddies - res.reward_eddies);
      sf->week_upkeep_paid += res.reward_eddies;
    }
    if (IsPlayerFaction(state, snap.sponsor_faction_id) &&
        snap.channel == ContractChannel::FactionOrder && res.performance_bonus > 0.0) {
      const double next_perf =
          std::clamp(state.economy.player.weekly_performance_score + res.performance_bonus,
                     0.0, 100.0);
      economy_.SetPlayerWeeklyPerformance(state.economy, next_perf);
    }
  }

  // Resolve underlying simulation system cleanly.
  const auto reputation_before = state.economy.player.faction_reputation;
  bool credited_covert_op = false;
  if (const auto* op = EspionageEngine::FindOpConst(state.espionage, snap.linked_op_id); op != nullptr) {
    const bool eligible = op->in_world_player_contract && op->sponsor_faction_id == snap.sponsor_faction_id;
    const bool already_succeeded = op->status == CovertOpStatus::Succeeded;
    const bool resolved = ResolveInWorldCovertOp(
        state, snap.linked_op_id, succeeded, discovered, game_seconds, out_events);
    credited_covert_op = eligible && (already_succeeded || resolved);
  }
  if (snap.linked_battle_id > 0) {
    military_.SetBattleInWorldOverride(state.military, snap.linked_battle_id, false);
    if (const auto* bat = MilitaryEngine::FindBattleConst(state.military, snap.linked_battle_id);
        bat != nullptr && bat->status == BattleStatus::Active) {
      const auto mctx = BuildMilitaryContext(state);
      const auto ectx = BuildEconomyContext(state);
      std::vector<MilitaryEvent> me;
      if (succeeded) {
        if (snap.kind == ContractKind::AssaultSupport) {
          military_.RecordInWorldBattleCasualties(
              state.military, snap.linked_battle_id, 0, bat->defender_troops, mctx, game_seconds, me);
        } else if (snap.kind == ContractKind::NodeDefense) {
          military_.RecordInWorldBattleCasualties(
              state.military, snap.linked_battle_id, bat->attacker_troops, 0, mctx, game_seconds, me);
        }
      }
      RouteMilitaryEvents(state, me, ectx, out_events);
    }
  }
  if (succeeded && !credited_covert_op &&
      state.economy.player.faction_reputation == reputation_before) {
    const bool battle_order = snap.kind == ContractKind::AssaultSupport || snap.kind == ContractKind::NodeDefense;
    AwardPlayerReputation(state, snap.sponsor_faction_id,
                          battle_order ? kBattleVictoryReputation : kContractReputation,
                          game_seconds, out_events);
  }
  if (succeeded && snap.kind == ContractKind::LoyaltyStabilize) {
    if (auto* en = EconomyEngine::FindNode(state.economy, snap.target_node_id); en != nullptr) {
      en->loyalty = std::clamp(en->loyalty + ai_.Tunables().loyalty_stabilize_restore, 0.0, 100.0);
    }
  } else if (succeeded && snap.kind == ContractKind::FixerInformantHit) {
    // The fixer's mark was the garrison's informant: the node is compromised like a covert hit.
    if (auto* en = EconomyEngine::FindNode(state.economy, snap.target_node_id); en != nullptr) {
      en->intel_compromised_hours =
          std::max(en->intel_compromised_hours, espionage_.Tunables().informant_compromised_hours);
    }
  } else if (succeeded && snap.kind == ContractKind::SupplyRun) {
    if (auto* en = EconomyEngine::FindNode(state.economy, snap.target_node_id); en != nullptr) {
      en->disruption_hours = 0;
    }
    if (auto* sf = EconomyEngine::FindFaction(state.economy, snap.sponsor_faction_id);
        sf != nullptr) {
      sf->materiel_stock[0][0] += 10;
    }
  } else if (succeeded && snap.kind == ContractKind::NcpdBounty) {
    // P-06: 72-hour site cooldown so the same hustle cannot be immediately re-farmed.
    if (snap.target_site_id > 0) {
      state.ai.site_cooldowns[snap.target_site_id] =
          game_seconds + ai_.Tunables().bounty_site_cooldown_hours * kSecondsPerHour;
    }
    // If V enlisted in NCPD after the bounty was posted, still credit FactionOrder performance.
    if (IsPlayerFaction(state, kNcpdFactionId) && snap.channel != ContractChannel::FactionOrder) {
      const double bonus = ai_.Tunables().faction_order_performance_bonus;
      const double next_perf =
          std::clamp(state.economy.player.weekly_performance_score + bonus, 0.0, 100.0);
      economy_.SetPlayerWeeklyPerformance(state.economy, next_perf);
      res.performance_bonus = bonus;
    }
    // Small internal standing penalty if V executes an NCPD warrant against their own gang.
    if (snap.target_faction_id > 0 && IsPlayerFaction(state, snap.target_faction_id)) {
      const int32_t floor = PlayerRankReputationFloor(state.economy.player.rank);
      state.economy.player.faction_reputation =
          std::max(floor, state.economy.player.faction_reputation - kOwnFactionBountyReputationPenalty);
    }
  }

  // Hybrid personal standing updates on successful contract completion (-100..+100 clamped).
  if (succeeded) {
    const auto* ndef = territory_.FindNodeDef(snap.target_node_id);
    const int32_t tier = std::clamp(
        ContractDifficulty(snap, ndef != nullptr ? ndef->size : NodeSize::Small), 1, 5);
    const size_t tidx = static_cast<size_t>(tier - 1);
    auto& player = state.economy.player;

    if (snap.kind == ContractKind::NcpdBounty) {
      const int32_t bt = static_cast<int32_t>(SanitizeBountyTier(snap.bounty_tier)); // 1..4
      const int32_t ncpd_gain = 6 + 2 * (bt - 1); // 6, 8, 10, 12
      AdjustStanding(player.faction_standing, kNcpdFactionId, ncpd_gain);
      if (snap.sponsor_bloc_id > 0) {
        const int32_t bloc_gain =
            IsPlayerFaction(state, kNcpdFactionId) ? (10 + bt) : 5;
        AdjustStanding(player.bloc_standing, snap.sponsor_bloc_id, bloc_gain);
      }
      if (snap.target_faction_id > 0 && snap.target_faction_id != kNcpdFactionId &&
          snap.target_faction_id != kScavFactionId) {
        const int32_t gang_blowback = 2 + bt; // 3, 4, 5, 6
        AdjustStanding(player.faction_standing, snap.target_faction_id, -gang_blowback);
      }
      // Civic law-and-order credentials build personal City Hall favor with the seated Mayor's party.
      const size_t mp = std::min<size_t>(
          2U, static_cast<size_t>(state.politics.city_hall.seated_party));
      player.personal_party_favor[mp] = std::clamp(player.personal_party_favor[mp] + 3.0, 0.0, 100.0);
    } else if (snap.sponsor_faction_id > 0) {
      static constexpr std::array<int32_t, 5> kSponsorStandingGain = {8, 10, 12, 14, 15};
      static constexpr std::array<int32_t, 5> kInFactionBlocGain = {10, 11, 12, 14, 15};
      static constexpr std::array<int32_t, 5> kTargetBlowback = {5, 6, 7, 9, 10};

      AdjustStanding(player.faction_standing, snap.sponsor_faction_id, kSponsorStandingGain[tidx]);
      if (const auto* spf = PoliticsEngine::FindFactionConst(state.politics, snap.sponsor_faction_id);
          spf != nullptr && spf->archetype == FactionArchetype::Corporation) {
        const size_t mp = std::min<size_t>(
            2U, static_cast<size_t>(state.politics.city_hall.seated_party));
        const double ch_gain = (discovered && IsCovertContractKind(snap.kind)) ? 1.5 : 3.0;
        player.personal_party_favor[mp] = std::clamp(player.personal_party_favor[mp] + ch_gain, 0.0, 100.0);
      }
      if (snap.sponsor_bloc_id > 0) {
        const int32_t bloc_gain = IsPlayerFaction(state, snap.sponsor_faction_id)
                                      ? kInFactionBlocGain[tidx]
                                      : 5;
        AdjustStanding(player.bloc_standing, snap.sponsor_bloc_id, bloc_gain);
      }
      if (snap.target_faction_id > 0 && snap.target_faction_id != snap.sponsor_faction_id &&
          snap.target_faction_id != kScavFactionId) {
        int32_t blowback = kTargetBlowback[tidx];
        if (!discovered && IsCovertContractKind(snap.kind)) {
          blowback = std::max(1, blowback / 2);
        }
        AdjustStanding(player.faction_standing, snap.target_faction_id, -blowback);
      }
    } else if (snap.fixer_id > 0) {
      static constexpr std::array<int32_t, 5> kFixerStandingGain = {8, 9, 10, 11, 12};
      AdjustStanding(player.fixer_standing, snap.fixer_id, kFixerStandingGain[tidx]);
    }
  }

  RouteMissionEvents(state, res.events, out_events);
  return res;
}

AbandonContractResult WorldSimEngine::AbandonContract(
    WorldSimState& state,
    int32_t contract_id,
    int32_t game_seconds,
    WorldSimStepResult* out_events) const {
  AbandonContractResult res;
  res.contract_id = contract_id;

  auto* c = FactionAiEngine::FindContract(state.ai, contract_id);
  if (c == nullptr) {
    res.error = "Unknown contract.";
    return res;
  }
  if (c->status != ContractStatus::Accepted) {
    res.error = "Contract is not currently accepted.";
    return res;
  }

  const DynamicContract snap = *c;
  c->status = ContractStatus::Cancelled;

  // Release any linked op/battle cleanly back to off-screen simulation so nothing deadlocks.
  res.events.push_back(MissionEvent{
      MissionEventType::ContractCancelled,
      game_seconds,
      snap.contract_id,
      snap.linked_op_id,
      snap.linked_battle_id,
      snap.sponsor_faction_id,
  });
  WorldSimStepResult local_events;
  RouteMissionEvents(state, res.events, out_events != nullptr ? *out_events : local_events);

  const auto* ndef = territory_.FindNodeDef(snap.target_node_id);
  const int32_t tier = std::clamp(
      ContractDifficulty(snap, ndef != nullptr ? ndef->size : NodeSize::Small), 1, 5);
  const size_t tidx = static_cast<size_t>(tier - 1);
  auto& player = state.economy.player;

  auto cancel_blocked_offers = [&](int32_t blocked_faction_id, int32_t blocked_fixer_id) {
    for (auto& other : state.ai.contracts) {
      if (other.status != ContractStatus::Offered) {
        continue;
      }
      const bool faction_blocked =
          blocked_faction_id > 0 && other.sponsor_faction_id == blocked_faction_id &&
          player.faction_id != blocked_faction_id;
      const bool fixer_blocked = blocked_fixer_id > 0 && other.fixer_id == blocked_fixer_id;
      if (faction_blocked || fixer_blocked) {
        other.status = ContractStatus::Cancelled;
      }
    }
  };

  if (snap.kind == ContractKind::NcpdBounty) {
    res.faction_standing_delta = AdjustStanding(player.faction_standing, kNcpdFactionId, -10);
    const int32_t after = player.GetFactionStanding(kNcpdFactionId);
    std::string summary = "Contract abandoned. " + FactionName(state, kNcpdFactionId) +
                          " standing " + FormatSignedDelta(res.faction_standing_delta) + " (" +
                          PersonalStandingTierName(after) + " " + std::to_string(after) + ")";
    if (IsPlayerFaction(state, kNcpdFactionId)) {
      const int32_t floor = PlayerRankReputationFloor(player.rank);
      const int32_t next_rep = std::max(floor, player.faction_reputation - 5);
      res.rank_reputation_delta = next_rep - player.faction_reputation;
      player.faction_reputation = next_rep;
      summary += ", rank rep " + FormatSignedDelta(res.rank_reputation_delta);
      if (snap.sponsor_bloc_id > 0) {
        res.bloc_standing_delta = AdjustStanding(player.bloc_standing, snap.sponsor_bloc_id, -15);
        summary += ", " + BlocName(state, snap.sponsor_bloc_id) + " standing " +
                   FormatSignedDelta(res.bloc_standing_delta);
      }
    } else if (after <= kHostileStandingThreshold) {
      cancel_blocked_offers(kNcpdFactionId, 0);
    }
    res.message = summary + ".";
  } else if (snap.fixer_id > 0) {
    res.fixer_standing_delta = AdjustStanding(player.fixer_standing, snap.fixer_id, -10);
    const int32_t until = game_seconds + kFixerAbandonLockoutHours * kSecondsPerHour;
    auto& lockout = player.fixer_lockout_until_seconds[snap.fixer_id];
    lockout = std::max(lockout, until);
    res.fixer_lockout_until_seconds = lockout;
    cancel_blocked_offers(0, snap.fixer_id);

    const int32_t after = player.GetFixerStanding(snap.fixer_id);
    res.message = std::string("Contract abandoned. ") + FixerDisplayNameById(snap.fixer_id) +
                  " standing " + FormatSignedDelta(res.fixer_standing_delta) + " (" +
                  PersonalStandingTierName(after) + " " + std::to_string(after) + "), locked out " +
                  std::to_string(kFixerAbandonLockoutHours) + "h.";
  } else if (snap.sponsor_faction_id > 0 && IsPlayerFaction(state, snap.sponsor_faction_id)) {
    static constexpr std::array<int32_t, 5> kInFactionRepPenalty = {5, 6, 7, 9, 10};
    static constexpr std::array<int32_t, 5> kInFactionBlocPenalty = {15, 17, 20, 22, 25};

    const int32_t floor = PlayerRankReputationFloor(player.rank);
    const int32_t next_rep =
        std::max(floor, player.faction_reputation - kInFactionRepPenalty[tidx]);
    res.rank_reputation_delta = next_rep - player.faction_reputation;
    player.faction_reputation = next_rep;

    const double prev_perf = player.weekly_performance_score;
    const double next_perf = std::max(0.0, prev_perf - 12.0);
    res.performance_delta = next_perf - prev_perf;
    economy_.SetPlayerWeeklyPerformance(state.economy, next_perf);

    std::string summary = "Contract abandoned. Rank rep " +
                          FormatSignedDelta(res.rank_reputation_delta) + ", performance " +
                          FormatSignedDelta(static_cast<int32_t>(std::lround(res.performance_delta)));
    if (snap.sponsor_bloc_id > 0) {
      res.bloc_standing_delta =
          AdjustStanding(player.bloc_standing, snap.sponsor_bloc_id, -kInFactionBlocPenalty[tidx]);
      summary += ", " + BlocName(state, snap.sponsor_bloc_id) + " standing " +
                 FormatSignedDelta(res.bloc_standing_delta);
      if (tier >= 3) {
        if (auto* bloc = PoliticsEngine::FindBloc(state.politics, snap.sponsor_bloc_id);
            bloc != nullptr) {
          const double prev_sat = bloc->satisfaction;
          bloc->satisfaction = std::clamp(prev_sat - 4.0, 0.0, 100.0);
          res.bloc_satisfaction_delta = bloc->satisfaction - prev_sat;
          summary += ", bloc satisfaction " +
                     FormatSignedDelta(static_cast<int32_t>(std::lround(res.bloc_satisfaction_delta)));
        }
      }
    }
    res.message = summary + ".";
  } else if (snap.sponsor_faction_id > 0) {
    static constexpr std::array<int32_t, 5> kFreelanceFactionPenalty = {10, 12, 15, 18, 20};
    res.faction_standing_delta = AdjustStanding(
        player.faction_standing, snap.sponsor_faction_id, -kFreelanceFactionPenalty[tidx]);
    const int32_t after = player.GetFactionStanding(snap.sponsor_faction_id);
    std::string summary = "Contract abandoned. " + FactionName(state, snap.sponsor_faction_id) +
                          " standing " + FormatSignedDelta(res.faction_standing_delta) + " (" +
                          PersonalStandingTierName(after) + " " + std::to_string(after) + ")";
    if (snap.sponsor_bloc_id > 0) {
      res.bloc_standing_delta = AdjustStanding(player.bloc_standing, snap.sponsor_bloc_id, -5);
      summary += ", " + BlocName(state, snap.sponsor_bloc_id) + " standing " +
                 FormatSignedDelta(res.bloc_standing_delta);
    }
    if (after <= kHostileStandingThreshold) {
      cancel_blocked_offers(snap.sponsor_faction_id, 0);
    }
    res.message = summary + ".";
  } else {
    res.message = "Contract abandoned.";
  }

  res.ok = true;
  return res;
}

int32_t WorldSimEngine::RecordHustleAttrition(
    WorldSimState& state,
    int32_t faction_id,
    int32_t kills,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  if (faction_id <= 0 || kills <= 0) {
    return 0;
  }
  const auto mctx = BuildMilitaryContext(state);
  const auto ectx = BuildEconomyContext(state);
  std::vector<MilitaryEvent> me;
  const int32_t drained = military_.RecordHustleEncounterAttrition(
      state.military, faction_id, /*bloc_id=*/0, kills, mctx, game_seconds, me);
  RouteMilitaryEvents(state, me, ectx, out_events);
  SyncActiveManpowerToEconomy(state, BuildMilitaryContext(state));
  return drained;
}

SpecialTechActionResult WorldSimEngine::AssignPlayerSpecialTechTrack(
    WorldSimState& state,
    int32_t faction_id,
    std::string_view track_code) const {
  return economy_.AssignPlayerSpecialTechTrack(state.economy, faction_id, track_code);
}

bool WorldSimEngine::SetResearchFocusSpecial(
    WorldSimState& state,
    int32_t faction_id,
    bool focus_special) const {
  return economy_.SetResearchFocusSpecial(state.economy, faction_id, focus_special);
}

SpecialTechActionResult WorldSimEngine::FundNextSpecialTechTier(
    WorldSimState& state,
    int32_t faction_id,
    int32_t game_seconds,
    WorldSimStepResult& out_events) const {
  std::vector<EconomyEvent> ee;
  const auto res = economy_.FundNextSpecialTechTier(state.economy, faction_id, game_seconds, ee);
  if (res.ok) {
    RouteEconomyEvents(state, ee, out_events);
  }
  return res;
}

} // namespace neon::sim
