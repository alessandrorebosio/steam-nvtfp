# Sourced by install.sh and uninstall.sh: where things are installed.
# Override with PREFIX, LIBDIR, BINDIR or UNITDIR.
# shellcheck shell=bash disable=SC2034

if [[ $EUID -eq 0 ]]; then
    echo "Do not run this as root: everything goes into your home directory." >&2
    exit 1
fi

# Absolute path, also when the shell left a leading ~/ alone.
abspath() { realpath -ms -- "${1/#\~\//$HOME/}"; }

PREFIX=$(abspath "${PREFIX:-$HOME/.local}")
LIBDIR=$(abspath "${LIBDIR:-$PREFIX/lib}")
BINDIR=$(abspath "${BINDIR:-$PREFIX/bin}")
UNITDIR=$(abspath "${UNITDIR:-$HOME/.config/systemd/user/steam-launcher.service.d}")

SHIM=$LIBDIR/steamwebhelper-nv-tfp-vk.so
HELPER=$LIBDIR/nvtfp-helper
LAUNCHER=$BINDIR/steam-launcher-nvtfp
UNIT=$UNITDIR/nvtfp.conf
