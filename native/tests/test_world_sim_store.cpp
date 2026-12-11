#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <utility>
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

// Test-side CRC32 (same polynomial as the codec) so a corrupted blob can be re-sealed.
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

// A save whose element counts are corrupt but whose CRC is valid must fail to decode, not
// allocate. A count past the bytes left once read 1.97e9 and the decoder took 25 GB of RAM and
// 32 GB of swap before the OOM killer stopped it. Four 0xFF bytes are written at offsets spread
// over a real save, the CRC re-sealed, and each blob decoded.
void TestWorldSimCodecRejectsCorruptCounts(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());
  const auto st = world.BuildInitialWorldSimState(sim, 4242ULL, kDailySettlementOffsetSeconds);
  const auto blob = EncodeWorldSimSnapshot(st);
  ST_CHECK(blob.size() > 64U);
  const size_t body = blob.size() - 4U;
  int rejected = 0;
  for (size_t at = 4U; at + 4U <= body; at += 131U) {
    std::vector<uint8_t> bad(blob.begin(), blob.begin() + static_cast<std::ptrdiff_t>(body));
    for (size_t i = 0; i < 4U; ++i) bad[at + i] = 0xFFU;
    const uint32_t crc = TestCrc32(bad.data(), bad.size());
    for (int i = 0; i < 4; ++i) bad.push_back(static_cast<uint8_t>((crc >> (i * 8)) & 0xFFU));
    WorldSimState out;
    rejected += DecodeWorldSimSnapshot(bad, out) ? 0 : 1;
  }
  ST_CHECK(rejected > 0);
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

  // The same snapshot written as a real v5 save: no v6 contract fields, no cooldown map.
  const auto v5 = EncodeWorldSimSnapshot(st, 5);
  ST_CHECK(!v5.empty() && v5[2] == 5U && v5[3] == 0U);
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

  // Written as a real v5 save: the v6 City Hall block (roster links, backing, policies) is left out.
  const auto blob = EncodeWorldSimSnapshot(st, 5);
  ST_CHECK(!blob.empty() && blob[2] == 5U && blob[3] == 0U);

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

void TestDay0WorldActivitySeeded(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());
  const int32_t t0 = kDailySettlementOffsetSeconds;
  const auto st = world.BuildInitialWorldSimState(sim, 2077ULL, t0);

  // Canonical lore rivalries start Hostile.
  for (const auto& [a, b] : {std::pair{20, 21}, {2, 11}, {3, 4}, {8, 9}, {5, 10}, {1, 2}}) {
    ST_CHECK(sim.Politics().GetRelation(st.politics, a, b) == RelationLevel::Hostile);
  }

  // Starting intel comes from base daily intel, clamped to 25..75 (before Day-0 ops spend it).
  for (const auto& ef : st.economy.factions) {
    double spent = 0.0;
    for (const auto& op : st.espionage.ops) {
      if (op.sponsor_faction_id == ef.faction_id) {
        spent += sim.Espionage().Tunables().op_specs[static_cast<size_t>(op.kind)].intel_cost;
      }
    }
    ST_CHECK(ef.intel + spent >= 25.0 && ef.intel + spent <= 75.0);
  }

  // Postures are classified on Day 0, not left at the Consolidate default for a week.
  const auto snap = sim.BuildFactionAiSnapshot(st);
  for (const auto& f : snap.factions) {
    if (f.node_count > 0) {
      ST_CHECK(FactionAiEngine::FindPostureConst(st.ai, f.faction_id) != nullptr);
    }
  }
  ST_CHECK(FactionAiEngine::FindPostureConst(st.ai, kAiScavFactionId)->posture ==
           StrategicPosture::SwarmRaid);

  // 1-2 campaigns per faction (>= 2 nodes: 1, >= 9 nodes: 2), Scav borders first, staggered phases.
  int32_t scav_targets = 0;
  int32_t recon = 0;
  int32_t prep = 0;
  for (const auto& f : snap.factions) {
    if (f.is_scav) continue;
    const auto* posture = FactionAiEngine::FindPostureConst(st.ai, f.faction_id);
    int32_t count = 0;
    for (const auto& c : st.ai.campaigns) {
      if (c.faction_id != f.faction_id) continue;
      ++count;
      const auto* tn = FactionAiEngine::FindNodeSnap(snap, c.target_node_id);
      ST_CHECK(tn != nullptr && tn->controller_faction_id == c.target_faction_id);
      ST_CHECK(c.target_faction_id != f.faction_id);
      ST_CHECK(c.is_scav_target == (c.target_faction_id == kAiScavFactionId));
      const bool stronghold =
          tn->is_hq || tn->size == NodeSize::Large || tn->size == NodeSize::VeryLarge;
      ST_CHECK(c.prep_ops_required == (c.is_scav_target ? 1 : (stronghold ? 2 : 1)));
      scav_targets += c.is_scav_target ? 1 : 0;
      recon += c.phase == CampaignPhase::Recon ? 1 : 0;
      prep += c.phase == CampaignPhase::CovertPrep ? 1 : 0;
    }
    const int32_t cap = f.node_count >= 9 ? 2 : (f.node_count >= 2 ? 1 : 0);
    ST_CHECK(count <= cap);
    if (posture->posture != StrategicPosture::Defend && cap > 0) {
      ST_CHECK(count >= 1);
    }
  }
  ST_CHECK(scav_targets >= 6);
  ST_CHECK(recon > prep && prep > 0);

  // 4-6 live AI prep ops, each linked to its campaign.
  int32_t linked_ops = 0;
  for (const auto& c : st.ai.campaigns) {
    if (c.active_op_id <= 0) continue;
    const auto* op = EspionageEngine::FindOpConst(st.espionage, c.active_op_id);
    ST_CHECK(op != nullptr && op->status == CovertOpStatus::Active && op->sponsor_faction_id == c.faction_id &&
             op->target_node_id == c.target_node_id && !op->in_world_player_contract);
    ++linked_ops;
  }
  ST_CHECK(linked_ops >= 4 && linked_ops <= 6);

  // Minute-1 faction and fixer board: 6-8 campaign jobs (including Scav targets) + 4 fixer gigs.
  // NCPD bounties have their own rotation and do not count toward these slots.
  int32_t offered = 0;
  int32_t fixer = 0;
  int32_t campaign_jobs = 0;
  int32_t op_takeovers = 0;
  int32_t scav_jobs = 0;
  for (const auto& c : st.ai.contracts) {
    if (c.status != ContractStatus::Offered || c.kind == ContractKind::NcpdBounty) continue;
    ++offered;
    if (c.fixer_id > 0) {
      ++fixer;
      ST_CHECK(c.sponsor_faction_id == 0 && IsIndependentFixerContractKind(c.kind));
    } else if (c.campaign_id > 0) {
      ++campaign_jobs;
      op_takeovers += c.linked_op_id > 0 ? 1 : 0;
      scav_jobs += c.target_faction_id == kAiScavFactionId ? 1 : 0;
      ST_CHECK(c.sponsor_faction_id != kAiScavFactionId);
    }
  }
  ST_CHECK(offered >= 10 && offered <= 12);
  ST_CHECK(fixer == 4);
  ST_CHECK(campaign_jobs >= 6 && campaign_jobs <= 8);
  ST_CHECK(op_takeovers == linked_ops);
  ST_CHECK(scav_jobs > 0);
}

void TestAllEightFixersPostGigsAndGhostBonus(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());
  const int32_t t0 = kDailySettlementOffsetSeconds;
  const auto base = world.BuildInitialWorldSimState(sim, 4242ULL, t0);

  // Day-0 board: at most one open offer per fixer.
  std::array<int32_t, 9> per_fixer{};
  for (const auto& c : base.ai.contracts) {
    if (c.status == ContractStatus::Offered && c.fixer_id > 0) {
      ST_CHECK(c.fixer_id <= 8);
      ++per_fixer[static_cast<size_t>(c.fixer_id)];
    }
  }
  for (const int32_t n : per_fixer) ST_CHECK(n <= 1);

  // Every fixer, Dexter DeShawn included, posts in their own turf when the others are busy.
  for (int32_t fid = 1; fid <= 8; ++fid) {
    auto st = base;
    for (auto& c : st.ai.contracts) {
      if (c.fixer_id > 0) c.status = ContractStatus::Expired;
    }
    for (int32_t other = 1; other <= 8; ++other) {
      st.ai.fixer_cooldowns[other] = other == fid ? 0 : t0 + kSecondsPerWeek;
    }
    std::vector<MissionEvent> evs;
    const auto snap = sim.BuildFactionAiSnapshot(st);
    sim.Ai().RefreshMissionBoard(st.ai, snap, t0, evs);
    const DynamicContract* gig = nullptr;
    for (const auto& c : st.ai.contracts) {
      if (c.status == ContractStatus::Offered && c.fixer_id > 0) {
        ST_CHECK(c.fixer_id == fid);
        gig = &c;
      }
    }
    ST_CHECK(gig != nullptr && gig->sponsor_faction_id == 0 && gig->reward_eddies >= 1000);
    ST_CHECK(IsIndependentFixerContractKind(gig->kind));
    ST_CHECK(gig->briefing.find(FixerDisplayNameById(fid)) != std::string::npos);
    const auto* node = FactionAiEngine::FindNodeSnap(snap, gig->target_node_id);
    ST_CHECK(node != nullptr);
    if (fid == static_cast<int32_t>(FixerId::DexterDeShawn)) {
      ST_CHECK(node->size == NodeSize::Medium || node->size == NodeSize::Large);
      ST_CHECK(gig->kind != ContractKind::BlackMarketDrop);
    } else {
      ST_CHECK(static_cast<int32_t>(FixerForDistrict(node->district_id)) == fid);
    }
  }

  // Ghost Bonus: an undetected covert gig pays +25%; gigs never touch a faction treasury.
  auto st = base;
  int32_t gig_id = 0;
  for (auto& c : st.ai.contracts) {
    if (c.status == ContractStatus::Offered && c.fixer_id > 0) {
      c.kind = ContractKind::WhistleblowerDrop;
      gig_id = c.contract_id;
      break;
    }
  }
  ST_CHECK(gig_id > 0);
  const auto gig = *FactionAiEngine::FindContractConst(st.ai, gig_id);
  int64_t treasuries_before = 0;
  for (const auto& ef : st.economy.factions) treasuries_before += ef.eddies;
  WorldSimStepResult out;
  ST_CHECK(sim.AcceptContract(st, gig_id, t0, out).ok);
  ST_CHECK(FactionAiEngine::FindContractConst(st.ai, gig_id)->linked_op_id == 0);
  const auto ghost = sim.CompleteContract(st, gig_id, true, false, t0 + 600, out);
  ST_CHECK(ghost.ok && ghost.reward_eddies == gig.reward_eddies + (gig.reward_eddies + 2) / 4);
  int64_t treasuries_after = 0;
  for (const auto& ef : st.economy.factions) treasuries_after += ef.eddies;
  ST_CHECK(treasuries_after == treasuries_before);
  ST_CHECK(st.ai.fixer_cooldowns.at(gig.fixer_id) >= t0 + 600 + 24 * kSecondsPerHour);
  ST_CHECK(st.ai.node_cooldowns.at(gig.target_node_id) >= t0 + 600 + 72 * kSecondsPerHour);

  // A loud run pays the listed reward only.
  auto loud = base;
  int32_t loud_id = 0;
  for (auto& c : loud.ai.contracts) {
    if (c.status == ContractStatus::Offered && c.fixer_id > 0) {
      c.kind = ContractKind::RogueDataWipe;
      loud_id = c.contract_id;
      break;
    }
  }
  ST_CHECK(sim.AcceptContract(loud, loud_id, t0, out).ok);
  const auto made = sim.CompleteContract(loud, loud_id, true, true, t0 + 600, out);
  ST_CHECK(made.ok && made.reward_eddies == FactionAiEngine::FindContractConst(loud.ai, loud_id)->reward_eddies);
}

void TestWorldSimCodecV6RoundTripAndV5Compat(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());
  const int32_t t0 = kDailySettlementOffsetSeconds;
  auto st = world.BuildInitialWorldSimState(sim, 6006ULL, t0);
  ST_CHECK(!st.ai.campaigns.empty());

  // Fill every v6 field with a non-default value.
  st.economy.nodes.front().intel_compromised_hours = 41;
  st.ai.campaigns.front().retry_after_seconds = t0 + 777;
  st.ai.campaigns.front().prep_ops_completed = 1;
  st.ai.node_cooldowns[st.economy.nodes.front().node_id] = t0 + 3600;
  st.ai.fixer_cooldowns[8] = t0 + 7200;
  OffscreenBattle bat;
  bat.battle_id = 9001;
  bat.target_node_id = st.economy.nodes.front().node_id;
  bat.status = BattleStatus::Aborted;
  bat.attacker_intel_bonus = 0.15;
  bat.defender_cover_penalty = -0.10;
  bat.defender_qrf_suppressed = true;
  st.military.battles.push_back(bat);

  WorldSimState loaded;
  ST_CHECK(DecodeWorldSimSnapshot(EncodeWorldSimSnapshot(st), loaded));
  ST_CHECK(loaded.economy.nodes.front().intel_compromised_hours == 41);
  ST_CHECK(loaded.ai.next_campaign_id == st.ai.next_campaign_id);
  ST_CHECK(loaded.ai.campaigns.size() == st.ai.campaigns.size());
  for (size_t i = 0; i < st.ai.campaigns.size(); ++i) {
    const auto& a = st.ai.campaigns[i];
    const auto& b = loaded.ai.campaigns[i];
    ST_CHECK(a.campaign_id == b.campaign_id && a.faction_id == b.faction_id &&
             a.target_node_id == b.target_node_id && a.target_faction_id == b.target_faction_id &&
             a.phase == b.phase && a.phase_entered_seconds == b.phase_entered_seconds &&
             a.prep_ops_completed == b.prep_ops_completed &&
             a.prep_ops_required == b.prep_ops_required && a.active_op_id == b.active_op_id &&
             a.active_battle_id == b.active_battle_id && a.is_scav_target == b.is_scav_target &&
             a.retry_after_seconds == b.retry_after_seconds);
  }
  ST_CHECK(loaded.ai.node_cooldowns == st.ai.node_cooldowns);
  ST_CHECK(loaded.ai.fixer_cooldowns == st.ai.fixer_cooldowns);
  ST_CHECK(loaded.ai.contracts.size() == st.ai.contracts.size());
  for (size_t i = 0; i < st.ai.contracts.size(); ++i) {
    ST_CHECK(loaded.ai.contracts[i].fixer_id == st.ai.contracts[i].fixer_id &&
             loaded.ai.contracts[i].campaign_id == st.ai.contracts[i].campaign_id &&
             loaded.ai.contracts[i].kind == st.ai.contracts[i].kind);
  }
  const auto* lb = MilitaryEngine::FindBattleConst(loaded.military, 9001);
  ST_CHECK(lb != nullptr && lb->attacker_intel_bonus == 0.15 && lb->defender_cover_penalty == -0.10 &&
           lb->defender_qrf_suppressed);

  // A real format-5 payload (no v6 fields) still loads, with v6 state at its defaults.
  WorldSimState empty;
  empty.economy.player.faction_reputation = 7;
  const auto v5 = EncodeWorldSimSnapshot(empty, 5);
  ST_CHECK(!v5.empty() && v5[2] == 5U && v5[3] == 0U);
  WorldSimState from_v5;
  ST_CHECK(DecodeWorldSimSnapshot(v5, from_v5));
  ST_CHECK(from_v5.economy.player.faction_reputation == 7);
  ST_CHECK(from_v5.ai.campaigns.empty() && from_v5.ai.next_campaign_id == 1);
  ST_CHECK(from_v5.ai.node_cooldowns.empty() && from_v5.ai.fixer_cooldowns.empty());
  // The same bytes labelled v6 are rejected (the v6 blocks are missing).
  std::vector<uint8_t> mislabelled(v5.begin(), v5.end() - 4);
  mislabelled[2] = 6;
  const uint32_t crc = TestCrc32(mislabelled.data(), mislabelled.size());
  for (int i = 0; i < 4; ++i) mislabelled.push_back(static_cast<uint8_t>(crc >> (8 * i)));
  ST_CHECK(!DecodeWorldSimSnapshot(mislabelled, from_v5));
}

void TestCanonicalMultiBlocSeedingDistributionAnd30DayStability(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());
  const int32_t t0 = kDailySettlementOffsetSeconds;
  auto st = world.BuildInitialWorldSimState(sim, 2077ULL, t0);

  // Verify bloc counts, unique IDs/names, valid faction ownership, and non-zero initial manpower.
  std::unordered_map<int32_t, std::vector<const BlocRuntime*>> blocs_by_faction;
  std::unordered_map<int32_t, const BlocRuntime*> bloc_by_id;
  for (const auto& b : st.politics.blocs) {
    ST_CHECK(b.bloc_id > 0);
    ST_CHECK(b.faction_id > 0);
    ST_CHECK(!b.display_name.empty());
    ST_CHECK(b.leader_person_id > 0);
    ST_CHECK(PoliticsEngine::FindFactionConst(st.politics, b.faction_id) != nullptr);
    ST_CHECK(!bloc_by_id.contains(b.bloc_id));
    bloc_by_id[b.bloc_id] = &b;
    blocs_by_faction[b.faction_id].push_back(&b);
  }

  // Major territorial factions (>= 2 starting nodes) must have 2-3 canonical lore blocs.
  for (int32_t fid : {1, 2, 20, 50}) {
    ST_CHECK(blocs_by_faction[fid].size() == 3U);
  }
  for (int32_t fid : {3, 4, 5, 6, 8, 9, 10, 11, 21}) {
    ST_CHECK(blocs_by_faction[fid].size() == 2U);
  }
  // Scavengers (7): 1-2 loose cells; single-node Kang Tao (22) & Biotechnica (23): 1 core bloc.
  ST_CHECK(blocs_by_faction[7].size() >= 1U && blocs_by_faction[7].size() <= 2U);
  ST_CHECK(blocs_by_faction[22].size() == 1U);
  ST_CHECK(blocs_by_faction[23].size() == 1U);

  // Verify NCPD MaxTac bloc traits & parameters, plus active elite response on Day 0.
  const BlocRuntime* maxtac = nullptr;
  for (const auto* b : blocs_by_faction[50]) {
    if (b->display_name == "MaxTac") {
      maxtac = b;
      break;
    }
  }
  ST_CHECK(maxtac != nullptr);
  ST_CHECK(std::find(maxtac->traits.begin(), maxtac->traits.end(), "elite_response") !=
           maxtac->traits.end());
  ST_CHECK(std::abs(maxtac->demand - 25.0) < 1e-6);
  ST_CHECK(std::abs(maxtac->severity - 2.0) < 1e-6);
  ST_CHECK(std::abs(maxtac->satisfaction - 78.0) < 1e-6);
  const auto mctx0 = sim.BuildMilitaryContext(st);
  ST_CHECK(sim.Military().HasActiveMaxTacEliteResponse(st.military, 50, mctx0));

  // Verify Maelstrom lore tension: Brick's Old Guard starts lower (~58) and holds All Foods.
  const BlocRuntime* brick_bloc = nullptr;
  for (const auto* b : blocs_by_faction[1]) {
    if (b->display_name == "Brick's Old Guard") {
      brick_bloc = b;
      break;
    }
  }
  ST_CHECK(brick_bloc != nullptr);
  ST_CHECK(brick_bloc->satisfaction >= 55.0 && brick_bloc->satisfaction <= 62.0);
  bool found_all_foods = false;
  for (const auto& tn : st.territory.nodes) {
    const auto* ndef = sim.Territory().FindNodeDef(tn.node_id);
    if (ndef != nullptr && ndef->code == "loc_q003_meat_factory") {
      found_all_foods = true;
      ST_CHECK(tn.bloc_id == brick_bloc->bloc_id);
    }
  }
  ST_CHECK(found_all_foods);

  // Verify starting node distribution, HQ ownership, leading bloc >= 50% influence, and manpower.
  std::unordered_map<int32_t, int32_t> nodes_per_bloc;
  std::unordered_map<int32_t, int32_t> nodes_per_faction;
  for (const auto& tn : st.territory.nodes) {
    const auto* b = bloc_by_id.contains(tn.bloc_id) ? bloc_by_id[tn.bloc_id] : nullptr;
    ST_CHECK(b != nullptr);
    ST_CHECK(b->faction_id == tn.controller_faction_id);
    nodes_per_bloc[tn.bloc_id] += 1;
    nodes_per_faction[tn.controller_faction_id] += 1;
    const auto* ndef = sim.Territory().FindNodeDef(tn.node_id);
    const auto* fp = PoliticsEngine::FindFactionConst(st.politics, tn.controller_faction_id);
    if (ndef != nullptr && ndef->is_hq && fp != nullptr) {
      ST_CHECK(tn.bloc_id == fp->leading_bloc_id);
    }
  }

  const auto pctx0 = sim.BuildPoliticsContext(st);
  for (const auto& f : st.politics.factions) {
    const auto& fblocs = blocs_by_faction[f.faction_id];
    ST_CHECK(!fblocs.empty());
    ST_CHECK(f.leading_bloc_id == fblocs.front()->bloc_id);
    const int32_t total_inf = sim.Politics().ComputeFactionTotalInfluence(st.politics, f.faction_id, pctx0);
    const int32_t lead_inf = sim.Politics().ComputeBlocInfluence(st.politics, f.leading_bloc_id, pctx0);
    ST_CHECK(total_inf > 0);
    ST_CHECK(lead_inf * 2 >= total_inf);
    const double ws = sim.Politics().ComputeWarSupport(st.politics, f.faction_id, pctx0);
    ST_CHECK(ws >= 55.0 && ws <= 100.0);

    for (const auto* b : fblocs) {
      if (nodes_per_faction[f.faction_id] >= static_cast<int32_t>(fblocs.size())) {
        ST_CHECK(nodes_per_bloc[b->bloc_id] >= 1);
      }
      const auto* bm = MilitaryEngine::FindBlocConst(st.military, b->bloc_id);
      ST_CHECK(bm != nullptr && bm->faction_id == f.faction_id);
      const int32_t node_inf = sim.Territory().ComputeBlocInfluence(st.territory, f.faction_id, b->bloc_id);
      ST_CHECK(bm->reserve_manpower == std::max(12, node_inf * 4));
      ST_CHECK(bm->reserve_manpower >= 12);
    }
  }

  for (const auto& ef : st.economy.factions) {
    ST_CHECK(ef.active_manpower ==
             sim.Military().ComputeFactionActiveHumanManpower(st.military, ef.faction_id, mctx0));
  }

  // Day-1 check: no unintended immediate civil wars after the first daily tick.
  (void)sim.AdvanceTime(st, t0 + kSecondsPerDay);
  for (const auto& f : st.politics.factions) {
    ST_CHECK(!f.civil_war_active);
    ST_CHECK(f.leadership_state == LeadershipState::Stable);
  }

  // 35-day simulation stability check: valid War Support, no mass Day-1-style collapse, lossless codec.
  for (int32_t day = 2; day <= 35; ++day) {
    (void)sim.AdvanceTime(st, t0 + day * kSecondsPerDay);
  }
  const auto pctx35 = sim.BuildPoliticsContext(st);
  int32_t civil_wars = 0;
  for (const auto& f : st.politics.factions) {
    const double ws = sim.Politics().ComputeWarSupport(st.politics, f.faction_id, pctx35);
    ST_CHECK(std::isfinite(ws) && ws >= 0.0 && ws <= 100.0);
    if (f.civil_war_active) {
      ++civil_wars;
    }
  }
  ST_CHECK(civil_wars <= 2);

  const auto blob = EncodeWorldSimSnapshot(st);
  WorldSimState decoded;
  ST_CHECK(DecodeWorldSimSnapshot(blob, decoded));
  ST_CHECK(decoded.politics.blocs.size() == st.politics.blocs.size());
  ST_CHECK(decoded.military.blocs.size() == st.military.blocs.size());
  ST_CHECK(EncodeWorldSimSnapshot(decoded) == blob);
}

void TestWorldSimCodecV7StandingAndBackwardCompat(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());
  auto st = world.BuildInitialWorldSimState(sim, 7070ULL, kDailySettlementOffsetSeconds);

  // Populate unsorted keys across all 4 v7 standing maps and contract sponsor_bloc_id.
  st.economy.player.faction_standing = {{20, -30}, {1, 42}, {50, 12}};
  st.economy.player.bloc_standing = {{201, -15}, {101, 25}};
  st.economy.player.fixer_standing = {{8, 60}, {2, -10}, {1, 18}};
  st.economy.player.fixer_lockout_until_seconds = {{2, 500000}, {5, 650000}};
  DynamicContract tagged;
  tagged.contract_id = st.ai.next_contract_id++;
  tagged.kind = ContractKind::CovertSabotage;
  tagged.status = ContractStatus::Offered;
  tagged.sponsor_faction_id = 1;
  tagged.sponsor_bloc_id = 101;
  tagged.target_faction_id = 20;
  tagged.reward_eddies = 8500;
  tagged.title = "v7-bloc-tag-probe";
  st.ai.contracts.push_back(tagged);

  // 1. Byte-exact v7 round-trip.
  const auto v7 = EncodeWorldSimSnapshot(st, 7);
  ST_CHECK(!v7.empty() && v7[2] == 7U && v7[3] == 0U);
  WorldSimState decoded;
  ST_CHECK(DecodeWorldSimSnapshot(v7, decoded));
  ST_CHECK(decoded.economy.player.faction_standing == st.economy.player.faction_standing);
  ST_CHECK(decoded.economy.player.bloc_standing == st.economy.player.bloc_standing);
  ST_CHECK(decoded.economy.player.fixer_standing == st.economy.player.fixer_standing);
  ST_CHECK(decoded.economy.player.fixer_lockout_until_seconds ==
           st.economy.player.fixer_lockout_until_seconds);
  ST_CHECK(decoded.ai.contracts.back().sponsor_bloc_id == 101);
  ST_CHECK(EncodeWorldSimSnapshot(decoded, 7) == v7);

  // 2. Real v6 save backward-compatible decode: v6 fields intact, v7 fields default to empty/0.
  const auto v6 = EncodeWorldSimSnapshot(st, 6);
  ST_CHECK(!v6.empty() && v6[2] == 6U && v6[3] == 0U);
  WorldSimState from_v6;
  ST_CHECK(DecodeWorldSimSnapshot(v6, from_v6));
  ST_CHECK(from_v6.economy.player.faction_standing.empty());
  ST_CHECK(from_v6.economy.player.bloc_standing.empty());
  ST_CHECK(from_v6.economy.player.fixer_standing.empty());
  ST_CHECK(from_v6.economy.player.fixer_lockout_until_seconds.empty());
  ST_CHECK(from_v6.ai.contracts.back().title == "v7-bloc-tag-probe");
  ST_CHECK(from_v6.ai.contracts.back().sponsor_bloc_id == 0);
  ST_CHECK(from_v6.ai.campaigns.size() == st.ai.campaigns.size());

  // 3. Real v5 save backward-compatible decode: v6 and v7 fields default cleanly.
  const auto v5 = EncodeWorldSimSnapshot(st, 5);
  ST_CHECK(!v5.empty() && v5[2] == 5U && v5[3] == 0U);
  WorldSimState from_v5;
  ST_CHECK(DecodeWorldSimSnapshot(v5, from_v5));
  ST_CHECK(from_v5.economy.player.faction_standing.empty());
  ST_CHECK(from_v5.ai.contracts.back().sponsor_bloc_id == 0);
  ST_CHECK(from_v5.ai.campaigns.empty());

  // 4. Mislabelled v6 bytes stamped as v7 must fail decode cleanly.
  std::vector<uint8_t> bad_v7(v6.begin(), v6.end() - 4);
  bad_v7[2] = 7;
  const uint32_t crc = TestCrc32(bad_v7.data(), bad_v7.size());
  for (int i = 0; i < 4; ++i) bad_v7.push_back(static_cast<uint8_t>(crc >> (8 * i)));
  ST_CHECK(!DecodeWorldSimSnapshot(bad_v7, from_v6));
}

void TestWorldSimCodecV8FoundingAndCityHallCompat(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  ST_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());
  auto st = world.BuildInitialWorldSimState(sim, 8080ULL, kDailySettlementOffsetSeconds);

  st.economy.player.personal_party_favor = {34.5, 12.0, 6.25};
  st.economy.player.personal_lobby_day = 5;
  st.economy.player.personal_lobby_daily_gain = 4.0;
  st.economy.player.led_bloc_id = 102;
  st.economy.player.capital_inject_day = 5;
  st.economy.player.capital_inject_daily_rep = 2;
  auto& f0 = st.politics.factions.front();
  f0.visual_style_key = "Barghest";
  f0.custom_color_rgba = 0xAA33FFFFU;
  f0.emblem_key = "na_emblem_phoenix";
  f0.doctrine_key = "black_ops_sec";
  f0.founding_grace_until_seconds = kDailySettlementOffsetSeconds + 7 * kSecondsPerDay;
  f0.sub_bloc_milestones_unlocked = 3;

  // 1. Byte-exact v8 round-trip.
  const auto v8 = EncodeWorldSimSnapshot(st);
  ST_CHECK(!v8.empty() && v8[2] == 8U && v8[3] == 0U);
  WorldSimState dec;
  ST_CHECK(DecodeWorldSimSnapshot(v8, dec));
  ST_CHECK(dec.economy.player.personal_party_favor == st.economy.player.personal_party_favor);
  ST_CHECK(dec.economy.player.personal_lobby_day == 5);
  ST_CHECK(dec.economy.player.led_bloc_id == 102);
  ST_CHECK(dec.politics.factions.front().visual_style_key == "Barghest");
  ST_CHECK(dec.politics.factions.front().custom_color_rgba == 0xAA33FFFFU);
  ST_CHECK(dec.politics.factions.front().emblem_key == "na_emblem_phoenix");
  ST_CHECK(dec.politics.factions.front().doctrine_key == "black_ops_sec");
  ST_CHECK(dec.politics.factions.front().sub_bloc_milestones_unlocked == 3);
  ST_CHECK(EncodeWorldSimSnapshot(dec) == v8);

  // 2. Real v7 save backward-compatible decode: v8 fields default cleanly.
  const auto v7 = EncodeWorldSimSnapshot(st, 7);
  WorldSimState from_v7;
  ST_CHECK(DecodeWorldSimSnapshot(v7, from_v7));
  ST_CHECK(from_v7.economy.player.led_bloc_id == 0);
  ST_CHECK(from_v7.economy.player.personal_party_favor[0] == 0.0);
  ST_CHECK(from_v7.politics.factions.front().visual_style_key.empty());
  ST_CHECK(from_v7.politics.factions.front().custom_color_rgba == 0U);
}

int RunWorldSimStoreTests(const std::string& world_db_path) {
  g_store_failures = 0;
  TestWorldDbV3LoadingAndBootstrapping(world_db_path);
  TestWorldSimCodecLosslessRoundTripAndCrcGuard(world_db_path);
  TestWorldSimCodecV6BountyFieldsAndV5Compat(world_db_path);
  TestWorldSimCodecRejectsCorruptCounts(world_db_path);
  TestPlaythroughDbWorldSimSaveBranching(world_db_path);
  TestFoundedOrganizationsSurviveSaveLoad(world_db_path);
  TestMarketEscrowAndSettlementPersistAcrossSaveLoad(world_db_path);
  TestCityHallV5SaveMigratesToV6(world_db_path);
  TestDay0WorldActivitySeeded(world_db_path);
  TestAllEightFixersPostGigsAndGhostBonus(world_db_path);
  TestWorldSimCodecV6RoundTripAndV5Compat(world_db_path);
  TestCanonicalMultiBlocSeedingDistributionAnd30DayStability(world_db_path);
  TestWorldSimCodecV7StandingAndBackwardCompat(world_db_path);
  TestWorldSimCodecV8FoundingAndCityHallCompat(world_db_path);
  if (g_store_failures == 0) {
    std::cout << "WorldDb v3 & PlaythroughDb v2 WorldSim persistence tests passed.\n";
  }
  return g_store_failures;
}
