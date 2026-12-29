# BananaTube user guide

BananaTube is a dual-screen YouTube client for the **Anbernic RG DS Plus** on **BananaOS**. The top panel is
for artwork and video; the bottom touchscreen holds the controls. Every screen works with both the buttons
and touch:

- While **browsing**, instructions sit in the footer of the **top screen**.
- While **a video is playing**, the top screen is clean video only and the bottom player shows compact
  button badges on its controls instead of a hint footer. After 8 seconds of playback with no input on the
  Player tab, the bottom screen switches to a dim idle view; the first touch only wakes it.

New here? Start with [INSTALL.md](INSTALL.md). Updating is covered in [UPDATES.md](UPDATES.md).

## The layout

```
┌───────────────────────────────────────────────┐
│  Top screen (1024×768):                        │
│  browsing → selected video artwork + hints     │
│  playing  → full video (16:9, black bars)      │
└───────────────────────────────────────────────┘
┌───────────────────────────────────────────────┐
│  Bottom touchscreen:                           │
│  header + Search, tabs, lists, player controls │
│  bottom dock: Home · Shorts · Subscriptions · You │
└───────────────────────────────────────────────┘
```

The dock has **Home**, **Shorts**, **Subscriptions** and **You**. Shorts sits between Home and
Subscriptions. **Subscriptions** shows recommended new videos from your subscribed channels — your
YouTube account's subscription feed when signed in, or a locally built feed from imported/local
subscriptions when signed out — and its **View Channels** button opens all subscribed channels. In
**Kids mode** the dock is reduced to **Home** and **You**. Press **Down** when you reach the end of a list (or scroll to the bottom) to move focus into
the dock; **Left/Right** move between dock items, **A** activates one, and **Up** or **B** returns to the
list. On Home you can also press **R** to open Shorts directly. In **Kids mode** the dock is reduced to
**Home** and **You**.

## Browsing

| Where | Controls |
|---|---|
| Home / Search / lists | **D-pad / left stick** move selection; **A** open Details; **START** play the selected video immediately; **Y** refresh (Home and lists; new search on Search); on Home, pulling down on the list or tab strip refreshes the current category with an on-screen loading spinner; **X** open Search on Home/Search; **L** open Library from Home; **R** open Shorts from Home (or use the Shorts dock button); **L3** Settings; **B** back / go Home; **SELECT** quit |
| Home tabs | **Left / Right** switch between **All** and the other tabs (signed in: your account shelves such as *Recommended*, *Recently uploaded*; signed out without an import: topic chips such as *All*, *Music*, *Gaming*, *Tech*…; signed out with imported data: **For You**, topic chips generated from your import — for example *Food & Cooking*, *Gaming*, *Music*, *Movies & TV*, *Technology* — and **Recent** at the end). The strip scrolls automatically to keep the selected chip and the next one peeking on the right, so it is clear more tabs are available. Touch a chip directly or drag the strip sideways with a finger. In **Kids mode** the first tab is **Recommended** and the rest are the parent-selected Kids categories in their custom order; a tiny right-edge arrow appears while more categories remain to the right and disappears at the end. |
| Channels and playlists | In lists, **A** opens Details for a video, or opens a channel/playlist card. In a channel or playlist, **B** returns to the previous page. |
| Touch | Tap cards to open, tap the dock, tabs and Search box. Drag the Home category strip sideways to reveal more tabs, then tap a chip to switch. On any Home tab, drag down from the list (or tab strip) to refresh the current category; release after the indicator changes to **Release to refresh**. Drag lists and the Details description to scroll. Swipe a Home/Subscriptions row left to slide it over and reveal the green Mark-as-watched panel, or a History row left for the red trash panel; tap the panel to act and drag it back right (or tap elsewhere) to close. |
| Load more | On **Subscriptions**, **History** and **Channel** pages, a **Load more (R)** bar appears at the bottom when YouTube has another page. Press **R** or tap the bar; items are appended below without moving your selection, and **R** is ignored while a page is loading. When everything is loaded the bar shows **End of list**. On the signed-out Subscriptions feed a partial next-video card peeks above the dock instead; tap it to open that video. |
| Lists | Rows share one layout with a rounded thumbnail, title, channel/views/age and duration; the focused row gets a white halo on a dark surface and plays/opens on **A**. |
| Details | **A** play · **X** open the video's channel · **L2 / R2** Like / Save (signed out; stored only on this device) · **R** Download · **Y** reload details · **B** back. Drag or **Up/Down** the description box to scroll. |
| Search | Open with **X** on Home (or tap the Search pill). The search screen has a focused field and on-screen keyboard: D-pad moves across keys, **A** types/activates, **X** toggles Shift, **Y** deletes the last character, **START** or the Search key submits, and **B** goes back. A query, YouTube URL, or 11-character video ID can be entered; a URL/ID opens Details directly. On results, **X** or the field reopens the keyboard, **Y** refreshes, **B** goes back. |

### Home, Subscriptions, You and History

- **Home (signed out)** starts on **For You** when you have imported history/subscriptions (up to 60
  local recommendations built from your profile). After an import, the old fixed topic list is replaced
  by personal topic tabs chosen from your own data (for example *Food & Cooking*, *Gaming*, *Music*,
  *Movies & TV*, *Fitness & Health*, *Technology*, *Comedy*), followed by *Recent*. Each topic tab has
  its own up to 40 recommendations based on your import; sections without enough candidates are left
  out. Without imported data, the generic *All*, *Music*, *Gaming*, *Tech*… tabs use YouTube searches
  and *Recent* combines local device history with imported history.
- **Refreshing Home:** on **any** Home tab — **For You**, every personal or generic topic, **Recent**,
  signed-in shelves and Kids Home — pull down on the list or tab strip to refresh the current category,
  or press **Y**. A pill with an animated loading spinner appears while the refresh runs (and a centered
  spinner accompanies full-page loading); the selected tab stays selected after refreshing.
- **How the imported profile is ranked:** watch history is weighted by recency (a 45-day half-life),
  repeat channel viewing, subscriptions, locally played videos and local Liked/Saved items. Topics are
  scored from your watched titles, subscribed channels and their recent uploads, then ordered by your
  affinity. For You and each topic are **recency-first**: fresh uploads from subscribed and watched
  channels are mixed with YouTube's own watch-next related lists (seeded from fresh uploads and recent /
  high-affinity videos), recent topic searches (keywords derived from your import, filtered to recent
  uploads), and topic/title similarity. The last 7 days are filled first, the last 2 weeks next, and
  videos older than 30 days are excluded; watched items are filtered out and per-channel/category caps
  keep one channel or topic from filling the list. Recommendations refresh automatically in the
  background when the local history or Liked/Saved library changes (at most about every five minutes
  while on Home); marking a video watched from Home/Subscriptions does not trigger a rebuild, so you can
  mark several and refresh yourself with **Y** or pull-down when ready.
- **Home (signed in)** shows **All** — your personalised YouTube TV home feed — and one tab per shelf the
  feed returned (for example *Recommended*, *Recently uploaded*, *Continue watching*, *Movies & TV for you*),
  up to 20 items per shelf.
- **Subscriptions** shows recommended new videos from your subscribed channels. Signed in, it uses
  YouTube's account subscription feed; signed out, it builds a local feed from imported/local
  subscriptions ranked by your watching and freshness (it refreshes automatically in the background and
  on **Y**). A partial next video peeks at the bottom when more items exist. The top-right **View Channels**
  button (or **X**) opens the full channel list, with a **Back** button/Search pill and **B** returning to
  the video feed. Signed-in channels are pulled from your YouTube account; signed-out channels come from
  imported/local subscriptions. Both lists are sorted using viewing history and the current subscription
  feed, and show real channel avatars (also used on channel cards in Search/Home). Open a channel to browse
  its videos; signed out, **L2** subscribes or unsubscribes locally.
- **You** shows your account card when signed in (with History, Library and Settings). Signed out it shows
  the sign-in prompt with **Import YouTube**, plus History, Library and Settings rows. Imported Subscriptions
  and local/imported History are available without signing in.
- **Home/Subscriptions swipe (signed out):** swipe a video row left to slide the row over and reveal the
  green eye panel; tapping it marks the video watched (records a full watch in local history), removes it from
  the current list and shows a **Marked as watched** toast. Marking several does not rebuild recommendations;
  refresh Home/Subscriptions with **Y** or pull-down when you want them refreshed.
- **History** (signed in) is your YouTube watch history; signed out, **History** combines local plays with
  imported watch-history entries. The top-right **Clear all history** button (**X**) clears local/imported
  history, or asks YouTube to clear your account history when signed in. Swipe a row left to slide it over
  and reveal the red trash panel and tap it (or use the row's 3-dot menu → **Remove from history**) to delete
  one video; a **Removed from history** toast confirms it (signed in removes it from your YouTube watch
  history too). **Y** reloads it and *Recent* on Home shows the same local + imported list.
- **Library**:
  - signed in → your YouTube playlists; **A** opens one, **Y** refreshes.
  - signed out → local **Liked** and **Saved** videos. **Left/Right** or the tabs switch between them; items are
    stored only on the device and capped at 200 each.

## Importing YouTube data without signing in

BananaTube can build a local profile from a Google Takeout export instead of a Google account.

1. On the signed-out **You** screen choose **Import YouTube** (or press **Y**).
2. On a phone or computer on the same Wi-Fi, open the address shown on screen (`http://<device-ip>:8765/`).
3. At **takeout.google.com** choose **YouTube and YouTube Music**. Open **All YouTube data included**
   (the button showing how many types are selected), choose **Deselect all**, tick **History** and
   **Subscriptions**, then **Next step**. Under **Multiple formats** set **History** to **JSON** (HTML also
   works). Create the export and download the ZIP. Leave playlists, music, comments, videos and the other
   types unchecked to keep the archive small.
4. On the upload page choose the `.zip` and press **Import on BananaTube**. You can also upload
   `subscriptions.csv`, `watch-history.json` or `watch-history.html` separately.

What happens:

- **Subscriptions** are stored locally and also generate a signed-out recommended-videos feed from their
  latest uploads, ranked by viewing history and freshness, plus a **View Channels** list. Open a channel
  and press **L2** to subscribe or unsubscribe locally. Existing imports are picked up automatically on
  update — there is no need to clear or reimport.
- **History**: up to 5,000 newest watch-history entries are imported (large HTML histories are streamed).
  The signed-out **History** screen and **Recent** Home topic combine these with local `history.tsv`.
- **For You and personal topic tabs**: when subscriptions or history exist, Home's first tab becomes
  **For You** with up to 60 local recommendations, and up to 7 topic tabs generated from your import
  appear next (ordered by your viewing/subscription affinity) before *Recent*. Each topic tab holds up
  to 40 recommendations built from the same import. Press **Y** on Home, pull down on the list or tab
  strip, or press **Rebuild For You** on the Import screen to refresh everything (a loading spinner
  shows while it rebuilds). New picks replace the old list after completion (about 2–6 seconds on
  later refreshes, or roughly 10–20 seconds for the first build after an import with a large history
  on Wi-Fi: the most relevant channel uploads are checked every time, while other upload feeds and
  watch-next/recent-search results are cached briefly and reused so refreshes stay quick); previous
  picks and tabs stay visible while it rebuilds.
  If you have watched or liked/saved videos on the handheld, those are included as strong signals.
- **Shorts** (signed out) uses a rotating video from your imported history/subscriptions (then local
  history or For You picks) only as an anonymous seed for the Shorts feed; the seed itself is not shown.
  If seeding fails, it falls back to the generic anonymous Shorts feed.
- **Clear imported data** (tap twice within four seconds) removes imported subscriptions, history and
  recommendations. Videos you played on this handheld stay in `history.tsv`.
- The upload page is temporary: it stops when you leave Import or quit the app, allows one upload at a
  time and is capped at 48 MB. If you reopen Import, reload the page from the new address — an old page
  shows **This upload page expired**. Keep the Import screen open while uploading and use trusted Wi-Fi;
  while open, the page is reachable by other devices on the same network.
- Imported data stays on the handheld. Building For You/topics sends anonymous HTTPS requests to
  YouTube using watched/liked/saved video IDs, subscribed channel IDs, the channel IDs of recently
  watched channels and topic keywords derived from imported titles (for watch-next lists, recent topic
  searches and public channel upload feeds); no account token is used.

## Kids mode

Kids mode gives children a smaller, curated YouTube experience while keeping the same clean two-screen UI.
Turn it on under **Settings › Kids** (see [Settings › Kids tab](#kids-tab)). While it is on:

- **Home** becomes **BananaTube Kids** with **Recommended** always first, followed by the parent-selected
  category tabs for the chosen content level in their custom order. The category strip peeks the next chip
  on the right, shows a tiny right-edge arrow while more categories remain (hiding it at the end), and can
  be scrolled with a finger or **Left/Right**. Videos come from **trusted kids channels only** (for example
  Super Simple Songs, CoComelon, Little Baby Bum, Pinkfong, Little Angel, Ms Rachel, Sesame Street, Bluey,
  Peppa Pig, PBS KIDS, Numberblocks, Alphablocks, CBeebies, Blippi, Nat Geo Kids, SciShow Kids, Wild Kratts,
  Art for Kids Hub, StoryBots, NASA Space Place, Science Max, Operation Ouch, Horrible Histories, BBC Earth
  Kids, mathantics, Mark Rober, Crash Course Kids, Cosmic Kids Yoga and ChildrenPlayTV). The channel catalogue
  and categories are built into the app per content level; parents choose which categories appear.
- **How the Kids feed is mixed:** each feed blends recent uploads from the category's trusted channels,
  topic searches restricted to those channels, and watch-next related videos seeded from recent Kids
  activity. Sources rotate on refresh, results are balanced across categories and channels, recently watched
  videos are pushed down, and categories such as Gaming and Anime mix multiple trusted channels/shows
  instead of repeating one series. Every built-in category is checked to return trusted videos for every
  content level; for example, **Bluey** uses official Bluey, ABC Kids and CBeebies clips since the official
  Bluey channel alone no longer exposes its uploads through the normal channel feed. **Recommended** mixes
  the parent-selected categories; a category tab focuses on that category. Successfully loaded tabs are
  cached in memory for up to 5 minutes, so switching back to a recently opened tab is instant; press **Y**
  on Home for fresh recommendations. If a feed cannot load at all, Home shows **Could not load Kids feed**
  with a **Refresh (Y)** button instead of an empty category.
- **Content levels and categories** (chosen in **Settings › Kids**, and changed any time by a parent):
  - **Preschool (2–5)** — default tabs: Songs, ABC & 123, Learning, Animals, Stories, Shows, Bluey,
    Cartoons, Anime, Gaming. Optional tabs: Space, Things That Go, Colors & Shapes, Nature, Bedtime,
    Disney & Friends, Drawing & Colors, Yoga & Movement.
  - **Younger (6–8)** — default tabs: Science, Animals, Numbers, Letters, Space, Drawing, Stories, Blippi,
    Cartoons, Gaming, Anime. Optional tabs: History, Engineering, Math, Body, Yoga & Movement, Music,
    Nature, Bluey.
  - **Older (9–11)** — default tabs: Science, Space, Animals, History, Engineering, Math, Body, Drawing,
    Cartoons, Gaming, Anime. Optional tabs: Nature & Earth, Coding & Tech, Puzzles & Riddles,
    World & Geography.
  - Each level remembers its own category selection and order. Open **Settings › Kids › Kids Home
    categories** to toggle and reorder categories; **Recommended** is always first and cannot be removed,
    and at least one category must stay selected.
- **Search** is a parent switch. When allowed, the Search box and **X** open a kids-only search: only videos
  from the trusted kids channels for the current level are shown, and URLs / video IDs cannot be opened.
  When turned off, the Search box disappears and **X** does nothing.
- **Hidden / locked features:** Shorts, Subscriptions, Channel pages, the Up next tab, Comments,
  Likes/Saves, the local Library, watch History, account/sign-in screens and DeArrow/Return YouTube Dislike
  extras are hidden or blocked. Playback shows only **Player** and **Info** tabs. SponsorBlock skipping,
  quality, audio-only, speed and volume controls still work.
- **No normal history side effects:** Kids playback is never added to local `history.tsv` and is never sent
  to YouTube watch history, even if an account is signed in. Instead a small separate local Kids activity
  file (`kids_history.tsv`) records video ID, channel ID, category, level, start time and watched/duration
  seconds. It is used only to personalise Kids Home and is ignored by normal Home, Search, For You and
  History. Clear it with **Clear activity** (tap twice) in **Settings › Kids › Kids Home categories**;
  normal history and your account are untouched, and existing normal history returns when Kids mode is off.
- **Kids mode feed loading:** feeds are cached per tab for 5 minutes after the first load, so moving between
  recently opened categories is instant; press **Y** on Kids Home to refresh the current tab. If a tab shows
  **Could not load Kids feed**, wait for Wi-Fi and press **Refresh (Y)**. A tab that loads empty shows
  **No videos for this topic** (press **Y** or switch tabs); this is rare now that every built-in category is
  checked for trusted videos.
- **Dock and You:** the dock keeps **Home** and **You**. The **You** page shows the active Kids level/Search
  state and two PIN-locked rows: **Parent controls** (opens Settings) and **Exit Kids mode**.
- **Leaving Kids mode:** choose **You › Exit Kids mode** and enter the PIN, or open Settings with the PIN,
  go to **Settings › Kids** and turn **Kids mode** off. Leaving Settings locks parent controls again. Kids mode
  stays on across restarts until a parent turns it off.

### Parent PIN keypad

Settings and **You › Parent controls/Exit Kids mode** ask for a 4-digit parent PIN:

- Enter digits on the on-screen keypad with touch, or move with the **D-pad** and press **A**; **B** or the
  **Cancel** button cancels and returns to the previous screen (keyboard **X/Y** also cancel).
- **Clear** empties the entry; **Back** deletes the last digit. Four digits submit automatically; the PIN is
  shown only as four dots/circles and is never displayed or written to `log.txt`.
- Five wrong attempts lock the keypad for **30 seconds** (a countdown is shown); cancelling and reopening the
  prompt does not reset the lockout.
- If Kids mode is on and you forget the PIN, recovery requires file access to `settings.conf` (see the
  troubleshooting table); the PIN itself cannot be recovered because only a salted hash is stored.

## On-screen keyboard

Search uses BananaTube's yellow rounded keyboard with the same layout as BananaOS's keyboard:

| Layer | Keys |
|---|---|
| Lowercase / digits | `1234567890` / `qwertyuiop` / `asdfghjkl;` / `zxcvbnm,./` |
| Shift layer (X or Shift) | `!@#$%^&*()` / `QWERTYUIOP` / `ASDFGHJKL:` / `ZXCVBNM<>?` |
| Symbols layer (`#+=` / `abc`) | ``~`'"-_=+\|`` / `[]{}<>()!?` / `@#$%^&*;:/` / `,.?!@#&*-_` |

- **D-pad** moves between keys (jumping across the wide keys); **A** types the selected key; **B** deletes
  the previous character (or goes back when empty); **X** toggles Shift; **Y/START** submits; the on-screen
  **Done** key also submits.
- Function row: **Shift**, **#+=** (toggles the symbols layer; shows **abc** while active), **Space**,
  **Del**, **Done**.
- Touch any key directly, including **Shift**, **#+=**, **Space**, **Del** and **Done**.
- Input limits: search box 120 characters; URL/ID box 320 characters. Text is UTF-8 safe when deleting.

## Player

The player has four bottom-screen tabs: **Player**, **Up next**, **Comments** and **Info**. Press **R** to
cycle Player → Up next → Comments → Info, tap the tabs in the bottom navigation bar, or use **Left/Right**
on the Up next/Comments/Info pages.

### Player tab

The Player tab shows the video title and channel, a close button, the seek bar with elapsed/duration time,
**−30 / −10 / play-pause / +10 / +30** controls, and four quick tiles: **Quality**, **Speed**, **Audio only**
and **Picture, volume** (**More**). Small button badges on the controls and tiles show the matching
handheld shortcut (for example **A** on play/pause, **B** on close, **Y** on Quality, **L** on Audio only),
replacing the old hint footer. The play/pause icon always reflects the real playback state.

| Control | Button / touch |
|---|---|
| Pause / resume | **A** or **START**, or the yellow play/pause circle / mini-player play button |
| Close video and return | **B** or the top-right **X** button |
| Seek −10 s / +10 s | **Left / Right**, or the −10 / +10 circles |
| Seek −30 s / +30 s | **L2 / R2**, or the −30 / +30 controls |
| Scrub | Touch or drag the progress bar; seeks clamp at 0:00 and at the video end |
| Quality | **Y** or the **Quality** tile opens **Options** on the Quality row: **360p** (faster, saves data/CPU), **480p** or **720p** (sharpest, most CPU/data). Choosing reloads the stream at the current position. |
| Speed | The **Speed** tile opens **Options** on the Speed row: 0.75×, 1×, 1.25×, 1.5× or 2× |
| **Fit / Fill** | The **Picture, volume** (**More**) tile opens **Options** on the Picture row: **Fit** (default; keeps the whole frame, letterboxing wider videos) or **Fill** (zooms to remove black bars, cropping the sides). Works for any video ratio; changing quality or refreshing keeps the chosen mode. |
| **Video volume** | In **Options**, use **Volume −** / **Volume +** (5% steps) or the bar/percentage readout. This is mpv video volume (0–150%), separate from the handheld's **Device volume**. |
| Audio-only | **L** during playback, or the **Audio only** tile: disables video decoding and shows a clean dark top screen while audio keeps playing |
| Undo | **X** or the **Undo skip** pill jumps back to the position before the last seek or SponsorBlock skip |
| Options sheet | **More** / **Quality** / **Speed** tiles open the same **Options** sheet: 60% dimmed background, **Options** header, **Quit app** (**SELECT**), **App settings** (**L3**, also tappable), **Done**, and rows for Quality, Speed, Picture and Volume. D-pad moves focus with a white outline, **A** selects/changes, **B** closes the sheet without stopping playback. |
| Switch player tab | **R** cycles Player / Up next / Comments / Info, or tap the bottom tabs |
| Settings | **L3** |

While playing, the top screen stays free of UI. When the video ends you get a **Finished** screen;
**A/Y/START** replays, **B/X** returns.

**Messages:** the slot under the transport controls shows one message at a time. A headphone disconnect
takes priority and shows **Headphones unplugged. Press A to resume.** in yellow; it clears when you resume
or seek. Otherwise an **Undo skip** pill (with **X** badge) appears for 5 seconds after a seek or
SponsorBlock skip, and disappears when used or when the 5 seconds expire.

**Headphones:** if wired earphones are unplugged or Bluetooth headphones disconnect, playback pauses
automatically (video, audio-only/music and Shorts) and the play icon switches to Play. The audio route is
refreshed before you resume with **A/START** or the play button. Plugging in wired earphones or connecting
Bluetooth headphones while playing moves the sound to them without pausing.

**Idle screen:** after 8 seconds of playback on the Player tab with no touch or button input, the lower
screen switches to a near-black (#070707) idle view showing a dim title, thin progress bar and time. It
never appears while paused, buffering, when the video has ended, while the Options sheet is open, or on
another tab. The first touch only wakes the controls (it does not press anything); physical buttons wake
and act immediately. The idle view redraws at most once per second.

### Up next, Comments and Info tabs

These three tabs share a compact **mini player** at the top: a yellow play/pause circle on the left,
the title and elapsed / duration time, and a thin progress bar across the panel. Tap the circle to
pause/resume or use **A/START**. **B** returns to the Player tab; **Y** opens Options; **X** undoes the
last skip/seek; **L** toggles audio-only; **L3** opens Settings; **R** or the bottom tabs switch tabs.

### Info tab

Shows channel, views/published date, Return YouTube Dislike counts and rating, and the description.
**Up/Down** scrolls the description; **A/START** toggles pause; **Left/Right** switch tabs.

### Up next tab

A list of related videos from the same video's page: three rows at a time, each with thumbnail, title,
channel and duration. **Up/Down** selects, **A** or tapping a row opens that video's **Details** page
(leaving playback); **B** returns to the Player tab. Thumbnails are loaded only while Up next is open and
freed when you leave the tab.

### Comments tab

A read-only view of the video's comments that keeps playing underneath, so you can scroll through them
while watching. The first page (about 20 top-level comments) loads when you open the tab; **Load more
comments** at the bottom fetches the next page, and scrolling to the bottom also loads the next page once.
Each comment shows author, text, age, likes and reply count. If a comment has replies, a **View N replies**
button appears under it — **replies are only downloaded when you tap that button**, just like YouTube, one
thread at a time. After loading, replies appear indented under the comment (up to 30 per thread; if there
are more, a **Load more replies** button appears). A failed reply load shows **Retry replies**. Nothing is
fetched for comments you never open, keeping data use light.

| Control | Action |
|---|---|
| Touch drag / **Up/Down** | Scroll comments |
| **L2 / R2** | Scroll one page |
| **Tap View N replies** | Fetch and show replies for that comment (tap again for more replies) |
| **Tap Load more comments** / auto at bottom | Fetch the next page of top-level comments |
| **A / START** | Pause / resume the video |
| **Left / Right / R** | Switch tabs (Player / Up next / Comments / Info) |
| **B** | Back to the Player tab |
| **Y / X / L / L3** | Options sheet / undo last skip or seek / audio-only / Settings |

### Volume indicators

- **Video volume** — mpv playback volume (0–150%), controlled in the **Options** sheet with **Volume −** /
  **Volume +** and shown there as a bar and percentage.
- **Device volume** — the handheld's physical volume keys; shown as the system device-volume overlay fed by
  BananaOS (`/run/banana/osd`). It is separate from video volume.

### Quality and performance

BananaTube decodes with software libmpv tuned for the RG DS Plus (no hardware video decoding is exposed by
BananaOS): `profile=fast`, `vd-lavc-fast`, `vd-lavc-skiploopfilter=nonref`, `framedrop=decoder+vo`, and small
demuxer caches. 360p uses the least CPU and data; 480p is sharper; 720p gives the sharpest image but uses
the most CPU, decoder memory and data. Audio-only uses even less CPU. Very high bitrate video, stutters
or long buffering on weak Wi-Fi can be improved by switching to 360p, using Audio-only, or moving closer
to the router.

If a stream URL expires or errors (HTTP 403/stall), BananaTube automatically re-extracts the stream and
resumes at the current position (once). If it still cannot continue, press **Y** to retry.

## Shorts mode

Open **Shorts** from the bottom dock (between Home and Subscriptions) or press **R** on Home. Then rotate
the RG DS Plus **90° counter-clockwise** so the top screen becomes the **left** panel and the bottom
touchscreen becomes the **right** panel (the device has no accelerometer, so rotation is manual). The left
panel shows the current Short upright; the right panel becomes a 480×640 portrait touch UI.

```
   Left panel (top screen)       Right panel (bottom touchscreen)
   ┌───────────────┐             ┌────────────────────┐
   │               │             │ Shorts    [Home]   │
   │   Short video │             │ Title / channel    │
   │   (portrait)  │             │ [ Previous Short ] │
   │               │             │ [ Next Short     ] │
   │               │             │ [ Pause ] Comments │
   │               │             │ status / prefetch  │
   └───────────────┘             └────────────────────┘
```

When you're signed in, the feed uses your YouTube account's Shorts recommendations (the same account as
Home). Signed out, it seeds YouTube's anonymous Shorts sequence with a rotating video from your local
profile (recent subscribed-channel/history videos, then For You picks) and falls back to the generic
anonymous sequence if the seed fails or there is no local profile. With **Save watch history** on and signed in, Shorts you watch use the same watch-history
reporting as normal videos so your recommendations keep learning. The first clip starts as soon as the
feed returns it while the rest of the feed loads in the background. Stream links for up to the next three
Shorts are resolved in parallel right away, their small audio tracks are fetched first, and once you've
stayed on a Short for a moment the video is downloaded in 1 MiB HTTPS Range chunks into `cache/shorts/`
(skipping clips over 120 s or too large, capped at 72 MiB total). Swiping to a Short whose video download
is not finished plays from its already-resolved stream link immediately with the prefetched local audio
(no re-resolution wait and no missing sound), and rapid swipes pause background video downloads so the
selected Short gets full bandwidth; stale work is cancelled and partial files are removed. Audio is
loaded together with the video so sound starts in sync from the first frame (there is no delayed audio
after the Short has already started playing). On the RG DS Plus a fully prefetched Short starts almost
instantly (~0.1 s) and a resolved stream starts in roughly 0.8-1 s. Leaving Shorts mode deletes the
prefetch cache.

Shorts mode also includes **Video volume - / Volume +** buttons on the right panel (with a video volume
indicator) and shows the handheld's **Device volume** overlay when you press the physical volume buttons,
just like the normal player.

| Where | Control |
|---|---|
| Browse Shorts | Swipe **up** for next, **down** for previous on the right touchscreen; or tap **Next Short / Previous Short**. Buttons: D-pad directions are mapped to the rotated screen (screen **Up/Left** previous, **Down/Right** next); **R** next, **L** previous, **L2/R2** also step |
| Pause / resume | Tap **Pause/Play**, or **A / START** |
| Volume | Tap **Volume - / Volume +** on the Shorts panel (with a temporary video-volume indicator), or use the handheld's physical volume buttons to change and show **Device volume** |
| Comments | Tap **Comments**, or **X**: read-only, scrollable comments for the current Short (same 20-per-page loader as the player). Drag the list or **Up/Down** to scroll; tap **Load more comments**; **A/Y** loads more; **Back** / **B** / **X** closes comments; **Home** exits to Home; **L/R** leave comments and change Short |
| Retry errors | Tap **Retry** or press **Y** if the current Short fails to resolve/play; if the feed fails, tap **Retry feed** or press **Next** at the end to retry |
| Home | Tap **Home** (top right, on both the Shorts panel and the comments view) to jump straight back to Home. Pressing **B** exits Shorts to the screen you came from; if Home was still loading it loads now |
| Pause / quit | **SELECT** quits BananaTube |

Shorts quality uses the same **Quality** preference as normal videos as a portrait tier (360p or 480p; 720p uses the 480p portrait tier):
360p targets about 360×640 (lighter on CPU/data), 480p targets about 480×854. Cached Shorts are decoded
with the single libmpv instance; the top panel uses mpv rotation so the portrait video is upright when
the handheld is held sideways. If the right panel says **Next short: streams on swipe** (for example a
clip over two minutes or weak Wi-Fi), swiping still works immediately and streams that Short normally.

## Settings

Open Settings with **L3** from browsing, the player, or **You › Settings** (also the Settings button in the
player). **L / R** switches between the five tabs (**SponsorBlock**, **Features**, **Account**, **Updates**,
**Kids**); **B** closes Settings. Preferences save automatically in
`/data/home/.config/bananatube/settings.conf`. In **Kids mode**, opening Settings asks for the parent PIN
first and returning to browsing or playback locks Settings again when you leave.

### SponsorBlock tab

SponsorBlock reads community-marked segments from `sponsor.ajay.app` and skips them during playback.

- **Skip segments** master switch.
- Category toggles: **Sponsor**, **Self-promotion**, **Interaction**, **Intro**, **Outro**, **Preview**,
  **Filler** (all on by default; each can be turned off).
- Segments are cached per video for speed; **X** in the player undoes the last skip.

### Features tab

| Toggle | Effect |
|---|---|
| **Return YouTube Dislike** | Shows community likes, dislikes and rating in Details and the Info tab |
| **DeArrow titles** | Replaces titles with community-voted DeArrow titles where available |
| **Hide Shorts** | Filters Shorts out of feeds and search results; turn off to see Shorts as *Short* cards |
| **Save watch history** | While signed in, reports playback progress so Home's recommendations learn from what you watch |

Each feature can be disabled independently; when off, the corresponding third-party service is not queried.

### Account tab

Shows either the sign-in prompt (with an important risk notice), the device-code waiting screen (verification
URL, one-time code, Cancel, Back), or the signed-in account card with **Sign out** and Back. See
[Account sign-in](#account-sign-in) below.

### Updates tab

See [UPDATES.md](UPDATES.md). The tab shows:

- **Installed: v0.9.11** and **Latest: vX.Y.Z** (once a check finishes).
- Status line: checking / update available / downloading progress / update downloaded and verified / up to
  date / error.
- **Check for updates** and a primary button that changes with state: **Download & install** → **Restart &
  update**.
- With buttons: **D-pad** moves between the two buttons, **A** activates, **B** leaves Settings. Touch works
  on both buttons. A check also runs quietly on launch.

Updates are applied on restart by the launcher. User data in `/data/home/.config/bananatube/` is never
touched by an update.

### Kids tab

Open **Settings › Kids** (fifth tab) to set up parental controls. **D-pad Up/Down** moves through the rows,
**A** activates, **Left/Right** changes the content level when that row is focused, **B** leaves Settings,
and every control also works by touch:

| Control | What it does |
|---|---|
| **Kids mode** switch | Turns Kids mode on or off. If no PIN exists yet, turning it on starts the create-PIN flow. Kids mode stays on across restarts. |
| **Content level** | **Preschool (2–5)**, **Younger (6–8)** or **Older (9–11)**. Changes the curated Home categories/tabs and trusted channel list; changing it while Kids mode is on reloads Kids Home to the new level and returns navigation to Home. Each level remembers its own category choices. |
| **Allow search** | Shows or hides Search in Kids mode and switches kids-only filtered search on/off. |
| **Kids Home categories** | Shows how many categories are selected and opens the category picker for the current level (see below). |
| **Set parent PIN** / **Change parent PIN** | Creates a 4-digit PIN (enter twice to confirm) or verifies the current PIN before choosing a new one. |
| **Remove parent PIN** | Verifies the current PIN and removes it. Disabled while Kids mode is on — turn Kids mode off first. |
| **Back (B)** | Closes Settings (as does **B** on the device). |

The Kids tab shows a short summary and a status note after changes. While Kids mode is on, the page reminds
you that leaving Settings locks parent controls again. The parent PIN is stored in `settings.conf` as a salted
hash (not plaintext) and never appears in logs or screenshots.

#### Kids Home categories

**Kids Home categories** opens a two-column toggle page for the current content level. **Recommended** is
always the first Home tab and is not listed in the picker; the selected categories appear after it in the
same order as this page. Every row has a 3-line drag handle on the left. Changes save automatically: the
selected order is stored as `kids_cats_0`, `kids_cats_1` and `kids_cats_2`, and the full category page order
as `kids_cat_order_0`, `kids_cat_order_1` and `kids_cat_order_2` in `settings.conf`. Reordering reloads Kids
Home if Kids mode is on.

- **Touch reorder**: press and drag a category's 3-line handle. The card lifts and follows your finger, its
  destination slot highlights, and categories reorder live; release to save. A just-tapped handle selects
  the row without dragging.
- **Controller/keyboard reorder**: select a category with the **D-pad**, then press **L2** / **R2** to move
  it one position earlier or later.
- **Toggle**: **A** or a tap on the row body toggles the focused category. At least one category must stay
  selected. Disabled categories keep their place in the order for when they are turned on again.
- **Y** or **Defaults** restores that level's default category set and default order.
- **X** or **Clear activity** clears local Kids watch activity after a second tap/press within 4 seconds. This
  resets Kids recommendations by deleting `kids_history.tsv`; normal `history.tsv`, the liked/saved library
  and your YouTube account are not touched.
- **B** or **Back** returns to **Settings › Kids**; **L / R** leaves the picker and switches Settings tabs.

## Account sign-in

Signing in is optional. It is intended for people who want their real YouTube recommendations in BananaTube
and understand the risk of using an unofficial TV client.

1. Open **Settings › Account** and choose **Sign in with Google**.
2. BananaTube requests a one-time device code from Google and shows a URL (`google.com/device`) and a short
   code on screen. The code expires after about 30 minutes.
3. On your phone or computer, open `google.com/device`, enter the code and approve access for YouTube.
4. BananaTube receives an access token and a refresh token, loads your account name for display, saves the
   account locally and switches Home to your personalised feed.

**How tokens are stored:** the refresh token and display name are saved in
`/data/home/.config/bananatube/account.conf`; access tokens stay in memory. Tokens are never written to
`log.txt` or included in crash reports. BananaTube talks directly to Google/YouTube over HTTPS and never
sends your account token to SponsorBlock, Return YouTube Dislike, DeArrow or thumbnail servers.

**Signing out:** Settings › Account › Sign out deletes `account.conf`, clears tokens from memory and sends a
best-effort revocation request to Google. You can also revoke access at `myaccount.google.com/security`
(Third-party connections). Local settings, Liked/Saved items and history remain.

**Privacy warning on BananaOS:** `/data` is exFAT with open permissions (`fmask=0000`), so `account.conf` is
readable by any process on the handheld and file permissions cannot lock it down. If you lend, sell or
return the device, sign out first. This is documented in [SECURITY_AUDIT.md](SECURITY_AUDIT.md) (R-01).

**Watch history reporting:** when signed in and **Save watch history** is on, BananaTube fetches YouTube's
TV playback-tracking URLs while starting a video and sends progress pings (start, pause/resume, periodic
updates, final position) using your account token. Turn it off under **Settings › Features** to stop
reporting (playback itself continues to work anonymously). Cancelled/stopped playbacks may still have sent
the pings from earlier in the session. **Kids mode** suspends watch-history reporting and normal
`history.tsv` recording while it is on (keeping only the separate local `kids_history.tsv` for Kids
personalisation), and hides its feeds and account features until Kids mode is turned off.

**What works signed out:** browsing topics, For You and personal topic tabs after a Takeout import, local imported Subscriptions,
local + imported History, search, details, channels, playback, quality, SponsorBlock, RYD/DeArrow,
audio-only, local **Liked/Saved** library, on-screen keyboard, and in-app updates. Signing in is optional;
You shows History, Library, Settings and the Import button.

## On-screen messages and overlays

- SponsorBlock skips and seeks offer an **Undo skip** pill in the Player tab's message slot for 5 seconds;
  **X** or tapping the pill undoes it and jumps back to the previous position. The yellow headphone-unplugged
  message has priority over the pill.
- Quality changes, audio-only toggles, pause after wake and extraction errors show a short message on the
  player or a dialog (e.g. **Resolving…**, **Stream URL expired or denied** with **Y** retry).
- Pressing the handheld's volume keys shows the **Device volume** card; video volume is adjusted and shown
  in the **Options** sheet (bar + percentage). They are independent.
- While a video or Short is playing, closing the lid turns off the panels but audio continues; BananaTube
  temporarily disables BananaOS lid sleep and restores it when playback stops or the app exits. Opening
  the lid again relights both panels and redraws the video and controls. When the device actually sleeps
  (for example with nothing playing), BananaTube pauses on wake instead of continuing unexpectedly.

## Files and data locations

| Path | What |
|---|---|
| `/data/roms/ports/BananaTube.sh` | Ports shelf launcher |
| `/data/roms/ports/BananaTube/` | App, libraries, tools, fonts and licences |
| `/data/roms/ports/media/box/BananaTube.png` | Shelf picture (256×256) |
| `/data/home/.config/bananatube/settings.conf` | SponsorBlock/feature/quality/Kids preferences, content level, Search switch, per-level Kids Home category selections (`kids_cats_0/1/2`) and full category order (`kids_cat_order_0/1/2`), and salted+hashed parent PIN |
| `/data/home/.config/bananatube/history.tsv` | Local Recently played list (video ID/title/channel/duration); not written during Kids mode; kept when imported data is cleared |
| `/data/home/.config/bananatube/kids_history.tsv` | Kids-only watch activity (video ID/channel ID/category/level/start/watched/duration seconds) used only to personalise Kids Home; never read by normal mode or sent to YouTube; deleted by **Clear activity** |
| `/data/home/.config/bananatube/imported_subs.tsv` | Imported Takeout subscriptions plus local subscriptions (removed by Clear imported data) |
| `/data/home/.config/bananatube/imported_history.tsv` | Imported Takeout watch history, up to 5,000 entries (removed by Clear imported data) |
| `/data/home/.config/bananatube/subscription_feed.tsv` | Cached signed-out Subscriptions feed from subscribed channels' latest uploads, ranked by viewing history/freshness (rebuilt automatically; removed by Clear imported data) |
| `/data/home/.config/bananatube/recommended.tsv` | Local For You recommendations and build timestamp (removed by Clear imported data) |
| `/data/home/.config/bananatube/home_topics.tsv` | Personal topic tabs generated from your import, with up to 40 cached recommendations per topic and a build timestamp (removed by Clear imported data) |
| `/data/home/.config/bananatube/rss_cache.json` | Cached public upload feeds for subscribed/recently watched channels; the most relevant feeds are refreshed on every rebuild and the rest reused for up to 3 hours (removed by Clear imported data) |
| `/data/home/.config/bananatube/related_cache.json` | Cached public watch-next lists and recent topic-search results, reused for up to 30 minutes so later refreshes are quick (removed by Clear imported data) |
| `/data/home/.config/bananatube/library.tsv` | Local Liked/Saved library (signed out; unavailable in Kids mode) |
| `/data/home/.config/bananatube/account.conf` | Optional Google refresh token + display name |
| `/data/home/.config/bananatube/cache/` | Thumbnails, channel avatars (including resolved local subscription avatar URLs), SponsorBlock segments, RYD/DeArrow metadata, anonymous resolver visitor ID |
| `/data/home/.config/bananatube/update/` | Staged in-app update (`pending.zip`, checksum, version) |
| `/data/home/.config/bananatube/update.log` | Installer log for in-app updates |
| `/data/home/.config/bananatube/log.txt` | Current run log (`log.prev.txt` = previous run); parent PIN digits are never logged |

## Troubleshooting

| Symptom | What to try |
|---|---|
| Home or Search is empty / "network" error | Check Wi-Fi; press **Y** to refresh. Very slow networks may time out — try again. |
| "Extracting video" or "Resolving" takes long or fails | A normal video usually resolves in about 0.4–0.6 s with the in-process native resolver; most remaining start-up time is the CDN fetch for the first video frames. If it falls back to yt-dlp + QuickJS on the A55 it can take 10–20 s. Make sure the video is not live (live streams are not supported). Press **Y** to retry after an error. Check **Settings › Updates** — a newer release may carry a refreshed resolver and yt-dlp. |
| Video plays but no sound | Check the handheld's **Device volume** with the physical volume keys, and the player's **Video volume** (+ button). Audio-only is **L**. |
| Playback stops with "Stream URL expired or denied" | Press **Y** to retry; BananaTube re-extracts the stream automatically once. |
| Subtitles? | BananaTube does not render YouTube subtitles; it is designed for video + audio with plain on-screen controls. |
| Channel/playlist History shows "Session expired" | Your Google session was revoked/expired. Sign in again in **Settings › Account**. |
| Update check says "Could not reach GitHub" | Connect Wi-Fi and press **Check again**; GitHub may be rate-limiting an IP, wait a minute and retry. |
| Update check says "No published releases found yet" | No public release exists for this repository yet (or releases are still drafts). Install a release ZIP manually or try again later. |
| Update download stops | Keep the handheld awake on the Updates tab, check Wi-Fi and retry. The partial download is discarded; nothing changes until a verified update is downloaded. |
| App seems stuck | **SELECT** quits BananaTube back to the Ports shelf; relaunch. If needed hold Power to restart the handheld. |
| Forgot the parent PIN / Kids mode is locked | The PIN cannot be recovered (only a salted hash is stored). With SSH or file access, back up `settings.conf`, then remove the `kids_mode`, `parent_pin_salt` and `parent_pin_hash` lines from `/data/home/.config/bananatube/settings.conf`. Kids mode is off on the next launch; the rest of your settings, history and account are kept. |
| Kids Search shows "No Kids results" | Kids search only shows videos from the trusted channels for the active content level. Try a show or topic name (for example Bluey, science or drawing), switch topics on Kids Home, or ask a parent to change the content level. |
| A video I expect is missing in Kids mode | Only the selected categories and trusted channels for the active level are shown; Shorts, live streams and other channels are filtered out. A parent can add optional categories under **Settings › Kids › Kids Home categories** or choose a different content level. |
| Kids Home repeats the same videos or needs a reset | Open **Settings › Kids › Kids Home categories** and tap **Clear activity** twice (or press **X** twice). This deletes `kids_history.tsv` and reloads Kids Home without touching normal history; **Y** restores default categories. |
| Import upload shows connection reset or **upload page expired** | Reopen Import on BananaTube, reload the page from the address shown there (tokens change when Import restarts), keep the handheld awake, and upload again. Leave playlists/music/videos unchecked so the ZIP stays under 48 MB. |
| For You or a personal topic is missing or slow to refresh | Import history or subscriptions first, or press **Y** on Home / **Rebuild For You** on Import. Later refreshes of For You, up to 7 personal topics and the Subscriptions feed usually take about 2–6 seconds because upload feeds and watch-next/recent-search results are cached; the first build after installing or importing (with a large import) takes roughly 10–20 seconds. The previous list/tabs stay visible while it runs. |
| Report a bug | Open an issue at <https://github.com/richarddoo/BananaTube/issues> with version, steps, and relevant `log.txt` lines (remove personal data). |

### Logs and privacy

`log.txt` is for troubleshooting and stays on the handheld. It contains video IDs, request timings, update
status and error messages; raw search queries and video titles are not written to the log. Screenshots or
logs you post publicly are your responsibility — check them for personal information first.
