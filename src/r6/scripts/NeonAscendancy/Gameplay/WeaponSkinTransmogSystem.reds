module NeonAscendancy.Gameplay

public func NeonAscendancy_WeaponSkinFee() -> Int32 {
  return 1500;
}

private func WeaponSkinFamily(weapon: ItemID) -> CName {
  if ItemID.IsValid(weapon) {
    let record = TweakDBInterface.GetWeaponItemRecord(ItemID.GetTDBID(weapon));
    if IsDefined(record) {
      return record.AppearanceResourceName();
    }
  }
  return n"";
}

public func NeonAscendancy_WeaponSkinOptions(weapon: ItemID) -> array<CName> {
  // An empty name stands for the weapon's original factory finish.
  let appearances: array<CName> = [n""];
  for appearance in WeaponFamilyAppearances(WeaponSkinFamily(weapon)) {
    ArrayPush(appearances, appearance);
  }
  return appearances;
}

public func NeonAscendancy_WeaponSkinName(weapon: ItemID, appearance: CName) -> String {
  if appearance == n"" {
    return "Original finish";
  }
  let name = NamedWeaponFinish(WeaponSkinFamily(weapon), appearance);
  if StrLen(name) > 0 {
    return name;
  }
  let raw = NameToString(appearance);
  return StrFrontToUpper(StrReplaceAll(raw, "_", " "));
}

private struct NeonAscendancy_WeaponSkinChoice {
  let key: Uint64;
  let appearance: CName;
}

public class NeonAscendancy_WeaponSkinSystem extends ScriptableSystem {
  private persistent let m_schemaVersion: Int32;
  private persistent let m_skins: array<NeonAscendancy_WeaponSkinChoice>;

  private const func SchemaVersion() -> Int32 {
    return 1;
  }

  public func OnAttach() -> Void {
    this.InitializeSchema();
  }

  public func OnRestored(saveVersion: Int32, gameVersion: Int32) -> Void {
    this.InitializeSchema();
    this.RestoreOwnedSkins(GetPlayer(this.GetGameInstance()));
  }

  private func InitializeSchema() -> Void {
    if this.m_schemaVersion == 0 {
      this.m_schemaVersion = this.SchemaVersion();
    }
  }

  private const func FindSkin(key: Uint64) -> Int32 {
    let i = 0;
    for skin in this.m_skins {
      if skin.key == key {
        return i;
      }
      i += 1;
    }
    return -1;
  }

  public const func GetSkin(weapon: ItemID) -> CName {
    if this.m_schemaVersion == this.SchemaVersion() && ItemID.IsValid(weapon) {
      let i = this.FindSkin(ItemID.GetCombinedHash(weapon));
      if i >= 0 {
        return this.m_skins[i].appearance;
      }
    }
    return n"";
  }

  public func ApplySkin(player: wref<PlayerPuppet>, weapon: ItemID, appearance: CName) -> String {
    if this.m_schemaVersion
      != this.SchemaVersion()
      || !IsDefined(player)
      || !ItemID.IsValid(weapon)
      || ItemID.IsQuery(weapon) {
      return "This weapon finish is unavailable.";
    }
    let ts = GameInstance.GetTransactionSystem(player.GetGame());
    let skins = NeonAscendancy_WeaponSkinOptions(weapon);
    if !IsDefined(ts)
      || !ts.HasItem(player, weapon)
      || !ArrayContains(skins, appearance) {
      return "This weapon finish is unavailable.";
    }
    if this.GetSkin(weapon) == appearance {
      return "This finish is already applied.";
    }
    let fee = NeonAscendancy_WeaponSkinFee();
    let money = MarketSystem.Money();
    if ts.GetItemQuantity(player, money)
      < fee
      || !ts.RemoveItem(player, money, fee) {
      return "Not enough eddies.";
    }

    let key = ItemID.GetCombinedHash(weapon);
    let index = this.FindSkin(key);
    if appearance == n"" {
      if index >= 0 {
        ArrayErase(this.m_skins, index);
      }
      ts.ResetItemAppearance(player, weapon);
    } else {
      let choice = NeonAscendancy_WeaponSkinChoice(key, appearance);
      if index >= 0 {
        this.m_skins[index] = choice;
      } else {
        ArrayPush(this.m_skins, choice);
      }
      ts.ChangeItemAppearanceByName(player, weapon, appearance);
    }
    return "Finish applied.";
  }

  public const func Reapply(player: wref<PlayerPuppet>, weapon: ItemID) -> Void {
    let appearance = this.GetSkin(weapon);
    if appearance == n"" || !IsDefined(player) {
      return;
    }
    let valid = WeaponFamilyAppearances(WeaponSkinFamily(weapon));
    let ts = GameInstance.GetTransactionSystem(player.GetGame());
    if ArrayContains(valid, appearance)
      && ts.GetItemAppearance(player, weapon) != appearance {
      ts.ChangeItemAppearanceByName(player, weapon, appearance);
    }
  }

  private func OnPlayerAttach(request: ref<PlayerAttachRequest>) -> Void {
    this.RestoreOwnedSkins(request.owner as PlayerPuppet);
  }

  private func RestoreOwnedSkins(player: wref<PlayerPuppet>) -> Void {
    if !IsDefined(player)
      || ArraySize(this.m_skins) == 0
      || this.m_schemaVersion != this.SchemaVersion() {
      return;
    }
    let items: array<wref<gameItemData>>;
    GameInstance
      .GetTransactionSystem(player.GetGame())
      .GetItemList(player, items);
    for item in items {
      if IsDefined(item) && item.HasTag(n"Weapon") {
        this.Reapply(player, item.GetID());
      }
    }
  }
}

public func NeonAscendancy_WeaponSkins(game: GameInstance) -> wref<NeonAscendancy_WeaponSkinSystem> {
  return GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.Gameplay.NeonAscendancy_WeaponSkinSystem") as NeonAscendancy_WeaponSkinSystem;
}

@wrapMethod(PlayerPuppet)
protected cb func OnItemAddedToSlot(evt: ref<ItemAddedToSlot>) -> Bool {
  let handled = wrappedMethod(evt);
  if evt.GetSlotID()
    == t"AttachmentSlots.WeaponRight"
    || evt.GetSlotID() == t"AttachmentSlots.WeaponLeft" {
    let system = NeonAscendancy_WeaponSkins(this.GetGame());
    if IsDefined(system) {
      system.Reapply(this, evt.GetItemID());
    }
  }
  return handled;
}

// Weapon factory appearance names from the base and expansion appearance tables
// and their corresponding .app resources. Weapon record appearanceName is
// typically None. AppearanceResourceName selects that weapon’s factory asset.
private func WeaponFamilyAppearances(family: CName) -> array<CName> {
  switch family {
    case n"Preset_Achilles_Default":
      return [
        n"default",
        n"nash",
        n"military2",
        n"neon1",
        n"pimp2",
        n"military1",
        n"neon2",
        n"pimp1",
        n"nusa1",
        n"nusa2",
        n"xmod2"
      ];
    case n"Preset_Ajax_Default":
      return [
        n"default",
        n"molon",
        n"training",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"krausser",
        n"sts_ep1_17",
        n"amazon"
      ];
    case n"Preset_Ashura_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"ep1"
      ];
    case n"Preset_Authority_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"old",
        n"military3",
        n"neon1",
        n"neon2",
        n"neon3",
        n"neon4",
        n"krauser"
      ];
    case n"Preset_Base_Copperhead":
      return [
        n"default",
        n"military1",
        n"clean",
        n"genesis",
        n"military2",
        n"military3",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"krausser"
      ];
    case n"Preset_Base_Lexington":
      return [
        n"default",
        n"wilson",
        n"toygun",
        n"training",
        n"military1",
        n"military2",
        n"military3",
        n"military4",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"krausser",
        n"rook",
        n"dying_night",
        n"jurij"
      ];
    case n"Preset_Base_Masamune":
      return [
        n"default",
        n"afterlife",
        n"pimp_01",
        n"neon_01",
        n"nowaki_default",
        n"trauma",
        n"military1",
        n"military2",
        n"pimp_02",
        n"neon_02",
        n"nowaki_2077",
        n"default_flashlight",
        n"default_flashlight_shadow"
      ];
    case n"Preset_Base_Slaughtomatic":
      return [n"default", n"neon1", n"neon2", n"neon3", n"neon4", n"neon5", n"neon6"];
    case n"Preset_Baseball_Bat_Default":
      return [
        n"basic_default",
        n"perfored_default",
        n"basic_lizzies",
        n"basic_6thstreet",
        n"basic_carbon",
        n"basic_gold",
        n"basic_pink",
        n"basic_red",
        n"basic_yellow",
        n"basic_tyger_claws",
        n"basic_aldecaldos",
        n"basic_wraiths",
        n"basic_gold2",
        n"perfored_carbon",
        n"perfored_gold",
        n"perfored_pink",
        n"perfored_red",
        n"perfored_valentinos",
        n"perfored_6thstreet",
        n"lina_malina",
        n"legendary"
      ];
    case n"Preset_Baton_Alpha":
      return [n"alpha", n"beta", n"gamma", n"alpha_murphy"];
    case n"Preset_Burya_Default":
      return [
        n"default",
        n"comrade",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"soviet",
        n"king"
      ];
    case n"Preset_Carnage_Default":
      return [
        n"default",
        n"mox",
        n"neon1",
        n"military1",
        n"military2",
        n"neon2",
        n"neon3",
        n"pimp1",
        n"pimp2",
        n"edgerunner"
      ];
    case n"Preset_Chainsword_Default":
      return [n"default", n"neon1", n"neon2", n"neon3", n"neon4"];
    case n"Preset_Chao_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"vdbsmart"
      ];
    case n"Preset_Combat_Knife_Default":
      return [
        n"default",
        n"pimp1",
        n"pimp2",
        n"military1",
        n"military2",
        n"neon2",
        n"neon1"
      ];
    case n"Preset_Crowbar_Default":
      return [n"default", n"bunker"];
    case n"Preset_Crusher_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"krausser",
        n"amazon"
      ];
    case n"Preset_Defender_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"kurt"
      ];
    case n"Preset_Dian_Default":
      return [
        n"default",
        n"trauma",
        n"yinglong",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2"
      ];
    case n"Preset_Dildo_Stout":
      return [n"default", n"second"];
    case n"Preset_Fanged_Axe_Default":
      return [n"default", n"neon1", n"neon2", n"xmod2"];
    case n"Preset_Grad_Default":
      return [
        n"default",
        n"panam",
        n"buck",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"scav",
        n"soviet"
      ];
    case n"Preset_Grit_Default":
      return [
        n"default",
        n"military2",
        n"neon1",
        n"neon2",
        n"neon3",
        n"neon4",
        n"neon5",
        n"neon6",
        n"neon7",
        n"neon8",
        n"amazon"
      ];
    case n"Preset_Guillotine_Default":
      return [
        n"default",
        n"legendary",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"neon3",
        n"neon4",
        n"pimp1",
        n"pimp2"
      ];
    case n"Preset_HMG_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"pimp1",
        n"pimp2",
        n"neon1",
        n"neon2"
      ];
    case n"Preset_Hammer_Default":
      return [n"default", n"boss"];
    case n"Preset_Igla_Default":
      return [
        n"default",
        n"sovereign",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2"
      ];
    case n"Preset_Kappa_Default":
      return [
        n"default",
        n"military1",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"legendary1",
        n"legendary2",
        n"renegate"
      ];
    case n"Preset_Katana_Default":
      return [
        n"04_default",
        n"02_default",
        n"01_default",
        n"03_default",
        n"01_military1",
        n"01_military2",
        n"01_neon1",
        n"01_neon2",
        n"01_pimp1",
        n"02_military1",
        n"02_military2",
        n"02_neon1",
        n"02_neon2",
        n"02_pimp1",
        n"02_takemura",
        n"03_military1",
        n"03_military2",
        n"03_neon1",
        n"03_pimp1",
        n"03_pimp2",
        n"03_thecocktailstick1",
        n"03_tyger1",
        n"03_tyger2",
        n"03_training",
        n"Witcher_Katana",
        n"wakako_katana",
        n"01_thermal_blade",
        n"Witcher_sword_redplay",
        n"Witcher_Sigil"
      ];
    case n"Preset_Kenshin_Default":
      return [
        n"default",
        n"frank",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"maelstrom",
        n"spy"
      ];
    case n"Preset_Knife_Default":
      return [n"military", n"military2", n"scorpion", n"tw3"];
    case n"Preset_Knuckles_Default":
      return [n"default", n"pimp", n"military", n"Gold"];
    case n"Preset_Kolac_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"military3",
        n"military4",
        n"neon1",
        n"neon2",
        n"neon3",
        n"pimp1",
        n"pimp2",
        n"legendary"
      ];
    case n"Preset_Kukri_Default":
      return [n"default", n"voodoo"];
    case n"Preset_Kyubi_Default":
      return [
        n"default",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"military1",
        n"military2",
        n"legendary",
        n"krausser",
        n"nusa",
        n"amazon"
      ];
    case n"Preset_Liberty_Rogue":
      return [
        n"default",
        n"yorinobu",
        n"dex",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"padre",
        n"rogue"
      ];
    case n"Preset_MA70_Default":
      return [n"default", n"neon1", n"neon2", n"xmod2"];
    case n"Preset_Machete_Borg_Default":
      return [
        n"default",
        n"neon1",
        n"neon2",
        n"military1",
        n"military2",
        n"pimp1",
        n"pimp2"
      ];
    case n"Preset_Machete_Default":
      return [
        n"default",
        n"valentinos",
        n"maelstrom",
        n"axe_default",
        n"axe_neon1",
        n"axe_neon2"
      ];
    case n"Preset_Metel_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"kurt",
        n"soviet"
      ];
    case n"Preset_Nekomata_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"breakthrough",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"krausser",
        n"reed",
        n"holo",
        n"amazon"
      ];
    case n"Preset_Nova_Default":
      return [
        n"default",
        n"doomdoom",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"russian_hitman"
      ];
    case n"Preset_Nue_Default":
      return [
        n"default",
        n"fingers",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"tamayura_default",
        n"tamayura_2077"
      ];
    case n"Preset_Omaha_Default":
      return [
        n"default",
        n"maelstrom",
        n"mox",
        n"military1",
        n"military2",
        n"neon1",
        n"pimp1",
        n"pimp2",
        n"neon2",
        n"krausser",
        n"jurij"
      ];
    case n"Preset_Overture_Default":
      return [
        n"default",
        n"river",
        n"cassidy",
        n"kerry",
        n"military1",
        n"pimp1",
        n"neon1",
        n"military2",
        n"neon2",
        n"pimp2",
        n"rosco"
      ];
    case n"Preset_Palica_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2"
      ];
    case n"Preset_Pozhar_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"pimp1",
        n"pimp2",
        n"neon1",
        n"neon2",
        n"legendary",
        n"legendary_painted",
        n"soviet"
      ];
    case n"Preset_Pulsar_Default":
      return [
        n"default",
        n"buzzsaw",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2"
      ];
    case n"Preset_Punk_Knife_Default":
      return [
        n"default",
        n"neon1",
        n"military1",
        n"military2",
        n"neon2",
        n"pimp1",
        n"pimp2"
      ];
    case n"Preset_Quasar_Default":
      return [
        n"default",
        n"neon1",
        n"neon2",
        n"military1",
        n"military2",
        n"pimp1",
        n"pimp2",
        n"gris_gris"
      ];
    case n"Preset_Saratoga_Default":
      return [
        n"default",
        n"raffenshiv",
        n"maelstrom",
        n"shigure_default",
        n"training",
        n"military1",
        n"military2",
        n"pimp1",
        n"pimp2",
        n"neon1",
        n"neon2",
        n"shigure_2077",
        n"krausser"
      ];
    case n"Preset_Satara_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"brick"
      ];
    case n"Preset_Senkoh_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"legendary"
      ];
    case n"Preset_Shingen_Default":
      return [
        n"default",
        n"prototype",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2"
      ];
    case n"Preset_Sidewinder_Default":
      return [
        n"default",
        n"divided_ws",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2"
      ];
    case n"Preset_Sor22_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"nusa1",
        n"nusa2"
      ];
    case n"Preset_Tactician_Default":
      return [
        n"default",
        n"headsman",
        n"2_default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"dinovic",
        n"krausser"
      ];
    case n"Preset_Tanto_Default":
      return [n"default", n"saburo"];
    case n"Preset_Testera_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"fratricide"
      ];
    case n"Preset_Ticon_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"reed",
        n"redplay_gwent"
      ];
    case n"Preset_Tomahawk_Default":
      return [n"default", n"voodoo_boys"];
    case n"Preset_Umbra_Default":
      return [
        n"default",
        n"neon1",
        n"neon2",
        n"military1",
        n"military2",
        n"pimp1",
        n"pimp2",
        n"legendary",
        n"paco"
      ];
    case n"Preset_V_Unity":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"angelica",
        n"majesty"
      ];
    case n"Preset_Warden_Default":
      return [
        n"default",
        n"military1",
        n"neon1",
        n"pimp1",
        n"military2",
        n"neon2",
        n"pimp2",
        n"krausser",
        n"boris",
        n"holo",
        n"amazon"
      ];
    case n"Preset_Yukimura_Default":
      return [
        n"default",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2",
        n"skippy",
        n"kiji"
      ];
    case n"Preset_Zhuo_Default":
      return [
        n"default",
        n"star_cannon",
        n"military1",
        n"military2",
        n"neon1",
        n"neon2",
        n"pimp1",
        n"pimp2"
      ];
  }
  return [];
}

private func NamedWeaponFinish(family: CName, appearance: CName) -> String {
  switch family {
    case n"Preset_Katana_Default":
      switch appearance {
        case n"04_default":
          return "Satori";
        case n"02_default":
          return "Arasaka 2020";
        case n"03_default":
          return "Default";
        case n"02_takemura":
          return "Jinchu-Maru";
        case n"03_thecocktailstick1":
          return "Cocktail Stick";
        case n"03_tyger1":
          return "Scalpel";
        case n"03_tyger2":
          return "Tsumetogi";
        case n"Witcher_Katana":
          return "Black Unicorn";
        case n"wakako_katana":
          return "Byakko";
        case n"01_thermal_blade":
          return "Errata";
      }
      break;
    case n"Preset_Overture_Default":
      switch appearance {
        case n"river":
          return "Crash";
        case n"cassidy":
          return "Amnesty";
        case n"kerry":
          return "Archangel";
        case n"rosco":
          return "Rosco";
      }
      break;
    case n"Preset_Base_Lexington":
      switch appearance {
        case n"wilson":
          return "Shooting Competition";
        case n"rook":
          return "Rook";
        case n"dying_night":
          return "Dying Night";
      }
      break;
    case n"Preset_Tactician_Default":
      switch appearance {
        case n"headsman":
          return "The Headsman";
        case n"dinovic":
          return "Bloody Maria";
      }
      break;
    case n"Preset_Grad_Default":
      switch appearance {
        case n"panam":
          return "Overwatch";
      }
      break;
    case n"Preset_Achilles_Default":
      switch appearance {
        case n"nash":
          return "Widow Maker";
      }
      break;
    case n"Preset_Sidewinder_Default":
      switch appearance {
        case n"divided_ws":
          return "Divided We Stand";
      }
      break;
    case n"Preset_Omaha_Default":
      switch appearance {
        case n"mox":
          return "Lizzie";
      }
      break;
    case n"Preset_Kappa_Default":
      switch appearance {
        case n"renegate":
          return "Ogou";
      }
      break;
    case n"Preset_Saratoga_Default":
      switch appearance {
        case n"raffenshiv":
          return "Problem Solver";
        case n"maelstrom":
          return "Fenrir";
      }
      break;
    case n"Preset_Burya_Default":
      switch appearance {
        case n"comrade":
          return "Comrade\u{2019}s Hammer";
      }
      break;
    case n"Preset_Ajax_Default":
      switch appearance {
        case n"molon":
          return "Moron Labe";
      }
      break;
    case n"Preset_Yukimura_Default":
      switch appearance {
        case n"kiji":
          return "Genjiroh";
      }
      break;
    case n"Preset_Baseball_Bat_Default":
      switch appearance {
        case n"basic_gold":
          return "Gold-Plated Baseball Bat";
        case n"lina_malina":
          return "Baby Boomer";
      }
      break;
  }
  return "";
}

