# Installing BananaTube

BananaTube is a **Ports** app for **BananaOS 0.8.1** on the **Anbernic RG DS Plus**. Until it is available in the
BananaOS Store, install it by extracting the release ZIP onto the handheld's SD card.

## Requirements

- Anbernic **RG DS Plus** (dual screens; the original RG DS is not tested).
- **BananaOS 0.8.1** (other 0.8.x versions likely work; please report issues).
- Access to the first SD card's **data partition** (`roms/ports` and `roms/ports/media`).
- Wi-Fi for browsing, streaming and in-app updates. No extra packages are needed on the handheld;
  BananaTube bundles its libraries, `yt-dlp` and QuickJS, and uses BananaOS's Python 3 for updates.

## 1. Download

Open the [**Releases**](https://github.com/richarddoo/BananaTube/releases) page and download the latest:

- `BananaTube-<version>-aarch64.zip`
- `BananaTube-<version>-aarch64.zip.sha256` (small text file with the expected checksum)

> **Which version?** Any 0.8.0 or newer release can update itself from now on. If you are installing for the
> first time, install the newest release. In-app updates do not exist in 0.7.x and older — those must be
> replaced by hand once.

### Verify the download (recommended)

Compare the ZIP's SHA-256 with the `.sha256` file (and the release page).

**Windows (PowerShell):**

```powershell
Get-FileHash .\BananaTube-0.8.0-aarch64.zip -Algorithm SHA256
Get-Content .\BananaTube-0.8.0-aarch64.zip.sha256
```

**macOS / Linux:**

```sh
sha256sum -c BananaTube-0.8.0-aarch64.zip.sha256
# or: shasum -a 256 BananaTube-0.8.0-aarch64.zip
```

The hash in the file must match. Do not install a ZIP that does not match or came from somewhere other than
this repository's Releases page.

## 2. Copy to the SD card

1. Power off the handheld.
2. Remove the **first** microSD card (the one with BananaOS and your Ports) and put it in your computer.
3. Open the card's data partition (`/data` on the handheld). You should see folders such as `roms`,
   `banana` and `home`.
4. Extract the ZIP into **`roms/ports`** so the final layout is:

```
roms/ports/BananaTube.sh
roms/ports/BananaTube/
    VERSION
    launch.sh
    bin/bananatube
    lib/...
    share/bananatube/...
    tools/yt-dlp
    tools/qjs
    tools/apply-update.py
roms/ports/media/box/BananaTube.png
```

If `roms/ports/media/` already exists (it usually does once you have other ports), **merge** the `media`
folder so `media/box/BananaTube.png` is added without deleting other ports' pictures.

Some archive tools create an extra top-level folder. If you see `BananaTube.sh` inside another folder, move
its contents up one level into `roms/ports`.

## 3. First launch

1. Eject the card safely, put it back in the handheld and power on.
2. On the bottom screen, go to the **Ports** shelf. **BananaTube** appears there with the yellow banana
   play-badge icon (it may also appear in *Recently played* after the first launch).
3. Launch it. The top screen shows artwork/video and the bottom screen shows the controls.

On first launch BananaTube creates its state folder at `/data/home/.config/bananatube/`. Nothing needs to
be configured to browse: Home opens with trending topics, Search works from the top-right box, and videos
play anonymously. Signing in is optional — see [USER_GUIDE.md](USER_GUIDE.md#account-sign-in).

### Quick smoke test

- On **Home**, press **A** on a video card to open Details, then **A** (Play) or **START**.
- The first playback may take 10–20 seconds while `yt-dlp` solves YouTube's player challenge on the A55 CPU.
- Press **B** to stop, **X** to open Search, and **L3** to open Settings.

## Upgrading from 0.7.x or older (manual)

BananaTube 0.8.0 is the first release with the built-in updater, so an older copy must be updated by hand once:

1. Follow steps 1–2 above with the new 0.8.0 (or newer) ZIP. When asked, replace the existing files.
   Removing the old `roms/ports/BananaTube/` folder before extracting is the cleanest way.
2. Your settings, history, liked/saved library and signed-in account live in
   `/data/home/.config/bananatube/` and are **not** touched by replacing the app folder. Do not delete that
   folder.
3. Launch BananaTube and check **Settings › Updates** — it should show the installed version and the latest
   release.

From 0.8.0 onward use [in-app updates](UPDATES.md) instead.

## Uninstall

Make sure BananaTube is closed, then delete from the card:

- `roms/ports/BananaTube.sh` (the launcher on the Ports shelf)
- `roms/ports/BananaTube/` (the app, libraries and tools)
- `roms/ports/media/box/BananaTube.png` (the shelf picture)

Optional personal data (only if you want a completely clean removal):

- `/data/home/.config/bananatube/` (Logs, settings, history, local library, cache, updater staging and
  `account.conf`).

> If you were signed in, sign out from **Settings › Account** before deleting the folder if you want the
> refresh token revoked with Google. Deleting `account.conf` alone leaves the token valid at Google until it
> expires or is revoked at `myaccount.google.com/security`.

## Troubleshooting the install

| Problem | Fix |
|---|---|
| BananaTube is not on the Ports shelf | Make sure `BananaTube.sh` is directly in `roms/ports/` (not inside another folder), and the card is the **first** card. Reboot or reopen the Ports shelf to rescan. |
| Wrong icon appears | `media/box/BananaTube.png` is missing or the `media` folder was overwritten instead of merged. Copy it to `roms/ports/media/box/`. |
| "Missing extractor" or "Missing JS runtime" | The `BananaTube/tools/` files are missing — re-extract the whole ZIP, preserving every folder. |
| App starts with one screen dark or fails to open | Launch BananaTube from the **Ports** shelf on the handheld; it needs both displays. Make sure you are on an RG DS Plus. |
| Folders look like `roms/ports/BananaTube/BananaTube/...` | You extracted an extra level too deep. Move the inner files up so `VERSION` sits directly in `roms/ports/BananaTube/`. |
| ZIP won't extract | Update your archive tool, or try 7-Zip / `unzip`. Check free space on the card. |

For app-level problems see [USER_GUIDE.md › Troubleshooting](USER_GUIDE.md#troubleshooting).
