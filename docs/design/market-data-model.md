# Stock Market & News Feed Data Model (spec)

Status: **agreed design spec** (owner, 2026-11-29). Implements the Night City
Stock Exchange (**NCSE**) and diegetic **News Feed** on top of the NYSE-modeled
trading calendar in `native/lib/sim/clock.{hpp,cpp}`.

Principles: pure C++20 in `native/lib/sim/market.{hpp,cpp}`; tunables and
ticker seeds in `data/market/tunables.json`; cross-pillar effects routed
exclusively through `WorldSimEngine`.

---

## 1. Trading Hours (NYSE-Modeled)

Uses `GetMarketSessionPhase(game_seconds)` / `IsStockMarketOpen(game_seconds)`:
- **Pre-Market:** Mon–Fri `04:00–09:30` (orders queue for `09:30` open)
- **Regular Open:** Mon–Fri `09:30–16:00` (prices tick hourly; orders execute live)
- **After-Hours:** Mon–Fri `16:00–20:00` (orders queue for next `09:30` open)
- **Closed:** Nights & Sat–Sun (prices frozen; overnight/weekend shocks accumulate into an **Opening Gap** at `09:30` on the next trading day)

---

## 2. Listed Tickers

1. **5 Core Territorial Megacorps:** `ARSK` (Arasaka), `MLTC` (Militech),
   `KTAO` (Kang Tao), `BIOT` (Biotechnica), `PTRC` (Petrochem) — driven
   directly by live territory, weekly ledger earnings, branch performance,
   convoy interceptions, and espionage.
2. **10 Gang Shell-Holding Fronts** *(listed under commercial fronts, never raw
   gang names)*:
   - `KROG` — Kurogane Hospitality & Entertainment *(Tyger Claws)*
   - `HWDL` — Heywood Commercial Logistics *(Valentinos)*
   - `NRTH` — Northside Salvage & Chrome *(Maelstrom)*
   - `SDVS` — Santo Domingo Veterans Security *(6th Street)*
   - `PCFD` — Pacifica Data Relay Co. *(Voodoo Boys)*
   - `APXB` — Apex Biopharma & Athletics *(Animals)*
   - `RDHL` — Redlands Freight & Salvage *(Wraiths)*
   - `BDLC` — Badlands Solar & Transit Co-op *(Aldecaldos)*
   - `DGTW` — Dogtown Heavy Logistics LLC *(Barghest)*
   - `LZME` — Lizzie's Media & Entertainment *(The Mox)*
   *(Scavs are unlisted; player-founded Corps can register a ticker dynamically.)*
3. **9 Secondary Night City & Global/External Tickers:** `NGTCP` (Night Corp),
   `SOVO` (SovOil), `TRMA` (Trauma Team), `ORBA` (Orbital Air), `KIRO`
   (Kiroshi Optics), `ZETA` (Zetatech), `KEND` (Kendachi), `NWS54` (News 54),
   `NTWT` (NetWatch) — driven by macro city signals (elections, casualties,
   espionage volume) plus deterministic global news events.

---

## 3. Trading, Shorts & AI Participants

- **Unified `TraderPosition` model:** Both **V** (`trader_id = 0`, pocket
  wallet) and **AI Corporations & Gangs** (`trader_id = faction_id`, faction
  treasury) trade through the exact same order/position API.
- **Civil War Dissidents & Scavs Excluded:** Dissident factions during a civil
  war have **no ticker** and **cannot trade stocks** (same for Scavs). The
  parent faction's ticker absorbs the civil-war shock/volatility; when the civil
  war ends, the winner reclaims the original name and ticker.
- **Market-On-Open Queuing:** Orders placed outside `09:30–16:00` Mon–Fri queue
  automatically and fill at the `09:30` opening price on the next trading day.
- **Short Selling & Margin Calls:** Shorting locks `50%` initial collateral
  margin (`posted_collateral`) and pays a small weekly borrow fee. If rising
  share prices wipe out posted collateral, the broker **auto-liquidates (margin
  call)** at `0` remaining equity (consistent with the v1 cash floor at `0`).
- **Weekly Dividends & Fundamentals:** On the Weekly `09:30` tick, linked
  tickers recompute `fundamental_value` from weekly earnings + influence and
  pay dividends to long shareholders.

---

## 4. News Feed & Diegetic PC Website Hook

- Every major simulation event (node capture, HQ fall, Espionage `LeakScandal`,
  leader/politician assassination, Mayoral election, civil war, major stock
  swing) and periodic global external event publishes a structured `NewsItem`
  (`headline`, `summary`, `category`, `linked_symbol`, `shock_bp`, timestamp)
  into a rolling 64-article feed.
- **UI Delivery (planned):** Exposed to an in-game computer browser website
  (e.g., `NETdir://ncity.pub` / `NCSE` & `N54 News` tabs) via thin redscript
  read-only queries over C++-formatted headlines and ticker quotes.
