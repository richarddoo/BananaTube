# BananaTube third-party notices

BananaTube source is MIT licensed (see [LICENSE](LICENSE)). Portions adapted from
[Banana Player](https://github.com/tonywei92/banana-player), Copyright (c) 2026 tonywei92, MIT License.

This file is also shipped inside every release ZIP as `BananaTube/share/bananatube/licenses/NOTICE.md`,
alongside the full licence texts of the bundled libraries, tools and fonts.

## Bundled runtime libraries (aarch64, in `BananaTube/lib`)

These are the minimal libraries needed by libmpv:

- **mpv / libmpv 0.40.0** — GPL-2.0-or-later (see `mpv-LICENSE.txt`).
- **FFmpeg 7.1.1** (`libavcodec`, `libavformat`, `libavutil`, `libavfilter`, `libavdevice`, `libswscale`, `libswresample`) — LGPL-2.1-or-later build (see `ffmpeg-COPYING.LGPLv2.1`).
- **libplacebo 7.349.0** — LGPL-2.1-or-later.
- **libass 0.17.3** — ISC.
- **libdav1d 1.5.1** — BSD-2-Clause.
- **libuchardet 0.0.8** — MPL-1.1 / LGPL-2.1+ / GPL-2.0+.
- **libfontconfig 2.15.0** — MIT-style licence.
- **libexpat 2.6.4** — MIT.
- **libfribidi 1.0.16** — LGPL-2.1+.
- **libglib-2.0 2.84.4** — LGPL-2.1+.
- **libharfbuzz 10.2.0** — MIT.
- **libgraphite2** — LGPL-2.1+ / MPL-2.0.
- **libpcre2-8 10.46** — BSD-3-Clause.

System-provided on BananaOS (not bundled): SDL2, SDL2_ttf, SDL2_image, ALSA, FreeType, zlib, OpenSSL, libcurl, libdrm, Mesa/EGL/GLES.

## Bundled tools

- **yt-dlp 2026.12.12** — Unlicense. The zipimport executable also includes ISC meriyah and MIT astring code; see `yt-dlp-LICENSE.txt` and `yt-dlp-THIRD_PARTY_LICENSES.txt`.
- **QuickJS-ng 0.18.0 (`qjs`)** — MIT; see `quickjs-ng-LICENSE.txt`.

## Fonts

- **Inter**, Regular and Bold weights — SIL Open Font License 1.1; see `Inter-LICENSE.txt`.

## SponsorBlock

Segment data comes from the public SponsorBlock API (<https://sponsor.ajay.app>), Copyright (c) SponsorBlock contributors, licensed under CC BY-NC-SA 4.0 (<https://creativecommons.org/licenses/by-nc-sa/4.0/>). BananaTube performs read-only per-video lookups, caches segments locally, and is not affiliated with or endorsed by SponsorBlock. SponsorBlock extension code (GPL-3.0-or-later) is not used.

## Return YouTube Dislike

Community like/dislike/rating estimates are fetched read-only from the public Return YouTube Dislike API (`returnyoutubedislike.com` / `returnyoutubedislikeapi.com`). No voting or account data is sent. BananaTube is not affiliated with or endorsed by Return YouTube Dislike; no Return YouTube Dislike code is reused.

## DeArrow

Community title branding is fetched read-only from `https://sponsor.ajay.app/api/branding/<hash prefix>`; data Copyright (c) DeArrow/SponsorBlock contributors, licensed CC BY-NC-SA 4.0 (<https://creativecommons.org/licenses/by-nc-sa/4.0/>). Only titles are replaced; DeArrow extension code (GPL-3.0-or-later) is not used. BananaTube is not affiliated with or endorsed by DeArrow.

## Account and YouTube note

BananaTube does not require a Google account. Optional sign-in uses YouTube's TV (TVHTML5) OAuth device-code flow with public TV client identifiers as used by open-source TV clients (e.g. SmartTube/ReVanced); BananaTube is not affiliated with or endorsed by Google/YouTube. No Google password is handled by BananaTube. The refresh token is stored locally in `account.conf` under `/data/home/.config/bananatube/` and can be revoked at `myaccount.google.com/security`. While signed in, the Home All feed and its account shelves, Subscriptions, You › History/Library, and watch-history reporting (disable under Settings › Features › Save watch history) use the account; the local Liked/Saved library stays on this device and is shown in You › Library when signed out.

## Screenshots

Documentation screenshots show public YouTube content for demonstration: the Search, Details and Now playing screenshots use the video "BananaOS makes the RG DS Plus AMAZING" by ChipsActually. Video titles, thumbnails, channel names and trademarks belong to their respective creators. BananaTube is not affiliated with or endorsed by them.
