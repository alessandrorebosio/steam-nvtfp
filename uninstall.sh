#!/bin/bash
# Remove steam-nvtfp from the current user's home. Safe to run more than once.
set -euo pipefail

PREFIX="${PREFIX:-$HOME/.local}"
LIBDIR="${LIBDIR:-$PREFIX/lib}"
BINDIR="${BINDIR:-$PREFIX/bin}"
UNITDIR="${UNITDIR:-$HOME/.config/systemd/user/steam-launcher.service.d}"

rm -f "$UNITDIR/nvtfp.conf"
rmdir "$UNITDIR" 2>/dev/null || true
rm -f "$BINDIR/steam-launcher-nvtfp"
rm -f "$LIBDIR/steamwebhelper-nv-tfp-vk.so" "$LIBDIR/nvtfp-helper"

systemctl --user daemon-reload || true

echo "Removed. Log out of gaming mode and back in (or reboot) to start Steam normally."
