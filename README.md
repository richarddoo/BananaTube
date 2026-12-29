# BananaTube

[![Latest release](https://img.shields.io/github/v/release/richarddoo/BananaTube?style=flat-square&color=FFD23F&label=release)](https://github.com/richarddoo/BananaTube/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-FFD23F?style=flat-square)](LICENSE)
[![Platform: BananaOS](https://img.shields.io/badge/platform-BananaOS%200.8.1-FFD23F?style=flat-square)](#requirements)

[![BananaTube — YouTube on the top screen. Controls on the bottom.](docs/img/banner.png)](docs/img/banner.png)

**Turn your Anbernic RG DS Plus into a dual-screen YouTube player.** Watch videos on the top screen while the bottom touch screen holds the controls, search, tabs and settings — with optional Google account sign-in for your real recommendations, subscriptions, history and playlists.

[Install](#install) · [Updating](#updating) · [Screenshots](#screenshots) · [Controls](#controls-at-a-glance) · [Help](#help--troubleshooting) · [User guide](docs/USER_GUIDE.md)

---

## What you can do

- 📺 **Dual-screen YouTube** — video on the top panel; a clean dark control panel on the bottom. During playback the top screen is video only and the player shows compact button badges instead of a hint footer.
- 📱 **Shorts mode** — open **Shorts** from the bottom dock (between Home and Subscriptions) or press **R** on Home, then rotate the RG DS Plus 90° counter-clockwise so the top screen becomes the **left** panel and the bottom touchscreen becomes the **right** panel. The left panel plays portrait Shorts upright; the right panel shows Previous/Next, swipe up/down browsing, Pause, Comments, **Volume - / Volume +** controls (with a video-volume indicator) and a **Home** button that jumps straight back to Home. The handheld's **Device volume** overlay also appears in Shorts mode. Sound starts in sync with the video (external audio is loaded with the file, not added late). When signed in, the feed uses your YouTube account's Shorts recommendations (and watched Shorts use the same optional watch-history reporting as normal videos). Signed out, it seeds the anonymous Shorts sequence from your imported history and subscriptions (rotating through recent subscribed-channel/history videos, then For You picks) and falls back to the generic sequence when no local profile is available. Upcoming Shorts are resolved in parallel as soon as the feed loads, their audio tracks are prefetched first, and once playback settles they are downloaded into a small bounded local cache so swipes start in under a second with sound in sync; rapid swipes play from the already-resolved stream links, pause background downloads, cancel stale work and clean up partial files. **A** pauses, **X** opens read-only comments, **B** exits, D-pad directions are mapped to the rotated screen (screen **Up/Left** previous, **Down/Right** next), and **L/R** also step between Shorts.
- 💬 **Comments on the bottom screen** — while watching any normal video, open the **Comments** tab (tap it or press **R**; tab order is Player / Up next / Comments / Info). Scroll with touch drag or **Up/Down**; **Load more comments** fetches older pages on demand. Each thread with replies shows a **View N replies** button — replies are only downloaded and shown when you tap that button (like YouTube), one thread at a time, keeping data use light. Shorts comments open from the right panel's Comments button with the same read-only scroll and load-more behavior.
- 🔎 **Search and browse** — search from the top-right box or open a YouTube URL / video ID directly. Plain 11-character words such as `megalovania` search normally while ID-like tokens open directly and fall back to search if needed. Signed out, Home offers trending topic chips — or, after a Takeout import, **For You** plus topic tabs generated from your own imported subscriptions and history, each with its own recommendations built from your import. Signed in, Home becomes your YouTube **All** feed plus its account shelves (Recommended, Recently uploaded, and more). Lists with older pages — **Subscriptions**, **History** and **Channel** videos — show a **Load more (R)** bar at the bottom and fetch pages on demand. History rows can be removed individually (swipe left to slide the row over and reveal the red trash panel, or use the 3-dot menu) and **Clear all history** clears local/imported history or your signed-in YouTube watch history. Signed out, swiping left on Home or Subscriptions reveals the green Mark-as-watched panel; marking records the watch, removes the row and shows a confirmation toast without forcing a feed rebuild — press **Y** or pull down when you want to refresh.
- ⚡ **Fast playback start** — an in-process native resolver talks to YouTube's visionOS InnerTube player API directly (cached anonymous visitor ID, cookie handling and an anonymous iOS-producer fallback), resolving a stream in about half a second before the local CDN fetch; Shorts use the same resolver and prefetch upcoming clips. The bundled Python fast resolver, `yt-dlp` and QuickJS remain as fallbacks for unusual videos.
- 🔐 **Optional Google account** — opt-in sign-in with Google's TV device-code flow (enter a one-time code at `google.com/device`; BananaTube never asks for your password). Adds your personalised Home and Shorts feeds, **Subscriptions**, **History**, YouTube **Library** playlists and watch-history reporting. Browsing and playback work without an account; signed-out users can also import Takeout data and keep a local **Liked / Saved** library.
- 📥 **Import YouTube data without signing in** — open **You › Import YouTube** (or press **Y** on the signed-out **You** screen) and BananaTube shows a temporary local upload page on your Wi-Fi. On your phone or computer, upload a Google Takeout ZIP with only **History** and **Subscriptions** selected (History JSON works best; HTML also works). Your subscriptions and up to 5,000 newest history entries are parsed on the handheld — no Google account or password needed. Home gains a local **For You** feed and personal topic tabs generated from your import (for example Food & Cooking, Gaming, Music or Technology, chosen and ordered from your own history and subscriptions); every topic tab has its own recommendations ranked from your watch history, subscriptions, watch-next relations, channel uploads, recent topic searches and local likes/saves, with watched videos filtered out and channel/category diversity. Home and topic feeds are **recency-first**: fresh uploads from your channels are prioritized, the last week is preferred, and stale videos older than a month are left out. **Subscriptions** becomes a **recommended new-videos feed** from those subscriptions (ranked by viewing history and freshness, with a peek of the next video at the bottom), and **History** combines imported and local plays. The Import screen can rebuild recommendations or clear imported data; clearing keeps your separate local device history. Recommendations also refresh in the background when your device history or likes/saves change (a feed Mark as watched edit does not trigger a rebuild; refresh manually when you want one).
- 📺 **Subscriptions & channels** — the Subscriptions page always shows recommended new videos from your subscribed channels: YouTube's account subscription feed when signed in, or the local subscription feed when signed out. The top-right **View Channels** button opens every subscribed channel with its real avatar and a **Back** button returning to the video feed. Signed-in channels come from your YouTube account (all of them, not truncated); signed-out channels come from imported/local subscriptions. Ordering blends your viewing history, watch history and the current subscription feed, and channel icons are also loaded for search results and channel cards everywhere.
- 🧒 **Kids mode & parent PIN** — open **Settings › Kids** to create a 4-digit parent PIN, choose **Preschool (2–5)**, **Younger (6–8)** or **Older (9–11)**, allow or hide Search, pick and reorder **Kids Home categories**, and turn on **Kids mode**. Home becomes a curated **BananaTube Kids** feed: **Recommended** is always first, followed by the parent-selected topic tabs in their custom order, with a peek of the next chip, a tiny right-edge arrow while more categories remain to the right, and finger-drag scrolling on the category strip. Videos come from trusted kids channels only and are mixed from channel uploads, topic searches and Kids-only local watch activity so categories like Gaming and Anime stay varied rather than repeating one show; every built-in category is checked to have trusted videos for every level, and recently opened tabs are cached briefly so switching back is instant. When Search is on, it only returns trusted kids videos (links and video IDs stay off). Shorts, Subscriptions, comments, related videos, likes/saves, sign-in/account features and normal history are hidden, watch-history reporting stops, and the Search box disappears while Search is off. **You › Parent controls**, **Exit Kids mode** and Settings all ask for the PIN; leaving Settings locks them again, and five wrong tries wait 30 seconds. Kids mode stays on across restarts, and the PIN is stored salted and hashed in `settings.conf` — never logged.
- ▶️ **Full player** — pause/resume, ±10 s / ±30 s seeking, scrubbing, an **Options** sheet for playback speed, **Quality 360p/480p/720p** (reloads at the current position), **Fit / Fill** video sizing (default **Fit** keeps the sides at the screen edges and shows the whole frame; **Fill** zooms until the top and bottom reach the screen edges and crops the sides to remove black bars — works for any ratio), **Audio-only** mode (video decoder off) and video volume (bar + percentage), **Player / Up next / Comments / Info** tabs with a shared mini player, an **Undo skip** pill for the last seek or SponsorBlock skip, a yellow headphone-unplugged message, and an idle view after 8 s of playback with no input. The handheld's separate **Device volume** overlay remains.
- 🎧 **Lid-closed listening** — while a video or Short is playing, closing the lid turns off the panels but keeps audio playing; BananaTube temporarily disables BananaOS lid sleep and restores it when playback stops or the app exits.
- ⏭️ **SponsorBlock** — automatic skipping of community-marked sponsor, self-promotion, interaction, intro, outro, preview and filler segments, with **X / Undo** to replay a skipped range and per-category toggles in Settings.
- ✨ **Community extras** — **Return YouTube Dislike** counts/ratings, **DeArrow** community titles, and a **Hide Shorts** toggle (read-only lookups, off-switches in Settings).
- 🔄 **In-app updates** — Settings › **Updates** checks GitHub Releases, downloads the new version, verifies its SHA-256, installs it and reopens BananaTube automatically. Your account, settings, history, imported data and cache are preserved. *(0.8.0 is the first release with this updater — install 0.8.0 manually once, then update in-app from now on.)*

## Requirements

- **Anbernic RG DS Plus** running **BananaOS 0.8.1** (dual 640×480 panels; tested on this device).
- A microSD card with the Ports folder (`roms/ports` on the first card's data partition).
- Wi-Fi for browsing, streaming and updates. Streams resolve through the built-in fast resolver, with bundled `yt-dlp` + QuickJS as a fallback; no separate install is required.

> The original RG DS is not tested. BananaTube expects two displays and the RG DS Plus touchscreen layout.

## Screenshots

Screenshots are stacked **top screen above bottom screen**. Shorts mode screenshots are shown in the rotated handheld orientation, side by side: **left = top screen**, **right = bottom touchscreen** (each a 480×640 portrait panel).

| | |
|---|---|
| [![Home signed out with Gaming topic selected, unified rows and the bottom dock](docs/img/home.png)](docs/img/home.png) **Home (signed out)** — topic tabs, gaming feed and bottom dock | [![Home signed in showing All plus Recommended and other account shelves](docs/img/home-signedin.png)](docs/img/home-signedin.png) **Home (signed in)** — your All feed plus account shelves |
| [![Search for BananaOS RG DS Plus in the new search screen with results below and selected artwork above](docs/img/search.png)](docs/img/search.png) **Search** — searching “BananaOS RG DS Plus”; results below, selected artwork above | [![Details page for BananaOS makes the RG DS Plus AMAZING with hero art, Play/Like/Save/Download buttons and description](docs/img/details.png)](docs/img/details.png) **Details** — hero art, title, channel, views, RYD likes/dislikes, Play/Like/Save/Download and description |
| [![Now playing BananaOS makes the RG DS Plus AMAZING on the top screen with the new player controls below](docs/img/player.png)](docs/img/player.png) **Now playing** — video on top; title, progress, pause/seek controls and Quality/Speed/Audio only/More tiles below; tabs are Player / Up next / Comments / Info | [![Normal video Comments tab for BananaOS makes the RG DS Plus AMAZING with a thread and loaded replies](docs/img/comments.png)](docs/img/comments.png) **Player › Comments** — replies load only when you tap **View replies** |
| [![You page signed out with sign-in prompt, Import YouTube, History, Library, Downloads, Settings and Quit app rows](docs/img/you.png)](docs/img/you.png) **You** — History, Library, Downloads, Settings, optional sign-in and Takeout import | [![Shorts mode: Anbernic RG DS Plus unboxing Short on the left panel and touch controls with Swap and Home on the right panel](docs/img/shorts.png)](docs/img/shorts.png) **Shorts mode** — rotate the device so the top screen is left and the touchscreen is right; **Home** jumps back to Home |
| [![Kids mode Home showing the BananaTube Kids header, topic tabs and trusted kids channel videos](docs/img/kids-home.png)](docs/img/kids-home.png) **Kids mode** — curated *BananaTube Kids* Home with topic tabs from trusted kids channels; dock keeps Home and You | [![Parent PIN keypad over the Kids Home screen](docs/img/kids-pin.png)](docs/img/kids-pin.png) **Parent PIN** — touch or D-pad keypad protects parent settings and leaving Kids mode |

Screenshots show public YouTube content for demonstration: Search shows results for “BananaOS RG DS Plus”; Details, Now playing and the player Comments tab use the public **“BananaOS makes the RG DS Plus AMAZING”** video (`X4aR10E5akY`) by ChipsActually; the Shorts screenshot shows the public **“Unboxing | Anbernic RG DS Plus | New Super Mario Bros.”** Short (`Q4G1nqnG2Qw`), and the Kids mode screenshots show public videos from trusted kids channels (Super Simple Songs, CoComelon and related channels). Public comments and replies belong to their authors. All video titles, thumbnails, comments and trademarks belong to their creators. The Shorts screenshot is shown in the rotated handheld orientation: **left = top screen**, **right = bottom touchscreen** (each a 480×640 portrait panel). The signed-in Home screenshot shows no profile or account details.

## Install

**First time?** Install **0.8.0 or later** by hand once; from then on BananaTube offers updates itself (see [Updating](#updating)).

1. Download the latest **`BananaTube-<version>-aarch64.zip`** from [**Releases**](https://github.com/richarddoo/BananaTube/releases/latest) (and the matching `.sha256` file).
   - Verify the download (optional but recommended): compare the SHA-256 of the ZIP with the value in the `.sha256` file or on the release page.
2. **Prefer transferring over the network if you can.** BananaOS 0.8.0 currently has a known SD-card issue, so copying the ZIP over Wi-Fi (BananaOS's SMB share or SFTP) instead of removing the card is safer. If you do use a card reader, power the handheld off completely first.
3. Put the ZIP's contents into **`roms/ports`** on the first card's data partition. You should end up with:
   ```
   roms/ports/BananaTube.sh
   roms/ports/BananaTube/
   roms/ports/media/box/BananaTube.png
   ```
   If `media/` already exists (from other ports), merge it.
4. On the handheld, reopen the **Ports** shelf and select **BananaTube**.

Full step-by-step instructions, updating from older versions, verification commands and uninstall notes: [**docs/INSTALL.md**](docs/INSTALL.md).

## Updating

Starting with **0.8.0**, you do not need to visit GitHub again to update:

1. Connect the handheld to Wi-Fi.
2. Open **Settings › Updates** — press **L3** (or **You › Settings**), then **L/R** until the **Updates** tab is selected. BananaTube also checks quietly on launch.
3. If a newer release exists, choose **Download & install**. The download is verified against the release's published SHA-256.
4. Choose **Restart & update**. BananaTube exits, installs the update, and reopens on the new version automatically. If you just quit instead, the staged update is applied the next time you open BananaTube.

Updates only replace the app files in `roms/ports/BananaTube/` (plus `BananaTube.sh` and the shelf picture). Your account, settings, history and cache in `/data/home/.config/bananatube/` are never touched. If an update fails or fails verification, nothing is changed and the current version starts normally.

Manual fallback: download the latest ZIP and replace the files as in [Install](#install). More details and release-channel notes: [**docs/UPDATES.md**](docs/UPDATES.md).

## Controls at a glance

Every screen works with **buttons and touch**; browsing screens list the active controls at the bottom of the top screen, while the player shows small button badges on its controls (no hint footer).

| Button | Action |
|---|---|
| **A** | Select / open / play / pause / type |
| **B** | Back / delete / stop playback / cancel |
| **X** | Search (browse) · Shift (keyboard) · Undo SponsorBlock skip (player) |
| **Y** | Refresh (Home and browsing) · Options sheet on Quality (player) · submit (keyboard/search) |
| **START** | Play selected video |
| **D-pad / stick** | Move selection; **Left/Right** on Home switches tabs (the strip auto-scrolls and keeps the next category peeking on the right); **Up/Down** in lists |
| **L / R** | Browse: **L** opens Library from Home, **L/R** switch Settings tabs · Player: **L** toggles Audio-only, **R** cycles Player / Up next / Comments / Info · Shorts mode: **L/R** step between Shorts (or scroll comments) |
| **L3** | Settings from anywhere (asks for the parent PIN in Kids mode) |
| **L2 / R2** | Player: −30 s / +30 s (Comments tab: scroll a page) · Kids categories picker: move selected category earlier/later |
| **SELECT** | Quit BananaTube |

**While playing:** **A** pause/resume · **B** close video · **Left/Right** ±10 s · **L2/R2** ±30 s · **Y** Options sheet on Quality · **X** undo last skip/seek · **L** audio-only · **R** or touch to switch Player / Up next / Comments / Info tabs · **More** or **Quality**/**Speed** tiles open the **Options** sheet (Quit app, App settings, Done, Quality, Speed, Picture Fit/Fill, Volume; D-pad moves the white focus outline, **A** selects, **B** closes without stopping) · **L3** settings. Unplugging wired earphones or losing Bluetooth headphones pauses playback automatically and shows the yellow **Headphones unplugged. Press A to resume.** message (video, music/audio-only and Shorts); reconnecting or plugging headphones in moves audio to them without pausing. The play/pause icon reflects the real state, seeks clamp at 0:00 and the video end, and an idle screen (#070707, dim title, thin progress bar, time) appears after 8 s of playback on the Player tab with no input — the first touch only wakes it, while physical buttons wake and act. On the **Options** sheet's Picture row choose **Fit** (default for every new video) or **Fill** to change how the video fills the top screen (works with any video ratio; 4:3 videos fill the 4:3 top screen naturally). Touch the progress bar or the on-screen buttons, and drag the Info/Up next/Comment lists with a finger. In **Comments**, tap **View N replies** to fetch that reply thread; tap **Load more comments** (or scroll to the bottom) for older comments. On **Home**, drag the category strip sideways with a finger to reveal more tabs, then tap a chip to switch; a short touch without dragging is treated as a tap. On any Home tab, pull down on the video list (or tab strip) to refresh the current category — a spinner shows while it refreshes — or press **Y**; the same works on **For You**, every personal or generic topic, **Recent**, signed-in shelves and Kids Home.

**Shorts mode:** from Home open the **Shorts** dock button (between Home and Subscriptions) or press **R**, then rotate the handheld 90° counter-clockwise. On the right touchscreen, swipe **up** for the next Short and **down** for the previous one, or use the large on-screen **Next Short / Previous Short** buttons; tap **Comments** for the scrollable read-only comment view (**Back** returns to the Short, **Home** exits to Home), **Pause/Play**, or **Home** (top right) to jump straight back to Home. With buttons the D-pad follows the rotated screen layout: screen **Up/Left** previous, **Down/Right** next; **A/START** pause, **X** comments, **B** back/exit, **Y** retry after an error, **L/R** previous/next (or scroll comments: **Up/Down** = scroll, **A/Y** = load more, **B/X** = close).

**Kids mode:** Home becomes **BananaTube Kids** with **Recommended** plus the parent-selected category tabs from trusted kids channels, and the dock keeps only **Home** and **You**. The category strip supports **Left/Right** auto-scroll, finger dragging and tap, and shows a small right-edge arrow until you reach the end. Parents choose and reorder the tabs in **Settings › Kids › Kids Home categories** by dragging the 3-line handle beside each category (or with **L2/R2**); the order is remembered for Kids Home. **L3**, **You › Parent controls** and **You › Exit Kids mode** ask for the parent PIN; use the touch keypad or move with the D-pad and press **A**, **B** cancels. When Search is allowed it only returns trusted kids videos; when off, the Search box is hidden and **X** does nothing. To leave Kids mode, enter the PIN in **You › Exit Kids mode** or in **Settings › Kids**.

The full control reference, keyboard layers, settings and account notes are in the [**User guide**](docs/USER_GUIDE.md).

## Account sign-in (optional)

BananaTube works signed out. Signing in adds your personalised YouTube home feed and account features; it is **opt-in** and uses YouTube's TV device-code OAuth flow:

1. **Settings › Account › Sign in with Google** shows a one-time code.
2. On your phone or computer, open `google.com/device` and enter the code.
3. Approve access for YouTube. BananaTube never sees or asks for your Google password.

Please read before signing in:

- **Unofficial client risk.** BananaTube is not affiliated with or endorsed by Google or YouTube. Signing in with an unofficial TV client is not sanctioned by YouTube and could put your account at risk. Only sign in if you accept that risk. You can sign out at any time or revoke access at `myaccount.google.com/security`.
- **Token storage.** The refresh token is stored locally in `/data/home/.config/bananatube/account.conf`. It is never written to logs or sent anywhere except Google/YouTube endpoints. On BananaOS, `/data` is an exFAT partition with open file permissions (`fmask=0000`), so the file is not protected from other apps on the device — **sign out before handing the handheld to someone else**. Signing out removes the file and requests revocation.
- **Playback stays anonymous.** Stream extraction runs through the built-in resolver (or bundled `yt-dlp` + QuickJS fallback) without your cookies. While signed in, watch-history reporting sends progress for the video or Short you are playing (toggle off under **Settings › Features › Save watch history**). In **Kids mode**, watch-history reporting and normal local history stay off, and account features are hidden even if you are signed in; only the separate `kids_history.tsv` activity file personalises Kids Home.

## Privacy and third-party services

- **No analytics or tracking in BananaTube itself.** BananaTube talks to YouTube/Google (for feeds, metadata, stream URLs and optional account features), GitHub (for in-app updates) and — unless you turn them off in Settings — these read-only community services:
  - **SponsorBlock** (`sponsor.ajay.app`) — a SHA-256 prefix of the video ID is sent to look up skip segments.
  - **Return YouTube Dislike** (`returnyoutubedislikeapi.com`) — the video ID is sent to fetch like/dislike counts.
  - **DeArrow** (`sponsor.ajay.app`) — a SHA-256 prefix of the video ID is sent to fetch community titles.
- **Local logs** in `/data/home/.config/bananatube/log.txt` record video IDs, comment counts/timing and troubleshooting events used for diagnostics (search text, titles and comment text are not logged). Review or delete logs before sharing them in a public issue.
- **Local Takeout import.** Imported channels and watch history stay in `/data/home/.config/bananatube/` (`imported_subs.tsv`, `imported_history.tsv`, with local picks in `recommended.tsv` and per-topic picks in `home_topics.tsv`); public upload feeds and watch-next/recent-search responses are cached there briefly (`rss_cache.json`, `related_cache.json`) to speed up refreshes; the upload page runs on your local Wi-Fi only while the Import screen is open (one upload at a time, 48 MB cap) and stops when you leave Import or the app exits. Building For You makes anonymous HTTPS requests to YouTube using watched/liked/saved video IDs, subscribed channel IDs, the channel IDs of recently watched channels and topic keywords derived from imported titles (for watch-next lists, recent topic searches and public channel upload feeds); no account token is used. Clearing imported data removes those files and recommendations but keeps `history.tsv` (videos you played on this device).
- **Comment and Shorts data.** When signed in, the Shorts feed uses YouTube's authenticated TVHTML5 reel sequence for your account (Bearer token, HTTPS only, redirects refused), with the anonymous TV/IOS sequence as fallback when signed out or if the personal feed fails. Signed out, a rotating local-history/imported subscription video ID is used only to seed that anonymous Shorts sequence; the prefetch resolver and comments/reply threads use anonymous public YouTube endpoints with no account token; watch-history reporting for watched Shorts uses the same opt-in path as normal videos. Comments and reply threads only fetch a thread when you open it; reply threads are fetched only when you tap **View N replies**. Comments are cached in memory only for the session (bounded by count and thread limits). Shorts mode keeps the latest ~100 comments per Short and up to ~30 replies per thread in memory.
- **Shorts prefetch cache.** To make swipes instant, upcoming Shorts (short clips, capped at ~12 MiB video + 4 MiB audio, 72 MiB total, and skipped for clips longer than 120 s) are resolved in parallel; their small audio tracks are fetched first and stored with the rest in 1 MiB HTTPS Range chunks under `/data/home/.config/bananatube/cache/shorts/`, which is deleted when you leave Shorts mode or quit. Downloads pause during rapid swipes so the selected Short gets full bandwidth; partial/cancelled files are removed immediately.
- **Anonymous resolver cache.** The fast resolver stores an anonymous YouTube visitor ID (and no account data) in `/data/home/.config/bananatube/cache/yt_visitor.json` so repeat plays start quickly.
- **Kids mode privacy.** Kids Home and allowed Kids Search use anonymous YouTube requests only: channel upload feeds, topic searches and watch-next links filtered to the app's trusted kids channels. The parent PIN is stored in `settings.conf` as a salted hash (never the PIN itself and never in logs). Kids playback does not write normal `history.tsv` and does not report watch history to YouTube or a signed-in account; a small separate local Kids activity file (`kids_history.tsv`) is used only to personalise Kids Home and can be cleared with **Clear activity** in the Kids categories page. Return YouTube Dislike and DeArrow extras are hidden while Kids mode is on (SponsorBlock skips continue to work). Kids mode is an app-level control: anyone with file access to `settings.conf` can reset it. The full privacy notes are in the [security audit](docs/SECURITY_AUDIT.md).
- Bundled tools and libraries keep their own licences; see [**THIRD_PARTY_NOTICES.md**](THIRD_PARTY_NOTICES.md) and the full [security audit](docs/SECURITY_AUDIT.md).

## Help & troubleshooting

- **No video / extraction fails:** check Wi-Fi, try the other quality in **Y**, and check **Settings › Updates** for a newer release (YouTube changes often and updates ship a refreshed resolver and `yt-dlp` when needed). Open **Info** or **Details** to see errors.
- **Update fails:** make sure Wi-Fi is on and the battery is not flat; try **Check again**. A failed or mismatched download is discarded and never replaces a working version. As a last resort, install the latest ZIP manually.
- **App starts on the wrong screen / display issues:** make sure BananaTube is launched from the Ports shelf (not directly over SSH) on a dual-screen RG DS Plus.
- **Forgot the parent PIN / Kids mode is locked:** BananaTube cannot recover the PIN because only a salted hash is stored. With SSH or file access, back up `/data/home/.config/bananatube/settings.conf` and remove the `kids_mode`, `parent_pin_salt` and `parent_pin_hash` lines; Kids mode turns off on the next launch. Kids mode is an app-level lock, not device encryption.
- **Want to report a bug?** Open an [issue](https://github.com/richarddoo/BananaTube/issues) with the version (Settings › Updates), what you did, and the relevant lines of `/data/home/.config/bananatube/log.txt`. Remove anything personal first.
- **Uninstall:** delete `roms/ports/BananaTube.sh`, the `roms/ports/BananaTube/` folder and `roms/ports/media/box/BananaTube.png`. Optionally delete `/data/home/.config/bananatube/` (this removes your saved account token, settings and history — sign out first if you want the token revoked).

More help: [**User guide**](docs/USER_GUIDE.md#troubleshooting) · [**Install guide**](docs/INSTALL.md) · [**Update guide**](docs/UPDATES.md).

## Disclaimers

- BananaTube is an independent, unofficial open-source project. It is **not affiliated with, endorsed by, or sponsored by** Google, YouTube, Anbernic or the BananaOS team. "YouTube" is a trademark of Google LLC.
- You are responsible for complying with YouTube's Terms of Service and the copyright laws in your country. BananaTube does not host or redistribute videos; it streams them using the same public endpoints a browser does. SponsorBlock, Return YouTube Dislike and DeArrow data are community contributions under their own licences (see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
- **No warranty.** BananaTube is provided "as is", without warranty of any kind. Use it at your own risk; the authors are not responsible for account restrictions, data loss, device issues or anything else arising from its use. This is a hobby project and features may break when YouTube changes.

## Credits and licence

- Built by [richarddoo](https://github.com/richarddoo), with thanks to [tonywei92](https://github.com/tonywei92) for [Banana Player](https://github.com/tonywei92/banana-player) (whose dual-screen mpv/SDL patterns and launcher conventions inspired parts of BananaTube), and to the [BananaOS / BananaLinux](https://github.com/JorreFog/BananaLinux) community.
- Powered by [SDL2](https://libsdl.org), [SDL_ttf](https://github.com/libsdl-org/SDL_ttf), [SDL_image](https://github.com/libsdl-org/SDL_image), [libmpv](https://mpv.io) / [FFmpeg](https://ffmpeg.org) / [libass](https://github.com/libass/libass) / [libplacebo](https://code.videolan.org/videolan/libplacebo), [libcurl](https://curl.se), [yt-dlp](https://github.com/yt-dlp/yt-dlp) and [QuickJS-ng](https://github.com/quickjs-ng/quickjs). Font: [Inter](https://rsms.me/inter/).
- BananaTube's own code is [MIT licensed](LICENSE) © 2026 richarddoo. Bundled third-party components keep their own licences; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Developer docs

- [docs/INSTALL.md](docs/INSTALL.md) — manual install, upgrading, uninstall
- [docs/UPDATES.md](docs/UPDATES.md) — in-app updater, manual updates, release requirements
- [docs/USER_GUIDE.md](docs/USER_GUIDE.md) — every screen, control, setting and troubleshooting tip
- [docs/BUILDING.md](docs/BUILDING.md) — architecture, build pipeline and how to publish a release
- [docs/SECURITY_AUDIT.md](docs/SECURITY_AUDIT.md) — security review, residual risks and privacy notes
- [SECURITY.md](SECURITY.md) — how to report a security problem
