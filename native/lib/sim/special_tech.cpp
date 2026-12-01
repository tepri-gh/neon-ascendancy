#include "special_tech.hpp"

#include <algorithm>

namespace neon::sim {

namespace {

constexpr int32_t kSpecialTechScavFactionId = 7;

SpecialTechTierDef MakeTier(
    int32_t tier,
    std::string code,
    std::string display_name,
    std::string description,
    TechCategory prereq_category,
    int32_t prereq_tier,
    double research_cost,
    int64_t eddies_cost,
    std::string capability_tag,
    std::vector<ModifierEntry> modifiers) {
  SpecialTechTierDef t;
  t.tier = tier;
  t.code = std::move(code);
  t.display_name = std::move(display_name);
  t.description = std::move(description);
  t.prereq_category = prereq_category;
  t.prereq_tier = prereq_tier;
  t.research_cost = research_cost;
  t.eddies_cost = eddies_cost;
  t.capability_tag = std::move(capability_tag);
  t.modifiers = std::move(modifiers);
  return t;
}

SpecialTechTrackDef MakeTrack(
    std::string track_code,
    std::string display_name,
    int32_t owner_faction_id,
    bool player_selectable,
    SpecialTechTierDef t1,
    SpecialTechTierDef t2,
    SpecialTechTierDef t3) {
  SpecialTechTrackDef tr;
  tr.track_code = std::move(track_code);
  tr.display_name = std::move(display_name);
  tr.owner_faction_id = owner_faction_id;
  tr.player_selectable = player_selectable;
  tr.tiers = {std::move(t1), std::move(t2), std::move(t3)};
  return tr;
}

ModifierEntry MulMod(ModifierTarget target, double value) {
  return ModifierEntry{target, ModifierOp::Mul, value};
}

ModifierEntry AddMod(ModifierTarget target, double value) {
  return ModifierEntry{target, ModifierOp::Add, value};
}

} // namespace

std::optional<TechCategory> ParseTechCategoryName(std::string_view name) {
  if (name == "weapons") return TechCategory::Weapons;
  if (name == "cyberware") return TechCategory::Cyberware;
  if (name == "vehicles") return TechCategory::Vehicles;
  if (name == "drugs") return TechCategory::Drugs;
  if (name == "robotics") return TechCategory::Robotics;
  return std::nullopt;
}

const char* TechCategoryDisplayName(TechCategory cat) {
  switch (cat) {
    case TechCategory::Weapons: return "Weapons";
    case TechCategory::Cyberware: return "Cyberware";
    case TechCategory::Vehicles: return "Vehicles";
    case TechCategory::Drugs: return "Drugs";
    case TechCategory::Robotics: return "Robotics";
  }
  return "Weapons";
}

SpecialTechDefs DefaultSpecialTechDefs() {
  SpecialTechDefs defs;
  defs.tracks.reserve(20);

  // --- 5 Corporations ---
  defs.tracks.push_back(MakeTrack(
      "arasaka_shinobi", "Project Shinobi", 20, false,
      MakeTier(1, "arasaka_shinobi_t1", "Optical Camo Rig",
               "Active refractive dermal weave for Arasaka counter-intel squads.",
               TechCategory::Cyberware, 3, 120.0, 45000, "arasaka_optical_camo",
               {MulMod(ModifierTarget::PillarEspionageOutput, 1.10),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.05)}),
      MakeTier(2, "arasaka_shinobi_t2", "Cyber-Ninja Corps",
               "Dedicated mantis-blade and Sandevistan strike detachments backed by Soulkiller ICE.",
               TechCategory::Cyberware, 4, 260.0, 110000, "arasaka_cyber_ninja_corps",
               {MulMod(ModifierTarget::PillarEspionageOutput, 1.12),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.10),
                MulMod(ModifierTarget::PillarTechSpeed, 1.08)}),
      MakeTier(3, "arasaka_shinobi_t3", "Oni Exoskeleton",
               "Stealth-coated full-body power armor uniting cyber-ninja agility with heavy ballistic plating.",
               TechCategory::Cyberware, 5, 450.0, 220000, "arasaka_oni_exoskeleton",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.18),
                MulMod(ModifierTarget::PillarEspionageOutput, 1.15),
                MulMod(ModifierTarget::NodeStrength, 1.10)})));

  defs.tracks.push_back(MakeTrack(
      "militech_centaur", "Centaur Power Armor", 21, false,
      MakeTier(1, "militech_centaur_t1", "Tactical Exo-Harness",
               "Servo-assisted load-bearing rigs enabling heavy weapons deployment in urban blocks.",
               TechCategory::Weapons, 3, 120.0, 45000, "militech_exo_harness",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.10),
                MulMod(ModifierTarget::NodeStrength, 1.05)}),
      MakeTier(2, "militech_centaur_t2", "Centaur Power Armor",
               "Full armored military exoskeletons turning frontline garrisons into hardened spearheads.",
               TechCategory::Weapons, 4, 260.0, 110000, "militech_centaur_power_armor",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.14),
                MulMod(ModifierTarget::NodeStrength, 1.10),
                MulMod(ModifierTarget::BlocManpowerRegen, 1.08)}),
      MakeTier(3, "militech_centaur_t3", "Basilisk Vanguard",
               "Combined-arms panzer and heavy exo doctrine dominating every Night City front.",
               TechCategory::Weapons, 5, 450.0, 220000, "militech_basilisk_vanguard",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.22),
                MulMod(ModifierTarget::NodeStrength, 1.15),
                AddMod(ModifierTarget::WarSupportThreshold, -6.0)})));

  defs.tracks.push_back(MakeTrack(
      "kangtao_swarm", "Smart-Swarm Network", 22, false,
      MakeTier(1, "kangtao_swarm_t1", "Smart-Link Uplink",
               "Shared target-lock telemetry synchronizing smart firearms and recon drones.",
               TechCategory::Robotics, 3, 120.0, 45000, "kangtao_smart_uplink",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.08),
                MulMod(ModifierTarget::PillarEspionageOutput, 1.08)}),
      MakeTier(2, "kangtao_swarm_t2", "Hunter-Killer Swarm",
               "Mass-produced autonomous smart-missile drones slashing hardware replacement cost.",
               TechCategory::Robotics, 4, 260.0, 110000, "kangtao_hunter_swarm",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.12),
                MulMod(ModifierTarget::MaterielCostMul, 0.90),
                MulMod(ModifierTarget::PillarTechSpeed, 1.10)}),
      MakeTier(3, "kangtao_swarm_t3", "Autonomous Aegis",
               "Self-coordinating orbital-linked smart defense grid protecting every Kang Tao asset.",
               TechCategory::Robotics, 5, 450.0, 220000, "kangtao_autonomous_aegis",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.18),
                MulMod(ModifierTarget::PillarEspionageOutput, 1.14),
                MulMod(ModifierTarget::MaterielCostMul, 0.86)})));

  defs.tracks.push_back(MakeTrack(
      "biotechnica_eden", "Project Eden", 23, false,
      MakeTier(1, "biotechnica_eden_t1", "Combat Bioware",
               "Lab-grown adrenal and tissue grafts lowering casualty recovery times.",
               TechCategory::Drugs, 3, 120.0, 45000, "biotechnica_combat_bioware",
               {MulMod(ModifierTarget::BlocManpowerRegen, 1.12),
                MulMod(ModifierTarget::PillarEconomyOutput, 1.06)}),
      MakeTier(2, "biotechnica_eden_t2", "CHOOH2 Bio-Farms",
               "High-yield synthetic protein and fuel vats stabilizing districts and cashflow.",
               TechCategory::Drugs, 4, 260.0, 110000, "biotechnica_chooh2_biofarms",
               {MulMod(ModifierTarget::PillarEconomyOutput, 1.14),
                MulMod(ModifierTarget::NodeLoyaltyResist, 1.12),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.06)}),
      MakeTier(3, "biotechnica_eden_t3", "Apex Regen Troopers",
               "Genetically engineered shock security with rapid cellular regeneration.",
               TechCategory::Drugs, 5, 450.0, 220000, "biotechnica_apex_regen_soldiers",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.16),
                MulMod(ModifierTarget::PillarEconomyOutput, 1.16),
                MulMod(ModifierTarget::BlocManpowerRegen, 1.20)})));

  defs.tracks.push_back(MakeTrack(
      "petrochem_chooh2", "CHOOH2 Heavy Burn", 43, false,
      MakeTier(1, "petrochem_chooh2_t1", "Armored Tankers",
               "Up-armored CHOOH2 supply convoys trimming operational logistics upkeep.",
               TechCategory::Vehicles, 3, 120.0, 45000, "petrochem_armored_tankers",
               {MulMod(ModifierTarget::EconomyUpkeepMul, 0.92),
                MulMod(ModifierTarget::PillarEconomyOutput, 1.08)}),
      MakeTier(2, "petrochem_chooh2_t2", "Thermobaric Ordnance",
               "High-energy fuel-air munitions issued to Petrochem security brigades.",
               TechCategory::Vehicles, 4, 260.0, 110000, "petrochem_thermobaric_ordnance",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.12),
                MulMod(ModifierTarget::NodeStrength, 1.10),
                MulMod(ModifierTarget::PillarEconomyOutput, 1.10)}),
      MakeTier(3, "petrochem_chooh2_t3", "Fuel Monopoly Grid",
               "City-wide CHOOH2 distribution leverage powering heavy industrial war machines.",
               TechCategory::Vehicles, 5, 450.0, 220000, "petrochem_fuel_monopoly",
               {MulMod(ModifierTarget::PillarEconomyOutput, 1.20),
                MulMod(ModifierTarget::EconomyUpkeepMul, 0.86),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.14)})));

  // --- 3 Paramilitaries ---
  defs.tracks.push_back(MakeTrack(
      "barghest_chimera", "Dogtown Chimera Doctrine", 10, false,
      MakeTier(1, "barghest_chimera_t1", "Airdrop Rigging",
               "Black-market orbital/airdrop procurement slashing arms acquisition prices.",
               TechCategory::Weapons, 3, 120.0, 45000, "barghest_airdrop_rigging",
               {MulMod(ModifierTarget::MaterielCostMul, 0.90),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.07)}),
      MakeTier(2, "barghest_chimera_t2", "Heavy Ballistic Rig",
               "Layered Dogtown ceramic-composite combat suits for urban siege defense.",
               TechCategory::Weapons, 4, 260.0, 110000, "barghest_heavy_ballistic_rig",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.13),
                MulMod(ModifierTarget::NodeStrength, 1.12),
                MulMod(ModifierTarget::PillarInfluenceOutput, 1.10)}),
      MakeTier(3, "barghest_chimera_t3", "Chimera Doctrine",
               "Refurbished Militech super-heavy armor and shock brigades holding the zone.",
               TechCategory::Weapons, 5, 450.0, 220000, "barghest_chimera_doctrine",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.20),
                MulMod(ModifierTarget::NodeStrength, 1.15),
                MulMod(ModifierTarget::MaterielCostMul, 0.88)})));

  defs.tracks.push_back(MakeTrack(
      "sixth_street_patriot", "Patriot Militia Doctrine", 4, false,
      MakeTier(1, "sixth_street_patriot_t1", "Militia Drills",
               "Neighborhood reserve muster increasing manpower replenishment and morale.",
               TechCategory::Weapons, 3, 120.0, 45000, "sixth_street_militia_drills",
               {MulMod(ModifierTarget::BlocManpowerRegen, 1.12),
                MulMod(ModifierTarget::NodeLoyaltyResist, 1.08)}),
      MakeTier(2, "sixth_street_patriot_t2", "Fortified Blocks",
               "Entrenched turf checkpoints and veteran fire-teams guarding Santo Domingo.",
               TechCategory::Weapons, 4, 260.0, 110000, "sixth_street_fortified_blocks",
               {MulMod(ModifierTarget::NodeStrength, 1.14),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.10),
                MulMod(ModifierTarget::PillarCultureOutput, 1.10)}),
      MakeTier(3, "sixth_street_patriot_t3", "Veteran Exo-Cadre",
               "Fourth Corporate War surplus power-frames rebuilt by veteran armorers.",
               TechCategory::Weapons, 5, 450.0, 220000, "sixth_street_veteran_exo_cadre",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.18),
                MulMod(ModifierTarget::NodeStrength, 1.16),
                MulMod(ModifierTarget::BlocManpowerRegen, 1.16)})));

  defs.tracks.push_back(MakeTrack(
      "ncpd_maxtac", "MaxTac Psycho-Squad", 50, false,
      MakeTier(1, "ncpd_maxtac_t1", "NetWatch Dispatch",
               "City-wide crime telemetry and hardened dispatch net boosting tech & response.",
               TechCategory::Cyberware, 3, 120.0, 45000, "ncpd_netwatch_dispatch",
               {MulMod(ModifierTarget::PillarTechSpeed, 1.10),
                MulMod(ModifierTarget::NodeStrength, 1.08)}),
      MakeTier(2, "ncpd_maxtac_t2", "MaxTac Mantis Unit",
               "Experimental cyberpsycho-grade mantis & heavy-armor intervention squads.",
               TechCategory::Cyberware, 4, 260.0, 110000, "ncpd_maxtac_mantis_unit",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.15),
                MulMod(ModifierTarget::NodeStrength, 1.10),
                MulMod(ModifierTarget::PillarTechSpeed, 1.08)}),
      MakeTier(3, "ncpd_maxtac_t3", "MaxTac AV Response",
               "Rapid aerial MaxTac drop-teams projecting overwhelming lethality across precincts.",
               TechCategory::Cyberware, 5, 450.0, 220000, "ncpd_maxtac_av_response",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.22),
                MulMod(ModifierTarget::NodeStrength, 1.14),
                AddMod(ModifierTarget::WarSupportThreshold, -6.0)})));

  // --- 2 Syndicates ---
  defs.tracks.push_back(MakeTrack(
      "tyger_claws_neon", "Neon Syndicate Chrome", 2, false,
      MakeTier(1, "tyger_claws_neon_t1", "Smart-Link Jammer",
               "Signature dermal tattoos disrupting hostile smart-weapon locks.",
               TechCategory::Cyberware, 3, 120.0, 45000, "tyger_smartlink_jammer",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.08),
                MulMod(ModifierTarget::PillarEconomyOutput, 1.08)}),
      MakeTier(2, "tyger_claws_neon_t2", "Blade Sandevistan",
               "High-reflex katana strike cells funded by Japantown gambling empires.",
               TechCategory::Cyberware, 4, 260.0, 110000, "tyger_blade_sandevistan",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.12),
                MulMod(ModifierTarget::PillarEconomyOutput, 1.12),
                MulMod(ModifierTarget::PillarTechSpeed, 1.08)}),
      MakeTier(3, "tyger_claws_neon_t3", "Yakuza Chrome Elite",
               "Bespoke reflex-boosted cyber-armor frames turning syndicate muscle into apex duelists.",
               TechCategory::Cyberware, 5, 450.0, 220000, "tyger_yakuza_chrome_elite",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.18),
                MulMod(ModifierTarget::PillarEconomyOutput, 1.16),
                MulMod(ModifierTarget::NodeLoyaltyResist, 1.12)})));

  defs.tracks.push_back(MakeTrack(
      "valentinos_santa_muerte", "Santa Muerte Patronage", 3, false,
      MakeTier(1, "valentinos_santa_muerte_t1", "Barrio Festivals",
               "Heywood patronage networks cementing deep cultural influence and loyalty.",
               TechCategory::Drugs, 3, 120.0, 45000, "valentinos_barrio_festivals",
               {MulMod(ModifierTarget::PillarCultureOutput, 1.14),
                MulMod(ModifierTarget::NodeLoyaltyResist, 1.10)}),
      MakeTier(2, "valentinos_santa_muerte_t2", "Santa Muerte Guard",
               "Custom gold-plated armored enforcers defending neighborhood turf and revenue.",
               TechCategory::Drugs, 4, 260.0, 110000, "valentinos_santa_muerte_guard",
               {MulMod(ModifierTarget::PillarEconomyOutput, 1.12),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.10),
                MulMod(ModifierTarget::PillarCultureOutput, 1.12)}),
      MakeTier(3, "valentinos_santa_muerte_t3", "Golden Legion",
               "Artisanal heavy exo-chassis and unshakeable community devotion across Heywood.",
               TechCategory::Drugs, 5, 450.0, 220000, "valentinos_golden_legion",
               {MulMod(ModifierTarget::PillarCultureOutput, 1.20),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.16),
                MulMod(ModifierTarget::PillarEconomyOutput, 1.14)})));

  // --- 3 Tribes ---
  defs.tracks.push_back(MakeTrack(
      "aldecaldos_panzer", "Nomad Panzer Retrofit", 9, false,
      MakeTier(1, "aldecaldos_panzer_t1", "Smuggler Rig",
               "Border-running convoy modifications cutting upkeep and boosting trade revenue.",
               TechCategory::Vehicles, 3, 120.0, 45000, "aldecaldos_smuggler_rig",
               {MulMod(ModifierTarget::EconomyUpkeepMul, 0.90),
                MulMod(ModifierTarget::PillarEconomyOutput, 1.08)}),
      MakeTier(2, "aldecaldos_panzer_t2", "Panzer Retrofit",
               "Field-modified armored hover-tanks and neural-linked nomad fire-support.",
               TechCategory::Vehicles, 4, 260.0, 110000, "aldecaldos_panzer_retrofit",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.14),
                MulMod(ModifierTarget::NodeLoyaltyResist, 1.12),
                MulMod(ModifierTarget::EconomyUpkeepMul, 0.92)}),
      MakeTier(3, "aldecaldos_panzer_t3", "Mobile Fortress",
               "Self-sustaining nomad war-camp logistics and heavy armored exo-riders.",
               TechCategory::Vehicles, 5, 450.0, 220000, "aldecaldos_mobile_fortress",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.18),
                MulMod(ModifierTarget::PillarEconomyOutput, 1.16),
                MulMod(ModifierTarget::EconomyUpkeepMul, 0.86)})));

  defs.tracks.push_back(MakeTrack(
      "wraiths_raffen", "Raffen Shiv War-Rigs", 8, false,
      MakeTier(1, "wraiths_raffen_t1", "Sandstorm Raiders",
               "Outlaw hit-and-run convoy packs thriving on black-market salvage.",
               TechCategory::Vehicles, 3, 120.0, 45000, "wraiths_sandstorm_raiders",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.09),
                MulMod(ModifierTarget::TradeHostilePenalty, 0.80)}),
      MakeTier(2, "wraiths_raffen_t2", "Scavenged Power Frame",
               "Welded industrial exo-rigs bolted with autocannons and cheap spare parts.",
               TechCategory::Vehicles, 4, 260.0, 110000, "wraiths_scavenged_power_frame",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.14),
                MulMod(ModifierTarget::MaterielCostMul, 0.88),
                MulMod(ModifierTarget::BlocManpowerRegen, 1.10)}),
      MakeTier(3, "wraiths_raffen_t3", "Desert Terror Pack",
               "Relentless wasteland warband armored in salvaged corp power frames.",
               TechCategory::Vehicles, 5, 450.0, 220000, "wraiths_desert_terror_pack",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.22),
                MulMod(ModifierTarget::MaterielCostMul, 0.85),
                MulMod(ModifierTarget::BlocManpowerRegen, 1.16)})));

  defs.tracks.push_back(MakeTrack(
      "animals_juggernaut", "Apex Juice & Hydraulics", 6, false,
      MakeTier(1, "animals_juggernaut_t1", "Refined Juice",
               "High-potency combat stims turning street brawlers into relentless bruisers.",
               TechCategory::Drugs, 3, 120.0, 45000, "animals_refined_juice",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.10),
                MulMod(ModifierTarget::BlocManpowerRegen, 1.08)}),
      MakeTier(2, "animals_juggernaut_t2", "Hydraulic Frame",
               "Heavy myomar-and-piston exoskeleton grafts built for breaching fortified doors.",
               TechCategory::Drugs, 4, 260.0, 110000, "animals_hydraulic_frame",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.14),
                MulMod(ModifierTarget::NodeStrength, 1.12),
                MulMod(ModifierTarget::NodeLoyaltyResist, 1.08)}),
      MakeTier(3, "animals_juggernaut_t3", "Alpha Juggernaut",
               "Chem-infused super-heavy juggernaut rigs shrugging off small-arms fire.",
               TechCategory::Drugs, 5, 450.0, 220000, "animals_alpha_juggernaut",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.22),
                MulMod(ModifierTarget::NodeStrength, 1.16),
                MulMod(ModifierTarget::BlocManpowerRegen, 1.14)})));

  // --- 3 Ideological Collectives ---
  defs.tracks.push_back(MakeTrack(
      "mox_coalition", "Lizzie's Media & Shield", 11, false,
      MakeTier(1, "mox_coalition_t1", "BD Propaganda Net",
               "Curated braindance broadcasts winning hearts across Night City wards.",
               TechCategory::Cyberware, 3, 120.0, 45000, "mox_bd_propaganda_net",
               {MulMod(ModifierTarget::PillarInfluenceOutput, 1.12),
                MulMod(ModifierTarget::PillarCultureOutput, 1.10)}),
      MakeTier(2, "mox_coalition_t2", "Guardian Enforcers",
               "High-chrome close-protection teams hardening clubs and allied blocks.",
               TechCategory::Cyberware, 4, 260.0, 110000, "mox_guardian_enforcers",
               {MulMod(ModifierTarget::NodeLoyaltyResist, 1.14),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.12),
                MulMod(ModifierTarget::PillarInfluenceOutput, 1.10)}),
      MakeTier(3, "mox_coalition_t3", "Civic Coalition Shield",
               "City-wide populist alliance backed by armored Mox sentinel frames.",
               TechCategory::Cyberware, 5, 450.0, 220000, "mox_civic_coalition_shield",
               {MulMod(ModifierTarget::PillarInfluenceOutput, 1.20),
                MulMod(ModifierTarget::PillarCultureOutput, 1.18),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.14)})));

  defs.tracks.push_back(MakeTrack(
      "maelstrom_singularity", "Chrome Singularity", 1, false,
      MakeTier(1, "maelstrom_singularity_t1", "Optic Overclock",
               "Multi-spectrum cyberoptic arrays pushing targeting and dark-lab R&D.",
               TechCategory::Cyberware, 3, 120.0, 45000, "maelstrom_optic_overclock",
               {MulMod(ModifierTarget::PillarTechSpeed, 1.10),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.08)}),
      MakeTier(2, "maelstrom_singularity_t2", "Borg Exosuit",
               "Industrial full-conversion chassis wired straight into the central nervous system.",
               TechCategory::Cyberware, 4, 260.0, 110000, "maelstrom_borg_exosuit",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.15),
                MulMod(ModifierTarget::NodeStrength, 1.10),
                MulMod(ModifierTarget::MaterielCostMul, 0.90)}),
      MakeTier(3, "maelstrom_singularity_t3", "Chrome Singularity",
               "Zero-humanity full-borg apex frames terrorizing every industrial sector.",
               TechCategory::Cyberware, 5, 450.0, 220000, "maelstrom_chrome_singularity",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.22),
                MulMod(ModifierTarget::PillarTechSpeed, 1.16),
                MulMod(ModifierTarget::NodeStrength, 1.14)})));

  defs.tracks.push_back(MakeTrack(
      "vdb_blackwall", "Blackwall Lattice", 5, false,
      MakeTier(1, "vdb_blackwall_t1", "Subnet Fortress",
               "Pacifica air-gapped subnets multiplying netrunner intel and R&D speed.",
               TechCategory::Robotics, 3, 120.0, 45000, "vdb_subnet_fortress",
               {MulMod(ModifierTarget::PillarEspionageOutput, 1.12),
                MulMod(ModifierTarget::PillarTechSpeed, 1.08)}),
      MakeTier(2, "vdb_blackwall_t2", "Blackwall Daemon",
               "Weaponized rogue-net daemons frying hostile chrome across contested blocks.",
               TechCategory::Robotics, 4, 260.0, 110000, "vdb_blackwall_daemon",
               {MulMod(ModifierTarget::PillarEspionageOutput, 1.16),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.10),
                MulMod(ModifierTarget::NodeLoyaltyResist, 1.10)}),
      MakeTier(3, "vdb_blackwall_t3", "Rogue AI Conduit",
               "Controlled Blackwall breach protocols granting unmatched cyberwar supremacy.",
               TechCategory::Robotics, 5, 450.0, 220000, "vdb_rogue_ai_conduit",
               {MulMod(ModifierTarget::PillarEspionageOutput, 1.24),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.16),
                MulMod(ModifierTarget::PillarTechSpeed, 1.14)})));

  // --- 4 Curated Player-Founded Org Tracks ---
  defs.tracks.push_back(MakeTrack(
      "player_apex_exo", "Apex Power-Armor Program", 0, true,
      MakeTier(1, "player_apex_exo_t1", "Custom Exo-Frame",
               "Bespoke powered combat frames engineered for V's personal vanguard.",
               TechCategory::Weapons, 3, 120.0, 45000, "player_exo_frame",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.10),
                MulMod(ModifierTarget::NodeStrength, 1.06)}),
      MakeTier(2, "player_apex_exo_t2", "Powered Vanguard",
               "Armored strike platoons equipped with modular heavy exosuits.",
               TechCategory::Weapons, 4, 260.0, 110000, "player_powered_vanguard",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.14),
                MulMod(ModifierTarget::NodeStrength, 1.12),
                MulMod(ModifierTarget::BlocManpowerRegen, 1.08)}),
      MakeTier(3, "player_apex_exo_t3", "Titan Exosuit",
               "Signature Night City super-heavy power armor rivaling Militech and Arasaka apex suits.",
               TechCategory::Weapons, 5, 450.0, 220000, "player_titan_exosuit",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.22),
                MulMod(ModifierTarget::NodeStrength, 1.15),
                AddMod(ModifierTarget::WarSupportThreshold, -6.0)})));

  defs.tracks.push_back(MakeTrack(
      "player_blackwall_ghost", "Ghost-Net & Cyberwar Suite", 0, true,
      MakeTier(1, "player_blackwall_ghost_t1", "Ghost Optics",
               "Encrypted optical-camo and stealth-net hardware for covert strike teams.",
               TechCategory::Cyberware, 3, 120.0, 45000, "player_ghost_optics",
               {MulMod(ModifierTarget::PillarEspionageOutput, 1.12),
                MulMod(ModifierTarget::PillarTechSpeed, 1.06)}),
      MakeTier(2, "player_blackwall_ghost_t2", "Blackwall Icebreaker",
               "Military-grade intrusion daemons shredding rival ICE and field cyberware.",
               TechCategory::Cyberware, 4, 260.0, 110000, "player_blackwall_icebreaker",
               {MulMod(ModifierTarget::PillarEspionageOutput, 1.15),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.10),
                MulMod(ModifierTarget::PillarTechSpeed, 1.08)}),
      MakeTier(3, "player_blackwall_ghost_t3", "Phantom Division",
               "Full-spectrum cyber-assassin corps invisible to every corporate sensor grid.",
               TechCategory::Cyberware, 5, 450.0, 220000, "player_phantom_division",
               {MulMod(ModifierTarget::PillarEspionageOutput, 1.22),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.16),
                MulMod(ModifierTarget::PillarTechSpeed, 1.12)})));

  defs.tracks.push_back(MakeTrack(
      "player_autonomous_grid", "Autonomous War-Grid", 0, true,
      MakeTier(1, "player_autonomous_grid_t1", "Drone Mesh",
               "Networked scout-and-strike drones trimming garrison upkeep and materiel drain.",
               TechCategory::Robotics, 3, 120.0, 45000, "player_drone_mesh",
               {MulMod(ModifierTarget::MaterielCostMul, 0.90),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.08)}),
      MakeTier(2, "player_autonomous_grid_t2", "Autonomous Minotaurs",
               "Hardened mech divisions integrated directly into V's supply network.",
               TechCategory::Robotics, 4, 260.0, 110000, "player_autonomous_minotaurs",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.14),
                MulMod(ModifierTarget::EconomyUpkeepMul, 0.90),
                MulMod(ModifierTarget::NodeStrength, 1.10)}),
      MakeTier(3, "player_autonomous_grid_t3", "Gunship Overwatch",
               "Heavy Octant gunships and combat androids dominating Night City airspace.",
               TechCategory::Robotics, 5, 450.0, 220000, "player_gunship_overwatch",
               {MulMod(ModifierTarget::PillarMilitaryStrength, 1.20),
                MulMod(ModifierTarget::EconomyUpkeepMul, 0.86),
                MulMod(ModifierTarget::MaterielCostMul, 0.86)})));

  defs.tracks.push_back(MakeTrack(
      "player_shadow_syndicate", "Night City Shadow Cartel", 0, true,
      MakeTier(1, "player_shadow_syndicate_t1", "Street Syndicate",
               "Integrated vice, clinics, and distribution fronts boosting cashflow and loyalty.",
               TechCategory::Drugs, 3, 120.0, 45000, "player_street_syndicate",
               {MulMod(ModifierTarget::PillarEconomyOutput, 1.10),
                MulMod(ModifierTarget::NodeLoyaltyResist, 1.08)}),
      MakeTier(2, "player_shadow_syndicate_t2", "City Hall Machine",
               "Backroom patronage and fixer networks bending Night City politics and culture.",
               TechCategory::Drugs, 4, 260.0, 110000, "player_city_hall_machine",
               {MulMod(ModifierTarget::PillarInfluenceOutput, 1.15),
                MulMod(ModifierTarget::PillarCultureOutput, 1.12),
                MulMod(ModifierTarget::PillarEconomyOutput, 1.10)}),
      MakeTier(3, "player_shadow_syndicate_t3", "Neon Hegemony",
               "Unrivaled underworld and civic empire backed by elite cartel chrome-guards.",
               TechCategory::Drugs, 5, 450.0, 220000, "player_neon_hegemony",
               {MulMod(ModifierTarget::PillarEconomyOutput, 1.18),
                MulMod(ModifierTarget::PillarInfluenceOutput, 1.18),
                MulMod(ModifierTarget::PillarMilitaryStrength, 1.14)})));

  return defs;
}

const SpecialTechTrackDef* FindSpecialTrackByCode(
    const SpecialTechDefs& defs,
    std::string_view track_code) {
  if (track_code.empty()) return nullptr;
  for (const auto& t : defs.tracks) {
    if (t.track_code == track_code) return &t;
  }
  return nullptr;
}

const SpecialTechTrackDef* FindSpecialTrackForFaction(
    const SpecialTechDefs& defs,
    int32_t faction_id) {
  if (faction_id <= 0 || faction_id == kSpecialTechScavFactionId) return nullptr;
  for (const auto& t : defs.tracks) {
    if (!t.player_selectable && t.owner_faction_id == faction_id) return &t;
  }
  return nullptr;
}

const SpecialTechTierDef* FindSpecialTier(
    const SpecialTechTrackDef& track,
    int32_t tier) {
  if (tier < 1 || tier > kMaxSpecialTechTier) return nullptr;
  return &track.tiers[static_cast<size_t>(tier - 1)];
}

std::vector<const SpecialTechTrackDef*> ListPlayerSelectableSpecialTracks(
    const SpecialTechDefs& defs) {
  std::vector<const SpecialTechTrackDef*> out;
  for (const auto& t : defs.tracks) {
    if (t.player_selectable) out.push_back(&t);
  }
  return out;
}

std::vector<ModifierEntry> CollectUnlockedSpecialModifiers(
    const SpecialTechDefs& defs,
    std::string_view track_code,
    int32_t unlocked_tier) {
  std::vector<ModifierEntry> out;
  if (unlocked_tier <= 0) return out;
  const auto* track = FindSpecialTrackByCode(defs, track_code);
  if (track == nullptr) return out;
  const int32_t capped = std::min(unlocked_tier, kMaxSpecialTechTier);
  for (int32_t ti = 1; ti <= capped; ++ti) {
    const auto* td = FindSpecialTier(*track, ti);
    if (td != nullptr) {
      out.insert(out.end(), td->modifiers.begin(), td->modifiers.end());
    }
  }
  return out;
}

bool HasUnlockedSpecialCapability(
    const SpecialTechDefs& defs,
    std::string_view track_code,
    int32_t unlocked_tier,
    std::string_view capability_tag) {
  if (unlocked_tier <= 0 || capability_tag.empty()) return false;
  const auto* track = FindSpecialTrackByCode(defs, track_code);
  if (track == nullptr) return false;
  const int32_t capped = std::min(unlocked_tier, kMaxSpecialTechTier);
  for (int32_t ti = 1; ti <= capped; ++ti) {
    const auto* td = FindSpecialTier(*track, ti);
    if (td != nullptr && td->capability_tag == capability_tag) {
      return true;
    }
  }
  return false;
}

std::vector<std::string> CollectUnlockedSpecialCapabilities(
    const SpecialTechDefs& defs,
    std::string_view track_code,
    int32_t unlocked_tier) {
  std::vector<std::string> out;
  if (unlocked_tier <= 0) return out;
  const auto* track = FindSpecialTrackByCode(defs, track_code);
  if (track == nullptr) return out;
  const int32_t capped = std::min(unlocked_tier, kMaxSpecialTechTier);
  for (int32_t ti = 1; ti <= capped; ++ti) {
    const auto* td = FindSpecialTier(*track, ti);
    if (td != nullptr && !td->capability_tag.empty()) {
      out.push_back(td->capability_tag);
    }
  }
  return out;
}

} // namespace neon::sim
