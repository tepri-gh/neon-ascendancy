-- Neon Ascendancy dynamic per-playthrough database schema (v2).
-- Additive extension applied idempotently on top of playthrough_v1.sql.
-- Persists full 7-pillar WorldSimState checkpoints aligned to the revision
-- watermark protocol, plus inspectable live summary views for factions,
-- NCSE market tickers, and dynamic contracts.

PRAGMA user_version = 2;
PRAGMA foreign_keys = ON;

CREATE TABLE IF NOT EXISTS world_sim_checkpoints (
  revision       INTEGER PRIMARY KEY,
  format_version INTEGER NOT NULL,
  payload        BLOB NOT NULL,
  byte_size      INTEGER NOT NULL,
  created_utc    INTEGER NOT NULL,
  pinned         INTEGER NOT NULL DEFAULT 0 CHECK (pinned IN (0, 1))
) STRICT;

CREATE TABLE IF NOT EXISTS world_sim_factions (
  faction_id       INTEGER PRIMARY KEY,
  display_name     TEXT NOT NULL,
  eddies           INTEGER NOT NULL DEFAULT 0,
  influence        REAL NOT NULL DEFAULT 0.0,
  intel            REAL NOT NULL DEFAULT 0.0,
  research         REAL NOT NULL DEFAULT 0.0,
  active_manpower  INTEGER NOT NULL DEFAULT 0,
  leadership_state INTEGER NOT NULL DEFAULT 0,
  civil_war_active INTEGER NOT NULL DEFAULT 0 CHECK (civil_war_active IN (0, 1))
) STRICT;

CREATE TABLE IF NOT EXISTS world_sim_tickers (
  symbol            TEXT PRIMARY KEY,
  display_name      TEXT NOT NULL,
  linked_faction_id INTEGER NOT NULL DEFAULT 0,
  price             REAL NOT NULL,
  open_price        REAL NOT NULL,
  prev_close        REAL NOT NULL,
  fundamental_value REAL NOT NULL
) STRICT, WITHOUT ROWID;

CREATE TABLE IF NOT EXISTS world_sim_contracts (
  contract_id        INTEGER PRIMARY KEY,
  channel            INTEGER NOT NULL,
  kind               INTEGER NOT NULL,
  status             INTEGER NOT NULL,
  sponsor_faction_id INTEGER NOT NULL,
  target_node_id     INTEGER NOT NULL,
  reward_eddies      INTEGER NOT NULL,
  title              TEXT NOT NULL
) STRICT;
