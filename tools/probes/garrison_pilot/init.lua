-- Dev-only CET panel for testing Dynamic Garrisons, 4-Phase Assaults, and
-- Road-Chunk Vehicle Transits (single cars, VIP transports, and convoys).
-- Never polls onUpdate while overlay is closed; button-driven only.

local visible = false
local selectedPilot = 1
local selectedFaction = 1
local selectedWeaponsTier = 1
local selectedCyberwareTier = 1
local selectedVehiclesTier = 1
local selectedRoboticsTier = 1
local selectedAttacker = 3 -- Maelstrom
local selectedTransitKind = 1 -- 0=Single, 1=VIP, 2=Supply Convoy, 3=Assault Convoy
local statusMsg = "Open a Clean Slate session to test pilot garrisons, assaults, or vehicle transits."

local PILOTS = {
  { code = "hustle_wat_lch_01",         label = "Little China Rooftop (Small / Tech / Scavs)" },
  { code = "loc_sts_wat_nid_01",        label = "Autowerks Longshore (Medium / Tech / The Mox)" },
  { code = "loc_sts_wat_kab_102_cargo", label = "Kabuki Docks Yard (Large / Econ+Logi / Scavs)" },
  { code = "loc_sts_wat_nid_12",        label = "Old WNS Station (Medium / Espionage / Scavs)" },
}

local FACTIONS = {
  { id = 7,  name = "Scavengers" },
  { id = 11, name = "The Mox" },
  { id = 1,  name = "Maelstrom" },
  { id = 2,  name = "Tyger Claws" },
  { id = 3,  name = "Valentinos" },
  { id = 10, name = "Barghest" },
  { id = 43, name = "Petrochem" },
  { id = 23, name = "Biotechnica" },
  { id = 20, name = "Arasaka" },
  { id = 21, name = "Militech" },
  { id = 22, name = "Kang Tao" },
}

local TRANSIT_KINDS = {
  { kind = 0, count = 1, label = "Single Car (1)" },
  { kind = 1, count = 1, label = "VIP Car (1)" },
  { kind = 2, count = 2, label = "Supply Convoy (2)" },
  { kind = 3, count = 2, label = "Assault Convoy (2)" },
}

local function garrisonSys()
  local ok, s = pcall(function()
    return Game.GetScriptableSystemsContainer():Get("NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem")
  end)
  return ok and s or nil
end

local function assaultSys()
  local ok, s = pcall(function()
    return Game.GetScriptableSystemsContainer():Get("NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem")
  end)
  return ok and s or nil
end

local function transitSys()
  local ok, s = pcall(function()
    return Game.GetScriptableSystemsContainer():Get("NeonAscendancy.World.NeonAscendancy_TransitSystem")
  end)
  return ok and s or nil
end

local function teleportToPilot(sys, pilot)
  if not sys then
    statusMsg = "GarrisonSystem unavailable."
    return
  end
  local nodeId = sys:FindNodeByCode(pilot.code)
  if not nodeId or nodeId <= 0 then
    statusMsg = "Node not found in world.db: " .. pilot.code
    return
  end
  local pos = sys:GetNodeAreaPos(nodeId)
  local player = Game.GetPlayer()
  if not player or not pos then
    statusMsg = "No player entity."
    return
  end
  Game.GetTeleportationFacility():Teleport(player, Vector4.new(pos.x, pos.y, pos.z + 1.5, 1.0), EulerAngles.new(0, 0, 0))
  statusMsg = string.format("Teleported to %s (id=%d) at (%.1f, %.1f, %.1f)", pilot.code, nodeId, pos.x, pos.y, pos.z)
end

local function swapAndRestream(sys, pilot, fac, wTier, cTier)
  if not sys then
    statusMsg = "GarrisonSystem unavailable."
    return
  end
  local nodeId = sys:FindNodeByCode(pilot.code)
  if not nodeId or nodeId <= 0 then
    statusMsg = "Node not found: " .. pilot.code
    return
  end
  if sys:SwapNodeControllerAndRestream(nodeId, fac.id, wTier, cTier) then
    statusMsg = string.format("Swapped %s -> %s (Weapons T%d, Cyberware T%d) and restreamed.",
      pilot.code, fac.name, wTier, cTier)
  else
    statusMsg = "Swap failed for " .. pilot.code
  end
end

registerForEvent("onOverlayOpen", function() visible = true end)
registerForEvent("onOverlayClose", function() visible = false end)

registerForEvent("onDraw", function()
  local qc = GetMod and GetMod("NeonAscendancyQC")
  if qc and not qc.showDevTools then return end
  if not visible then return end
  ImGui.SetNextWindowSize(600, 700, ImGuiCond.FirstUseEver)
  if ImGui.Begin("Neon Ascendancy: Garrison Pilot") then
    local sys = garrisonSys()
    local asys = assaultSys()
    local tsys = transitSys()
    local total = sys and sys:GetNodeCount() or 0
    local enabled = sys and sys:GetEnabledCount() or 0
    local activeId = sys and sys:GetActiveNodeId() or 0
    local streamedNodes = sys and sys:GetStreamedNodeCount() or 0
    local spawned = sys and sys:GetActiveSpawnedCount() or 0
    local totalSpawned = sys and sys:GetTotalSpawnedCount() or 0
    local planned = sys and sys:GetActivePlannedCount() or 0
    local activeCode = (sys and activeId > 0) and sys:GetNodeCode(activeId) or "(none)"
    local wTierNow = sys and sys:GetActiveFactionWeaponsTier() or 0
    local cTierNow = sys and sys:GetActiveFactionCyberwareTier() or 0
    local rTierNow = sys and sys:GetActiveFactionRoboticsTier() or 0

    ImGui.Text(string.format("Anchored nodes: %d | Enabled: %d | Streamed: %d (Total live=%d)",
      total, enabled, streamedNodes, totalSpawned))
    ImGui.Text(string.format("Nearest: %s (id=%d) | %d/%d | Tech: W=T%d C=T%d R=T%d",
      activeCode, activeId, spawned, planned, wTierNow, cTierNow, rTierNow))
    ImGui.Separator()

    ImGui.Text("1. Pilot Nodes (target for Teleport, Swap, Assault, or Transit destination):")
    for i, p in ipairs(PILOTS) do
      if ImGui.RadioButton(p.label, selectedPilot == i) then
        selectedPilot = i
      end
    end

    if ImGui.Button("Teleport to Selected Pilot") then
      teleportToPilot(sys, PILOTS[selectedPilot])
    end
    ImGui.SameLine()
    if ImGui.Button("Force Restream Here") then
      if sys then
        local nodeId = sys:FindNodeByCode(PILOTS[selectedPilot].code)
        if nodeId and nodeId > 0 then
          sys:ForceRestreamNode(nodeId)
          statusMsg = "Restreaming " .. PILOTS[selectedPilot].code
        end
      end
    end
    ImGui.SameLine()
    if ImGui.Button("Despawn Active") then
      if sys then
        sys:DespawnActiveNode()
        statusMsg = "Despawn requested for active node."
      end
    end

    ImGui.Separator()
    ImGui.Text("2. Controller Faction & Tech Tiers:")
    for i, f in ipairs(FACTIONS) do
      if ImGui.RadioButton(f.name .. "##def", selectedFaction == i) then
        selectedFaction = i
      end
      if (i % 4) ~= 0 and i < #FACTIONS then
        ImGui.SameLine()
      end
    end

    ImGui.Text("Weapons:")
    for t = 1, 5 do
      ImGui.SameLine()
      if ImGui.RadioButton("W" .. t, selectedWeaponsTier == t) then
        selectedWeaponsTier = t
      end
    end
    ImGui.Text("Cyberware:")
    for t = 1, 5 do
      ImGui.SameLine()
      if ImGui.RadioButton("C" .. t, selectedCyberwareTier == t) then
        selectedCyberwareTier = t
      end
    end
    ImGui.Text("Vehicles:")
    for t = 1, 5 do
      ImGui.SameLine()
      if ImGui.RadioButton("V" .. t, selectedVehiclesTier == t) then
        selectedVehiclesTier = t
      end
    end
    ImGui.Text("Robotics:")
    for t = 1, 5 do
      ImGui.SameLine()
      if ImGui.RadioButton("R" .. t, selectedRoboticsTier == t) then
        selectedRoboticsTier = t
      end
    end

    if ImGui.Button("Apply Faction + Tech Tiers & Restream") then
      if sys then
        local nodeId = sys:FindNodeByCode(PILOTS[selectedPilot].code)
        local fac = FACTIONS[selectedFaction]
        sys:SetFactionRoboticsTierAndRestream(0, fac.id, selectedRoboticsTier)
        swapAndRestream(sys, PILOTS[selectedPilot], fac,
          selectedWeaponsTier, selectedCyberwareTier)
        if nodeId and nodeId > 0 then
          statusMsg = string.format("Swapped %s -> %s (W%d C%d R%d) and restreamed.",
            PILOTS[selectedPilot].code, fac.name, selectedWeaponsTier, selectedCyberwareTier, selectedRoboticsTier)
        end
      end
    end
    ImGui.SameLine()
    if ImGui.Button("Test Boss Workspot (C8)") then
      if sys and activeId > 0 then
        if sys:SeatBossAtWorkspot(activeId) then
          statusMsg = "Sent AIUseWorkspotCommand to boss at " .. activeCode
        else
          statusMsg = "No boss_spot_ref or live boss at " .. activeCode
        end
      else
        statusMsg = "No streamed node active."
      end
    end

    ImGui.Separator()
    ImGui.Text("3. Generic 4-Phase Assault Test (against selected pilot):")
    local phaseName = asys and asys:GetPhaseName() or "Unavailable"
    local liftName = asys and asys:GetLiftStateName() or "-"
    local atkAlive = asys and asys:GetAliveAttackers() or 0
    local defAlive = asys and asys:GetAliveDefenders() or 0
    ImGui.Text(string.format("Assault: %s | Lift: %s | Atk=%d Def=%d", phaseName, liftName, atkAlive, defAlive))

    for i, f in ipairs(FACTIONS) do
      if ImGui.RadioButton(f.name .. "##atk", selectedAttacker == i) then
        selectedAttacker = i
      end
      if (i % 4) ~= 0 and i < #FACTIONS then
        ImGui.SameLine()
      end
    end

    if ImGui.Button("Launch 4-Phase Assault") then
      if sys and asys then
        local nodeId = sys:FindNodeByCode(PILOTS[selectedPilot].code)
        local fac = FACTIONS[selectedAttacker]
        if nodeId and nodeId > 0 and asys:StartAssault(nodeId, fac.id, 0) then
          statusMsg = string.format("Launched assault on %s by %s!", PILOTS[selectedPilot].code, fac.name)
        else
          statusMsg = "Assault failed to start (ensure attacker != current node controller)."
        end
      end
    end
    ImGui.SameLine()
    if ImGui.Button("Abort Assault") then
      if asys then
        asys:AbortAssault()
        statusMsg = "Assault aborted."
      end
    end

    ImGui.Text("Squad Order:")
    local orders = { { 0, "Auto" }, { 1, "Follow" }, { 2, "Push" }, { 3, "Hold" } }
    local curCmd = asys and asys:GetSquadCommand() or 0
    for _, o in ipairs(orders) do
      ImGui.SameLine()
      if ImGui.RadioButton(o[2], curCmd == o[1]) then
        if asys then asys:SetSquadCommand(o[1]) end
      end
    end

    ImGui.Separator()
    ImGui.Text("4. Road-Graph Vehicle Transit Test (to selected pilot):")
    local tid = tsys and tsys:GetActiveTransitId() or 0
    local tStatus = tsys and tsys:GetActiveStatusName() or "None"
    local tKind = tsys and tsys:GetActiveKindName() or "None"
    local tPct = tsys and tsys:GetActiveProgressPct() or 0
    local tVehs = tsys and tsys:GetActiveVehicleCount() or 0
    ImGui.Text(string.format("Transit #%d: %s | %s | %d%% | Vehicles=%d", tid, tKind, tStatus, tPct, tVehs))

    for i, tk in ipairs(TRANSIT_KINDS) do
      if ImGui.RadioButton(tk.label, selectedTransitKind == i) then
        selectedTransitKind = i
      end
      if i < #TRANSIT_KINDS then
        ImGui.SameLine()
      end
    end

    if ImGui.Button("Launch Nearby & Ride as Passenger") then
      if sys and tsys then
        local destId = sys:FindNodeByCode(PILOTS[selectedPilot].code)
        local tk = TRANSIT_KINDS[selectedTransitKind]
        local fac = FACTIONS[selectedFaction]
        local newTid = tsys:LaunchFromPlayerToNode(
          tk.kind, fac.id, selectedVehiclesTier, destId, tk.count, true)
        if newTid > 0 then
          statusMsg = string.format("Transit #%d (%s, %s V%d) -> %s (mounting passenger)",
            newTid, tk.label, fac.name, selectedVehiclesTier, PILOTS[selectedPilot].code)
        else
          statusMsg = "Failed to route transit (move closer to a road or pick a farther node)."
        end
      end
    end
    ImGui.SameLine()
    if ImGui.Button("Launch Nearby (Intercept)") then
      if sys and tsys then
        local destId = sys:FindNodeByCode(PILOTS[selectedPilot].code)
        local tk = TRANSIT_KINDS[selectedTransitKind]
        local fac = FACTIONS[selectedFaction]
        local newTid = tsys:LaunchFromPlayerToNode(
          tk.kind, fac.id, selectedVehiclesTier, destId, tk.count, false)
        if newTid > 0 then
          statusMsg = string.format("Transit #%d (%s, %s V%d) -> %s (on-foot intercept)",
            newTid, tk.label, fac.name, selectedVehiclesTier, PILOTS[selectedPilot].code)
        else
          statusMsg = "Failed to route transit (move closer to a road or pick a farther node)."
        end
      end
    end
    if ImGui.Button("Mount Passenger Seat") then
      if tsys and tsys:MountPlayerInActiveLead() then
        statusMsg = "Mounted into front passenger seat."
      else
        statusMsg = "Lead vehicle not ready yet (queued mount)."
      end
    end
    ImGui.SameLine()
    if ImGui.Button("Cancel Transit") then
      if tsys then
        tsys:CancelActiveTransit()
        statusMsg = "Transit cancelled."
      end
    end

    ImGui.Separator()
    ImGui.TextWrapped(statusMsg)
  end
  ImGui.End()
end)
