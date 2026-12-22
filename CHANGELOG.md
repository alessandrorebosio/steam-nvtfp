# Changelog

## [0.2.0] - 2026-12-22

- Fixed: GPU memory was lost when a GL context sharing its objects with others was destroyed.
- Fixed: `dlsym(RTLD_NEXT, ...)` from a hook library loaded after the shim was wrong in the main `steamwebhelper` process.
- Fixed: running out of GPU memory once put a pixmap on the CPU copy for good; it is now tried again.
- Fixed: the statistics counted a bind saved by the CPU copy as a failure too.
- Up to 1024 pixmaps at a time (was 256). Copy failures are logged once per pixmap.
- The helper starts in the background, with the CPU copy until it is ready.
- The extension is not advertised when neither copy path can work.
- `uninstall.sh` refuses to run while `STEAMCMD` still points to the launcher; `install.sh` warns when the stock launcher has new arguments.
- CI builds every test and runs the new `make test-install`. Contributing, security and issue templates; Dependabot removed.
- README: Bazzite setup (including the `STEAMCMD` notes for desktops and handhelds), the RTX 2080 Ti report and the setup confirmed by 60plus.

## [0.1.0] - 2026-12-12

- GPU path: pixmaps stay on the GPU (DRI3 dma-buf -> EGL in a helper process -> Vulkan image -> GL), with the CPU copy as a fallback.
- The helper recovers from failures (a killed helper is restarted); context and fallback bugs fixed; the shim split into several source files.
- Installer and launcher: CPU fallback on, stats off by default, safer paths, devkit support.
- Games: the shim keeps out of their way (it removes itself from `LD_PRELOAD` where `SteamAppId`/`SteamGameId` is set, and resolves `dlsym(RTLD_NEXT, ...)` from the real caller). This fixed games crashing at launch with the Steam overlay.
- The unused original CPU shims and the old license request were removed; the code is under MIT (see [LICENSE](LICENSE)).
- CI and docs.

[0.2.0]: https://github.com/alessandrorebosio/steam-nvtfp/releases/tag/v0.2.0
[0.1.0]: https://github.com/alessandrorebosio/steam-nvtfp/releases/tag/v0.1.0
