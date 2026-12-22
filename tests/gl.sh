#!/bin/bash
# Tests that need Xwayland on an NVIDIA GPU. Run through "make test".
set -uo pipefail
cd "$(dirname "$0")/../build/test/gl" || exit 1
export LD_PRELOAD_SHIM; LD_PRELOAD_SHIM=$(realpath ../../steamwebhelper-nv-tfp-vk.so)
fail=0

t() { # test [VAR=value...]
    local name=$1 out; shift
    if out=$(timeout 60 env "$@" LD_PRELOAD="$LD_PRELOAD_SHIM" ./steamwebhelper "$name" 2>&1); then
        if [[ $out == *skipped:* ]]; then echo "skip  $name${*:+ ($*)}"
        else echo "ok    $name${*:+ ($*)}"; fi
    else
        echo "FAIL  $name${*:+ ($*)}"; printf '%s\n' "$out"; fail=1
    fi
}

# GPU path only: nothing may be rescued by the CPU fallback.
for name in copy alpha skip thread restart signals contexts shared many blit sizes depth8 depth30; do
    t "$name" NVTFP_NO_CPU=1
done
t copy NVTFP_NO_CPU=1 NVTFP_NO_DAMAGE=1
# CPU fallback only.
for name in copy alpha skip contexts sizes depth8 depth30; do t "$name" NVTFP_NO_GPU=1; done
# Both: the CPU steps in while the helper starts, also after it was killed.
for name in copy alpha skip restart shared; do t "$name"; done
# The fallback steps in when there is no helper; "0" means off.
t copy NVTFP_HELPER=/nonexistent
t copy NVTFP_NO_GPU=1 NVTFP_NO_CPU=0
# "Out of memory" from the helper is not final.
t retry NVTFP_NO_CPU=1 NVTFP_HELPER="$PWD/../flaky-helper" NVTFP_TEST_HELPER="$PWD/../../nvtfp-helper"
exit $fail
