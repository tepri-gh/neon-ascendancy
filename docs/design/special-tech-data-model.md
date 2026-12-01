# Special Tech Tree Data Model (C6 — Faction-Exclusive Signature Unlocks)

Status: **agreed design spec** (owner, 2026-12-01). Implements [`lead-decisions.md`](lead-decisions.md) **C6** alongside the 5 standard tech categories (`weapons`, `cyberware`, `vehicles`, `drugs`, `robotics`).

---

## 1. Locked Rules

1. **3-tier linear signature track per faction:** Every real territory-holding faction (all 16 factions from [`gameplay-systems.md`](gameplay-systems.md) §1) has its own exclusive 3-tier special tech track:
   - **Tier 1 (Prototype):** Requires core tech **Tier 3** in its prerequisite category + up-front R&D funding (`45,000 E$`) + `120` daily Research.
   - **Tier 2 (Fielded Doctrine):** Requires core tech **Tier 4** + `110,000 E$` + `260` Research.
   - **Tier 3 (Apex Capstone):** Requires core tech **Tier 5** + `220,000 E$` + `450` Research.
2. **Always starts unresearched (Tier 0):** Every faction begins at `special_tech_tier = 0` on day 0.
3. **Player-founded organizations (Corp or Gang):** Choose **1 curated player-org special track** at founding (`player_apex_exo`, `player_blackwall_ghost`, `player_autonomous_grid`, or `player_shadow_syndicate`). Once chosen, the track is locked for that org.
4. **Strict faction exclusivity — no tech stealing:** Espionage `StealResearch` operates strictly on the 5 standard tech categories (`weapons`..`robotics`) and **never** steals, copies, or unlocks another faction's special tech.
5. **Scavs have no special tech tree:** Matching Scavs' unaligned swarm rules (no legal title, no stock ticker), faction `7` (`scavengers`) has no special track.
6. **Shared Research focus slot:** Researching special tech uses the faction's existing daily `Research` pool when `research_focus_special = true`, once prerequisites are met and the next tier's up-front Eddies funding has been committed (`FundNextSpecialTechTier`).
7. **Dual effect payload:** Each unlocked tier grants:
   - **Canonical simulation modifiers** (`ModifierEntry` in `native/lib/sim/modifiers.{hpp,cpp}`), automatically merged into Economy, Politics, Military, Territory, and Espionage contexts inside `WorldSimEngine`.
   - **A declarative `capability_tag`** (e.g. `militech_centaur_power_armor`, `arasaka_cyber_ninja_corps`, `ncpd_maxtac_mantis_unit`, `vdb_blackwall_daemon`) queryable via `HasSpecialCapability(faction_id, tag)` / `NcSpecialTechHasCapability(...)` so the garrison runtime can later spawn iconic special units cleanly per `L27.4`.

---

## 2. Faction & Player-Org Tracks (`data/economy/special_tech.json`)

| Faction / Track | ID | Prereq Cat | Tier 1 (Prototype) | Tier 2 (Fielded) | Tier 3 (Apex Capstone) |
| --- | --- | --- | --- | --- | --- |
| **Arasaka** | 20 | `cyberware` | Optical Camo Rig (`arasaka_optical_camo`) | Cyber-Ninja Corps (`arasaka_cyber_ninja_corps`) | Oni Exoskeleton (`arasaka_oni_exoskeleton`) |
| **Militech** | 21 | `weapons` | Exo-Harness (`militech_exo_harness`) | Centaur Power Armor (`militech_centaur_power_armor`) | Basilisk Vanguard (`militech_basilisk_vanguard`) |
| **Kang Tao** | 22 | `robotics` | Smart-Link Uplink (`kangtao_smart_uplink`) | Hunter-Killer Swarm (`kangtao_hunter_swarm`) | Autonomous Aegis (`kangtao_autonomous_aegis`) |
| **Biotechnica** | 23 | `drugs` | Combat Bioware (`biotechnica_combat_bioware`) | CHOOH2 Bio-Farms (`biotechnica_chooh2_biofarms`) | Apex Regen Troopers (`biotechnica_apex_regen_soldiers`) |
| **Petrochem** | 43 | `vehicles` | Armored Tankers (`petrochem_armored_tankers`) | Thermobaric Ordnance (`petrochem_thermobaric_ordnance`) | Fuel Monopoly Grid (`petrochem_fuel_monopoly`) |
| **Barghest** | 10 | `weapons` | Airdrop Rigging (`barghest_airdrop_rigging`) | Heavy Ballistic Rig (`barghest_heavy_ballistic_rig`) | Chimera Doctrine (`barghest_chimera_doctrine`) |
| **6th Street** | 4 | `weapons` | Militia Drills (`sixth_street_militia_drills`) | Fortified Blocks (`sixth_street_fortified_blocks`) | Veteran Exo-Cadre (`sixth_street_veteran_exo_cadre`) |
| **NCPD / MaxTac** | 50 | `cyberware` | NetWatch Dispatch (`ncpd_netwatch_dispatch`) | MaxTac Mantis Unit (`ncpd_maxtac_mantis_unit`) | MaxTac AV Response (`ncpd_maxtac_av_response`) |
| **Tyger Claws** | 2 | `cyberware` | Smart-Link Jammer (`tyger_smartlink_jammer`) | Blade Sandevistan (`tyger_blade_sandevistan`) | Yakuza Chrome Elite (`tyger_yakuza_chrome_elite`) |
| **Valentinos** | 3 | `drugs` | Barrio Festivals (`valentinos_barrio_festivals`) | Santa Muerte Guard (`valentinos_santa_muerte_guard`) | Golden Legion (`valentinos_golden_legion`) |
| **Aldecaldos** | 9 | `vehicles` | Smuggler Rig (`aldecaldos_smuggler_rig`) | Panzer Retrofit (`aldecaldos_panzer_retrofit`) | Mobile Fortress (`aldecaldos_mobile_fortress`) |
| **Wraiths** | 8 | `vehicles` | Sandstorm Raiders (`wraiths_sandstorm_raiders`) | Scavenged Power Frame (`wraiths_scavenged_power_frame`) | Desert Terror Pack (`wraiths_desert_terror_pack`) |
| **Animals** | 6 | `drugs` | Refined Juice (`animals_refined_juice`) | Hydraulic Frame (`animals_hydraulic_frame`) | Alpha Juggernaut (`animals_alpha_juggernaut`) |
| **The Mox** | 11 | `cyberware` | BD Propaganda Net (`mox_bd_propaganda_net`) | Guardian Enforcers (`mox_guardian_enforcers`) | Civic Coalition Shield (`mox_civic_coalition_shield`) |
| **Maelstrom** | 1 | `cyberware` | Optic Overclock (`maelstrom_optic_overclock`) | Borg Exosuit (`maelstrom_borg_exosuit`) | Chrome Singularity (`maelstrom_chrome_singularity`) |
| **Voodoo Boys** | 5 | `robotics` | Subnet Fortress (`vdb_subnet_fortress`) | Blackwall Daemon (`vdb_blackwall_daemon`) | Rogue AI Conduit (`vdb_rogue_ai_conduit`) |
| **Player: Apex Exo** | *player* | `weapons` | Custom Exo-Frame (`player_exo_frame`) | Powered Vanguard (`player_powered_vanguard`) | Titan Exosuit (`player_titan_exosuit`) |
| **Player: Blackwall Ghost** | *player* | `cyberware` | Ghost Optics (`player_ghost_optics`) | Blackwall Icebreaker (`player_blackwall_icebreaker`) | Phantom Division (`player_phantom_division`) |
| **Player: Autonomous Grid** | *player* | `robotics` | Drone Mesh (`player_drone_mesh`) | Autonomous Minotaurs (`player_autonomous_minotaurs`) | Gunship Overwatch (`player_gunship_overwatch`) |
| **Player: Shadow Cartel** | *player* | `drugs` | Street Syndicate (`player_street_syndicate`) | City Hall Machine (`player_city_hall_machine`) | Neon Hegemony (`player_neon_hegemony`) |

---

## 3. Storage & Persistence

- **Static definitions (`world.db`):** New additive tables `special_tech_tracks` and `special_tech_tiers` compiled deterministically by `tools/build-world-db.py` from `data/economy/special_tech.json` (20 tracks, 60 tiers).
- **Playthrough persistence (`world_sim_codec` v2):** `kWorldSimPayloadFormatVersion` bumps `1 -> 2` with full backward compatibility when decoding v1 checkpoints (v1 saves cleanly default to `special_tech_tier = 0`, `special_funded_tier = 0`, `special_research_progress = 0.0`, `research_focus_special = false`, and resolve `special_track_code` from `owner_faction_id`).
