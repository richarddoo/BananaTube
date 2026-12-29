# Building and releasing BananaTube

This document is for contributors and maintainers. Users only need [INSTALL.md](INSTALL.md) and
[UPDATES.md](UPDATES.md).

## How BananaTube works

```
        top panel (640×480 logical, 1024×768 output)                bottom panel (640×480)
   ┌───────────────────────────────────────────────┐        ┌────────────────────────────────────┐
   │ SDL2 OpenGL ES 2.0 window (gTop)               │        │ SDL2 window + SDL_Renderer          │
   │  • video: libmpv render API (OpenGL)          │        │  • UI: lists, cards, keyboard, HUD  │
   │  • browse: artwork texture + hint overlay     │        │  • touch (evdev) + SDL GameController│
   └───────────────────────────────────────────────┘        └────────────────────────────────────┘
                ▲                                                           ▲
                │ libmpv ── http_stream.cpp (curl Range callback, bthttps://)│
                │            ▲
                │            │ stream URLs (HTTPS)
- **Pairing with the video service**
                │      extractor.cpp ── posix_spawn: /usr/bin/python3 tools/extract_fast.py
                │                                           ├─ visionOS InnerTube player API (~1 s, cached visitor)
                │                                           └─ fallback: yt-dlp + QuickJS tools/qjs
                └── topgl.cpp (GLES2 texture/overlay shader)
```

- **Language / UI:** C++17, SDL2, SDL2_ttf (Inter Regular/Bold), SDL_image (thumbnails), system libcurl,
  OpenSSL via system libs for HTTPS, libmpv (FFmpeg/LGPL build) bundled in `BananaTube/lib`.
- **Panels:** SDL2 KMSDRM gives one window per display; `launch.sh` sets `SDL_KMSDRM_FIRST` to the top
  connector (`BANANA_TOP`, default `DSI-2`), removes `/run/banana/panel-off` and lights the bottom backlight so
  bananad does not darken it on wake/lid-open.
- **State:** `${XDG_CONFIG_HOME:-/data/home/.config}/bananatube/`. The app never stores user state inside the
  app folder, so updates can replace `BananaTube/` safely.

### Source map

| Path | Purpose |
|---|---|
| `src/main.cpp` | App states, dual-screen UI (Home, Search, Details, Channel, Subscriptions, You, History, Library, Playlist, Downloads, Import, player, Settings, Updates, Kids categories/feed), shared unified video rows and swipe actions/toasts, Music visualizer (64 rounded pill bars from a `showfreqs` FBO, bright thumbnail-derived palette), input, drawing, local history/library/profile views, autotest hooks |
| `src/player_ui.h`, `src/search_ui.h`, `src/details_ui.h`, `src/settings_ui.h`, `src/shorts_ui.h` | Pure UI geometry/interaction rule headers for the redesigned player, Search, Details, Settings and Shorts screens; shared with host tests |
| `src/youtube.{h,cpp}` | InnerTube metadata client (WEB for search/details/channels; TVHTML5 Bearer for Home/account feeds), continuation paging, parsing, limits |
| `src/auth.{h,cpp}` | Opt-in Google TV device-code OAuth, token storage/refresh/revoke (`account.conf`) |
| `src/watchtrack.{h,cpp}` | Signed-in watch-history reporting via TVHTML5 playbackTracking URLs (strict `*.youtube.com` validation on stats hosts) |
| `src/downloads.{h,cpp}` | Local offline downloads: per-download quality/kind (`Video` 360p/480p/720p or audio-only `Music`), separate video/audio files in the state folder (`downloads/` for videos, `downloads/music/` for M4A audio), HTTPS Range chunks with size/free-space caps, atomic `.part` files, progress/cancel/delete, `downloads.tsv` index (quality 0 = Music, backward-compatible with existing video rows) |
| `src/lidsleep.{h,cpp}` | Lid-sleep guard while playing: writes `lid-restore` note and edits `/data/banana/bananad.conf` only, restores on stop/crash/exit, pokes bananad; lid-switch polling and backlight relight helper |
| `src/localprofile.{h,cpp}` | Local profile: `imported_subs.tsv` (sorted), `imported_history.tsv` plus signed-in account sync into `account_subs.tsv`/`account_history.tsv` via a dedicated TVHTML5 `YouTubeService` worker (FEchannels + paged FEhistory, paused in Kids mode, purged on sign-out/signed-out start); `recommended.tsv`, `home_topics.tsv`, `subscription_feed.tsv`; upload-helper lifecycle, status polling, merge/clear, For You worker (`recommend --account` when signed in) |
| `src/kidsfeed.{h,cpp}` | Kids Home feed helper lifecycle: writes the anonymous request JSON (trusted channel whitelist, categories/buckets incl. `searchOnly`, nonce), spawns `tools/kids_feed.py` with timeout/cancel, logs helper latency, parses and atomically consumes the temporary `kids_feed.tsv` result |
| `src/fast_resolver.{h,cpp}` | Persistent in-process native YouTube resolver for normal videos and the current Short: visionOS InnerTube player request, anonymous iOS-producer fallback, cookie jar, cached visitor ID, concurrent URL probe and iOS/kid fallback; one worker thread reusing its HTTPS connection |
| `src/extractor.{h,cpp}` | Resolver wrapper: native fast job, Python fast resolver subprocess and yt-dlp fallback (`posix_spawn`, no shell), output parsing, timeouts; optional portrait/Shorts format tier; background downloads stay on the isolated Python path |
| `src/http_stream.{h,cpp}` | mpv custom stream callback `bthttps://` (256 KiB curl Range requests, HTTPS only) |
| `src/player.{h,cpp}` | libmpv wrapper, hardened options, render API (video rotation/local paths/loop for Shorts, Fit/Fill `panscan` sizing, Music visualizer `lavfi-complex`/`showfreqs` analysis graph); external audio attached per-file via `loadfile` options so sound and video start together |
| `src/shorts.{h,cpp}` | Shorts mode services: signed-in TVHTML5 Shorts feed with anonymous fallback + early first-item publish, signed-out seed from local profile (not inserted as an item; generic fallback), rotated-UI D-pad mapping, in-process fast prefetch resolver plus three parallel prefetch workers, audio-first prefetch + bounded video download (1 MiB HTTPS Range chunks, priority order, downloads paused during swipes, cancel/evict/cleanup), read-only comments + on-demand reply threads (bounded in-memory cache) |
| `src/thumbs.{h,cpp}` | Background thumbnail download/decode/cache |
| `src/sponsorblock.{h,cpp}`, `src/extras.{h,cpp}` | SponsorBlock skip engine + RYD/DeArrow read-only clients |
| `src/updater.{h,cpp}` | In-app update check/download/SHA-256 verification/staging; sets exit code 42 for restart |
| `src/sha256.h` | SHA-256 helpers used by the updater |
| `src/icons.{h,cpp}` | Supersampled vector icons/logo badge + anti-aliased rounded rect/circle/texture primitives |
| `src/topgl.{h,cpp}` | GLES2 renderer for top-screen artwork + hint overlay |
| `src/touch.{h,cpp}`, `src/common.h`, `src/json_min.h` | Evdev touch reader, helpers, DFSR JSON parser |
| `packaging/launch.sh` | Ports launcher; applies staged updates via a `mktemp` helper copy; lights the bottom backlight and removes `/run/banana/panel-off` so bananad cannot darken it on wake/lid-open; crash-safe `lid_restore` restricted to `/data/banana/bananad.conf` |
| `packaging/apply-update.py` | Validates/extracts/swaps a staged update ZIP, logs to `update.log`, restarts `launch.sh` |
| `packaging/extract_fast.py` | Fast anonymous InnerTube resolver (Python stdlib, cached visitor ID): visionOS player client, with anonymous iOS producer fallback for made-for-kids videos; validates stream URLs, HTTPS-only redirects, bounded gzip/response caps |
| `packaging/import_tool.py` | Local profile helper (Python stdlib): temporary Wi-Fi Takeout upload page/parser (token+Host/Origin checks, ZIP/CSV/JSON/streamed-HTML limits), anonymous For You builder (concurrent Next/RSS requests, gzip, no account token); `recommend <stateDir> --account` also merges local `account_subs.tsv`/`account_history.tsv` into the same model; its `kids` CLI mode delegates to `kids_feed.py` for compatibility |
| `packaging/kids_feed.py` | Standalone minimal-import anonymous Kids Home feed helper: app-supplied trusted channels/categories, local `kids_history.tsv`, up to 8 concurrent channel browse/topic search/watch-next sources (plus 2 related seeds), 4 s HTTP timeout with one retry and 4 s overall deadline, strict channel/duration/Short filtering, search-only buckets for Bluey clips, diversity quotas and nonce rotation |
| `packaging/BananaTube.sh`, `packaging/BananaTube-icon.png` | Ports entry script and 256×256 BananaOS shelf icon |
| `tools/build/*.py` | Cross-compile (`build_app.py`), package (`assemble.py`), fetch tools/headers/dev libs |

## Cross-compiling the bundle

The release ZIP is cross-compiled on Windows with **Zig 0.17.1** (`zig c++ -target aarch64-linux-gnu.2.38`).
The runtime libraries shipped in `BananaTube/lib` are the minimal closure used by libmpv, taken from the
[Banana Player 0.9.12](https://github.com/tonywei92/banana-player/releases/tag/v0.9.12) release bundle.

1. **Prepare a build directory** outside the repo and point `BT_BUILD_DIR` at it. The scripts expect:

   ```
   $BT_BUILD_DIR/
     zig/zig.exe                      Zig 0.17.1 (fetch_tools.py downloads a pinned copy)
     sysroot/usr/include/...          aarch64 Debian headers (SDL2, SDL2_ttf, SDL2_image, mpv, curl, ...)
     sysroot_device/libcurl.so.4      link-time libraries / soname stubs
     sysroot_device/libSDL2_image-2.0.so.0
     bp-release/BananaPlayer/         extracted BananaPlayer-0.9.12-aarch64.zip
     yt-dlp                           pinned 2026.12.12 zipimport (fetch_tools.py)
     qjs-linux-aarch64                pinned QuickJS-ng 0.18.0 (fetch_tools.py)
     out/                             build output (created)
   ```

   `tools/build/fetch_tools.py` downloads Zig, yt-dlp and QuickJS (all SHA-256 pinned).
   `tools/build/get_headers.py` / `resolve_debs.py` / `fix_libs.py` are the helper scripts used to collect
   Debian bookworm headers and link stubs; they expect `$BT_BUILD_DIR/Packages.xz` and internet access.

2. **Build and package** from the repository root:

   ```sh
   export BT_BUILD_DIR=/path/to/bt-build
   python tools/build/build_app.py
   python tools/build/assemble.py
   ```

   On Windows PowerShell:

   ```powershell
   $env:BT_BUILD_DIR = "C:\path\to\bt-build"
   python tools\build\build_app.py
   python tools\build\assemble.py
   ```

   Outputs:
   - `$BT_BUILD_DIR/out/bananatube` — the stripped aarch64 binary
   - `$BT_BUILD_DIR/out/BananaTube-<version>-aarch64.zip` — installable Ports bundle with:
     - `BananaTube.sh`, `media/box/BananaTube.png`
     - `BananaTube/{VERSION,launch.sh,bin/bananatube,lib/*.so*,share/bananatube/{fonts,licenses},tools/{extract_fast.py,yt-dlp,qjs,apply-update.py}}`

3. `build_app.py` reads the project root from its own location (`tools/build/` → repository root); set
   `BT_PROJECT_DIR` only if you run a copy of the script from somewhere else. `assemble.py` writes `VERSION`
   and names the ZIP using the version strings hard-coded in `tools/build/assemble.py`; keep them in sync with
   `BT_VERSION` in `src/main.cpp`. `packaging/BananaTube-icon.png` is copied automatically to
   `media/box/BananaTube.png`.

4. **Checksum** for release (GitHub release asset):

   ```sh
   sha256sum BananaTube-<version>-aarch64.zip > BananaTube-<version>-aarch64.zip.sha256
   ```

   The updater expects the file content to start with the 64-hex SHA-256 (the standard `sha256sum` format).

### Build dependencies on the handheld

- `/usr/bin/python3` (BananaOS provides it; used by `extract_fast.py`, `yt-dlp` fallback, `import_tool.py` and `apply-update.py`)
- System SDL2 / SDL2_ttf / SDL2_image (with BananaOS's `SDL_KMSDRM_FIRST` patch), ALSA, OpenSSL, libcurl,
  FreeType, Mesa/EGL/GLES

### Development and test hooks

- The optional `autotest.conf` in the state folder is **inert unless** `BT_AUTOTEST=1` is set in the
  environment. `launch.sh` does not set it in normal builds. With both present it can script a start page
  (`startpage=home|search|input|details|channel|url|subs|history|library|playlist|you|settings|...`), query, video, settings `tab=features|account|updates|kids`,
  `uiactions=<ms>:<action>,...` (`tap:x:y`, `swipe:x1:y1:x2:y2`, `button:<name>`, `pin:<digits>`, `pinclear`, `pinback`, `pincancel` for Home strip, Kids mode
  and parent-PIN tests),
  `more=1` to auto-load one continuation page on list tests, playback actions
  (`actions=<ms>:refresh|pause|tab1|...`, plus `ui:<action>` to run a `uiactions` tap/swipe/button timed
  from file-loaded — e.g. `6000:ui:button:right`), and updater tests:
  - `update=download` — when a newer release is available, download and stage it (then inspect `update/`).
  - `update=install` — download, stage, and exit with code 42 so `launch.sh` applies it and restarts.
- Pure player-screen rules live in `src/player_ui.h` and have host-side unit tests: run
  `python tests/run_player_ui_tests.py` (it uses zig from `BT_BUILD_DIR`, or zig/g++/clang++ on PATH).
- `BT_DEBUG=1` adds verbose logs (including `http_stream` range diagnostics; account tokens are never
  logged). `BT_MPV_LOG=info` raises mpv's log level.

- Screenshots in `docs/img/` are limited to the screens shown in README (`home.png`, `home-signedin.png`,
  `search.png`, `details.png`, `player.png`, `comments.png`, `you.png`, `shorts.png`, `kids-home.png`,
  `kids-pin.png`). They were captured from the device framebuffer with `startpage=...` autotest pages
  plus a normal signed-in Home capture; the Search screenshot uses “BananaOS RG DS Plus” results. Details,
  Now playing and Comments use the public **“BananaOS makes the RG DS Plus AMAZING”** video
  (`X4aR10E5akY`) by ChipsActually, and Shorts uses the public **“Unboxing | Anbernic RG DS Plus | New
  Super Mario Bros.”** Short (`Q4G1nqnG2Qw`). Kids mode screenshots (`kids-home.png`, `kids-pin.png`) use
  public videos from trusted kids channels (Super Simple Songs/CoComelon) captured with a temporary
  signed-out state folder. Because raw DRM framebuffer reads (`drmpeek`) during live GL video swaps pick up
  scanline/tearing artifacts, the top-screen video frame for video and Shorts screenshots is captured
  while the player is paused (the bottom UI frame is captured while playing). The signed-out `you.png`
  and `details.png` screenshots (showing Import YouTube and Download controls) were refreshed for the
  0.9.6 layout. For **0.9.8** the four visibly changed screens were refreshed on the device from a fresh
  temporary state (signed-out `home.png`, `kids-home.png` showing Recommended first, `player.png` showing
  the three-row Controls page with Fit | Fill) and the signed-in `home-signedin.png` was refreshed from
  the normal signed-in Home (no account details in frame; real account/settings/history/library/downloads
  hashes verified unchanged); screens that did not visibly change were left as-is. For **0.9.9** the one
  visibly changed README screen was refreshed on the device from a temporary Kids state: `kids-home.png`
  now shows the tiny right-edge arrow on the category strip when more categories remain to the right. No
  new screenshots were added; the other README screens were unchanged. For **0.9.10** no repository
  screenshots were changed; the pull-to-refresh/loading spinner, personalized signed-out topics and
  headphone-disconnect pause were verified with temporary captures outside the repo and documented in
  the controls/user guide. For **0.9.11** all ten README screenshots were refreshed on the device for the
  current UI (native-resolver build, Search/Details/Shorts/Kids redesigns, unified rows and icon-only
  swipe actions with toasts): the signed-in `home-signedin.png` was captured from a temporary state copy of
  the real signed-in profile with no account/profile details in frame (real account, settings, history,
  library and downloads files verified unchanged), while the other screens used temporary signed-out/Kids
  states. Player/Comments top video frames are clean paused frames and bottom frames show the current
  controls; Shorts uses a clean playing frame and is rotated/composed side by side (left = top screen,
  right = bottom touchscreen). For **0.9.12** the signed-in `home-signedin.png` was refreshed from a
  temporary state copy of the signed-in profile after the account profile build completed, showing **For
  You** and its algorithm-generated personal topic tabs with no profile/account details in frame; the
  real account, settings, history, library, downloads and imported files were verified unchanged.
  Landscape screenshots are composed vertically (top screen above bottom screen, 640×960); Shorts
  screenshots are composed in the rotated orientation side by side (left = top panel, right = bottom panel,
  each 480×640, canvas 960×640), showing the **Home** header button on the touchscreen. Signed-out
  screenshots are captured with a temporary `XDG_CONFIG_HOME` state folder so the real account token is
  never moved or read.


### Kids feed helper

`packaging/kids_feed.py <stateDir> <request.json> <out.tsv>` (also reachable as `packaging/import_tool.py
kids <stateDir> <request.json> <out.tsv>`) builds one anonymous Kids Home feed page. It is a standalone helper
with minimal imports so device startup is fast; the C++ `KidsFeedService` manages the process and cleans up
its temporary files. The request JSON contains `level`, `mode` (`recommended` or `category`), `category`,
`nonce`, `limit`, `allowed` (trusted channel IDs for the active level) and `categories` (`id`, `name`,
`buckets` with `label`, `channels`, optional `queries` and optional `searchOnly`). A `searchOnly` bucket does
not fetch direct channel uploads; it runs its queries and filters results to the bucket's channel list (used
for Bluey clips from official Bluey/ABC Kids/CBeebies since the official channel's upload feed is empty).

The helper reads local `kids_history.tsv` for the same level (recency/completion affinity, watched video
penalties, watch-next seeds), fetches up to 8 channel upload feeds / topic searches plus up to 2 related
lists over anonymous HTTPS InnerTube WEB requests. Each source runs in a daemon thread; every request has a
4 s timeout with one 0.15 s retry, and the whole fetch has a 4 s deadline so a stalled source cannot hold the
feed open. Partial results are used when other sources succeed; if every source fails the helper exits
non-zero so the app shows a load error instead of an empty category. Every item must match the app-supplied
channel whitelist with a valid non-live duration and no `#short`; output is balanced across
categories/buckets/channels with quotas, round-robin and nonce rotation (including category bucket order).
It writes TSV columns `videoId, title, channel, channelId, duration, views, published, category_id,
group_label` atomically to `<out.tsv>`. The app validates every returned item against the whitelist again,
caches non-empty tab feeds in memory for 5 minutes (tab switches are instant; **Y** triggers a fresh load)
and discards the request/result/log files when the helper finishes, cancels or exits.
## Release checklist

1. Bump **both**:
   - `#define BT_VERSION "X.Y.Z"` in `src/main.cpp`
   - `open(...'VERSION'...).write('X.Y.Z\n')` and `BananaTube-X.Y.Z-aarch64.zip` in `tools/build/assemble.py`
2. Update README/docs if behavior or version references changed.
3. Rebuild `build_app.py` + `assemble.py`, compute the ZIP SHA-256, verify:
   `unzip -l` shows `BananaTube/tools/apply-update.py`, `BananaTube/launch.sh`, `media/box/BananaTube.png`;
   no state, logs, account or screenshots inside.
4. Smoke test on an RG DS Plus (or at least confirm launch/home/updates check). Test an actual in-app update
   from the previous release when the updater or launcher changed.
5. Commit and push to `main`, then publish a GitHub Release:
   - tag `vX.Y.Z`, title `X.Y.Z` (or `vX.Y.Z`)
   - **not** a draft, **not** a pre-release (otherwise `/releases/latest` skips it)
   - release notes: what changed and install/update notes
   - upload `BananaTube-X.Y.Z-aarch64.zip` and `BananaTube-X.Y.Z-aarch64.zip.sha256`
6. Verify from a device on the previous version: **Settings › Updates** should report the new release,
   download it, verify, restart and show the new installed version.

## Security expectations for changes

- Every libcurl handle must keep HTTPS-only protocols (`CURLOPT_PROTOCOLS_STR` /
  `CURLOPT_REDIR_PROTOCOLS_STR "https"`), explicit `CURLOPT_SSL_VERIFYPEER`/`VERIFYHOST`, and no redirects on
  requests that carry a Bearer token.
- Validate video IDs with `btValidVideoId` before using them in cache paths, URLs or headers.
- Never log tokens, auth headers or account secrets. Search queries and titles stay out of logs.
- Keep test hooks gated behind environment variables (`BT_AUTOTEST`, `BT_DEBUG`); never source scripts from
  the writable state directory.
- When adding files to the bundle, update `tools/build/assemble.py` and `THIRD_PARTY_NOTICES.md` as needed.
