# Installing BananaTube

BananaTube is a **Ports** app for **BananaOS 0.8.1** on the **Anbernic RG DS Plus**. Until it is available in the
BananaOS Store, install it by extracting the release ZIP onto the handheld's SD card.

## Requirements

- Anbernic **RG DS Plus** (dual screens; the original RG DS is not tested).
- **BananaOS 0.8.1** (other 0.8.x versions likely work; please report issues).
- Access to the first SD card's **data partition** (`roms/ports` and `roms/ports/media`).
- Wi-Fi for browsing, streaming and in-app updates. No extra packages are needed on the handheld;
  BananaTube bundles its libraries, a fast resolver, `yt-dlp` + QuickJS fallback and uses BananaOS's Python 3
  for playback resolution and updates.

## 1. Download

Open the [**Releases**](https://github.com/richarddoo/BananaTube/releases) page and download the latest:

- `BananaTube-<version>-aarch64.zip`
- `BananaTube-<version>-aarch64.zip.sha256` (small text file with the expected checksum)

> **Which version?** Any 0.8.0 or newer release can update itself from now on. If you are installing for the
> first time, install the newest release. In-app updates do not exist in 0.7.x and older — those must be
> replaced by hand once.

### Verify the download (recommended)

Compare the ZIP's SHA-256 with the `.sha256` file (and the release page).

**Windows (PowerShell):** (replace `0.9.13` with the version you downloaded)

```powershell
Get-FileHash .\BananaTube-0.9.13-aarch64.zip -Algorithm SHA256
Get-Content .\BananaTube-0.9.13-aarch64.zip.sha256
```

**macOS / Linux:**

```sh
sha256sum -c BananaTube-0.9.13-aarch64.zip.sha256
# or: shasum -a 256 BananaTube-0.9.13-aarch64.zip
```

The hash in the file must match. Do not install a ZIP that does not match or came from somewhere other than
this repository's Releases page.

## 2. Copy to the card (network transfer preferred)

> **Safer on BananaOS 0.8.0 — transfer over the network.** BananaOS 0.8.0 currently has a known SD-card bug, so
> removing and reinserting the microSD card carries extra risk. When possible, leave the card in the handheld
> and copy the extracted files over Wi-Fi instead.

### Option A — Network transfer (recommended)

1. On the handheld, turn on its network file sharing in BananaOS Settings:
   - **SMB share:** enable **Share** under network settings; the data partition is exposed as the share
     `\\<handheld-ip>\banana` (login uses the share credentials shown in Settings, or guest if configured).
   - **SFTP/SSH:** if you have SSH enabled, connect with an SFTP client (or `scp`) to the handheld's IP.
2. On your computer, open the share or SFTP session and go to **`/data/roms/ports`** (in the SMB share this is
   `banana/roms/ports` / `roms\ports`).
3. Extract the release ZIP directly into that folder over the network so you end up with:
   ```
   roms/ports/BananaTube.sh
   roms/ports/BananaTube/
   roms/ports/media/box/BananaTube.png
   ```
   With `scp`/`sftp`, upload `BananaTube.sh`, the `BananaTube/` folder and `media/box/BananaTube.png` (create
   `media/box` if needed). If `media/` already exists from other ports, merge it — do not replace the whole
   `media` folder.
4. Make sure `BananaTube.sh` is in `roms/ports/` itself (not inside another folder). Then open **Ports** on the
   handheld and launch **BananaTube** — no reboot or card reinsertion needed.

### Option B — SD card reader (traditional)

Only do this if network transfer is not practical for you. **Power the handheld off completely first** (use
the power menu; don't pull the card while it's running or asleep), then:

1. Remove the **first** microSD card (the one with BananaOS and your Ports) and put it in your computer.
2. Open the card's data partition (`/data` on the handheld). You should see folders such as `roms`,
   `banana` and `home`.
3. Extract the ZIP into **`roms/ports`** so the final layout is:

```
roms/ports/BananaTube.sh
roms/ports/BananaTube/
    VERSION
    launch.sh
    bin/bananatube
    lib/...
    share/bananatube/...
    tools/extract_fast.py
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

1. If you used the SD card reader, eject the card safely, put it back in the handheld and power it on. If you
   transferred the files over the network, the handheld is already on.
2. On the bottom screen, go to the **Ports** shelf. **BananaTube** appears there with the yellow banana
   play-badge icon (it may also appear in *Recently played* after the first launch).
3. Launch it. The top screen shows artwork/video and the bottom screen shows the controls.

On first launch BananaTube creates its state folder at `/data/home/.config/bananatube/`. Nothing needs to
be configured to browse: Home opens with trending topics, Search works from the top-right box, and videos
play anonymously. Signing in is optional — see [USER_GUIDE.md](USER_GUIDE.md#account-sign-in).

### Quick smoke test

- On **Home**, press **A** on a video card to open Details, then **A** (Play) or **START**.
- Playback usually starts in about 2 seconds via the fast resolver; unusual videos may fall back to `yt-dlp` + QuickJS and take longer.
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
