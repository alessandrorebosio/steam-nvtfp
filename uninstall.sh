#!/bin/bash
# Remove steam-nvtfp from the current user's home. Safe to run more than once.
# If you installed with PREFIX (or LIBDIR, BINDIR, UNITDIR), pass the same here.
set -euo pipefail

# shellcheck source=paths.sh
source "$(dirname "$0")/paths.sh"

rm -f "$UNIT" "$LAUNCHER" "$SHIM" "$HELPER"
rmdir "$UNITDIR" 2>/dev/null || true

systemctl --user daemon-reload || true

echo "Removed. Log out of gaming mode and back in (or reboot) to start Steam normally."
