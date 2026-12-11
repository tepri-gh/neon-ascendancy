#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "store.hpp"
#include "test_temp_dir.hpp"
#include "world_sim.hpp"
#include "world_sim_codec.hpp"

namespace {

int g_store_failures = 0;

#define ST_CHECK(expr)                                                               \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_store_failures;                                                            \
      return;                                                                        \
    }                                                                                \
  } while (0)

void TestWorldDbV3LoadingAndBootstrapping(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));

  // Verify baked v3 tables.
  ST_CHECK(world.TerritoryNodeLinks().size() == 212U);
  ST_CHECK(world.RevenueStreams().size() == 27U);
  ST_CHECK(world.MarketTickerSeeds().size() == 24U);
  for (const char* pillar : {"economy", "territory", "politics", "military", "espionage", "market", "ai"}) {
    ST_CHECK(!world.PillarTunablesJson(pillar).empty());
  }

  // Verify full 123-node WorldSimDefs & initial WorldSimState bootstrap straight from world.db v3.
  const auto defs = world.BuildWorldSimDefs();
  ST_CHECK(defs.territory.nodes.size() == 123U);
  ST_CHECK(defs.territory.links.size() == 212U);
  ST_CHECK(defs.economy.nodes.size() == 123U);
  ST_CHECK(defs.economy.revenue_streams.size() == 27U);

  WorldSimEngine sim(defs);
  const int32_t t0 = kDailySettlementOffsetSeconds;
  const auto st = world.BuildInitialWorldSimState(sim, 2077ULL, t0);
  ST_CHECK(st.territory.nodes.size() == 123U);
  ST_CHECK(st.economy.nodes.size() == 123U);
  ST_CHECK(st.market.tickers.size() == 24U);
  ST_CHECK(MarketEngine::FindTickerConst(st.market, "KROG") != nullptr);
  ST_CHECK(MarketEngine::FindTickerByFactionConst(st.market, kMarketScavFactionId) == nullptr);
  ST_CHECK(!st.people.All().empty());
}

void TestWorldSimCodecLosslessRoundTripAndCrcGuard(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));

  WorldSimEngine sim(world.BuildWorldSimDefs());
  const int32_t t0 = kDailySettlementOffsetSeconds; // Day 0, 09:30 AM (Monday open)
  auto st = world.BuildInitialWorldSimState(sim, 7777ULL, t0);

  // Fund player wallet, open a long & short position, and run 10 days of live Night City simulation.
  st.economy.player.pending_wallet_payout = 100000;
  WorldSimStepResult cmd_out;
  ST_CHECK(sim.PlaceMarketOrder(st, kPlayerTraderId, "ARSK", OrderSide::BuyLong, 25, t0 + 1800, cmd_out, 100000).ok);
  ST_CHECK(sim.PlaceMarketOrder(st, kPlayerTraderId, "KROG", OrderSide::OpenShort, 40, t0 + 1800, cmd_out, 100000).ok);
  (void)sim.AdvanceTime(st, t0 + 10 * kSecondsPerDay);

  // Accept the first offered contract if any exists on the live board.
  for (const auto& c : st.ai.contracts) {
    if (c.status == ContractStatus::Offered) {
      (void)sim.AcceptContract(st, c.contract_id, t0 + 10 * kSecondsPerDay, cmd_out);
      break;
    }
  }

  // Deterministic double-encode check.
  const auto blob_a = EncodeWorldSimSnapshot(st);
  const auto blob_b = EncodeWorldSimSnapshot(st);
  ST_CHECK(!blob_a.empty());
  ST_CHECK(blob_a == blob_b);

  // Lossless decode check across all 7 pillars + PersonLedger.
  WorldSimState decoded;
  ST_CHECK(DecodeWorldSimSnapshot(blob_a, decoded));
  ST_CHECK(decoded.clock.last_processed_seconds == st.clock.last_processed_seconds);
  ST_CHECK(decoded.clock.day_index == st.clock.day_index);
  ST_CHECK(decoded.clock.week_index == st.clock.week_index);
  ST_CHECK(decoded.economy.player.pending_wallet_payout == st.economy.player.pending_wallet_payout);
  ST_CHECK(decoded.economy.factions.size() == st.economy.factions.size());
  ST_CHECK(decoded.territory.nodes.size() == st.territory.nodes.size());
  ST_CHECK(decoded.politics.factions.size() == st.politics.factions.size());
  ST_CHECK(decoded.military.blocs.size() == st.military.blocs.size());
  ST_CHECK(decoded.espionage.ops.size() == st.espionage.ops.size());
  ST_CHECK(decoded.market.tickers.size() == st.market.tickers.size());
  ST_CHECK(decoded.market.positions.size() == st.market.positions.size());
  ST_CHECK(decoded.market.news_feed.size() == st.market.news_feed.size());
  ST_CHECK(decoded.ai.postures.size() == st.ai.postures.size());
  ST_CHECK(decoded.ai.contracts.size() == st.ai.contracts.size());
  ST_CHECK(decoded.people.All().size() == st.people.All().size());

  // Re-encoding decoded state produces byte-identical output!
  ST_CHECK(EncodeWorldSimSnapshot(decoded) == blob_a);

  // Corrupting any byte fails CRC32 check cleanly.
  auto bad = blob_a;
  bad[bad.size() / 2U] ^= 0x5AU;
  WorldSimState junk;
  ST_CHECK(!DecodeWorldSimSnapshot(bad, junk));
}

// Test-side CRC32 (same polynomial as the codec) so a v5 blob can be rebuilt by hand.
uint32_t TestCrc32(const uint8_t* data, size_t len) {
  uint32_t crc = 0xFFFFFFFFU;
  for (size_t i = 0; i < len; ++i) {
    crc ^= static_cast<uint32_t>(data[i]);
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1U) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
  }
  return ~crc;
}

// P-06: v6 carries NCPD bounty contract fields and hustle site cooldowns; a v5 save still loads.
void TestWorldSimCodecV6BountyFieldsAndV5Compat(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());
  auto st = world.BuildInitialWorldSimState(sim, 6060ULL, kDailySettlementOffsetSeconds);

  // The last contract is a known bounty, so its v6 tail is directly followed by the cooldown map.
  DynamicContract bounty;
  bounty.contract_id = st.ai.next_contract_id++;
  bounty.kind = ContractKind::NcpdBounty;
  bounty.status = ContractStatus::Accepted;
  bounty.sponsor_faction_id = kNcpdFactionId;
  bounty.target_faction_id = 3;
  bounty.reward_eddies = 7100;
  bounty.title = "NCPD Warrant [High]: codec probe";
  bounty.briefing = "codec-v6-probe-briefing-unique";
  bounty.target_site_id = 4321;
  bounty.bounty_tier = 3;
  bounty.bounty_target_name = "Sable \"Kilo\" Kessler";
  bounty.bounty_clear_bonus = 1200;
  bounty.bounty_street_cred = 500;
  st.ai.contracts.push_back(bounty);
  st.ai.site_cooldowns = {{4321, 900000}, {77, 123456}};

  const auto blob = EncodeWorldSimSnapshot(st);
  WorldSimState v6;
  ST_CHECK(DecodeWorldSimSnapshot(blob, v6));
  ST_CHECK(v6.ai.site_cooldowns == st.ai.site_cooldowns);
  const auto& got = v6.ai.contracts.back();
  ST_CHECK(got.kind == ContractKind::NcpdBounty);
  ST_CHECK(got.target_site_id == 4321 && got.bounty_tier == 3);
  ST_CHECK(got.bounty_target_name == bounty.bounty_target_name);
  ST_CHECK(got.bounty_clear_bonus == 1200 && got.bounty_street_cred == 500);
  ST_CHECK(EncodeWorldSimSnapshot(v6) == blob);

  // Rebuild the same snapshot as a v5 blob: drop the v6 contract fields of every contract and the
  // cooldown map, set the version to 5, and re-seal the CRC.
  std::vector<uint8_t> v5;
  {
    // Every contract's v6 tail sits right after its briefing string. Walk contracts in order by
    // locating each briefing (Str = u16 length + bytes) after the previous match.
    std::vector<uint8_t> body(blob.begin(), blob.end() - 4);
    size_t cursor = 0;
    size_t after_last_tail = 0;
    std::vector<std::pair<size_t, size_t>> cuts;  // [start, end) ranges to remove.
    for (const auto& c : st.ai.contracts) {
      std::vector<uint8_t> needle;
      const auto len = static_cast<uint16_t>(c.briefing.size());
      needle.push_back(static_cast<uint8_t>(len & 0xFFU));
      needle.push_back(static_cast<uint8_t>(len >> 8U));
      needle.insert(needle.end(), c.briefing.begin(), c.briefing.end());
      const auto it = std::search(body.begin() + static_cast<std::ptrdiff_t>(cursor), body.end(),
                                  needle.begin(), needle.end());
      ST_CHECK(it != body.end());
      const size_t tail = static_cast<size_t>(it - body.begin()) + needle.size();
      const size_t tail_len = 4U + 1U + 2U + c.bounty_target_name.size() + 8U + 4U;
      cuts.emplace_back(tail, tail + tail_len);
      cursor = tail + tail_len;
      after_last_tail = cursor;
    }
    const size_t map_len = 4U + 8U * st.ai.site_cooldowns.size();
    cuts.emplace_back(after_last_tail, after_last_tail + map_len);
    size_t from = 0;
    for (const auto& [a, b] : cuts) {
      v5.insert(v5.end(), body.begin() + static_cast<std::ptrdiff_t>(from),
                body.begin() + static_cast<std::ptrdiff_t>(a));
      from = b;
    }
    v5.insert(v5.end(), body.begin() + static_cast<std::ptrdiff_t>(from), body.end());
    v5[2] = 5U;
    v5[3] = 0U;
    const uint32_t crc = TestCrc32(v5.data(), v5.size());
    for (int i = 0; i < 4; ++i) v5.push_back(static_cast<uint8_t>((crc >> (i * 8)) & 0xFFU));
  }
  WorldSimState old;
  ST_CHECK(DecodeWorldSimSnapshot(v5, old));
  ST_CHECK(old.ai.contracts.size() == st.ai.contracts.size());
  ST_CHECK(old.ai.site_cooldowns.empty());
  const auto& legacy = old.ai.contracts.back();
  ST_CHECK(legacy.kind == ContractKind::NcpdBounty && legacy.briefing == bounty.briefing);
  ST_CHECK(legacy.target_site_id == 0 && legacy.bounty_tier == 0 && legacy.bounty_target_name.empty());
  ST_CHECK(old.people.All().size() == st.people.All().size());
  ST_CHECK(old.market.tickers.size() == st.market.tickers.size());
}

void TestPlaythroughDbWorldSimSaveBranching(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());

  neon::test::ScopedTempDir tmp_dir;
  ST_CHECK(tmp_dir.Ok());
  const auto tmp_db = tmp_dir.Path("neon_test_world_sim_pt.db");

  const int32_t t0 = kDailySettlementOffsetSeconds;
  PlaythroughDb pt;
  SimState legacy;
  WorldSimState ws0;

  // 1. Fresh session at rev 0.
  auto b0 = pt.SessionBegin(tmp_db, world, 0, 0xCAFEBABEU, 0x12345678U, 0, t0, legacy);
  ST_CHECK(b0.status == SessionStatus::Created && b0.durable_revision == 0);
  ST_CHECK(pt.RestoreOrInitWorldSim(world, sim, 0, b0.durable_revision, t0, ws0, err));
  ST_CHECK(MarketEngine::FindPositionConst(ws0.market, kPlayerTraderId, "ARSK") == nullptr);

  // 2. Branch A: buy 30 ARSK, advance 3 days -> commit rev R1.
  WorldSimStepResult out;
  ST_CHECK(sim.PlaceMarketOrder(ws0, kPlayerTraderId, "ARSK", OrderSide::BuyLong, 30, t0 + 1800, out, 100000).ok);
  (void)sim.AdvanceTime(ws0, t0 + 3 * kSecondsPerDay);
  const int32_t rev_r1 = pt.CommitWorldSimAdvance(legacy, ws0, err);
  ST_CHECK(rev_r1 == 1);

  // 3. Continue Branch A another 4 days -> commit rev R2.
  (void)sim.AdvanceTime(ws0, t0 + 7 * kSecondsPerDay);
  const int32_t rev_r2 = pt.CommitWorldSimAdvance(legacy, ws0, err);
  ST_CHECK(rev_r2 == 2);
  ST_CHECK(pt.Close(true));

  // 4. Reload older save at anchor_revision = 0 -> must restore exact Day-0 state (0 ARSK shares!).
  SimState legacy_r0;
  WorldSimState ws_restored_r0;
  auto b_r0 = pt.SessionBegin(tmp_db, world, PlaythroughDb::kSchemaVersion, 0xCAFEBABEU, 0x12345678U, 0, t0, legacy_r0);
  ST_CHECK(b_r0.status == SessionStatus::Restored && b_r0.durable_revision == 3);
  ST_CHECK(pt.RestoreOrInitWorldSim(world, sim, 0, b_r0.durable_revision, t0, ws_restored_r0, err));
  ST_CHECK(ws_restored_r0.clock.day_index == 0);
  ST_CHECK(MarketEngine::FindPositionConst(ws_restored_r0.market, kPlayerTraderId, "ARSK") == nullptr);
  ST_CHECK(pt.Close(true));

  // 5. Reload manual save at anchor_revision = R1 (rev 1) -> must restore exact Day-3 state with 30 ARSK!
  SimState legacy_r1;
  WorldSimState ws_restored_r1;
  auto b_r1 = pt.SessionBegin(tmp_db, world, PlaythroughDb::kSchemaVersion, 0xCAFEBABEU, 0x12345678U, rev_r1, t0, legacy_r1);
  ST_CHECK(b_r1.status == SessionStatus::Restored && b_r1.durable_revision == 4);
  ST_CHECK(pt.RestoreOrInitWorldSim(world, sim, rev_r1, b_r1.durable_revision, t0, ws_restored_r1, err));
  ST_CHECK(ws_restored_r1.clock.day_index == 3);
  const auto* pos_r1 = MarketEngine::FindPositionConst(ws_restored_r1.market, kPlayerTraderId, "ARSK");
  ST_CHECK(pos_r1 != nullptr && pos_r1->shares == 30);
  ST_CHECK(pt.Close(true));
}

void TestFoundedOrganizationsSurviveSaveLoad(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));
  const WorldSimEngine engine(world.BuildWorldSimDefs());
  const int32_t t0 = kDailySettlementOffsetSeconds;
  neon::test::ScopedTempDir tmp_dir;
  ST_CHECK(tmp_dir.Ok());
  const auto path = tmp_dir.Path("neon_test_org_founding.db");

  PlaythroughDb db;
  SimState legacy;
  WorldSimState state;
  const auto session = db.SessionBegin(path, world, 0, 0xF0U, 0xCAFEU, 0, t0, legacy);
  ST_CHECK(session.status == SessionStatus::Created);
  ST_CHECK(db.RestoreOrInitWorldSim(world, engine, 0, session.durable_revision, t0, state, err));

  const auto gang = engine.FoundPlayerOrg(
      state, "Savepoint Crew", false, 0, "player_shadow_syndicate", t0, WorldSimEngine::PlayerOrgFoundingFee(false));
  ST_CHECK(gang.Ok());
  const auto left = engine.LeaveFaction(state, t0 + 1);
  ST_CHECK(left.Ok());
  const auto corp = engine.FoundPlayerOrg(
      state, "Savepoint Industries", true, 0, "player_apex_exo", t0 + 2, WorldSimEngine::PlayerOrgFoundingFee(true));
  ST_CHECK(corp.Ok());
  const int32_t revision = db.CommitWorldSimAdvance(legacy, state, err, {gang.event, left.event, corp.event});
  ST_CHECK(revision == 1);

  // A failed market live-view write must roll back the revision and the organization event.
  auto broken = state;
  broken.market.tickers.push_back(state.market.tickers.back());
  ST_CHECK(db.CommitWorldSimAdvance(legacy, broken, err, {corp.event}) == 0);
  ST_CHECK(db.DurableRevision() == revision);
  ST_CHECK(db.Close());

  SimState reopened_legacy;
  const auto reopened = db.SessionBegin(
      path, world, PlaythroughDb::kSchemaVersion, 0xF0U, 0xCAFEU, revision, t0, reopened_legacy);
  ST_CHECK(reopened.status == SessionStatus::Restored && reopened.durable_revision == revision + 1);
  WorldSimState restored;
  ST_CHECK(db.RestoreOrInitWorldSim(world, engine, revision, reopened.durable_revision, t0, restored, err));
  ST_CHECK(EncodeWorldSimSnapshot(restored) == EncodeWorldSimSnapshot(state));
  ST_CHECK(restored.economy.player.faction_id == corp.event.a);
  ST_CHECK(restored.economy.player.rank == PlayerRank::Leader);
  ST_CHECK(restored.economy.player.joined_game_seconds == t0 + 2);
  const auto* founder = PoliticsEngine::FindFactionConst(restored.politics, corp.event.a);
  ST_CHECK(founder != nullptr && founder->player_founded && founder->display_name == "Savepoint Industries");
  const auto* gang_economy = EconomyEngine::FindFactionConst(restored.economy, gang.event.a);
  ST_CHECK(gang_economy != nullptr && gang_economy->special_track_code == "player_shadow_syndicate");
  const auto* ticker = MarketEngine::FindTickerByFactionConst(restored.market, corp.event.a);
  ST_CHECK(ticker != nullptr && ticker->kind == TickerKind::PlayerCorp);
  ST_CHECK(db.Close());
}

// Escrowed queued orders and unclaimed market settlements survive save/load exactly once: a save
// anchored before a drain still owes the credit, a save anchored after it does not.
void TestMarketEscrowAndSettlementPersistAcrossSaveLoad(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());

  neon::test::ScopedTempDir tmp_dir;
  ST_CHECK(tmp_dir.Ok());
  const auto tmp_db = tmp_dir.Path("neon_test_market_settlement_pt.db");

  const int32_t t_closed = kDailySettlementOffsetSeconds - 90 * 60; // Monday 08:00, exchange closed
  PlaythroughDb pt;
  SimState legacy;
  WorldSimState ws;
  auto b0 = pt.SessionBegin(tmp_db, world, 0, 0xFEEDF00DU, 0x0BADCAFEU, 0, t_closed, legacy);
  ST_CHECK(b0.status == SessionStatus::Created);
  ST_CHECK(pt.RestoreOrInitWorldSim(world, sim, 0, b0.durable_revision, t_closed, ws, err));

  WorldSimStepResult out;
  const auto queued = sim.PlaceMarketOrder(
      ws, kPlayerTraderId, "ARSK", OrderSide::BuyLong, 5, t_closed, out, 100000);
  ST_CHECK(queued.ok && queued.queued_for_open && queued.cash_delta < 0);
  const int64_t escrow = -queued.cash_delta;
  ws.market.player_pending_cash_settlement = 1234; // e.g. an unclaimed dividend

  // Codec round trip keeps both fields byte-exact.
  const auto blob = EncodeWorldSimSnapshot(ws);
  WorldSimState decoded;
  ST_CHECK(DecodeWorldSimSnapshot(blob, decoded));
  ST_CHECK(decoded.market.queued_orders.size() == 1U);
  ST_CHECK(decoded.market.queued_orders[0].escrowed_cash == escrow);
  ST_CHECK(decoded.market.player_pending_cash_settlement == 1234);
  ST_CHECK(EncodeWorldSimSnapshot(decoded) == blob);

  const int32_t rev_owed = pt.CommitWorldSimAdvance(legacy, ws, err);
  ST_CHECK(rev_owed > 0);
  ST_CHECK(sim.DrainPlayerMarketSettlement(ws) == 1234);
  const int32_t rev_paid = pt.CommitWorldSimAdvance(legacy, ws, err);
  ST_CHECK(rev_paid > rev_owed);
  ST_CHECK(pt.Close(true));

  const auto restore = [&](int32_t anchor, WorldSimState& into) {
    SimState legacy_r;
    auto b = pt.SessionBegin(tmp_db, world, PlaythroughDb::kSchemaVersion, 0xFEEDF00DU,
                             0x0BADCAFEU, anchor, t_closed, legacy_r);
    std::string rerr;
    const bool ok = b.status == SessionStatus::Restored &&
                    pt.RestoreOrInitWorldSim(world, sim, anchor, b.durable_revision, t_closed,
                                             into, rerr);
    return pt.Close(true) && ok;
  };

  WorldSimState before_drain;
  ST_CHECK(restore(rev_owed, before_drain));
  ST_CHECK(before_drain.market.player_pending_cash_settlement == 1234);
  ST_CHECK(MarketEngine::ComputeTraderEscrow(before_drain.market, kPlayerTraderId) == escrow);

  WorldSimState after_drain;
  ST_CHECK(restore(rev_paid, after_drain));
  ST_CHECK(after_drain.market.player_pending_cash_settlement == 0);
  ST_CHECK(MarketEngine::ComputeTraderEscrow(after_drain.market, kPlayerTraderId) == escrow);
}

// Little-endian helpers that mirror the snapshot codec, used to rebuild a pre-v6 payload.
void PutU32(std::vector<uint8_t>& out, uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFU));
}

void PutStr(std::vector<uint8_t>& out, const std::string& v) {
  out.push_back(static_cast<uint8_t>(v.size() & 0xFFU));
  out.push_back(static_cast<uint8_t>((v.size() >> 8U) & 0xFFU));
  out.insert(out.end(), v.begin(), v.end());
}

uint32_t Crc32(const std::vector<uint8_t>& data, size_t len) {
  uint32_t crc = 0xFFFFFFFFU;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1U) ^ (0xEDB88320U & (0U - (crc & 1U)));
  }
  return ~crc;
}

void TestCityHallV5SaveMigratesToV6(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());
  auto st = world.BuildInitialWorldSimState(sim, 5150ULL, kDailySettlementOffsetSeconds);

  // City Hall as a v5 build left it: frozen countdown and placeholder candidate names. The v6
  // fields get distinctive values so their encoded block can be located and cut out.
  auto& ch = st.politics.city_hall;
  ch.days_until_next_election = 0;
  ch.party_candidates = {"pro_corp_replacement_3", "Jefferson Peralez", "Street Coalition Candidate"};
  ch.mayor_person_id = 987654;
  ch.mayor_display_name = "MIGRATE-MAYOR";
  ch.deputy_mayor_person_id = 987655;
  ch.deputy_mayor_display_name = "MIGRATE-DEPUTY";
  ch.party_candidate_person_ids = {0, 0, 0};
  ch.district_mobilization = {0.0, 0.0, 0.0};
  ch.backer_contributions.clear();
  ch.backer_party.clear();
  ch.faction_donation_count.clear();
  ch.mobilized_sub_districts.clear();
  ch.mayor_top_backers.clear();
  ch.active_city_policies.clear();

  std::vector<uint8_t> v6_block;
  PutU32(v6_block, 987654U);
  PutStr(v6_block, "MIGRATE-MAYOR");
  PutU32(v6_block, 987655U);
  PutStr(v6_block, "MIGRATE-DEPUTY");
  for (int i = 0; i < 3; ++i) PutU32(v6_block, 0U);              // candidate person ids
  v6_block.insert(v6_block.end(), 3U * sizeof(double), 0U);       // district mobilization
  for (int i = 0; i < 6; ++i) PutU32(v6_block, 0U);              // 4 maps, backers, policies

  auto blob = EncodeWorldSimSnapshot(st);
  const auto at = std::search(blob.begin(), blob.end(), v6_block.begin(), v6_block.end());
  ST_CHECK(at != blob.end());
  blob.erase(at, at + static_cast<std::ptrdiff_t>(v6_block.size()));
  blob[2] = 5U; // format version (little-endian u16 after the magic)
  blob[3] = 0U;
  const size_t body = blob.size() - 4U;
  const uint32_t crc = Crc32(blob, body);
  for (int i = 0; i < 4; ++i) blob[body + static_cast<size_t>(i)] = static_cast<uint8_t>((crc >> (i * 8)) & 0xFFU);

  WorldSimState migrated;
  ST_CHECK(DecodeWorldSimSnapshot(blob, migrated));
  const auto& mh = migrated.politics.city_hall;
  ST_CHECK(mh.days_until_next_election == 90);
  ST_CHECK(mh.party_candidates[0] == ReplacementPoliticianName(CityParty::ProCorp, 1));
  ST_CHECK(mh.party_candidates[2] == "Mateo \"Slick\" Vargas");
  ST_CHECK(mh.mayor_display_name == mh.party_candidates[0]);
  ST_CHECK((mh.mayor_top_backers == std::vector<int32_t>{20, 21, 50}));
  ST_CHECK(mh.active_city_policies.size() == 1U);
  ST_CHECK(mh.active_city_policies[0].policy_code == kStarterCityPolicyCode);
  ST_CHECK(mh.active_city_policies[0].expires_day == migrated.politics.current_day_index + 30);

  // Every candidate and the seated mayor link to a Politician record with the same name, reusing
  // the canonical lore records instead of duplicating them.
  for (size_t i = 0; i < 3; ++i) {
    const auto* person = migrated.people.Find(mh.party_candidate_person_ids[i]);
    ST_CHECK(person != nullptr && person->role == PersonRole::Politician);
    ST_CHECK(person->display_name == mh.party_candidates[i]);
  }
  ST_CHECK(mh.mayor_person_id == mh.party_candidate_person_ids[0]);
  ST_CHECK(migrated.people.Find(mh.party_candidate_person_ids[1])->record_id == "Character.Jefferson_Peralez");
  int32_t peralez_records = 0;
  for (const auto& p : migrated.people.All()) {
    peralez_records += (p.display_name == "Jefferson Peralez") ? 1 : 0;
  }
  ST_CHECK(peralez_records == 1);

  // The migrated state saves as v6 and round-trips every new City Hall field.
  migrated.politics.city_hall.backer_contributions[11] = 12.5;
  migrated.politics.city_hall.backer_party[11] = CityParty::Federalist;
  migrated.politics.city_hall.faction_donation_count[11] = 2;
  migrated.politics.city_hall.mobilized_sub_districts[7] = 11;
  migrated.politics.city_hall.district_mobilization[1] = 4.0;
  const auto v6 = EncodeWorldSimSnapshot(migrated);
  ST_CHECK(v6[2] == kWorldSimPayloadFormatVersion);
  WorldSimState reloaded;
  ST_CHECK(DecodeWorldSimSnapshot(v6, reloaded));
  ST_CHECK(EncodeWorldSimSnapshot(reloaded) == v6);
  const auto& rh = reloaded.politics.city_hall;
  ST_CHECK(rh.mayor_display_name == mh.mayor_display_name && rh.mayor_person_id == mh.mayor_person_id);
  ST_CHECK(rh.backer_party.at(11) == CityParty::Federalist && rh.faction_donation_count.at(11) == 2);
  ST_CHECK(rh.mobilized_sub_districts.at(7) == 11 && rh.district_mobilization[1] == 4.0);
  ST_CHECK(rh.active_city_policies.size() == 1U && rh.active_city_policies[0].policy_code == kStarterCityPolicyCode);
}

} // namespace

int RunWorldSimStoreTests(const std::string& world_db_path) {
  g_store_failures = 0;
  TestWorldDbV3LoadingAndBootstrapping(world_db_path);
  TestWorldSimCodecLosslessRoundTripAndCrcGuard(world_db_path);
  TestWorldSimCodecV6BountyFieldsAndV5Compat(world_db_path);
  TestPlaythroughDbWorldSimSaveBranching(world_db_path);
  TestFoundedOrganizationsSurviveSaveLoad(world_db_path);
  TestMarketEscrowAndSettlementPersistAcrossSaveLoad(world_db_path);
  TestCityHallV5SaveMigratesToV6(world_db_path);
  if (g_store_failures == 0) {
    std::cout << "WorldDb v3 & PlaythroughDb v2 WorldSim persistence tests passed.\n";
  }
  return g_store_failures;
}
