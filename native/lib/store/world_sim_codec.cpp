#include "world_sim_codec.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>

namespace neon::store {

namespace {

uint32_t ComputeCrc32(const uint8_t* data, size_t len) {
  uint32_t crc = 0xFFFFFFFFU;
  for (size_t i = 0; i < len; ++i) {
    crc ^= static_cast<uint32_t>(data[i]);
    for (int bit = 0; bit < 8; ++bit) {
      const uint32_t mask = -(crc & 1U);
      crc = (crc >> 1U) ^ (0xEDB88320U & mask);
    }
  }
  return ~crc;
}

class Writer {
 public:
  void U8(uint8_t v) { buf_.push_back(v); }
  void Bool(bool v) { U8(v ? 1U : 0U); }
  void U16(uint16_t v) {
    buf_.push_back(static_cast<uint8_t>(v & 0xFFU));
    buf_.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
  }
  void U32(uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      buf_.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFU));
    }
  }
  void U64(uint64_t v) {
    for (int i = 0; i < 8; ++i) {
      buf_.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFU));
    }
  }
  void I32(int32_t v) { U32(static_cast<uint32_t>(v)); }
  void I64(int64_t v) { U64(static_cast<uint64_t>(v)); }
  void F64(double v) {
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    U64(bits);
  }
  void Str(const std::string& s) {
    const uint32_t n = static_cast<uint32_t>(std::min<size_t>(s.size(), 65535));
    U16(static_cast<uint16_t>(n));
    buf_.insert(buf_.end(), s.begin(), s.begin() + static_cast<std::ptrdiff_t>(n));
  }
  void AppendCrc() {
    const uint32_t crc = ComputeCrc32(buf_.data(), buf_.size());
    U32(crc);
  }
  std::vector<uint8_t> Take() { return std::move(buf_); }

 private:
  std::vector<uint8_t> buf_;
};

class Reader {
 public:
  Reader(const uint8_t* data, size_t len) : data_(data), len_(len) {}

  bool U8(uint8_t& out) {
    if (pos_ + 1 > len_) return false;
    out = data_[pos_++];
    return true;
  }
  bool Bool(bool& out) {
    uint8_t v = 0;
    if (!U8(v)) return false;
    out = (v != 0);
    return true;
  }
  bool U16(uint16_t& out) {
    if (pos_ + 2 > len_) return false;
    out = static_cast<uint16_t>(data_[pos_]) | (static_cast<uint16_t>(data_[pos_ + 1]) << 8U);
    pos_ += 2;
    return true;
  }
  bool U32(uint32_t& out) {
    if (pos_ + 4 > len_) return false;
    out = 0;
    for (int i = 0; i < 4; ++i) {
      out |= static_cast<uint32_t>(data_[pos_ + i]) << (i * 8);
    }
    pos_ += 4;
    return true;
  }
  bool U64(uint64_t& out) {
    if (pos_ + 8 > len_) return false;
    out = 0;
    for (int i = 0; i < 8; ++i) {
      out |= static_cast<uint64_t>(data_[pos_ + i]) << (i * 8);
    }
    pos_ += 8;
    return true;
  }
  bool I32(int32_t& out) {
    uint32_t u = 0;
    if (!U32(u)) return false;
    out = static_cast<int32_t>(u);
    return true;
  }
  bool I64(int64_t& out) {
    uint64_t u = 0;
    if (!U64(u)) return false;
    out = static_cast<int64_t>(u);
    return true;
  }
  bool F64(double& out) {
    uint64_t bits = 0;
    if (!U64(bits)) return false;
    std::memcpy(&out, &bits, sizeof(out));
    return true;
  }
  bool Str(std::string& out) {
    uint16_t n = 0;
    if (!U16(n) || pos_ + n > len_) return false;
    out.assign(reinterpret_cast<const char*>(data_ + pos_), n);
    pos_ += n;
    return true;
  }
  // An element count: every serialized element takes at least one byte, so a
  // count larger than the bytes left is corrupt. Rejecting it here stops a bad
  // or mismatched blob from resizing a vector to billions of entries (a
  // hand-built v5 test save once read a count of 1.97e9 and the decoder
  // took 25 GB of RAM and 32 GB of swap before the OOM killer stopped it).
  bool Count(uint32_t& out) {
    if (!U32(out)) return false;
    return out <= len_ - pos_;
  }
  bool Eof() const { return pos_ == len_; }

 private:
  const uint8_t* data_;
  size_t len_;
  size_t pos_ = 0;
};

void WriteClock(Writer& w, const sim::HierarchicalClock& c) {
  w.I32(c.last_processed_seconds);
  w.I32(c.hour_index);
  w.I32(c.city_hall_day_index);
  w.I32(c.day_index);
  w.I32(c.week_index);
}

bool ReadClock(Reader& r, sim::HierarchicalClock& c) {
  return r.I32(c.last_processed_seconds) && r.I32(c.hour_index) &&
         r.I32(c.city_hall_day_index) && r.I32(c.day_index) && r.I32(c.week_index);
}

template <typename MapT, typename WriteValFn>
void WriteSortedI32Map(Writer& w, const MapT& m, WriteValFn&& write_val) {
  std::vector<int32_t> keys;
  keys.reserve(m.size());
  for (const auto& [k, _] : m) keys.push_back(k);
  std::sort(keys.begin(), keys.end());
  w.U32(static_cast<uint32_t>(keys.size()));
  for (int32_t k : keys) {
    w.I32(k);
    write_val(m.at(k));
  }
}

template <typename MapT, typename WriteValFn>
void WriteSortedStrMap(Writer& w, const MapT& m, WriteValFn&& write_val) {
  std::vector<std::string> keys;
  keys.reserve(m.size());
  for (const auto& [k, _] : m) keys.push_back(k);
  std::sort(keys.begin(), keys.end());
  w.U32(static_cast<uint32_t>(keys.size()));
  for (const auto& k : keys) {
    w.Str(k);
    write_val(m.at(k));
  }
}

} // namespace

std::vector<uint8_t> EncodeWorldSimSnapshot(const sim::WorldSimState& state, uint16_t format_version) {
  if (format_version < kWorldSimOldestWritableFormatVersion ||
      format_version > kWorldSimPayloadFormatVersion) {
    return {};
  }
  const uint16_t ver = format_version;
  Writer w;
  w.U16(kWorldSimPayloadMagic);
  w.U16(ver);

  // 1. Clock & top-level flags/counters.
  WriteClock(w, state.clock);
  w.Bool(state.autonomous_ai_enabled);
  w.I32(state.weekly_city_casualties);
  w.I32(state.weekly_espionage_events);

  // 2. EconomyState.
  WriteClock(w, state.economy.clock);
  w.I32(state.economy.next_deal_id);
  w.I32(state.economy.player.faction_id);
  w.U8(static_cast<uint8_t>(state.economy.player.rank));
  w.F64(state.economy.player.weekly_performance_score);
  w.I64(state.economy.player.last_salary_paid);
  w.I64(state.economy.player.pending_wallet_payout);
  w.I32(state.economy.player.joined_game_seconds);

  w.U32(static_cast<uint32_t>(state.economy.factions.size()));
  for (const auto& f : state.economy.factions) {
    w.I32(f.faction_id);
    w.I64(f.eddies);
    w.F64(f.influence);
    w.F64(f.intel);
    w.F64(f.research);
    w.I32(f.active_manpower);
    w.F64(f.accrued_weekly_manpower_upkeep);
    w.I64(f.last_daily_income);
    w.I64(f.last_daily_upkeep);
    w.I64(f.week_gross_income);
    w.I64(f.week_upkeep_paid);
    w.I64(f.week_trade_net);
    w.I64(f.week_subsidy_paid);
    w.I32(f.week_deficit_events);
    w.F64(f.last_deficit_severity);
    w.I32(f.consecutive_deficit_days);
    w.Bool(f.has_supply_chokepoint);
    for (size_t i = 0; i < sim::kTechCategoryCount; ++i) {
      w.I32(f.tech_tier[i]);
      w.F64(f.research_progress[i]);
      w.I32(f.fielded_tier[i]);
    }
    w.U8(static_cast<uint8_t>(f.research_focus));
    w.Bool(f.special_tech_unlocked);
    w.Str(f.special_track_code);
    w.I32(f.special_tech_tier);
    w.I32(f.special_funded_tier);
    w.F64(f.special_research_progress);
    w.Bool(f.research_focus_special);
    for (size_t i = 0; i < sim::kTechCategoryCount; ++i) {
      for (size_t t = 0; t < sim::kMaterielTierCount; ++t) {
        w.I32(f.materiel_stock[i][t]);
        w.I32(f.materiel_reserved[i][t]);
      }
    }
    w.Bool(f.has_branch_budget);
    w.I64(f.current_weekly_subsidy);
    w.F64(f.branch_performance_score);
    w.I32(f.week_nodes_gained);
    w.I32(f.week_nodes_lost);
    w.I32(f.week_convoy_losses);
    w.U32(static_cast<uint32_t>(f.weekly_ledger.size()));
    for (const auto& e : f.weekly_ledger) {
      w.I32(e.week_index);
      w.I64(e.gross_income);
      w.I64(e.upkeep_paid);
      w.I64(e.trade_net);
      w.I64(e.subsidy_paid);
      w.I32(e.deficit_events);
      w.I64(e.end_eddies);
    }
  }

  w.U32(static_cast<uint32_t>(state.economy.nodes.size()));
  for (const auto& n : state.economy.nodes) {
    w.I32(n.node_id);
    w.I32(n.controller_faction_id);
    w.I32(n.title_faction_id);
    w.F64(n.garrison_strength);
    w.I32(n.netrunner_count);
    w.F64(n.loyalty);
    w.I64(n.loyalty_spending_eddies);
    w.I32(n.disruption_hours);
    w.U8(static_cast<uint8_t>(n.supply_status));
    w.I32(n.last_pushing_faction_id);
    // v6 (faction AI campaigns): compromised-informant window.
    if (ver >= 6U) w.I32(n.intel_compromised_hours);
  }

  w.U32(static_cast<uint32_t>(state.economy.deals.size()));
  for (const auto& d : state.economy.deals) {
    w.I32(d.deal_id);
    w.I32(d.seller_faction_id);
    w.I32(d.buyer_faction_id);
    w.U8(static_cast<uint8_t>(d.good_kind));
    w.U8(static_cast<uint8_t>(d.good_category));
    w.I32(d.good_tier);
    w.I32(d.good_ref_id);
    w.I32(d.quantity);
    w.I64(d.price_per_settlement);
    w.U8(static_cast<uint8_t>(d.cadence));
    w.I32(d.weeks_remaining);
    w.I32(d.missed_payments);
    w.U8(static_cast<uint8_t>(d.state));
    w.I32(d.created_day);
  }

  // 3. TerritoryState.
  w.U32(static_cast<uint32_t>(state.territory.nodes.size()));
  for (const auto& n : state.territory.nodes) {
    w.I32(n.node_id);
    w.I32(n.controller_faction_id);
    w.I32(n.title_faction_id);
    w.I32(n.bloc_id);
    w.F64(n.strength);
    w.F64(n.heat);
    w.I32(n.contested_by_faction_id);
    w.I32(n.revolt_hours_remaining);
    w.I32(n.last_flip_seconds);
    w.F64(n.human_strength_adjustment);
  }
  WriteSortedI32Map(w, state.territory.last_sub_district_holders, [&](int32_t v) { w.I32(v); });
  WriteSortedI32Map(w, state.territory.week_start_node_counts, [&](int32_t v) { w.I32(v); });

  // 4. PoliticsState.
  w.U64(state.politics.rng_seed);
  w.U64(state.politics.rng_counter);
  w.I32(state.politics.current_day_index);
  w.I32(state.politics.next_war_id);

  w.U32(static_cast<uint32_t>(state.politics.factions.size()));
  for (const auto& f : state.politics.factions) {
    w.I32(f.faction_id);
    w.U8(static_cast<uint8_t>(f.kind));
    w.U8(static_cast<uint8_t>(f.archetype));
    w.Str(f.original_display_name);
    w.Str(f.display_name);
    w.Bool(f.player_founded);
    w.U8(static_cast<uint8_t>(f.government));
    w.U8(static_cast<uint8_t>(f.leadership_state));
    w.I32(f.leader_person_id);
    w.I32(f.leading_bloc_id);
    w.F64(f.political_influence);
    w.Bool(f.civil_war_active);
    w.Str(f.dissenter_display_name);
    w.I32(f.civil_war_start_seconds);
    w.I32(f.civil_war_hours_elapsed);
    w.Bool(f.homeland_resolve_active);
    w.I32(f.assassination_penalty_days_remaining);
    w.F64(f.coalition_heat);
    WriteSortedStrMap(w, f.active_policies, [&](const std::string& v) { w.Str(v); });
    WriteSortedStrMap(w, f.policy_adopted_day, [&](int32_t v) { w.I32(v); });
    for (double fav : f.party_favor) w.F64(fav);
    if (ver >= 8U) {
      w.Str(f.visual_style_key);
      w.U32(f.custom_color_rgba);
      w.Str(f.emblem_key);
      w.Str(f.doctrine_key);
      w.I32(f.founding_grace_until_seconds);
      w.I32(f.sub_bloc_milestones_unlocked);
    }
  }

  w.U32(static_cast<uint32_t>(state.politics.blocs.size()));
  for (const auto& b : state.politics.blocs) {
    w.I32(b.bloc_id);
    w.I32(b.faction_id);
    w.Str(b.display_name);
    w.I32(b.leader_person_id);
    w.F64(b.demand);
    w.F64(b.severity);
    w.F64(b.base_daily_influence);
    w.F64(b.satisfaction);
    w.U8(static_cast<uint8_t>(b.escalation));
    w.U8(static_cast<uint8_t>(b.civil_war_side));
    w.U32(static_cast<uint32_t>(b.traits.size()));
    for (const auto& tr : b.traits) w.Str(tr);
    WriteSortedStrMap(w, b.policy_preferences, [&](int32_t v) { w.I32(v); });
  }

  w.U32(static_cast<uint32_t>(state.politics.relations.size()));
  for (const auto& rel : state.politics.relations) {
    w.I32(rel.faction_a);
    w.I32(rel.faction_b);
    w.U8(static_cast<uint8_t>(rel.level));
    w.Bool(rel.rivalry);
    w.F64(rel.drift_pressure);
  }

  w.U32(static_cast<uint32_t>(state.politics.pacts.size()));
  for (const auto& p : state.politics.pacts) {
    w.I32(p.faction_a);
    w.I32(p.faction_b);
    w.U8(static_cast<uint8_t>(p.origin));
    w.I32(p.start_day);
    w.I32(p.end_day);
    w.Bool(p.active);
  }

  w.U32(static_cast<uint32_t>(state.politics.wars.size()));
  for (const auto& war : state.politics.wars) {
    w.I32(war.war_id);
    w.I32(war.attacker_faction_id);
    w.I32(war.defender_faction_id);
    w.I32(war.start_day);
    w.I32(war.end_day);
    w.Bool(war.active);
    w.Bool(war.is_opportunistic_vulture);
    w.U32(static_cast<uint32_t>(war.war_goals.size()));
    for (const auto& g : war.war_goals) {
      w.I32(g.node_id);
      w.I32(g.claimant_faction_id);
    }
    w.U32(static_cast<uint32_t>(war.attacker_allies.size()));
    for (int32_t a : war.attacker_allies) w.I32(a);
    w.U32(static_cast<uint32_t>(war.defender_allies.size()));
    for (int32_t d : war.defender_allies) w.I32(d);
  }

  w.U32(static_cast<uint32_t>(state.politics.claims.size()));
  for (const auto& cl : state.politics.claims) {
    w.I32(cl.faction_id);
    w.I32(cl.node_id);
    w.U8(static_cast<uint8_t>(cl.status));
    w.F64(cl.progress_days);
    w.F64(cl.required_days);
    w.I32(cl.next_retry_after_seconds);
  }

  {
    const auto& ch = state.politics.city_hall;
    w.Bool(ch.mayor_vacant);
    w.U8(static_cast<uint8_t>(ch.seated_party));
    for (const auto& s : ch.party_candidates) w.Str(s);
    for (double v : ch.civic_baseline) w.F64(v);
    for (double v : ch.campaign_backing) w.F64(v);
    for (double v : ch.scandal_penalty) w.F64(v);
    WriteSortedI32Map(w, ch.election_endorsers,
                      [&](sim::CityParty p) { w.U8(static_cast<uint8_t>(p)); });
    w.I32(ch.days_until_next_election);
    w.Bool(ch.is_special_election);
    w.I32(ch.elections_held);
    // v6: canonical political roster links, 4-lever backing state, and active City Policies.
    if (ver >= 6U) {
      w.I32(ch.mayor_person_id);
      w.Str(ch.mayor_display_name);
      w.I32(ch.deputy_mayor_person_id);
      w.Str(ch.deputy_mayor_display_name);
      for (int32_t pid : ch.party_candidate_person_ids) w.I32(pid);
      for (double v : ch.district_mobilization) w.F64(v);
      WriteSortedI32Map(w, ch.backer_contributions, [&](double v) { w.F64(v); });
      WriteSortedI32Map(w, ch.backer_party,
                        [&](sim::CityParty p) { w.U8(static_cast<uint8_t>(p)); });
      WriteSortedI32Map(w, ch.faction_donation_count, [&](int32_t v) { w.I32(v); });
      WriteSortedI32Map(w, ch.mobilized_sub_districts, [&](int32_t v) { w.I32(v); });
      w.U32(static_cast<uint32_t>(ch.mayor_top_backers.size()));
      for (int32_t fid : ch.mayor_top_backers) w.I32(fid);
      w.U32(static_cast<uint32_t>(ch.active_city_policies.size()));
      for (const auto& ap : ch.active_city_policies) {
        w.Str(ap.policy_code);
        w.U8(static_cast<uint8_t>(ap.category));
        w.I32(ap.sponsor_faction_id);
        w.I32(ap.enacted_day);
        w.I32(ap.expires_day);
      }
    }
  }

  // 5. MilitaryState.
  w.I32(state.military.next_battle_id);
  w.U32(static_cast<uint32_t>(state.military.blocs.size()));
  for (const auto& b : state.military.blocs) {
    w.I32(b.bloc_id);
    w.I32(b.faction_id);
    w.I32(b.reserve_manpower);
    w.F64(b.regen_accumulator);
    w.Bool(b.is_maxtac_elite);
  }
  w.U32(static_cast<uint32_t>(state.military.battles.size()));
  for (const auto& b : state.military.battles) {
    w.I32(b.battle_id);
    w.I32(b.target_node_id);
    w.I32(b.attacker_faction_id);
    w.I32(b.defender_faction_id);
    w.I32(b.attacker_bloc_id);
    w.I32(b.defender_bloc_id);
    w.I32(b.attacker_troops);
    w.I32(b.defender_troops);
    w.I32(b.attacker_initial_troops);
    w.I32(b.defender_initial_troops);
    w.I32(b.attacker_human_losses);
    w.I32(b.defender_human_losses);
    w.I32(b.attacker_robotics_losses);
    w.I32(b.defender_robotics_losses);
    w.U8(static_cast<uint8_t>(b.target_size));
    w.Bool(b.is_hq_or_very_large);
    w.Bool(b.defender_has_title);
    w.Bool(b.in_world_override);
    w.Bool(b.player_ordered);
    w.I32(b.hours_elapsed);
    w.I32(b.qrf_waves_called);
    w.U8(static_cast<uint8_t>(b.status));
    // v6 (faction AI campaigns): espionage-to-combat modifiers fixed at launch.
    if (ver >= 6U) {
      w.F64(b.attacker_intel_bonus);
      w.F64(b.defender_cover_penalty);
      w.Bool(b.defender_qrf_suppressed);
    }
  }

  // 6. EspionageState.
  w.U64(state.espionage.rng_seed);
  w.U64(state.espionage.rng_counter);
  w.I32(state.espionage.next_wiretap_id);
  w.I32(state.espionage.next_op_id);
  w.U32(static_cast<uint32_t>(state.espionage.networks.size()));
  for (const auto& n : state.espionage.networks) {
    w.I32(n.owner_faction_id);
    w.I32(n.target_faction_id);
    w.F64(n.penetration);
    w.I32(n.alert_hours_remaining);
  }
  w.U32(static_cast<uint32_t>(state.espionage.wiretaps.size()));
  for (const auto& wt : state.espionage.wiretaps) {
    w.I32(wt.wiretap_id);
    w.I32(wt.owner_faction_id);
    w.I32(wt.target_faction_id);
    w.I32(wt.node_id);
    w.Bool(wt.active);
    w.Bool(wt.detected_by_target);
  }
  w.U32(static_cast<uint32_t>(state.espionage.ops.size()));
  for (const auto& op : state.espionage.ops) {
    w.I32(op.op_id);
    w.U8(static_cast<uint8_t>(op.kind));
    w.I32(op.sponsor_faction_id);
    w.I32(op.target_faction_id);
    w.I32(op.target_node_id);
    w.I32(op.target_bloc_id);
    w.U8(static_cast<uint8_t>(op.target_tech_category));
    w.U8(static_cast<uint8_t>(op.target_party));
    w.U8(static_cast<uint8_t>(op.contractor_tier));
    w.Bool(op.in_world_player_contract);
    w.I32(op.hours_remaining);
    w.U8(static_cast<uint8_t>(op.status));
    w.Bool(op.discovered);
  }

  // 7. MarketState.
  w.U64(state.market.rng_seed);
  w.U64(state.market.rng_counter);
  w.I32(state.market.next_order_id);
  w.I32(state.market.next_news_id);
  w.U32(static_cast<uint32_t>(state.market.tickers.size()));
  for (const auto& t : state.market.tickers) {
    w.Str(t.symbol);
    w.Str(t.display_name);
    w.I32(t.linked_faction_id);
    w.U8(static_cast<uint8_t>(t.kind));
    w.F64(t.price);
    w.F64(t.open_price);
    w.F64(t.prev_close);
    w.F64(t.fundamental_value);
    w.F64(t.momentum);
    w.I32(t.pending_overnight_shock_bp);
    w.F64(t.volatility);
    w.F64(t.weekly_dividend_yield);
    w.U32(static_cast<uint32_t>(t.close_history.size()));
    for (double ch : t.close_history) w.F64(ch);
  }
  w.U32(static_cast<uint32_t>(state.market.positions.size()));
  for (const auto& p : state.market.positions) {
    w.I32(p.trader_id);
    w.Str(p.symbol);
    w.I32(p.shares);
    w.F64(p.avg_entry_price);
    w.I64(p.posted_collateral);
  }
  w.U32(static_cast<uint32_t>(state.market.queued_orders.size()));
  for (const auto& q : state.market.queued_orders) {
    w.I32(q.order_id);
    w.I32(q.trader_id);
    w.Str(q.symbol);
    w.U8(static_cast<uint8_t>(q.side));
    w.I32(q.shares);
    w.I32(q.queued_seconds);
    w.I64(q.escrowed_cash);
  }
  w.I64(state.market.player_pending_cash_settlement);
  w.U32(static_cast<uint32_t>(state.market.news_feed.size()));
  for (const auto& n : state.market.news_feed) {
    w.I32(n.news_id);
    w.I32(n.game_seconds);
    w.U8(static_cast<uint8_t>(n.category));
    w.Str(n.linked_symbol);
    w.I32(n.linked_faction_id);
    w.Str(n.headline);
    w.Str(n.summary);
    w.I32(n.shock_bp);
  }

  // 8. FactionAiState.
  w.U64(state.ai.rng_seed);
  w.U64(state.ai.rng_counter);
  w.I32(state.ai.next_contract_id);
  w.U32(static_cast<uint32_t>(state.ai.postures.size()));
  for (const auto& p : state.ai.postures) {
    w.I32(p.faction_id);
    w.U8(static_cast<uint8_t>(p.posture));
    w.I32(p.planned_target_node_id);
    w.I32(p.planned_target_faction_id);
  }
  w.U32(static_cast<uint32_t>(state.ai.contracts.size()));
  for (const auto& c : state.ai.contracts) {
    w.I32(c.contract_id);
    w.U8(static_cast<uint8_t>(c.channel));
    w.U8(static_cast<uint8_t>(c.kind));
    w.U8(static_cast<uint8_t>(c.status));
    w.I32(c.sponsor_faction_id);
    w.I32(c.target_faction_id);
    w.I32(c.target_node_id);
    w.I32(c.linked_battle_id);
    w.I32(c.linked_op_id);
    w.U8(static_cast<uint8_t>(c.target_tech_category));
    w.U8(static_cast<uint8_t>(c.target_party));
    w.I64(c.reward_eddies);
    w.F64(c.performance_bonus);
    w.I32(c.offered_at_seconds);
    w.I32(c.accepted_at_seconds);
    w.I32(c.expires_at_seconds);
    w.Str(c.title);
    w.Str(c.briefing);
    if (ver >= 6U) {
      // v6 (P-06): NCPD Criminal Bounty contract fields.
      w.I32(c.target_site_id);
      w.U8(c.bounty_tier);
      w.Str(c.bounty_target_name);
      w.I64(c.bounty_clear_bonus);
      w.I32(c.bounty_street_cred);
      // v6 (faction AI campaigns): independent fixer and campaign links.
      w.I32(c.fixer_id);
      w.I32(c.campaign_id);
    }
    if (ver >= 7U) {
      // v7: internal bloc sponsoring faction-posted contracts.
      w.I32(c.sponsor_bloc_id);
    }
  }
  if (ver >= 6U) {
    // v6 (P-06): Hustle site 72h cooldowns.
    WriteSortedI32Map(w, state.ai.site_cooldowns, [&](int32_t v) { w.I32(v); });
    // v6 (faction AI campaigns): campaigns and fixer cooldowns.
    w.I32(state.ai.next_campaign_id);
    w.U32(static_cast<uint32_t>(state.ai.campaigns.size()));
    for (const auto& c : state.ai.campaigns) {
      w.I32(c.campaign_id);
      w.I32(c.faction_id);
      w.I32(c.target_node_id);
      w.I32(c.target_faction_id);
      w.U8(static_cast<uint8_t>(c.phase));
      w.I32(c.phase_entered_seconds);
      w.I32(c.prep_ops_completed);
      w.I32(c.prep_ops_required);
      w.I32(c.active_op_id);
      w.I32(c.active_battle_id);
      w.Bool(c.is_scav_target);
      w.I32(c.retry_after_seconds);
    }
    WriteSortedI32Map(w, state.ai.node_cooldowns, [&](int32_t v) { w.I32(v); });
    WriteSortedI32Map(w, state.ai.fixer_cooldowns, [&](int32_t v) { w.I32(v); });
  }

  // 9. PersonLedger.
  const auto& people = state.people.All();
  w.U32(static_cast<uint32_t>(people.size()));
  for (const auto& pr : people) {
    w.I32(pr.person_id);
    w.Str(pr.display_name);
    w.Str(pr.record_id);
    w.I32(pr.faction_id);
    w.U8(static_cast<uint8_t>(pr.role));
    w.I32(pr.rank_order);
    w.Bool(pr.is_lore);
    w.U8(static_cast<uint8_t>(pr.state));
    w.I32(pr.seated_node_id);
    w.I32(pr.origin_node_id);
    w.I32(pr.away_action_id);
    w.U32(static_cast<uint32_t>(pr.politician_venues.size()));
    for (int32_t vid : pr.politician_venues) w.I32(vid);
  }

  w.I32(state.economy.player.faction_reputation);
  if (ver >= 7U) {
    // v7: hybrid personal standing and fixer abandonment lockouts (sorted by key for determinism).
    WriteSortedI32Map(w, state.economy.player.faction_standing, [&](int32_t v) { w.I32(v); });
    WriteSortedI32Map(w, state.economy.player.bloc_standing, [&](int32_t v) { w.I32(v); });
    WriteSortedI32Map(w, state.economy.player.fixer_standing, [&](int32_t v) { w.I32(v); });
    WriteSortedI32Map(w, state.economy.player.fixer_lockout_until_seconds,
                      [&](int32_t v) { w.I32(v); });
  }
  if (ver >= 8U) {
    // v8: personal City Hall party favor, Captain led_bloc_id, and daily caps.
    for (double fav : state.economy.player.personal_party_favor) w.F64(fav);
    w.I32(state.economy.player.personal_lobby_day);
    w.F64(state.economy.player.personal_lobby_daily_gain);
    w.I32(state.economy.player.led_bloc_id);
    w.I32(state.economy.player.capital_inject_day);
    w.I32(state.economy.player.capital_inject_daily_rep);
  }
  w.AppendCrc();
  return w.Take();
}

bool DecodeWorldSimSnapshot(const std::vector<uint8_t>& blob, sim::WorldSimState& out_state) {
  if (blob.size() < 8U) {
    return false;
  }
  const size_t body_len = blob.size() - 4U;
  uint32_t stored_crc = 0;
  for (int i = 0; i < 4; ++i) {
    stored_crc |= static_cast<uint32_t>(blob[body_len + static_cast<size_t>(i)]) << (i * 8);
  }
  if (ComputeCrc32(blob.data(), body_len) != stored_crc) {
    return false;
  }

  Reader r(blob.data(), body_len);
  uint16_t magic = 0;
  uint16_t ver = 0;
  if (!r.U16(magic) || !r.U16(ver) || magic != kWorldSimPayloadMagic ||
      ver < 1U || ver > kWorldSimPayloadFormatVersion) {
    return false;
  }

  sim::WorldSimState st;
  uint8_t u8 = 0;
  uint32_t cnt = 0;

  // 1. Clock & top-level counters.
  if (!ReadClock(r, st.clock) || !r.Bool(st.autonomous_ai_enabled) ||
      !r.I32(st.weekly_city_casualties) || !r.I32(st.weekly_espionage_events)) {
    return false;
  }

  // 2. EconomyState.
  if (!ReadClock(r, st.economy.clock) || !r.I32(st.economy.next_deal_id) ||
      !r.I32(st.economy.player.faction_id) || !r.U8(u8)) {
    return false;
  }
  st.economy.player.rank = static_cast<sim::PlayerRank>(u8);
  if (!r.F64(st.economy.player.weekly_performance_score) ||
      !r.I64(st.economy.player.last_salary_paid) ||
      !r.I64(st.economy.player.pending_wallet_payout) ||
      (ver >= 4U && !r.I32(st.economy.player.joined_game_seconds))) {
    return false;
  }

  if (!r.Count(cnt)) return false;
  st.economy.factions.resize(cnt);
  for (auto& f : st.economy.factions) {
    if (!r.I32(f.faction_id) || !r.I64(f.eddies) || !r.F64(f.influence) || !r.F64(f.intel) ||
        !r.F64(f.research) || !r.I32(f.active_manpower) ||
        !r.F64(f.accrued_weekly_manpower_upkeep) || !r.I64(f.last_daily_income) ||
        !r.I64(f.last_daily_upkeep) || !r.I64(f.week_gross_income) ||
        !r.I64(f.week_upkeep_paid) || !r.I64(f.week_trade_net) || !r.I64(f.week_subsidy_paid) ||
        !r.I32(f.week_deficit_events) || !r.F64(f.last_deficit_severity) ||
        !r.I32(f.consecutive_deficit_days) || !r.Bool(f.has_supply_chokepoint)) {
      return false;
    }
    for (size_t i = 0; i < sim::kTechCategoryCount; ++i) {
      if (!r.I32(f.tech_tier[i]) || !r.F64(f.research_progress[i]) || !r.I32(f.fielded_tier[i])) {
        return false;
      }
    }
    if (!r.U8(u8) || !r.Bool(f.special_tech_unlocked)) return false;
    f.research_focus = static_cast<sim::TechCategory>(u8);
    if (ver >= 2U) {
      if (!r.Str(f.special_track_code) || !r.I32(f.special_tech_tier) ||
          !r.I32(f.special_funded_tier) || !r.F64(f.special_research_progress) ||
          !r.Bool(f.research_focus_special)) {
        return false;
      }
      f.special_tech_unlocked = (f.special_tech_tier > 0);
    } else {
      // Backward-compatible v1 checkpoint migration: resolve default track, start unresearched.
      static const sim::SpecialTechDefs kDefaultSp = sim::DefaultSpecialTechDefs();
      if (const auto* tr = sim::FindSpecialTrackForFaction(kDefaultSp, f.faction_id);
          tr != nullptr) {
        f.special_track_code = tr->track_code;
      } else {
        f.special_track_code.clear();
      }
      f.special_tech_tier = 0;
      f.special_funded_tier = 0;
      f.special_research_progress = 0.0;
      f.research_focus_special = false;
      f.special_tech_unlocked = false;
    }
    for (size_t i = 0; i < sim::kTechCategoryCount; ++i) {
      for (size_t t = 0; t < sim::kMaterielTierCount; ++t) {
        if (!r.I32(f.materiel_stock[i][t]) || !r.I32(f.materiel_reserved[i][t])) return false;
      }
    }
    uint32_t lcnt = 0;
    if (!r.Bool(f.has_branch_budget) || !r.I64(f.current_weekly_subsidy) ||
        !r.F64(f.branch_performance_score) || !r.I32(f.week_nodes_gained) ||
        !r.I32(f.week_nodes_lost) || !r.I32(f.week_convoy_losses) || !r.Count(lcnt)) {
      return false;
    }
    f.weekly_ledger.resize(lcnt);
    for (auto& e : f.weekly_ledger) {
      if (!r.I32(e.week_index) || !r.I64(e.gross_income) || !r.I64(e.upkeep_paid) ||
          !r.I64(e.trade_net) || !r.I64(e.subsidy_paid) || !r.I32(e.deficit_events) ||
          !r.I64(e.end_eddies)) {
        return false;
      }
    }
  }

  if (!r.Count(cnt)) return false;
  st.economy.nodes.resize(cnt);
  for (auto& n : st.economy.nodes) {
    if (!r.I32(n.node_id) || !r.I32(n.controller_faction_id) || !r.I32(n.title_faction_id) ||
        !r.F64(n.garrison_strength) || !r.I32(n.netrunner_count) || !r.F64(n.loyalty) ||
        !r.I64(n.loyalty_spending_eddies) || !r.I32(n.disruption_hours) || !r.U8(u8) ||
        !r.I32(n.last_pushing_faction_id)) {
      return false;
    }
    n.supply_status = static_cast<sim::NodeSupplyStatus>(u8);
    if (ver >= 6U) {
      // v6 (faction AI campaigns): compromised-informant window.
      if (!r.I32(n.intel_compromised_hours) || n.intel_compromised_hours < 0) return false;
    }
  }

  if (!r.Count(cnt)) return false;
  st.economy.deals.resize(cnt);
  for (auto& d : st.economy.deals) {
    uint8_t gk = 0, gc = 0, cad = 0, ds = 0;
    if (!r.I32(d.deal_id) || !r.I32(d.seller_faction_id) || !r.I32(d.buyer_faction_id) ||
        !r.U8(gk) || !r.U8(gc) || !r.I32(d.good_tier) || !r.I32(d.good_ref_id) ||
        !r.I32(d.quantity) || !r.I64(d.price_per_settlement) || !r.U8(cad) ||
        !r.I32(d.weeks_remaining) || !r.I32(d.missed_payments) || !r.U8(ds) ||
        !r.I32(d.created_day)) {
      return false;
    }
    d.good_kind = static_cast<sim::DealGoodKind>(gk);
    d.good_category = static_cast<sim::TechCategory>(gc);
    d.cadence = static_cast<sim::DealCadence>(cad);
    d.state = static_cast<sim::DealState>(ds);
  }

  // 3. TerritoryState.
  if (!r.Count(cnt)) return false;
  st.territory.nodes.resize(cnt);
  for (auto& n : st.territory.nodes) {
    if (!r.I32(n.node_id) || !r.I32(n.controller_faction_id) || !r.I32(n.title_faction_id) ||
        !r.I32(n.bloc_id) || !r.F64(n.strength) || !r.F64(n.heat) ||
        !r.I32(n.contested_by_faction_id) || !r.I32(n.revolt_hours_remaining) ||
        !r.I32(n.last_flip_seconds) ||
        (ver >= 3U && !r.F64(n.human_strength_adjustment))) {
      return false;
    }
  }
  if (!r.Count(cnt)) return false;
  for (uint32_t i = 0; i < cnt; ++i) {
    int32_t k = 0, v = 0;
    if (!r.I32(k) || !r.I32(v)) return false;
    st.territory.last_sub_district_holders[k] = v;
  }
  if (!r.Count(cnt)) return false;
  for (uint32_t i = 0; i < cnt; ++i) {
    int32_t k = 0, v = 0;
    if (!r.I32(k) || !r.I32(v)) return false;
    st.territory.week_start_node_counts[k] = v;
  }

  // 4. PoliticsState.
  if (!r.U64(st.politics.rng_seed) || !r.U64(st.politics.rng_counter) ||
      !r.I32(st.politics.current_day_index) || !r.I32(st.politics.next_war_id)) {
    return false;
  }
  if (!r.Count(cnt)) return false;
  st.politics.factions.resize(cnt);
  for (auto& f : st.politics.factions) {
    uint8_t fk = 0, fa = 0, fg = 0, fl = 0;
    if (!r.I32(f.faction_id) || !r.U8(fk) || !r.U8(fa) || !r.Str(f.original_display_name) ||
        !r.Str(f.display_name) || (ver >= 4U && !r.Bool(f.player_founded)) ||
        !r.U8(fg) || !r.U8(fl) || !r.I32(f.leader_person_id) ||
        !r.I32(f.leading_bloc_id) || !r.F64(f.political_influence) || !r.Bool(f.civil_war_active) ||
        !r.Str(f.dissenter_display_name) || !r.I32(f.civil_war_start_seconds) ||
        !r.I32(f.civil_war_hours_elapsed) || !r.Bool(f.homeland_resolve_active) ||
        !r.I32(f.assassination_penalty_days_remaining) || !r.F64(f.coalition_heat)) {
      return false;
    }
    f.kind = static_cast<sim::FactionKind>(fk);
    f.archetype = static_cast<sim::FactionArchetype>(fa);
    f.government = static_cast<sim::GovernmentModel>(fg);
    f.leadership_state = static_cast<sim::LeadershipState>(fl);
    uint32_t mcnt = 0;
    if (!r.Count(mcnt)) return false;
    for (uint32_t i = 0; i < mcnt; ++i) {
      std::string k, v;
      if (!r.Str(k) || !r.Str(v)) return false;
      f.active_policies[std::move(k)] = std::move(v);
    }
    if (!r.Count(mcnt)) return false;
    for (uint32_t i = 0; i < mcnt; ++i) {
      std::string k;
      int32_t v = 0;
      if (!r.Str(k) || !r.I32(v)) return false;
      f.policy_adopted_day[std::move(k)] = v;
    }
    for (double& fav : f.party_favor) {
      if (!r.F64(fav)) return false;
    }
    if (ver >= 8U) {
      if (!r.Str(f.visual_style_key) || !r.U32(f.custom_color_rgba) || !r.Str(f.emblem_key) ||
          !r.Str(f.doctrine_key) || !r.I32(f.founding_grace_until_seconds) ||
          !r.I32(f.sub_bloc_milestones_unlocked)) {
        return false;
      }
    }
  }

  if (!r.Count(cnt)) return false;
  st.politics.blocs.resize(cnt);
  for (auto& b : st.politics.blocs) {
    uint8_t esc = 0, cws = 0;
    uint32_t tcnt = 0, pcnt = 0;
    if (!r.I32(b.bloc_id) || !r.I32(b.faction_id) || !r.Str(b.display_name) ||
        !r.I32(b.leader_person_id) || !r.F64(b.demand) || !r.F64(b.severity) ||
        !r.F64(b.base_daily_influence) || !r.F64(b.satisfaction) || !r.U8(esc) || !r.U8(cws) ||
        !r.Count(tcnt)) {
      return false;
    }
    b.escalation = static_cast<sim::BlocEscalation>(esc);
    b.civil_war_side = static_cast<sim::CivilWarSide>(cws);
    b.traits.resize(tcnt);
    for (auto& tr : b.traits) {
      if (!r.Str(tr)) return false;
    }
    if (!r.Count(pcnt)) return false;
    for (uint32_t i = 0; i < pcnt; ++i) {
      std::string k;
      int32_t v = 0;
      if (!r.Str(k) || !r.I32(v)) return false;
      b.policy_preferences[std::move(k)] = v;
    }
  }

  if (!r.Count(cnt)) return false;
  st.politics.relations.resize(cnt);
  for (auto& rel : st.politics.relations) {
    if (!r.I32(rel.faction_a) || !r.I32(rel.faction_b) || !r.U8(u8) || !r.Bool(rel.rivalry) ||
        !r.F64(rel.drift_pressure)) {
      return false;
    }
    rel.level = static_cast<sim::RelationLevel>(u8);
  }

  if (!r.Count(cnt)) return false;
  st.politics.pacts.resize(cnt);
  for (auto& p : st.politics.pacts) {
    if (!r.I32(p.faction_a) || !r.I32(p.faction_b) || !r.U8(u8) || !r.I32(p.start_day) ||
        !r.I32(p.end_day) || !r.Bool(p.active)) {
      return false;
    }
    p.origin = static_cast<sim::PactOrigin>(u8);
  }

  if (!r.Count(cnt)) return false;
  st.politics.wars.resize(cnt);
  for (auto& war : st.politics.wars) {
    uint32_t gcnt = 0, acnt = 0, dcnt = 0;
    if (!r.I32(war.war_id) || !r.I32(war.attacker_faction_id) || !r.I32(war.defender_faction_id) ||
        !r.I32(war.start_day) || !r.I32(war.end_day) || !r.Bool(war.active) ||
        !r.Bool(war.is_opportunistic_vulture) || !r.Count(gcnt)) {
      return false;
    }
    war.war_goals.resize(gcnt);
    for (auto& g : war.war_goals) {
      if (!r.I32(g.node_id) || !r.I32(g.claimant_faction_id)) return false;
    }
    if (!r.Count(acnt)) return false;
    war.attacker_allies.resize(acnt);
    for (int32_t& a : war.attacker_allies) {
      if (!r.I32(a)) return false;
    }
    if (!r.Count(dcnt)) return false;
    war.defender_allies.resize(dcnt);
    for (int32_t& d : war.defender_allies) {
      if (!r.I32(d)) return false;
    }
  }

  if (!r.Count(cnt)) return false;
  st.politics.claims.resize(cnt);
  for (auto& cl : st.politics.claims) {
    if (!r.I32(cl.faction_id) || !r.I32(cl.node_id) || !r.U8(u8) || !r.F64(cl.progress_days) ||
        !r.F64(cl.required_days) || !r.I32(cl.next_retry_after_seconds)) {
      return false;
    }
    cl.status = static_cast<sim::ClaimStatus>(u8);
  }

  {
    auto& ch = st.politics.city_hall;
    if (!r.Bool(ch.mayor_vacant) || !r.U8(u8)) return false;
    ch.seated_party = static_cast<sim::CityParty>(u8);
    for (auto& s : ch.party_candidates) {
      if (!r.Str(s)) return false;
    }
    for (double& v : ch.civic_baseline) {
      if (!r.F64(v)) return false;
    }
    for (double& v : ch.campaign_backing) {
      if (!r.F64(v)) return false;
    }
    for (double& v : ch.scandal_penalty) {
      if (!r.F64(v)) return false;
    }
    if (!r.Count(cnt)) return false;
    for (uint32_t i = 0; i < cnt; ++i) {
      int32_t k = 0;
      if (!r.I32(k) || !r.U8(u8)) return false;
      ch.election_endorsers[k] = static_cast<sim::CityParty>(u8);
    }
    if (!r.I32(ch.days_until_next_election) || !r.Bool(ch.is_special_election) ||
        !r.I32(ch.elections_held)) {
      return false;
    }
    if (ver >= 6U) {
      if (!r.I32(ch.mayor_person_id) || !r.Str(ch.mayor_display_name) ||
          !r.I32(ch.deputy_mayor_person_id) || !r.Str(ch.deputy_mayor_display_name)) {
        return false;
      }
      for (int32_t& pid : ch.party_candidate_person_ids) {
        if (!r.I32(pid)) return false;
      }
      for (double& v : ch.district_mobilization) {
        if (!r.F64(v)) return false;
      }
      if (!r.Count(cnt)) return false;
      for (uint32_t i = 0; i < cnt; ++i) {
        int32_t k = 0;
        double v = 0.0;
        if (!r.I32(k) || !r.F64(v)) return false;
        ch.backer_contributions[k] = v;
      }
      if (!r.Count(cnt)) return false;
      for (uint32_t i = 0; i < cnt; ++i) {
        int32_t k = 0;
        if (!r.I32(k) || !r.U8(u8)) return false;
        ch.backer_party[k] = static_cast<sim::CityParty>(u8);
      }
      if (!r.Count(cnt)) return false;
      for (uint32_t i = 0; i < cnt; ++i) {
        int32_t k = 0, v = 0;
        if (!r.I32(k) || !r.I32(v)) return false;
        ch.faction_donation_count[k] = v;
      }
      if (!r.Count(cnt)) return false;
      for (uint32_t i = 0; i < cnt; ++i) {
        int32_t k = 0, v = 0;
        if (!r.I32(k) || !r.I32(v)) return false;
        ch.mobilized_sub_districts[k] = v;
      }
      if (!r.Count(cnt)) return false;
      ch.mayor_top_backers.resize(cnt);
      for (int32_t& fid : ch.mayor_top_backers) {
        if (!r.I32(fid)) return false;
      }
      if (!r.Count(cnt)) return false;
      ch.active_city_policies.resize(cnt);
      for (auto& ap : ch.active_city_policies) {
        if (!r.Str(ap.policy_code) || !r.U8(u8) || !r.I32(ap.sponsor_faction_id) ||
            !r.I32(ap.enacted_day) || !r.I32(ap.expires_day)) {
          return false;
        }
        ap.category = static_cast<sim::CityPolicyCategory>(u8);
      }
    } else {
      // Backward-compatible v1..v5 -> v6 migration for City Hall state.
      // Repair the stalled countdown (pre-v6 saves could freeze at 0 days).
      const auto tun = sim::DefaultPoliticsTunables();
      if (ch.days_until_next_election <= 0) {
        ch.days_until_next_election =
            ch.mayor_vacant ? tun.special_election_days : tun.regular_election_interval_days;
      }
      // Replace blank, placeholder and "<party>_replacement_<n>" candidate names.
      const sim::CityStatePolitics fresh;
      for (size_t i = 0; i < ch.party_candidates.size(); ++i) {
        auto& name = ch.party_candidates[i];
        if (name.empty() || name == "Street Coalition Candidate") {
          name = fresh.party_candidates[i];
        } else if (name.find("_replacement_") != std::string::npos) {
          name = sim::ReplacementPoliticianName(static_cast<sim::CityParty>(i), i + 1U);
        }
      }
      const size_t seated_idx = std::min<size_t>(2U, static_cast<size_t>(ch.seated_party));
      if (!ch.mayor_vacant) {
        ch.mayor_display_name = ch.party_candidates[seated_idx];
      } else {
        ch.mayor_display_name.clear();
      }
      ch.deputy_mayor_display_name =
          ch.mayor_vacant ? std::string()
                          : sim::DefaultDeputyNameForParty(ch.seated_party, ch.mayor_display_name);
      // A Pro-Corp incumbent keeps its Day-0 backers and starter policy; other seated parties
      // start with empty slots that the weekly AI Mayor fills from its own agenda.
      if (ch.seated_party == sim::CityParty::ProCorp) {
        const auto defaults = sim::DefaultCityPolicyDefs();
        const auto starter = std::find_if(defaults.begin(), defaults.end(), [](const auto& d) {
          return d.policy_code == sim::kStarterCityPolicyCode;
        });
        sim::SeedIncumbentCityHall(st.politics, starter != defaults.end() ? &*starter : nullptr);
      }
    }
  }

  // 5. MilitaryState.
  if (!r.I32(st.military.next_battle_id) || !r.Count(cnt)) return false;
  st.military.blocs.resize(cnt);
  for (auto& b : st.military.blocs) {
    if (!r.I32(b.bloc_id) || !r.I32(b.faction_id) || !r.I32(b.reserve_manpower) ||
        !r.F64(b.regen_accumulator) || !r.Bool(b.is_maxtac_elite)) {
      return false;
    }
  }
  if (!r.Count(cnt)) return false;
  st.military.battles.resize(cnt);
  for (auto& b : st.military.battles) {
    uint8_t sz = 0, bs = 0;
    if (!r.I32(b.battle_id) || !r.I32(b.target_node_id) || !r.I32(b.attacker_faction_id) ||
        !r.I32(b.defender_faction_id) || !r.I32(b.attacker_bloc_id) || !r.I32(b.defender_bloc_id) ||
        !r.I32(b.attacker_troops) || !r.I32(b.defender_troops) ||
        !r.I32(b.attacker_initial_troops) || !r.I32(b.defender_initial_troops) ||
        !r.I32(b.attacker_human_losses) || !r.I32(b.defender_human_losses) ||
        !r.I32(b.attacker_robotics_losses) || !r.I32(b.defender_robotics_losses) || !r.U8(sz) ||
        !r.Bool(b.is_hq_or_very_large) || !r.Bool(b.defender_has_title) ||
        !r.Bool(b.in_world_override) || (ver >= 5U && !r.Bool(b.player_ordered)) ||
        !r.I32(b.hours_elapsed) || !r.I32(b.qrf_waves_called) ||
        !r.U8(bs)) {
      return false;
    }
    b.target_size = static_cast<sim::NodeSize>(sz);
    b.status = static_cast<sim::BattleStatus>(bs);
    if (ver >= 6U) {
      // v6 (faction AI campaigns): espionage-to-combat modifiers fixed at launch.
      if (!r.F64(b.attacker_intel_bonus) || !r.F64(b.defender_cover_penalty) ||
          !r.Bool(b.defender_qrf_suppressed)) {
        return false;
      }
    }
  }

  // 6. EspionageState.
  if (!r.U64(st.espionage.rng_seed) || !r.U64(st.espionage.rng_counter) ||
      !r.I32(st.espionage.next_wiretap_id) || !r.I32(st.espionage.next_op_id) || !r.Count(cnt)) {
    return false;
  }
  st.espionage.networks.resize(cnt);
  for (auto& n : st.espionage.networks) {
    if (!r.I32(n.owner_faction_id) || !r.I32(n.target_faction_id) || !r.F64(n.penetration) ||
        !r.I32(n.alert_hours_remaining)) {
      return false;
    }
  }
  if (!r.Count(cnt)) return false;
  st.espionage.wiretaps.resize(cnt);
  for (auto& wt : st.espionage.wiretaps) {
    if (!r.I32(wt.wiretap_id) || !r.I32(wt.owner_faction_id) || !r.I32(wt.target_faction_id) ||
        !r.I32(wt.node_id) || !r.Bool(wt.active) || !r.Bool(wt.detected_by_target)) {
      return false;
    }
  }
  if (!r.Count(cnt)) return false;
  st.espionage.ops.resize(cnt);
  for (auto& op : st.espionage.ops) {
    uint8_t ok = 0, tc = 0, tp = 0, ct = 0, os = 0;
    if (!r.I32(op.op_id) || !r.U8(ok) || !r.I32(op.sponsor_faction_id) ||
        !r.I32(op.target_faction_id) || !r.I32(op.target_node_id) || !r.I32(op.target_bloc_id) ||
        !r.U8(tc) || !r.U8(tp) || !r.U8(ct) || !r.Bool(op.in_world_player_contract) ||
        !r.I32(op.hours_remaining) || !r.U8(os) || !r.Bool(op.discovered)) {
      return false;
    }
    op.kind = static_cast<sim::CovertOpKind>(ok);
    op.target_tech_category = static_cast<sim::TechCategory>(tc);
    op.target_party = static_cast<sim::CityParty>(tp);
    op.contractor_tier = static_cast<sim::ContractorTier>(ct);
    op.status = static_cast<sim::CovertOpStatus>(os);
  }

  // 7. MarketState.
  if (!r.U64(st.market.rng_seed) || !r.U64(st.market.rng_counter) ||
      !r.I32(st.market.next_order_id) || !r.I32(st.market.next_news_id) || !r.Count(cnt)) {
    return false;
  }
  st.market.tickers.resize(cnt);
  for (auto& t : st.market.tickers) {
    uint32_t hcnt = 0;
    if (!r.Str(t.symbol) || !r.Str(t.display_name) || !r.I32(t.linked_faction_id) || !r.U8(u8) ||
        !r.F64(t.price) || !r.F64(t.open_price) || !r.F64(t.prev_close) ||
        !r.F64(t.fundamental_value) || !r.F64(t.momentum) ||
        !r.I32(t.pending_overnight_shock_bp) || !r.F64(t.volatility) ||
        !r.F64(t.weekly_dividend_yield) || !r.Count(hcnt)) {
      return false;
    }
    t.kind = static_cast<sim::TickerKind>(u8);
    t.close_history.resize(hcnt);
    for (double& ch : t.close_history) {
      if (!r.F64(ch)) return false;
    }
  }
  if (!r.Count(cnt)) return false;
  st.market.positions.resize(cnt);
  for (auto& p : st.market.positions) {
    if (!r.I32(p.trader_id) || !r.Str(p.symbol) || !r.I32(p.shares) || !r.F64(p.avg_entry_price) ||
        !r.I64(p.posted_collateral)) {
      return false;
    }
  }
  if (!r.Count(cnt)) return false;
  st.market.queued_orders.resize(cnt);
  for (auto& q : st.market.queued_orders) {
    if (!r.I32(q.order_id) || !r.I32(q.trader_id) || !r.Str(q.symbol) || !r.U8(u8) ||
        !r.I32(q.shares) || !r.I32(q.queued_seconds) ||
        (ver >= 4U && !r.I64(q.escrowed_cash))) {
      return false;
    }
    q.side = static_cast<sim::OrderSide>(u8);
  }
  if (ver >= 4U && !r.I64(st.market.player_pending_cash_settlement)) {
    return false;
  }
  if (!r.Count(cnt)) return false;
  st.market.news_feed.resize(cnt);
  for (auto& n : st.market.news_feed) {
    if (!r.I32(n.news_id) || !r.I32(n.game_seconds) || !r.U8(u8) || !r.Str(n.linked_symbol) ||
        !r.I32(n.linked_faction_id) || !r.Str(n.headline) || !r.Str(n.summary) ||
        !r.I32(n.shock_bp)) {
      return false;
    }
    n.category = static_cast<sim::NewsCategory>(u8);
  }

  // 8. FactionAiState.
  if (!r.U64(st.ai.rng_seed) || !r.U64(st.ai.rng_counter) || !r.I32(st.ai.next_contract_id) ||
      !r.Count(cnt)) {
    return false;
  }
  st.ai.postures.resize(cnt);
  for (auto& p : st.ai.postures) {
    if (!r.I32(p.faction_id) || !r.U8(u8) || !r.I32(p.planned_target_node_id) ||
        !r.I32(p.planned_target_faction_id)) {
      return false;
    }
    p.posture = static_cast<sim::StrategicPosture>(u8);
  }
  if (!r.Count(cnt)) return false;
  st.ai.contracts.resize(cnt);
  for (auto& c : st.ai.contracts) {
    uint8_t ch = 0, ck = 0, cs = 0, tc = 0, tp = 0;
    if (!r.I32(c.contract_id) || !r.U8(ch) || !r.U8(ck) || !r.U8(cs) ||
        !r.I32(c.sponsor_faction_id) || !r.I32(c.target_faction_id) || !r.I32(c.target_node_id) ||
        !r.I32(c.linked_battle_id) || !r.I32(c.linked_op_id) || !r.U8(tc) || !r.U8(tp) ||
        !r.I64(c.reward_eddies) || !r.F64(c.performance_bonus) || !r.I32(c.offered_at_seconds) ||
        !r.I32(c.accepted_at_seconds) || !r.I32(c.expires_at_seconds) || !r.Str(c.title) ||
        !r.Str(c.briefing)) {
      return false;
    }
    c.channel = static_cast<sim::ContractChannel>(ch);
    c.kind = static_cast<sim::ContractKind>(ck);
    c.status = static_cast<sim::ContractStatus>(cs);
    c.target_tech_category = static_cast<sim::TechCategory>(tc);
    c.target_party = static_cast<sim::CityParty>(tp);
    if (ver >= 6U) {
      if (!r.I32(c.target_site_id) || !r.U8(c.bounty_tier) || !r.Str(c.bounty_target_name) ||
          !r.I64(c.bounty_clear_bonus) || !r.I32(c.bounty_street_cred)) {
        return false;
      }
      // v6 (faction AI campaigns): independent fixer and campaign links.
      if (!r.I32(c.fixer_id) || !r.I32(c.campaign_id)) return false;
    }
    if (ver >= 7U) {
      if (!r.I32(c.sponsor_bloc_id)) return false;
    }
  }
  if (ver >= 6U) {
    // v6 (P-06): Hustle site 72h cooldowns.
    if (!r.Count(cnt)) return false;
    for (uint32_t i = 0; i < cnt; ++i) {
      int32_t k = 0, v = 0;
      if (!r.I32(k) || !r.I32(v)) return false;
      st.ai.site_cooldowns[k] = v;
    }
    // v6 (faction AI campaigns): campaigns and fixer cooldowns.
    if (!r.I32(st.ai.next_campaign_id) || !r.Count(cnt)) return false;
    st.ai.campaigns.resize(cnt);
    for (auto& c : st.ai.campaigns) {
      if (!r.I32(c.campaign_id) || !r.I32(c.faction_id) || !r.I32(c.target_node_id) ||
          !r.I32(c.target_faction_id) || !r.U8(u8) || !r.I32(c.phase_entered_seconds) ||
          !r.I32(c.prep_ops_completed) || !r.I32(c.prep_ops_required) || !r.I32(c.active_op_id) ||
          !r.I32(c.active_battle_id) || !r.Bool(c.is_scav_target) ||
          !r.I32(c.retry_after_seconds) || u8 > static_cast<uint8_t>(sim::CampaignPhase::Aborted)) {
        return false;
      }
      c.phase = static_cast<sim::CampaignPhase>(u8);
    }
    for (auto* cooldowns : {&st.ai.node_cooldowns, &st.ai.fixer_cooldowns}) {
      if (!r.Count(cnt)) return false;
      for (uint32_t i = 0; i < cnt; ++i) {
        int32_t k = 0, v = 0;
        if (!r.I32(k) || !r.I32(v)) return false;
        (*cooldowns)[k] = v;
      }
    }
  }

  // 9. PersonLedger.
  if (!r.Count(cnt)) return false;
  for (uint32_t i = 0; i < cnt; ++i) {
    sim::PersonRecord pr;
    uint8_t role = 0, pstate = 0;
    uint32_t vcnt = 0;
    if (!r.I32(pr.person_id) || !r.Str(pr.display_name) || !r.Str(pr.record_id) ||
        !r.I32(pr.faction_id) || !r.U8(role) || !r.I32(pr.rank_order) || !r.Bool(pr.is_lore) ||
        !r.U8(pstate) || !r.I32(pr.seated_node_id) || !r.I32(pr.origin_node_id) ||
        !r.I32(pr.away_action_id) || !r.Count(vcnt)) {
      return false;
    }
    pr.role = static_cast<sim::PersonRole>(role);
    pr.state = static_cast<sim::PersonState>(pstate);
    pr.politician_venues.resize(vcnt);
    for (int32_t& vid : pr.politician_venues) {
      if (!r.I32(vid)) return false;
    }
    st.people.AddPerson(std::move(pr));
  }

  // v1..v5 -> v6 migration: seed the canonical politicians and link City Hall to them.
  if (ver < 6U) {
    const auto seeded = st.people.SeedPoliticians();
    auto& ch = st.politics.city_hall;
    for (size_t i = 0; i < ch.party_candidates.size(); ++i) {
      const auto* canonical = st.people.Find(seeded.party_candidate_person_ids[i]);
      ch.party_candidate_person_ids[i] =
          (canonical != nullptr && canonical->display_name == ch.party_candidates[i])
              ? canonical->person_id
              : st.people.AddPolitician(
                    ch.party_candidates[i], "", false, sim::PoliticianCampaignVenues(i));
    }
    if (!ch.mayor_vacant) {
      const size_t seated_idx = std::min<size_t>(2U, static_cast<size_t>(ch.seated_party));
      ch.mayor_person_id = ch.party_candidate_person_ids[seated_idx];
    }
    if (ch.deputy_mayor_display_name == "Weldon Holt") {
      ch.deputy_mayor_person_id = seeded.deputy_mayor_person_id;
    }
  }

  if (ver >= 5U) {
    if (!r.I32(st.economy.player.faction_reputation) || st.economy.player.faction_reputation < 0) {
      return false;
    }
  } else if (st.economy.player.rank == sim::PlayerRank::Lieutenant) {
    st.economy.player.faction_reputation = sim::NextPlayerRankReputation(sim::PlayerRank::Grunt);
  } else if (st.economy.player.rank == sim::PlayerRank::SubLeader) {
    st.economy.player.faction_reputation = sim::NextPlayerRankReputation(sim::PlayerRank::Lieutenant);
  }

  if (ver >= 7U) {
    for (auto* standing_map : {&st.economy.player.faction_standing,
                               &st.economy.player.bloc_standing,
                               &st.economy.player.fixer_standing}) {
      if (!r.Count(cnt)) return false;
      for (uint32_t i = 0; i < cnt; ++i) {
        int32_t k = 0, v = 0;
        if (!r.I32(k) || !r.I32(v)) return false;
        (*standing_map)[k] = sim::ClampPersonalStanding(v);
      }
    }
    if (!r.Count(cnt)) return false;
    for (uint32_t i = 0; i < cnt; ++i) {
      int32_t k = 0, v = 0;
      if (!r.I32(k) || !r.I32(v)) return false;
      st.economy.player.fixer_lockout_until_seconds[k] = v;
    }
  }
  if (ver >= 8U) {
    for (double& fav : st.economy.player.personal_party_favor) {
      if (!r.F64(fav)) return false;
      fav = std::clamp(fav, 0.0, 100.0);
    }
    if (!r.I32(st.economy.player.personal_lobby_day) ||
        !r.F64(st.economy.player.personal_lobby_daily_gain) ||
        !r.I32(st.economy.player.led_bloc_id) ||
        !r.I32(st.economy.player.capital_inject_day) ||
        !r.I32(st.economy.player.capital_inject_daily_rep)) {
      return false;
    }
  }

  if (!r.Eof()) {
    return false;
  }
  out_state = std::move(st);
  return true;
}

} // namespace neon::store
