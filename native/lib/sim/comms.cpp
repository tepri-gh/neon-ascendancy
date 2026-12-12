#include "comms.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>

namespace neon::sim {

namespace {

uint64_t SplitMix64(uint64_t x) {
  x += 0x9E3779B97F4A7C15ULL;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31);
}

std::string MakePreview(const std::string& subject, const std::string& body) {
  std::string src = !body.empty() ? body : subject;
  for (char& ch : src) {
    if (ch == '\n' || ch == '\r' || ch == '\t') {
      ch = ' ';
    }
  }
  constexpr size_t kMaxPreview = 92;
  if (src.size() > kMaxPreview) {
    src.resize(kMaxPreview - 3);
    src += "...";
  }
  return src;
}

std::string DefaultSenderTag(
    const std::string& flair,
    const std::string& sponsor_faction,
    const std::string& district,
    ContractKind kind) {
  if (kind == ContractKind::NcpdBounty || flair == "ncpd_and_maxtac") {
    return district.empty() ? "NCPD CAD // WARRANT" : ("NCPD CAD // " + district);
  }
  if (flair == "underground_racing") {
    return district.empty() ? "NIGHT CITY GRID // STREET RACE"
                            : ("STREET RACE // " + district);
  }
  if (!sponsor_faction.empty() && !district.empty()) {
    return sponsor_faction + " // " + district;
  }
  if (!sponsor_faction.empty()) {
    return sponsor_faction + " // OPS";
  }
  if (!district.empty()) {
    return "FIXER NET // " + district;
  }
  return "NIGHT CITY NET // ENCRYPTED";
}

void ResolveFactionGearProfile(
    int32_t faction_id,
    uint64_t seed,
    std::string& out_chrome,
    std::string& out_weapon) {
  struct GearPair {
    const char* chrome;
    const char* weapon;
  };
  static constexpr std::array<GearPair, 3> kMaelstrom = {{
      {"All-Foods Optical Array, Berserk Mk.4, Subdermal Plating", "M-10AF Lexington & Satara Tech Shotgun"},
      {"Maelstrom Spider-Optics, Gorilla Arms, Pain Editor", "DS1 Pulsar SMG & Heavy Machete"},
      {"Overclocked Sandevistan, Titanium Bones, Blood Pump", "DB-4 Igla Double-Barrel & Frag Grenades"},
  }};
  static constexpr std::array<GearPair, 3> kTyger = {{
      {"Kerenzikov Boost, Smart-Link Dermal Tattoo, Reflex Tuner", "Tsumetogi Katana & HJSH-18 Masamune"},
      {"Optical Camo, Synaptic Accelerator, Reinforced Tendons", "Shingen Mark V Smart SMG"},
      {"Dynalar Sandevistan, Mantis Blades, Heal-On-Kill", "HJKE-11 Yukimura Smart Pistol & Katana"},
  }};
  static constexpr std::array<GearPair, 3> kValentinos = {{
      {"Gold-Plated Gorilla Arms, Kerenzikov, Biomonitor", "Gold-Inlaid Nue Pistol & M221 Saratoga"},
      {"Synaptic Signal Optimizer, Subdermal Armor, Second Heart", "Liberty Power Pistol & Testera Shotgun"},
      {"Reflex Tuner, Ballistic Coprocessor, Adrenaline Booster", "Overture Revolver & D5 Copperhead"},
  }};
  static constexpr std::array<GearPair, 3> kSixthStreet = {{
      {"Militech Berserk, Ballistic Coprocessor, Armor Plating", "M251s Ajax Assault Rifle & Frag Grenades"},
      {"Kerenzikov, Neofiber Dodge Matrix, Biomonitor", "D5 Sidewinder Smart Rifle & Tactician Shotgun"},
      {"Militech Sandevistan, Titanium Skeleton, Threat Detector", "SPT32 Grad Sniper & Crusher Shotgun"},
  }};
  static constexpr std::array<GearPair, 3> kVoodoo = {{
      {"Custom Netrunner Cyberdeck, Self-ICE, Camillo RAM Manager", "M-76e Omaha Tech Pistol & Quickhacks"},
      {"Tetratronic Rippler Deck, Ex-Disk, Optical Camo", "D5 Sidewinder & Synapse Burnout Daemons"},
      {"Deep-Dive Neural Port, Mechatronic Core, Kerenzikov", "Senkoh LX Tech SMG & Contagion Suite"},
  }};
  static constexpr std::array<GearPair, 3> kAnimals = {{
      {"Juice-Fed Gorilla Arms, Biodyne Berserk, Subdermal Armor", "HMG-31 Defender & Crushing Hammer"},
      {"Adrenaline Converter, Bionic Lungs, Dense Marrow", "Carnage Power Shotgun & Heavy Knuckles"},
      {"Titanium Bones, Pain Editor, Blood Pump", "L-69 Zhuo Smart Shotgun & Baseball Bat"},
  }};
  static constexpr std::array<GearPair, 3> kScavs = {{
      {"Stripped Militech Optics, Black-Market Kerenzikov, Patchwork Armor", "D5 Copperhead & Butcher Cleaver"},
      {"Salvaged Reflex Tuner, Jury-Rigged Subdermal Plate", "DB-2 Testera & M-10AF Lexington"},
      {"Second-Hand Mantis Blades, Cheap Biomonitor, Pain Suppressor", "M221 Saratoga & Flashbangs"},
  }};
  static constexpr std::array<GearPair, 3> kNomads = {{
      {"Wasteland Reinforced Tendons, Ballistic Coprocessor, Biomonitor", "M-179e Achilles Tech Rifle & Revolver"},
      {"Thermal-Hardened Subdermal Armor, Kerenzikov, Reflex Tuner", "SPT32 Grad & DB-2 Satara"},
      {"Sandevistan Mk.3, Second Heart, Smart-Link", "M251s Ajax & Combat Knife"},
  }};
  static constexpr std::array<GearPair, 3> kMegacorp = {{
      {"Arasaka Mk.4 Cyberdeck, Optical Camo, Monowire", "HJSH-18 Masamune & Kenshin Tech Pistol"},
      {"Militech Apogee Sandevistan, Mantis Blades, Subdermal Armor", "DR12 Quasar & Shingen Smart SMG"},
      {"Kang Tao Smart-Link Suite, Kerenzikov, Self-ICE", "G-58 Dian Smart SMG & Zhuo Shotgun"},
  }};
  static constexpr std::array<GearPair, 3> kDefault = {{
      {"Kerenzikov Reflexes, Subdermal Armor, Ballistic Coprocessor", "D5 Copperhead & Liberty Pistol"},
      {"Synaptic Accelerator, Biomonitor, Reinforced Tendons", "M221 Saratoga & Tactician Shotgun"},
      {"Optical Camo, Reflex Tuner, Self-ICE", "M-76e Omaha & Combat Blade"},
  }};

  const size_t idx = static_cast<size_t>(SplitMix64(seed) % 3ULL);
  const GearPair* pick = &kDefault[idx];
  switch (faction_id) {
    case 1: pick = &kMaelstrom[idx]; break;
    case 2: pick = &kTyger[idx]; break;
    case 3: pick = &kValentinos[idx]; break;
    case 4:
    case 10:
    case 21:
    case 52: pick = &kSixthStreet[idx]; break;
    case 5:
    case 25: pick = &kVoodoo[idx]; break;
    case 6: pick = &kAnimals[idx]; break;
    case 7: pick = &kScavs[idx]; break;
    case 8:
    case 9: pick = &kNomads[idx]; break;
    case 20:
    case 22:
    case 23:
    case 24:
    case 26:
    case 28:
    case 40:
    case 41:
    case 42:
    case 43: pick = &kMegacorp[idx]; break;
    default: break;
  }
  out_chrome = pick->chrome;
  out_weapon = pick->weapon;
}

std::string FallbackContractSubject(ContractKind kind, const std::string& node_name) {
  switch (kind) {
    case ContractKind::AssaultSupport: return "ASSAULT ORDER: " + node_name;
    case ContractKind::NodeDefense: return "DEFENSE CALL: " + node_name;
    case ContractKind::CovertWiretap: return "WIRETAP OP: " + node_name;
    case ContractKind::CovertSabotage: return "SABOTAGE RUN: " + node_name;
    case ContractKind::CovertDataHeist: return "DATA HEIST: " + node_name;
    case ContractKind::CovertScandalLeak: return "SCANDAL LEAK: " + node_name;
    case ContractKind::CovertAssassination: return "EXECUTION CONTRACT: " + node_name;
    case ContractKind::CovertRecon: return "RECON SWEEP: " + node_name;
    case ContractKind::CovertInformantKill:
    case ContractKind::FixerInformantHit: return "BURN THE INFORMANT: " + node_name;
    case ContractKind::LoyaltyStabilize: return "STABILIZE TURF: " + node_name;
    case ContractKind::SupplyRun:
    case ContractKind::BlackMarketDrop: return "CARGO DROP: " + node_name;
    case ContractKind::WhistleblowerDrop: return "ARCHIVE EXTRACTION: " + node_name;
    case ContractKind::RogueDataWipe: return "BLACK-BOX PURGE: " + node_name;
    case ContractKind::NcpdBounty: return "NCPD WARRANT DISPATCH";
  }
  return "ACTIVE CONTRACT: " + node_name;
}

}  // namespace

std::string ResolveCommsFlair(
    int32_t faction_id,
    FixerId fixer_id,
    ContractKind contract_kind,
    bool is_player_corp) {
  if (contract_kind == ContractKind::NcpdBounty || faction_id == kNcpdFactionId) {
    return "ncpd_and_maxtac";
  }
  if (fixer_id != FixerId::None) {
    switch (fixer_id) {
      case FixerId::PadreIbarra: return "valentinos";
      case FixerId::WakakoOkada: return "tyger_claws";
      case FixerId::DakotaSmith: return "nomads_and_badlands";
      case FixerId::ReginaJones:
      case FixerId::ElCapitan:
      case FixerId::MrHands:
      case FixerId::DinoDinovic:
      case FixerId::DexterDeShawn:
      case FixerId::None:
        return "fixers_and_street";
    }
  }
  switch (faction_id) {
    case 1: return "maelstrom";
    case 2: return "tyger_claws";
    case 3: return "valentinos";
    case 4:
    case 10:
    case 21:
    case 52: return "sixth_street_and_militech";
    case 5:
    case 25: return "voodoo_boys_and_netrunners";
    case 6:
    case 7:
    case 8:
    case 9: return "nomads_and_badlands";
    case 11:
    case 53:
    case 70:
    case 71:
    case 72:
    case 73:
    case 74:
    case 75:
    case 76:
    case 77: return "fixers_and_street";
    case 50: return "ncpd_and_maxtac";
    case 20:
    case 22:
    case 23:
    case 24:
    case 26:
    case 27:
    case 28:
    case 40:
    case 41:
    case 42:
    case 43:
    case 44:
    case 51:
    case 54: return "megacorp_exec";
    default:
      if (faction_id >= 100) {
        return is_player_corp ? "megacorp_exec" : "fixers_and_street";
      }
      return "fixers_and_street";
  }
}

std::string ResolveContractCommsCategory(ContractKind kind, FixerId fixer_id) {
  if (kind == ContractKind::NcpdBounty) {
    return "ncpd_bounty";
  }
  switch (kind) {
    case ContractKind::AssaultSupport: return "assault_support";
    case ContractKind::NodeDefense: return "node_defense";
    case ContractKind::CovertRecon: return "covert_recon";
    case ContractKind::CovertWiretap: return "covert_wiretap";
    case ContractKind::CovertSabotage: return "covert_sabotage";
    case ContractKind::CovertDataHeist: return "covert_data_heist";
    case ContractKind::CovertScandalLeak: return "covert_scandal";
    case ContractKind::CovertAssassination:
    case ContractKind::CovertInformantKill: return "covert_assassination";
    case ContractKind::SupplyRun: return "supply_run";
    case ContractKind::LoyaltyStabilize: return "loyalty_stabilize";
    case ContractKind::FixerInformantHit:
    case ContractKind::WhistleblowerDrop:
    case ContractKind::BlackMarketDrop:
    case ContractKind::RogueDataWipe:
      return "fixer_gig";
    case ContractKind::NcpdBounty:
      return "ncpd_bounty";
  }
  return fixer_id != FixerId::None ? "fixer_gig" : "assault_support";
}

std::string ResolveCommsPortraitKey(
    int32_t faction_id,
    FixerId fixer_id,
    ContractKind contract_kind,
    bool is_race) {
  if (is_race) {
    return "racing";
  }
  if (contract_kind == ContractKind::NcpdBounty || faction_id == kNcpdFactionId) {
    return "ncpd";
  }
  switch (fixer_id) {
    case FixerId::ReginaJones: return "c_regina_jones";
    case FixerId::WakakoOkada: return "c_wakako_okada";
    case FixerId::PadreIbarra: return "c_padre_sebasitan_perez";
    case FixerId::ElCapitan: return "c_muamar";
    case FixerId::MrHands: return "c_mr_hands";
    case FixerId::DinoDinovic: return "c_dino_dinovic";
    case FixerId::DakotaSmith: return "c_dakota";
    case FixerId::DexterDeShawn: return "dex";
    case FixerId::None: break;
  }
  if (faction_id > 0) {
    return "faction:" + std::to_string(faction_id);
  }
  return "street";
}

std::string ResolveFixerSenderName(FixerId fixer_id) {
  switch (fixer_id) {
    case FixerId::ReginaJones: return "Regina Jones";
    case FixerId::WakakoOkada: return "Wakako Okada";
    case FixerId::PadreIbarra: return "Sebastian \"Padre\" Ibarra";
    case FixerId::ElCapitan: return "Muamar \"El Capitan\" Reyes";
    case FixerId::MrHands: return "Mr. Hands";
    case FixerId::DinoDinovic: return "Dino Dinovic";
    case FixerId::DakotaSmith: return "Dakota Smith";
    case FixerId::DexterDeShawn: return "Dexter DeShawn";
    case FixerId::None: return "";
  }
  return "";
}

std::string FormatEddiesComms(int64_t eddies) {
  const bool neg = eddies < 0;
  uint64_t val = neg ? static_cast<uint64_t>(-eddies) : static_cast<uint64_t>(eddies);
  std::string digits = std::to_string(val);
  std::string grouped;
  grouped.reserve(digits.size() + digits.size() / 3);
  int count = 0;
  for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
    if (count > 0 && (count % 3) == 0) {
      grouped.push_back(',');
    }
    grouped.push_back(*it);
    ++count;
  }
  std::reverse(grouped.begin(), grouped.end());
  return (neg ? "-E$ " : "E$ ") + grouped;
}

std::vector<std::string> BuildDeterministicBountyCharges(
    int32_t contract_id,
    int32_t criminal_faction_id,
    BountyTier tier) {
  static constexpr std::array<const char*, 6> kMaelstromCharges = {
      "Forced Cyberware Extraction",
      "Illegal Combat Implant Trafficking",
      "First-Degree Murder",
      "Assault with Military-Grade Ordnance",
      "Arson & Industrial Sabotage",
      "Unlawful Detention & Mutilation",
  };
  static constexpr std::array<const char*, 6> kTygerCharges = {
      "Extortion & Protection Racketeering",
      "Illegal Braindance Trafficking",
      "Contract Homicide",
      "High-Speed Reckless Endangerment",
      "Human Trafficking Conspiracy",
      "Armed Robbery of Corporate Cargo",
  };
  static constexpr std::array<const char*, 6> kValentinosCharges = {
      "Armed Robbery (Class A)",
      "Grand Theft Auto & Chop-Shop Racket",
      "First-Degree Murder",
      "Unlicensed Weapons Distribution",
      "Bribery of Municipal Officials",
      "Aggravated Assault on NCPD Personnel",
  };
  static constexpr std::array<const char*, 6> kSixthStreetCharges = {
      "Possession of Stolen Military Hardware",
      "Illegal Paramilitary Extortion",
      "First-Degree Murder",
      "Hijacking of Corporate Supply Convoy",
      "Explosives Trafficking",
      "Vigilante Execution Without Warrant",
  };
  static constexpr std::array<const char*, 6> kVoodooCharges = {
      "Blackwall Protocol Breach",
      "Class-A Corporate Net Intrusion",
      "Netrunner Homicide (Synapse Burnout)",
      "Data-Vault Hijacking",
      "Illegal Quickhack Daemon Distribution",
      "Sabotage of Municipal Sub-Net",
  };
  static constexpr std::array<const char*, 6> kAnimalsCharges = {
      "Illegal Synthetic Steroid Distribution",
      "Aggravated Assault & Battery",
      "Armed Hijacking & Cargo Theft",
      "First-Degree Murder",
      "Illegal Underground Pit-Fighting Ring",
      "Destruction of Corporate Property",
  };
  static constexpr std::array<const char*, 6> kScavCharges = {
      "Unlawful Organ & Chrome Harvesting",
      "Kidnapping & Unlawful Restraint",
      "First-Degree Murder",
      "Unlicensed Black-Market Ripperdoc Op",
      "Desecration & Body Disposal",
      "Trafficking in Stolen Cyberware",
  };
  static constexpr std::array<const char*, 6> kWraithCharges = {
      "Highway Convoy Piracy",
      "Kidnapping for Ransom",
      "First-Degree Murder",
      "Smuggling Contraband Across City Border",
      "Armed Assault on Nomad Settlements",
      "Grand Theft of Armored Vehicles",
  };

  const std::array<const char*, 6>* pool = &kScavCharges;
  switch (criminal_faction_id) {
    case 1: pool = &kMaelstromCharges; break;
    case 2: pool = &kTygerCharges; break;
    case 3: pool = &kValentinosCharges; break;
    case 4: pool = &kSixthStreetCharges; break;
    case 5: pool = &kVoodooCharges; break;
    case 6: pool = &kAnimalsCharges; break;
    case 7: pool = &kScavCharges; break;
    case 8: pool = &kWraithCharges; break;
    default: pool = &kScavCharges; break;
  }

  const size_t desired =
      (tier == BountyTier::High || tier == BountyTier::Extreme) ? 3U : 2U;
  uint64_t state = SplitMix64(
      static_cast<uint64_t>(contract_id) * 0xD6E8FEB86659FD93ULL ^
      static_cast<uint64_t>(criminal_faction_id) * 0xA5A3564E27F8862DULL ^
      static_cast<uint64_t>(static_cast<uint8_t>(tier)));

  std::vector<std::string> out;
  out.reserve(desired);
  std::array<bool, 6> used = {false, false, false, false, false, false};
  for (size_t i = 0; i < desired; ++i) {
    state = SplitMix64(state + i + 1U);
    size_t idx = static_cast<size_t>(state % pool->size());
    while (used[idx]) {
      idx = (idx + 1U) % pool->size();
    }
    used[idx] = true;
    out.emplace_back((*pool)[idx]);
  }
  return out;
}

std::string JoinBountyCharges(
    const std::vector<std::string>& charges,
    std::string_view separator) {
  std::string result;
  for (size_t i = 0; i < charges.size(); ++i) {
    if (i > 0) {
      result.append(separator.data(), separator.size());
    }
    result += charges[i];
  }
  return result;
}

std::string SynthesizeSimReason(const CommsContractInput& input) {
  const DynamicContract* c = input.contract;
  if (c == nullptr) {
    return "City telemetry just flagged an active window — move before it closes.";
  }

  const std::string target_faction =
      !input.target_faction_name.empty() ? input.target_faction_name : "rival crews";
  const std::string target_node =
      (input.target_node != nullptr && !input.target_node->display_name.empty())
          ? input.target_node->display_name
          : (!input.district_name.empty() ? input.district_name : "the sector");
  const std::string district =
      !input.district_name.empty() ? input.district_name : "Night City";
  const std::string bloc =
      !input.sponsor_bloc_name.empty() ? input.sponsor_bloc_name : "our leadership";

  if (c->kind == ContractKind::NcpdBounty) {
    const BountyTier tier = SanitizeBountyTier(c->bounty_tier);
    if (tier == BountyTier::Extreme) {
      return "NCPD Precinct telemetry logged an Extreme-threat armed cell in " + district +
             " — tactical response is stretched thin and Sub-Contractors are cleared lethal.";
    }
    if (tier == BountyTier::High) {
      return "High-priority felony warrant escalated in " + district +
             " after repeated armed incidents off the main transit grid.";
    }
    return "Automated CAD telemetry flagged armed suspects holding an unlicensed site in " +
           district + "; patrol units are tied down across the border.";
  }

  if (input.sim_state != nullptr) {
    // 1. Linked active battle.
    if (c->linked_battle_id > 0) {
      for (const auto& b : input.sim_state->military.battles) {
        if (b.battle_id == c->linked_battle_id && b.status == BattleStatus::Active) {
          if (c->kind == ContractKind::NodeDefense) {
            return target_faction + " just pushed assault squads onto " + target_node +
                   " (" + std::to_string(b.attacker_troops) + " hostiles inbound) — hold the line.";
          }
          return "Our strike force is committed at " + target_node + " against " +
                 std::to_string(b.defender_troops) + " defenders — break their hold now.";
        }
      }
    }

    // 2. Active war between sponsor and target.
    if (c->sponsor_faction_id > 0 && c->target_faction_id > 0) {
      for (const auto& w : input.sim_state->politics.wars) {
        if (!w.active) continue;
        const bool match =
            (w.attacker_faction_id == c->sponsor_faction_id && w.defender_faction_id == c->target_faction_id) ||
            (w.defender_faction_id == c->sponsor_faction_id && w.attacker_faction_id == c->target_faction_id);
        if (match) {
          return "Open war with " + target_faction + " is bleeding " + district +
                 " dry — hitting " + target_node + " tilts the front in our favor.";
        }
      }
    }

    // 3. Active AI campaign targeting this node.
    if (c->target_node_id > 0) {
      for (const auto& camp : input.sim_state->ai.campaigns) {
        if (camp.target_node_id == c->target_node_id &&
            camp.phase != CampaignPhase::Done &&
            camp.phase != CampaignPhase::Aborted) {
          return "Scouts confirmed an active campaign forming around " + target_node +
                 " — " + bloc + " wants the ground softened before the main push.";
        }
      }
    }

    // 4. Low loyalty crisis on the node.
    if (c->target_node_id > 0) {
      for (const auto& ns : input.sim_state->economy.nodes) {
        if (ns.node_id == c->target_node_id && ns.loyalty < 50.0) {
          return "Street loyalty at " + target_node + " has dropped to " +
                 std::to_string(static_cast<int32_t>(std::lround(ns.loyalty))) +
                 "% — locals are one bad week from flipping.";
        }
      }
    }

    // 5. Impending City Hall election.
    if (c->kind == ContractKind::CovertScandalLeak ||
        input.sim_state->politics.city_hall.days_until_next_election <= 14) {
      const int32_t days = std::max(1, input.sim_state->politics.city_hall.days_until_next_election);
      return "City Hall's election clock is down to " + std::to_string(days) +
             " days and every council seat in " + district + " is up for grabs.";
    }
  }

  if (static_cast<FixerId>(c->fixer_id) != FixerId::None) {
    return "An anonymous client paid top cred to keep their name off the NCPD wire in " +
           district + " — clean work gets paid clean.";
  }

  if (!input.sponsor_bloc_name.empty()) {
    return bloc + " is staking its reputation inside " +
           (!input.sponsor_faction_name.empty() ? input.sponsor_faction_name : "the outfit") +
           " on locking down " + target_node + ".";
  }

  return "Rival movement around " + target_node + " opened a short tactical window in " +
         district + ".";
}

TargetDossier BuildTargetDossier(const CommsContractInput& input) {
  TargetDossier d;
  const DynamicContract* c = input.contract;
  d.district_name = !input.district_name.empty() ? input.district_name : "Night City";

  if (c == nullptr) {
    d.target_name = "Unidentified Lead";
    d.target_chrome = "Standard Street Optics & Subdermal Plate";
    d.target_weapon = "D5 Copperhead";
    d.squad_size = 4;
    d.location_name = d.district_name;
    return d;
  }

  const uint64_t seed =
      static_cast<uint64_t>(c->contract_id) * 0x9E3779B97F4A7C15ULL ^
      static_cast<uint64_t>(c->target_node_id) * 0xBF58476D1CE4E5B9ULL ^
      static_cast<uint64_t>(c->target_site_id) * 0x94D049BB133111EBULL;

  // NCPD Criminal Bounty dossier.
  if (c->kind == ContractKind::NcpdBounty) {
    const BountyTier tier = SanitizeBountyTier(c->bounty_tier);
    const BountyTierSpec spec = GetBountyTierSpec(tier);
    const int32_t crim_faction =
        (input.bounty_plan != nullptr && input.bounty_plan->criminal_faction_id > 0)
            ? input.bounty_plan->criminal_faction_id
            : (c->target_faction_id > 0 ? c->target_faction_id : 7);

    d.target_name = !c->bounty_target_name.empty()
                        ? c->bounty_target_name
                        : GenerateBountyTargetName(crim_faction, tier, seed);
    d.squad_size =
        (input.bounty_plan != nullptr && !input.bounty_plan->slots.empty())
            ? static_cast<int32_t>(input.bounty_plan->slots.size())
            : spec.max_units;
    d.bounty_charges = BuildDeterministicBountyCharges(c->contract_id, crim_faction, tier);
    d.charges_joined = JoinBountyCharges(d.bounty_charges, ", ");
    if (input.bounty_site != nullptr && !input.bounty_site->sub_territory_name.empty()) {
      d.location_name = input.bounty_site->sub_territory_name;
    } else {
      d.location_name = d.district_name + " Sector";
    }
    ResolveFactionGearProfile(crim_faction, seed, d.target_chrome, d.target_weapon);
    return d;
  }

  // Territory / Garrison node contract dossier.
  d.location_name =
      (input.target_node != nullptr && !input.target_node->display_name.empty())
          ? input.target_node->display_name
          : d.district_name;

  int32_t target_faction = c->target_faction_id;
  if (target_faction <= 0 && input.target_node != nullptr) {
    target_faction = input.target_node->initial_faction_id;
  }
  if (target_faction <= 0) {
    target_faction = c->sponsor_faction_id;
  }

  if (c->kind == ContractKind::CovertInformantKill ||
      c->kind == ContractKind::FixerInformantHit) {
    static constexpr std::array<const char*, 8> kInformantHandles = {
        "Marek \"Static\" Kowal",
        "Sora \"Whisper\" Sato",
        "Dante \"Ratline\" Morales",
        "Vex \"DeadDrop\" Kurosawa",
        "Nadia \"Burner\" Volkov",
        "Toby \"Leak\" Vance",
        "Hana \"Snitch\" Takahashi",
        "Rico \"Wire\" Delgado",
    };
    d.target_name = kInformantHandles[static_cast<size_t>(SplitMix64(seed) % kInformantHandles.size())];
  } else if (input.target_node != nullptr && !input.target_node->lore_boss_name.empty()) {
    d.target_name = input.target_node->lore_boss_name;
  } else {
    const bool is_hq = input.target_node != nullptr && input.target_node->is_hq;
    d.target_name = GenerateBossDisplayName(
        target_faction > 0 ? target_faction : 7,
        BossArchetype::Vanguard,
        is_hq,
        false,
        seed);
  }

  if (input.target_node != nullptr) {
    const GarrisonBudget budget = ComputeGarrisonBudget(
        input.target_node->size,
        input.target_node->type,
        static_cast<uint64_t>(input.target_node->node_id) * 0x517CC1B727220A95ULL,
        1.0F);
    d.squad_size = std::max(3, budget.total_security);
  } else {
    d.squad_size = 6;
  }

  ResolveFactionGearProfile(target_faction, seed, d.target_chrome, d.target_weapon);
  return d;
}

std::string RenderCommsTemplate(
    std::string_view templ,
    const std::unordered_map<std::string, std::string>& vars) {
  std::string out;
  out.reserve(templ.size() + 64);
  size_t i = 0;
  while (i < templ.size()) {
    if (templ[i] == '{') {
      const size_t close = templ.find('}', i + 1);
      if (close != std::string_view::npos && close > i + 1) {
        const std::string key(templ.substr(i + 1, close - i - 1));
        const auto it = vars.find(key);
        if (it != vars.end()) {
          out += it->second;
          i = close + 1;
          continue;
        }
        // Defensively elide unknown brace tokens so raw {PLACEHOLDERS} never leak to HUD.
        bool all_ident = true;
        for (char ch : key) {
          const bool ok =
              (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') || ch == '_';
          if (!ok) {
            all_ident = false;
            break;
          }
        }
        if (all_ident) {
          i = close + 1;
          continue;
        }
      }
    }
    out.push_back(templ[i]);
    ++i;
  }
  return out;
}

void CommsEngine::LoadPresets(std::vector<CommsPreset> presets) {
  presets_ = std::move(presets);
  by_flair_cat_.clear();
  for (size_t i = 0; i < presets_.size(); ++i) {
    by_flair_cat_[presets_[i].flair][presets_[i].category].push_back(i);
  }
}

void CommsEngine::ResetSession() {
  recent_by_flair_.clear();
  messages_.clear();
  pending_toasts_.clear();
  contract_threads_.clear();
  race_threads_.clear();
  next_message_id_ = 1;
  next_thread_id_ = 1;
  pick_seq_ = 1;
}

const CommsPreset* CommsEngine::SelectPreset(
    const std::string& flair,
    const std::string& category,
    uint64_t salt) {
  auto find_bucket = [this](const std::string& f, const std::string& cat)
      -> const std::vector<size_t>* {
    const auto fit = by_flair_cat_.find(f);
    if (fit == by_flair_cat_.end()) return nullptr;
    const auto cit = fit->second.find(cat);
    if (cit == fit->second.end() || cit->second.empty()) return nullptr;
    return &cit->second;
  };

  std::string active_flair = flair;
  const std::vector<size_t>* bucket = find_bucket(active_flair, category);
  if (bucket == nullptr && active_flair != "fixers_and_street") {
    active_flair = "fixers_and_street";
    bucket = find_bucket(active_flair, category);
  }
  if (bucket == nullptr) {
    // Try any category under the requested flair that matches mission tone.
    bucket = find_bucket(flair, "fixer_gig");
    if (bucket != nullptr) active_flair = flair;
  }
  if (bucket == nullptr || bucket->empty()) {
    return nullptr;
  }

  const auto& recent = recent_by_flair_[active_flair];
  auto is_recent = [&recent](const std::string& id) {
    return std::find(recent.begin(), recent.end(), id) != recent.end();
  };

  std::vector<size_t> fresh;
  fresh.reserve(bucket->size());
  for (size_t idx : *bucket) {
    if (!is_recent(presets_[idx].id)) {
      fresh.push_back(idx);
    }
  }

  size_t chosen_idx = 0;
  if (!fresh.empty()) {
    const uint64_t h = SplitMix64(salt ^ (pick_seq_++ * 0x9E3779B97F4A7C15ULL));
    chosen_idx = fresh[static_cast<size_t>(h % fresh.size())];
  } else {
    // All matching presets are in the 64-entry ring: pick the oldest used one.
    size_t best_pos = recent.size() + 1U;
    chosen_idx = (*bucket)[0];
    for (size_t idx : *bucket) {
      const auto it = std::find(recent.begin(), recent.end(), presets_[idx].id);
      const size_t pos = static_cast<size_t>(it - recent.begin());
      if (pos < best_pos) {
        best_pos = pos;
        chosen_idx = idx;
      }
    }
    ++pick_seq_;
  }

  RecordUsedPreset(active_flair, presets_[chosen_idx].id);
  return &presets_[chosen_idx];
}

void CommsEngine::RecordUsedPreset(const std::string& flair, const std::string& preset_id) {
  auto& ring = recent_by_flair_[flair];
  // Move to back if already present, then cap at kCommsAntiRepeatWindow (64).
  const auto existing = std::find(ring.begin(), ring.end(), preset_id);
  if (existing != ring.end()) {
    ring.erase(existing);
  }
  ring.push_back(preset_id);
  while (ring.size() > kCommsAntiRepeatWindow) {
    ring.pop_front();
  }
}

int32_t CommsEngine::AllocateThreadForContract(int32_t contract_id) {
  if (contract_id > 0) {
    const auto it = contract_threads_.find(contract_id);
    if (it != contract_threads_.end()) {
      return it->second;
    }
  }
  const int32_t tid = next_thread_id_++;
  if (contract_id > 0) {
    contract_threads_[contract_id] = tid;
  }
  return tid;
}

int32_t CommsEngine::AllocateThreadForRace(int32_t race_id) {
  if (race_id > 0) {
    const auto it = race_threads_.find(race_id);
    if (it != race_threads_.end()) {
      return it->second;
    }
  }
  const int32_t tid = next_thread_id_++;
  if (race_id > 0) {
    race_threads_[race_id] = tid;
  }
  return tid;
}

int32_t CommsEngine::PushMessage(CommsMessage msg, bool enqueue_toast) {
  msg.message_id = next_message_id_++;
  const int32_t id = msg.message_id;
  messages_.push_back(std::move(msg));
  if (enqueue_toast) {
    pending_toasts_.push_back(id);
  }
  TrimInbox();
  return id;
}

void CommsEngine::TrimInbox() {
  while (messages_.size() > kCommsMaxInboxMessages) {
    const int32_t evicted_id = messages_.front().message_id;
    messages_.erase(messages_.begin());
    const auto tit = std::find(pending_toasts_.begin(), pending_toasts_.end(), evicted_id);
    if (tit != pending_toasts_.end()) {
      pending_toasts_.erase(tit);
    }
  }
}

int32_t CommsEngine::EmitContractAccepted(const CommsContractInput& input) {
  if (input.contract == nullptr) {
    return 0;
  }
  const DynamicContract& c = *input.contract;
  const int32_t thread_id = AllocateThreadForContract(c.contract_id);
  const FixerId fixer = static_cast<FixerId>(c.fixer_id);
  const std::string flair = ResolveCommsFlair(
      c.sponsor_faction_id, fixer, c.kind, input.sponsor_is_player_corp);
  const std::string category = ResolveContractCommsCategory(c.kind, fixer);
  const TargetDossier dossier = BuildTargetDossier(input);
  const std::string sim_reason = SynthesizeSimReason(input);

  std::string sender_name = ResolveFixerSenderName(fixer);
  if (c.kind == ContractKind::NcpdBounty) {
    sender_name = "NCPD Dispatch";
  } else if (sender_name.empty()) {
    if (!input.sponsor_bloc_name.empty() && !input.sponsor_faction_name.empty()) {
      sender_name = input.sponsor_faction_name + " (" + input.sponsor_bloc_name + ")";
    } else if (!input.sponsor_faction_name.empty()) {
      sender_name = input.sponsor_faction_name + " Ops";
    } else {
      sender_name = "Night City Broker";
    }
  }

  const int64_t ghost_bonus =
      (c.kind == ContractKind::NcpdBounty)
          ? c.bounty_clear_bonus
          : static_cast<int64_t>(std::llround(static_cast<double>(c.reward_eddies) * 0.25));

  std::unordered_map<std::string, std::string> vars = {
      {"SENDER_NAME", sender_name},
      {"SPONSOR_FACTION", !input.sponsor_faction_name.empty() ? input.sponsor_faction_name : sender_name},
      {"SPONSOR_BLOC", !input.sponsor_bloc_name.empty() ? input.sponsor_bloc_name : "Operations"},
      {"TARGET_FACTION", !input.target_faction_name.empty() ? input.target_faction_name : "hostiles"},
      {"TARGET_NODE", dossier.location_name},
      {"DISTRICT", dossier.district_name},
      {"TARGET_NAME", dossier.target_name},
      {"TARGET_CHROME", dossier.target_chrome},
      {"TARGET_WEAPON", dossier.target_weapon},
      {"SQUAD_SIZE", std::to_string(dossier.squad_size)},
      {"SIM_REASON", sim_reason},
      {"REWARD", FormatEddiesComms(c.reward_eddies)},
      {"GHOST_BONUS", FormatEddiesComms(ghost_bonus)},
      {"BOUNTY_CHARGES", !dossier.charges_joined.empty() ? dossier.charges_joined : "Armed Felony Warrant"},
  };

  const uint64_t salt =
      static_cast<uint64_t>(c.contract_id) * 0x9E3779B97F4A7C15ULL ^
      static_cast<uint64_t>(input.game_seconds);
  const CommsPreset* preset = SelectPreset(flair, category, salt);

  const std::string portrait = ResolveCommsPortraitKey(
      c.sponsor_faction_id, fixer, c.kind, false);
  const std::string tag = DefaultSenderTag(
      flair, input.sponsor_faction_name, dossier.district_name, c.kind);
  const uint32_t accent =
      (c.kind == ContractKind::NcpdBounty) ? 0x38B6FFFFU : input.sender_accent_rgba;

  // Beat 1: Immediate Narrative SMS / Warrant Dispatch.
  CommsMessage beat1;
  beat1.thread_id = thread_id;
  beat1.game_seconds = input.game_seconds;
  beat1.kind = (c.kind == ContractKind::NcpdBounty)
                   ? CommsMessageKind::BountyWarrant
                   : CommsMessageKind::ContractBriefing;
  beat1.contract_id = c.contract_id;
  beat1.sender_faction_id = c.sponsor_faction_id;
  beat1.accent_rgba = accent;
  beat1.flair = flair;
  beat1.sender_name = sender_name;
  beat1.sender_tag = tag;
  beat1.portrait_key = portrait;
  beat1.delay_seconds = 0;

  if (preset != nullptr) {
    beat1.subject = RenderCommsTemplate(preset->subject, vars);
    beat1.body = RenderCommsTemplate(preset->body, vars);
    beat1.signoff = RenderCommsTemplate(preset->signoff, vars);
  } else {
    beat1.subject = !c.title.empty() ? c.title : FallbackContractSubject(c.kind, dossier.location_name);
    if (c.kind == ContractKind::NcpdBounty) {
      beat1.body = "Warrant active on " + dossier.target_name + " in " + dossier.district_name +
                   ". Charges: " + dossier.charges_joined + ". " + sim_reason +
                   " Payout " + FormatEddiesComms(c.reward_eddies) + " on confirmation.";
      beat1.signoff = "NCPD CAD // AUTO-DISPATCH";
    } else {
      beat1.body = sim_reason + " Target site: " + dossier.location_name + " (" +
                   dossier.district_name + "). Payout " + FormatEddiesComms(c.reward_eddies) +
                   " upon completion.";
      beat1.signoff = sender_name;
    }
  }
  PushMessage(std::move(beat1), true);

  // Beat 2: Delayed Tactical Dossier Card (+3s follow-up chime with live intel).
  CommsMessage beat2;
  beat2.thread_id = thread_id;
  beat2.game_seconds = input.game_seconds + 3;
  beat2.kind = CommsMessageKind::TargetDossier;
  beat2.contract_id = c.contract_id;
  beat2.sender_faction_id = c.sponsor_faction_id;
  beat2.accent_rgba = accent;
  beat2.flair = flair;
  beat2.sender_name = sender_name;
  beat2.sender_tag = tag;
  beat2.portrait_key = portrait;
  beat2.delay_seconds = 3;

  if (c.kind == ContractKind::NcpdBounty) {
    const BountyTier tier = SanitizeBountyTier(c.bounty_tier);
    const BountyTierSpec spec = GetBountyTierSpec(tier);
    beat2.subject = "NCPD WARRANT DOSSIER // " + dossier.target_name;
    beat2.body = "Attached encrypted CAD warrant packet. Kiroshi scanner telemetry synced to suspect profile.";
    beat2.attachment_title = std::string("CAD WARRANT // ") + spec.warrant_class;
    std::ostringstream att;
    att << "SUSPECT: " << dossier.target_name << "\n"
        << "CHARGES: " << dossier.charges_joined << "\n"
        << "CHROME:  " << dossier.target_chrome << "\n"
        << "ARMED:   " << dossier.target_weapon << "\n"
        << "HOSTILES: " << dossier.squad_size << " flagged at " << dossier.location_name << "\n"
        << "BOUNTY:  " << FormatEddiesComms(c.reward_eddies)
        << " (+ " << FormatEddiesComms(c.bounty_clear_bonus) << " full-clear)";
    beat2.attachment_body = att.str();
  } else {
    beat2.subject = "TACTICAL DOSSIER // " + dossier.location_name;
    beat2.body = "Pushing the live recon packet to your optics. Read it before you cross the perimeter.";
    beat2.attachment_title = "TARGET DOSSIER // " + dossier.location_name;
    std::ostringstream att;
    att << "HVT / LEAD: " << dossier.target_name << "\n"
        << "CHROME:     " << dossier.target_chrome << "\n"
        << "LOADOUT:    " << dossier.target_weapon << "\n"
        << "GARRISON:   ~" << dossier.squad_size << " hostiles (" << dossier.district_name << ")\n"
        << "PAYOUT:     " << FormatEddiesComms(c.reward_eddies)
        << "  |  GHOST BONUS: +" << FormatEddiesComms(ghost_bonus);
    beat2.attachment_body = att.str();
  }
  PushMessage(std::move(beat2), true);

  return thread_id;
}

int32_t CommsEngine::EmitContractOutcome(
    const CommsContractInput& input,
    bool success,
    bool discovered,
    bool abandoned,
    int64_t paid_eddies) {
  if (input.contract == nullptr) {
    return 0;
  }
  const DynamicContract& c = *input.contract;
  const int32_t thread_id = AllocateThreadForContract(c.contract_id);
  const FixerId fixer = static_cast<FixerId>(c.fixer_id);
  const std::string flair = ResolveCommsFlair(
      c.sponsor_faction_id, fixer, c.kind, input.sponsor_is_player_corp);
  const std::string category =
      abandoned ? "debrief_abandon"
                : (success && !discovered ? "debrief_stealth" : "debrief_loud");
  const TargetDossier dossier = BuildTargetDossier(input);

  std::string sender_name = ResolveFixerSenderName(fixer);
  if (c.kind == ContractKind::NcpdBounty) {
    sender_name = "NCPD Dispatch";
  } else if (sender_name.empty()) {
    sender_name = !input.sponsor_faction_name.empty()
                      ? (input.sponsor_faction_name + " Ops")
                      : "Night City Broker";
  }

  const int64_t effective_pay = paid_eddies > 0 ? paid_eddies : c.reward_eddies;
  std::unordered_map<std::string, std::string> vars = {
      {"SENDER_NAME", sender_name},
      {"SPONSOR_FACTION", !input.sponsor_faction_name.empty() ? input.sponsor_faction_name : sender_name},
      {"SPONSOR_BLOC", !input.sponsor_bloc_name.empty() ? input.sponsor_bloc_name : "Operations"},
      {"TARGET_FACTION", !input.target_faction_name.empty() ? input.target_faction_name : "hostiles"},
      {"TARGET_NODE", dossier.location_name},
      {"DISTRICT", dossier.district_name},
      {"TARGET_NAME", dossier.target_name},
      {"TARGET_CHROME", dossier.target_chrome},
      {"TARGET_WEAPON", dossier.target_weapon},
      {"SQUAD_SIZE", std::to_string(dossier.squad_size)},
      {"SIM_REASON", SynthesizeSimReason(input)},
      {"REWARD", FormatEddiesComms(effective_pay)},
      {"GHOST_BONUS", FormatEddiesComms(static_cast<int64_t>(std::llround(static_cast<double>(c.reward_eddies) * 0.25)))},
      {"BOUNTY_CHARGES", !dossier.charges_joined.empty() ? dossier.charges_joined : "Armed Felony Warrant"},
  };

  const uint64_t salt =
      static_cast<uint64_t>(c.contract_id) * 0xBF58476D1CE4E5B9ULL ^
      static_cast<uint64_t>(input.game_seconds) ^ (abandoned ? 0xAAU : (discovered ? 0xBBU : 0xCCU));
  const CommsPreset* preset = SelectPreset(flair, category, salt);

  CommsMessage msg;
  msg.thread_id = thread_id;
  msg.game_seconds = input.game_seconds;
  msg.kind = CommsMessageKind::ContractDebrief;
  msg.contract_id = c.contract_id;
  msg.sender_faction_id = c.sponsor_faction_id;
  msg.accent_rgba =
      (c.kind == ContractKind::NcpdBounty) ? 0x38B6FFFFU : input.sender_accent_rgba;
  msg.flair = flair;
  msg.sender_name = sender_name;
  msg.sender_tag = DefaultSenderTag(
      flair, input.sponsor_faction_name, dossier.district_name, c.kind);
  msg.portrait_key = ResolveCommsPortraitKey(
      c.sponsor_faction_id, fixer, c.kind, false);
  msg.delay_seconds = 0;

  if (preset != nullptr) {
    msg.subject = RenderCommsTemplate(preset->subject, vars);
    msg.body = RenderCommsTemplate(preset->body, vars);
    msg.signoff = RenderCommsTemplate(preset->signoff, vars);
  } else if (abandoned) {
    msg.subject = "CONTRACT DROPPED // " + dossier.location_name;
    msg.body = "You walked off the job at " + dossier.location_name +
               ". Word travels fast in " + dossier.district_name + ", V — don't make a habit of it.";
    msg.signoff = sender_name;
  } else if (success && !discovered) {
    msg.subject = "CLEAN RUN // " + dossier.location_name;
    msg.body = "Ghost work at " + dossier.location_name + ". No alarms, no witnesses. " +
               FormatEddiesComms(effective_pay) + " just hit your account.";
    msg.signoff = sender_name;
  } else if (success) {
    msg.subject = "JOB CLOSED // " + dossier.location_name;
    msg.body = "Loud enough to wake half of " + dossier.district_name +
               ", but the work at " + dossier.location_name + " is done. Wired " +
               FormatEddiesComms(effective_pay) + ".";
    msg.signoff = sender_name;
  } else {
    msg.subject = "JOB BLOWN // " + dossier.location_name;
    msg.body = "The op at " + dossier.location_name +
               " went sideways. No cred for a blown run — regroup and wait for the next ping.";
    msg.signoff = sender_name;
  }

  return PushMessage(std::move(msg), true);
}

int32_t CommsEngine::EmitRaceBriefing(const CommsRaceInput& input) {
  const int32_t thread_id = AllocateThreadForRace(input.race_id);
  const std::string category = !input.category.empty() ? input.category : "race_circuit";
  const std::string sender_name = "Claire // Night City Grid";

  std::unordered_map<std::string, std::string> vars = {
      {"SENDER_NAME", sender_name},
      {"RACE_NAME", !input.race_name.empty() ? input.race_name : "Midnight Run"},
      {"RACE_MODE", !input.race_mode.empty() ? input.race_mode : "Circuit"},
      {"DISTRICT", !input.district_name.empty() ? input.district_name : "Night City"},
      {"RACE_BUYIN", FormatEddiesComms(input.buy_in_eddies)},
      {"REWARD", FormatEddiesComms(input.reward_eddies)},
      {"RACE_RIVAL", !input.rival_name.empty() ? input.rival_name : "Grid Pack"},
      {"RACE_CAR", !input.rival_car.empty() ? input.rival_car : "Tuned Quadra"},
      {"RACE_LAPS", std::to_string(std::max(1, input.laps))},
      {"RACE_CHECKPOINTS", std::to_string(std::max(1, input.checkpoints))},
  };

  const uint64_t salt =
      static_cast<uint64_t>(input.race_id) * 0x9E3779B97F4A7C15ULL ^
      static_cast<uint64_t>(input.game_seconds);
  const CommsPreset* preset = SelectPreset("underground_racing", category, salt);

  CommsMessage msg;
  msg.thread_id = thread_id;
  msg.game_seconds = input.game_seconds;
  msg.kind = CommsMessageKind::RaceBriefing;
  msg.race_id = input.race_id;
  msg.accent_rgba = 0xF5C242FFU;
  msg.flair = "underground_racing";
  msg.sender_name = sender_name;
  msg.sender_tag = DefaultSenderTag(
      "underground_racing", "", input.district_name, ContractKind::AssaultSupport);
  msg.portrait_key = "racing";
  msg.delay_seconds = 0;

  if (preset != nullptr) {
    msg.subject = RenderCommsTemplate(preset->subject, vars);
    msg.body = RenderCommsTemplate(preset->body, vars);
    msg.signoff = RenderCommsTemplate(preset->signoff, vars);
  } else {
    msg.subject = "GRID LIVE // " + vars["RACE_NAME"];
    msg.body = vars["RACE_MODE"] + " run locked in " + vars["DISTRICT"] + ". Buy-in " +
               vars["RACE_BUYIN"] + ", winner takes " + vars["REWARD"] + ". Watch " +
               vars["RACE_RIVAL"] + " in the " + vars["RACE_CAR"] + ".";
    msg.signoff = "SEE YOU ON THE LINE";
  }

  std::ostringstream att;
  att << "EVENT:   " << vars["RACE_NAME"] << " (" << vars["RACE_MODE"] << ")\n"
      << "GRID:    " << vars["DISTRICT"] << "  |  " << vars["RACE_LAPS"]
      << " lap(s), " << vars["RACE_CHECKPOINTS"] << " gates\n"
      << "RIVAL:   " << vars["RACE_RIVAL"] << " (" << vars["RACE_CAR"] << ")\n"
      << "POT:     " << vars["REWARD"] << "  (Buy-in " << vars["RACE_BUYIN"] << ")";
  msg.attachment_title = "RACE TELEMETRY // " + vars["RACE_MODE"];
  msg.attachment_body = att.str();

  PushMessage(std::move(msg), true);
  return thread_id;
}

int32_t CommsEngine::EmitRaceOutcome(
    const CommsRaceInput& input,
    bool won,
    int32_t place,
    int64_t payout_eddies,
    int32_t takedowns) {
  const int32_t thread_id = AllocateThreadForRace(input.race_id);
  const std::string category = won ? "race_win" : "race_loss";
  const std::string sender_name = "Claire // Night City Grid";

  std::unordered_map<std::string, std::string> vars = {
      {"SENDER_NAME", sender_name},
      {"RACE_NAME", !input.race_name.empty() ? input.race_name : "Midnight Run"},
      {"RACE_MODE", !input.race_mode.empty() ? input.race_mode : "Circuit"},
      {"DISTRICT", !input.district_name.empty() ? input.district_name : "Night City"},
      {"RACE_BUYIN", FormatEddiesComms(input.buy_in_eddies)},
      {"REWARD", FormatEddiesComms(payout_eddies > 0 ? payout_eddies : input.reward_eddies)},
      {"RACE_RIVAL", !input.rival_name.empty() ? input.rival_name : "the pack"},
      {"RACE_CAR", !input.rival_car.empty() ? input.rival_car : "Tuned Quadra"},
      {"RACE_LAPS", std::to_string(std::max(1, input.laps))},
      {"RACE_CHECKPOINTS", std::to_string(std::max(1, input.checkpoints))},
  };

  const uint64_t salt =
      static_cast<uint64_t>(input.race_id) * 0x94D049BB133111EBULL ^
      static_cast<uint64_t>(input.game_seconds) ^ static_cast<uint64_t>(place);
  const CommsPreset* preset = SelectPreset("underground_racing", category, salt);

  CommsMessage msg;
  msg.thread_id = thread_id;
  msg.game_seconds = input.game_seconds;
  msg.kind = CommsMessageKind::RaceDebrief;
  msg.race_id = input.race_id;
  msg.accent_rgba = won ? 0xF5C242FFU : 0xE84A5FFFU;
  msg.flair = "underground_racing";
  msg.sender_name = sender_name;
  msg.sender_tag = DefaultSenderTag(
      "underground_racing", "", input.district_name, ContractKind::AssaultSupport);
  msg.portrait_key = "racing";
  msg.delay_seconds = 0;

  if (preset != nullptr) {
    msg.subject = RenderCommsTemplate(preset->subject, vars);
    msg.body = RenderCommsTemplate(preset->body, vars);
    msg.signoff = RenderCommsTemplate(preset->signoff, vars);
  } else if (won) {
    msg.subject = "CHECKERED FLAG // " + vars["RACE_NAME"];
    msg.body = "P" + std::to_string(std::max(1, place)) + " finish at " + vars["RACE_NAME"] +
               ". Purse of " + vars["REWARD"] + " cleared to your wallet.";
    if (takedowns > 0) {
      msg.body += " Plus " + std::to_string(takedowns) + " confirmed takedown(s).";
    }
    msg.signoff = "NIGHT CITY GRID";
  } else {
    msg.subject = "BURNED RUBBER // " + vars["RACE_NAME"];
    msg.body = "Finished P" + std::to_string(std::max(1, place)) + " at " + vars["RACE_NAME"] +
               ". " + vars["RACE_RIVAL"] + " walked away with the pot — retune and run it back.";
    msg.signoff = "NIGHT CITY GRID";
  }

  return PushMessage(std::move(msg), true);
}

int32_t CommsEngine::PopPendingToastMessageId() {
  while (!pending_toasts_.empty()) {
    const int32_t id = pending_toasts_.front();
    pending_toasts_.pop_front();
    if (FindMessage(id) != nullptr) {
      return id;
    }
  }
  return 0;
}

int32_t CommsEngine::UnreadCount() const {
  int32_t count = 0;
  for (const auto& m : messages_) {
    if (!m.is_read) {
      ++count;
    }
  }
  return count;
}

const CommsMessage* CommsEngine::FindMessage(int32_t message_id) const {
  for (const auto& m : messages_) {
    if (m.message_id == message_id) {
      return &m;
    }
  }
  return nullptr;
}

std::vector<CommsThreadSummary> CommsEngine::ListThreads() const {
  std::unordered_map<int32_t, size_t> index_by_tid;
  std::vector<CommsThreadSummary> threads;
  for (const auto& m : messages_) {
    const auto it = index_by_tid.find(m.thread_id);
    if (it == index_by_tid.end()) {
      CommsThreadSummary s;
      s.thread_id = m.thread_id;
      s.latest_message_id = m.message_id;
      s.latest_game_seconds = m.game_seconds;
      s.contract_id = m.contract_id;
      s.race_id = m.race_id;
      s.sender_faction_id = m.sender_faction_id;
      s.accent_rgba = m.accent_rgba;
      s.latest_kind = m.kind;
      s.flair = m.flair;
      s.sender_name = m.sender_name;
      s.sender_tag = m.sender_tag;
      s.portrait_key = m.portrait_key;
      s.subject = m.subject;
      s.preview = MakePreview(m.subject, m.body);
      s.message_count = 1;
      s.unread_count = m.is_read ? 0 : 1;
      index_by_tid[m.thread_id] = threads.size();
      threads.push_back(std::move(s));
    } else {
      auto& s = threads[it->second];
      s.message_count += 1;
      if (!m.is_read) {
        s.unread_count += 1;
      }
      if (m.message_id >= s.latest_message_id) {
        s.latest_message_id = m.message_id;
        s.latest_game_seconds = m.game_seconds;
        s.latest_kind = m.kind;
        s.subject = m.subject;
        s.preview = MakePreview(m.subject, m.body);
        s.accent_rgba = m.accent_rgba;
      }
    }
  }
  // Most recently active threads first.
  std::sort(threads.begin(), threads.end(), [](const CommsThreadSummary& a, const CommsThreadSummary& b) {
    return a.latest_message_id > b.latest_message_id;
  });
  return threads;
}

std::vector<const CommsMessage*> CommsEngine::GetThreadMessages(int32_t thread_id) const {
  std::vector<const CommsMessage*> out;
  for (const auto& m : messages_) {
    if (m.thread_id == thread_id) {
      out.push_back(&m);
    }
  }
  return out;
}

int32_t CommsEngine::FindThreadForContract(int32_t contract_id) const {
  const auto it = contract_threads_.find(contract_id);
  return it != contract_threads_.end() ? it->second : 0;
}

int32_t CommsEngine::FindThreadForRace(int32_t race_id) const {
  const auto it = race_threads_.find(race_id);
  return it != race_threads_.end() ? it->second : 0;
}

bool CommsEngine::MarkThreadRead(int32_t thread_id) {
  bool any = false;
  for (auto& m : messages_) {
    if (m.thread_id == thread_id && !m.is_read) {
      m.is_read = true;
      any = true;
    }
  }
  return any;
}

void CommsEngine::MarkAllRead() {
  for (auto& m : messages_) {
    m.is_read = true;
  }
}

}  // namespace neon::sim
