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

<p align="center">
  <a href="docs/img/home.png"><img src="docs/img/home.png" width="48%" alt="BananaTube Home"></a>
  <a href="docs/img/player.png"><img src="docs/img/player.png" width="48%" alt="BananaTube Player"></a>
</p>

<p align="center"><sub>Home (left) and Player (right). Screenshots show public YouTube videos, including “BananaOS makes the RG DS Plus AMAZING” by ChipsActually. Titles, thumbnails and trademarks belong to their creators.</sub></p>

## Features

- **Two screens.** Video stays on top; playback controls, tabs, search and lists live on the touchscreen.
- **Home that learns from you.** For You and personal topic tabs are built from your subscriptions, watch history and likes. Import a Google Takeout ZIP when signed out, or sign in to sync your account's subscriptions and recent watch history. With no profile, Home shows YouTube's TV shelves when signed in, or generic topics when signed out.
- **Playback.** 360p / 480p / 720p quality, playback speed, Fit or Fill, audio-only mode, SponsorBlock skipping, Return YouTube Dislike, DeArrow titles, Up next, Comments and Info tabs. Videos and music can be downloaded for offline use.
- **Search and browse.** Search by text or paste a YouTube URL or video ID. Subscriptions, channels, history, playlists and a local Liked/Saved library are included.
- **Block channels & topics.** Open a channel's 3-dot menu and choose **Block channel** to hide it from Home, feeds, related lists and Search; manage blocked channels and blocked topic keywords (which filter videos, channels and searches) under **Settings › Features › Blocked channels & topics**.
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
| **A** | Select / open / play / pause / type / confirm |
| **B** | Back / close / cancel / stop / exit Shorts |
| **X** | Search (Home and lists) · Shift (keyboard) · Options sheet (player) · Comments (Shorts) |
| **Y** | Refresh / reload (Home, Subscriptions, History, signed-in Library, Channel, Channels, Playlist, Search, Details) · Options on Quality (player) · Delete (keyboard) · Import (signed-out You) · Rebuild (Import) · Retry (player error) |
| **START** | Play selected video · Submit (search / topic keyboard) · Pause / resume (player) · Replay (ended) |
| **D-pad** | Navigate; **Left/Right** switch Home tabs, Settings tabs and player/content tabs; **Left/Right** seek −10 s / +10 s on the Player tab; **Up/Down** scroll lists, Info and comments |
| **L / R** | Switch Settings tabs and bottom dock pages (Home / Shorts / Subscriptions / You); cycle player tabs; on Channel: **L** Library, **R** load more; on Details: **R** Download |
| **L2 / R2** | Player: seek −30 s / +30 s · Channel: Subscribe / options (**Block** or **Unblock channel**) · Details: Like / Save (signed out, local only) · comments: page up / page down · Shorts: previous / next |
| **L3** | Settings (Shorts: swap screens) |
| **SELECT** | Quit |

| Screen | Extra controls |
|---|---|
| Details | **L2 / R2** Like / Save (signed out only) · **R** Download · **Y** reload · **X** open channel · **B** back |
| Channel | **L2** Subscribe / Subscribed · **R2** 3-dot options (**Block / Unblock channel**) · **R** load more · **L** Library · **Y** refresh |
| History | **X** Clear all history · **Y** refresh · 3-dot menu or swipe left to remove one row |
| Downloads | **Left/Right** or tap tabs **Videos / Music** · **X** delete/cancel selected download · **A / START** play offline |
| Subscriptions | **X** View Channels · **Y** refresh · signed in: **Down** at the last row or pull up at the bottom for more |
| Search keyboard | **X** Shift · **Y** delete · **START** submit · **B** back; on results **X** edits, **Y** refreshes |
| Blocked channels & topics | **Left/Right** switch Channels / Topics · **A / START** Unblock a channel · **A / START** Add topic or Remove on Topics · **B** back |
| Settings | **L / R** switch tabs · **A / START** toggle or activate · **B / X** back · dialogs: **A / START** confirm, **B** cancel |
| URL input | **X** Shift · **B** delete · **Y / START** play · **L / R** quality |

**Touch:** Tap cards, buttons, tabs and the dock; drag lists, the Details description, the Home tab strip and the player seek bar. Pull down on Home or Subscriptions to refresh, pull up at the bottom of signed-in Subscriptions to load more, and swipe left on Home / Subscriptions rows (signed out) to mark watched or on History rows to delete. In the player, use the on-screen transport, tiles and Options sheet.

In **Shorts mode**, D-pad directions follow the rotated screen and step between Shorts (**L2 / R2** also step); **A / START** pauses or retries on error, **X** opens comments, **L3** swaps screens and **B** exits. **L / R** leave Shorts via the dock pages when comments are closed; with comments open they close comments and change Short, while **Up / Down** scroll comments, **L2 / R2** page them and **B** closes comments. The full control list, gesture notes and Kids mode controls are in [docs/USER_GUIDE.md](docs/USER_GUIDE.md).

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
