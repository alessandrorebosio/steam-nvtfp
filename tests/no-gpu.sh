#!/bin/bash
# Tests that need no GPU and no X server. Run through "make test-games".
set -uo pipefail
cd "$(dirname "$0")/../build/test" || exit 1
shim=$(realpath ../steamwebhelper-nv-tfp-vk.so)
fail=0

check() { # name expected actual
    if [[ $2 == "$3" ]]; then echo "ok    $1"; else echo "FAIL  $1: expected '$2', got '$3'"; fail=1; fi
}
runs() { # name command...
    local name=$1; shift
    if "$@" >/dev/null; then echo "ok    $name"; else echo "FAIL  $name"; fail=1; fi
}

# Games: hook libraries loaded after the shim, and LD_PRELOAD clean-up.
runs "dlsym(RTLD_NEXT) in a later hook library" env LD_PRELOAD="$shim:$PWD/libprobe-next.so" ./test-games
runs "shim leaves LD_PRELOAD of a game" env SteamAppId=440 LD_PRELOAD="$shim:$PWD/libprobe-next.so" ./test-games --check-scrub
runs "the same in the main steamwebhelper process" env LD_PRELOAD="$shim:$PWD/libprobe-next.so" games/steamwebhelper
check "glXGetProcAddressARB() from an RTLD_LOCAL library" found \
    "$(LD_LIBRARY_PATH=$PWD/fakegl LD_PRELOAD=$shim ./test-glx plugin "$PWD/libplugin.so")"

# Activation. glx/steamwebhelper is test-glx under the name the shim looks for.
glx() { LD_PRELOAD="$shim:$PWD/libfake-glx.so" "$@" 2>/dev/null; }
long=$(head -c 5000 /dev/zero | tr '\0' a)
check "active in the main process"             yes "$(glx glx/steamwebhelper advertised)"
check "not advertised without a copy path"     no  "$(NVTFP_NO_CPU=1 NVTFP_NO_GPU=1 glx glx/steamwebhelper advertised)"
check "inactive in other programs"             no  "$(glx ./test-glx advertised)"
check "inactive with --type="                  no  "$(glx glx/steamwebhelper advertised --type=renderer)"
check "inactive with --type= after 5000 bytes" no  "$(glx glx/steamwebhelper advertised "--x=$long" --type=renderer)"
check "driver with native support noticed"     1 \
    "$(FAKE_TFP=1 LD_PRELOAD="$shim:$PWD/libfake-glx.so" glx/steamwebhelper advertised 2>&1 >/dev/null | grep -c 'nothing to do')"
exit $fail
