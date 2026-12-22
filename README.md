# steam-nvtfp

[![build](https://github.com/alessandrorebosio/steam-nvtfp/actions/workflows/build.yml/badge.svg)](https://github.com/alessandrorebosio/steam-nvtfp/actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

Workaround for the **black boxes behind Steam popups on NVIDIA** (Steam Gaming Mode / gamescope-session and Big Picture on Xwayland): notification toasts like "Controller connected", the main menu and Quick Access. It emulates `GLX_EXT_texture_from_pixmap` for Steam's web helper, and does all the copying on the GPU.

> **This is an unofficial hack.** It preloads a library into a closed-source binary. A Steam update can break it. Read [Known limits and risks](#known-limits-and-risks) before installing.

| Before | After |
|---|---|
| <img src="docs/img/before-toast.jpg" alt="Black box behind the Controller Connected toast" width="380"> | <img src="docs/img/after-toast.jpg" alt="Controller Connected toast with a transparent background" width="380"> |
| The "Controller Connected" toast sits on an opaque black box. | Same toast with steam-nvtfp: the background shows through. |

## The problem

On NVIDIA, Steam's popups are drawn on an opaque black rectangle instead of a transparent background. It happens in gamescope-session and in Big Picture on a Wayland desktop. It does not happen on AMD or Intel.

Tracked upstream in:
- [ValveSoftware/steam-for-linux#13372](https://github.com/ValveSoftware/steam-for-linux/issues/13372)
- [ValveSoftware/gamescope#2171](https://github.com/ValveSoftware/gamescope/issues/2171)

## The cause

Under Xwayland, NVIDIA's `libGLX_nvidia` does not advertise `GLX_EXT_texture_from_pixmap`. Both the server and the client GLX extension lists include it, but the effective list drops it. Without it, the main `steamwebhelper` process cannot start its OpenGL compositor and logs:

```
Error: ThreadInit: GLX_EXT_texture_from_pixmap extension unavailable
SP BPM_uid0: Failed to create output window. Falling back to system composer, previous mode: OpenGL
Browser requested transparent background, but it is not supported
```

The "system composer" fallback draws popups into opaque (depth-24) windows, so their transparent areas come out black.

## How it works

The library `steamwebhelper-nv-tfp-vk.so` is preloaded into Steam. It only activates in the main `steamwebhelper` process (the one without a `--type=` argument). There it advertises `GLX_EXT_texture_from_pixmap` and implements `glXCreatePixmap`, `glXBindTexImageEXT` and the related calls itself.

An earlier community shim did this by reading every pixmap back to the CPU with `XShmGetImage` and uploading it again with `glTexImage2D`. At 5120x1440 that costs about 7.3 ms per update and makes menus stutter. This project keeps the pixels on the GPU:

```
 Xwayland pixmap
      |  DRI3 BuffersFromPixmap (dma-buf, NVIDIA compressed modifier)
      v
 nvtfp-helper (separate process)
      |  EGL: import dma-buf -> EGLImage -> GL texture
      |  glBlitFramebuffer on the GPU
      v
 RGBA8 image allocated with Vulkan, exported as an opaque fd
      |  sent back over a socketpair (SCM_RIGHTS)
      v
 steamwebhelper (Steam's GLX context, inside the shim)
      |  GL_EXT_memory_object_fd import
      |  glCopyImageSubData GPU -> GPU (FBO blit as fallback)
      v
 texture Steam bound with glXBindTexImageEXT
```

Why a separate helper process:
- On NVIDIA, GLX and EGL cannot both be current in the same process. Steam's compositor uses GLX, and only EGL can import the pixmap.
- Vulkan cannot import Xwayland's compressed modifier (`0x0300000000e08014`); EGL can.

Other details:
- **XDamage**, on a private X connection, skips the copy when a pixmap has not changed since the last bind. Steam rarely rebinds an unchanged pixmap (well under 1% of binds in Gaming Mode), so this is a safety net more than a speed-up.
- The helper waits (bounded, 50 ms) for Xwayland's pending GPU writes by polling the dma-buf before copying. If they take longer, the pixmap is copied again on the next bind.
- If the GPU path cannot be set up for a pixmap, the shim falls back to the original CPU copy, unless `NVTFP_NO_CPU=1`.
- The helper starts in the background: until it is ready, pixmaps are copied by the CPU.
- If the helper runs out of GPU memory for a pixmap, the GPU path is tried again after 1, 2, 4... 32 s.
- If the helper dies or stops answering, it is restarted and pixmaps are set up again; after 6 failures in a row the GPU path is disabled until Steam restarts.
- The helper receives an environment without `LD_PRELOAD` and without implicit Vulkan layers (overlays), uses the same GPU as Steam, and exits when Steam's web helper exits.
- If the driver starts advertising `GLX_EXT_texture_from_pixmap` itself, the library leaves everything to the driver and says so in the log.

### Numbers

| | CPU shim (`XShmGetImage`) | This project (GPU) |
|---|---:|---:|
| One full 5120x1440 update (`make bench`) | 6.1 to 7.3 ms | 0.35 to 0.45 ms |

In Gaming Mode at 5120x1440: 110 to 180 binds per second, all on the GPU path, with no CPU fallback copies and no failures (`NVTFP_STATS=1`, measured with the first version).

## Requirements

- NVIDIA GPU with the proprietary or open kernel modules and the NVIDIA userspace driver (GLX, EGL and Vulkan).
- Steam installed natively (not Flatpak).
- For Gaming Mode: a gamescope-session that starts Steam through `steam-launcher.service` (CachyOS and SteamOS-style sessions do), or `gamescope-session-plus` with [one extra step](#bazzite-gamescope-session-plus) (Bazzite).
- Build tools: `gcc`, `make`, plus headers for Vulkan, EGL/GL, xcb-dri3 and Xlib. x86-64 only.
  On Arch/CachyOS: `sudo pacman -S --needed base-devel vulkan-headers vulkan-icd-loader libglvnd mesa libxcb libx11 libxdamage libxfixes libxext`

### Tested on

| | Current version | Earlier version, [reported by 60plus](https://github.com/ValveSoftware/steam-for-linux/issues/13372#issuecomment-7636202116) | Version not stated, [reported by Aisakachan](https://github.com/alessandrorebosio/steam-nvtfp/issues/1) |
|---|---|---|---|
| Distribution | CachyOS | SteamOS | Bazzite (Fedora Atomic) |
| Kernel | 7.3.9 | not reported | 7.3.6 |
| GPU | RTX 4070 Super | RTX 5060 | RTX 2080 Ti |
| Driver | nvidia-open 620.85.02 | NVIDIA 620.73.04 | NVIDIA 620.85.02 |
| gamescope | 3.17.0 | 3.17.1, with patches from their project | not reported |
| Steam | native install | Stable 1794536281 and Beta 1796769581 | native install |
| Display | 5120x1440 with HDR | not reported | not reported |

Reports from other setups are welcome.

## Install

Everything goes into your home directory. Nothing needs root.

```bash
git clone https://github.com/alessandrorebosio/steam-nvtfp.git
cd steam-nvtfp
make
make install
```

Then log out of Gaming Mode and back in (or reboot).

This installs:
- `~/.local/lib/steamwebhelper-nv-tfp-vk.so` and `~/.local/lib/nvtfp-helper` (the helper must stay next to the library)
- `~/.local/bin/steam-launcher-nvtfp`, which starts Steam like the stock `steam-launcher`, with the library and the arguments `-steamos3 -steampal -steamdeck -gamepadui -cef-force-gpu -cef-disable-xcomposite-workaround`
- `~/.config/systemd/user/steam-launcher.service.d/nvtfp.conf`, an override that makes `steam-launcher.service` use that launcher

Set `PREFIX` to install somewhere else, for example `make install PREFIX=~/opt/nvtfp` (no spaces or colons). Pass the same `PREFIX` to `make uninstall`.

### Bazzite (gamescope-session-plus)

Here Gaming Mode is started by `gamescope-session-plus@….service`, not `steam-launcher.service`: `make install` warns about it and the override has no effect. After installing, point the session at the launcher yourself:

```bash
mkdir -p ~/.config/environment.d
echo "STEAMCMD=$HOME/.local/bin/steam-launcher-nvtfp" > ~/.config/environment.d/50-nvtfp.conf
```

Then log out of Gaming Mode and back in. This is [reported to work on Bazzite](https://github.com/alessandrorebosio/steam-nvtfp/issues/1); the same report explains how to build without root on a Fedora Atomic image.

- **Delete `50-nvtfp.conf` and restart the session before you uninstall.** Otherwise the session looks for a launcher that no longer exists, and Gaming Mode does not start.
- **On handhelds, keep the session's wrapper.** `STEAMCMD` replaces the whole client command (`CLIENTCMD`). On a desktop PC that is plain `steam`, so the line above is right. On non-Valve handhelds, `ogui-steam` starts Steam through `opengamepadui … -- steam …`: `STEAMCMD` must then be that same command, in double quotes, with the launcher's full path in place of `steam` and its arguments. This has not been tested on a handheld. To see the original command:

  ```bash
  grep -n CLIENTCMD /usr/share/gamescope-session-plus/sessions.d/*
  ```

### Big Picture on a desktop

The installer only sets up Gaming Mode. For Big Picture in a desktop session, quit Steam and start it by hand (not tested yet, reports are welcome):

```bash
LD_PRELOAD=~/.local/lib/steamwebhelper-nv-tfp-vk.so steam -cef-force-gpu -cef-disable-xcomposite-workaround
```

### Check that it works

```bash
journalctl --user -u steam-launcher -f | grep nvtfp
```

On Bazzite, use `-u 'gamescope-session-plus@*'` instead of `-u steam-launcher`.

You should see `GPU helper ready`. The Steam log line `GLX_EXT_texture_from_pixmap extension unavailable` should be gone. Failures are always logged, once per pixmap. With `NVTFP_STATS=1` there is also a line like `last 5 s: binds=750 (150/s) skip=0 gpu=750 cpu=0 fail=0` every 5 seconds.

### Test

`make test` runs small programs named `steamwebhelper` with the library preloaded and checks the copied pixels, on the GPU path and on the CPU fallback: updates, alpha, restarting a killed helper, signals, threads and several GL contexts. It needs a running X server (Xwayland) on an NVIDIA GPU. `make bench` measures full 5120x1440 updates on both paths.

`make test-games` checks that games are not affected (a hook library preloaded after the shim must still resolve `dlsym(RTLD_NEXT)` correctly, and with `SteamAppId` set the shim must remove itself from `LD_PRELOAD`) and that the library activates only where it should. It needs no GPU or X server.

`make test-install` runs the installer and the uninstaller in a temporary home.

## Uninstall

On Bazzite, first delete `~/.config/environment.d/50-nvtfp.conf` and restart the session (see [above](#bazzite-gamescope-session-plus)). Then, on any system:

```bash
make uninstall
```

It refuses to run while a `STEAMCMD` setting still points to the launcher (`./uninstall.sh --force` overrides that).

Or, without the repository, remove the override (this alone disables the workaround):

```bash
rm ~/.config/systemd/user/steam-launcher.service.d/nvtfp.conf
systemctl --user daemon-reload
```

Then log out of Gaming Mode and back in. If Steam does not start at all, do this from a desktop session or a TTY.

## Environment variables

Set them in `~/.local/bin/steam-launcher-nvtfp`. Unset, empty and `0` mean off.

| Variable | Effect |
|---|---|
| `NVTFP_STATS=1` | Print counters every 5 s on stderr (visible with `journalctl --user -u steam-launcher`). |
| `NVTFP_NO_CPU=1` | Never use the CPU fallback. If the GPU path fails, that popup stays black. |
| `NVTFP_NO_GPU=1` | Disable the GPU path and use only the CPU copy. |
| `NVTFP_NO_DAMAGE=1` | Disable XDamage tracking: copy on every bind. |
| `NVTFP_HELPER=/path` | Path of `nvtfp-helper`, if it is not next to the library. |
| `NVTFP_DEBUG=1` | In the helper: read back and print one pixel of the source and destination on every copy. Slow, debugging only. |

## Known limits and risks

- **It is an `LD_PRELOAD` hack on a closed-source binary.** Any Steam client update can change how `steamwebhelper` uses GLX and break it. In the worst case Steam fails to start: uninstall as described above.
- **Games.** Steam passes `LD_PRELOAD` on to the games it starts. The library keeps out of their way in two steps: in any process where Steam has set `SteamAppId` or `SteamGameId` (the game and its launch chain: reaper, Proton, the runtime container) it removes itself from `LD_PRELOAD`, so the game's own processes start without it; and where it is still loaded, its `dlsym` replacement resolves `dlsym(RTLD_NEXT, …)` from the real caller, so hook libraries loaded after it (Steam overlay, MangoHud) do not get their own function back. Earlier versions did neither, which could crash games at start. 32-bit processes print `wrong ELF class: ELFCLASS64` and ignore the library. Anti-cheat software may still object to an unknown preload in the launch chain: if a game misbehaves, uninstall and compare.
- **Tested on very few setups** (see above).
- **If the GPU path fails, popups use the slower CPU copy** and menus may stutter. The log says so once per pixmap.
- **It is not an official fix.** The real fix belongs to NVIDIA (expose `GLX_EXT_texture_from_pixmap` under Xwayland) or to Valve (import pixmaps through DRI3/dma-buf without depending on that extension). Remove this workaround once either ships.

## Repository layout

```
src/shim-hooks.c        the preloaded library: activation, dlsym/GLX entry points, pixmap table
src/shim-gpu.c          GPU path: helper process and shared-memory textures
src/shim-cpu.c          CPU fallback
src/shim-x11.c          private X connection, X error guard, XDamage
src/shim-libs.c         run-time lookup of X11 and GL functions
src/shim.h              declarations shared by the above
src/nvtfp-helper.c      helper process: EGL import, Vulkan allocation, GPU blit
src/nvtfp-proto.h       wire protocol between the two
steam-launcher-nvtfp    launcher used by the systemd override (template)
systemd/nvtfp.conf      override for steam-launcher.service (template)
paths.sh                install locations, shared by install.sh and uninstall.sh
tests/                  functional tests, benchmark and game-safety tests
docs/img/               images for this README
```

## Contributing

[CONTRIBUTING](CONTRIBUTING.md) (setup reports are the most useful), [CHANGELOG](CHANGELOG.md), [SECURITY](SECURITY.md).

## Credits

- **kjvkjvop-lang**: the original CPU `LD_PRELOAD` shim that emulates `GLX_EXT_texture_from_pixmap` for `steamwebhelper` ([steam-for-linux#13372](https://github.com/ValveSoftware/steam-for-linux/issues/13372)).
- **60plus**: the `glXDestroyGLXPixmap` lifecycle fix for that shim, in the same issue.
- Everyone in steam-for-linux#13372 and gamescope#2171 who tracked the root cause down to the missing GLX extension.

The pass-through hooks and the fake-pixmap table (`src/shim-hooks.c`) and the CPU fallback (`src/shim-cpu.c`) come from their code. The original CPU shim is in the git history ([`src/original-cpu/`](https://github.com/alessandrorebosio/steam-nvtfp/tree/0b03f94/src/original-cpu)). The XDamage tracking, the GPU path and `nvtfp-helper` are new.

## License

MIT, see [LICENSE](LICENSE). kjvkjvop-lang [agreed to MIT](https://github.com/ValveSoftware/steam-for-linux/issues/13372#issuecomment-7631678025) for the original shim, and 60plus [released their lifecycle fix under MIT](https://github.com/60plus/SteamOS_Nvidia_Installer/blob/v0.3.2/THIRD_PARTY.md).
