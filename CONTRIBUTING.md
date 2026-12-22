# Contributing

This is a workaround for a Steam-on-NVIDIA problem; see the README for what it does and its [limits and risks](README.md#known-limits-and-risks).

## Reports are the most useful contribution

Few setups have been tested. If it works (or does not) for you, open an issue with the **Setup report** or **Bug report** template: GPU, driver version, compositor/session (gamescope-session, Bazzite, Big Picture on a desktop), Steam version, and the `nvtfp` lines of the log:

```bash
journalctl --user -u steam-launcher -f | grep nvtfp
```

On Bazzite use `-u 'gamescope-session-plus@*'`. `NVTFP_STATS=1` adds counters every 5 seconds.

## Code changes

```bash
make CFLAGS="-O2 -Wall -Wextra -Werror" all build-tests   # what CI builds
make test-games                           # needs no GPU or X server; CI runs it
make test-install                         # the installer in a temporary home; CI runs it
make test                                 # needs a running Xwayland on an NVIDIA GPU
shellcheck -x install.sh uninstall.sh steam-launcher-nvtfp tests/*.sh
```

1. `make test-games`, `make test-install` and ShellCheck must pass; CI runs them, plus the build with `-Werror`. Run `make test` too if you touched the GPU path, the CPU fallback or the helper (CI cannot: it has no NVIDIA GPU).
2. The shim must stay out of game processes. Anything that changes activation or `LD_PRELOAD` handling needs a case in `tests/no-gpu.sh`.
3. Do not link the shim against X11 or GL: it finds them at run time (see `src/shim.h`).
4. Update the README when behaviour, environment variables or the layout change.
5. Say in the pull request what you ran and on which GPU. Do not claim a fix on hardware you did not test.
