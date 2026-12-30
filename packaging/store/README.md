# BananaOS Store submission

Ready-to-copy metadata and artwork for adding **BananaTube** to the BananaOS Store
(`Bananalinux/BananaLinux`), in the same layout as Twinana's `packaging/store`.

## Files

- `catalog-entry.json` — merge this object into the `apps` array in
  `store/catalog.json` (or let the maintainer do it).
- `icon.png` — 32×32 Store icon, copied to `store/apps/bananatube/icon.png`.
- `screen-home.png`, `screen-signedin.png`, `screen-search.png`,
  `screen-player.png` — 320×240 single-screen Store screenshots, copied to
  `store/apps/bananatube/`. The signed-in screenshot shows the algorithm Home
  with For You and personal topic tabs.

## Package layout

The existing Ports release ZIP (`BananaTube-<version>-aarch64.zip`) is used
directly. It has the same layout as Banana Kana's Store package:

```
BananaTube.sh
BananaTube/VERSION
BananaTube/launch.sh
BananaTube/bin/bananatube
BananaTube/...
media/box/BananaTube.png
```

The catalog entry installs it with `"root": "."` and
`"/storage/.config/rocknixds/bananatube"` as its destination;
`menu.folder` maps to `/data/store/apps/bananatube`, and the tile launches
`BananaTube.sh`. The version comes from `BananaTube/VERSION`.
`requires.bananaos` is `0.8.1` and `devices` is `rgds-plus` because that is what
BananaTube is currently tested on; adjust only after testing other versions or
the RG DS.

The in-app updater also works from this store layout: `apply-update.py` takes
the `BananaTube/` folder as the app and updates `BananaTube.sh` and
`media/box/BananaTube.png` in the folder beside it. User data stays in
`/data/home/.config/bananatube` and is not touched by a Store remove.

## Submitting

Open a GitHub issue on `Bananalinux/BananaLinux` (similar to the Twinana request)
titled **Add BananaTube (unofficial YouTube app) to the BananaOS Store**, briefly
describe the app, note BananaOS 0.8.1 / RG DS Plus testing, and link to this
folder and the latest release. Alternatively open a PR adding the files under
`store/apps/bananatube/` and the entry to `store/catalog.json`.

- Release repo: `richarddoo/BananaTube`
- Tags: `vX.Y.Z` (current `v0.9.12`)
- Asset: `BananaTube-X.Y.Z-aarch64.zip`
- License: MIT (bundled components keep their own licences)

## Suggested issue text

**Title:** Add BananaTube (unofficial YouTube app) to the BananaOS Store

BananaTube

An unofficial YouTube client for the RG DS Plus, made for BananaOS's two
screens: video plays on top while the bottom touchscreen has the player
controls, search, topic tabs and lists. Home uses BananaTube's own algorithm
for For You recommendations and personal topic tabs based on your
subscriptions and watch history, with subscriptions, history, playlists,
Shorts mode, comments, SponsorBlock, Return YouTube Dislike, DeArrow,
audio-only playback and offline video/music downloads. Optional Google sign-in
uses a one-time code (no password on the handheld); Takeout imports and a local
Liked/Saved library work without an account. Kids mode adds curated categories
and a parent PIN. Settings, history, downloads, library and any account stay in
`/data/home/.config/bananatube` when the app is removed.

Tested on the RG DS Plus with BananaOS 0.8.1. License: MIT (bundled components
keep their own licences).

A ready-made catalog entry, icon and screenshots are in
[`packaging/store`](https://github.com/richarddoo/BananaTube/tree/main/packaging/store).

Link: [https://github.com/richarddoo/BananaTube](https://github.com/richarddoo/BananaTube)
