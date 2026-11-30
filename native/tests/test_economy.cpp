#include <cmath>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#include "clock.hpp"
#include "economy.hpp"
#include "modifiers.hpp"

namespace {

int g_econ_failures = 0;

#define NE_CHECK(expr)                                                               \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_econ_failures;                                                             \
      return;                                                                        \
    }                                                                                \
  } while (0)

void TestHierarchicalClock() {
  using namespace neon::sim;

  HierarchicalClock clk;
  clk.last_processed_seconds = 1000;

  // Backward advance is a no-op; advancing within the same hour settles 0 hours.
  {
    const auto r0 = AdvanceHierarchicalClock(clk, 500);
    NE_CHECK(r0.hours_settled == 0 && r0.ticks.empty());
    const auto r1 = AdvanceHierarchicalClock(clk, 3599);
    NE_CHECK(r1.hours_settled == 0 && clk.last_processed_seconds == 3599);
  }

  // Advance exactly 1 full week from 09:30 -> 168 hourly, 7 CityHallOpen (06:00), 7 daily (09:30), 1 weekly (09:30).
  {
    HierarchicalClock wclk;
    wclk.last_processed_seconds = kDailySettlementOffsetSeconds; // Day 0, 09:30
    const int32_t target = kDailySettlementOffsetSeconds + kSecondsPerWeek + 500;
    const auto r = AdvanceHierarchicalClock(wclk, target);
    NE_CHECK(r.hours_settled == 168);
    NE_CHECK(r.city_hall_opens_settled == 7);
    NE_CHECK(r.days_settled == 7);
    NE_CHECK(r.weeks_settled == 1);
    NE_CHECK(r.hours_skipped_over_cap == 0);
    NE_CHECK(wclk.hour_index == 168);
    NE_CHECK(wclk.city_hall_day_index == 7);
    NE_CHECK(wclk.day_index == 7);
    NE_CHECK(wclk.week_index == 1);
    NE_CHECK(wclk.last_processed_seconds == target);
    NE_CHECK(r.ticks.size() == 168U + 7U + 7U + 1U);
    // Verify Daily ticks land strictly at 09:30 and CityHallOpen at 06:00.
    for (const auto& t : r.ticks) {
      const int32_t sod = t.game_seconds % kSecondsPerDay;
      if (t.cadence == TickCadence::Daily || t.cadence == TickCadence::Weekly) {
        NE_CHECK(sod == kDailySettlementOffsetSeconds);
      } else if (t.cadence == TickCadence::CityHallOpen) {
        NE_CHECK(sod == kCityHallOpenOffsetSeconds);
      }
    }

    // NYSE stock market session checks: Mon 09:30 open, Mon 16:00 after-hours, Sat 10:00 closed.
    NE_CHECK(IsStockMarketOpen(kDailySettlementOffsetSeconds));
    NE_CHECK(!IsStockMarketOpen(16 * kSecondsPerHour));
    NE_CHECK(GetMarketSessionPhase(16 * kSecondsPerHour) == MarketSessionPhase::AfterHours);
    NE_CHECK(GetMarketSessionPhase(5 * kSecondsPerHour) == MarketSessionPhase::PreMarket);
    NE_CHECK(GetMarketSessionPhase(5 * kSecondsPerDay + 10 * kSecondsPerHour) == MarketSessionPhase::Closed);

    // NextCityHallOpenSeconds strictly jumps to the next 06:00 AM.
    NE_CHECK(NextCityHallOpenSeconds(kCityHallOpenOffsetSeconds) ==
             kSecondsPerDay + kCityHallOpenOffsetSeconds);
    NE_CHECK(NextCityHallOpenSeconds(kDailySettlementOffsetSeconds) ==
             kSecondsPerDay + kCityHallOpenOffsetSeconds);

    // Huge time jump respects max_catchup_hours without dropping elapsed whole hours.
    const int32_t jump = wclk.last_processed_seconds + 1000 * kSecondsPerHour;
    const auto rj = AdvanceHierarchicalClock(wclk, jump, 48);
    NE_CHECK(rj.hours_settled == 48);
    NE_CHECK(rj.days_settled == 2);
    NE_CHECK(rj.hours_skipped_over_cap == 952);
    NE_CHECK(wclk.hour_index == 168 + 1000);
    NE_CHECK(wclk.last_processed_seconds == jump);
  }
}

void TestModifierRegistry() {
  using namespace neon::sim;

  // Arasaka (20): Corp (Tech+, Culture-), Faction (Espionage+, Politics-).
  const auto arasaka = BuildFactionBaseModifiers(20);
  NE_CHECK(arasaka.size() == 4U);
  NE_CHECK(std::abs(EvaluateModifier(ModifierTarget::PillarTechSpeed, 10.0, arasaka) - 11.5) < 1e-6);
  NE_CHECK(std::abs(EvaluateModifier(ModifierTarget::PillarEspionageOutput, 10.0, arasaka) - 11.5) < 1e-6);
  NE_CHECK(std::abs(EvaluateModifier(ModifierTarget::PillarCultureOutput, 10.0, arasaka) - 8.5) < 1e-6);
  NE_CHECK(std::abs(EvaluateModifier(ModifierTarget::PillarInfluenceOutput, 10.0, arasaka) - 8.5) < 1e-6);

  // Add then Mul composition.
  std::vector<ModifierEntry> custom = {
      {ModifierTarget::EconomyUpkeepMul, ModifierOp::Add, 0.2},
      {ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 0.5},
  };
  NE_CHECK(std::abs(EvaluateModifier(ModifierTarget::EconomyUpkeepMul, 1.0, custom) - 0.6) < 1e-6);

  // Target parser round-trip.
  const auto parsed = ParseModifierTarget(ModifierTargetName(ModifierTarget::TradeHostilePenalty));
  NE_CHECK(parsed.has_value() && *parsed == ModifierTarget::TradeHostilePenalty);
  NE_CHECK(!ParseModifierTarget("unknown.target").has_value());
}

void TestManpowerHourlyAccrualAndPlayerWeeklySalary() {
  using namespace neon::sim;

  EconomyDefs defs;
  defs.nodes = {
      {101, NodeSize::Medium, NodeType::Economy, false, true, false, 1, {"gambling"}, {}},
  };
  EconomyEngine engine(defs);

  NodeEconomyRuntime n1;
  n1.node_id = 101;
  n1.controller_faction_id = 2; // Tyger Claws
  n1.title_faction_id = 2;
  n1.loyalty = 90.0;

  // Start at 09:30 AM Day 0 (aligned with Daily/Weekly Market Open settlement).
  const int32_t t0 = kDailySettlementOffsetSeconds;
  auto state = engine.CreateInitialState(t0, {2}, {}, {n1});
  auto* tc = EconomyEngine::FindFaction(state, 2);
  NE_CHECK(tc != nullptr);
  tc->eddies = 100000;
  tc->active_manpower = 40;

  // Employ player as Lieutenant at 80% weekly performance (6000 + 0.8*4500 = 9600 eb/week).
  engine.SetPlayerEmployment(state, 2, PlayerRank::Lieutenant);
  engine.SetPlayerWeeklyPerformance(state, 80.0);
  NE_CHECK(engine.ComputeWeeklyPlayerSalary(state.player) == 9600);

  EconomyExternalContext ctx;

  // Run 72 hours (3 days, ending 09:30 AM Day 3) at 40 manpower: accrues 72 * 40 * 1.5 = 4320 eb.
  const auto r1 = engine.AdvanceTime(state, t0 + 72 * kSecondsPerHour, ctx);
  NE_CHECK(r1.hours_settled == 72 && r1.days_settled == 3 && r1.weeks_settled == 0);
  NE_CHECK(std::abs(tc->accrued_weekly_manpower_upkeep - 4320.0) < 1e-6);
  NE_CHECK(state.player.pending_wallet_payout == 0); // Salary is weekly only.

  // Mid-week casualties: 10 troops die (active drops to 30). Already-accrued 4320 stays owed
  // to families/spouses; remaining 96 hours accrue 96 * 30 * 1.5 = 4320 eb -> total 8640 eb.
  tc->active_manpower = 30;
  const int64_t cash_before_week_end = tc->eddies;
  const auto r2 = engine.AdvanceTime(state, t0 + 168 * kSecondsPerHour, ctx);
  NE_CHECK(r2.hours_settled == 96 && r2.days_settled == 4 && r2.weeks_settled == 1);
  NE_CHECK(std::abs(tc->accrued_weekly_manpower_upkeep) < 1e-6); // Reset after lump sum paid.

  // Player received weekly salary into wallet queue without direct treasury withdrawal.
  NE_CHECK(state.player.last_salary_paid == 9600);
  NE_CHECK(state.player.pending_wallet_payout == 9600);
  const int64_t cash_after_week = tc->eddies;
  const int64_t drained = engine.DrainPendingPlayerWalletPayout(state);
  NE_CHECK(drained == 9600);
  NE_CHECK(state.player.pending_wallet_payout == 0);
  NE_CHECK(tc->eddies == cash_after_week); // Draining wallet never touches faction treasury.
  NE_CHECK(cash_before_week_end != cash_after_week);

  // Verify ledger recorded 1 week and weekly upkeep included the 8640 payroll + 9600 salary.
  NE_CHECK(tc->weekly_ledger.size() == 1U);
  NE_CHECK(tc->weekly_ledger[0].week_index == 1);
  NE_CHECK(tc->weekly_ledger[0].upkeep_paid >= 8640 + 9600);

  // Freelance player earns 0 weekly faction salary.
  engine.SetPlayerEmployment(state, 0, PlayerRank::None);
  NE_CHECK(engine.ComputeWeeklyPlayerSalary(state.player) == 0);
}

void TestSupplyChokepointDealsAndHostileTrade() {
  using namespace neon::sim;

  EconomyDefs defs;
  defs.nodes = {
      {1, NodeSize::VeryLarge, NodeType::Economy, true, false, true, 1, {"sex_work"}, {}},
      {2, NodeSize::Large, NodeType::Economy, false, true, false, 1, {"logistics", "arms"}, {}},
      {3, NodeSize::Medium, NodeType::Tech, false, false, false, 1, {"cyberware"}, {}},
  };
  EconomyEngine engine(defs);

  NodeEconomyRuntime mox_hq{1, 11, 11, 1.0, 2, 85.0, 0, 0, NodeSupplyStatus::Supplied, 0};
  NodeEconomyRuntime tc_port{2, 2, 2, 1.0, 2, 85.0, 0, 0, NodeSupplyStatus::Supplied, 0};
  NodeEconomyRuntime scav_den{3, 7, 7, 1.0, 1, 80.0, 0, 0, NodeSupplyStatus::Supplied, 0};

  auto state = engine.CreateInitialState(0, {11, 2, 7}, {}, {mox_hq, tc_port, scav_den});
  auto* mox = EconomyEngine::FindFaction(state, 11);
  auto* tc = EconomyEngine::FindFaction(state, 2);
  auto* scav = EconomyEngine::FindFaction(state, 7);
  NE_CHECK(mox != nullptr && tc != nullptr && scav != nullptr);
  mox->eddies = 200000;
  tc->eddies = 200000;
  scav->eddies = 200000;

  // Mox starts with 0 logistics nodes -> Supply Chokepoint active.
  NE_CHECK(mox->has_supply_chokepoint);
  NE_CHECK(!tc->has_supply_chokepoint);

  EconomyExternalContext ctx;
  const int64_t chokepoint_price =
      engine.ComputeMaterielUnitPrice(state, 11, 0, TechCategory::Weapons, 1, ctx);

  // LogisticsAccess deal fails while Neutral.
  DealRecord log_deal;
  log_deal.buyer_faction_id = 11;
  log_deal.seller_faction_id = 2;
  log_deal.good_kind = DealGoodKind::LogisticsAccess;
  log_deal.cadence = DealCadence::Weekly;
  log_deal.weeks_remaining = 4;
  {
    const auto bad = engine.ExecuteOrActivateDeal(state, log_deal, ctx, 0);
    NE_CHECK(!bad.ok);
  }

  // Upgrade Mox <-> Tyger Claws to Friendly -> LogisticsAccess succeeds and lifts chokepoint.
  ctx.SetRelation(11, 2, RelationLevel::Friendly);
  const auto good = engine.ExecuteOrActivateDeal(state, log_deal, ctx, 0);
  NE_CHECK(good.ok);
  NE_CHECK(!mox->has_supply_chokepoint);

  const int64_t normal_price =
      engine.ComputeMaterielUnitPrice(state, 11, 0, TechCategory::Weapons, 1, ctx);
  NE_CHECK(chokepoint_price > normal_price);

  // Tyger Claws owns an `arms` node -> gets production discount on Weapons.
  NE_CHECK(engine.ComputeProductionDiscount(state, 2, TechCategory::Weapons) > 0.0);
  NE_CHECK(engine.ComputeMaterielUnitPrice(state, 2, 0, TechCategory::Weapons, 1, ctx) < normal_price);

  // Hostile trade with Scavs is allowed, but penalized.
  const int64_t hostile_scav_price =
      engine.ComputeMaterielUnitPrice(state, 11, 7, TechCategory::Weapons, 1, ctx);
  NE_CHECK(hostile_scav_price > normal_price);
  const auto buy_scav =
      engine.BuyMateriel(state, 11, 7, TechCategory::Weapons, 1, 5, ctx, 100);
  NE_CHECK(buy_scav.ok);
  NE_CHECK(buy_scav.eddies_transferred == hostile_scav_price * 5);

  // One-off TitleTransfer & NodeTransfer deals.
  DealRecord title_deal;
  title_deal.buyer_faction_id = 11;
  title_deal.seller_faction_id = 7;
  title_deal.good_kind = DealGoodKind::TitleTransfer;
  title_deal.good_ref_id = 3;
  title_deal.cadence = DealCadence::OneOff;
  const auto t_res = engine.ExecuteOrActivateDeal(state, title_deal, ctx, 200);
  NE_CHECK(t_res.ok);
  NE_CHECK(EconomyEngine::FindNodeConst(state, 3)->title_faction_id == 11);
  NE_CHECK(EconomyEngine::FindNodeConst(state, 3)->controller_faction_id == 7); // Control unchanged.
}

void TestFieldedTierAllianceAndMaterielConsumption() {
  using namespace neon::sim;

  EconomyDefs defs;
  EconomyEngine engine(defs);

  std::unordered_map<int32_t, FactionTechTiers> start_tech;
  start_tech[2] = {5, 3, 2, 2, 1};  // Tyger Claws researched T5 weapons
  start_tech[20] = {5, 5, 5, 4, 5}; // Arasaka T5 across board

  auto state = engine.CreateInitialState(0, {2, 20}, start_tech, {});
  EconomyExternalContext ctx;

  // Without Arasaka alliance, Tyger Claws (non-corp) is capped at access tier 3 -> fielded 3.
  NE_CHECK(engine.ComputeFieldedTier(state, 2, TechCategory::Weapons, ctx) == 3);
  NE_CHECK(engine.ComputeFieldedTier(state, 20, TechCategory::Weapons, ctx) == 5);

  // Form alliance with Arasaka -> access rises to 5 -> fielded tier rises to 5.
  ctx.SetRelation(2, 20, RelationLevel::Allied);
  NE_CHECK(engine.ComputeFieldedTier(state, 2, TechCategory::Weapons, ctx) == 5);

  // Recompute fielded tiers on daily tick and verify event + consumption fallback.
  std::vector<EconomyEvent> evts;
  engine.StepDay(state, kSecondsPerDay, ctx, evts);
  auto* tc = EconomyEngine::FindFaction(state, 2);
  NE_CHECK(tc->fielded_tier[0] == 5);

  // Set exact stockpiles: 3 units of T5 weapons, 4 units of T3 weapons, 0 elsewhere.
  tc->materiel_stock[0] = {0, 0, 4, 0, 3};
  evts.clear();
  const auto c1 = engine.ConsumeMaterielForReplacement(state, 2, TechCategory::Weapons, 5, 1000, evts);
  NE_CHECK(c1.consumed == 5);
  NE_CHECK(c1.highest_tier_used == 5);
  NE_CHECK(c1.fell_back_to_lower_tier);
  NE_CHECK(!c1.completely_depleted);
  NE_CHECK(tc->materiel_stock[0][4] == 0); // T5 depleted
  NE_CHECK(tc->materiel_stock[0][2] == 2); // 2 consumed from T3 fallback

  bool saw_depleted = false;
  for (const auto& e : evts) {
    if (e.type == EconomyEventType::MaterielDepleted && e.primary_id == 2 && e.tertiary_id == 5) {
      saw_depleted = true;
    }
  }
  NE_CHECK(saw_depleted);
}

void TestDeficitLoyaltyDriftAndBranchBudget() {
  using namespace neon::sim;

  EconomyDefs defs;
  defs.nodes = {
      {10, NodeSize::Small, NodeType::Military, false, false, false, 1, {"protection"}, {11}},
      {11, NodeSize::VeryLarge, NodeType::Economy, true, true, true, 1, {"gambling", "hospitality"}, {10}},
  };
  EconomyEngine engine(defs);

  NodeEconomyRuntime weak_node{10, 8, 8, 0.0, 1, 20.0, 0, 0, NodeSupplyStatus::Supplied, 0};
  NodeEconomyRuntime strong_econ{11, 20, 20, 1.0, 3, 95.0, 0, 0, NodeSupplyStatus::Supplied, 0};

  auto state = engine.CreateInitialState(0, {8, 20}, {}, {weak_node, strong_econ});
  auto* wraiths = EconomyEngine::FindFaction(state, 8);
  auto* arasaka = EconomyEngine::FindFaction(state, 20);
  NE_CHECK(wraiths != nullptr && arasaka != nullptr);

  // Force deficit on Wraiths by setting high loyalty spending with 0 cash (unfunded spending
  // must NOT shield loyalty from adjacent Arasaka cultural pressure).
  wraiths->eddies = 0;
  NE_CHECK(engine.SetNodeLoyaltySpending(state, 10, 5000));

  EconomyExternalContext ctx;
  std::vector<EconomyEvent> evts;
  engine.StepDay(state, kSecondsPerDay, ctx, evts);
  engine.StepDay(state, 2 * kSecondsPerDay, ctx, evts);

  // Cash floors strictly at 0 (never negative); deficit event fired and loyalty collapsed to 0.
  NE_CHECK(wraiths->eddies == 0);
  NE_CHECK(EconomyEngine::FindNodeConst(state, 10)->loyalty == 0.0);
  bool saw_deficit = false;
  bool saw_collapse = false;
  for (const auto& e : evts) {
    if (e.type == EconomyEventType::UpkeepDeficit && e.primary_id == 8) saw_deficit = true;
    if (e.type == EconomyEventType::NodeLoyaltyCollapsed && e.primary_id == 10 && e.tertiary_id == 20) {
      saw_collapse = true;
    }
  }
  NE_CHECK(saw_deficit);
  NE_CHECK(saw_collapse);

  // Corp branch budget responds upward when Arasaka captures a node.
  const int64_t initial_sub = arasaka->current_weekly_subsidy;
  evts.clear();
  engine.OnNodeCaptured(state, 10, 8, 20, ctx, kSecondsPerDay + 100, evts);
  NE_CHECK(EconomyEngine::FindNodeConst(state, 10)->disruption_hours == 48);
  engine.StepWeek(state, kSecondsPerWeek, ctx, evts);
  NE_CHECK(arasaka->current_weekly_subsidy > initial_sub);
  NE_CHECK(arasaka->branch_performance_score > 0.0);
}

void TestMultiWeekStabilityAcrossFactions() {
  using namespace neon::sim;

  EconomyDefs defs;
  defs.nodes = {
      // Mox: 2 nodes, 0 logistics
      {1, NodeSize::VeryLarge, NodeType::Economy, true, false, true, 1, {"sex_work", "braindance"}, {2}},
      {2, NodeSize::Medium, NodeType::Tech, false, false, false, 1, {"vehicles_chop"}, {1}},
      // Biotechnica: 1 medium node + corp weekly subsidy
      {3, NodeSize::Medium, NodeType::Economy, false, true, false, 2, {"agriculture", "rnd"}, {}},
      // Tyger Claws: 3 nodes including logistics
      {4, NodeSize::Large, NodeType::Economy, true, false, false, 3, {"gambling", "hospitality"}, {5, 6}},
      {5, NodeSize::Medium, NodeType::Economy, false, true, false, 3, {"logistics"}, {4}},
      {6, NodeSize::Medium, NodeType::Tech, false, false, false, 3, {"drugs"}, {4}},
  };
  EconomyEngine engine(defs);

  std::vector<NodeEconomyRuntime> init_nodes = {
      {1, 11, 11, 1.0, 3, 85.0, 0, 0, NodeSupplyStatus::Supplied, 0},
      {2, 11, 11, 1.0, 1, 80.0, 0, 0, NodeSupplyStatus::Supplied, 0},
      {3, 23, 23, 1.0, 1, 90.0, 0, 0, NodeSupplyStatus::Supplied, 0},
      {4, 2, 2, 1.0, 2, 85.0, 0, 0, NodeSupplyStatus::Supplied, 0},
      {5, 2, 2, 1.0, 1, 85.0, 0, 0, NodeSupplyStatus::Supplied, 0},
      {6, 2, 2, 1.0, 1, 85.0, 0, 0, NodeSupplyStatus::Supplied, 0},
  };

  auto state = engine.CreateInitialState(0, {11, 23, 2}, {}, init_nodes);
  EconomyExternalContext ctx;

  // Simulate 4 full weeks (672 hours) in 1-week steps.
  for (int32_t w = 1; w <= 4; ++w) {
    const auto res = engine.AdvanceTime(state, w * kSecondsPerWeek, ctx);
    NE_CHECK(res.hours_settled == 168);
    NE_CHECK(res.days_settled == 7);
    NE_CHECK(res.weeks_settled == 1);
  }

  for (int32_t fid : {11, 23, 2}) {
    const auto* f = EconomyEngine::FindFactionConst(state, fid);
    NE_CHECK(f != nullptr);
    NE_CHECK(f->eddies > 0);
    NE_CHECK(f->weekly_ledger.size() == 4U);
    NE_CHECK(f->consecutive_deficit_days == 0);
  }
}

} // namespace

int RunEconomyTests() {
  g_econ_failures = 0;
  TestHierarchicalClock();
  TestModifierRegistry();
  TestManpowerHourlyAccrualAndPlayerWeeklySalary();
  TestSupplyChokepointDealsAndHostileTrade();
  TestFieldedTierAllianceAndMaterielConsumption();
  TestDeficitLoyaltyDriftAndBranchBudget();
  TestMultiWeekStabilityAcrossFactions();
  return g_econ_failures;
}
