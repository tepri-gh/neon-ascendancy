-- Dev-only CET probe: teleport to a flat open Badlands test pad (North Oil Fields)
-- and spawn one member of each of the 18 Neon Ascendancy factions in two neat rows
-- facing V so you can walk down the lineup and inspect appearances, weapons, and
-- Kiroshi scanner affiliation readouts.
--
-- Requires src/r6/tweaks/NeonAscendancy/GarrisonTemplates.yaml in r6/tweaks/NeonAscendancy/.
-- Console usage:
--   GetMod("NeonAscendancyFactionLineup"):GoAndSpawn()
--   GetMod("NeonAscendancyFactionLineup"):Teleport()
--   GetMod("NeonAscendancyFactionLineup"):SpawnLineup()
--   GetMod("NeonAscendancyFactionLineup"):Clear()

local FactionLineup = {}

-- Verified tabletop-flat paved yard in North Sunrise Oil Fields (0.09 m Z variance
-- across 80 m; nearest hostile site 750 m away, nearest spawn point 800 m away).
local TEST_PAD = { x = -2200.85, y = 3655.0, z = 7.11, yaw = 0.0 }

local FACTIONS = {
  { label = "Tyger Claws",  pascal = "TygerClaws"  },
  { label = "Valentinos",   pascal = "Valentinos"  },
  { label = "Maelstrom",    pascal = "Maelstrom"   },
  { label = "6th Street",   pascal = "SixthStreet" },
  { label = "Voodoo Boys",  pascal = "VoodooBoys"  },
  { label = "Animals",      pascal = "Animals"     },
  { label = "Scavengers",   pascal = "Scavengers"  },
  { label = "Wraiths",      pascal = "Wraiths"     },
  { label = "Aldecaldos",   pascal = "Aldecaldos"  },
  { label = "Barghest",     pascal = "Barghest"    },
  { label = "The Mox",      pascal = "TheMox"      },
  { label = "Arasaka",      pascal = "Arasaka"     },
  { label = "Militech",     pascal = "Militech"    },
  { label = "Kang Tao",     pascal = "KangTao"     },
  { label = "Biotechnica",  pascal = "Biotechnica" },
  { label = "Petrochem",    pascal = "Petrochem"   },
  { label = "NCPD",         pascal = "NCPD"        },
  { label = "Afterlife",    pascal = "Afterlife"   },
}

local UNIT_ROLES = {
  "GuardRanged",
  "GuardMelee",
  "Heavy",
  "Sniper",
  "Netrunner",
  "Elite",
}

local GEAR_BRACKETS = { "Low", "Mid", "High" }
local BOSS_ARCHETYPES = { "Enforcer", "Netrunner", "Vanguard" }
local BOSS_TIERS = { "Elite", "Boss" }

local state = {
  visible = false,
  spawnBoss = false,
  roleIdx = 1,          -- 1..6 (Lua 1-based)
  bracketIdx = 2,       -- 1=Low, 2=Mid, 3=High
  bossArchIdx = 3,      -- 1=Enforcer, 2=Netrunner, 3=Vanguard
  bossTierIdx = 2,      -- 1=Elite, 2=Boss
  pendingSpawn = false,
  pendingDelay = 0.0,
  spawned = {},         -- array of { id=EntityID, label=str, record=str, pacified=bool, row=int, col=int }
  status = "Ready. Open CET overlay and click 'Teleport & Spawn All 18'.",
  missingRecords = {},
}

local function currentRecordName(pascal)
  if state.spawnBoss then
    return string.format(
      "Character.NA_Boss_%s_%s_%s",
      pascal,
      BOSS_ARCHETYPES[state.bossArchIdx],
      BOSS_TIERS[state.bossTierIdx]
    )
  end
  return string.format(
    "Character.NA_%s_%s_%s",
    pascal,
    UNIT_ROLES[state.roleIdx],
    GEAR_BRACKETS[state.bracketIdx]
  )
end

local function makeFacingTransform(x, y, z, targetX, targetY)
  local xform = WorldTransform.new()
  WorldTransform.SetPosition(xform, Vector4.new(x, y, z, 1.0))
  local dx = targetX - x
  local dy = targetY - y
  local len = math.sqrt(dx * dx + dy * dy)
  if len > 0.001 then
    WorldTransform.SetOrientationFromDir(xform, Vector4.new(dx / len, dy / len, 0.0, 0.0))
  end
  return xform
end

local function pacifyPuppet(ent, player)
  local ok = pcall(function()
    local att = ent:GetAttitudeAgent()
    if att then
      -- Shared neutral/friendly group prevents cross-faction firefights while
      -- preserving the TweakDB Affiliation record shown on the Kiroshi scanner.
      att:SetAttitudeGroup(CName.new("friendly"))
      if player then
        local pAtt = player:GetAttitudeAgent()
        if pAtt then
          att:SetAttitudeTowards(pAtt, EAIAttitude.AIA_Neutral)
        end
      end
    end
    local ai = ent:GetAIControllerComponent()
    if ai then
      local cmd = AIHoldPositionCommand.new()
      cmd.duration = 3600.0
      ai:SendCommand(cmd)
    end
  end)
  return ok
end

function FactionLineup:Clear()
  local removed = 0
  for _, entry in ipairs(state.spawned) do
    local ent = Game.FindEntityByID(entry.id)
    if ent then
      pcall(function() exEntitySpawner.Despawn(ent) end)
      removed = removed + 1
    end
  end
  state.spawned = {}
  state.missingRecords = {}
  state.pendingSpawn = false
  state.status = string.format("Cleared lineup (%d despawned).", removed)
end

function FactionLineup:Teleport()
  local player = Game.GetPlayer()
  if not player then
    state.status = "Player not available (load a save first)."
    return false
  end
  Game.GetTeleportationFacility():Teleport(
    player,
    Vector4.new(TEST_PAD.x, TEST_PAD.y, TEST_PAD.z + 0.5, 1.0),
    EulerAngles.new(0.0, 0.0, TEST_PAD.yaw)
  )
  state.status = string.format(
    "Teleported to North Oil Fields pad (%.1f, %.1f, %.1f).",
    TEST_PAD.x, TEST_PAD.y, TEST_PAD.z
  )
  return true
end

function FactionLineup:SpawnLineup()
  local player = Game.GetPlayer()
  if not player then
    state.status = "Player not available (load a save first)."
    return
  end

  self:Clear()

  local pPos = player:GetWorldPosition()
  local fwd = player:GetWorldForward()
  local fLen = math.sqrt(fwd.x * fwd.x + fwd.y * fwd.y)
  local fx, fy = 0.0, 1.0
  if fLen > 0.001 then
    fx, fy = fwd.x / fLen, fwd.y / fLen
  end
  -- Right vector in XY plane (RH Z-up: right = (fy, -fx)).
  local rx, ry = fy, -fx

  local perRow = 9
  local spacing = 2.8
  local rowDepths = { 8.0, 13.0 }
  local spawnedCount = 0

  for i, fac in ipairs(FACTIONS) do
    local recName = currentRecordName(fac.pascal)
    local row = (i <= perRow) and 1 or 2
    local col = (row == 1) and i or (i - perRow)
    local lateral = (col - ((perRow + 1) * 0.5)) * spacing
    local depth = rowDepths[row]

    local sx = pPos.x + fx * depth + rx * lateral
    local sy = pPos.y + fy * depth + ry * lateral
    local sz = pPos.z + 0.25

    local tdbRec = TweakDB:GetRecord(recName)
    if not tdbRec then
      table.insert(state.missingRecords, recName)
    else
      local xform = makeFacingTransform(sx, sy, sz, pPos.x, pPos.y)
      local ok, entId = pcall(function()
        return exEntitySpawner.SpawnRecord(recName, xform)
      end)
      if ok and entId then
        table.insert(state.spawned, {
          id = entId,
          label = fac.label,
          record = recName,
          pacified = false,
          row = row,
          col = col,
        })
        spawnedCount = spawnedCount + 1
      else
        table.insert(state.missingRecords, recName .. " (spawn failed)")
      end
    end
  end

  if #state.missingRecords > 0 then
    state.status = string.format(
      "Spawned %d/%d (%d missing from TweakDB — check GarrisonTemplates.yaml).",
      spawnedCount, #FACTIONS, #state.missingRecords
    )
  else
    state.status = string.format(
      "Requested all %d/%d factions in 2 rows of 9. Waiting for entities to stream in...",
      spawnedCount, #FACTIONS
    )
  end
end

function FactionLineup:GoAndSpawn()
  self:Clear()
  if not self:Teleport() then
    return
  end
  -- Give the world 1.5s to stream ground collision at the Oil Fields pad before spawning.
  state.pendingSpawn = true
  state.pendingDelay = 1.5
  state.status = "Teleported to North Oil Fields pad. Spawning lineup in 1.5s..."
end

local function inspectLookTarget()
  local player = Game.GetPlayer()
  if not player then return nil end
  local ok, target = pcall(function()
    return Game.GetTargetingSystem():GetLookAtObject(player, false, false)
  end)
  if not ok or not target then return nil end
  local tid = target:GetEntityID()
  for _, entry in ipairs(state.spawned) do
    if entry.id.hash == tid.hash then
      local affName, dispName, rarityName = "?", "?", "?"
      pcall(function()
        local rec = target:GetRecord()
        if rec then
          local aff = rec:Affiliation()
          if aff then
            affName = tostring(aff:EnumName().value) .. " (" .. tostring(aff:Type()) .. ")"
          end
          dispName = Game.GetLocalizedTextByKey(rec:DisplayName())
          local rar = rec:Rarity()
          if rar then rarityName = tostring(rar:Type()) end
        end
      end)
      return string.format(
        "%s | %s | Aff: %s | Rarity: %s | Name: %s",
        entry.label, entry.record, affName, rarityName, dispName
      )
    end
  end
  return nil
end

registerForEvent("onOverlayOpen", function()
  state.visible = true
end)

registerForEvent("onOverlayClose", function()
  state.visible = false
end)

registerForEvent("onShutdown", function()
  FactionLineup:Clear()
end)

registerForEvent("onUpdate", function(dt)
  if state.pendingSpawn then
    state.pendingDelay = state.pendingDelay - dt
    if state.pendingDelay <= 0.0 then
      state.pendingSpawn = false
      FactionLineup:SpawnLineup()
    end
    return
  end

  if #state.spawned == 0 then
    return
  end

  local player = Game.GetPlayer()
  local pacifiedCount = 0
  for _, entry in ipairs(state.spawned) do
    if entry.pacified then
      pacifiedCount = pacifiedCount + 1
    else
      local ent = Game.FindEntityByID(entry.id)
      if ent and pacifyPuppet(ent, player) then
        entry.pacified = true
        pacifiedCount = pacifiedCount + 1
      end
    end
  end
  if pacifiedCount == #state.spawned and #state.missingRecords == 0 then
    state.status = string.format(
      "All %d/%d factions spawned & pacified (neutral, holding position).",
      pacifiedCount, #state.spawned
    )
  end
end)

registerForEvent("onDraw", function()
  local qc = GetMod and GetMod("NeonAscendancyQC")
  if qc and not qc.showDevTools then return end
  if not state.visible then return end

  ImGui.SetNextWindowSize(560, 480, ImGuiCond.FirstUseEver)
  if ImGui.Begin("Neon Ascendancy: Faction Lineup") then
    if ImGui.Button("Teleport & Spawn All 18") then
      FactionLineup:GoAndSpawn()
    end
    ImGui.SameLine()
    if ImGui.Button("Teleport Only") then
      FactionLineup:Teleport()
    end
    ImGui.SameLine()
    if ImGui.Button("Spawn Here") then
      FactionLineup:SpawnLineup()
    end
    ImGui.SameLine()
    if ImGui.Button("Despawn All") then
      FactionLineup:Clear()
    end

    ImGui.Separator()
    state.spawnBoss = ImGui.Checkbox("Spawn Lieutenant Bosses instead of Standard Units", state.spawnBoss)

    if state.spawnBoss then
      local newArch = ImGui.Combo("Boss Archetype", state.bossArchIdx - 1, BOSS_ARCHETYPES, #BOSS_ARCHETYPES)
      state.bossArchIdx = newArch + 1
      local newTier = ImGui.Combo("Boss Tier", state.bossTierIdx - 1, BOSS_TIERS, #BOSS_TIERS)
      state.bossTierIdx = newTier + 1
    else
      local newRole = ImGui.Combo("Combat Role", state.roleIdx - 1, UNIT_ROLES, #UNIT_ROLES)
      state.roleIdx = newRole + 1
      local newBracket = ImGui.Combo("Gear Bracket", state.bracketIdx - 1, GEAR_BRACKETS, #GEAR_BRACKETS)
      state.bracketIdx = newBracket + 1
    end

    ImGui.TextWrapped("Status: " .. state.status)

    local looked = inspectLookTarget()
    if looked then
      ImGui.Separator()
      ImGui.TextWrapped("Look-at: " .. looked)
    end

    if #state.missingRecords > 0 then
      ImGui.Separator()
      ImGui.Text("Missing TweakDB records:")
      for i = 1, math.min(#state.missingRecords, 6) do
        ImGui.TextWrapped("  - " .. state.missingRecords[i])
      end
    end

    ImGui.Separator()
    ImGui.Text("Lineup Order (left to right facing them):")
    ImGui.TextWrapped("Row 1 (8m):  1 Tyger Claws | 2 Valentinos | 3 Maelstrom | 4 6th Street | 5 Voodoo Boys | 6 Animals | 7 Scavengers | 8 Wraiths | 9 Aldecaldos")
    ImGui.TextWrapped("Row 2 (13m): 10 Barghest | 11 The Mox | 12 Arasaka | 13 Militech | 14 Kang Tao | 15 Biotechnica | 16 Petrochem | 17 NCPD | 18 Afterlife")
  end
  ImGui.End()
end)

return FactionLineup
