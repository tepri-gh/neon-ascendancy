#include "market.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace neon::sim {

namespace {

uint64_t SplitMix64(uint64_t x) {
  x += 0x9E3779B97F4A7C15ULL;
  x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
  x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31U);
}

int32_t FloorDiv(int32_t a, int32_t b) {
  int32_t q = a / b;
  const int32_t r = a % b;
  if (r != 0 && ((r < 0) != (b < 0))) {
    --q;
  }
  return q;
}

bool IsWeekday(int32_t game_seconds) {
  int32_t dow = FloorDiv(game_seconds, kSecondsPerDay) % kDaysPerWeek;
  if (dow < 0) {
    dow += kDaysPerWeek;
  }
  return dow < 5; // Mon..Fri
}

struct GlobalHeadlineTemplate {
  const char* symbol;
  const char* headline;
  const char* summary;
  int32_t shock_bp;
};

constexpr std::array<GlobalHeadlineTemplate, 10> kGlobalNewsTemplates = {{
    {"SOVO", "SovOil Expands Pacific CHOOH2 Tanker Corridor",
     "Global shipping desks report higher Pacific fuel quotas lifting SovOil margins.", 320},
    {"SOVO", "Sabotage Halts SovOil Off-Shore Rig in Sea of Japan",
     "Unclaimed blast forces temporary refinery shutdown across East Asian supply lines.", -380},
    {"ORBA", "Orbital Air Clears Crystal Palace Luxury Shuttle Expansion",
     "Morro Rock spaceport bookings surge ahead of quarterly tourism window.", 350},
    {"ORBA", "Solar Storm Grounds Orbital Air LEO Flights for 48 Hours",
     "Insurance liabilities weigh on orbital carrier shares.", -310},
    {"NGTCP", "Night Corp Secures Municipal Maglev Infrastructure Contract",
     "City Hall infrastructure committee signs off on multi-year transit expansion.", 290},
    {"TRMA", "Trauma Team Reports Record Platinum Coverage Renewals",
     "Rising Night City street violence drives high-margin corporate medical signups.", 340},
    {"KIRO", "Kiroshi Optics Unveils Gen-5 Mk.IV Smart-Link Kiroshis",
     "Strong preorder demand across Westbrook and Europe lifts optical cyberware guidance.", 280},
    {"ZETA", "Zetatech Drone Firmware Recall Hits Commercial Fleet",
     "Minor telemetry flaw triggers costly patch cycle for urban security units.", -290},
    {"NTWT", "NetWatch Thwarts Major Blackwall Breach Attempt",
     "Global corporate boards expand NetWatch security retainers following close call.", 260},
    {"KEND", "Kendachi Mono-Blade Export Tariffs Tightened in NUSA",
     "Cross-border trade friction trims quarterly arms shipment forecasts.", -250},
}};

} // namespace

const char* TickerKindName(TickerKind kind) {
  switch (kind) {
    case TickerKind::Megacorp:
      return "megacorp";
    case TickerKind::GangFront:
      return "gang_front";
    case TickerKind::SecondaryCity:
      return "secondary_city";
    case TickerKind::ExternalGlobal:
      return "external_global";
    case TickerKind::PlayerCorp:
      return "player_corp";
  }
  return "megacorp";
}

const char* NewsCategoryName(NewsCategory cat) {
  switch (cat) {
    case NewsCategory::NightCityConflict:
      return "night_city_conflict";
    case NewsCategory::CityHallPolitics:
      return "city_hall_politics";
    case NewsCategory::CorporateEarnings:
      return "corporate_earnings";
    case NewsCategory::EspionageLeak:
      return "espionage_leak";
    case NewsCategory::GlobalMacro:
      return "global_macro";
  }
  return "global_macro";
}

MarketTunables DefaultMarketTunables() {
  return MarketTunables{};
}

std::vector<MarketTicker> DefaultNightCityTickers() {
  auto mk = [](std::string sym, std::string name, int32_t fid, TickerKind kind, double price,
               double vol) -> MarketTicker {
    MarketTicker t;
    t.symbol = std::move(sym);
    t.display_name = std::move(name);
    t.linked_faction_id = fid;
    t.kind = kind;
    t.price = price;
    t.open_price = price;
    t.prev_close = price;
    t.fundamental_value = price;
    t.volatility = vol;
    t.weekly_dividend_yield = (kind == TickerKind::Megacorp) ? 0.008 : 0.004;
    return t;
  };

  return {
      // 5 Core Territorial Megacorps
      mk("ARSK", "Arasaka Corp", 20, TickerKind::Megacorp, 420.0, 1.0),
      mk("MLTC", "Militech International", 21, TickerKind::Megacorp, 385.0, 1.0),
      mk("KTAO", "Kang Tao", 22, TickerKind::Megacorp, 290.0, 1.1),
      mk("BIOT", "Biotechnica", 23, TickerKind::Megacorp, 245.0, 0.9),
      mk("PTRC", "Petrochem", 43, TickerKind::Megacorp, 310.0, 0.95),

      // 10 Gang Shell-Holding Fronts (commercial fronts, never raw gang names)
      mk("KROG", "Kurogane Hospitality & Holdings", 2, TickerKind::GangFront, 92.0, 1.3),
      mk("HWDL", "Heywood Commercial Logistics", 3, TickerKind::GangFront, 74.0, 1.25),
      mk("NRTH", "Northside Salvage & Chrome", 1, TickerKind::GangFront, 62.0, 1.5),
      mk("SDVS", "Santo Domingo Veterans Security", 4, TickerKind::GangFront, 68.0, 1.3),
      mk("PCFD", "Pacifica Data Relay Co.", 5, TickerKind::GangFront, 84.0, 1.45),
      mk("APXB", "Apex Biopharma & Athletics", 6, TickerKind::GangFront, 58.0, 1.35),
      mk("RDHL", "Redlands Freight & Salvage", 8, TickerKind::GangFront, 46.0, 1.5),
      mk("BDLC", "Badlands Solar & Transit Co-op", 9, TickerKind::GangFront, 54.0, 1.2),
      mk("DGTW", "Dogtown Heavy Logistics LLC", 10, TickerKind::GangFront, 88.0, 1.4),
      mk("LZME", "Lizzie's Media & Entertainment", 11, TickerKind::GangFront, 64.0, 1.2),

      // 9 Secondary Night City & Global/External Tickers
      mk("NGTCP", "Night Corp", 40, TickerKind::SecondaryCity, 340.0, 0.85),
      mk("TRMA", "Trauma Team International", 26, TickerKind::SecondaryCity, 275.0, 0.9),
      mk("ORBA", "Orbital Air", 28, TickerKind::ExternalGlobal, 360.0, 1.0),
      mk("KIRO", "Kiroshi Optics", 41, TickerKind::SecondaryCity, 215.0, 0.9),
      mk("ZETA", "Zetatech", 24, TickerKind::SecondaryCity, 195.0, 1.05),
      mk("KEND", "Kendachi", 42, TickerKind::ExternalGlobal, 170.0, 1.0),
      mk("NWS54", "News 54 Media Group", 27, TickerKind::SecondaryCity, 135.0, 0.95),
      mk("NTWT", "NetWatch Security Holdings", 25, TickerKind::ExternalGlobal, 260.0, 0.85),
      mk("SOVO", "SovOil Global Energy", 0, TickerKind::ExternalGlobal, 305.0, 1.1),
  };
}

MarketEngine::MarketEngine(MarketTunables tunables) : tunables_(std::move(tunables)) {}

MarketState MarketEngine::CreateInitialState(
    uint64_t rng_seed,
    std::vector<MarketTicker> initial_tickers) const {
  MarketState st;
  st.rng_seed = rng_seed;
  st.tickers = std::move(initial_tickers);
  return st;
}

bool MarketEngine::RegisterTicker(MarketState& state, MarketTicker ticker) const {
  if (ticker.symbol.empty() || FindTickerConst(state, ticker.symbol) != nullptr) {
    return false;
  }
  ticker.price = std::max(tunables_.min_share_price, ticker.price);
  ticker.open_price = ticker.price;
  ticker.prev_close = ticker.price;
  if (ticker.fundamental_value <= 0.0) {
    ticker.fundamental_value = ticker.price;
  }
  state.tickers.push_back(std::move(ticker));
  return true;
}

const MarketTicker* MarketEngine::FindTickerConst(
    const MarketState& state, const std::string& symbol) {
  for (const auto& t : state.tickers) {
    if (t.symbol == symbol) {
      return &t;
    }
  }
  return nullptr;
}

MarketTicker* MarketEngine::FindTicker(MarketState& state, const std::string& symbol) {
  for (auto& t : state.tickers) {
    if (t.symbol == symbol) {
      return &t;
    }
  }
  return nullptr;
}

const MarketTicker* MarketEngine::FindTickerByFactionConst(
    const MarketState& state, int32_t faction_id) {
  if (faction_id <= 0) {
    return nullptr;
  }
  for (const auto& t : state.tickers) {
    if (t.linked_faction_id == faction_id) {
      return &t;
    }
  }
  return nullptr;
}

const TraderPosition* MarketEngine::FindPositionConst(
    const MarketState& state, int32_t trader_id, const std::string& symbol) {
  for (const auto& p : state.positions) {
    if (p.trader_id == trader_id && p.symbol == symbol) {
      return &p;
    }
  }
  return nullptr;
}

TraderPosition* MarketEngine::FindOrCreatePosition(
    MarketState& state, int32_t trader_id, const std::string& symbol) const {
  for (auto& p : state.positions) {
    if (p.trader_id == trader_id && p.symbol == symbol) {
      return &p;
    }
  }
  state.positions.push_back(TraderPosition{trader_id, symbol, 0, 0.0, 0});
  return &state.positions.back();
}

void MarketEngine::CleanupZeroPositions(MarketState& state) const {
  state.positions.erase(
      std::remove_if(
          state.positions.begin(),
          state.positions.end(),
          [](const TraderPosition& p) { return p.shares == 0; }),
      state.positions.end());
}

double MarketEngine::NextUnitRandom(MarketState& state) const {
  state.rng_counter += 1;
  const uint64_t h = SplitMix64(state.rng_seed ^ (state.rng_counter * 0x9E3779B97F4A7C15ULL));
  return static_cast<double>(h >> 11U) * (1.0 / 9007199254740992.0);
}

double MarketEngine::ComputeTraderPortfolioValue(
    const MarketState& state, int32_t trader_id) const {
  double total = 0.0;
  for (const auto& p : state.positions) {
    if (p.trader_id != trader_id || p.shares == 0) {
      continue;
    }
    const auto* t = FindTickerConst(state, p.symbol);
    if (t == nullptr) {
      continue;
    }
    if (p.shares > 0) {
      total += static_cast<double>(p.shares) * t->price;
    } else {
      // Short equity = posted_collateral + unrealized PnL.
      const int32_t qty = -p.shares;
      const double pnl = (p.avg_entry_price - t->price) * static_cast<double>(qty);
      total += std::max(0.0, static_cast<double>(p.posted_collateral) + pnl);
    }
  }
  return total;
}

int64_t MarketEngine::ComputeTraderEscrow(const MarketState& state, int32_t trader_id) {
  int64_t total = 0;
  for (const auto& q : state.queued_orders) {
    if (q.trader_id == trader_id) {
      total += q.escrowed_cash;
    }
  }
  return total;
}

int64_t MarketEngine::QueuedOrderEscrow(
    const MarketTicker& ticker, OrderSide side, int32_t shares) const {
  const double notional = ticker.price * static_cast<double>(shares);
  const double buffer = 1.0 + tunables_.queued_order_escrow_buffer;
  switch (side) {
    case OrderSide::BuyLong:
      return static_cast<int64_t>(std::llround(notional * buffer));
    case OrderSide::OpenShort:
      return std::max<int64_t>(
          1, static_cast<int64_t>(std::llround(
                 notional * tunables_.short_initial_margin_ratio * buffer)));
    case OrderSide::SellLong:
    case OrderSide::CoverShort:
      return 0;
  }
  return 0;
}

PlaceOrderResult MarketEngine::ExecuteOrderNow(
    MarketState& state,
    int32_t trader_id,
    const std::string& symbol,
    OrderSide side,
    int32_t shares,
    int64_t available_cash,
    int32_t order_id,
    int32_t game_seconds) const {
  PlaceOrderResult res;
  res.order_id = order_id;
  const auto* ticker = FindTickerConst(state, symbol);
  if (ticker == nullptr) {
    res.error = "unknown ticker symbol";
    return res;
  }
  const double px = ticker->price;
  res.fill_price = px;

  switch (side) {
    case OrderSide::BuyLong: {
      const int64_t cost = static_cast<int64_t>(std::llround(px * static_cast<double>(shares)));
      if (available_cash < cost) {
        res.error = "insufficient cash to buy shares";
        return res;
      }
      auto* pos = FindOrCreatePosition(state, trader_id, symbol);
      if (pos->shares < 0) {
        res.error = "cover short position before buying long";
        return res;
      }
      const double prev_val = static_cast<double>(pos->shares) * pos->avg_entry_price;
      pos->shares += shares;
      pos->avg_entry_price = (prev_val + static_cast<double>(cost)) / static_cast<double>(pos->shares);
      res.cash_delta = -cost;
      break;
    }
    case OrderSide::SellLong: {
      auto* pos = FindOrCreatePosition(state, trader_id, symbol);
      if (pos->shares < shares) {
        res.error = "insufficient long shares to sell";
        CleanupZeroPositions(state);
        return res;
      }
      const int64_t proceeds = static_cast<int64_t>(std::llround(px * static_cast<double>(shares)));
      pos->shares -= shares;
      res.cash_delta = proceeds;
      CleanupZeroPositions(state);
      break;
    }
    case OrderSide::OpenShort: {
      const int64_t notional = static_cast<int64_t>(std::llround(px * static_cast<double>(shares)));
      const int64_t margin_req = std::max<int64_t>(
          1,
          static_cast<int64_t>(std::llround(
              static_cast<double>(notional) * tunables_.short_initial_margin_ratio)));
      if (available_cash < margin_req) {
        res.error = "insufficient cash for short collateral margin";
        return res;
      }
      auto* pos = FindOrCreatePosition(state, trader_id, symbol);
      if (pos->shares > 0) {
        res.error = "sell long position before opening short";
        return res;
      }
      const int32_t prev_qty = -pos->shares;
      const double prev_notional = static_cast<double>(prev_qty) * pos->avg_entry_price;
      pos->shares -= shares;
      pos->avg_entry_price =
          (prev_notional + static_cast<double>(notional)) / static_cast<double>(-pos->shares);
      pos->posted_collateral += margin_req;
      res.cash_delta = -margin_req;
      break;
    }
    case OrderSide::CoverShort: {
      auto* pos = FindOrCreatePosition(state, trader_id, symbol);
      const int32_t short_qty = -pos->shares;
      if (short_qty < shares) {
        res.error = "insufficient short shares to cover";
        CleanupZeroPositions(state);
        return res;
      }
      const double frac = static_cast<double>(shares) / static_cast<double>(short_qty);
      const int64_t released_collat =
          static_cast<int64_t>(std::llround(static_cast<double>(pos->posted_collateral) * frac));
      const double pnl = (pos->avg_entry_price - px) * static_cast<double>(shares);
      const int64_t payout =
          std::max<int64_t>(0, released_collat + static_cast<int64_t>(std::llround(pnl)));
      pos->shares += shares;
      pos->posted_collateral = std::max<int64_t>(0, pos->posted_collateral - released_collat);
      res.cash_delta = payout;
      CleanupZeroPositions(state);
      break;
    }
  }

  res.ok = true;
  res.events.push_back(MarketEvent{
      MarketEventType::OrderFilled,
      game_seconds,
      trader_id,
      static_cast<int32_t>(side),
      shares,
      res.cash_delta,
      symbol,
  });
  return res;
}

PlaceOrderResult MarketEngine::PlaceOrder(
    MarketState& state,
    int32_t trader_id,
    const std::string& symbol,
    OrderSide side,
    int32_t shares,
    int64_t available_cash,
    bool is_ineligible_trader,
    int32_t game_seconds) const {
  PlaceOrderResult res;
  if (shares <= 0) {
    res.error = "shares must be positive";
    return res;
  }
  // Scavs and civil-war dissident factions cannot trade stocks.
  if (is_ineligible_trader || trader_id == kMarketScavFactionId) {
    res.error = "trader is not eligible to trade on NCSE";
    return res;
  }
  const auto* ticker = FindTickerConst(state, symbol);
  if (ticker == nullptr) {
    res.error = "unknown ticker symbol";
    return res;
  }

  if (IsStockMarketOpen(game_seconds)) {
    const int32_t oid = state.next_order_id++;
    return ExecuteOrderNow(state, trader_id, symbol, side, shares, available_cash, oid, game_seconds);
  }

  // Outside RegularOpen (nights/weekends): queue as Market-On-Open for next 09:30 AM.
  // Sells and covers must be backed by held shares not already promised to another queued order.
  if (side == OrderSide::SellLong || side == OrderSide::CoverShort) {
    const auto* pos = FindPositionConst(state, trader_id, symbol);
    int32_t held = 0;
    if (pos != nullptr) {
      held = side == OrderSide::SellLong ? std::max(0, pos->shares) : std::max(0, -pos->shares);
    }
    for (const auto& q : state.queued_orders) {
      if (q.trader_id == trader_id && q.symbol == symbol && q.side == side) {
        held -= q.shares;
      }
    }
    if (held < shares) {
      res.error = side == OrderSide::SellLong ? "insufficient long shares to sell"
                                              : "insufficient short shares to cover";
      return res;
    }
  }
  // Buys and short opens escrow their cash now so the same eddies cannot be spent twice.
  const int64_t escrow = QueuedOrderEscrow(*ticker, side, shares);
  if (available_cash < escrow) {
    res.error = "insufficient cash to escrow queued order";
    return res;
  }

  const int32_t oid = state.next_order_id++;
  state.queued_orders.push_back(
      QueuedOrder{oid, trader_id, symbol, side, shares, game_seconds, escrow});
  res.ok = true;
  res.queued_for_open = true;
  res.order_id = oid;
  res.cash_delta = -escrow;
  res.events.push_back(MarketEvent{
      MarketEventType::OrderQueued,
      game_seconds,
      trader_id,
      oid,
      shares,
      -escrow,
      symbol,
  });
  return res;
}

void MarketEngine::PublishNews(
    MarketState& state,
    NewsCategory category,
    const std::string& linked_symbol,
    int32_t linked_faction_id,
    const std::string& headline,
    const std::string& summary,
    int32_t shock_bp,
    int32_t game_seconds,
    std::vector<MarketEvent>& out_events) const {
  if (headline.empty()) {
    return;
  }
  NewsItem item;
  item.news_id = state.next_news_id++;
  item.game_seconds = game_seconds;
  item.category = category;
  item.linked_symbol = linked_symbol;
  item.linked_faction_id = linked_faction_id;
  item.headline = headline;
  item.summary = summary;
  item.shock_bp = shock_bp;

  state.news_feed.push_back(item);
  while (state.news_feed.size() > tunables_.max_news_items) {
    state.news_feed.erase(state.news_feed.begin());
  }

  out_events.push_back(MarketEvent{
      MarketEventType::NewsPublished,
      game_seconds,
      item.news_id,
      static_cast<int32_t>(category),
      shock_bp,
      linked_faction_id,
      linked_symbol,
  });
}

void MarketEngine::ApplyTickerShock(
    MarketState& state,
    const std::string& symbol,
    int32_t shock_bp,
    NewsCategory category,
    const std::string& headline,
    const std::string& summary,
    int32_t game_seconds,
    std::vector<MarketEvent>& out_events) const {
  auto* t = FindTicker(state, symbol);
  if (t == nullptr) {
    return;
  }

  if (IsStockMarketOpen(game_seconds)) {
    const double pct = std::clamp(static_cast<double>(shock_bp) / 10000.0, -0.35, 0.35);
    t->price = std::max(tunables_.min_share_price, t->price * (1.0 + pct));
    t->momentum += pct * 0.25;
  } else {
    // Accumulate overnight/weekend shock for dramatic 09:30 AM opening gap!
    t->pending_overnight_shock_bp = std::clamp(t->pending_overnight_shock_bp + shock_bp, -3500, 3500);
  }

  out_events.push_back(MarketEvent{
      MarketEventType::TickerShockApplied,
      game_seconds,
      t->linked_faction_id,
      0,
      shock_bp,
      static_cast<int64_t>(std::llround(t->price * 100.0)),
      t->symbol,
  });

  if (!headline.empty()) {
    PublishNews(state, category, t->symbol, t->linked_faction_id, headline, summary, shock_bp,
                game_seconds, out_events);
  }
}

void MarketEngine::ApplyFactionShock(
    MarketState& state,
    int32_t faction_id,
    int32_t shock_bp,
    NewsCategory category,
    const std::string& headline,
    const std::string& summary,
    int32_t game_seconds,
    std::vector<MarketEvent>& out_events) const {
  const auto* t = FindTickerByFactionConst(state, faction_id);
  if (t == nullptr) {
    if (!headline.empty()) {
      PublishNews(state, category, "", faction_id, headline, summary, shock_bp, game_seconds,
                  out_events);
    }
    return;
  }
  const std::string sym = t->symbol;
  ApplyTickerShock(state, sym, shock_bp, category, headline, summary, game_seconds, out_events);
}

void MarketEngine::CheckShortMarginCalls(
    MarketState& state,
    int32_t game_seconds,
    std::vector<MarketEvent>& out_events) const {
  bool any_closed = false;
  for (auto& pos : state.positions) {
    if (pos.shares >= 0) {
      continue;
    }
    const auto* t = FindTickerConst(state, pos.symbol);
    if (t == nullptr) {
      continue;
    }
    const int32_t qty = -pos.shares;
    const double pnl = (pos.avg_entry_price - t->price) * static_cast<double>(qty);
    const double equity = static_cast<double>(pos.posted_collateral) + pnl;
    const double maint_floor =
        static_cast<double>(pos.posted_collateral) * tunables_.short_maintenance_margin_ratio;
    if (equity <= maint_floor) {
      // Auto-liquidate short position cleanly (remaining equity floored at 0).
      const int64_t refund = std::max<int64_t>(0, static_cast<int64_t>(std::llround(equity)));
      out_events.push_back(MarketEvent{
          MarketEventType::ShortMarginCalled,
          game_seconds,
          pos.trader_id,
          qty,
          0,
          refund,
          pos.symbol,
      });
      pos.shares = 0;
      pos.posted_collateral = 0;
      any_closed = true;
    }
  }
  if (any_closed) {
    CleanupZeroPositions(state);
  }
}

void MarketEngine::RunAiTradingPass(
    MarketState& state,
    int32_t game_seconds,
    const MarketExternalContext& ctx,
    std::vector<MarketEvent>& out_events) const {
  // Deterministic lightweight AI trading for corps & gangs with surplus treasury cash.
  std::vector<int32_t> traders;
  traders.reserve(ctx.trader_cash.size());
  for (const auto& [tid, cash] : ctx.trader_cash) {
    if (tid > 0 && tid != kMarketScavFactionId &&
        ctx.ineligible_traders.find(tid) == ctx.ineligible_traders.end()) {
      traders.push_back(tid);
    }
  }
  std::sort(traders.begin(), traders.end());

  for (int32_t tid : traders) {
    int64_t cash = ctx.trader_cash.at(tid);

    // 1. Take profit on any overvalued long holding.
    for (const auto& pos : state.positions) {
      if (pos.trader_id != tid || pos.shares <= 0) {
        continue;
      }
      const auto* t = FindTickerConst(state, pos.symbol);
      if (t != nullptr && t->price >= t->fundamental_value * tunables_.ai_sell_overvalued_threshold) {
        const std::string sym = pos.symbol;
        const int32_t sell_qty = std::max(1, pos.shares / 2);
        const auto r = ExecuteOrderNow(state, tid, sym, OrderSide::SellLong, sell_qty, cash, 0, game_seconds);
        if (r.ok) {
          cash += r.cash_delta;
          for (const auto& ev : r.events) out_events.push_back(ev);
        }
        break;
      }
    }

    // 2. If surplus cash exceeds reserve, buy a small stake in an undervalued ticker.
    if (cash <= tunables_.ai_min_cash_reserve) {
      continue;
    }
    const int64_t budget = static_cast<int64_t>(std::llround(
        static_cast<double>(cash - tunables_.ai_min_cash_reserve) *
        tunables_.ai_max_treasury_invest_fraction));
    if (budget < 1000) {
      continue;
    }

    // Pick the most undervalued ticker deterministically.
    const MarketTicker* best = nullptr;
    double best_ratio = tunables_.ai_buy_undervalued_threshold;
    for (const auto& t : state.tickers) {
      if (t.fundamental_value <= 0.0) continue;
      const double ratio = t.price / t.fundamental_value;
      if (ratio < best_ratio) {
        best_ratio = ratio;
        best = &t;
      }
    }
    if (best != nullptr && best->price > 0.0) {
      const int32_t qty = static_cast<int32_t>(std::floor(static_cast<double>(budget) / best->price));
      if (qty > 0) {
        const auto r = ExecuteOrderNow(state, tid, best->symbol, OrderSide::BuyLong, qty, cash, 0, game_seconds);
        if (r.ok) {
          for (const auto& ev : r.events) out_events.push_back(ev);
        }
      }
    }
  }
}

void MarketEngine::MaybeGenerateGlobalNews(
    MarketState& state,
    int32_t game_seconds,
    std::vector<MarketEvent>& out_events) const {
  if (NextUnitRandom(state) > 0.35) {
    return;
  }
  const size_t idx =
      static_cast<size_t>(NextUnitRandom(state) * static_cast<double>(kGlobalNewsTemplates.size())) %
      kGlobalNewsTemplates.size();
  const auto& tpl = kGlobalNewsTemplates[idx];
  ApplyTickerShock(
      state, tpl.symbol, tpl.shock_bp, NewsCategory::GlobalMacro, tpl.headline, tpl.summary,
      game_seconds, out_events);
}

void MarketEngine::StepDay(
    MarketState& state,
    int32_t game_seconds,
    const MarketExternalContext& ctx,
    std::vector<MarketEvent>& out_events) const {
  // Periodic global/external news runs every calendar day (even weekends -> fuels Monday open gap!).
  MaybeGenerateGlobalNews(state, game_seconds, out_events);

  // Market Open (09:30 AM) only happens on trading days (Mon-Fri).
  if (!IsWeekday(game_seconds)) {
    return;
  }

  // 1. Flush overnight/weekend shocks into exact 09:30 opening gap prices.
  for (auto& t : state.tickers) {
    if (t.pending_overnight_shock_bp != 0) {
      const double pct =
          std::clamp(static_cast<double>(t.pending_overnight_shock_bp) / 10000.0, -0.35, 0.35);
      t.price = std::max(tunables_.min_share_price, t.price * (1.0 + pct));
      t.momentum += pct * 0.25;
      t.pending_overnight_shock_bp = 0;
    }
    t.open_price = t.price;
  }

  out_events.push_back(MarketEvent{
      MarketEventType::MarketOpened,
      game_seconds,
      0,
      static_cast<int32_t>(state.queued_orders.size()),
      0,
      0,
      "",
  });

  // 2. Fill all queued Market-On-Open orders at opening prices. Each order pays only from its
  // own escrow: the escrow is released first, then a successful fill debits its real cost, so a
  // cheaper fill or a rejected order returns the difference to the trader.
  auto cash_copy = ctx.trader_cash;
  auto pending = std::move(state.queued_orders);
  state.queued_orders.clear();
  for (const auto& q : pending) {
    const bool blocked = q.trader_id == kMarketScavFactionId ||
                         ctx.ineligible_traders.find(q.trader_id) != ctx.ineligible_traders.end();
    if (q.escrowed_cash > 0) {
      out_events.push_back(MarketEvent{
          MarketEventType::EscrowReleased,
          game_seconds,
          q.trader_id,
          q.order_id,
          q.shares,
          q.escrowed_cash,
          q.symbol,
      });
      cash_copy[q.trader_id] += q.escrowed_cash;
    }
    if (blocked) {
      continue;
    }
    const auto r = ExecuteOrderNow(
        state, q.trader_id, q.symbol, q.side, q.shares, q.escrowed_cash, q.order_id, game_seconds);
    if (r.ok) {
      cash_copy[q.trader_id] += r.cash_delta;
      for (const auto& ev : r.events) out_events.push_back(ev);
    }
  }

  // 3. Margin call check after opening gap, then lightweight AI corp/gang trading pass.
  CheckShortMarginCalls(state, game_seconds, out_events);

  MarketExternalContext updated_ctx = ctx;
  updated_ctx.trader_cash = std::move(cash_copy);
  RunAiTradingPass(state, game_seconds, updated_ctx, out_events);
}

void MarketEngine::StepHour(
    MarketState& state,
    int32_t game_seconds,
    std::vector<MarketEvent>& out_events) const {
  if (!IsWeekday(game_seconds)) {
    return;
  }
  int32_t sod = game_seconds % kSecondsPerDay;
  if (sod < 0) sod += kSecondsPerDay;

  // Closing bell at 16:00 Mon-Fri: record daily close into 30-day history.
  if (sod == kMarketRegularCloseOffsetSeconds) {
    for (auto& t : state.tickers) {
      t.prev_close = t.price;
      t.close_history.push_back(t.price);
      if (t.close_history.size() > tunables_.max_close_history_days) {
        t.close_history.erase(t.close_history.begin());
      }
    }
    out_events.push_back(MarketEvent{MarketEventType::MarketClosed, game_seconds, 0, 0, 0, 0, ""});
    return;
  }

  // Intraday hourly ticks only during RegularOpen (Mon-Fri 09:30..16:00).
  if (!IsStockMarketOpen(game_seconds)) {
    return;
  }

  for (auto& t : state.tickers) {
    const double reversion =
        ((t.fundamental_value - t.price) / std::max(1.0, t.price)) * tunables_.fundamental_reversion_rate;
    const double noise = (NextUnitRandom(state) - 0.5) * 2.0 * tunables_.hourly_noise_scale * t.volatility;
    const double pct = std::clamp(
        reversion + t.momentum + noise,
        -tunables_.max_hourly_move_pct,
        tunables_.max_hourly_move_pct);
    t.price = std::max(tunables_.min_share_price, t.price * (1.0 + pct));
    t.momentum *= tunables_.momentum_decay_per_hour;
  }

  CheckShortMarginCalls(state, game_seconds, out_events);
}

void MarketEngine::StepWeek(
    MarketState& state,
    int32_t game_seconds,
    const MarketExternalContext& ctx,
    std::vector<MarketEvent>& out_events) const {
  // 1. Update fundamentals from weekly faction earnings/influence & macro city signals.
  for (auto& t : state.tickers) {
    if (t.linked_faction_id > 0 &&
        (t.kind == TickerKind::Megacorp || t.kind == TickerKind::GangFront ||
         t.kind == TickerKind::PlayerCorp)) {
      const auto cf_it = ctx.faction_weekly_net_cashflow.find(t.linked_faction_id);
      if (cf_it != ctx.faction_weekly_net_cashflow.end()) {
        const double cf_signal =
            std::clamp(static_cast<double>(cf_it->second) / 100000.0, -0.10, 0.12);
        t.fundamental_value =
            std::max(tunables_.min_share_price, t.fundamental_value * (1.0 + cf_signal * 0.35));
      }
    } else if (t.symbol == "TRMA" && ctx.weekly_city_casualties > 0) {
      const double boost = std::min(0.06, static_cast<double>(ctx.weekly_city_casualties) * 0.001);
      t.fundamental_value *= (1.0 + boost);
    } else if (t.symbol == "NTWT" && ctx.weekly_espionage_events > 0) {
      const double boost = std::min(0.05, static_cast<double>(ctx.weekly_espionage_events) * 0.004);
      t.fundamental_value *= (1.0 + boost);
    }
  }

  // 2. Pay weekly dividends to long shareholders & charge weekly borrow fees to shorts.
  for (auto& pos : state.positions) {
    const auto* t = FindTickerConst(state, pos.symbol);
    if (t == nullptr || pos.shares == 0) {
      continue;
    }
    if (pos.shares > 0) {
      const double yield = std::min(tunables_.weekly_dividend_yield_cap, t->weekly_dividend_yield);
      const int64_t div = static_cast<int64_t>(
          std::llround(static_cast<double>(pos.shares) * t->price * yield));
      if (div > 0) {
        out_events.push_back(MarketEvent{
            MarketEventType::DividendPaid,
            game_seconds,
            pos.trader_id,
            pos.shares,
            0,
            div,
            pos.symbol,
        });
      }
    } else {
      const int32_t qty = -pos.shares;
      const int64_t fee = std::max<int64_t>(
          1,
          static_cast<int64_t>(std::llround(
              static_cast<double>(qty) * t->price * tunables_.weekly_short_borrow_fee_rate)));
      pos.posted_collateral = std::max<int64_t>(0, pos.posted_collateral - fee);
      out_events.push_back(MarketEvent{
          MarketEventType::ShortBorrowFeeCharged,
          game_seconds,
          pos.trader_id,
          qty,
          0,
          -fee,
          pos.symbol,
      });
    }
  }

  out_events.push_back(MarketEvent{
      MarketEventType::WeeklyMarketSummary,
      game_seconds,
      static_cast<int32_t>(state.tickers.size()),
      static_cast<int32_t>(state.news_feed.size()),
      0,
      0,
      "",
  });
}

} // namespace neon::sim
