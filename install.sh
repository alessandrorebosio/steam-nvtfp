#!/bin/bash
# Install steam-nvtfp into the current user's home. Safe to run more than once.
set -euo pipefail

# shellcheck source=paths.sh
source "$(dirname "$0")/paths.sh"
cd "$(dirname "$0")"

# These characters separate entries in LD_PRELOAD and cannot be escaped there.
if [[ $LIBDIR == *[[:space:]:]* ]]; then
    echo "The library directory must not contain spaces or colons: $LIBDIR" >&2
    exit 1
fi
if [[ $BINDIR == *[\"\\\$%]* || $BINDIR == *$'\n'* ]]; then
    echo "The program directory must not contain any of \" \\ \$ %: $BINDIR" >&2
    exit 1
fi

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

# Our launcher repeats the arguments of the stock one: notice when they change.
STOCK_LAUNCHER=${STOCK_LAUNCHER:-/usr/lib/steamos/steam-launcher}
if [[ -r $STOCK_LAUNCHER ]]; then
    while read -r arg; do
        grep -qE -- "[( ]${arg}[ )]" steam-launcher-nvtfp ||
            echo "Warning: $STOCK_LAUNCHER uses $arg, which steam-launcher-nvtfp does not pass." >&2
    done < <(grep -F 'steamargs=(' "$STOCK_LAUNCHER" | grep -oE -- '-[a-z][a-z0-9-]*')
fi

# Replace files by renaming, so a running Steam keeps the version it has loaded.
put() { # source destination mode
    install -Dm"$3" "$1" "$2.tmp"
    mv -f "$2.tmp" "$2"
}
fill_in() { # template placeholder value
    local text
    text=$(<"$1")
    printf '%s\n' "${text//"$2"/"$3"}"
}

# The helper must sit next to the shim: the shim looks for it in its own directory.
put build/steamwebhelper-nv-tfp-vk.so "$SHIM" 755
put build/nvtfp-helper "$HELPER" 755
put <(fill_in steam-launcher-nvtfp @SHIM@ "$(printf %q "$SHIM")") "$LAUNCHER" 755
put <(fill_in systemd/nvtfp.conf @LAUNCHER@ "$LAUNCHER") "$UNIT" 644

systemctl --user daemon-reload || echo "Warning: could not reload systemd; log out and back in." >&2

echo "Installed:"
printf '  %s\n' "$SHIM" "$HELPER" "$LAUNCHER" "$UNIT"
echo "Log out of gaming mode and back in (or reboot) to start Steam with the workaround."
