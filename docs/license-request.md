<!-- Draft comment for ValveSoftware/steam-for-linux#13372, asking the original authors for permission and a license. Not posted yet. -->

@kjvkjvop-lang @60plus thanks for the shim and the lifecycle fix. I built a GPU-only version on top of them (DRI3 dma-buf, EGL import in a helper process, `glCopyImageSubData` into Steam's texture), which removes the CPU readback and the stutter on my setup.

It's here so others can install it and report results: https://github.com/alessandrorebosio/steam-nvtfp. Part of it comes from your code: the pass-through hooks, the fake-pixmap table and the CPU fallback. You are credited in the source files and in the README.

Are you OK with that, and under which license would you like your parts released? I was thinking of MIT, but I'm happy to use whatever you prefer. Until I hear from you, the repository says that no license is granted, and if you'd rather I didn't publish your parts, I'll take them down.
