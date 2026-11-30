-- Neon Ascendancy static world database schema (v3).
-- Additive extension applied on top of world_v1.sql + world_v2.sql.
-- Bakes the 123-node Territory adjacency graph (data/territory/node_links.json),
-- canonical 27 Economy revenue streams (data/economy/revenue_streams.json),
-- 24 NCSE Stock Market seed tickers (data/market/tunables.json), and canonical
-- JSON blobs for all 7 simulation pillar tunables into world.db as a single
-- deterministic shippable artifact.

PRAGMA user_version = 3;
PRAGMA foreign_keys = ON;

CREATE TABLE territory_node_links (
  node_a_id            INTEGER NOT NULL REFERENCES garrison_nodes(node_id) ON DELETE CASCADE,
  node_b_id            INTEGER NOT NULL REFERENCES garrison_nodes(node_id) ON DELETE CASCADE,
  distance_m           REAL NOT NULL CHECK (distance_m >= 0.0),
  crosses_sub_district INTEGER NOT NULL DEFAULT 0 CHECK (crosses_sub_district IN (0, 1)),
  kind                 TEXT NOT NULL CHECK (kind IN ('gabriel','mst_bridge','manual')),
  PRIMARY KEY (node_a_id, node_b_id),
  CHECK (node_a_id < node_b_id)
) STRICT, WITHOUT ROWID;
CREATE INDEX idx_territory_node_links_b ON territory_node_links(node_b_id);

CREATE TABLE economy_revenue_streams (
  code                TEXT PRIMARY KEY,
  base_eddies_per_day INTEGER NOT NULL CHECK (base_eddies_per_day >= 0),
  pillar_bonus        TEXT,
  pillar_points       REAL NOT NULL DEFAULT 0.0 CHECK (pillar_points >= 0.0),
  discount_category   TEXT
) STRICT, WITHOUT ROWID;

CREATE TABLE market_tickers_seed (
  symbol                TEXT PRIMARY KEY,
  display_name          TEXT NOT NULL,
  linked_faction_id     INTEGER NOT NULL DEFAULT 0,
  kind                  TEXT NOT NULL CHECK (kind IN
                          ('megacorp','gang_front','secondary_city','external_global','player_corp')),
  initial_price         REAL NOT NULL CHECK (initial_price > 0.0),
  volatility            REAL NOT NULL CHECK (volatility > 0.0),
  weekly_dividend_yield REAL NOT NULL DEFAULT 0.004 CHECK (weekly_dividend_yield >= 0.0)
) STRICT, WITHOUT ROWID;

CREATE TABLE pillar_tunables (
  pillar         TEXT PRIMARY KEY,
  schema_version INTEGER NOT NULL DEFAULT 1,
  json_blob      TEXT NOT NULL
) STRICT, WITHOUT ROWID;
