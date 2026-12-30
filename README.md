<p align="center">
  <img src="packaging/BananaTube-icon.png" width="128" alt="BananaTube logo">
</p>

# BananaTube

[![Latest release](https://img.shields.io/github/v/release/richarddoo/BananaTube?style=flat-square&color=FFD23F&label=release)](https://github.com/richarddoo/BananaTube/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-FFD23F?style=flat-square)](LICENSE)
[![Platform: BananaOS](https://img.shields.io/badge/platform-BananaOS%200.8.1-FFD23F?style=flat-square)](#requirements)

An unofficial YouTube client for the Anbernic RG DS Plus. Video plays on the top screen while the bottom touchscreen handles controls, search and lists. Buttons work everywhere too.

Google sign-in is optional and adds your account feeds. You can also import Google Takeout data or use the app without an account.

[Install](#install) · [Updating](#updating) · [Screenshots](#screenshots) · [Controls](#controls) · [Help](#help)

## Screenshots

<div align="center">
<table align="center" width="100%">
  <tr>
    <td align="center" valign="top" width="50%">
      <a href="docs/img/home.png"><img src="docs/img/home.png" width="300" alt="Home"></a>
      <br><sub><b>Home</b></sub>
    </td>
    <td align="center" valign="top" width="50%">
      <a href="docs/img/search.png"><img src="docs/img/search.png" width="300" alt="Search"></a>
      <br><sub><b>Search</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" valign="top" width="50%">
      <a href="docs/img/player.png"><img src="docs/img/player.png" width="300" alt="Player"></a>
      <br><sub><b>Player</b></sub>
    </td>
    <td align="center" valign="top" width="50%">
      <a href="docs/img/shorts.png"><img src="docs/img/shorts.png" width="300" alt="Shorts mode"></a>
      <br><sub><b>Shorts mode</b></sub>
    </td>
  </tr>
</table>
</div>

Screenshots show public YouTube videos, including “BananaOS makes the RG DS Plus AMAZING” by ChipsActually and a public Short. Titles, thumbnails and trademarks belong to their creators.

## Features

- **Two screens.** Video stays on top; playback controls, tabs, search and lists live on the touchscreen.
- **Home that learns from you.** For You and personal topic tabs are built from your subscriptions, watch history and likes. Import a Google Takeout ZIP when signed out, or sign in to sync your account's subscriptions and recent watch history. With no profile, Home shows YouTube's TV shelves when signed in, or generic topics when signed out.
- **Playback.** 360p / 480p / 720p quality, playback speed, Fit or Fill, audio-only mode, SponsorBlock skipping, Return YouTube Dislike, DeArrow titles, Up next, Comments and Info tabs. Videos and music can be downloaded for offline use.
- **Search and browse.** Search by text or paste a YouTube URL or video ID. Subscriptions, channels, history, playlists and a local Liked/Saved library are included.
- **Shorts mode.** Rotate the handheld 90° counter-clockwise for portrait Shorts with swipe or button navigation, comments and volume controls.
- **Kids mode.** Curated channels and categories, optional search and a parent PIN.
- **Extras.** Button and touch controls, pause when headphones disconnect, audio with the lid closed, and in-app updates.

## Requirements

- Anbernic RG DS Plus running BananaOS 0.8.1. The original RG DS has not been tested.
- Wi-Fi and a microSD card with `roms/ports` on the first card's data partition.
- No extra packages are needed; everything is bundled.

## Install

Download `BananaTube-<version>-aarch64.zip` and the matching `.sha256` from [Releases](https://github.com/richarddoo/BananaTube/releases/latest), then copy into `roms/ports` on the first card:

```
roms/ports/BananaTube.sh
roms/ports/BananaTube/
roms/ports/media/box/BananaTube.png
```

Merge `media` if it already exists. Reopen the **Ports** shelf and pick **BananaTube**.

Transfer over Wi-Fi if you can; BananaOS 0.8.0 has a known SD card issue, so power off completely before using a card reader. Full instructions and checksum steps are in [docs/INSTALL.md](docs/INSTALL.md).

## Updating

Open **Settings › Updates**. BananaTube checks GitHub Releases, downloads the update, verifies its SHA-256, installs it and restarts automatically. You can also apply a downloaded ZIP by hand.

Updates replace the app files only. Your account, settings, history, downloads and imported data in `/data/home/.config/bananatube/` are kept. See [docs/UPDATES.md](docs/UPDATES.md).

## Controls

| Button | Action |
|---|---|
| **A** | Select / open / play / pause / type |
| **B** | Back / stop / cancel |
| **X** | Search (browsing) · Shift (keyboard) · Undo skip (player) |
| **Y** | Refresh (Home and lists) · Options (player) · Submit (keyboard) |
| **START** | Play selected video |
| **D-pad** | Navigate; **Left/Right** switch Home tabs; seek in the player |
| **L / R** | **L** opens Library; **L/R** switch Settings tabs; in the player **L** is audio-only and **R** cycles tabs |
| **L2 / R2** | Seek −30 s / +30 s in the player |
| **L3** | Settings |
| **SELECT** | Quit |

In **Shorts mode**, D-pad directions follow the rotated screen and **L/R** step between Shorts. The full control list, gesture notes and Kids mode controls are in [docs/USER_GUIDE.md](docs/USER_GUIDE.md).

## Account and data

**Optional Google sign-in:** open **Settings › Account** and follow the one-time code instructions for `google.com/device`. No Google password is entered on the handheld. Signing in adds account Subscriptions, History, Library playlists, Shorts recommendations and watch-history reporting, and syncs your subscribed channels and recent watch history for the local algorithm Home.

**Without an account:** use **You › Import YouTube** to load a Takeout ZIP of your subscriptions and watch history, or just play videos and use the local Liked/Saved library. Kids mode uses curated channels and keeps its own activity file.

**Privacy and safety:** BananaTube is unofficial and not affiliated with Google or YouTube. Signing in with an unofficial TV client may put your account at risk. The refresh token is saved in `/data/home/.config/bananatube/account.conf`; BananaOS `/data` has open permissions, so sign out before lending or selling the device. BananaTube has no analytics. It contacts YouTube/Google, GitHub for updates, and (unless disabled in Settings) SponsorBlock, Return YouTube Dislike and DeArrow. Local logs contain video IDs and diagnostics, not titles or search text. Details are in [docs/SECURITY_AUDIT.md](docs/SECURITY_AUDIT.md).

## Help

- **Video won't play:** check Wi-Fi, try another quality with **Y**, and check **Settings › Updates** for a newer release.
- **Update failed:** make sure Wi-Fi is connected and the battery is charged, then try again. A failed or mismatched download is discarded.
- **Forgot the parent PIN:** it cannot be recovered. With SSH, remove the `kids_mode`, `parent_pin_salt` and `parent_pin_hash` lines from `/data/home/.config/bananatube/settings.conf` and relaunch; see [the user guide](docs/USER_GUIDE.md#troubleshooting).
- **Bugs:** open an issue on GitHub with the app version, steps and relevant `log.txt` lines. Remove anything personal first.
- **Uninstall:** delete `roms/ports/BananaTube.sh`, the `roms/ports/BananaTube/` folder and `roms/ports/media/box/BananaTube.png`. Delete `/data/home/.config/bananatube/` too if you want to remove settings, downloads, history and any saved account — sign out first if you want the token revoked.

More help and documentation: [User guide](docs/USER_GUIDE.md) · [Install](docs/INSTALL.md) · [Updates](docs/UPDATES.md) · [Building](docs/BUILDING.md) · [Security audit](docs/SECURITY_AUDIT.md).

## Credits and licence

Built by [richarddoo](https://github.com/richarddoo). Thanks to [tonywei92](https://github.com/tonywei92) for [Banana Player](https://github.com/tonywei92/banana-player) and the [BananaOS](https://github.com/Bananalinux/BananaLinux) community.

BananaTube's code is [MIT licensed](LICENSE) © 2026 richarddoo. Bundled libraries and tools (SDL2, libmpv/FFmpeg, libcurl, yt-dlp, QuickJS-ng, Inter) keep their own licences; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). BananaTube is not affiliated with, endorsed by or sponsored by Google, YouTube, Anbernic or the BananaOS team, and comes with no warranty. Use it in line with YouTube's terms and your local copyright law.
