# steam-nvtfp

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
- **XDamage**, on a private X connection, skips the copy when a pixmap has not changed since the last bind.
- The helper waits (bounded, 50 ms) for Xwayland's pending GPU writes by polling the dma-buf before copying.
- If the GPU path cannot be set up for a pixmap, the shim falls back to the original CPU copy, unless `NVTFP_NO_CPU=1`.
- The helper receives an environment without `LD_PRELOAD`, and exits when Steam's web helper exits.

### Numbers

| | CPU shim (`XShmGetImage`) | This project (GPU) |
|---|---:|---:|
| One full 5120x1440 update (`make bench`) | 7.34 ms | 0.35 ms |

In Gaming Mode at 5120x1440: 110 to 180 binds per second, all on the GPU path, with no CPU fallback copies and no failures (`NVTFP_STATS=1`).

## Requirements

- NVIDIA GPU with the proprietary or open kernel modules and the NVIDIA userspace driver (GLX, EGL and Vulkan).
- Steam installed natively (not Flatpak).
- For Gaming Mode: a gamescope-session that starts Steam through `steam-launcher.service` (CachyOS and SteamOS-style sessions do).
- Build tools: `gcc`, `make`, plus headers for Vulkan, EGL/GL, xcb-dri3 and Xlib.
  On Arch/CachyOS: `sudo pacman -S --needed base-devel vulkan-headers vulkan-icd-loader libglvnd mesa libxcb libx11 libxdamage libxfixes libxext`

### Tested on

Only one setup so far:

| | |
|---|---|
| Distribution | CachyOS |
| Kernel | 7.3.8 |
| GPU | RTX 4070 Super |
| Driver | nvidia-open 620.85.02 |
| gamescope | 3.17.0 |
| Steam | native install |
| Display | 5120x1440 with HDR |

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
- `~/.local/bin/steam-launcher-nvtfp`, which starts Steam with the library and the arguments `-steamos3 -steampal -steamdeck -gamepadui -cef-force-gpu -cef-disable-xcomposite-workaround`
- `~/.config/systemd/user/steam-launcher.service.d/nvtfp.conf`, an override that makes `steam-launcher.service` use that launcher

Set `PREFIX` to install somewhere else, for example `make install PREFIX=~/opt/nvtfp`.

### Check that it works

```bash
journalctl --user -u steam-launcher -f | grep nvtfp
```

With the default launcher (`NVTFP_STATS=1`) you should see `GPU helper ready` and, every 5 seconds, a line like `binds/s=150 skip=... gpu=... cpu=0 gpu_fail=0 damage=1`. The Steam log line `GLX_EXT_texture_from_pixmap extension unavailable` should be gone.

### Test

`make test` builds a small program named `steamwebhelper`, runs it with the library preloaded and checks the copied pixels. It needs a running X server (Xwayland) on an NVIDIA GPU. `make bench` measures full 5120x1440 updates on the GPU path and on the CPU fallback.

`make test-games` checks that games are not affected: a hook library preloaded after the shim must still resolve `dlsym(RTLD_NEXT)` correctly, and with `SteamAppId` set the shim must remove itself from `LD_PRELOAD`. It needs no GPU or X server.

## Uninstall

```bash
make uninstall
```

Or, without the repository, remove the override (this alone disables the workaround):

```bash
rm ~/.config/systemd/user/steam-launcher.service.d/nvtfp.conf
systemctl --user daemon-reload
```

Then log out of Gaming Mode and back in. If Steam does not start at all, do this from a desktop session or a TTY.

## Environment variables

Set them in `~/.local/bin/steam-launcher-nvtfp`.

| Variable | Effect |
|---|---|
| `NVTFP_STATS=1` | Print counters every 5 s on stderr (on by default in the launcher; visible with `journalctl --user -u steam-launcher`). |
| `NVTFP_NO_CPU=1` | Never use the CPU fallback (on by default in the launcher). If the GPU path fails, that popup stays black. |
| `NVTFP_NO_GPU=1` | Disable the GPU path and use only the CPU copy. |
| `NVTFP_NO_DAMAGE=1` | Disable XDamage tracking: copy on every bind. |
| `NVTFP_HELPER=/path` | Path of `nvtfp-helper`, if it is not next to the library. |
| `NVTFP_DEBUG=1` | In the helper: read back and print one pixel of the source and destination on every copy. Slow, debugging only. |

## Known limits and risks

- **It is an `LD_PRELOAD` hack on a closed-source binary.** Any Steam client update can change how `steamwebhelper` uses GLX and break it. In the worst case Steam fails to start: uninstall as described above.
- **Games.** Steam passes `LD_PRELOAD` on to the games it starts. The library keeps out of their way in two steps: in any process where Steam has set `SteamAppId` or `SteamGameId` (the game and its launch chain: reaper, Proton, the runtime container) it removes itself from `LD_PRELOAD`, so the game's own processes start without it; and where it is still loaded, its `dlsym` replacement resolves `dlsym(RTLD_NEXT, …)` from the real caller, so hook libraries loaded after it (Steam overlay, MangoHud) do not get their own function back. Earlier versions did neither, which could crash games at start. 32-bit processes print `wrong ELF class: ELFCLASS64` and ignore the library. Anti-cheat software may still object to an unknown preload in the launch chain: if a game misbehaves, uninstall and compare.
- **Tested on a single setup** (see above).
- **With `NVTFP_NO_CPU=1`, a popup whose GPU path fails stays black** instead of falling back to the slower CPU copy. Remove that line from the launcher if you prefer the fallback.
- **It is not an official fix.** The real fix belongs to NVIDIA (expose `GLX_EXT_texture_from_pixmap` under Xwayland) or to Valve (import pixmaps through DRI3/dma-buf without depending on that extension). Remove this workaround once either ships.

## Repository layout

```
src/steamwebhelper-nv-tfp-vk.c   the preloaded library (GPU path + CPU fallback)
src/nvtfp-helper.c               helper process: EGL import, Vulkan allocation, GPU blit
src/nvtfp-proto.h                wire protocol between the two
src/original-cpu/                historical reference: the community CPU shim and an XDamage CPU variant
steam-launcher-nvtfp             launcher used by the systemd override
systemd/nvtfp.conf               override for steam-launcher.service
tests/                           functional test, benchmark and game-safety test
docs/                            drafts of upstream comments
```

## Credits

- **kjvkjvop-lang**: the original CPU `LD_PRELOAD` shim that emulates `GLX_EXT_texture_from_pixmap` for `steamwebhelper` ([steam-for-linux#13372](https://github.com/ValveSoftware/steam-for-linux/issues/13372)).
- **60plus**: the `glXDestroyGLXPixmap` lifecycle fix for that shim, in the same issue.
- Everyone in steam-for-linux#13372 and gamescope#2171 who tracked the root cause down to the missing GLX extension.

The pass-through hooks, the fake-pixmap table and the CPU fallback in `src/steamwebhelper-nv-tfp-vk.c` come from their code. The XDamage tracking, the GPU path and `nvtfp-helper` are new.

## License

MIT, see [LICENSE](LICENSE). kjvkjvop-lang [agreed to MIT](https://github.com/ValveSoftware/steam-for-linux/issues/13372#issuecomment-7631678025) for the original shim.

The one exception is the `glXDestroyGLXPixmap` lifecycle fix by 60plus, used in `src/original-cpu/` and `src/steamwebhelper-nv-tfp-vk.c`. Their permission has been [requested in steam-for-linux#13372](https://github.com/ValveSoftware/steam-for-linux/issues/13372#issuecomment-7631553287); until they answer, no license is granted for those parts.
