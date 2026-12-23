# BananaTube Security Audit — v0.7.4 (pre-public-release)

**Date:** 2026-12-23
**Audited:** BananaTube 0.7.3 (all first-party source under `src/`, launchers under `packaging/`, build scripts under `tools/build/`, and the installable zip)
**Remediated in:** BananaTube 0.7.4 — `dist/BananaTube-0.7.4-aarch64.zip` (16,833,766 bytes, SHA-256 `0c9465b4567c4d2761511ef1ad22f44bcb819fc499e610b90defa287fef11ec6`), binary 969,192 bytes, SHA-256 `b706957d47ad9bd449e8aaf8341e8e8d6c1afb5c7704fd545664c9c327cfdd99`.
**Device tested:** Anbernic RG DS Plus, BananaOS 0.8.1 (2× 640×480, 1 GB RAM, no swap), signed in with the test account.
**Method:** manual review of every first-party source/header/script file (~6,000 lines), complete matrix of every libcurl handle and HTTP header sink, input-to-sink tracing for URLs/IDs/titles/tokens, secret/credential pattern scan of the repository and zip, zip entry/mode inventory, and on-device smoke tests (signed-in Home, playback extraction + stream fetch + watch-history reporting).

---

## 1. Executive summary

No remote code execution, command injection, token-in-URL, or cross-service credential leak was found in BananaTube's own code. The design is unusually conservative for an unofficial YouTube client: OAuth is the opt-in TV device-code flow (no password ever handled), the only bearer-token destinations are Google/YouTube HTTPS endpoints, cache/log/tool paths are local to the state directory, the extractor is spawned with `posix_spawn` (no shell), and libmpv runs with scripts/yt-dlp/input bindings disabled.

The audit did find **one high-value hygiene issue and several medium/low hardening gaps**, all fixed in 0.7.4:

| ID | Severity | Finding | Status |
|---|---|---|---|
| F-01 | **High (local code execution)** | `launch.sh` sourced `test.env` from the writable state directory on every launch | **Fixed** (removed) |
| F-02 | Medium | Release binary acted on `autotest.conf` (test hook) without any opt-in | **Fixed** (requires `BT_AUTOTEST` env) |
| F-03 | Medium | Authenticated API calls allowed redirects and no handle restricted protocols or TLS verification explicitly | **Fixed** (HTTPS-only, TLS verify explicit, auth calls no redirects) |
| F-04 | Medium | Video IDs from remote metadata were only length-checked before use in cache paths and `Referer` headers | **Fixed** (strict `[A-Za-z0-9_-]{11}` validation at every boundary; HTTPS-only stream URLs) |
| F-05 | Low | SponsorBlock UUIDs (remote data) were written verbatim into a pipe/newline-delimited cache file | **Fixed** (sanitized) |
| F-06 | Low | Log injection/forging via newlines in remote titles/errors | **Fixed** (`btLog` flattens CR/LF) |
| F-07 | Low | No restrictive umask for logs/state/cache on filesystems that honour modes | **Fixed** (`umask 077`, state dir `chmod 700`) |
| F-08 | Info | mpv stream wrapper accepted `http://` URLs | **Fixed** (HTTPS only) |
| F-09 | Low (privacy) | Logs stored raw search queries, titles and DeArrow titles | **Fixed** (queries/titles replaced by lengths in logs; video IDs still logged for diagnostics) |

Residual risks that cannot be fixed in application code, or that are release-process decisions, are listed in section 4. The most important one for users is **R-01**: on BananaOS, `/data` is exFAT mounted with `fmask=0000,dmask=0000`, so `account.conf` is world-readable (0777) regardless of the app's `chmod 0600`. The plaintext refresh token should be treated as protected by physical device access only; sign out (which clears the file and requests revocation) on shared or lost devices.

---

## 2. Fixed findings

### F-01 — Launcher sourced a shell file from the state directory (High, local)
**Location:** `packaging/launch.sh` (`[ -f "$LOG_DIR/test.env" ] && . "$LOG_DIR/test.env"`).
**Issue:** A leftover development hook executed arbitrary shell commands as root from `/data/home/.config/bananatube/test.env` at every launch. On BananaOS everything runs as root and `/data/home` is world-writable; any local process or file-sync/save-file tampering could plant `test.env` for persistent code execution in the launcher context.
**Fix:** Removed the sourcing entirely. Also added `umask 077` and `chmod 700` on the state directory before anything is written.
**Verification:** Bundle `launch.sh` SHA-256 `abc73f65…`; `grep` confirms no `test.env` reference; on-device launch succeeded under the new launcher.

### F-02 — Autotest hooks were active without opt-in (Medium)
**Location:** `src/main.cpp` (`autotest.conf` read at startup; `url=`, `autoplay=`, `startpage=`, `signin=`, `actions=`…).
**Issue:** The scripted-test harness could redirect the first screen, autoplay an arbitrary URL, or trigger sign-in from a file in the state folder. It was not remotely reachable, but it is unnecessary attack surface in a public build.
**Fix:** The block is now only read when the `BT_AUTOTEST` environment variable is set (development/test use). Normal and public launches ignore `autotest.conf`.
**Verification:** Normal 0.7.4 launch log shows no `autotest:` line; the playback test used a temporary `BT_AUTOTEST=1` wrapper that was removed afterwards.

### F-03 — Redirect/protocol/TLS policy hardening on every curl handle (Medium, defense-in-depth)
**Locations:** `auth.cpp`, `youtube.cpp`, `thumbs.cpp`, `extras.cpp`, `sponsorblock.cpp`, `watchtrack.cpp`, `http_stream.cpp`.
**Issue:** libcurl defaults verify TLS (and the launcher points at the system CA bundle), but the code did not explicitly pin `CURLOPT_SSL_VERIFYPEER`/`VERIFYHOST`, did not restrict protocols (default allows more than HTTPS), and several calls followed redirects — including the authenticated YouTube TVHTML5 feed request carrying `Authorization: Bearer`. Modern libcurl (device: 8.20.0) strips custom Authorization on cross-host redirects (verified equivalent behaviour on curl 8.23), so this was not directly exploitable; however an HTTPS→HTTP redirect on the same host or a future library change would have been possible.
**Fix:** Every handle now explicitly sets `CURLOPT_SSL_VERIFYPEER=1`, `CURLOPT_SSL_VERIFYHOST=2`, `CURLOPT_PROTOCOLS_STR="https"` and `CURLOPT_REDIR_PROTOCOLS_STR="https"`. Authenticated TVHTML5 requests in `youtube.cpp` additionally set `CURLOPT_FOLLOWLOCATION=0`; OAuth/watch-tracking/stream calls already disabled redirects. Every constant URL in the codebase is HTTPS.

| File | Request | Auth | Redirects after fix | Protocols |
|---|---|---|---|---|
| `auth.cpp` | device code, token, refresh, revoke, accounts_list | only accounts_list (Bearer) | none | HTTPS |
| `youtube.cpp` | search/next/channel (WEB) | no | ≤3, HTTPS only | HTTPS |
| `youtube.cpp` | home/account browse (TVHTML5) | Bearer | **none** | HTTPS |
| `watchtrack.cpp` | homepage STS | no | ≤3, HTTPS only | HTTPS |
| `watchtrack.cpp` | TV player + stats pings | Bearer | none; stats URL host must be `*.youtube.com` / `youtube.com` | HTTPS |
| `extras.cpp` | RYD / DeArrow | no | ≤3, HTTPS only | HTTPS |
| `sponsorblock.cpp` | skipSegments | no | ≤3, HTTPS only | HTTPS |
| `thumbs.cpp` | i.ytimg.com | no | ≤3, HTTPS only | HTTPS |
| `http_stream.cpp` | googlevideo range requests | no | ≤5, HTTPS only | HTTPS |

### F-04 — Video ID validation at every boundary (Medium)
**Locations:** `common.h` (`btValidVideoId`), `youtube.cpp`, `thumbs.cpp`, `extras.cpp`, `sponsorblock.cpp`, `watchtrack.cpp`, `extractor.cpp`, `main.cpp`.
**Issue:** Remote metadata fields (`videoId` from YouTube JSON or yt-dlp output) were previously only checked for `size() == 11` before being interpolated into cache filenames (`cache/thumbs/<id>_mq.jpg`, `cache/extras/<id>.txt`, `cache/sponsorblock/<id>.sbtxt`), RYD URLs, and the watch-tracking `Referer` header. A malicious/compromised metadata value containing `/`, `..`, `?`, CR/LF, etc. could cause path traversal or header/URL parameter injection. (Normal IDs are produced/validated by YouTube parsers, so exploitability required a compromised upstream or a parsing gap.)
**Fix:** Added `btValidVideoId` (`[A-Za-z0-9_-]{11}`) and applied it in every service entry point, cache path builder, extractor output parser and main UI check. The extractor now rejects invalid IDs and non-HTTPS stream URLs; `http_stream` rejects anything but `https://`. SponsorBlock/RYD/DeArrow URLs are built only from validated IDs or SHA-256 hex prefixes.
**Verification:** All size-11 checks now route through `btValidVideoId`; signed-in Home and playback extraction tests passed.

### F-05 — SponsorBlock UUID cache-line sanitization (Low)
**Location:** `sponsorblock.cpp` (`parseResponse`).
**Issue:** `UUID` from the SponsorBlock API was stored with `fprintf("%s")` into a pipe/newline-delimited cache file after only a length cut; embedded `|`, CR/LF or control bytes could inject extra cache records or header-like text.
**Fix:** UUID is filtered to `[A-Za-z0-9_-]` (max 64 chars) before storage. (Cache parsing itself already validated fields and used bounded `fgets`/`sscanf`.)

### F-06 — Log line flattening (Low)
**Location:** `common.h` (`btLog`).
**Issue:** Titles/queries/errors containing bytes `\n`/`\r` could forge additional lines in `log.txt`, confusing logs or tests.
**Fix:** `btLog` replaces CR/LF with spaces after `vsnprintf`.

### F-07 — Private file modes where supported (Low)
**Locations:** `packaging/launch.sh`, `src/main.cpp`.
**Fix:** `umask 077` is set by both the launcher and the app (`main()`), and the launcher runs `chmod 700` on the state directory. Logs, settings, library/history files and cache entries are created owner-only on filesystems that honour POSIX modes. See R-01 for BananaOS's exFAT limitation.

### F-08 — Stream protocol restricted to HTTPS (Info)
**Location:** `http_stream.cpp` (`openCb`, `probeUrl`, `fetchChunk`).
**Fix:** `bthttps://` now only decodes to `https://` URLs and curl is HTTPS-only, so mpv cannot be steered to an HTTP/other-scheme URL through the stream wrapper.

### F-09 — Search queries and titles kept out of logs (Low, privacy)
**Locations:** `main.cpp`, `youtube.cpp`, `extras.cpp`.
**Issue:** `log.txt` previously recorded raw search queries and video/DeArrow titles. On BananaOS the log is world-readable on `/data`.
**Fix:** Search, detail, channel, library-add and DeArrow logs now record lengths/counts instead of raw text or titles (e.g. `ui: search (query_len=42)`, `yt: search (query_len=42) done …`, `ui: details loaded <id> (title_len=36, related=20)`). Video IDs, sign-in state and technical timings remain for diagnosis. `BT_DEBUG`/`BT_AUTOTEST` development output is inert unless the matching environment variable is set.

---

## 3. Controls reviewed and found sound

- **No password handling / device-code OAuth:** sign-in uses Google's TV device-code flow; the one-time code and verification URL are shown on screen, never logged. Refresh token is stored only in `account.conf`; access tokens stay in memory; sign-out clears both and asynchronously calls Google's revocation endpoint. Logs contain only status messages (no tokens, headers, codes or account names).
- **Token routing:** Bearer tokens are only attached to `youtubei.googleapis.com` (Home/account feeds) and `youtube.com` watch-tracking URLs (host allowlist `youtube.com` / `*.youtube.com`, HTTPS forced, no redirects). None of the third-party clients (RYD, DeArrow, SponsorBlock, thumbnails) send account data or cookies.
- **Process execution:** `yt-dlp` is launched via `posix_spawn` with an argv vector and a fixed canonical YouTube watch URL; no shell is involved. `--ignore-config`, `--no-playlist`, `--no-cache-dir`, `-B` are passed; only the user's YouTube watch URL/ID (validated) reaches the command. QuickJS is passed by explicit path. All child stdout/stderr is size-capped and JSON field parsing is validated.
- **mpv hardening:** `config=no`, `ytdl=no`, `load-scripts=no`, all `load-*` script/command loaders off, `input-default-bindings=no`, `sub-auto=no`. Stream reading is an in-process mpv stream callback (no local HTTP listener or open port). `bthttps://` URL decoding is strict.
- **Network parsing and limits:** response caps on every callback (auth 1 MiB, YouTube 4 MiB, thumbs 3 MiB, extras 2 MiB, SponsorBlock 256 KiB, watch-tracking 16 KiB–4 MiB, stream chunk 3×512 KiB), JSON parser depth cap 64, recursion depth caps in metadata walkers, finite-number checks on durations/segments/ratings, bounded cache trims. No unsafe `strcpy`/`sprintf`/`gets`/format-string-from-data usage; all `btLog` format strings are literals.
- **State and cache writes:** all atomic temp-file + `rename` writes stay under `$XDG_CONFIG_HOME|$HOME/.config/bananatube`; no world-writable temp directory use.
- **Secret scan:** no live credentials, refresh tokens or API keys in source, packaging, docs text or the installable zip. `docs/phase6-account/logs/sign-in-completed.txt` contains only the redacted placeholder `refresh_token=<hidden>` plus the account handle. `auth.cpp` contains the well-known public YouTube TV OAuth client ID/secret pair used by open-source TV clients (not a user credential; expect secret scanners to flag the literal `CLIENT_SECRET` name).
- **Bundle inventory:** `dist/BananaTube-0.7.4-aarch64.zip` has 47 entries: launcher scripts, app binary, bundled libraries/fonts/tools, licenses/NOTICE, and `media/box/BananaTube.png`; no state, logs, caches, keys, tests or source files.

---

## 4. Residual risks and release checklist

### R-01 — Plaintext refresh token and ineffective file mode on BananaOS (Medium/High residual, platform limitation)
`/data` is exFAT mounted `fmask=0000,dmask=0000`, so every file is mode `0777`; `chmod 0600` in `auth.cpp` is a no-op on the device, and all BananaOS ports/processes run as root. `account.conf` therefore provides no filesystem-level confidentiality. This is documented and accepted for the opt-in unofficial-client flow; users must sign out (removes `account.conf` and requests revocation) before handing over or selling the device. No platform keystore exists to improve this without a user passphrase.

### R-02 — Logs remain local diagnostics, not private
Even after F-09, `log.txt` includes video IDs, browsed channel/playlist IDs, sign-in events and playback refresh events. Delete `/data/home/.config/bananatube/log.txt` and `log.prev.txt` before sharing logs after reproducing an issue.

### R-03 — Repository `docs/` contains personal test artifacts (publication blocker)
The `docs/` tree is a development diary containing screenshots of the signed-in account (`risen1`), personalised feeds, watch-history/liked lists, and logs. **Do not publish `docs/phase6-*` or `account`-related screenshots/logs in the public repository/release.** Publish source, `packaging/`, `tools/`, sanitized `README.md`/`TECHNICAL_INVESTIGATION.md`/`SECURITY_AUDIT.md` (this file) and only the latest `dist/BananaTube-0.7.4-aarch64.zip` + `.sha256`. When initialising git, add ignores for `dist/`, `*.zip`, `docs/phase*` (or move logs/screenshots to a private notes repository) and never commit `account.conf`, `autotest.conf`, `settings.conf`, `history.tsv`, `library.tsv` or cache directories.

### R-04 — Unsigned builds, unpinned build-time downloads
- Release zips/binaries are not code-signed. Publish the `.sha256` file and verify hashes on the release page; optionally sign tags/artifacts with a maintainer key.
- `tools/build/fetch_tools.py` pins SHA-256 for Zig and yt-dlp but downloads QuickJS-ng without a hash check; `tools/build/get_headers.py` downloads Debian `Packages.xz`/`.deb` files without hash pinning; `tools/build/assemble.py` fetches licence texts over HTTPS without pinning. These run on the build machine only (not on users' devices), but should be pinned before reproducible/public builds.

### R-05 — Third-party runtime and code-execution trust
`yt-dlp` (pinned 2026.12.12) and QuickJS execute parsing/JS challenge logic from YouTube content, running as root on the device; libmpv/FFmpeg process remote media. This is inherent to the app's function and limited to the bundled/known tools. Keep `yt-dlp` updated from its official release and keep the bundled hash pin current.

### R-06 — Third-party metadata disclosure
With the defaults ON, viewed/selected video IDs (or a SHA-256 prefix for DeArrow) are sent to `returnyoutubedislikeapi.com`, `sponsor.ajay.app` and `i.ytimg.com`; these requests are read-only, carry no account data and are documented in `NOTICE.md` and Settings. Users can disable SponsorBlock, RYD and DeArrow per feature in Settings.

### R-07 — Unofficial account use
Signing in to Google with the TVHTML5 client identifiers is unsanctioned and may carry account risk; the Settings account screen warns about this. Scope `youtube` is broad because YouTube's own client API requires it. The public README should keep this warning prominent.

### R-08 — Minor robustness notes
- `Extractor::readPipes()` on stdout overflow sends `SIGKILL` and fails without `waitpid`, leaving a short-lived zombie until app exit (no security impact).
- `json_min` has no total-node cap, only depth 64 and per-response byte caps (max 4 MiB); a hostile trusted server could still force noticeable memory/CPU. Upstream is HTTPS-verified YouTube/Google.
- Thumbnail decode accepts images up to 3 MiB from `i.ytimg.com` without a pixel-dimension cap (decompression-bomb DoS from a compromised CDN endpoint only).
- Build scripts and `src/thumbs.cpp` write caches using `mkdir(..., 0777)`; the new `umask 077` limits this on POSIX-mode filesystems (exFAT device ignores modes as noted).

---

## 5. Verification performed

- Clean compile of the hardened tree with `zig c++ -O2 -s -std=c++17 -Wall -Wextra` (0 warnings/errors reported; binary 969,192 bytes).
- Device smoke tests on the hardened build before/after version bump:
  - Signed-in Home loaded through the authenticated TVHTML5 endpoint (15–17 items, 4 shelves; token refresh + Home request succeeded with redirects disabled and HTTPS-only policy); thumbnails/RYD/DeArrow fetched with the new policies.
  - Playback path test (temporary `BT_AUTOTEST=1` wrapper, removed afterwards): `yt-dlp` extraction (`extractor: done … id=p96GxqwT8Vw … audio=1`), stream playback through `bthttps` (range fetches with HTTPS-only policy, audio+video add ok), SponsorBlock fetch, RYD/DeArrow request, and watch-history reporting (signatureTimestamp + stats ping with Bearer) all succeeded; no failures in the log.
- Final clean state on device: BananaTube 0.7.4 running signed in on Home; `/data/roms/ports/BananaTube/bin/bananatube` SHA-256 `b706957d…`; `launch.sh` `abc73f65…`; `VERSION 0.7.4`; zip on device matches release SHA-256 `0c9465b4…`; temporary test files/state removed; `account.conf` preserved; no debugfs mount; volume 60%; Banana Player 0.9.12 untouched. Log: [`docs/security-audit/logs/final-clean-state.txt`](security-audit/logs/final-clean-state.txt).

### Release artifact
- `dist/BananaTube-0.7.4-aarch64.zip` — 16,833,766 bytes, SHA-256 `0c9465b4567c4d2761511ef1ad22f44bcb819fc499e610b90defa287fef11ec6`
- `dist/BananaTube-0.7.4-aarch64.zip.sha256`

---

## 6. Addendum — v0.8.0 in-app updater and public repository

**Release:** `dist/BananaTube-0.8.0-aarch64.zip` — 16,854,312 bytes, SHA-256 `2856df8d73280f214ce6c27368d261af36f648ccf730d8dee1e35bf64bf4771d`; binary 1,002,208 bytes, SHA-256 `23d48bf7fa1984f1fff379d2a828df93439167eb5f7545427f7b89562d733bcb`.

**End-to-end update test:** a development build reporting version 0.7.9 (same code) was installed with the 0.8.0 launcher and `tools/apply-update.py` on the RG DS Plus. Its Settings › Updates check found the real `v0.8.0` GitHub release, downloaded the 16.85 MB ZIP, verified its published SHA-256, staged it, and exited with code 42. `launch.sh` then applied the update via the `/tmp` helper (`update.log`: `installed BananaTube 0.8.0`), re-executed the new launcher, and the updated app logged `bananatube 0.8.0 starting`. The installed binary, launcher, `apply-update.py`, `VERSION` and update log all matched the release; `account.conf` was not present in that test, and no user state files were modified by the updater. The final 0.8.0 build then started normally, reported "You have the latest version." in the Updates tab, and kept the signed-in account when restored.

### In-app updater threat review

- **Source and transport:** the updater requests only `https://api.github.com/repos/richarddoo/BananaTube/releases/latest` and follows only HTTPS redirects to asset downloads from `https://github.com/richarddoo/BananaTube/releases/download/...` (explicit TLS peer/host verification, protocol restricted to HTTPS, no account data or Bearer tokens attached). Asset names must be `BananaTube-<version>-aarch64.zip` and `...zip.sha256`; tag must be `vX.Y.Z`; drafts/prereleases are ignored.
- **Integrity:** the ZIP is downloaded to the state folder, hashed locally with SHA-256 and compared to the published `.sha256` asset before staging. A mismatch, HTTP error, truncated download or cancelled request discards the partial file; the running app and current installation are untouched.
- **Installation:** `launch.sh` copies `packaging/apply-update.py` to `/tmp` before executing it (so replacing `BananaTube/` cannot change the running script). `apply-update.py` re-verifies the checksum, accepts only expected ZIP entries (`BananaTube/...`, `BananaTube.sh`, `media/box/BananaTube.png`), rejects absolute paths, `..`, backslashes and symlinks, caps entries/size, checks `VERSION`, extracts to a temporary sibling directory, swaps the app folder by rename with rollback if the rename fails, and replaces only the launcher and shelf picture beside it. `account.conf`, settings, history, library and caches in `/data/home/.config/bananatube/` are never touched. On failure the old app is started.
- **Residual risk (updates are unsigned):** integrity relies on GitHub TLS plus the `.sha256` asset published in the same GitHub release (the release account is the trust root). There is no offline signing key or signature verification, unlike Peel 3DS. Users must install releases only from `richarddoo/BananaTube`; adding release signing would be a future hardening step. The updater's state files (ZIP/checksum/version) contain no secrets.
- **Launcher hardening:** `umask 077`/`chmod 700` and no `test.env` sourcing remain in place; `BT_AUTOTEST` gating remains development-only. `tools/build/fetch_tools.py` now pins the QuickJS-ng download SHA-256; Debian header packages and licence-text downloads remain unpinned on the build machine (R-04).

### Public repository hygiene

- Curated public files: source (`src/`), packaging, build scripts, `README.md`, `LICENSE`, `THIRD_PARTY_NOTICES.md`, `SECURITY.md`, and only sanitized docs (`docs/INSTALL.md`, `UPDATES.md`, `USER_GUIDE.md`, `BUILDING.md`, `SECURITY_AUDIT.md`) plus fresh signed-out screenshots in `docs/img/`.
- Personal development artifacts (old `docs/PHASE*.md`, `docs/TECHNICAL_INVESTIGATION.md`, `docs/phase*` screenshots/logs, `PROJECT_SPEC.md`, on-device state, `dist/` archives) are excluded through `.gitignore`; no `account.conf` or token material is tracked. Old release ZIPS 0.1.0–0.7.3 (before the security fixes) are not part of the public repository; only the latest ZIP + `.sha256` should be attached to GitHub Releases.
- Published repository: `https://github.com/richarddoo/BananaTube`.

---

## 7. Addendum — v0.8.1 controls, hints and wording cleanup

**Release:** `dist/BananaTube-0.8.1-aarch64.zip` — 16,853,576 bytes, SHA-256 `ff38f8be3c3e8f46af6a3d4525c18c09c8ff0c6b135c58938d0ef4909b4d41fc`; binary 999,776 bytes, SHA-256 `8bfcec49ec57c30a1fe708862bf3699ac1383630b3d9cfce7e5c6a3ea29c057b`. The launcher (`e214b7a7…`) and `apply-update.py` (`b8ac978b…`) are unchanged from 0.8.0.

**In-app update test:** On the RG DS Plus with the published 0.8.0 build installed, the gated autotest hook (`BT_AUTOTEST=1`, removed afterwards) triggered the real Settings › Updates flow. It found `v0.8.1`, downloaded the 16,853,576-byte ZIP, verified its published SHA-256, staged it and exited with code 42. `launch.sh` applied the update via the `/tmp` helper (`update.log`: `installed BananaTube 0.8.1 (sha256 ff38f8be…)`), then the new build logged `bananatube 0.8.1 starting` and `update: up to date (installed v0.8.1, latest v0.8.1)`. The installed binary matched `8bfcec49…`; `account.conf`, `settings.conf` and `history.tsv` had identical SHA-256 hashes before and after, and the signed-in account was preserved. Test files and hooks were removed; the clean launcher was restored and the app was left running signed in on Home. Public screenshots under `docs/img/` were recaptured on the device with the new hints and `Installed: v0.8.1` (top screen left, bottom screen right); the signed-in Home screenshot contains no profile or account details.

**Changes:** The RG DS Plus has no R3, so the R3 bindings were removed: **Y** now refreshes Home (matching the other browsing lists), and **R** switches Controls / Info / Related on every player page. **L3** also opens Settings from Details. On-screen hint bars were rewritten as consistent two-line `key: action` hints sized to the 640-wide UI, the duplicated Settings hint blocks were replaced by one shared helper, and the player hints remain at the bottom of the bottom screen while the top screen stays clean. README, user guide and update docs were updated to match; the README privacy line was reworded without changing the SponsorBlock and third-party service notes.

**Scope of re-review:** No network, authentication, updater, launcher, packaging layout or credential-storage code changed in this release; the findings and residual risks in sections 5 and 6 remain current. The signed-in account on the device is preserved during verification.

---

## 8. Addendum — v0.8.2 fast stream resolver

**Release:** `dist/BananaTube-0.8.2-aarch64.zip` — 16,859,072 bytes, SHA-256 `d9455a337f2de95c29b0eab750a36309b55f691143c78b08cc156b31eb40fbf3`; binary 1,003,840 bytes, SHA-256 `bb5b46c2b9a15cf39f8f94100abb5109e3ba52a3ab6088069f61b5beccdec347`; `tools/extract_fast.py` SHA-256 `d030640590c5b6d52eea3d5dc646ac70b03ad29af71e800f095693e26c4c8742`; `tools/apply-update.py` SHA-256 `b2e1e0c77c0ed32e3db397fcf4924a34d658f3b3e0d9df4f308c99c1254e3360` (only the executable-mode whitelist gained `extract_fast.py`); `launch.sh` is unchanged (`e214b7a7…`).

**Change:** Normal stream resolution now spawns `python3 -B tools/extract_fast.py <videoId> <quality> <stateDir>` instead of starting the 3 MB yt-dlp zipapp. The helper uses only Python's standard library: it fetches the anonymous watch page to read `visitorData` (cached for 12 hours in `cache/yt_visitor.json`), calls `https://www.youtube.com/youtubei/v1/player` with the visionOS InnerTube client, selects H.264/MP4 video plus the default/original MP4A audio track for 360p or 480p, and probes both URLs with a 2 MiB Range request before returning the same 9-line output `Extractor` already parses. If a probe is restricted or the response is unusable it retries with a refreshed anonymous session (up to 5 attempts), then exits `3`; `Extractor` transparently spawns the existing yt-dlp + QuickJS command as fallback. The first extraction with no cached visitor took 2.48 s on the RG DS Plus (resolved 2.74 s) and warm extractions took 1.19–1.22 s (resolved 1.41–1.44 s), versus 13.6–19.9 s for the previous yt-dlp path.

**Device verification:** From the published 0.8.1 build on the RG DS Plus, the gated autotest hook triggered the real Settings › Updates flow: it found `v0.8.2`, downloaded the 16,859,072-byte ZIP, verified its published SHA-256, staged it and exited with code 42. `launch.sh` applied it via the `/tmp` helper (`update.log`: `installed BananaTube 0.8.2 (sha256 d9455a33…)`), and the new build logged `bananatube 0.8.2 starting` and `update: up to date (installed v0.8.2, latest v0.8.2)`. The installed binary, launcher, `apply-update.py` and `extract_fast.py` matched the release hashes; `account.conf`, `settings.conf` and `history.tsv` had identical SHA-256 hashes before and after. Playback tests on the same build loaded 480p and 360p streams with successful range requests. Test hooks and files were removed and the clean launcher restored. `docs/img/settings-updates.png` was refreshed on the device with `Installed: v0.8.2` / `Latest: v0.8.2`; the app was left running signed in on Home.

**Security review:** The helper sends only the video ID and anonymous visitor header to YouTube over HTTPS, with a 15 s timeout per request, bounded response sizes (6 MiB watch page, 4 MiB player JSON), strict HTTPS URL checks and no account token, cookies or logging of stream URLs. It rejects live/upcoming responses, ciphered formats, live/DRM restrictions and anything unexpected, falling back to yt-dlp. The cached visitor ID is an anonymous YouTube session identifier, not account data. No authentication, updater trust model, launcher, credential storage or permissions policy changed; section 7 and the residual risks in sections 5–6 still apply.

---

## 9. Addendum — v0.8.3 volume labels and paginated lists

**Release:** `dist/BananaTube-0.8.3-aarch64.zip` — 16,864,254 bytes, SHA-256 `8911819ab678be18ebfee176986c422a2375683deedbf8e55eecc7616ba7331d`; binary 1,013,904 bytes, SHA-256 `3c3239264cd30eeb93b3155cf6a9528cd038572326868e0795b0e024215eeaf8`. `extract_fast.py` (`d0306405…`), `apply-update.py` (`b2e1e0c7…`) and `launch.sh` (`e214b7a7…`) are unchanged from 0.8.2.

**Changes:** The player volume buttons are now labelled **Volume -** / **Volume +** (instead of **Video -** / **Video +**), matching the Video volume overlay and docs. **Subscriptions**, **History** and **Channel** lists now support on-demand continuation pages: a compact bar at the bottom of the list shows **Load more (R)** with the loaded count, **Loading more...**, a retry prompt on failure, or **End of list** when no further page exists; **R** or tapping the bar fetches the next page. `continuationToken` now recognizes TVHTML5 `nextContinuationData.continuation` as well as WEB `continuationCommand.token`, and `accountBrowse`/`channel` accept continuation tokens. Pages are appended with `unordered_set` deduplication, existing selection/scroll are preserved, only one continuation request is allowed at a time, superseded requests are discarded, and each list is capped at 300 items. Library playlists are intentionally not paginated because the TVHTML5 `FEplaylist_aggregation` continuation returns the same page repeatedly.

**Tests:** With the exact 0.8.3 binary on the RG DS Plus, `more=1` list tests loaded the next page on Subscriptions (25 → 36 items; 392 ms), History (10 → 24; 391 ms) and Channel (30 → 60; 442 ms), and the `R` binding loaded a Subscriptions page through the real input path. The pagination bar renders between the list and the dock without overlapping cards or dock hit areas. No new network endpoints, credentials or storage were introduced; continuation tokens are sent only to the existing YouTube browse endpoints and are not logged.

**In-app update test:** From the published 0.8.2 build, the gated autotest hook triggered Settings › Updates: it found `v0.8.3`, downloaded the 16,864,254-byte ZIP, verified its published SHA-256, staged it and exited with code 42. `launch.sh` applied it via the `/tmp` helper (`update.log`: `installed BananaTube 0.8.3 (sha256 8911819a…)`); the new build logged `bananatube 0.8.3 starting` and `update: up to date (installed v0.8.3, latest v0.8.3)`. The installed binary matched `3c323926…`; helper and launcher hashes were unchanged, and `account.conf`, `settings.conf` and `history.tsv` kept identical SHA-256 hashes. Test hooks/files were removed, the clean launcher was restored, `docs/img/player.png` and `docs/img/settings-updates.png` were refreshed on the device, and the app was left running signed in on Home.

---

## 10. Addendum — v0.9.0 Shorts mode, buffered prefetch and comments with on-demand replies

**Release:** `dist/BananaTube-0.9.0-aarch64.zip` — 16,949,549 bytes, SHA-256 `c73c1d8319e9a1f64c33bbfebfc7d2e49050520e803b356fe5782d9e7b8dcc41`; binary 1,192,816 bytes, SHA-256 `a39ce5bbb338aef9b4f94ab88278bfd0da17b4764dc0865c78f286f5b4dc6fac`; `tools/extract_fast.py` SHA-256 `d9318e8e6e6b834bd55da5969389b35a71de89c7b2ee27ddcdfbf74e03d76829` (adds portrait/Shorts tier selection); `tools/apply-update.py` (`b2e1e0c7…`) and `launch.sh` (`e214b7a7…`) are unchanged from 0.8.2/0.8.3.

**Changes:** **Shorts mode** opens from the new bottom-dock **Shorts** button (between Home and Subscriptions) or **R** on Home. The user rotates the RG DS Plus 90° counter-clockwise (the device has no accelerometer): the top screen becomes the left panel and renders the Short rotated upright via mpv `video-rotate`; the bottom touchscreen becomes a 480×640 portrait control panel rendered through an SDL target texture and rotated 90° (with touch coordinate mapping). Controls include Previous/Next buttons and swipe up/down, Pause/Play, read-only Comments, Retry and Exit. The feed uses YouTube's anonymous vertical reel sequence endpoint (with a WEB search fallback) and its continuation; one background worker resolves up to two upcoming Shorts with the fast resolver and prefetches their media into `cache/shorts/` using 1 MiB HTTPS Range chunks after the current clip has finished its own startup buffering (a small download gate avoids starving first-frame playback on weak Wi-Fi). Limits: clips longer than 120 s are skipped, video ≤12 MiB, audio ≤4 MiB, total ≤72 MiB, verified media URLs must be HTTPS; stale resolutions/downloads are cancelled on navigation, partial files are unlinked, and the cache directory is cleared on leaving Shorts mode/quit. The current Short streams immediately via the fast resolver if no ready prefetch exists (rapid swipes and long clips fall back to streaming); up to two upcoming Shorts remain bounded in memory and on disk. **Player Comments tab:** the normal player now has four tabs (Controls / Info / Related / Comments). Comments use the anonymous WEB `next` endpoint (same bounded in-memory cache as Shorts: max 6 videos, 100 top-level comments each, 30 replies per thread, 240 total replies per video). Reply requests are **strictly on-demand**: a comment with replies shows **View N replies**; tapping it sends one reply continuation request and inserts replies under the comment (with **Load more replies** if more pages exist); nothing is fetched for comments the user does not open. Comments text/authors are never written to logs; the UI renders via SDL_ttf with the existing glyph filter. **Bug fix:** returning from Shorts to Home now loads the Home feed if it was not already loaded (for example, when Shorts was entered before Home finished). The **Shorts** dock button uses the same app color scheme as other dock items.

**Device verification (RG DS Plus, exact 0.9.0 build):** Feed initial returned in ~0.9–1.2 s and 20-item continuation in ~1.3–2.1 s. Next-Short prefetch resolved in ~1.2–1.6 s and downloaded ~1.7–2.9 MiB in ~1.5–2.8 s once the current clip was playing (tested 3.5–4.4 s total for prefetch; a 6.1 MiB clip downloaded in ~6.2 s). A swipe to a prefetched Short played from the local file (`source=local`), `file loaded in 1255–1286 ms`; a skipped long clip (>120 s) streamed immediately. A burst of 23 swipes over ~6 s paged the feed (22 → 34 items), cancelled stale resolves/downloads with no crash, and exited cleanly to Home with `cache/shorts/` empty and no leftover python/extractor processes. Comments loaded 20 items in ~1.3–2.9 s; auto load-more triggered at the bottom of the list once per scroll (20→40 items), and an explicit **Load more comments** fetched another page (→60). In the normal player, the Comments tab loaded 20 comments and **View 8 replies** fetched 8 replies in 330 ms; a second reply thread loaded 2 replies in 956 ms only after its button was tapped. The back-to-Home fix reloaded Home (`home loaded 24 items`). Physical input was exercised from Home → Shorts → Comments → scroll → exit via a temporary uinput keyboard. Test files/hooks were removed, the clean launcher was restored, and `account.conf` (`4cd234f1…`) / `settings.conf` (`856c947f…`) hashes were unchanged; after normal-playback testing the local `history.tsv` was restored to its original 352-byte contents (`05959fd1…`). Screenshots in `docs/img/` were recaptured from the device: landscape screenshots are stacked vertically (top screen above bottom screen, 640×960) and Shorts screenshots are side by side in the rotated orientation (left top panel, right bottom panel, 960×640).

**In-app update test:** From the published 0.8.3 build (binary `3c323926…`, `VERSION` 0.8.3) on the RG DS Plus, the gated autotest hook triggered Settings › Updates: it found `v0.9.0`, downloaded the 16,949,549-byte ZIP, verified its published SHA-256, staged it and exited with code 42. `launch.sh` applied it via the `/tmp` helper (`update.log`: `installed BananaTube 0.9.0 (sha256 c73c1d83…)`); the new build logged `bananatube 0.9.0 starting` and `update: up to date (installed v0.9.0, latest v0.9.0)`. The installed binary, launcher, `apply-update.py` and `extract_fast.py` matched the release hashes; the clean 0.9.0 launcher was installed and the signed-in account was preserved. The app was left running signed in on Home after final cleanup.

**Scope of re-review:** New network/code paths in `src/shorts.{h,cpp}` use HTTPS-only libcurl handles with TLS verification (as in the rest of the app), JSON response caps (6 MiB), continuation token printable-ASCII/4 KiB validation, HTTPS-only media downloads limited to 1 MiB Range chunks with byte and time caps, bounded in-memory comments/replies and bounded temp cache with explicit cancellation and cleanup; they send video IDs/continuation tokens only to public YouTube InnerTube endpoints and never attach the account bearer token or cookies. No authentication, updater trust model, launcher credential handling or permission policy changed; the residual risks in sections 4–6 remain current.

---

## 11. Addendum - v0.9.1 Shorts comment label fix and relevant documentation screenshots

**Release:** `dist/BananaTube-0.9.1-aarch64.zip` - 16,949,091 bytes, SHA-256 `22661c14fbe66ad0dabd8a3811f2afec5eec99557dc1a9391e641b317de96f53`; binary 1,191,664 bytes, SHA-256 `c7f6f361f4bcc44c9aa148190f70567442ec708cfcc5fb3fbe153f4e53e5bb8b`; `tools/extract_fast.py` (`d9318e8e…`), `tools/apply-update.py` (`b2e1e0c7…`) and `launch.sh` (`e214b7a7…`) are unchanged from 0.9.0.

**Changes:** Shorts comment metadata now formats like counts and reply counts consistently with the player Comments tab (`1 reply`, `5 replies`, `1 like`, hiding zero/empty values and avoiding duplicated labels such as "5 replies replies"). Documentation screenshots were recaptured with public content relevant to the RG DS Plus / BananaOS community: **“BananaOS makes the RG DS Plus AMAZING”** by ChipsActually (`X4aR10E5akY`) for Details, Now playing and player Comments, and **“Unboxing | Anbernic RG DS Plus | New Super Mario Bros.”** (`Q4G1nqnG2Qw`) for Shorts and Shorts comments. Live video top-screen frames for screenshots are captured while the player is paused because reading the DRM framebuffer (`drmpeek`) during active GL video page swaps can capture scanline/tearing bands; bottom UI frames are captured while playing. No runtime behavior changed other than the reply/like label formatting.

**Screenshot and capture notes:** Landscape docs images are stacked vertically (top screen above bottom screen, 640×960); Shorts images are side by side in the rotated orientation (left = top panel, right = bottom panel, each 480×640, canvas 960×640). README and BUILDING were updated with the new content credits and capture notes. GitHub release notes for 0.8.0 through 0.9.1 were rewritten to be user-facing feature summaries without codebase or implementation details, and the latest (0.9.1) release notes include Ports shelf installation instructions and the in-app update steps.

**In-app update test:** From the published 0.9.0 build installed on the RG DS Plus, the gated autotest flow found `v0.9.1`, downloaded the 16,949,091-byte ZIP, verified its published SHA-256, staged it and exited with code 42; `launch.sh` installed `BananaTube 0.9.1` via the `/tmp` helper and the new build logged `bananatube 0.9.1 starting` and `update: up to date (installed v0.9.1, latest v0.9.1)`. Installed binary/tools matched the release; `account.conf` (`4cd234f1…`), `settings.conf` (`856c947f…`) and `history.tsv` (`05959fd1…`, 352 bytes) were preserved. Clean launcher restored, temporary test files removed, and the device left running signed in on Home.

---

## 12. Addendum - v0.9.2 signed-in Shorts recommendations, Shorts watch-history reporting and Home button

**Release:** `dist/BananaTube-0.9.2-aarch64.zip` - 16,956,709 bytes, SHA-256 `3f41eeb5e9f5c6cffcb3bf5c902e027b89d34d857b3587ed1f0f2841f7238a23`; binary 1,210,128 bytes, SHA-256 `2cbf920b3d757a0c93c3a30119142b9aff3fe8bb6dbbbece51926439eb2906fb`; `tools/extract_fast.py` (`d9318e8e…`), `tools/apply-update.py` (`b2e1e0c7…`) and `launch.sh` (`e214b7a7…`) are unchanged from 0.9.1.

**Changes:** **Shorts feed personalization.** When signed in, Shorts mode now fetches the account's Shorts recommendations from YouTube's authenticated TVHTML5 endpoints: `POST https://youtubei.googleapis.com/youtubei/v1/reel/reel_item_watch` with the seedless input (`params: CA8%3D`, `disablePlayerResponse: true`, `inputType: REEL_WATCH_INPUT_TYPE_SEEDLESS`) returns the first Short and a `sequenceContinuation`, and `POST https://youtubei.googleapis.com/youtubei/v1/reel/reel_watch_sequence` with TVHTML5 context and `sequenceParams`/`continuation` returns batches of Shorts plus the next continuation token, using the account Bearer token from `GoogleAuthService::accessToken()` (the same opt-in TV OAuth token used for the signed-in Home feed). Seed-started Shorts use a protobuf ReelSequence seed (`field 1 = video ID`, base64url) with the same authenticated endpoint. If the personal request fails or the app is signed out, the worker logs the failure (status/error only, never the token) and falls back to the anonymous TVHTML5 seedless sequence, then to the legacy anonymous IOS reel sequence, then to the anonymous `#shorts` search fallback. All feed requests keep the existing 6 MiB response cap, video-ID validation, printable-ASCII continuation-token validation, deduplication and 200-item feed cap. **Shorts watch history.** Shorts playback now uses `WatchTrackService` exactly like normal video playback: signed-in + **Save watch history** ON calls `begin` on file load, `progress` while playing/paused, and `finish` before switching Shorts, retrying, looping at EOF or leaving Shorts mode, so watched Shorts are reported to the account's YouTube watch history (sensitive token-bearing stats calls remain in `watchtrack.cpp`, HTTPS/YouTube hosts only). **Home button.** Added a tappable **Home** button (`HA_SHORTS_HOME`) at the top-right of the Shorts touch panel, visible on loading/error, playing and comments views. In the comments view it sits beside **Back** (which returns to the Short); the Home button sets the return state to Home and exits Shorts mode, loading the signed-in Home feed if needed. Comments/replies remain anonymous public InnerTube requests fetched only on demand as before.

**Security scope of re-review:** The authenticated Shorts feed sends the Bearer token only to `https://youtubei.googleapis.com` (Google/YouTube) over HTTPS with TLS peer/host verification; authenticated `reel_item_watch`/`reel_watch_sequence` requests disable redirect following (`CURLOPT_FOLLOWLOCATION = 0`) so the Authorization header cannot be forwarded, and the token is never written to logs. Anonymous fallback requests carry no Authorization header and use `https://www.youtube.com`. The feed seed is derived only from validated 11-character video IDs; continuation tokens are printable-ASCII and bounded to 4,000 characters. No new hosts, cookies, permissions, updater trust changes or credential storage changes were introduced; comments and reply threads stay anonymous. Residual risks in sections 4-6 remain current.

**Device verification (RG DS Plus, exact 0.9.2 build):**
- Signed-in seedless feed (real account): feed initial `items+12 total=12 cont=1 search=0 tv=1 personal=1` in 2,746 ms; feed more `items+9 total=21` in 1,439 ms; first Short resolved/played from stream, following Shorts prefetched and next swipe loaded from the local prefetch in ~1.1 s; Comments opened on the current Short and loaded 20 items (with `Load more`), **Back** closed comments, **Home** tapped from the comments view exited Shorts to signed-in Home and reloaded Home (18 items, 4 shelves).
- Signed-out feed (temporary `XDG_CONFIG_HOME` folder, no account token): feed initial `items+11 total=11 search=0 tv=1 personal=0` in 2,903 ms; feed more `items+11 total=22` in 1,633 ms; next Short loaded from local prefetch in ~1.3 s; tapping the **Home** button exited to Home.
- Seeded signed-in feed (public demo Short `Q4G1nqnG2Qw`): `items+12 total=12 tv=1 personal=1` in 2,260 ms; Comments opened and loaded 20 items. Refreshed documentation screenshots (`docs/img/shorts.png`, `docs/img/shorts-comments.png`) show the new **Home**/**Back** buttons and were captured with the paused top frame + playing/comment bottom panel composition; `docs/img/settings-updates.png` was recaptured showing Installed v0.9.2 / Latest v0.9.2.
- Shorts watch-history calls reuse the existing `WatchTrackService` path; to avoid writing test Shorts views into the user's real YouTube watch history, the device's **Save watch history** preference was temporarily toggled off for the playback tests (and Shorts comments/feed tests were read-only with respect to the account), then `settings.conf` and local `history.tsv` were restored byte-for-byte (hashes `856c947f…` and `05959fd1…`). No test Short was reported to the account's watch history during verification; normal-video watch-history reporting was previously verified and the Shorts hooks call the same service.

**In-app update test:** From the published 0.9.1 build (binary `c7f6f361…`, `VERSION` 0.9.1) on the RG DS Plus, the gated autotest hook triggered **Settings > Updates** with `update=install`. (An initial launch a few seconds before GitHub published the release reported up to date; relaunching after publication found `v0.9.2`.) The updater downloaded the 16,956,709-byte ZIP, verified its published SHA-256, staged it and exited with code 42; `launch.sh` applied it via the `/tmp` helper (`update.log`: `installed BananaTube 0.9.2 (sha256 3f41eeb5…)`). The new build logged `bananatube 0.9.2 starting` and `update: up to date (installed v0.9.2, latest v0.9.2)`. Installed binary, clean launcher, `apply-update.py` and `extract_fast.py` matched the release hashes; `account.conf` (`4cd234f1…`), `settings.conf` (`856c947f…`) and `history.tsv` (`05959fd1…`, 352 bytes) were preserved.

**Final state:** All temporary probe scripts, framebuffer capture tools/files, autotest config, staged update files and logs were removed; the clean launcher (`e214b7a7…`) and original user settings/history were restored; BananaTube 0.9.2 is running signed in on Home on the RG DS Plus.

---

## 13. Addendum - v0.9.3 faster Shorts loading/swiping and non-blocking audio setup

**Release:** `dist/BananaTube-0.9.3-aarch64.zip` - 16,978,618 bytes, SHA-256 `9864c66fe13f8f692e4bcb87f615d567971de113e736cdb84ef5fdbb0cc112c0`; binary 1,257,592 bytes, SHA-256 `8f5c27b00e0c48dd5faaa20951733fd3dc4457b910be774751106c498784615a`; `tools/extract_fast.py` SHA-256 `4d0e7408a2c56583fffe703bdcdccca843bcc119a6ec8694d78e52372a8a3993` (parallel URL probes and optional `noprobe` flag); `tools/apply-update.py` (`b2e1e0c7…`) and `launch.sh` (`e214b7a7…`) are unchanged from 0.9.2.

**Changes:** **Player startup.** `Player::pump` now queues external audio with `mpv_command_async` after `MPV_EVENT_FILE_LOADED` instead of blocking the main loop on synchronous `audio-add` (measured 0.4-1.2 s per load on the RG DS Plus, delaying both video frames and touch handling). Shorts mode now calls the mpv render callback while a Short is loading instead of waiting for `gMediaLoaded`, avoiding the mpv VO "render not being called" stall (~0.6-0.8 s); local prefetched files use runtime `cache=no` / `demuxer-readahead-secs=0.3` (restored to `cache=yes` / `10` for stream URLs). **Shorts prefetch.** Three background workers now resolve up to the next three Shorts in parallel. Prefetch resolution first uses a new in-process C++ resolver in `src/shorts.cpp` that mirrors `extract_fast.py`'s anonymous visionOS portrait format selection: it reads/refreshes the anonymous visitor cache (`cache/yt_visitor.json`, 12 h TTL, printable-ASCII/length validation, 0600 temp+rename write), POSTs the visionOS player request over HTTPS, validates playability/live/videoId and picks the same mp4/AVC1 + MP4A portrait tier (it skips the URL probe because the prefetch download itself verifies the URLs; any failure falls back to the existing Python `extract_fast.py` path with `noprobe`, then yt-dlp). Resolved stream URLs are published to the prefetch entry immediately while still resolving/downloading, and selecting such a Short starts streaming directly from those URLs instead of running the resolver again (also covers clips skipped by the >120 s prefetch cap and interrupted downloads). Prefetch downloads run one item at a time in swipe order (video and audio downloaded on parallel HTTPS Range connections) and the download gate opens only after the current stream has played for 1.5 s (or immediately when a local prefetched Short is playing or a playback error is showing). The download transfer callback cancels active downloads when the gate closes (a swipe began loading another Short), preserving the resolved URLs and retrying after playback settles instead of stealing bandwidth from the selected Short. **Feed.** The signed-in/anonymous TVHTML5 feed publishes the first Short from `reel_item_watch` before waiting for the full `reel_watch_sequence` page, so the first clip starts resolving/playing while the rest of the feed finishes loading. Existing feed auth/fallback/limits, comments and reply caching are otherwise unchanged.

**Security scope of re-review:** The new in-process prefetch resolver sends only the anonymous visionOS player request to `https://www.youtube.com/youtubei/v1/player?prettyPrint=false` with the public visionOS client headers and the cached anonymous visitor ID — no account token, cookies or new hosts. `httpGet`/`httpPost` force HTTPS-only with TLS peer/host verification, enforce the existing 6 MiB response cap, and use the prefetch cancellation callback; the visitor cache reader/writer validates TTL/shape and writes atomically with mode 0600 under a mutex. The prefetch resolver never probes arbitrary URLs itself; selected media URLs still pass `https://`/length/newline validation before use, and downloads keep the existing HTTPS-only, 1 MiB Range, byte/time caps. `audio-add` stays on the same audio URL (local or `bthttps://`), runs in mpv's ordered command queue, and no token material is logged. Authenticated Shorts feed behavior (Bearer only to `youtubei.googleapis.com`, redirects refused) is unchanged. No updater, auth, permission or credential-storage policy changed; residual risks in sections 4-6 remain current.

**Device verification (RG DS Plus, 0.9.3 builds):**
- Prefetched local Shorts (`source=local`): file loaded in **~0.68 s** (681-682 ms) from selection, down from ~1.1-1.3 s in 0.9.2; prefetch downloads completed and were served from `cache/shorts/` (e.g., 5.24 MB in 3.9 s while watching).
- Rapid swipes at 1 s intervals with the final 0.9.3 build (`8f5c27b0…`): every next Short was selected as `source=stream-resolved` (no re-resolution), with selected Shorts loading in **~0.66-0.73 s** (659 ms and 731 ms measured from selection; earlier 0.9.3 run measured 265-272 ms and 377-407 ms on a faster network interval). Local prefetch in-process resolution took 0.33-0.65 s (vs ~1.1-1.7 s for Python subprocess resolvers).
- Signed-in feed (`personal=1`): early first item played while the sequence page completed; rapid swipes loaded resolved streams in 755 ms and 377 ms; account/settings/history hashes stayed unchanged (`4cd234f1…`, `856c947f…`, `05959fd1…`, with `history_sync` temporarily off for playback tests and restored byte-for-byte). Fresh visitor cache path was exercised with no cached `yt_visitor.json`: the in-process resolver fetched the watch page/visitor, wrote `cache/yt_visitor.json`, and resolved the next Short as `stream-resolved`.
- Screenshots: `docs/img/settings-updates.png` was recaptured showing Installed v0.9.3 / Latest v0.9.3; other screenshots are unchanged (no visible UI changes).

**In-app update test:** From the published 0.9.2 build (binary `2cbf920b…`, `VERSION` 0.9.2) on the RG DS Plus, the gated autotest update flow found `v0.9.3`, downloaded the 16,978,618-byte ZIP, verified SHA-256 `9864c66f…`, staged it and exited with code 42; `launch.sh` applied it (`update.log`: `installed BananaTube 0.9.3 (sha256 9864c66f…)`). The new build logged `bananatube 0.9.3 starting` and `update: up to date (installed v0.9.3, latest v0.9.3)`. Installed binary, clean launcher, `apply-update.py` and `extract_fast.py` matched the release hashes; `account.conf` (`4cd234f1…`), `settings.conf` (`856c947f…`) and `history.tsv` (`05959fd1…`, 352 bytes) were preserved.

**Final state:** All temporary probe scripts, capture tools/frames, backups, staged update files, autotest config and logs were removed; the clean launcher and original settings/history were restored; BananaTube 0.9.3 is running signed in on Home on the RG DS Plus.
