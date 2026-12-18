# Security

## What this is

`steam-nvtfp` is an `LD_PRELOAD` library loaded into Steam's web helper, plus a helper process that talks to it over a socketpair. It runs as your user, installs into your home and needs no root. It has no network code.

Two things matter for security:

- It is loaded into a closed-source process. Treat the install like any preload: read `install.sh`, `steam-launcher-nvtfp` and `systemd/nvtfp.conf` first.
- It removes itself from `LD_PRELOAD` in game processes (where `SteamAppId`/`SteamGameId` is set), but anti-cheat software may still object to an unknown preload in the launch chain. See the README's [limits and risks](README.md#known-limits-and-risks).

## Reporting a vulnerability

Please do not open a public issue for a security problem. Use **Security -> Report a vulnerability** on the repository page (GitHub private reporting). If it is not available, open an issue that says only that you have a security report, without details.

Supported version: the latest release and `main`.
