#!/bin/bash
# install.sh and uninstall.sh in a temporary home, with a stand-in systemctl:
# the real home is never touched. Run through "make test-install".
set -uo pipefail
cd "$(dirname "$0")/.." || exit 1
[[ $EUID -ne 0 ]] || { echo "FAIL  run this as a normal user: install.sh refuses root" >&2; exit 1; }
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/bin" "$tmp/home/.config/environment.d"
printf '#!/bin/sh\nexit 0\n' > "$tmp/bin/systemctl"
chmod +x "$tmp/bin/systemctl"
launcher=$tmp/home/.local/bin/steam-launcher-nvtfp
session=$tmp/home/.config/environment.d/50-nvtfp.conf
fail=0

run() { # script [args...]: prints its output
    env -u PREFIX -u LIBDIR -u BINDIR -u UNITDIR HOME="$tmp/home" PATH="$tmp/bin:$PATH" \
        STOCK_LAUNCHER="$tmp/stock" "$@" 2>&1
}
check() { # name expected actual
    if [[ $2 == "$3" ]]; then echo "ok    $1"; else echo "FAIL  $1: expected '$2', got '$3'"; fail=1; fi
}
files() { find "$tmp/home/.local" "$tmp/home/.config/systemd" -type f | wc -l; }

echo 'steamargs=("-steamos3" "-gamepadui")' > "$tmp/stock"
check "no warning for known stock arguments" 0 "$(run ./install.sh --no-build | grep -c 'does not pass')"
check "installs four files" 4 "$(files)"
check "launcher preloads the installed library" 1 \
    "$(grep -c "LD_PRELOAD=$tmp/home/.local/lib/steamwebhelper-nv-tfp-vk.so" "$launcher")"
echo 'steamargs=("-steamos3" "-newflag")' > "$tmp/stock"
check "new stock argument noticed" 1 "$(run ./install.sh --no-build | grep -c -- '-newflag, which')"

echo "STEAMCMD=$launcher" > "$session"
check "uninstall refused while STEAMCMD is set" 1 "$(run ./uninstall.sh | grep -c 'Nothing was removed')"
check "nothing removed" 4 "$(files)"
rm "$session"
run ./uninstall.sh >/dev/null
check "uninstall removes every file" 0 "$(files)"
exit $fail
