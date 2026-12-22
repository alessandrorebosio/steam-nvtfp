#!/bin/bash
# Remove steam-nvtfp from the current user's home. Safe to run more than once.
# If you installed with PREFIX (or LIBDIR, BINDIR, UNITDIR), pass the same here.
set -euo pipefail

# shellcheck source=paths.sh
source "$(dirname "$0")/paths.sh"

# Bazzite: a session told to start our launcher does not start without it.
used=$(
    grep -HF -- "${LAUNCHER##*/}" "$HOME"/.config/environment.d/*.conf 2>/dev/null
    systemctl --user show-environment 2>/dev/null | grep -F -- "${LAUNCHER##*/}"
) || true
if [[ -n $used && ${1:-} != --force ]]; then
    echo "Gaming Mode is still set to start $LAUNCHER:" >&2
    echo "$used" >&2
    echo "Remove that setting and restart the session first, or Gaming Mode will not start." >&2
    echo "Nothing was removed. To uninstall anyway: ./uninstall.sh --force" >&2
    exit 1
fi

rm -f "$UNIT" "$LAUNCHER" "$SHIM" "$HELPER"
rmdir "$UNITDIR" 2>/dev/null || true

systemctl --user daemon-reload || echo "Warning: could not reload systemd; log out and back in." >&2

echo "Removed. Log out of gaming mode and back in (or reboot) to start Steam normally."
