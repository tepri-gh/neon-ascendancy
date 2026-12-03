#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include "market.hpp"
#include "world_sim.hpp"

namespace {

int g_mkt_failures = 0;

#define MK_CHECK(expr)                                                               \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_mkt_failures;                                                              \
      return;                                                                        \
    }                                                                                \
  } while (0)

constexpr int32_t kMonday0800 = 8 * 3600;
constexpr int32_t kMonday0930 = 9 * 3600 + 30 * 60;
constexpr int32_t kMonday1000 = 10 * 3600;
constexpr int32_t kMonday1100 = 11 * 3600;
constexpr int32_t kMonday1600 = 16 * 3600;
constexpr int32_t kSaturday1100 = 5 * 86400 + 11 * 3600;

void TestNyseHoursAndMarketOnOpenQueuing() {
  using namespace neon::sim;

  MarketEngine eng;
  auto st = eng.CreateInitialState(1337ULL);

  // Verify default roster: 5 Megacorps + 10 Gang Fronts + 9 Secondary/External = 24 tickers.
  MK_CHECK(st.tickers.size() == 24U);
  MK_CHECK(MarketEngine::FindTickerConst(st, "ARSK") != nullptr);
  MK_CHECK(MarketEngine::FindTickerConst(st, "KROG") != nullptr);
  MK_CHECK(MarketEngine::FindTickerConst(st, "KROG")->linked_faction_id == 2); // Tyger Claws front
  MK_CHECK(MarketEngine::FindTickerConst(st, "KROG")->display_name.find("Tyger") == std::string::npos);
  MK_CHECK(MarketEngine::FindTickerConst(st, "NGTCP") != nullptr);
  MK_CHECK(MarketEngine::FindTickerConst(st, "SOVO") != nullptr);
  MK_CHECK(MarketEngine::FindTickerByFactionConst(st, kMarketScavFactionId) == nullptr);

  const double start_arsk = MarketEngine::FindTickerConst(st, "ARSK")->price;

  // Outside trading hours (Saturday 11:00 and Monday 08:00): prices freeze, orders queue for 09:30.
  std::vector<MarketEvent> evs;
  eng.StepHour(st, kSaturday1100, evs);
  eng.StepHour(st, kMonday0800, evs);
  MK_CHECK(std::abs(MarketEngine::FindTickerConst(st, "ARSK")->price - start_arsk) < 1e-9);

  // Overnight shock queues into pending_overnight_shock_bp without mutating price yet.
  eng.ApplyTickerShock(
      st, "ARSK", -1000, NewsCategory::NightCityConflict,
      "Overnight Raid Hits Arasaka Waterfront", "Warehouse fire reported before market open.",
      kMonday0800, evs);
  MK_CHECK(std::abs(MarketEngine::FindTickerConst(st, "ARSK")->price - start_arsk) < 1e-9);
  MK_CHECK(MarketEngine::FindTickerConst(st, "ARSK")->pending_overnight_shock_bp == -1000);

  // Market-On-Open order placed at 08:00 queues cleanly.
  const auto qres = eng.PlaceOrder(
      st, kPlayerTraderId, "ARSK", OrderSide::BuyLong, 10, 50000, false, kMonday0800);
  MK_CHECK(qres.ok && qres.queued_for_open);
  MK_CHECK(st.queued_orders.size() == 1U);

  // At Monday 09:30 (StepDay): overnight shock applies (-10% gap), MOO order fills at gap price.
  MarketExternalContext ctx;
  ctx.trader_cash[kPlayerTraderId] = 50000;
  evs.clear();
  eng.StepDay(st, kMonday0930, ctx, evs);

  const double gap_price = start_arsk * 0.90;
  MK_CHECK(std::abs(MarketEngine::FindTickerConst(st, "ARSK")->open_price - gap_price) < 1e-6);
  MK_CHECK(MarketEngine::FindTickerConst(st, "ARSK")->pending_overnight_shock_bp == 0);
  MK_CHECK(st.queued_orders.empty());

  const auto* pos = MarketEngine::FindPositionConst(st, kPlayerTraderId, "ARSK");
  MK_CHECK(pos != nullptr && pos->shares == 10);
  MK_CHECK(std::abs(pos->avg_entry_price - gap_price) < 1e-2);

  // Intraday order at 11:00 executes immediately (not queued).
  const auto live_res = eng.PlaceOrder(
      st, kPlayerTraderId, "ARSK", OrderSide::SellLong, 4, 10000, false, kMonday1100);
  MK_CHECK(live_res.ok && !live_res.queued_for_open && live_res.cash_delta > 0);
  MK_CHECK(MarketEngine::FindPositionConst(st, kPlayerTraderId, "ARSK")->shares == 6);

  // Closing bell at 16:00 records daily close_history and emits MarketClosed.
  evs.clear();
  eng.StepHour(st, kMonday1600, evs);
  bool saw_close = false;
  for (const auto& e : evs) {
    if (e.type == MarketEventType::MarketClosed) saw_close = true;
  }
  MK_CHECK(saw_close);
  MK_CHECK(MarketEngine::FindTickerConst(st, "ARSK")->close_history.size() == 1U);
}

neon::sim::WorldSimDefs MakeMinimalMarketWorldDefs() {
  using namespace neon::sim;
  WorldSimDefs defs;
  defs.territory.sub_districts = {{1, "watson_core", 1, 8}};
  defs.territory.nodes = {
      {1, "arasaka_tower", NodeSize::Medium, NodeType::Economy, true, true, false, false, 1, 5, 0, 0, 0, 20, 20, false},
      {2, "militech_depot", NodeSize::Medium, NodeType::Espionage, true, false, false, false, 1, 5, 100, 0, 0, 21, 21, false},
      {3, "tyger_kabuki", NodeSize::Medium, NodeType::Economy, false, false, false, false, 1, 2, 200, 0, 0, 2, 2, false},
      {4, "scav_haunt", NodeSize::Small, NodeType::Military, false, false, false, false, 1, 1, 300, 0, 0, 7, 0, false},
  };
  defs.territory.links = {{1, 2, 100.0, false}, {2, 3, 100.0, false}, {3, 4, 100.0, false}};
  defs.economy.nodes = {
      {1, NodeSize::Medium, NodeType::Economy, true, true, false, 1, {"finance"}, {2}},
      {2, NodeSize::Medium, NodeType::Espionage, true, false, false, 1, {"black_ops"}, {1, 3}},
      {3, NodeSize::Medium, NodeType::Economy, false, false, false, 1, {"nightlife"}, {2, 4}},
      {4, NodeSize::Small, NodeType::Military, false, false, false, 1, {"scavenging"}, {3}},
  };
  return defs;
}

neon::sim::WorldSimState MakeMinimalMarketWorldState(
    const neon::sim::WorldSimEngine& sim, int32_t start_sec) {
  using namespace neon::sim;
  auto mk_fac = [](int32_t id, const char* name, FactionArchetype arch) {
    FactionPolitics f;
    f.faction_id = id;
    f.kind = FactionKind::Territorial;
    f.archetype = arch;
    f.original_display_name = name;
    f.display_name = name;
    f.leader_person_id = id * 100 + 1;
    f.leading_bloc_id = id * 10 + 1;
    return f;
  };
  std::vector<FactionPolitics> facs = {
      mk_fac(20, "Arasaka", FactionArchetype::Corporation),
      mk_fac(21, "Militech", FactionArchetype::Corporation),
      mk_fac(2, "Tyger Claws", FactionArchetype::Syndicate),
      mk_fac(7, "Scavengers", FactionArchetype::Special),
  };
  std::vector<BlocRuntime> blocs;
  for (const auto& f : facs) {
    BlocRuntime b;
    b.bloc_id = f.leading_bloc_id;
    b.faction_id = f.faction_id;
    b.display_name = f.display_name + " Core";
    b.leader_person_id = f.leader_person_id;
    b.satisfaction = 80.0;
    blocs.push_back(b);
  }
  std::unordered_map<int32_t, FactionTechTiers> tech;
  return sim.CreateInitialState(9001ULL, start_sec, facs, blocs, {}, tech);
}

void TestDissidentAndScavTradingRejection() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeMinimalMarketWorldDefs());
  auto st = MakeMinimalMarketWorldState(sim, kMonday1000);
  EconomyEngine::FindFaction(st.economy, 7)->eddies = 250000;

  WorldSimStepResult step_out;
  // 1. Scavs cannot trade stocks.
  MK_CHECK(!sim.IsMarketTraderEligible(st, kMarketScavFactionId));
  const auto scav_res = sim.PlaceMarketOrder(
      st, kMarketScavFactionId, "ARSK", OrderSide::BuyLong, 10, kMonday1000, step_out);
  MK_CHECK(!scav_res.ok);

  // 2. Civil-war dissident faction (no registered faction or ticker) cannot trade stocks.
  const int32_t dissident_virtual_id = -2;
  const int32_t unlisted_splinter_id = 999;
  MK_CHECK(!sim.IsMarketTraderEligible(st, dissident_virtual_id));
  MK_CHECK(!sim.IsMarketTraderEligible(st, unlisted_splinter_id));
  const auto diss_res = sim.PlaceMarketOrder(
      st, unlisted_splinter_id, "ARSK", OrderSide::BuyLong, 5, kMonday1000, step_out);
  MK_CHECK(!diss_res.ok);

  // 3. Faction currently in active civil war is marked ineligible in BuildMarketContext.
  PoliticsEngine::FindFaction(st.politics, 2)->civil_war_active = true;
  const auto mkctx = sim.BuildMarketContext(st);
  MK_CHECK(mkctx.ineligible_traders.count(2) == 1U);
  MK_CHECK(mkctx.ineligible_traders.count(kMarketScavFactionId) == 1U);
}

void TestShortSellingScandalProfitAndMarginCall() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeMinimalMarketWorldDefs());
  auto st = MakeMinimalMarketWorldState(sim, kMonday1000);

  // Fund V's real wallet and Militech's espionage treasury/intel.
  int64_t wallet = 100000;
  auto* mil = EconomyEngine::FindFaction(st.economy, 21);
  mil->eddies = 100000;
  mil->intel = 200.0;

  WorldSimStepResult out;
  const double pre_arsk = MarketEngine::FindTickerConst(st.market, "ARSK")->price;

  // 1. V shorts 100 shares of ARSK during Regular Open (locks 50% collateral).
  const auto sh_res = sim.PlaceMarketOrder(
      st, kPlayerTraderId, "ARSK", OrderSide::OpenShort, 100, kMonday1000, out, wallet);
  MK_CHECK(sh_res.ok && !sh_res.queued_for_open);
  wallet += sh_res.cash_delta;
  MK_CHECK(wallet < 100000);

  // 2. Militech launches LeakScandal against Arasaka (faction 20) and resolves it as in-world hit.
  CovertOpRequest req;
  req.kind = CovertOpKind::LeakScandal;
  req.sponsor_faction_id = 21;
  req.target_faction_id = 20;
  req.target_party = CityParty::ProCorp;
  req.in_world_player_contract = true;
  const auto launch = sim.LaunchCovertOp(st, req, kMonday1000, out);
  MK_CHECK(launch.ok);
  MK_CHECK(sim.ResolveInWorldCovertOp(st, launch.op_id, true, false, kMonday1000, out));

  // Verify ARSK crashed -8% and a scandal news item was published!
  const double post_arsk = MarketEngine::FindTickerConst(st.market, "ARSK")->price;
  MK_CHECK(post_arsk < pre_arsk * 0.93);
  bool saw_leak_news = false;
  for (const auto& n : st.market.news_feed) {
    if (n.category == NewsCategory::EspionageLeak && n.linked_symbol == "ARSK") {
      saw_leak_news = true;
    }
  }
  MK_CHECK(saw_leak_news);

  // 3. V covers the short after the scandal crash -> net profit!
  const auto cov = sim.PlaceMarketOrder(
      st, kPlayerTraderId, "ARSK", OrderSide::CoverShort, 100, kMonday1000, out, wallet);
  MK_CHECK(cov.ok);
  wallet += cov.cash_delta;
  MK_CHECK(wallet > 100000);

  // 4. Short margin-call auto-liquidation when share price rallies +60%.
  const auto sh2 = sim.PlaceMarketOrder(
      st, kPlayerTraderId, "MLTC", OrderSide::OpenShort, 50, kMonday1000, out, wallet);
  MK_CHECK(sh2.ok);
  std::vector<MarketEvent> mke;
  sim.Market().ApplyTickerShock(
      st.market, "MLTC", 3000, NewsCategory::CorporateEarnings,
      "Militech Wins NUSA Megacontract", "Defense order book doubles.", kMonday1000, mke);
  sim.Market().ApplyTickerShock(
      st.market, "MLTC", 3000, NewsCategory::CorporateEarnings,
      "Militech Raises Full-Year Guidance", "Shares surge past record highs.", kMonday1000, mke);
  // StepHour at 11:00 checks short margin calls and auto-liquidates the wiped-out short.
  const auto step_res = sim.AdvanceTime(st, kMonday1100);
  bool saw_margin_call = false;
  int64_t margin_refund = 0;
  for (const auto& e : step_res.market_events) {
    if (e.type == MarketEventType::ShortMarginCalled && e.symbol == "MLTC") {
      saw_margin_call = true;
      margin_refund += e.amount;
    }
  }
  MK_CHECK(saw_margin_call);
  MK_CHECK(MarketEngine::FindPositionConst(st.market, kPlayerTraderId, "MLTC") == nullptr);
  // The margin-call refund is asynchronous: it waits in the settlement ledger for V's wallet.
  MK_CHECK(margin_refund >= 0);
  MK_CHECK(st.market.player_pending_cash_settlement == margin_refund);
}

void TestAiCorpAndGangTradingAndWeeklyDividends() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeMinimalMarketWorldDefs());
  // Start Monday 08:00, then advance past Monday 09:30 so Daily StepDay triggers AI trading pass.
  auto st = MakeMinimalMarketWorldState(sim, kMonday0800);

  auto* arsk_ef = EconomyEngine::FindFaction(st.economy, 20);
  auto* tyger_ef = EconomyEngine::FindFaction(st.economy, 2);
  auto* scav_ef = EconomyEngine::FindFaction(st.economy, 7);
  arsk_ef->eddies = 200000;
  tyger_ef->eddies = 200000;
  scav_ef->eddies = 500000;

  // Make SOVO strongly undervalued (price = 80% of fundamental) so AI buys it.
  auto* sovo = MarketEngine::FindTicker(st.market, "SOVO");
  MK_CHECK(sovo != nullptr);
  sovo->price = sovo->fundamental_value * 0.80;

  const auto mon_open = sim.AdvanceTime(st, kMonday0930);
  MK_CHECK(mon_open.days_settled == 1);

  // Both Arasaka (Megacorp) and Tyger Claws (Gang) must have bought SOVO; Scavs must NOT!
  const auto* arsk_pos = MarketEngine::FindPositionConst(st.market, 20, "SOVO");
  const auto* tyger_pos = MarketEngine::FindPositionConst(st.market, 2, "SOVO");
  const auto* scav_pos = MarketEngine::FindPositionConst(st.market, 7, "SOVO");
  MK_CHECK(arsk_pos != nullptr && arsk_pos->shares > 0);
  MK_CHECK(tyger_pos != nullptr && tyger_pos->shares > 0);
  MK_CHECK(scav_pos == nullptr);
  MK_CHECK(arsk_ef->eddies < 200000);
  MK_CHECK(tyger_ef->eddies < 200000);

  // Now push SOVO above fundamental * 1.25 and advance to Tuesday 09:30 -> AI takes profit!
  const int32_t arsk_shares_before = arsk_pos->shares;
  sovo->price = sovo->fundamental_value * 1.25;
  const auto tue_open = sim.AdvanceTime(st, kMonday0930 + 86400);
  MK_CHECK(tue_open.days_settled == 1);
  const auto* arsk_pos_after = MarketEngine::FindPositionConst(st.market, 20, "SOVO");
  MK_CHECK(arsk_pos_after == nullptr || arsk_pos_after->shares < arsk_shares_before);

  // Weekly settlement pays dividends to long holders and charges short borrow fee only from collateral.
  WorldSimStepResult tmp_out;
  MK_CHECK(sim.PlaceMarketOrder(st, kPlayerTraderId, "KROG", OrderSide::OpenShort, 20,
                                kMonday0930 + 86400 + 3600, tmp_out, 50000)
               .ok);
  const int64_t settlement_before_week = st.market.player_pending_cash_settlement;
  const int64_t collat_before_week =
      MarketEngine::FindPositionConst(st.market, kPlayerTraderId, "KROG")->posted_collateral;

  const auto week_res = sim.AdvanceTime(st, kMonday0930 + 7 * 86400);
  MK_CHECK(week_res.weeks_settled >= 1);
  bool saw_div = false;
  bool saw_borrow = false;
  for (const auto& e : week_res.market_events) {
    if (e.type == MarketEventType::DividendPaid) saw_div = true;
    if (e.type == MarketEventType::ShortBorrowFeeCharged && e.primary_id == kPlayerTraderId) {
      saw_borrow = true;
    }
  }
  MK_CHECK(saw_div);
  MK_CHECK(saw_borrow);
  // Short borrow fee came out of posted_collateral, NOT double-deducted from player liquid wallet!
  if (const auto* krog_pos = MarketEngine::FindPositionConst(st.market, kPlayerTraderId, "KROG");
      krog_pos != nullptr) {
    MK_CHECK(krog_pos->posted_collateral < collat_before_week);
  }
  MK_CHECK(st.market.player_pending_cash_settlement >= settlement_before_week);
}

void TestNewsFeedCapAndDeterminism() {
  using namespace neon::sim;

  MarketEngine eng;
  auto st_a = eng.CreateInitialState(424242ULL);
  auto st_b = eng.CreateInitialState(424242ULL);

  std::vector<MarketEvent> ev_a;
  std::vector<MarketEvent> ev_b;
  for (int i = 0; i < 80; ++i) {
    const std::string hl = "Night City Bulletin #" + std::to_string(i);
    eng.PublishNews(st_a, NewsCategory::GlobalMacro, "SOVO", 0, hl, "Summary", 100, i * 60, ev_a);
    eng.PublishNews(st_b, NewsCategory::GlobalMacro, "SOVO", 0, hl, "Summary", 100, i * 60, ev_b);
  }
  MK_CHECK(st_a.news_feed.size() == eng.Tunables().max_news_items);
  MK_CHECK(st_a.news_feed.back().headline == "Night City Bulletin #79");
  MK_CHECK(st_a.news_feed.front().headline == "Night City Bulletin #16");

  // Run 5 days of hourly + daily ticks on both states and assert byte-identical prices.
  MarketExternalContext ctx;
  for (int day = 0; day < 5; ++day) {
    const int32_t open_t = day * 86400 + kMonday0930;
    eng.StepDay(st_a, open_t, ctx, ev_a);
    eng.StepDay(st_b, open_t, ctx, ev_b);
    for (int hr = 10; hr <= 16; ++hr) {
      const int32_t t = day * 86400 + hr * 3600;
      eng.StepHour(st_a, t, ev_a);
      eng.StepHour(st_b, t, ev_b);
    }
  }
  MK_CHECK(st_a.tickers.size() == st_b.tickers.size());
  for (size_t i = 0; i < st_a.tickers.size(); ++i) {
    MK_CHECK(std::abs(st_a.tickers[i].price - st_b.tickers[i].price) < 1e-12);
    MK_CHECK(st_a.tickers[i].close_history.size() == 5U);
  }
}

// --- Real-wallet synchronization: V's inventory eddies are the only market cash. ---

void TestImmediateOrdersSettleAgainstRealWallet() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeMinimalMarketWorldDefs());
  auto st = MakeMinimalMarketWorldState(sim, kMonday1000);
  // Unclaimed salary must never fund trades.
  st.economy.player.pending_wallet_payout = 1000000;
  WorldSimStepResult out;

  const double arsk = MarketEngine::FindTickerConst(st.market, "ARSK")->price;
  const int64_t cost = static_cast<int64_t>(std::llround(arsk * 10.0));

  // 1. An empty real wallet rejects the buy, whatever the unclaimed payout.
  const auto broke = sim.PlaceMarketOrder(st, kPlayerTraderId, "ARSK", OrderSide::BuyLong, 10,
                                          kMonday1000, out, 0);
  MK_CHECK(!broke.ok && broke.cash_delta == 0);

  // 2. One eddie short of the cost rejects the buy and leaves no position behind.
  const auto short_one = sim.PlaceMarketOrder(st, kPlayerTraderId, "ARSK", OrderSide::BuyLong, 10,
                                              kMonday1000, out, cost - 1);
  MK_CHECK(!short_one.ok && short_one.cash_delta == 0);
  MK_CHECK(MarketEngine::FindPositionConst(st.market, kPlayerTraderId, "ARSK") == nullptr);

  // 3. Exact cash fills: the debit is returned for the caller to take from the real wallet.
  int64_t wallet = cost;
  const auto buy = sim.PlaceMarketOrder(st, kPlayerTraderId, "ARSK", OrderSide::BuyLong, 10,
                                        kMonday1000, out, wallet);
  MK_CHECK(buy.ok && !buy.queued_for_open);
  MK_CHECK(buy.cash_delta == -cost);
  wallet += buy.cash_delta;
  MK_CHECK(wallet == 0);
  MK_CHECK(MarketEngine::FindPositionConst(st.market, kPlayerTraderId, "ARSK")->shares == 10);

  // 4. Selling credits the exact proceeds; nothing is parked in a ledger or the salary queue.
  const auto sell = sim.PlaceMarketOrder(st, kPlayerTraderId, "ARSK", OrderSide::SellLong, 10,
                                         kMonday1000, out, wallet);
  MK_CHECK(sell.ok && sell.cash_delta == cost);
  wallet += sell.cash_delta;
  MK_CHECK(wallet == cost);
  MK_CHECK(MarketEngine::FindPositionConst(st.market, kPlayerTraderId, "ARSK") == nullptr);
  MK_CHECK(st.market.player_pending_cash_settlement == 0);
  MK_CHECK(st.economy.player.pending_wallet_payout == 1000000);
}

void TestShortMarginDebitAndCoverCredit() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeMinimalMarketWorldDefs());
  auto st = MakeMinimalMarketWorldState(sim, kMonday1000);
  WorldSimStepResult out;

  const double entry = MarketEngine::FindTickerConst(st.market, "KROG")->price;
  const int64_t notional = static_cast<int64_t>(std::llround(entry * 100.0));
  const int64_t margin = static_cast<int64_t>(std::llround(
      static_cast<double>(notional) * sim.Market().Tunables().short_initial_margin_ratio));

  // Margin above the real wallet is rejected.
  MK_CHECK(!sim.PlaceMarketOrder(st, kPlayerTraderId, "KROG", OrderSide::OpenShort, 100,
                                 kMonday1000, out, margin - 1)
                .ok);

  int64_t wallet = margin;
  const auto open = sim.PlaceMarketOrder(st, kPlayerTraderId, "KROG", OrderSide::OpenShort, 100,
                                         kMonday1000, out, wallet);
  MK_CHECK(open.ok && open.cash_delta == -margin);
  wallet += open.cash_delta;
  MK_CHECK(wallet == 0);
  MK_CHECK(MarketEngine::FindPositionConst(st.market, kPlayerTraderId, "KROG")->posted_collateral ==
           margin);

  // Price falls 10%: covering returns the collateral plus the short profit.
  std::vector<MarketEvent> mke;
  sim.Market().ApplyTickerShock(st.market, "KROG", -1000, NewsCategory::NightCityConflict, "", "",
                                kMonday1000, mke);
  const double exit = MarketEngine::FindTickerConst(st.market, "KROG")->price;
  const int64_t expected =
      margin + static_cast<int64_t>(std::llround((entry - exit) * 100.0));
  const auto cover = sim.PlaceMarketOrder(st, kPlayerTraderId, "KROG", OrderSide::CoverShort, 100,
                                          kMonday1000, out, wallet);
  MK_CHECK(cover.ok && cover.cash_delta == expected);
  wallet += cover.cash_delta;
  MK_CHECK(wallet > margin);
  MK_CHECK(MarketEngine::FindPositionConst(st.market, kPlayerTraderId, "KROG") == nullptr);
  MK_CHECK(st.market.player_pending_cash_settlement == 0);
}

void TestQueuedOrdersEscrowAndSettleAtOpen() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeMinimalMarketWorldDefs());
  auto st = MakeMinimalMarketWorldState(sim, kMonday0800);
  WorldSimStepResult out;
  const double buffer = 1.0 + sim.Market().Tunables().queued_order_escrow_buffer;

  const double arsk = MarketEngine::FindTickerConst(st.market, "ARSK")->price;
  const double mltc = MarketEngine::FindTickerConst(st.market, "MLTC")->price;
  const double krog = MarketEngine::FindTickerConst(st.market, "KROG")->price;
  const int64_t arsk_escrow = static_cast<int64_t>(std::llround(arsk * 10.0 * buffer));
  const int64_t mltc_escrow = static_cast<int64_t>(std::llround(mltc * 10.0 * buffer));
  const int64_t krog_escrow = static_cast<int64_t>(std::llround(
      krog * 20.0 * sim.Market().Tunables().short_initial_margin_ratio * buffer));

  // 1. Escrow above the real wallet is rejected, and nothing queues.
  MK_CHECK(!sim.PlaceMarketOrder(st, kPlayerTraderId, "ARSK", OrderSide::BuyLong, 10, kMonday0800,
                                 out, arsk_escrow - 1)
                .ok);
  MK_CHECK(st.market.queued_orders.empty());

  // 2. Queued buys and short opens take their escrow from the wallet immediately, so the same
  //    eddies cannot back a second order.
  int64_t wallet = arsk_escrow + mltc_escrow + krog_escrow;
  const auto q1 = sim.PlaceMarketOrder(st, kPlayerTraderId, "ARSK", OrderSide::BuyLong, 10,
                                       kMonday0800, out, wallet);
  MK_CHECK(q1.ok && q1.queued_for_open && q1.cash_delta == -arsk_escrow);
  wallet += q1.cash_delta;
  const auto q2 = sim.PlaceMarketOrder(st, kPlayerTraderId, "MLTC", OrderSide::BuyLong, 10,
                                       kMonday0800, out, wallet);
  MK_CHECK(q2.ok && q2.cash_delta == -mltc_escrow);
  wallet += q2.cash_delta;
  const auto q3 = sim.PlaceMarketOrder(st, kPlayerTraderId, "KROG", OrderSide::OpenShort, 20,
                                       kMonday0800, out, wallet);
  MK_CHECK(q3.ok && q3.cash_delta == -krog_escrow);
  wallet += q3.cash_delta;
  MK_CHECK(wallet == 0);
  MK_CHECK(!sim.PlaceMarketOrder(st, kPlayerTraderId, "ARSK", OrderSide::BuyLong, 1, kMonday0800,
                                 out, wallet)
                .ok);
  MK_CHECK(MarketEngine::ComputeTraderEscrow(st.market, kPlayerTraderId) ==
           arsk_escrow + mltc_escrow + krog_escrow);

  // 3. Queued sells need held shares not already promised to another queued sell.
  MK_CHECK(!sim.PlaceMarketOrder(st, kPlayerTraderId, "ARSK", OrderSide::SellLong, 1, kMonday0800,
                                 out, wallet)
                .ok);
  MK_CHECK(st.market.queued_orders.size() == 3U);

  // 4. Overnight: ARSK gaps down 10% (fills cheaper), MLTC gaps up 30% (beyond its escrow).
  std::vector<MarketEvent> mke;
  sim.Market().ApplyTickerShock(st.market, "ARSK", -1000, NewsCategory::NightCityConflict, "", "",
                                kMonday0800, mke);
  sim.Market().ApplyTickerShock(st.market, "MLTC", 3000, NewsCategory::CorporateEarnings, "", "",
                                kMonday0800, mke);
  MK_CHECK(st.market.player_pending_cash_settlement == 0);

  const auto open = sim.AdvanceTime(st, kMonday0930);
  MK_CHECK(open.days_settled == 1);
  MK_CHECK(st.market.queued_orders.empty());
  MK_CHECK(MarketEngine::ComputeTraderEscrow(st.market, kPlayerTraderId) == 0);

  int64_t released = 0;
  int64_t filled = 0;
  bool mltc_filled = false;
  for (const auto& e : open.market_events) {
    if (e.primary_id != kPlayerTraderId) continue;
    if (e.type == MarketEventType::EscrowReleased) released += e.amount;
    if (e.type == MarketEventType::OrderFilled) {
      filled += e.amount;
      if (e.symbol == "MLTC") mltc_filled = true;
    }
  }
  MK_CHECK(released == arsk_escrow + mltc_escrow + krog_escrow);
  MK_CHECK(!mltc_filled); // Gap above escrow cancels the order and refunds it in full.
  MK_CHECK(MarketEngine::FindPositionConst(st.market, kPlayerTraderId, "MLTC") == nullptr);
  MK_CHECK(MarketEngine::FindPositionConst(st.market, kPlayerTraderId, "ARSK")->shares == 10);
  MK_CHECK(MarketEngine::FindPositionConst(st.market, kPlayerTraderId, "KROG")->shares == -20);

  // ARSK filled at the gap price; its unused escrow plus MLTC's full escrow wait in the ledger.
  const double arsk_open = MarketEngine::FindTickerConst(st.market, "ARSK")->open_price;
  const int64_t arsk_cost = static_cast<int64_t>(std::llround(arsk_open * 10.0));
  MK_CHECK(arsk_cost < arsk_escrow);
  MK_CHECK(filled < 0);
  MK_CHECK(st.market.player_pending_cash_settlement == released + filled);
  MK_CHECK(st.market.player_pending_cash_settlement >= mltc_escrow + (arsk_escrow - arsk_cost));

  // Draining hands the credit over exactly once.
  const int64_t ledger = st.market.player_pending_cash_settlement;
  MK_CHECK(sim.DrainPlayerMarketSettlement(st) == ledger);
  MK_CHECK(sim.DrainPlayerMarketSettlement(st) == 0);
}

void TestDividendsAccrueToSettlementAndDrainOnce() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeMinimalMarketWorldDefs());
  auto st = MakeMinimalMarketWorldState(sim, kMonday1000);
  WorldSimStepResult out;
  const int64_t salary_queue = st.economy.player.pending_wallet_payout;

  MK_CHECK(sim.PlaceMarketOrder(st, kPlayerTraderId, "ARSK", OrderSide::BuyLong, 50, kMonday1000,
                                out, 100000)
               .ok);
  MK_CHECK(st.market.player_pending_cash_settlement == 0);

  const auto week = sim.AdvanceTime(st, kMonday0930 + 7 * 86400);
  MK_CHECK(week.weeks_settled >= 1);
  int64_t dividends = 0;
  int64_t other_cash = 0;
  for (const auto& e : week.market_events) {
    if (e.primary_id != kPlayerTraderId) continue;
    if (e.type == MarketEventType::DividendPaid) {
      dividends += e.amount;
    } else if (e.type == MarketEventType::ShortMarginCalled ||
               e.type == MarketEventType::EscrowReleased ||
               e.type == MarketEventType::OrderFilled) {
      other_cash += e.amount;
    }
  }
  MK_CHECK(dividends > 0);
  MK_CHECK(other_cash == 0);
  MK_CHECK(st.market.player_pending_cash_settlement == dividends);
  // Market cash never leaks into the salary payout queue.
  MK_CHECK(st.economy.player.pending_wallet_payout == salary_queue);

  MK_CHECK(sim.DrainPlayerMarketSettlement(st) == dividends);
  MK_CHECK(st.market.player_pending_cash_settlement == 0);
  MK_CHECK(sim.DrainPlayerMarketSettlement(st) == 0);
}

} // namespace

int RunMarketTests() {
  g_mkt_failures = 0;
  TestNyseHoursAndMarketOnOpenQueuing();
  TestDissidentAndScavTradingRejection();
  TestShortSellingScandalProfitAndMarginCall();
  TestAiCorpAndGangTradingAndWeeklyDividends();
  TestNewsFeedCapAndDeterminism();
  TestImmediateOrdersSettleAgainstRealWallet();
  TestShortMarginDebitAndCoverCredit();
  TestQueuedOrdersEscrowAndSettleAtOpen();
  TestDividendsAccrueToSettlementAndDrainOnce();
  if (g_mkt_failures == 0) {
    std::cout << "Market & News Feed tests passed.\n";
  }
  return g_mkt_failures;
}
