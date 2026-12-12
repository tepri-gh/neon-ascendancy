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

-- C6 Faction-Exclusive 3-Tier Special Tech Trees (data/economy/special_tech.json).
CREATE TABLE special_tech_tracks (
  track_code        TEXT PRIMARY KEY,
  display_name      TEXT NOT NULL,
  owner_faction_id  INTEGER NOT NULL DEFAULT 0,
  player_selectable INTEGER NOT NULL DEFAULT 0 CHECK (player_selectable IN (0, 1))
) STRICT, WITHOUT ROWID;

CREATE TABLE special_tech_tiers (
  track_code      TEXT NOT NULL REFERENCES special_tech_tracks(track_code) ON DELETE CASCADE,
  tier            INTEGER NOT NULL CHECK (tier BETWEEN 1 AND 3),
  code            TEXT NOT NULL UNIQUE,
  display_name    TEXT NOT NULL,
  description     TEXT NOT NULL,
  prereq_category TEXT NOT NULL CHECK (prereq_category IN ('weapons','cyberware','vehicles','drugs','robotics')),
  prereq_tier     INTEGER NOT NULL CHECK (prereq_tier BETWEEN 1 AND 5),
  research_cost   REAL NOT NULL CHECK (research_cost > 0.0),
  eddies_cost     INTEGER NOT NULL CHECK (eddies_cost >= 0),
  capability_tag  TEXT NOT NULL,
  PRIMARY KEY (track_code, tier)
) STRICT, WITHOUT ROWID;

CREATE TABLE special_tech_tier_modifiers (
  track_code TEXT NOT NULL,
  tier       INTEGER NOT NULL CHECK (tier BETWEEN 1 AND 3),
  mod_index  INTEGER NOT NULL CHECK (mod_index >= 0),
  target     TEXT NOT NULL,
  op         TEXT NOT NULL CHECK (op IN ('add','mul')),
  value      REAL NOT NULL,
  PRIMARY KEY (track_code, tier, mod_index),
  FOREIGN KEY (track_code, tier) REFERENCES special_tech_tiers(track_code, tier) ON DELETE CASCADE
) STRICT, WITHOUT ROWID;

-- Curated curbside road arrival/staging stops per garrison node
-- (data/garrison/node_road_stops.json). Convoy cars park on incoming road_edges
-- here and dismounted squads step onto (dismount_x, dismount_y, dismount_z).
CREATE TABLE garrison_node_road_stops (
  node_id          INTEGER PRIMARY KEY REFERENCES garrison_nodes(node_id) ON DELETE CASCADE,
  road_node_id     INTEGER NOT NULL REFERENCES road_nodes(node_id) ON DELETE RESTRICT,
  approach_yaw_deg REAL NOT NULL,
  dismount_x       REAL NOT NULL,
  dismount_y       REAL NOT NULL,
  dismount_z       REAL NOT NULL,
  convoy_capacity  INTEGER NOT NULL DEFAULT 4 CHECK (convoy_capacity BETWEEN 1 AND 8),
  confidence       TEXT NOT NULL CHECK (confidence IN ('curated','auto'))
) STRICT, WITHOUT ROWID;

-- Living Night City cultural comms presets (data/comms/presets/*.json).
CREATE TABLE comms_presets (
  preset_id TEXT PRIMARY KEY,
  flair     TEXT NOT NULL,
  category  TEXT NOT NULL,
  subject   TEXT NOT NULL,
  body      TEXT NOT NULL,
  signoff   TEXT NOT NULL DEFAULT ''
) STRICT, WITHOUT ROWID;
CREATE INDEX idx_comms_presets_flair_cat ON comms_presets(flair, category);
