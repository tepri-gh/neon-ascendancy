#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "clock.hpp"

namespace neon::sim {

// Pure C++20 Night City Stock Exchange (NCSE) & News Feed Engine
// (docs/design/market-data-model.md).
// Modeled on NYSE trading hours (Mon-Fri 09:30-16:00 Regular Open; Pre-Market
// 04:00-09:30; After-Hours 16:00-20:00; nights/weekends closed). Supports
// territorial Megacorps, gang shell-holding fronts, secondary Night City & global
// external tickers, longs/shorts with margin-call auto-liquidation, Market-On-Open
// queuing, AI corp/gang trading (excluding Scavs & civil war dissidents), and a
// structured News Feed ready for an in-game PC browser website. Zero OS/SQLite deps.

inline constexpr int32_t kPlayerTraderId = 0;
inline constexpr int32_t kMarketScavFactionId = 7;

enum class TickerKind : uint8_t {
  Megacorp = 0,
  GangFront = 1,
  SecondaryCity = 2,
  ExternalGlobal = 3,
  PlayerCorp = 4,
};

enum class OrderSide : uint8_t {
  BuyLong = 0,
  SellLong = 1,
  OpenShort = 2,
  CoverShort = 3,
};

enum class NewsCategory : uint8_t {
  NightCityConflict = 0,
  CityHallPolitics = 1,
  CorporateEarnings = 2,
  EspionageLeak = 3,
  GlobalMacro = 4,
};

enum class MarketEventType : uint8_t {
  MarketOpened = 1,
  MarketClosed = 2,
  OrderFilled = 3,
  OrderQueued = 4,
  ShortMarginCalled = 5,
  DividendPaid = 6,
  ShortBorrowFeeCharged = 7,
  TickerShockApplied = 8,
  NewsPublished = 9,
  WeeklyMarketSummary = 10,
  EscrowReleased = 11, // queued order escrow returned at market open (amount > 0)
};

struct MarketEvent {
  MarketEventType type = MarketEventType::MarketOpened;
  int32_t game_seconds = 0;
  int32_t primary_id = 0;   // trader_id, news_id, or faction_id
  int32_t secondary_id = 0; // order_id, OrderSide, or shares
  int32_t tertiary_id = 0;  // shock_bp or flags
  int64_t amount = 0;       // cash_delta (signed eddies) or price_cents
  std::string symbol;
};

struct MarketTunables {
  double min_share_price = 5.0;
  double max_hourly_move_pct = 0.12;
  double fundamental_reversion_rate = 0.04;
  double momentum_decay_per_hour = 0.72;
  double hourly_noise_scale = 0.008;
  double short_initial_margin_ratio = 0.50;
  double short_maintenance_margin_ratio = 0.15;
  double weekly_short_borrow_fee_rate = 0.015;
  double weekly_dividend_yield_cap = 0.025;
  // Extra cash reserved on queued buy / short-open orders so an overnight
  // opening gap up to this fraction still fills from escrow.
  double queued_order_escrow_buffer = 0.15;
  size_t max_news_items = 64;
  size_t max_close_history_days = 30;

  int32_t shock_node_captured_bp = 300;
  int32_t shock_node_lost_bp = -350;
  int32_t shock_hq_lost_bp = -900;
  int32_t shock_node_sabotaged_bp = -300;
  int32_t shock_research_stolen_victim_bp = -400;
  int32_t shock_research_stolen_thief_bp = 250;
  int32_t shock_leader_assassinated_bp = -1500;
  int32_t shock_civil_war_started_bp = -1200;
  int32_t shock_pro_corp_mayor_boost_bp = 500;
  int32_t shock_pro_gang_mayor_drop_bp = -450;

  int64_t ai_min_cash_reserve = 40000;
  double ai_max_treasury_invest_fraction = 0.15;
  double ai_buy_undervalued_threshold = 0.92;
  double ai_sell_overvalued_threshold = 1.12;
};

struct MarketTicker {
  std::string symbol;
  std::string display_name;
  int32_t linked_faction_id = 0; // 0 for global/external tickers with no local territorial faction
  TickerKind kind = TickerKind::Megacorp;
  double price = 100.0;
  double open_price = 100.0;
  double prev_close = 100.0;
  double fundamental_value = 100.0;
  double momentum = 0.0;
  int32_t pending_overnight_shock_bp = 0;
  double volatility = 1.0;
  double weekly_dividend_yield = 0.005;
  std::vector<double> close_history;
};

struct TraderPosition {
  int32_t trader_id = kPlayerTraderId; // 0 = Player V; > 0 = AI faction_id
  std::string symbol;
  int32_t shares = 0; // > 0 long, < 0 short
  double avg_entry_price = 0.0;
  int64_t posted_collateral = 0; // Locked collateral for short positions
};

struct QueuedOrder {
  int32_t order_id = 0;
  int32_t trader_id = kPlayerTraderId;
  std::string symbol;
  OrderSide side = OrderSide::BuyLong;
  int32_t shares = 0;
  int32_t queued_seconds = 0;
  // Cash taken from the trader when the order queued. Released at market open
  // (EscrowReleased) before the fill debits the real cost.
  int64_t escrowed_cash = 0;
};

struct NewsItem {
  int32_t news_id = 0;
  int32_t game_seconds = 0;
  NewsCategory category = NewsCategory::GlobalMacro;
  std::string linked_symbol;
  int32_t linked_faction_id = 0;
  std::string headline;
  std::string summary;
  int32_t shock_bp = 0;
};

struct MarketState {
  uint64_t rng_seed = 0x4E414D41524B45ULL;
  uint64_t rng_counter = 0;
  std::vector<MarketTicker> tickers;
  std::vector<TraderPosition> positions;
  std::vector<QueuedOrder> queued_orders;
  std::vector<NewsItem> news_feed;
  int32_t next_order_id = 1;
  int32_t next_news_id = 1;
  // Asynchronous player credits (market-open fills, escrow refunds, dividends,
  // margin-call refunds) awaiting transfer into V's real inventory wallet.
  int64_t player_pending_cash_settlement = 0;
};

// Read-only context supplied by Economy / Politics / Territory when executing AI trades or MOO fills.
struct MarketExternalContext {
  // Available liquid cash per trader_id (0 = player wallet, > 0 = faction treasury).
  std::unordered_map<int32_t, int64_t> trader_cash;
  // Traders barred from stock trading (Scavs, civil-war dissidents, factions in deficit/internal_war).
  std::unordered_set<int32_t> ineligible_traders;
  // Weekly net cashflow & total influence by faction_id (for weekly fundamental updates).
  std::unordered_map<int32_t, int64_t> faction_weekly_net_cashflow;
  std::unordered_map<int32_t, int32_t> faction_influence;
  // Weekly city casualties & espionage volume for macro secondary tickers (Trauma Team / NetWatch).
  int32_t weekly_city_casualties = 0;
  int32_t weekly_espionage_events = 0;
};

struct PlaceOrderResult {
  bool ok = false;
  bool queued_for_open = false;
  int32_t order_id = 0;
  double fill_price = 0.0;
  // < 0 debit from trader, > 0 credit to trader. A queued order reports its
  // escrow here as a debit.
  int64_t cash_delta = 0;
  std::string error;
  std::vector<MarketEvent> events;
};

[[nodiscard]] const char* TickerKindName(TickerKind kind);
[[nodiscard]] const char* NewsCategoryName(NewsCategory cat);
[[nodiscard]] MarketTunables DefaultMarketTunables();
[[nodiscard]] std::vector<MarketTicker> DefaultNightCityTickers();

class MarketEngine {
 public:
  explicit MarketEngine(MarketTunables tunables = DefaultMarketTunables());

  [[nodiscard]] const MarketTunables& Tunables() const { return tunables_; }

  [[nodiscard]] MarketState CreateInitialState(
      uint64_t rng_seed,
      std::vector<MarketTicker> initial_tickers = DefaultNightCityTickers()) const;

  // Dynamically lists a new ticker (e.g., player-founded Corporation IPO).
  bool RegisterTicker(MarketState& state, MarketTicker ticker) const;

  // --- Queries ---
  [[nodiscard]] static const MarketTicker* FindTickerConst(
      const MarketState& state, const std::string& symbol);
  [[nodiscard]] static MarketTicker* FindTicker(
      MarketState& state, const std::string& symbol);
  [[nodiscard]] static const MarketTicker* FindTickerByFactionConst(
      const MarketState& state, int32_t faction_id);
  [[nodiscard]] static const TraderPosition* FindPositionConst(
      const MarketState& state, int32_t trader_id, const std::string& symbol);

  [[nodiscard]] double ComputeTraderPortfolioValue(
      const MarketState& state, int32_t trader_id) const;

  // Total cash held in escrow by trader_id's queued Market-On-Open orders.
  [[nodiscard]] static int64_t ComputeTraderEscrow(const MarketState& state, int32_t trader_id);

  // --- Commands ---
  // Places a BuyLong / SellLong / OpenShort / CoverShort order for Player (0) or AI faction (>0).
  // Executes immediately during RegularOpen (Mon-Fri 09:30-16:00); otherwise queues as Market-On-Open.
  // A queued buy / short-open escrows its estimated cash (plus queued_order_escrow_buffer) from
  // available_cash; queued sells / covers must be backed by unqueued held shares.
  // Rejects ineligible traders (e.g. Scavs or civil-war dissidents).
  PlaceOrderResult PlaceOrder(
      MarketState& state,
      int32_t trader_id,
      const std::string& symbol,
      OrderSide side,
      int32_t shares,
      int64_t available_cash,
      bool is_ineligible_trader,
      int32_t game_seconds) const;

  // Applies a causal shock (bp = basis points, e.g. -800 = -8%). Executes immediately if
  // RegularOpen, else queues into pending_overnight_shock_bp for the 09:30 opening gap.
  // Publishes a structured NewsItem if headline is non-empty.
  void ApplyTickerShock(
      MarketState& state,
      const std::string& symbol,
      int32_t shock_bp,
      NewsCategory category,
      const std::string& headline,
      const std::string& summary,
      int32_t game_seconds,
      std::vector<MarketEvent>& out_events) const;

  void ApplyFactionShock(
      MarketState& state,
      int32_t faction_id,
      int32_t shock_bp,
      NewsCategory category,
      const std::string& headline,
      const std::string& summary,
      int32_t game_seconds,
      std::vector<MarketEvent>& out_events) const;

  void PublishNews(
      MarketState& state,
      NewsCategory category,
      const std::string& linked_symbol,
      int32_t linked_faction_id,
      const std::string& headline,
      const std::string& summary,
      int32_t shock_bp,
      int32_t game_seconds,
      std::vector<MarketEvent>& out_events) const;

  // --- Tick integration ---
  // Runs at 09:30 Daily (opens exchange on Mon-Fri: flushes overnight gap, fills MOO orders,
  // runs AI corp/gang trading, and generates periodic global news).
  void StepDay(
      MarketState& state,
      int32_t game_seconds,
      const MarketExternalContext& ctx,
      std::vector<MarketEvent>& out_events) const;

  // Runs every hour: ticks prices & checks short margin calls during RegularOpen (Mon-Fri 09:30-16:00),
  // records closing bell at 16:00 Mon-Fri; freezes prices outside trading hours.
  void StepHour(
      MarketState& state,
      int32_t game_seconds,
      std::vector<MarketEvent>& out_events) const;

  // Runs Weekly at 09:30: updates fundamental values from earnings/influence, pays dividends,
  // charges short borrow fees, and emits WeeklyMarketSummary.
  void StepWeek(
      MarketState& state,
      int32_t game_seconds,
      const MarketExternalContext& ctx,
      std::vector<MarketEvent>& out_events) const;

 private:
  [[nodiscard]] double NextUnitRandom(MarketState& state) const;
  [[nodiscard]] TraderPosition* FindOrCreatePosition(
      MarketState& state, int32_t trader_id, const std::string& symbol) const;
  void CleanupZeroPositions(MarketState& state) const;
  [[nodiscard]] int64_t QueuedOrderEscrow(
      const MarketTicker& ticker, OrderSide side, int32_t shares) const;

  PlaceOrderResult ExecuteOrderNow(
      MarketState& state,
      int32_t trader_id,
      const std::string& symbol,
      OrderSide side,
      int32_t shares,
      int64_t available_cash,
      int32_t order_id,
      int32_t game_seconds) const;

  void CheckShortMarginCalls(
      MarketState& state,
      int32_t game_seconds,
      std::vector<MarketEvent>& out_events) const;

  void RunAiTradingPass(
      MarketState& state,
      int32_t game_seconds,
      const MarketExternalContext& ctx,
      std::vector<MarketEvent>& out_events) const;

  void MaybeGenerateGlobalNews(
      MarketState& state,
      int32_t game_seconds,
      std::vector<MarketEvent>& out_events) const;

  MarketTunables tunables_;
};

} // namespace neon::sim
