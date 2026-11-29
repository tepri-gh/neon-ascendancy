-- Dev-only CET panel for testing the Dynamic Garrison Pilot nodes.
-- Never polls onUpdate while overlay is closed; button-driven only.

local visible = false
local selectedPilot = 1
local selectedFaction = 1
local statusMsg = "Open a Clean Slate session and teleport to a pilot node."

local PILOTS = {
  { code = "hustle_wat_lch_01",         label = "Little China Rooftop (Small / Tech / Scavs)" },
  { code = "loc_sts_wat_nid_01",        label = "Autowerks Longshore (Medium / Tech / The Mox)" },
  { code = "loc_sts_wat_kab_102_cargo", label = "Kabuki Docks Yard (Large / Econ+Logi / Scavs)" },
  { code = "loc_sts_wat_nid_12",        label = "Old WNS Station (Medium / Espionage / Scavs)" },
}

local FACTIONS = {
  { id = 7,  tier = 1, name = "Scavengers (T1)" },
  { id = 11, tier = 2, name = "The Mox (T2)" },
  { id = 1,  tier = 2, name = "Maelstrom (T2)" },
  { id = 2,  tier = 3, name = "Tyger Claws (T3)" },
  { id = 3,  tier = 3, name = "Valentinos (T3)" },
  { id = 10, tier = 4, name = "Barghest (T4)" },
  { id = 43, tier = 4, name = "Petrochem (T4)" },
  { id = 23, tier = 4, name = "Biotechnica (T4)" },
  { id = 20, tier = 5, name = "Arasaka (T5)" },
  { id = 21, tier = 5, name = "Militech (T5)" },
  { id = 22, tier = 5, name = "Kang Tao (T5)" },
}

local function garrisonSys()
  local ok, s = pcall(function()
    return Game.GetScriptableSystemsContainer():Get("NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem")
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

local function swapAndRestream(sys, pilot, fac)
  if not sys then
    statusMsg = "GarrisonSystem unavailable."
    return
  end
  local nodeId = sys:FindNodeByCode(pilot.code)
  if not nodeId or nodeId <= 0 then
    statusMsg = "Node not found: " .. pilot.code
    return
  end
  if sys:SwapNodeControllerAndRestream(nodeId, fac.id, fac.tier) then
    statusMsg = string.format("Swapped %s -> %s and restreamed.", pilot.code, fac.name)
  else
    statusMsg = "Swap failed for " .. pilot.code
  end
end

registerForEvent("onOverlayOpen", function() visible = true end)
registerForEvent("onOverlayClose", function() visible = false end)

registerForEvent("onDraw", function()
  if not visible then return end
  ImGui.SetNextWindowSize(540, 400, ImGuiCond.FirstUseEver)
  if ImGui.Begin("Neon Ascendancy: Garrison Pilot") then
    local sys = garrisonSys()
    local total = sys and sys:GetNodeCount() or 0
    local enabled = sys and sys:GetEnabledCount() or 0
    local activeId = sys and sys:GetActiveNodeId() or 0
    local spawned = sys and sys:GetActiveSpawnedCount() or 0
    local planned = sys and sys:GetActivePlannedCount() or 0
    local activeCode = (sys and activeId > 0) and sys:GetNodeCode(activeId) or "(none)"

    ImGui.Text(string.format("Anchored nodes: %d | Pilot enabled: %d", total, enabled))
    ImGui.Text(string.format("Active node: %s (id=%d) | Spawned: %d / %d", activeCode, activeId, spawned, planned))
    ImGui.Separator()

    ImGui.Text("1. Pilot Nodes:")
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
    ImGui.Text("2. Live Faction Swap Test (applies to selected pilot):")
    for i, f in ipairs(FACTIONS) do
      if ImGui.RadioButton(f.name, selectedFaction == i) then
        selectedFaction = i
      end
      if (i % 3) ~= 0 and i < #FACTIONS then
        ImGui.SameLine()
      end
    end
    if ImGui.Button("Swap Controller & Restream") then
      swapAndRestream(sys, PILOTS[selectedPilot], FACTIONS[selectedFaction])
    end

    ImGui.Separator()
    ImGui.TextWrapped(statusMsg)
  end
  ImGui.End()
end)
