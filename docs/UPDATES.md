# Updating BananaTube

BananaTube **0.8.0 and newer** include an in-app updater for the manual **Ports shelf** install. You no longer
need to visit GitHub to install new versions.

## Update from the app

1. Connect the handheld to Wi-Fi and make sure the battery has enough charge (updates are about 17 MB).
2. Open **Settings**: press **L3**, or go **You › Settings**.
3. Press **L / R** until the **Updates** tab is selected (fourth tab).
4. The app checks GitHub Releases automatically when it starts and shows the result:
   - **You have the latest version.** — nothing to do.
   - **Update available** — review the short note and choose **Download & install**.
   - Otherwise press **Check for updates** / **Check again**.
5. While downloading, the progress bar shows the percentage. When it reaches **Update downloaded and
   verified**, choose **Restart & update**.
6. BananaTube exits, installs the update and reopens by itself on the new version. Confirm the new version
   under **Installed: v...** in the same tab.

If you leave the Updates tab or quit after the download finished, that is fine: the staged update is still
applied the next time BananaTube starts. To discard a staged update before restarting, delete the pending
files in `/data/home/.config/bananatube/update/` (`pending.zip`, `pending.sha256`, `pending.ver`). Never
leave an update half-installed: installation itself only happens at restart and takes a couple of seconds.

### What an update does and does not touch

**Replaced:** `roms/ports/BananaTube/` (binary, libraries, tools, fonts), `roms/ports/BananaTube.sh` and
`roms/ports/media/box/BananaTube.png`.

**Never touched:** `/data/home/.config/bananatube/` — your `account.conf`, `settings.conf`, `history.tsv`,
`kids_history.tsv`, `library.tsv`, imported data (`imported_subs.tsv`, `imported_history.tsv`,
`subscription_feed.tsv`, `recommended.tsv`, `home_topics.tsv`), upload/search response caches
(`rss_cache.json`, `related_cache.json`), thumbnails/segments cache and logs. You do not need to sign
in again after an update.

### Verification and safety

- The updater asks GitHub for the latest published release of
  [richarddoo/BananaTube](https://github.com/richarddoo/BananaTube/releases/latest) over HTTPS.
- It downloads the release `.sha256` asset and the ZIP named
  `BananaTube-<version>-aarch64.zip`, then checks the ZIP's SHA-256 against the published checksum.
- Before installing, `apply-update.py` checks the ZIP's structure: only expected entries, no `..`/absolute
  paths or symlinks, expected files present and matching `VERSION`.
- The app folder is swapped by renames; if the swap fails the old folder is kept. A failed check, bad
  checksum or broken download discards the staged files and starts the version you already had.
- The update helper is copied to `/tmp` before running, so replacing the app folder cannot interrupt it.
- The updater is **not code-signed** (the ZIP is checked against the checksum published in the same GitHub
  release). Only install releases from this repository's Releases page.

Learn more about the update components in [BUILDING.md](BUILDING.md) and the security review in
[SECURITY_AUDIT.md](SECURITY_AUDIT.md).

## Manual update (fallback)

Use this if you prefer not to update in-app, or if an update fails repeatedly. On BananaOS 0.8.0, transfer the files over the network (SMB share or SFTP) rather than removing the microSD card — the OS currently has a known SD-card bug.

1. Download the latest `BananaTube-<version>-aarch64.zip` from
   [Releases](https://github.com/richarddoo/BananaTube/releases/latest).
2. Close BananaTube. Copy the new files into `roms/ports/` over the network (or, if you must use a card reader, power the handheld off completely before removing the card).
3. Replace `roms/ports/BananaTube/` and `roms/ports/BananaTube.sh` with the files from the
   new ZIP (and merge `roms/ports/media/box/BananaTube.png`).
4. Leave `/data/home/.config/bananatube/` alone so your settings and account survive.

Older than 0.8.0? You must do this manual step once to reach 0.8.0 or newer; after that in-app updates work.

## Updating from before 0.8.0

Versions 0.7.x and older have no updater. Replace the files manually as above with the latest ZIP.
Your state folder `/data/home/.config/bananatube/` (account, settings, local library, history) is preserved.

## Reverting

There is no built-in downgrade. To go back, install the older release ZIP manually as above. Settings and
account files are generally compatible, but a newer version may have changed its cache formats — delete
`/data/home/.config/bananatube/cache/` if you see stale data after downgrading.

## For maintainers: publishing a release the updater accepts

1. Bump the version in `src/main.cpp` (`BT_VERSION`) and `tools/build/assemble.py` (`VERSION` and the ZIP
   filename).
2. Build the bundle and ZIP (see [BUILDING.md](BUILDING.md)).
3. Create the matching `.sha256` file:
   `<sha256>  BananaTube-<version>-aarch64.zip`.
4. Commit and push, then create a **published, non-draft, non-prerelease** GitHub Release with tag
   **`v<version>`** (for example `v0.8.1`).
5. Attach exactly:
   - `BananaTube-<version>-aarch64.zip`
   - `BananaTube-<version>-aarch64.zip.sha256`
6. The in-app updater reads `GET /repos/richarddoo/BananaTube/releases/latest` and looks for assets named
   `BananaTube-<version>-aarch64.zip` and `.sha256`; the `tag_name` must be `vX.Y.Z` (numeric `X.Y.Z` only,
   no suffix). Drafts, prereleases and other asset names are ignored.
7. Test: install the previous release, open **Settings › Updates**, and confirm check → download → restart
   installs the new version.

GitHub releases also create the source ZIP/tarball automatically; those are not used by the updater.
