#!/bin/bash
# Install steam-nvtfp into the current user's home. Safe to run more than once.
set -euo pipefail

if [[ $EUID -eq 0 ]]; then
    echo "Do not run this as root: everything goes into your home directory." >&2
    exit 1
fi

cd "$(dirname "$0")"

PREFIX="${PREFIX:-$HOME/.local}"
LIBDIR="${LIBDIR:-$PREFIX/lib}"
BINDIR="${BINDIR:-$PREFIX/bin}"
UNITDIR="${UNITDIR:-$HOME/.config/systemd/user/steam-launcher.service.d}"

if [[ "${1:-}" != "--no-build" ]]; then
    make all
fi

for f in build/steamwebhelper-nv-tfp-vk.so build/nvtfp-helper; do
    [[ -f $f ]] || { echo "Missing $f: run 'make' first." >&2; exit 1; }
done

if ! systemctl --user cat steam-launcher.service >/dev/null 2>&1; then
    echo "Warning: steam-launcher.service not found. The override is installed anyway," >&2
    echo "but it only takes effect with a gamescope-session that starts Steam through it." >&2
fi

# The helper must sit next to the shim: the shim looks for it in its own directory.
install -Dm755 build/steamwebhelper-nv-tfp-vk.so "$LIBDIR/steamwebhelper-nv-tfp-vk.so"
install -Dm755 build/nvtfp-helper "$LIBDIR/nvtfp-helper"

mkdir -p "$BINDIR"
sed "s|\$HOME/.local/lib|$LIBDIR|" steam-launcher-nvtfp > "$BINDIR/steam-launcher-nvtfp.tmp"
chmod 755 "$BINDIR/steam-launcher-nvtfp.tmp"
mv -f "$BINDIR/steam-launcher-nvtfp.tmp" "$BINDIR/steam-launcher-nvtfp"

mkdir -p "$UNITDIR"
sed "s|%h/.local/bin|$BINDIR|" systemd/nvtfp.conf > "$UNITDIR/nvtfp.conf"

systemctl --user daemon-reload || true

echo "Installed:"
echo "  $LIBDIR/steamwebhelper-nv-tfp-vk.so"
echo "  $LIBDIR/nvtfp-helper"
echo "  $BINDIR/steam-launcher-nvtfp"
echo "  $UNITDIR/nvtfp.conf"
echo "Log out of gaming mode and back in (or reboot) to start Steam with the workaround."
