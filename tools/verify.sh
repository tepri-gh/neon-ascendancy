#!/usr/bin/env bash
set -euo pipefail

TOOLS_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# `compile` runs the same full analysis pass as `lint` before writing the
# output bundle, so we skip running `lint-redscript.sh` twice here.
"$TOOLS_DIR/format-redscript.sh" --check
"$TOOLS_DIR/check-redscript.sh"
# Venue data: every node entry carries a valid garrison/static layer (lead decision L2).
python3 "$TOOLS_DIR/garrison-layer.py" check
# Garrison TweakXL records match their spec, and every attitude group is real.
python3 "$TOOLS_DIR/generate-garrison-tweaks.py" --check

printf 'All checks passed\n'
