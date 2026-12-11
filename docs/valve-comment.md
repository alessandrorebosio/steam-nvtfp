<!-- Comment posted in ValveSoftware/steam-for-linux#13372. -->

Following up on the `LD_PRELOAD` texture_from_pixmap shim posted here by kjvkjvop-lang (with 60plus's `glXDestroyGLXPixmap` fix): I made a GPU-only version, since the CPU path was what made menus stutter.

**Why the CPU path is slow.** Each `glXBindTexImageEXT` becomes `XShmGetImage` (full readback through the X server) plus `glTexImage2D` (upload). At 5120x1440 that is about 7.3 ms per update, all on the CPU, many times per second while a menu animates.

**GPU path.** The shim gets the pixmap's dma-buf with DRI3 `BuffersFromPixmap` and never touches the pixels:

```
pixmap --DRI3--> dma-buf --> helper process: EGL import + glBlitFramebuffer
       --> RGBA8 Vulkan image, exported as an opaque fd
       --> steamwebhelper GLX context: GL_EXT_memory_object_fd import
       --> glCopyImageSubData into the texture Steam bound
```

XDamage on a private X connection skips binds where nothing changed.

**Why a separate helper process is needed.**
- On NVIDIA, GLX and EGL cannot both be current in one process, and Steam's compositor is GLX.
- Vulkan cannot import Xwayland's compressed modifier (`0x0300000000e08014`); EGL can.

So the helper imports with EGL, blits into Vulkan-allocated memory, and passes that memory back over a socketpair.

**Numbers** (RTX 4070 Super, nvidia-open 620.85.02, gamescope 3.17.0, CachyOS, 5120x1440 HDR):
- full 5120x1440 update: 0.35 ms (GPU) vs 7.34 ms (CPU shim);
- in Gaming Mode: 110 to 180 binds/s, all on the GPU path, no CPU fallback, no failures;
- toasts, main menu and Quick Access are transparent again.

Code, install script and limits: https://github.com/alessandrorebosio/steam-nvtfp

**For Valve:** this shows the data is reachable without `GLX_EXT_texture_from_pixmap` on NVIDIA. The client could import window pixmaps natively through DRI3 `BuffersFromPixmap` and an EGL dma-buf import (Vulkan can't import Xwayland's compressed modifier on NVIDIA) when the GLX extension is missing, instead of falling back to the system composer and losing popup transparency. That would fix this for every NVIDIA user without any preload hack.
