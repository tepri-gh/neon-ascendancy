#!/usr/bin/env bash
# Copy the dev-only CET probes (tools/probes/) into the game's CET mods folder:
# neon_probe.lua -> init.lua, plus the generated tour and access stop lists and
# the guided QC mod with its generated plans. Idempotent; does not touch CET
# itself (tools/install-dev-cet.sh installs CET). Dev-only, never part of the
# shipping mod.
set -euo pipefail
TOOLS_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
GAME_DIR="${GAME_DIR:-$HOME/Games/Cyberpunk 2077}"
DEST="$GAME_DIR/bin/x64/plugins/cyber_engine_tweaks/mods/NeonAscendancyProbe"
if [[ ! -d "$GAME_DIR/bin/x64/plugins/cyber_engine_tweaks" ]]; then
  echo "CET is not installed in $GAME_DIR; run tools/install-dev-cet.sh first." >&2
  exit 1
fi
mkdir -p "$DEST"
cp -a "$TOOLS_DIR/probes/neon_probe.lua" "$DEST/init.lua"
cp -a "$TOOLS_DIR/probes/tour_stops.lua" "$DEST/tour_stops.lua"
cp -a "$TOOLS_DIR/probes/access_stops.lua" "$DEST/access_stops.lua"
echo "Deployed NeonAscendancyProbe (init.lua, tour_stops.lua, access_stops.lua) to $DEST"

SPIKE_DEST="$GAME_DIR/bin/x64/plugins/cyber_engine_tweaks/mods/NeonAscendancySpike"
mkdir -p "$SPIKE_DEST"
cp -a "$TOOLS_DIR/probes/spike/init.lua" "$SPIKE_DEST/init.lua"
echo "Deployed NeonAscendancySpike to $SPIKE_DEST"

LINEUP_DEST="$GAME_DIR/bin/x64/plugins/cyber_engine_tweaks/mods/NeonAscendancyFactionLineup"
mkdir -p "$LINEUP_DEST"
cp -a "$TOOLS_DIR/probes/faction_lineup/init.lua" "$LINEUP_DEST/init.lua"
echo "Deployed NeonAscendancyFactionLineup to $LINEUP_DEST"

PILOT_DEST="$GAME_DIR/bin/x64/plugins/cyber_engine_tweaks/mods/NeonAscendancyGarrisonPilot"
mkdir -p "$PILOT_DEST"
cp -a "$TOOLS_DIR/probes/garrison_pilot/init.lua" "$PILOT_DEST/init.lua"
echo "Deployed NeonAscendancyGarrisonPilot to $PILOT_DEST"

QC_DEST="$GAME_DIR/bin/x64/plugins/cyber_engine_tweaks/mods/NeonAscendancyQC"
mkdir -p "$QC_DEST/plans"
cp -a "$TOOLS_DIR/probes/qc/init.lua" "$QC_DEST/init.lua"
cp -a "$TOOLS_DIR/probes/qc/plans/." "$QC_DEST/plans/"
echo "Deployed NeonAscendancyQC (init.lua, plans/) to $QC_DEST"
