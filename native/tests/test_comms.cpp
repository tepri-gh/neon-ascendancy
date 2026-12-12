#include <iostream>
#include <string>
#include <unordered_set>
#include <vector>

#include "comms.hpp"
#include "store.hpp"

namespace {

int g_comms_failures = 0;

#define NC_COMMS_CHECK(expr)                                                           \
  do {                                                                                 \
    if (!(expr)) {                                                                     \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";     \
      ++g_comms_failures;                                                              \
      return;                                                                          \
    }                                                                                  \
  } while (0)

void TestFlairAndCategoryResolution() {
  using namespace neon::sim;
  NC_COMMS_CHECK(ResolveCommsFlair(3, FixerId::None, ContractKind::AssaultSupport) == "valentinos");
  NC_COMMS_CHECK(ResolveCommsFlair(2, FixerId::None, ContractKind::CovertSabotage) == "tyger_claws");
  NC_COMMS_CHECK(ResolveCommsFlair(1, FixerId::None, ContractKind::AssaultSupport) == "maelstrom");
  NC_COMMS_CHECK(ResolveCommsFlair(4, FixerId::None, ContractKind::NodeDefense) == "sixth_street_and_militech");
  NC_COMMS_CHECK(ResolveCommsFlair(21, FixerId::None, ContractKind::SupplyRun) == "sixth_street_and_militech");
  NC_COMMS_CHECK(ResolveCommsFlair(10, FixerId::None, ContractKind::AssaultSupport) == "sixth_street_and_militech");
  NC_COMMS_CHECK(ResolveCommsFlair(5, FixerId::None, ContractKind::CovertDataHeist) == "voodoo_boys_and_netrunners");
  NC_COMMS_CHECK(ResolveCommsFlair(9, FixerId::None, ContractKind::SupplyRun) == "nomads_and_badlands");
  NC_COMMS_CHECK(ResolveCommsFlair(20, FixerId::None, ContractKind::CovertWiretap) == "megacorp_exec");
  NC_COMMS_CHECK(ResolveCommsFlair(50, FixerId::None, ContractKind::NcpdBounty) == "ncpd_and_maxtac");
  NC_COMMS_CHECK(ResolveCommsFlair(70, FixerId::ReginaJones, ContractKind::FixerInformantHit) == "fixers_and_street");
  NC_COMMS_CHECK(ResolveCommsFlair(72, FixerId::PadreIbarra, ContractKind::FixerInformantHit) == "valentinos");
  NC_COMMS_CHECK(ResolveCommsFlair(100, FixerId::None, ContractKind::AssaultSupport, true) == "megacorp_exec");
  NC_COMMS_CHECK(ResolveCommsFlair(100, FixerId::None, ContractKind::AssaultSupport, false) == "fixers_and_street");
}

void TestAntiRepeatRingBufferAndTemplateSafety() {
  using namespace neon::sim;
  CommsEngine engine;
  std::vector<CommsPreset> presets;
  for (int i = 0; i < 70; ++i) {
    CommsPreset p;
    p.id = "val_assault_" + std::to_string(i);
    p.flair = "valentinos";
    p.category = "assault_support";
    p.subject = "RUN #" + std::to_string(i) + " FOR {TARGET_NODE}";
    p.body = "{SIM_REASON} Target {TARGET_NAME} ({TARGET_CHROME}) with {TARGET_WEAPON}. Pay {REWARD}. {UNKNOWN_TOKEN}";
    p.signoff = "VALENTINOS";
    presets.push_back(std::move(p));
  }
  engine.LoadPresets(std::move(presets));
  NC_COMMS_CHECK(engine.PresetCount() == 70U);

  std::unordered_set<std::string> first_window_subjects;
  for (int k = 1; k <= 64; ++k) {
    DynamicContract c;
    c.contract_id = k;
    c.kind = ContractKind::AssaultSupport;
    c.sponsor_faction_id = 3;
    c.target_faction_id = 4;
    c.target_node_id = 10;
    c.reward_eddies = 12500;
    GarrisonNodeAnchors node;
    node.node_id = 10;
    node.display_name = "El Coyote Cojo";
    node.size = NodeSize::Medium;
    node.type = NodeType::Economy;

    CommsContractInput in;
    in.contract = &c;
    in.target_node = &node;
    in.sponsor_faction_name = "Valentinos";
    in.sponsor_bloc_name = "Glen Elders";
    in.target_faction_name = "6th Street";
    in.district_name = "Heywood";
    in.game_seconds = 1000 + k * 60;

    const int32_t tid = engine.EmitContractAccepted(in);
    NC_COMMS_CHECK(tid > 0);
    const auto msgs = engine.GetThreadMessages(tid);
    NC_COMMS_CHECK(msgs.size() == 2U);
    NC_COMMS_CHECK(msgs[0]->delay_seconds == 0);
    NC_COMMS_CHECK(msgs[1]->delay_seconds == 3);
    NC_COMMS_CHECK(msgs[1]->kind == CommsMessageKind::TargetDossier);
    NC_COMMS_CHECK(!msgs[1]->attachment_body.empty());
    // Ensure no raw placeholder leaks.
    NC_COMMS_CHECK(msgs[0]->body.find('{') == std::string::npos);
    NC_COMMS_CHECK(msgs[0]->body.find("E$ 12,500") != std::string::npos);
    first_window_subjects.insert(msgs[0]->subject);
  }
  // 64 consecutive picks out of 70 presets must all be unique (anti-repeat ring buffer).
  NC_COMMS_CHECK(first_window_subjects.size() == 64U);
  // Inbox is capped cleanly at kCommsMaxInboxMessages (50).
  NC_COMMS_CHECK(engine.MessageCount() == static_cast<int32_t>(kCommsMaxInboxMessages));
}

void TestTwoBeatAndDebriefThreadingAndBountyCharges() {
  using namespace neon::sim;
  CommsEngine engine;

  // Deterministic bounty charges match between SMS and scanner helper.
  const auto charges_a = BuildDeterministicBountyCharges(418, 1, BountyTier::Extreme);
  const auto charges_b = BuildDeterministicBountyCharges(418, 1, BountyTier::Extreme);
  NC_COMMS_CHECK(charges_a.size() == 3U);
  NC_COMMS_CHECK(charges_a == charges_b);

  DynamicContract bounty;
  bounty.contract_id = 418;
  bounty.kind = ContractKind::NcpdBounty;
  bounty.sponsor_faction_id = kNcpdFactionId;
  bounty.target_faction_id = 1;
  bounty.bounty_tier = static_cast<uint8_t>(BountyTier::Extreme);
  bounty.bounty_target_name = "Klara \"Razor\" Vega";
  bounty.reward_eddies = 6500;
  bounty.bounty_clear_bonus = 1500;

  CommsContractInput in;
  in.contract = &bounty;
  in.district_name = "Watson";
  in.game_seconds = 5000;

  const int32_t tid = engine.EmitContractAccepted(in);
  NC_COMMS_CHECK(tid == engine.FindThreadForContract(418));
  NC_COMMS_CHECK(engine.PendingToastCount() == 2);
  NC_COMMS_CHECK(engine.UnreadCount() == 2);

  const int32_t debrief_id = engine.EmitContractOutcome(in, true, false, false, 8000);
  NC_COMMS_CHECK(debrief_id > 0);
  const auto msgs = engine.GetThreadMessages(tid);
  NC_COMMS_CHECK(msgs.size() == 3U);
  NC_COMMS_CHECK(msgs[0]->kind == CommsMessageKind::BountyWarrant);
  NC_COMMS_CHECK(msgs[1]->kind == CommsMessageKind::TargetDossier);
  NC_COMMS_CHECK(msgs[1]->attachment_body.find(charges_a[0]) != std::string::npos);
  NC_COMMS_CHECK(msgs[2]->kind == CommsMessageKind::ContractDebrief);

  NC_COMMS_CHECK(engine.MarkThreadRead(tid));
  NC_COMMS_CHECK(engine.UnreadCount() == 0);
  NC_COMMS_CHECK(engine.PopPendingToastMessageId() == msgs[0]->message_id);
  NC_COMMS_CHECK(engine.PopPendingToastMessageId() == msgs[1]->message_id);
  NC_COMMS_CHECK(engine.PopPendingToastMessageId() == msgs[2]->message_id);
  NC_COMMS_CHECK(engine.PopPendingToastMessageId() == 0);
}

void TestRaceCommsAndWorldDbLoading(const std::string& world_db_path) {
  using namespace neon::sim;
  neon::store::WorldDb world;
  std::string err;
  NC_COMMS_CHECK(world.Open(world_db_path, true, err));
  const auto& loaded = world.CommsPresets();
  // Loaded presets may be 0 before DeepSeek shards land, or up to 1,500 once merged.
  CommsEngine engine;
  engine.LoadPresets(loaded);
  NC_COMMS_CHECK(engine.PresetCount() == loaded.size());

  CommsRaceInput race;
  race.race_id = 77;
  race.race_name = "Watson Dockside Loop";
  race.race_mode = "Death Race";
  race.category = "race_death";
  race.district_name = "Watson";
  race.rival_name = "Brick \"Burnout\" Kowalski";
  race.rival_car = "Quadra Type-66 Hoon";
  race.buy_in_eddies = 5000;
  race.reward_eddies = 22000;
  race.laps = 2;
  race.checkpoints = 18;
  race.game_seconds = 9000;

  const int32_t rtid = engine.EmitRaceBriefing(race);
  NC_COMMS_CHECK(rtid > 0);
  const int32_t out_id = engine.EmitRaceOutcome(race, true, 1, 26000, 2);
  NC_COMMS_CHECK(out_id > 0);
  const auto rmsgs = engine.GetThreadMessages(rtid);
  NC_COMMS_CHECK(rmsgs.size() == 2U);
  NC_COMMS_CHECK(rmsgs[0]->body.find('{') == std::string::npos);
  NC_COMMS_CHECK(rmsgs[1]->body.find('{') == std::string::npos);
}

}  // namespace

int RunCommsTests(const std::string& world_db_path) {
  g_comms_failures = 0;
  TestFlairAndCategoryResolution();
  TestAntiRepeatRingBufferAndTemplateSafety();
  TestTwoBeatAndDebriefThreadingAndBountyCharges();
  TestRaceCommsAndWorldDbLoading(world_db_path);
  if (g_comms_failures == 0) {
    std::cout << "Comms tests passed.\n";
  }
  return g_comms_failures;
}
