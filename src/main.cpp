// BananaTube Phase 3 PoC — minimal Ports app: YouTube URL -> yt-dlp -> libmpv -> dual-screen SDL2 UI.
// MIT License. Reuses patterns from Banana Player (MIT, (c) 2026 tonywei92) with attribution.
#include <SDL.h>
#include <SDL_ttf.h>
#include <mpv/client.h>
#include <mpv/render.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fstream>
#include <ctime>
#include <linux/input.h>
// linux/input-event-codes.h defines KEY_SPACE; the on-screen keyboard enum below uses that name too.
#undef KEY_SPACE
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "auth.h"
#include "blocked_topics.h"
#include "common.h"
#include "downloads.h"
#include "details_ui.h"
#include "extractor.h"
#include "fast_resolver.h"
#include "extras.h"
#include "http_stream.h"
#include "icons.h"
#include "kidsfeed.h"
#include "lidsleep.h"
#include "list_scroll.h"
#include "localprofile.h"
#include "player.h"
#include "player_ui.h"
#include "search_ui.h"
#include "settings_ui.h"
#include "shorts.h"
#include "shorts_ui.h"
#include "sha256.h"
#include "sponsorblock.h"
#include "thumbs.h"
#include "topgl.h"
#include "touch.h"
#include "updater.h"
#include "watchtrack.h"
#include "youtube.h"

#define BT_VERSION "0.9.13"

// Free pixel scrolling for the browse lists. `offset` is in physical 1024x768 spec px from the
// top of the first row; `free` is set while touch scrolling and cleared when D-pad navigation
// snaps the list back to row-locked selection.
struct ListScrollState
{
	int offset = 0;
	bool free = false;
};
static ListScrollState gHomeScroll, gSearchScroll, gChannelScroll, gSubsScroll, gChannelsScroll, gHistScroll,
    gLibScroll, gPlaylistScroll, gDownloadsScroll, gPlayRelScroll;

static void resetListScroll(int& top, ListScrollState& sc)
{
	top = 0;
	sc.offset = 0;
	sc.free = false;
}
static void lockListScroll(int top, ListScrollState& sc, int pitch = searchui::kRowPitch)
{
	sc.offset = top * pitch;
	sc.free = false;
	if (getenv("BT_DEBUG")) btLog("ui: list lock offset=%d", sc.offset);
}

// ---------- globals / constants ----------
static HttpStreams gHttp;
static Player gPlayer;
static Extractor gExtractor;
static SponsorBlockService gSb;
static SkipEngine gSbSkip;
static ExtrasService gExtras;
static GoogleAuthService gAuth;
static WatchTrackService gWatch;
static YouTubeService gYt;
static UpdateService gUpdater;
static LidGuard gLidGuard;
static long long gLidTickMs = 0;
static bool gLidWasClosed = false;
static LocalProfileService gProfile;
static std::vector<LocalHomeTopic> gLocalHomeTopics;
static std::vector<LocalBlockedChannel> gBlockedChannels;
static std::unordered_set<std::string> gBlockedChannelIds, gBlockedChannelNames;
static std::vector<LocalBlockedTopic> gBlockedTopics;
static std::vector<std::vector<std::string>> gBlockedTopicTokens;
static uint64_t gLocalHomeTopicsSynced = (uint64_t)-1;
static uint64_t gProfileSeenVersion = 0, gProfileRecSeenVersion = 0, gProfileUiSeenVersion = 0;
static uint64_t gProfileSubSeenVersion = 0;
static bool gHomeForYouLoaded = false;
static long long gImportClearConfirmUntil = 0, gImportNoticeUntil = 0;
static std::string gImportNotice;
static DownloadService gDl;
static uint64_t gDlSeenVersion = 0;
static std::vector<DownloadEntry> gDlItems;
static int gDownloadsSel = 0, gDownloadsTop = 0;
static int gDownloadsTab = 0; // 0 Videos, 1 Music
static bool gDlDialogOpen = false;
static int gDlDialogSel = 0;
static bool gOfflinePlayback = false;
static int gOfflineQuality = 0;
static std::string gOfflineVideoPath, gOfflineAudioPath;
static int gUpdateSel = 0;
static int gExitCode = 0;
static uint64_t gUpdateSeenVersion = 0;
static Thumbs gThumbs;
static std::string gAppRoot;

static const int UI_W = 640, UI_H = 480;
static Uint32 EV_MPV = 0, EV_RENDER = 0, EV_TOUCH = 0;
static std::atomic<bool> gMpvPending{false}, gRenderPending{false};

static SDL_Window* gTop = nullptr;
static SDL_Window* gBottom = nullptr;
static SDL_GLContext gGl = nullptr;
static SDL_Renderer* gRen = nullptr;
static TTF_Font *gFTitle = nullptr, *gFBig = nullptr, *gFMed = nullptr, *gFSmall = nullptr;
static TTF_Font *gFPlayerTitle = nullptr, *gFPlayerValue = nullptr, *gFPlayerBody = nullptr, *gFPlayerBodyBold = nullptr;
static TTF_Font *gFPlayerLabel = nullptr, *gFPlayerLabelBold = nullptr, *gFPlayerLarge = nullptr, *gFBadge = nullptr, *gFComment = nullptr;
static TTF_Font *gFDetailsTitle = nullptr, *gFDetailsChannel = nullptr, *gFDetailsMeta = nullptr, *gFDetailsModalTitle = nullptr,
                *gFDetailsSize = nullptr, *gFSettingsCode = nullptr;
// Search redesign fonts (physical px at 1024x768).
static TTF_Font *gFSearchField = nullptr, *gFSearchKey = nullptr, *gFSearchKeyMain = nullptr,
                *gFSearchRowTitle = nullptr, *gFSearchRowMeta = nullptr, *gFSearchBadge = nullptr,
                *gFSearchStatusTitle = nullptr, *gFSearchStatusBody = nullptr;
// Dedicated Shorts fonts (sizes derived from the 768x1024 mockup and scaled by gUiScale like the Shorts canvas).
static TTF_Font *gFShortsTitle = nullptr, *gFShortsHeader = nullptr, *gFShortsButton = nullptr,
                *gFShortsBody = nullptr, *gFShortsLabel = nullptr, *gFShortsSmall = nullptr, *gFShortsKey = nullptr,
                *gFShortsErrorTitle = nullptr;
static float gUiScale = 1.0f;

static const SDL_Color C_BG{15, 15, 15, 255};
static const SDL_Color C_PANEL{24, 24, 24, 255};
static const SDL_Color C_PANEL2{39, 39, 39, 255};
static const SDL_Color C_TEXT{241, 241, 241, 255};
static const SDL_Color C_DIM{154, 154, 154, 255};
static const SDL_Color C_ACCENT{255, 210, 63, 255};
static const SDL_Color C_ACCENT_DEEP{222, 160, 8, 255};
static const SDL_Color C_ACCENT_BG{62, 51, 17, 255};
static const SDL_Color C_RED{242, 101, 90, 255};
static const SDL_Color C_MARK_GREEN{74, 201, 112, 255};
static const SDL_Color C_DARK{15, 15, 15, 255};
// Player redesign palette (physical-pixel spec palette).
static const SDL_Color C_P_PANEL{38, 38, 38, 255};
static const SDL_Color C_P_NAV{24, 24, 24, 255};
static const SDL_Color C_P_SHEET{29, 29, 29, 255};
static const SDL_Color C_P_SHEET_BTN{52, 52, 52, 255};
static const SDL_Color C_P_TRACK{58, 58, 58, 255};
static const SDL_Color C_P_TEXT{242, 242, 242, 255};
static const SDL_Color C_P_SECONDARY{171, 171, 171, 255};
static const SDL_Color C_P_YELLOW{255, 210, 63, 255};
static const SDL_Color C_P_DARK{20, 20, 20, 255};
static const SDL_Color C_P_BADGE_BORDER{107, 107, 107, 255};
static const SDL_Color C_P_BADGE_TEXT{208, 208, 208, 255};
static const SDL_Color C_P_IDLE_BG{7, 7, 7, 255};
// Details redesign palette (physical-pixel spec palette).
static const SDL_Color C_D_DESC{26, 26, 26, 255};
static const SDL_Color C_D_BORDER{46, 46, 46, 255};
static const SDL_Color C_D_ROW{44, 44, 44, 255};
static const SDL_Color C_D_PILL{58, 58, 58, 255};
// Settings redesign palette.
static const SDL_Color C_SET_ERROR{255, 143, 133, 255};
static const SDL_Color C_SET_WARN_BG{43, 26, 25, 255};
static const SDL_Color C_SET_WARN_BORDER{138, 69, 64, 255};
static const SDL_Color C_SET_TOGGLE_OFF{74, 74, 74, 255};
static const SDL_Color C_SET_DESTRUCTIVE{90, 42, 38, 255};
static const SDL_Color C_SET_DIM{97, 97, 97, 255};
// Channel screen palette (physical-pixel spec palette).
static const SDL_Color C_CH_DARK{28, 22, 0, 255};          // #1C1600
static const SDL_Color C_CH_SURFACE{39, 39, 39, 255};      // #272727
static const SDL_Color C_CH_TEXT{241, 241, 241, 255};      // #F1F1F1
static const SDL_Color C_CH_MENU_BG{46, 46, 46, 255};      // #2E2E2E
static const SDL_Color C_CH_MENU_BORDER{85, 85, 85, 255};  // #555555
static const SDL_Color C_CH_MENU_FOCUS{71, 71, 71, 255};   // #474747
static const SDL_Color C_CH_MENU_SUB{200, 200, 200, 255};  // #C8C8C8
static const SDL_Color C_CH_MENU_DANGER{255, 138, 128, 255}; // #FF8A80
static const SDL_Color C_CH_FOCUS{255, 255, 255, 255};     // #FFFFFF
// Search redesign palette (spec physical px colours; reuse existing tokens where they match).
static const SDL_Color C_SEARCH_BG = C_BG;                  // #0F0F0F
static const SDL_Color C_SEARCH_SURFACE = C_PANEL2;         // #272727
static const SDL_Color C_SEARCH_KEY = {26, 26, 26, 255};    // #1A1A1A muted key
static const SDL_Color C_SEARCH_TEXT = C_TEXT;              // #F1F1F1
static const SDL_Color C_SEARCH_SECONDARY = C_P_SECONDARY;  // #ABABAB (existing token close to #AAAAAA)
static const SDL_Color C_SEARCH_ACCENT = C_ACCENT;          // #FFD23F
static const SDL_Color C_SEARCH_DARK = C_BG;                // dark text / focus gap #0F0F0F
static const int SEARCH_FIELD_FONT_PX = 36;
static const int SEARCH_KEY_FONT_PX = 34;
static const int SEARCH_KEY_MAIN_FONT_PX = 30;
static const int SEARCH_ROW_TITLE_FONT_PX = 30;
static const int SEARCH_ROW_META_FONT_PX = 23;
static const int SEARCH_BADGE_FONT_PX = 22;
static const int SEARCH_STATUS_TITLE_FONT_PX = 30;
static const int SEARCH_STATUS_BODY_FONT_PX = 24;
static const int SEARCH_CLEAR_ICON_PX = 28;
static const int SEARCH_FIELD_ICON_X = searchui::kMarginX + searchui::kFieldLeftPad;
static const int SEARCH_CLEAR_BOX_X =
    searchui::kMarginX + searchui::kContentW - searchui::kFieldRightPad - searchui::kClearBox;
static const int SEARCH_QUERY_MAX_TEXT_W =
    SEARCH_CLEAR_BOX_X - 12 - searchui::kFieldQueryX - searchui::kCaretW - 4;
// Shared video/channel row list start Y positions in physical 1024x768 px.
static const int HOME_ROWS_Y_PX = 132;
static const int SUBS_ROWS_Y_PX = 100;
static const int HISTORY_ROWS_Y_PX = 132;
static const int CHANNEL_ROWS_Y_PX = 136;
static const int CHANNELS_ROWS_Y_PX = 100;
static const int LIB_ROWS_Y_PX = 132;
static const int LIB_LOCAL_ROWS_Y_PX = 192;
static const int LIB_LOCAL_VISIBLE = 4;
static const int PLAYLIST_ROWS_Y_PX = 132;
static const int DOWNLOADS_ROWS_Y_PX = 192;
static const int DOWNLOADS_VISIBLE = 4;
static const int LIB_VISIBLE = 5;
static int libraryRowsY() { return gAuth.signedIn() ? LIB_ROWS_Y_PX : LIB_LOCAL_ROWS_Y_PX; }
static int libraryVisibleRows() { return gAuth.signedIn() ? LIB_VISIBLE : LIB_LOCAL_VISIBLE; }
static const int REL_ROWS_Y_PX = 162, REL_ROW_PITCH = 172, REL_ROW_H = 156;
static const int DOCK_SPLIT_LOGICAL_Y = 426;

enum AppState {
	ST_IDLE, ST_RESOLVING, ST_PLAYING, ST_ENDED, ST_ERROR, ST_SB_SETTINGS,
	ST_HOME, ST_SEARCH_INPUT, ST_SEARCH, ST_DETAILS, ST_CHANNEL,
	ST_SUBS, ST_CHANNELS, ST_YOU, ST_HISTORY, ST_LIBRARY, ST_PLAYLIST, ST_DOWNLOADS, ST_IMPORT
};
static AppState gState = ST_HOME;
static AppState gSbReturnState = ST_IDLE;
static AppState gPlaybackReturn = ST_IDLE;

// SponsorBlock preferences (persisted in settings.conf) and per-playback state
static bool gSbPrefEnabled = true;
static uint32_t gSbPrefMask = (1u << SB_CAT_COUNT) - 1;
// Phase 6 feature preferences (persisted in settings.conf)
static bool gPrefRyd = true, gPrefDeArrow = true, gPrefHideShorts = true, gPrefHistorySync = true;
// Kids mode / parental controls (persisted in settings.conf; PIN stored salted + hashed only)
enum PinPurpose { PIN_NONE = 0, PIN_OPEN_SETTINGS, PIN_ENABLE_KIDS, PIN_CHANGE_PIN, PIN_REMOVE_PIN, PIN_EXIT_KIDS };
enum PinStage { PIN_VERIFY = 0, PIN_CREATE, PIN_CONFIRM };
static bool gPrefKidsSearch = true;
static int gPrefKidsLevel = 0;
static std::vector<std::string> gPrefKidsCats[3];
static std::vector<std::string> gPrefKidsCatOrder[3];
static bool gKidsMode = false, gKidsUnlocked = false;
static std::string gPinSalt, gPinHash;
static int gPinPurpose = PIN_NONE, gPinStage = PIN_VERIFY, gPinSel = 4, gPinFails = 0;
static long long gPinLockUntil = 0, gPinCountdownTickMs = 0;
static std::string gPinEntry, gPinFirst, gPinError;
static int gKidsSel = 0;
static std::string gKidsNotice;
static const int kFocusNone = -100;
static bool gKidsCatsOpen = false;
static bool gBlockedPageOpen = false;
static int gBlockedFocus = kFocusNone, gBlockedScrollRow = 0;
enum BlockedTab { BLOCKED_TAB_CHANNELS = 0, BLOCKED_TAB_TOPICS = 1 };
static int gBlockedTab = BLOCKED_TAB_CHANNELS;
static bool gBlockedTopicInput = false;
static std::string gBlockedTopicDraft, gBlockedTopicNotice;
static const int kBlockedFocusTopicAdd = -2;
static void resetBlockedPageUi()
{
	gBlockedPageOpen = false;
	gBlockedFocus = kFocusNone;
	gBlockedScrollRow = 0;
	gBlockedTab = BLOCKED_TAB_CHANNELS;
	gBlockedTopicInput = false;
	gBlockedTopicDraft.clear();
	gBlockedTopicNotice.clear();
}
static void openBlockedPageUi()
{
	resetBlockedPageUi();
	gBlockedPageOpen = true;
}
static int gKidsCatSel = 0;
static std::string gKidsCatNotice;
static long long gKidsCatNoticeUntil = 0, gKidsCatClearConfirmUntil = 0;
// Drag-to-reorder state for the Kids categories page.
static bool gKidsHistActive = false;
static std::string gKidsHistVideo, gKidsHistChannel, gKidsHistCat;
static int gKidsHistLevel = 0, gKidsHistDuration = 0;
static long long gKidsHistStartedAt = 0;
static int gSettingsTab = 0, gSettingsFeatSel = 0, gAcctSel = 0;
static int gSbSel = 0;
static int gSbFocus = kFocusNone, gFeatFocus = kFocusNone, gAcctFocus = kFocusNone;
static int gUpdateFocus = kFocusNone, gKidsFocus = kFocusNone;
static int gSettingsSheet = setui::SHEET_NONE;
static int gSheetFocus = kFocusNone, gSheetScroll = 0, gSheetMaxScroll = 0;
static bool gSheetDrag = false;
static std::string gSettingsMsg;
static long long gSettingsMsgUntil = 0;
static int gKidsCatSide = 0; // 0 = On Home, 1 = Hidden
static int gKidsCatOnScroll = 0, gKidsCatHiddenScroll = 0;
static int gKidsCatFocusMode = 0; // 0 none, 1 Back, 2 On list, 3 Hidden list
static bool gKidsCatDragArmed = false, gKidsCatDragging = false;
static int gKidsCatDragFrom = -1, gKidsCatDragTo = -1;
static int gKidsCatDragStartY = 0, gKidsCatDragY = 0;
static int gCatTouchSide = 0;
static bool gPinFocusVisible = false;
static std::string gSbToast;
static long long gSbToastUntil = 0, gSbToastNextRedraw = 0;
static std::string gCurrentVideoId;
static uint64_t gSbSeenVersion = 0;

// autotest-only hooks (inert without autotest.conf)
static double gAutoSeek = 0;
static int gAutoClient = 0;
static std::vector<std::pair<long long, std::string>> gAutoActions;
static std::vector<bool> gAutoActionDone;
static long long gAutoLoadedAtMs = 0;
static std::string gAutoStartPage, gAutoQuery, gAutoVideo, gAutoChannel, gAutoTab, gAutoPlaylist, gAutoPlaylistTitle, gAutoUpdate;
static bool gAutoUpdateStarted = false;
static int gAutoShelf = 0;
static int gAutoLayer = 0;
static int gAutoTopic = 0;
static bool gAutoHasCfg = false, gAutoMore = false, gAutoSignIn = false;
static std::vector<std::pair<long long, std::string>> gAutoUiActions;
static std::vector<bool> gAutoUiActionDone;
static long long gAppStartMs = 0;

// ---------- Phase 5 browsing state ----------
struct HomeTopicDef { const char* name; const char* query; };
static const HomeTopicDef kHomeTopics[] = {
	{"All", "trending now"},
	{"Music", "music videos"},
	{"Gaming", "gaming"},
	{"Tech", "technology review"},
	{"Science", "science documentary"},
	{"Comedy", "comedy sketches"},
	{"Movies", "movie trailers"},
	{"News", "news"},
	{"Sports", "sports highlights"},
	{"Learning", "educational videos"},
	{"Recent", nullptr},
};
static const int HOME_TOPIC_COUNT = (int)(sizeof(kHomeTopics) / sizeof(kHomeTopics[0]));

// Strict trusted-channel whitelist shared by all levels: official kids brands / broadcasters whose
// full catalogue is child-appropriate. Level-specific lists below add age-targeted channels on top.
static const char* const kKidsSharedChannels[] = {
	"UCbCmjCuTUZos6Inko4u57UQ", // Cocomelon - Nursery Rhymes
	"UCLsooMJoIpl_7ux2jvdPB-Q", // Super Simple Songs - Kids Songs
	"UCKAqou7V9FAWXpZd9xtOg3Q", // Little Baby Bum
	"UCcdwLMPsaU2ezNSJU1nFoBQ", // Baby Shark - Pinkfong Kids' Songs & Stories
	"UCvksjnr7kInzcIjMpJpqF2A", // Little Angel: Nursery Rhymes & Kids Songs
	"UCG2CL6EUjG8TVT1Tpl9nJdg", // Ms Rachel - Toddler Learning Videos
	"UCoookXUzPciGrEZEXmh4Jjg", // Sesame Street
	"UCVzLLZkDuFGAE2BGdBuBNBg", // Bluey - Official Channel
	"UCAOtE1V7Ots4DjM8JLlrYgg", // Peppa Pig - Official Channel
	"UCAul0b-ESub7TrUCQ01gUsQ", // ABC Kids
	"UCrNnk0wFBnCS1awGjq_ijGQ", // PBS KIDS
	"UCPlwvN0w4qFSP1FllALB92w", // Numberblocks
	"UC_qs3c0ehDvZkbiEbOj6Drg", // Alphablocks
	"UCRBw8dDHoDbtSYkC_CyTHCA", // Dinolings : Pinkfong Dinosaurs for Kids
	"UC0fXNmjDoC7ckPyT6qM8Urw", // CBeebies
	"UCAJnyTWJPpKXuwgWQDdNWrQ", // Netflix Jr.
	"UCu7IDy0y-ZA0qaG51wrQY6w", // Curious George Official
	"UCSVSJ1OCSv5ClFgKFTHIDew", // PAW Patrol Official & Friends
	"UCUe6ZpY6TJ0no8jI4l2iLxw", // Nick Jr.
	"UCNcdbMyA59zE-Vk668bKWOg", // Disney Jr.
	"UC7Gf2tZ8coTX2ckTPgn62iQ", // Disney Kids
	"UCpYye8D5fFMUPf9nSfgd4bA", // BabyBus - Preschool Songs & Learning Cartoons
	"UCXIvAXVdbUDzIFhVwB9RR-g", // Sheriff Labrador - Kids Cartoon
	"UCXLLQkbYE-G9jYrra7R4Qsw", // Octonauts
	"UCu59yAFE8fM0sVNTipR4edw", // Masha and The Bear
	"UCj_mFUb-47d9QNiJ5556LjQ", // Hey Duggee Official
	"UCLDVpmnhthMQtiWYlQKvkGw", // Bubble Guppies Official
	"UCkvPyGW-gsYucCK37UR0q2g", // Dora & Friends
	"UCdknlZNiH-2VWrvjXkx9dJA", // Pocoyo English - Official Channel
	"UCtlth0w7_mYqpHPViMhQ99Q", // Oddbods - Official Channel
	"UCcaZcbTE_s2eTP1ViF0ZZbg", // Peppa Pig Tales
	"UCgbfG5HoczHIkpzxLYH-8Ww", // Pokémon Kids TV
	"UCQBOAYwPdqzr1TxmjT-91Sg", // Hello Kitty and Friends
	"UCadtap8RYMNy8w4K9lXhzpQ", // Barbie
	"UC5PYHgAzJ1wLEidB58SK6Xw", // Blippi - Educational Videos for Kids
	"UCTHDPeOUn0xGxsKv6j_-oZQ", // Blippi Plays - Video Games for Kids
};
// Strict trusted-channel whitelists by level (official brand / broadcaster / educational channels only).
static const char* const kKidsPreschoolChannels[] = {
	"UCbCmjCuTUZos6Inko4u57UQ", // Cocomelon - Nursery Rhymes
	"UCLsooMJoIpl_7ux2jvdPB-Q", // Super Simple Songs - Kids Songs
	"UCKAqou7V9FAWXpZd9xtOg3Q", // Little Baby Bum
	"UCcdwLMPsaU2ezNSJU1nFoBQ", // Baby Shark - Pinkfong Kids' Songs & Stories
	"UCvksjnr7kInzcIjMpJpqF2A", // Little Angel: Nursery Rhymes & Kids Songs
	"UCG2CL6EUjG8TVT1Tpl9nJdg", // Ms Rachel - Toddler Learning Videos
	"UCoookXUzPciGrEZEXmh4Jjg", // Sesame Street
	"UCVzLLZkDuFGAE2BGdBuBNBg", // Bluey - Official Channel
	"UCAOtE1V7Ots4DjM8JLlrYgg", // Peppa Pig - Official Channel
	"UCAul0b-ESub7TrUCQ01gUsQ", // ABC Kids
	"UCrNnk0wFBnCS1awGjq_ijGQ", // PBS KIDS
	"UCPlwvN0w4qFSP1FllALB92w", // Numberblocks
	"UCRBw8dDHoDbtSYkC_CyTHCA", // Dinolings : Pinkfong Dinosaurs for Kids
	"UC0fXNmjDoC7ckPyT6qM8Urw", // CBeebies
	"UCAJnyTWJPpKXuwgWQDdNWrQ", // Netflix Jr.
	"UC_qs3c0ehDvZkbiEbOj6Drg", // Alphablocks
	"UCXVCgDuD_QCkI7gTKU7-tpg", // Nat Geo Kids
	"UCMRzqb0rmcil3OxeVFVRIMw", // NASA Space Place
	"UC5XMF3Inoi8R9nSI8ChOsdQ", // Art for Kids Hub
	"UC5uIZ2KOZZeQDQo_Gsi_qbQ", // Cosmic Kids Yoga
	"UCSlwo5-lR1ogcz1dPcN8YKQ", // ChildrenPlayTV
};
static const char* const kKidsYoungerChannels[] = {
	"UC5PYHgAzJ1wLEidB58SK6Xw", // Blippi - Educational Videos for Kids
	"UCPlwvN0w4qFSP1FllALB92w", // Numberblocks
	"UC_qs3c0ehDvZkbiEbOj6Drg", // Alphablocks
	"UCXVCgDuD_QCkI7gTKU7-tpg", // Nat Geo Kids
	"UCRFIPG2u1DxKLNuE3y2SjHA", // SciShow Kids
	"UCxEmDFo1yUbbxjEb9RjitVA", // Wild Kratts
	"UC5XMF3Inoi8R9nSI8ChOsdQ", // Art for Kids Hub
	"UCrNnk0wFBnCS1awGjq_ijGQ", // PBS KIDS
	"UCAOtE1V7Ots4DjM8JLlrYgg", // Peppa Pig - Official Channel
	"UCVzLLZkDuFGAE2BGdBuBNBg", // Bluey - Official Channel
	"UCAul0b-ESub7TrUCQ01gUsQ", // ABC Kids
	"UC0WDhxMtfQHvQdN0kxrX5hA", // Operation Ouch! - Official Channel
	"UCQJDFI9j8UeNoqra37p5OkA", // Operation Ouch
	"UCbprhISv-0ReKPPyhf7-Dtw", // Science Max - Scholastic
	"UC5uIZ2KOZZeQDQo_Gsi_qbQ", // Cosmic Kids Yoga
	"UCAJnyTWJPpKXuwgWQDdNWrQ", // Netflix Jr.
	"UCMRzqb0rmcil3OxeVFVRIMw", // NASA Space Place
	"UCRBw8dDHoDbtSYkC_CyTHCA", // Dinolings : Pinkfong Dinosaurs for Kids
	"UC0fXNmjDoC7ckPyT6qM8Urw", // CBeebies
	"UCSlwo5-lR1ogcz1dPcN8YKQ", // ChildrenPlayTV (PAW Patrol gameplay for kids)
	"UCWqlr0TNvdFl7sv6zHR8IvA", // Maizen - Minecraft Family
	"UCBqJlEMoHyur2fHOUla5jhA", // Mikey and JJ +
	"UC_alpWYj6C5A4HDe22u1QNg", // Mikey & JJ - Minecraft
	"UC_NqVr5AA1vziN0ZLR-QiLw", // Milo and Chip
	"UCktgoAFaL39_rYfiMZiD9jw", // BEYBLADE English - Official Channel
	"UC8wrbl5viYtQmRUgdFdf4ew", // Pokemon TV
	"UCUNYSwNARexFwxXp3oPAtvg", // Horrible Histories
};
static const char* const kKidsOlderChannels[] = {
	"UCRFIPG2u1DxKLNuE3y2SjHA", // SciShow Kids
	"UCXVCgDuD_QCkI7gTKU7-tpg", // Nat Geo Kids
	"UCONtPx56PSebXJOxbFv-2jQ", // Crash Course Kids
	"UCY1kMZp36IQSyNx_9h4mpCg", // Mark Rober
	"UCbprhISv-0ReKPPyhf7-Dtw", // Science Max - Scholastic
	"UC0WDhxMtfQHvQdN0kxrX5hA", // Operation Ouch! - Official Channel
	"UCQJDFI9j8UeNoqra37p5OkA", // Operation Ouch
	"UCUNYSwNARexFwxXp3oPAtvg", // Horrible Histories
	"UCO_DaPp4ifhMAmiyybSLx9w", // BBC Earth Kids
	"UCBuMwlP7kHkNxdPAqtFSJTw", // mathantics
	"UCsooa4yRKGN_zEE8iknghZA", // TED-Ed
	"UCMRzqb0rmcil3OxeVFVRIMw", // NASA Space Place
	"UC5XMF3Inoi8R9nSI8ChOsdQ", // Art for Kids Hub
	"UCxEmDFo1yUbbxjEb9RjitVA", // Wild Kratts
	"UCWqlr0TNvdFl7sv6zHR8IvA", // Maizen - Minecraft Family
	"UCBqJlEMoHyur2fHOUla5jhA", // Mikey and JJ +
	"UC_alpWYj6C5A4HDe22u1QNg", // Mikey & JJ - Minecraft
	"UC_NqVr5AA1vziN0ZLR-QiLw", // Milo and Chip
	"UCJZam2u1G0syq3kyqrCXrNw", // PrestonPlayz
	"UCSlwo5-lR1ogcz1dPcN8YKQ", // ChildrenPlayTV
	"UCktgoAFaL39_rYfiMZiD9jw", // BEYBLADE English - Official Channel
	"UCZuVXrpKTUn_KEzRQgFgMWg", // Official Yu-Gi-Oh!
	"UC8wrbl5viYtQmRUgdFdf4ew", // Pokemon TV
	"UCoBpC9J2EcbAMprw7YjC93A", // The Amazing World of Gumball
};

// Kids mode category catalog: trusted channels grouped into content buckets per category.
// Every channel below must also be in the level whitelist above; kidsValidateCatalog() checks this.
static const char* const KC_COCOMELON = "UCbCmjCuTUZos6Inko4u57UQ";
static const char* const KC_SUPERSIMPLE = "UCLsooMJoIpl_7ux2jvdPB-Q";
static const char* const KC_LITTLEBABYBUM = "UCKAqou7V9FAWXpZd9xtOg3Q";
static const char* const KC_PINKFONG = "UCcdwLMPsaU2ezNSJU1nFoBQ";
static const char* const KC_LITTLEANGEL = "UCvksjnr7kInzcIjMpJpqF2A";
static const char* const KC_MSRACHEL = "UCG2CL6EUjG8TVT1Tpl9nJdg";
static const char* const KC_SESAME = "UCoookXUzPciGrEZEXmh4Jjg";
static const char* const KC_BLUEY = "UCVzLLZkDuFGAE2BGdBuBNBg";
static const char* const KC_PEPPA = "UCAOtE1V7Ots4DjM8JLlrYgg";
static const char* const KC_ABCKIDS = "UCAul0b-ESub7TrUCQ01gUsQ";
static const char* const KC_PBSKIDS = "UCrNnk0wFBnCS1awGjq_ijGQ";
static const char* const KC_NUMBERBLOCKS = "UCPlwvN0w4qFSP1FllALB92w";
static const char* const KC_ALPHABLOCKS = "UC_qs3c0ehDvZkbiEbOj6Drg";
static const char* const KC_DINOLINGS = "UCRBw8dDHoDbtSYkC_CyTHCA";
static const char* const KC_CBEEBIES = "UC0fXNmjDoC7ckPyT6qM8Urw";
static const char* const KC_NETFLIXJR = "UCAJnyTWJPpKXuwgWQDdNWrQ";
static const char* const KC_CURIOUSGEORGE = "UCu7IDy0y-ZA0qaG51wrQY6w";
static const char* const KC_PAWPATROL = "UCSVSJ1OCSv5ClFgKFTHIDew";
static const char* const KC_DISNEYJR = "UCNcdbMyA59zE-Vk668bKWOg";
static const char* const KC_DISNEYKIDS = "UC7Gf2tZ8coTX2ckTPgn62iQ";
static const char* const KC_BABYBUS = "UCpYye8D5fFMUPf9nSfgd4bA";
static const char* const KC_SHERIFF = "UCXIvAXVdbUDzIFhVwB9RR-g";
static const char* const KC_OCTONAUTS = "UCXLLQkbYE-G9jYrra7R4Qsw";
static const char* const KC_MASHA = "UCu59yAFE8fM0sVNTipR4edw";
static const char* const KC_HEYDUGGEE = "UCj_mFUb-47d9QNiJ5556LjQ";
static const char* const KC_BUBBLEGUPPIES = "UCLDVpmnhthMQtiWYlQKvkGw";
static const char* const KC_DORA = "UCkvPyGW-gsYucCK37UR0q2g";
static const char* const KC_POCOYO = "UCdknlZNiH-2VWrvjXkx9dJA";
static const char* const KC_ODDBODS = "UCtlth0w7_mYqpHPViMhQ99Q";
static const char* const KC_PEPPATALES = "UCcaZcbTE_s2eTP1ViF0ZZbg";
static const char* const KC_POKEMONKIDS = "UCgbfG5HoczHIkpzxLYH-8Ww";
static const char* const KC_HELLOKITTY = "UCQBOAYwPdqzr1TxmjT-91Sg";
static const char* const KC_BARBIE = "UCadtap8RYMNy8w4K9lXhzpQ";
static const char* const KC_BLIPPI = "UC5PYHgAzJ1wLEidB58SK6Xw";
static const char* const KC_BLIPPIPLAYS = "UCTHDPeOUn0xGxsKv6j_-oZQ";
static const char* const KC_NATGEO = "UCXVCgDuD_QCkI7gTKU7-tpg";
static const char* const KC_SCISHOWKIDS = "UCRFIPG2u1DxKLNuE3y2SjHA";
static const char* const KC_WILDKRATTS = "UCxEmDFo1yUbbxjEb9RjitVA";
static const char* const KC_ARTKIDSHUB = "UC5XMF3Inoi8R9nSI8ChOsdQ";
static const char* const KC_OUCH1 = "UC0WDhxMtfQHvQdN0kxrX5hA";
static const char* const KC_OUCH2 = "UCQJDFI9j8UeNoqra37p5OkA";
static const char* const KC_SCIENCEMAX = "UCbprhISv-0ReKPPyhf7-Dtw";
static const char* const KC_COSMICKIDS = "UC5uIZ2KOZZeQDQo_Gsi_qbQ";
static const char* const KC_NASASPACE = "UCMRzqb0rmcil3OxeVFVRIMw";
static const char* const KC_CHILDRENPLAYTV = "UCSlwo5-lR1ogcz1dPcN8YKQ";
static const char* const KC_MAIZEN = "UCWqlr0TNvdFl7sv6zHR8IvA";
static const char* const KC_MIKEYJJPLUS = "UCBqJlEMoHyur2fHOUla5jhA";
static const char* const KC_MIKEYJJ = "UC_alpWYj6C5A4HDe22u1QNg";
static const char* const KC_MILOCHIP = "UC_NqVr5AA1vziN0ZLR-QiLw";
static const char* const KC_BEYBLADE = "UCktgoAFaL39_rYfiMZiD9jw";
static const char* const KC_POKEMONTV = "UC8wrbl5viYtQmRUgdFdf4ew";
static const char* const KC_HORRIBLEHIST = "UCUNYSwNARexFwxXp3oPAtvg";
static const char* const KC_CRASHCOURSEKIDS = "UCONtPx56PSebXJOxbFv-2jQ";
static const char* const KC_MARKROBER = "UCY1kMZp36IQSyNx_9h4mpCg";
static const char* const KC_BBCEARTHKIDS = "UCO_DaPp4ifhMAmiyybSLx9w";
static const char* const KC_MATHANTICS = "UCBuMwlP7kHkNxdPAqtFSJTw";
static const char* const KC_TEDED = "UCsooa4yRKGN_zEE8iknghZA";
static const char* const KC_PRESTON = "UCJZam2u1G0syq3kyqrCXrNw";
static const char* const KC_YUGIOH = "UCZuVXrpKTUn_KEzRQgFgMWg";
static const char* const KC_GUMBALL = "UCoBpC9J2EcbAMprw7YjC93A";

struct KidsBucketDef
{
	const char* label;
	std::vector<const char*> channels;
	std::vector<const char*> queries;
	bool searchOnly = false;
};
struct KidsCategoryDef
{
	const char* id;
	const char* name;
	bool defaultOn;
	std::vector<KidsBucketDef> buckets;
};
static const KidsCategoryDef kKidsPreschoolCategories[] = {
	{"songs", "Songs", true, {
		{"Super Simple Songs", {KC_SUPERSIMPLE}, {}},
		{"Cocomelon", {KC_COCOMELON}, {}},
		{"Little Baby Bum", {KC_LITTLEBABYBUM}, {}},
		{"Pinkfong & Baby Shark", {KC_PINKFONG}, {}},
		{"Little Angel", {KC_LITTLEANGEL}, {}},
		{"ABC Kids", {KC_ABCKIDS}, {}},
	}},
	{"abc123", "ABC & 123", true, {
		{"ABC songs", {KC_COCOMELON, KC_SUPERSIMPLE, KC_LITTLEBABYBUM, KC_ABCKIDS, KC_ALPHABLOCKS, KC_PINKFONG, KC_LITTLEANGEL}, {"abc song cocomelon", "alphabet song super simple songs", "abc song little baby bum", "abc song abc kids"}},
		{"Counting songs", {KC_COCOMELON, KC_SUPERSIMPLE, KC_LITTLEBABYBUM, KC_PINKFONG, KC_LITTLEANGEL, KC_MSRACHEL}, {"numbers song cocomelon", "counting song super simple songs", "numbers song little baby bum"}},
		{"Numberblocks", {KC_NUMBERBLOCKS}, {}},
		{"Alphablocks", {KC_ALPHABLOCKS}, {}},
	}},
	{"learning", "Learning", true, {
		{"Ms Rachel", {KC_MSRACHEL}, {}},
		{"Blippi", {KC_BLIPPI}, {}},
		{"Numberblocks", {KC_NUMBERBLOCKS}, {}},
		{"Alphablocks", {KC_ALPHABLOCKS}, {}},
		{"ABC Kids", {KC_ABCKIDS}, {}},
		{"Sesame Street", {KC_SESAME}, {}},
		{"PBS KIDS", {KC_PBSKIDS}, {}},
		{"BabyBus", {KC_BABYBUS}, {}},
	}},
	{"animals", "Animals", true, {
		{"Dinolings", {KC_DINOLINGS}, {}},
		{"Nat Geo Kids", {KC_NATGEO}, {}},
		{"Animal songs", {KC_SUPERSIMPLE, KC_COCOMELON, KC_PINKFONG, KC_LITTLEANGEL, KC_LITTLEBABYBUM}, {"animal songs for kids", "super simple songs animals", "pinkfong animal songs"}},
	}},
	{"stories", "Stories", true, {
		{"Netflix Jr. stories", {KC_NETFLIXJR}, {"storybots full episodes", "bedtime stories netflix jr"}},
		{"Sesame Street", {KC_SESAME}, {"sesame street stories", "sesame street elmo"}},
		{"CBeebies", {KC_CBEEBIES}, {"bedtime stories cbeebies"}},
		{"PBS KIDS", {KC_PBSKIDS}, {"pbs kids stories"}},
	}},
	{"shows", "Shows", true, {
		{"Bluey", {KC_BLUEY}, {}},
		{"Peppa Pig", {KC_PEPPA, KC_PEPPATALES}, {}},
		{"PAW Patrol", {KC_PAWPATROL}, {}},
		{"Curious George", {KC_CURIOUSGEORGE}, {}},
		{"Bubble Guppies", {KC_BUBBLEGUPPIES}, {}},
		{"Dora", {KC_DORA}, {}},
		{"Octonauts", {KC_OCTONAUTS}, {}},
		{"Hey Duggee", {KC_HEYDUGGEE}, {}},
		{"Masha and the Bear", {KC_MASHA}, {}},
		{"Oddbods", {KC_ODDBODS}, {}},
	}},
	{"bluey", "Bluey", true, {
		{"Bluey clips", {KC_BLUEY, KC_ABCKIDS, KC_CBEEBIES}, {"bluey full episodes", "bluey clips", "bluey minisodes", "bluey"}, true},
	}},
	{"cartoons", "Cartoons", true, {
		{"Curious George", {KC_CURIOUSGEORGE}, {}},
		{"Masha and the Bear", {KC_MASHA}, {}},
		{"Oddbods", {KC_ODDBODS}, {}},
		{"Sheriff Labrador", {KC_SHERIFF}, {}},
		{"Octonauts", {KC_OCTONAUTS}, {}},
		{"Hey Duggee", {KC_HEYDUGGEE}, {}},
		{"Pocoyo", {KC_POCOYO}, {}},
		{"BabyBus", {KC_BABYBUS}, {}},
		{"Bubble Guppies", {KC_BUBBLEGUPPIES}, {}},
		{"Dora", {KC_DORA}, {}},
	}},
	{"anime", "Anime", true, {
		{"Pokemon Kids TV", {KC_POKEMONKIDS}, {}},
		{"Hello Kitty and Friends", {KC_HELLOKITTY}, {}},
	}},
	{"gaming", "Gaming", true, {
		{"Blippi Plays", {KC_BLIPPIPLAYS}, {}},
		{"ChildrenPlayTV", {KC_CHILDRENPLAYTV}, {}},
	}},
	{"space", "Space", false, {
		{"NASA Space Place", {KC_NASASPACE}, {}},
		{"StoryBots space", {KC_NETFLIXJR}, {"storybots space"}},
		{"Space songs", {KC_COCOMELON, KC_PINKFONG, KC_SUPERSIMPLE, KC_LITTLEBABYBUM}, {"space song cocomelon", "space song pinkfong", "planet song super simple"}},
	}},
	{"vehicles", "Things That Go", false, {
		{"Blippi vehicles", {KC_BLIPPI}, {"blippi vehicles", "blippi monster trucks", "blippi construction vehicles"}},
		{"Wheels on the bus", {KC_COCOMELON, KC_LITTLEBABYBUM, KC_PINKFONG, KC_LITTLEANGEL, KC_SUPERSIMPLE}, {"wheels on the bus cocomelon", "wheels on the bus little baby bum", "wheels on the bus pinkfong"}},
	}},
	{"colors", "Colors & Shapes", false, {
		{"Colors songs", {KC_COCOMELON, KC_SUPERSIMPLE, KC_LITTLEBABYBUM, KC_PINKFONG, KC_LITTLEANGEL}, {"colors song cocomelon", "colors song super simple songs", "colors song little baby bum"}},
		{"Shapes songs", {KC_COCOMELON, KC_SUPERSIMPLE, KC_PINKFONG, KC_LITTLEANGEL, KC_LITTLEBABYBUM}, {"shapes song super simple songs", "shapes song cocomelon", "shapes song pinkfong"}},
		{"Ms Rachel colors", {KC_MSRACHEL}, {"shapes colors ms rachel"}},
	}},
	{"nature", "Nature", false, {
		{"Nat Geo Kids", {KC_NATGEO}, {}},
		{"Dinolings", {KC_DINOLINGS}, {}},
		{"Nature songs", {KC_SUPERSIMPLE, KC_COCOMELON, KC_PINKFONG, KC_LITTLEBABYBUM, KC_LITTLEANGEL}, {"nature songs for kids", "super simple songs nature", "animal songs for kids"}},
	}},
	{"bedtime", "Bedtime", false, {
		{"Little Baby Bum", {KC_LITTLEBABYBUM}, {"bedtime songs little baby bum"}},
		{"Cocomelon", {KC_COCOMELON}, {"lullaby cocomelon"}},
		{"Netflix Jr.", {KC_NETFLIXJR}, {"bedtime stories netflix jr"}},
		{"CBeebies", {KC_CBEEBIES}, {"bedtime stories cbeebies"}},
		{"Super Simple Songs", {KC_SUPERSIMPLE, KC_LITTLEANGEL}, {"lullaby super simple songs"}},
	}},
	{"disney", "Disney & Friends", false, {
		{"Disney Kids", {KC_DISNEYKIDS}, {}},
		{"Disney Jr.", {KC_DISNEYJR}, {}},
		{"Barbie", {KC_BARBIE}, {}},
	}},
	{"drawing", "Drawing & Colors", false, {
		{"Art for Kids Hub", {KC_ARTKIDSHUB}, {}},
		{"Ms Rachel colors", {KC_MSRACHEL}, {"shapes colors ms rachel"}},
		{"Colors & shapes songs", {KC_COCOMELON, KC_SUPERSIMPLE, KC_PINKFONG, KC_LITTLEANGEL}, {"colors song cocomelon", "shapes song super simple songs"}},
	}},
	{"yoga", "Yoga & Movement", false, {
		{"Cosmic Kids Yoga", {KC_COSMICKIDS}, {}},
		{"Movement songs", {KC_SUPERSIMPLE, KC_COCOMELON, KC_PINKFONG, KC_LITTLEANGEL, KC_ABCKIDS, KC_MSRACHEL}, {"movement songs for kids", "action songs for kids", "freeze dance for kids"}},
	}},
};
static const int KIDS_PRESCHOOL_CATEGORY_COUNT = (int)(sizeof(kKidsPreschoolCategories) / sizeof(kKidsPreschoolCategories[0]));

static const KidsCategoryDef kKidsYoungerCategories[] = {
	{"science", "Science", true, {
		{"SciShow Kids", {KC_SCISHOWKIDS}, {}},
		{"Science Max", {KC_SCIENCEMAX}, {}},
		{"Blippi science", {KC_BLIPPI}, {"blippi science experiments", "blippi science"}},
	}},
	{"animals", "Animals", true, {
		{"Nat Geo Kids", {KC_NATGEO}, {}},
		{"Wild Kratts", {KC_WILDKRATTS}, {}},
		{"Dinolings", {KC_DINOLINGS}, {}},
		{"SciShow Kids animals", {KC_SCISHOWKIDS}, {"sciShow kids animals"}},
	}},
	{"numbers", "Numbers", true, {
		{"Numberblocks", {KC_NUMBERBLOCKS}, {}},
		{"PBS KIDS math", {KC_PBSKIDS}, {"pbs kids math", "pbs kids numbers"}},
	}},
	{"letters", "Letters", true, {
		{"Alphablocks", {KC_ALPHABLOCKS}, {}},
		{"ABC Kids", {KC_ABCKIDS}, {}},
		{"PBS KIDS alphabet", {KC_PBSKIDS}, {"pbs kids alphabet", "pbs kids letters"}},
		{"Sesame Street alphabet", {KC_SESAME}, {"sesame street alphabet"}},
	}},
	{"space", "Space", true, {
		{"NASA Space Place", {KC_NASASPACE}, {}},
		{"SciShow Kids space", {KC_SCISHOWKIDS}, {"sciShow kids space"}},
		{"StoryBots space", {KC_NETFLIXJR}, {"storybots space"}},
	}},
	{"drawing", "Drawing", true, {
		{"Art for Kids Hub", {KC_ARTKIDSHUB}, {}},
	}},
	{"stories", "Stories", true, {
		{"Netflix Jr. stories", {KC_NETFLIXJR}, {"storybots full episodes", "bedtime stories netflix jr"}},
		{"Sesame Street", {KC_SESAME}, {"sesame street stories", "sesame street elmo"}},
		{"CBeebies", {KC_CBEEBIES}, {"bedtime stories cbeebies"}},
		{"PBS KIDS", {KC_PBSKIDS}, {"pbs kids stories"}},
	}},
	{"blippi", "Blippi", true, {
		{"Blippi", {KC_BLIPPI}, {}},
		{"Blippi Plays", {KC_BLIPPIPLAYS}, {}},
	}},
	{"cartoons", "Cartoons", true, {
		{"Bluey", {KC_BLUEY}, {}},
		{"Peppa Pig", {KC_PEPPA, KC_PEPPATALES}, {}},
		{"Curious George", {KC_CURIOUSGEORGE}, {}},
		{"Masha and the Bear", {KC_MASHA}, {}},
		{"Oddbods", {KC_ODDBODS}, {}},
		{"Octonauts", {KC_OCTONAUTS}, {}},
		{"Hey Duggee", {KC_HEYDUGGEE}, {}},
		{"PAW Patrol", {KC_PAWPATROL}, {}},
		{"Sheriff Labrador", {KC_SHERIFF}, {}},
	}},
	{"gaming", "Gaming", true, {
		{"Minecraft adventures", {KC_MAIZEN, KC_MIKEYJJPLUS, KC_MIKEYJJ, KC_MILOCHIP}, {}},
		{"ChildrenPlayTV", {KC_CHILDRENPLAYTV}, {}},
		{"Blippi Plays", {KC_BLIPPIPLAYS}, {}},
	}},
	{"anime", "Anime", true, {
		{"Pokemon", {KC_POKEMONKIDS, KC_POKEMONTV}, {}},
		{"Beyblade", {KC_BEYBLADE}, {}},
		{"Hello Kitty and Friends", {KC_HELLOKITTY}, {}},
	}},
	{"history", "History", false, {
		{"Horrible Histories", {KC_HORRIBLEHIST}, {}},
	}},
	{"engineering", "Engineering", false, {
		{"Science Max", {KC_SCIENCEMAX}, {}},
		{"SciShow Kids engineering", {KC_SCISHOWKIDS}, {"sciShow kids engineering", "how things work for kids"}},
		{"Blippi builds", {KC_BLIPPI}, {"blippi construction vehicles", "blippi builds"}},
	}},
	{"math", "Math", false, {
		{"Numberblocks", {KC_NUMBERBLOCKS}, {}},
		{"PBS KIDS math", {KC_PBSKIDS}, {"pbs kids math"}},
		{"Math for kids", {KC_NUMBERBLOCKS, KC_ALPHABLOCKS, KC_PBSKIDS, KC_SCISHOWKIDS}, {"math for kids"}},
	}},
	{"body", "Body", false, {
		{"Operation Ouch", {KC_OUCH1, KC_OUCH2}, {}},
		{"SciShow Kids body", {KC_SCISHOWKIDS}, {"sciShow kids body"}},
	}},
	{"yoga", "Yoga & Movement", false, {
		{"Cosmic Kids Yoga", {KC_COSMICKIDS}, {}},
		{"Movement songs", {KC_SUPERSIMPLE, KC_COCOMELON, KC_PINKFONG, KC_LITTLEANGEL, KC_ABCKIDS, KC_MSRACHEL}, {"movement songs for kids", "action songs for kids", "freeze dance for kids"}},
	}},
	{"music", "Music", false, {
		{"Super Simple Songs", {KC_SUPERSIMPLE}, {}},
		{"Cocomelon", {KC_COCOMELON}, {}},
		{"Pinkfong & Baby Shark", {KC_PINKFONG}, {}},
		{"Little Angel", {KC_LITTLEANGEL}, {}},
		{"ABC Kids", {KC_ABCKIDS}, {}},
	}},
	{"nature", "Nature", false, {
		{"Nat Geo Kids", {KC_NATGEO}, {}},
		{"Wild Kratts", {KC_WILDKRATTS}, {}},
		{"SciShow Kids nature", {KC_SCISHOWKIDS}, {"sciShow kids animals", "sciShow kids nature"}},
		{"Dinolings", {KC_DINOLINGS}, {}},
	}},
	{"bluey", "Bluey", false, {
		{"Bluey clips", {KC_BLUEY, KC_ABCKIDS, KC_CBEEBIES}, {"bluey full episodes", "bluey clips", "bluey minisodes", "bluey"}, true},
	}},
};
static const int KIDS_YOUNGER_CATEGORY_COUNT = (int)(sizeof(kKidsYoungerCategories) / sizeof(kKidsYoungerCategories[0]));

static const KidsCategoryDef kKidsOlderCategories[] = {
	{"science", "Science", true, {
		{"SciShow Kids", {KC_SCISHOWKIDS}, {}},
		{"Science Max", {KC_SCIENCEMAX}, {}},
		{"Mark Rober", {KC_MARKROBER}, {}},
		{"Crash Course Kids", {KC_CRASHCOURSEKIDS}, {}},
	}},
	{"space", "Space", true, {
		{"NASA Space Place", {KC_NASASPACE}, {}},
		{"SciShow Kids space", {KC_SCISHOWKIDS}, {"sciShow kids space"}},
		{"TED-Ed space", {KC_TEDED}, {"ted ed space"}},
		{"Crash Course Kids space", {KC_CRASHCOURSEKIDS}, {"crash course kids space"}},
	}},
	{"animals", "Animals", true, {
		{"Nat Geo Kids", {KC_NATGEO}, {}},
		{"Wild Kratts", {KC_WILDKRATTS}, {}},
		{"BBC Earth Kids", {KC_BBCEARTHKIDS}, {}},
		{"SciShow Kids animals", {KC_SCISHOWKIDS}, {"sciShow kids animals"}},
	}},
	{"history", "History", true, {
		{"Horrible Histories", {KC_HORRIBLEHIST}, {}},
		{"TED-Ed history", {KC_TEDED}, {"ted ed history", "history for kids"}},
	}},
	{"engineering", "Engineering", true, {
		{"Crash Course Kids", {KC_CRASHCOURSEKIDS}, {}},
		{"Mark Rober", {KC_MARKROBER}, {}},
		{"Science Max", {KC_SCIENCEMAX}, {}},
		{"TED-Ed engineering", {KC_TEDED}, {"ted ed engineering", "engineering for kids"}},
	}},
	{"math", "Math", true, {
		{"mathantics", {KC_MATHANTICS}, {}},
		{"TED-Ed riddles", {KC_TEDED}, {"ted ed riddles", "math riddles"}},
	}},
	{"body", "Body", true, {
		{"Operation Ouch", {KC_OUCH1, KC_OUCH2}, {}},
		{"SciShow Kids body", {KC_SCISHOWKIDS}, {"sciShow kids body"}},
		{"TED-Ed body", {KC_TEDED}, {"ted ed body"}},
	}},
	{"drawing", "Drawing", true, {
		{"Art for Kids Hub", {KC_ARTKIDSHUB}, {}},
	}},
	{"cartoons", "Cartoons", true, {
		{"Gumball", {KC_GUMBALL}, {}},
		{"Oddbods", {KC_ODDBODS}, {}},
		{"Masha and the Bear", {KC_MASHA}, {}},
	}},
	{"gaming", "Gaming", true, {
		{"Minecraft adventures", {KC_MAIZEN, KC_MIKEYJJPLUS, KC_MIKEYJJ, KC_MILOCHIP}, {}},
		{"PrestonPlayz", {KC_PRESTON}, {}},
		{"ChildrenPlayTV", {KC_CHILDRENPLAYTV}, {}},
		{"Blippi Plays", {KC_BLIPPIPLAYS}, {}},
	}},
	{"anime", "Anime", true, {
		{"Pokemon", {KC_POKEMONTV, KC_POKEMONKIDS}, {}},
		{"Beyblade", {KC_BEYBLADE}, {}},
		{"Yu-Gi-Oh!", {KC_YUGIOH}, {}},
		{"Hello Kitty and Friends", {KC_HELLOKITTY}, {}},
	}},
	{"nature", "Nature & Earth", false, {
		{"BBC Earth Kids", {KC_BBCEARTHKIDS}, {}},
		{"Nat Geo Kids", {KC_NATGEO}, {}},
		{"Wild Kratts", {KC_WILDKRATTS}, {}},
		{"SciShow Kids nature", {KC_SCISHOWKIDS}, {"sciShow kids nature"}},
	}},
	{"technology", "Coding & Tech", false, {
		{"Mark Rober", {KC_MARKROBER}, {}},
		{"Crash Course Kids", {KC_CRASHCOURSEKIDS}, {}},
		{"TED-Ed tech", {KC_TEDED, KC_CRASHCOURSEKIDS, KC_SCISHOWKIDS}, {"ted ed technology", "how computers work for kids"}},
		{"SciShow engineering", {KC_SCISHOWKIDS}, {"sciShow kids engineering"}},
	}},
	{"puzzles", "Puzzles & Riddles", false, {
		{"TED-Ed riddles", {KC_TEDED}, {"ted ed riddles", "math riddles"}},
	}},
	{"geography", "World & Geography", false, {
		{"Nat Geo Kids", {KC_NATGEO}, {}},
		{"BBC Earth Kids", {KC_BBCEARTHKIDS}, {}},
		{"TED-Ed geography", {KC_TEDED, KC_NATGEO, KC_BBCEARTHKIDS}, {"ted ed geography", "geography for kids"}},
	}},
};
static const int KIDS_OLDER_CATEGORY_COUNT = (int)(sizeof(kKidsOlderCategories) / sizeof(kKidsOlderCategories[0]));

static YtPage gHomePage;
static int gHomeTopic = 0, gHomeSel = 0, gHomeTop = 0;
static long long gHomeChipScroll = 0;
static bool gHomeChipDragging = false;
static bool gHomeLoading = false, gHomeLoaded = false, gHomeAppending = false;
static std::string gHomeError;
static uint64_t gHomeReq = 0, gHomeContReq = 0;
static bool gHomeRefreshing = false, gHomeProfileRefreshPending = false, gHomeProfileRefreshSawBuild = false;
static long long gHomeRefreshingMinUntil = 0;
static bool gHomePullCandidate = false, gHomePullDragging = false, gHomePullStartTop = false;
static int gHomePullOffset = 0;
static double gHomePullVisual = 0.0;
static int gHomePullTarget = 0;
static long long gHomePullAnimLastMs = 0;
static int gHomeRefreshRestoreTopic = -1;
static int gHomeRefreshResetTopic = -1;
static bool gHomeProfileDirty = false;
// Pull-to-refresh is deliberately hard to trigger: the drag must start at the top of the list,
// stay mostly vertical and travel well past the old threshold before releasing arms it.
static const int PULL_START_SLOP = 24;
static const int HOME_PULL_TRIGGER = 96;
static const int HOME_PULL_MAX = 128;
static void homeRefreshStateReset()
{
	gHomeRefreshing = false;
	gHomeRefreshingMinUntil = 0;
	gHomeProfileRefreshPending = false;
	gHomeProfileRefreshSawBuild = false;
	gHomeRefreshRestoreTopic = -1;
	gHomeRefreshResetTopic = -1;
	gHomeProfileDirty = false;
	gHomePullCandidate = false;
	gHomePullDragging = false;
	gHomePullStartTop = false;
	gHomePullOffset = 0;
	gHomePullVisual = 0.0;
	gHomePullTarget = 0;
	gHomePullAnimLastMs = 0;
}
static std::vector<YtItem> gHistory;
static KidsFeedService gKidsFeed;
static uint64_t gKidsHomeReq = 0, gKidsFeedSeenVer = 0, gKidsFeedNonce = 0;
struct KidsFeedCacheEntry
{
	long long atMs = 0;
	std::vector<YtItem> items;
};
static std::unordered_map<std::string, KidsFeedCacheEntry> gKidsFeedCache;
static std::string gKidsPendingCacheKey;
static const long long KIDS_FEED_CACHE_TTL_MS = 5 * 60 * 1000;
static void kidsFeedCacheClear()
{
	gKidsFeedCache.clear();
	gKidsPendingCacheKey.clear();
}

static std::string gSearchQuery, gSearchInput;
static YtPage gSearchPage;
static int gSearchSel = 0, gSearchTop = 0;
static AppState gSearchReturnState = ST_HOME;
static bool gSearchLoading = false, gSearchLoaded = false, gSearchAppending = false;
static std::string gSearchError;
static uint64_t gSearchReq = 0, gSearchContReq = 0;
static int gSearchAttempt = 0;
static std::string gSearchServiceQuery;
static std::string gSearchBlockedTopic; // query matched a locally blocked topic (results suppressed)
static std::string gSearchIdFallback; // bare 11-char query opened as a video ID; search if that ID is invalid
static searchui::TypingFocus gSearchTypingFocus = searchui::TypingFocus::Key;
static searchui::ResultsFocus gSearchResultsFocus = searchui::ResultsFocus::Row;
static bool gSearchTypingFocusVisible = false;
static bool gSearchResultsFocusVisible = false;

static YtItem gDetailItem;
static YtDetails gDetails;
static YtDetails gPlayDetails;
static YtDetails gPlayDetailsPending;
static bool gDetailsLoading = false, gDetailsLoaded = false;
static std::string gDetailsError;
static int gDetailsScroll = 0, gDetailsMaxScroll = 0;
static uint64_t gDetailsReq = 0, gPlayDetailsReq = 0;
static AppState gDetailsReturnState = ST_HOME;
static bool gDetailsExpanded = false;
static std::string gDetailsDescKey;
static std::vector<std::string> gDetailsDescLines;
static std::string gDetailsMsg;
static long long gDetailsMsgUntil = 0;
static long long gDetailsModalClosedMs = 0;
static std::string gDetailsDlFailKey;
static std::string gDetailsTitleCacheKey;
static std::vector<std::string> gDetailsTitleCacheLines;

static YtChannel gChannel;
static std::string gChannelShownId, gChannelError;
static bool gChannelLoading = false, gChannelLoaded = false, gChannelAppending = false;
enum ChannelFocusTarget { CH_FOCUS_VIDEO = 0, CH_FOCUS_SUBSCRIBE, CH_FOCUS_MORE, CH_FOCUS_MENU };
static bool gChannelMenuOpen = false;
static int gChannelFocus = CH_FOCUS_VIDEO;
static int gChannelSel = 0, gChannelTop = 0;
static uint64_t gChannelReq = 0, gChannelContReq = 0;
static AppState gChannelReturnState = ST_HOME;

// Local library (Liked / Saved) and signed-in account lists (Subscriptions / History / Library playlists)
static std::vector<YtItem> gLiked, gSaved;
static std::vector<YtItem> gLikedView, gSavedView; // blocked-filtered view used by the Library screen
static int gLibTab = 0, gLibSel = 0, gLibTop = 0;
static int gSubsSel = 0, gSubsTop = 0, gHistSel = 0, gHistTop = 0, gYouSel = 0, gYouCount = 0;
static bool gYouFocusVisible = false;
// Selection outline on browse lists: hidden until the user navigates with D-pad up/down.
static bool gBrowseFocusVisible = false;
static bool gSubsPullCandidate = false, gSubsPullDragging = false, gSubsPullStartBottom = false;
static int gSubsPullOffset = 0, gSubsPullLastY = 0;
static double gSubsPullVisual = 0.0;
static int gSubsPullTarget = 0;
static long long gSubsPullAnimLastMs = 0;
static bool gSubsRefreshCandidate = false, gSubsRefreshDragging = false, gSubsRefreshStartTop = false;
static int gSubsRefreshOffset = 0;
static double gSubsRefreshVisual = 0.0;
static int gSubsRefreshTarget = 0;
static long long gSubsRefreshAnimLastMs = 0;
static bool gSubsRefreshing = false, gSubsProfileRefreshPending = false, gSubsProfileRefreshSawBuild = false;
static long long gSubsRefreshMinUntil = 0;
static int gChannelsSel = 0, gChannelsTop = 0;
struct AccountListState
{
	YtPage page;
	bool loading = false, loaded = false, loadingMore = false;
	std::string error, moreError;
	uint64_t req = 0, contReq = 0;
};
static AccountListState gSubs, gChannels, gHist, gPlaylists, gPlaylistItems;
// TVHTML5 FEhistory returns only the newest item plus a continuation token; auto-load the
// latest page window (30 items) so History opens with the full recent list.
static const size_t HIST_AUTO_TARGET = 30;
static int gHistAutoSteps = 0;
static bool gHistClearDialogOpen = false, gHistClearBusy = false;
static int gHistClearDialogSel = 0; // 0 = Cancel, 1 = Clear
static uint64_t gHistClearReq = 0;
static std::string gHistClearError, gHistClearNotice;
static long long gHistClearNoticeUntil = 0;
static std::string gActionToast;
static long long gActionToastUntil = 0;
static int gHistMenuIndex = -1; // row index whose 3-dot menu is open (-1 = closed)
static bool gHistSwipeActive = false; // finger dragging a row left
static bool gHistSwipeSettling = false;
static bool gHistSwipeDragFromOpen = false;
static int gHistDragIndex = -1;
static double gHistSwipeDragStartOffset = 0.0;
static double gHistSwipeVisual = 0.0;
static int gHistSwipeOpenIndex = -1; // row left open to reveal the delete action
static long long gHistSwipeAnimLastMs = 0;
// Home / Subscriptions (signed-out only): swipe a video left to reveal the green Mark as watched action.
static bool gFeedSwipeActive = false;
static bool gFeedSwipeDragFromOpen = false;
static bool gFeedSwipeSettling = false;
static AppState gFeedSwipeState = ST_HOME;
static int gFeedSwipeDragIndex = -1;
static double gFeedSwipeDragStartOffset = 0.0;
static double gFeedSwipeVisual = 0.0;
static int gFeedSwipeOpenIndex = -1;
static long long gFeedSwipeAnimLastMs = 0;
static std::string gFeedSwipeVideoId;
static void resetFeedSwipe()
{
	gFeedSwipeActive = false;
	gFeedSwipeDragFromOpen = false;
	gFeedSwipeSettling = false;
	gFeedSwipeState = ST_HOME;
	gFeedSwipeDragIndex = -1;
	gFeedSwipeDragStartOffset = 0.0;
	gFeedSwipeVisual = 0.0;
	gFeedSwipeOpenIndex = -1;
	gFeedSwipeAnimLastMs = 0;
	gFeedSwipeVideoId.clear();
}
static void resetHistorySwipe()
{
	gHistSwipeActive = false;
	gHistSwipeSettling = false;
	gHistSwipeDragFromOpen = false;
	gHistDragIndex = -1;
	gHistSwipeDragStartOffset = 0.0;
	gHistSwipeVisual = 0.0;
	gHistSwipeOpenIndex = -1;
	gHistSwipeAnimLastMs = 0;
}
static bool markWatchedFeatureAvailable()
{
	return feedui::markWatchedAvailable(gAuth.signedIn(), gKidsMode);
}
struct HistPendingRemove
{
	uint64_t req = 0;
	YtItem item;
	int index = 0;
};
static std::vector<HistPendingRemove> gHistPendingRemoves;
static uint64_t gYtFeedbackSeenVersion = 0;
static std::string gPlaylistBrowseId, gPlaylistTitle;
static int gPlaylistSel = 0, gPlaylistTop = 0;

static uint64_t gYtSeenVersion = 0, gThumbsSeenVersion = 0, gExtrasSeenVersion = 0, gAuthSeenVersion = 0;
static bool gAuthWasSignedIn = false;
static std::string gExtrasReqId;
static std::string gTopArtShown;
static bool gTopGlOk = false, gThumbsOk = false;
static std::vector<AppState> gNavStack;

// playback bottom page/tabs
enum PlayPage { PP_CONTROLS = 0, PP_INFO = 1, PP_RELATED = 2, PP_COMMENTS = 3 };
static const int PLAY_PAGE_COUNT = 4;
static int gPlayPage = 0, gPlayInfoScroll = 0, gPlayInfoMaxScroll = 0, gPlayRelSel = 0, gPlayRelTop = 0;
static int gPlayCommentsScroll = 0, gPlayCommentsMaxScroll = 0, gPlayCommentsTotalH = 0;
static bool gPlayCommentsAutoMoreArmed = true;
static uint64_t gPlayCommentsLayoutSig = 0;
struct NormalReplyBlock
{
	std::string author;
	std::vector<std::string> lines;
	int y = 0;
	int h = 0;
};
struct NormalCommentLayout
{
	std::vector<std::string> lines;
	std::vector<NormalReplyBlock> replies;
	std::string buttonLabel;
	int buttonY = -1, buttonH = 0;
	std::string stateLine, truncLine;
	int stateY = -1, truncY = -1;
	int h = 0;
};
static std::vector<NormalCommentLayout> gPlayCommentLayouts;

// touch gesture state (pending Hit declared after struct Hit)
static bool gTouchDrag = false;
static bool gTouchMoved = false;
static bool gTouchHoriz = false;
static int gTouchLastY = 0, gTouchAccum = 0;
static int gTouchLastX = 0, gTouchAccumX = 0;
// Timestamp of the touch event currently being dispatched (0 for synthetic test actions).
static long long gTouchEventMs = 0;
struct ListFlingState
{
	bool active = false;
	AppState state = ST_HOME;
	double velocity = 0.0; // spec px/s, positive scrolls toward later items
	long long lastMs = 0;
};
static ListFlingState gListFling;
static bool gListDragVelocityValid = false;
static long long gListDragLastMs = 0;
static int gListDragPendingPx = 0;
static double gListDragVelocity = 0.0;

// layout constants shared by the legacy message panels and the playback Related tab
static const int CARD_X = 10, CARD_W = 620, CARD_PITCH = 66;
static const int HOME_VISIBLE = 5;
// Home rows start below the category chips; pulling down opens a gap for the refresh spinner.
static const int HOME_FEED_Y = 78;
static const int HOME_REFRESH_OPEN = 28;
static const int HOME_REFRESH_CY = HOME_FEED_Y + 10;
static const int HOME_INDICATOR_MIN = 20;
// Subscriptions: pulling up at the bottom opens a gap for the next page.
static const int SUBS_FEED_Y = 62;
static const int SUBS_VISIBLE = 5;
static const int SUBS_PULL_TRIGGER = 56;
static const int SUBS_PULL_MAX = 88;
static const int SUBS_LOADMORE_OPEN = 28;
static const int SUBS_INDICATOR_MIN = 20;
static const int SUBS_INDICATOR_CY = 414;
static const int SUBS_REFRESH_TRIGGER = 96;
static const int SUBS_REFRESH_MAX = 128;
static const int SUBS_REFRESH_OPEN = 28;
static const int SUBS_REFRESH_INDICATOR_MIN = 20;
static const int SUBS_REFRESH_CY = 68;
static const int CHANNEL_VISIBLE = 5;
static const int HISTORY_VISIBLE = 5;
static const int PAGE_LIST_Y = 64, PAGE_VISIBLE = 5;
static const int PLAYLIST_LIST_Y = 84, PLAYLIST_VISIBLE = 5;
static const int REL_VISIBLE = 3;
static const size_t MAX_LIST_ITEMS = 300;
static double gResumeSeconds = 0;

// top-screen instruction overlay + on-screen OSD state
static std::vector<std::string> gFrameHints;
static std::vector<std::string> gBottomHints;
static std::string gHintKey;
static std::string gTopChromeKey;
static bool gTopOverlayDirty = false;
static bool gVideoNeedsRedraw = false;
static bool gVideoFill = false;
static int gSysVol = -1;
static long long gSysVolUntil = 0;
static long long gVideoVolUntil = 0;
static int gDockFocus = -1;
static bool gOsdInited = false;
static long long gOsdStamp = 0;

static std::string gUrlText = "https://www.youtube.com/watch?v=";
static int gKbdLayer = 0; // 0 lower/digits, 1 upper/symbols, 2 symbols (BananaOS-style three-layer keyboard)
static int gSelKey = 0;
static int gQuality = 480;
static int qualityIndex(int q) { return q >= 720 ? 2 : (q >= 480 ? 1 : 0); }
static int qualityFromIndex(int i) { return i <= 0 ? 360 : (i == 1 ? 480 : 720); }
static int qualityClamp(int q) { return q >= 720 ? 720 : (q >= 480 ? 480 : 360); }
static std::string gNotice, gErrorMsg, gCanonical;
static bool gHeadphonePauseMsg = false;
static const char* const kRoutePauseNoticeText = "Headphones unplugged. Press A to resume.";
static playui::UndoState gUndoState;
static bool gPlayerSheetOpen = false;
static int gPlayerSheetRow = 1, gPlayerSheetCol = 0;
// Sheet rows: 0 header (Quit app, App settings, Done), 1 Quality, 2 Speed, 3 Picture, 4 Volume.
static int playerSheetCols(int row)
{
	switch (row)
	{
	case 0: return 3;
	case 1: return 3;
	case 2: return 5;
	case 3: return 2;
	case 4: return 2;
	default: return 1;
	}
}
static long long gStateStartMs = 0;
static ResolvedMedia gMedia;
static double gPendingSeek = 0;
static bool gRetryUsed = false;
static bool gMediaLoaded = false;
static std::string gStateDir;
static bool gAutoPlayPending = false, gBench = false;
static long long gResolveStartMs = 0, gLastBenchMs = 0;
static double gLastProgressPos = -1;
static long long gLastProgressMs = 0;
static uint64_t gLoadErrSeq = 0;
static uint64_t gLoadAuthSeq = 0;
static int gPreflightRetries = 0;

static bool gBottomDirty = true;
static void setBrowseFocusVisible(bool visible)
{
	if (gBrowseFocusVisible == visible) return;
	gBrowseFocusVisible = visible;
	gBottomDirty = true;
}
// Close the open action with a smooth slide instead of snapping it shut. State/videoId stay on the
// row until the settle animation reaches zero.
static void closeFeedSwipeAnimated()
{
	if (!markWatchedFeatureAvailable())
	{
		resetFeedSwipe();
		gBottomDirty = true;
		return;
	}
	int idx = gFeedSwipeOpenIndex >= 0 ? gFeedSwipeOpenIndex : gFeedSwipeDragIndex;
	double visual = gFeedSwipeVisual;
	if (idx < 0 || visual <= 0.5)
	{
		resetFeedSwipe();
		gBottomDirty = true;
		return;
	}
	gFeedSwipeActive = false;
	gFeedSwipeDragFromOpen = false;
	gFeedSwipeSettling = true;
	gFeedSwipeOpenIndex = -1;
	gFeedSwipeDragIndex = idx;
	gFeedSwipeDragStartOffset = 0.0;
	gFeedSwipeVisual = visual;
	gFeedSwipeAnimLastMs = btNowMs();
	if (getenv("BT_DEBUG")) btLog("ui: feed swipe closing from=%.0f", visual);
	gBottomDirty = true;
}
static void closeHistorySwipeAnimated()
{
	int idx = gHistSwipeOpenIndex >= 0 ? gHistSwipeOpenIndex : gHistDragIndex;
	double visual = gHistSwipeVisual;
	if (idx < 0 || visual <= 0.5)
	{
		resetHistorySwipe();
		gBottomDirty = true;
		return;
	}
	gHistSwipeActive = false;
	gHistSwipeDragFromOpen = false;
	gHistSwipeSettling = true;
	gHistSwipeOpenIndex = -1;
	gHistDragIndex = idx;
	gHistSwipeDragStartOffset = 0.0;
	gHistSwipeVisual = visual;
	gHistSwipeAnimLastMs = btNowMs();
	if (getenv("BT_DEBUG")) btLog("ui: history swipe closing from=%.0f", visual);
	gBottomDirty = true;
}
static void showActionToast(const std::string& msg, long long ms = 2600)
{
	gActionToast = msg;
	gActionToastUntil = btNowMs() + std::max(0LL, ms);
	gBottomDirty = true;
	btLog("ui: toast %s", msg.c_str());
}
static int gLastDrawnSec = -1;
static bool gLastBuffering = false, gLastPaused = false, gLastSeeking = false;
static long long gLastSpinMs = 0;
static bool gQuit = false;

// ---------- Shorts mode (rotated portrait layout, optional; normal UI is untouched) ----------
static bool gShortsMode = false;
static int gShortsRot = 90; // clockwise content rotation: 90 = device rotated CCW (top screen becomes left panel)
static AppState gShortsReturnState = ST_HOME;
static ShortsFeed gShortsFeed;
static ShortsPrefetcher gShortsPrefetch;
static ShortsComments gShortsComments;
static std::vector<ShortFeedItem> gShortItems;
static int gShortIndex = 0;
static bool gShortPendingNext = false;
static bool gShortsPlayStarted = false;
static bool gShortFeedLoading = false, gShortFeedFailed = false, gShortFeedEnded = false;
static std::string gShortFeedError;
static std::string gShortTitle, gShortChannel, gShortMetaId;
static double gShortDuration = 0;
static bool gShortsResolving = false;
static bool gShortsLocalPlayback = false;
static std::string gShortError, gShortNotice;
static long long gShortNoticeUntil = 0;
static long long gShortsNavStartMs = 0, gShortsEnterMs = 0;
static bool gShortsCommentsOpen = false;
static bool gShortsCommentAutoMoreArmed = true;
static int gShortsCommentScroll = 0, gShortsCommentMaxScroll = 0;
static std::string gShortsCommentLayoutId;
static size_t gShortsCommentLayoutCount = 0;
static std::vector<std::vector<std::string>> gShortsCommentLines;
static std::vector<int> gShortsCommentHeights;
static int gShortsCommentTotalH = 0;
static uint64_t gShortsSeenFeedVer = 0, gShortsSeenPrefetchVer = 0, gShortsSeenCommentsVer = 0;
static SDL_Texture* gShortsTarget = nullptr;
static int gShortsTargetW = 0, gShortsTargetH = 0;
// Shorts screen swap: video on the touch panel, controls on the other panel.
static bool gShortsVideoOnBottom = true;
static bool gShortsTopUiDirty = true, gShortsBottomOverlayDirty = true, gShortsTopOverlayDirty = true;
static uint64_t gShortsSeenOverlayKey = 0;
static long long gShortsSpinTickMs = 0;
static int gShortsFeedAttempt = 0, gShortsCommentsAttempt = 0, gShortsVideoAttempt = 0;
static bool gShortsFeedErrorLogged = false, gShortsCommentsErrorLogged = false, gShortsVideoErrorLogged = false;
static std::string gShortsCommentsAttemptId;
static SDL_Texture* gShortsOverlayTarget = nullptr;
static SDL_Texture* gShortsTopUiTarget = nullptr;
static SDL_Texture* gShortsLandscapeTarget = nullptr;
static int gShortsOverlayW = 0, gShortsOverlayH = 0;
static int gShortsTopUiW = 0, gShortsTopUiH = 0;
static int gShortsLandscapeW = 0, gShortsLandscapeH = 0;
static SDL_Texture* gShortsVideoTex = nullptr;
static bool gShortsVideoFrameValid = false;
static std::string gShortsVideoTexId;
static unsigned int gShortsVidFbo = 0, gShortsVidGlTex = 0;
static int gShortsVidW = 0, gShortsVidH = 0;
static std::vector<uint8_t> gShortsVidPixels, gShortsVidRows, gShortsTopPixels;
static bool gShortsTouchHasButton = false;
static int gShortsTouchAction = 0, gShortsTouchValue = 0;
static bool gShortsTouchDrag = false;
static bool gShortsTouchSwipe = false;
static bool gShortsTouchMoved = false;
static bool gShortsTouchSwipeUsed = false;
static int gShortsTouchStartX = 0, gShortsTouchStartY = 0, gShortsTouchLastY = 0;
static long long gShortsActionsBaseMs = 0;

// Shorts mockup palette (single definition, reused by every Shorts surface).
static const SDL_Color S_BG{15, 15, 15, 255};
static const SDL_Color S_TEXT{245, 245, 245, 255};
static const SDL_Color S_SECONDARY{180, 180, 180, 255};
static const SDL_Color S_BUTTON{36, 36, 36, 255};
static const SDL_Color S_DISABLED{24, 24, 24, 255};
static const SDL_Color S_DISABLED_TEXT{143, 143, 143, 255};
static const SDL_Color S_ACCENT{255, 210, 63, 255};
static const SDL_Color S_ON_ACCENT{43, 32, 0, 255};
static const SDL_Color S_TRACK{51, 51, 51, 255};
static const SDL_Color S_DIVIDER{38, 38, 38, 255};
static const SDL_Color S_BLACK{0, 0, 0, 255};

static volatile sig_atomic_t gSigTerm = 0, gSigCont = 0;

// ---------- input / hit testing ----------
enum LButton { LB_NONE = 0, LB_A, LB_B, LB_X, LB_Y, LB_L, LB_R, LB_UP, LB_DOWN, LB_LEFT, LB_RIGHT, LB_START, LB_SELECT, LB_L3, LB_L2, LB_R2 };
enum HitAction {
	HA_KEY = 1, HA_PLAY, HA_CANCEL, HA_TOGGLE_PAUSE, HA_STOP, HA_SEEK_REL, HA_SEEK_ABS,
	HA_REPLAY, HA_EDIT, HA_RETRY, HA_SB_SETTINGS, HA_SB_BACK, HA_SB_MASTER, HA_SB_CAT, HA_SB_UNDO, HA_SB_VIDEO,
	HA_HOME_URL, HA_HOME_SEARCH, HA_TOPIC, HA_CARD, HA_LIST_DRAG, HA_SEARCH_EDIT, HA_SEARCH_FIELD, HA_SEARCH_CLEAR, HA_SEARCH_BACK,
	HA_DETAILS_PLAY, HA_DETAILS_CHANNEL, HA_DETAILS_BACK, HA_DETAILS_REFRESH,
	HA_CHANNEL_BACK, HA_CHANNEL_REFRESH, HA_PLAY_PAGE, HA_SPEED, HA_VOL_DOWN, HA_VOL_UP,
	HA_INFO_DRAG, HA_SEARCH_SUBMIT, HA_SEARCH_CANCEL, HA_RELATED_OPEN, HA_GO_HOME, HA_NAV_BACK,
	HA_DETAILS_LIKE, HA_DETAILS_SAVE, HA_LIB_TAB, HA_SETTINGS_TAB, HA_SETTINGS_FEAT, HA_AUDIO_ONLY, HA_VIDEO_ASPECT,
	HA_OPEN_LIBRARY, HA_ACCOUNT_PRIMARY, HA_LIB_REFRESH,
	HA_DOCK_HOME, HA_DOCK_SHORTS, HA_DOCK_SUBS, HA_DOCK_YOU,
	HA_YOU_HISTORY, HA_YOU_LIBRARY, HA_YOU_SETTINGS, HA_YOU_SIGNIN, HA_YOU_ACCOUNT, HA_YOU_QUIT,
	HA_QUALITY_OPEN, HA_QUALITY_OPT, HA_QUALITY_CLOSE, HA_PLAYER_MORE, HA_PLAYER_SPEED,
	HA_SHEET_OPEN_QUALITY, HA_SHEET_OPEN_SPEED, HA_SHEET_OPEN_MORE, HA_SHEET_DONE, HA_SHEET_BACKDROP,
	HA_SHEET_QUIT, HA_SHEET_SETTINGS, HA_SHEET_QUALITY, HA_SHEET_SPEED, HA_SHEET_PICTURE,
	HA_SHEET_VOL_DOWN, HA_SHEET_VOL_UP, HA_UNDO_SKIP,
	HA_UPDATE_CHECK, HA_UPDATE_INSTALL, HA_UPDATE_RESTART,
	HA_LIST_MORE,
	HA_SHORTS_ENTER, HA_SHORTS_EXIT, HA_SHORTS_HOME, HA_SHORTS_PREV, HA_SHORTS_NEXT, HA_SHORTS_PAUSE, HA_SHORTS_COMMENTS,
	HA_SHORTS_VOL_DOWN, HA_SHORTS_VOL_UP,
	HA_SHORTS_CLOSE_COMMENTS, HA_SHORTS_MORE, HA_SHORTS_COMMENTS_RETRY, HA_SHORTS_RETRY, HA_SHORTS_RETRY_FEED,
	HA_SHORTS_DRAG, HA_PLAY_COMMENTS_MORE, HA_PLAY_COMMENTS_RETRY, HA_PLAY_COMMENT_REPLIES,
	HA_SHORTS_SWAP,
	HA_KIDS_TOGGLE, HA_KIDS_LEVEL, HA_KIDS_SEARCH, HA_KIDS_CATEGORIES, HA_KIDS_PIN_CHANGE, HA_KIDS_PIN_REMOVE, HA_KIDS_BACK,
	HA_KIDS_CAT_TOGGLE, HA_KIDS_CAT_DEFAULTS, HA_KIDS_CAT_CLEAR, HA_KIDS_CAT_BACK, HA_KIDS_CAT_REORDER,
	HA_PIN_DIGIT, HA_PIN_CLEAR, HA_PIN_BACK, HA_PIN_CANCEL,
	HA_YOU_KIDS_PARENT, HA_YOU_KIDS_EXIT,
	HA_DETAILS_DOWNLOAD, HA_YOU_DOWNLOADS, HA_DOWNLOAD_DELETE, HA_DOWNLOAD_TAB, HA_DL_OPTION, HA_DL_CONFIRM, HA_DL_CANCEL,
	HA_DL_BACKDROP,
	HA_IMPORT_OPEN, HA_IMPORT_BACK, HA_IMPORT_REBUILD, HA_IMPORT_CLEAR, HA_IMPORT_RETRY,
	HA_CHANNEL_LOCAL_SUB, HA_SUBS_CHANNELS, HA_HISTORY_CLEAR, HA_HISTORY_CLEAR_CANCEL, HA_HISTORY_CLEAR_CONFIRM,
	HA_HISTORY_ITEM_MENU, HA_HISTORY_ITEM_DELETE, HA_HISTORY_MENU_CLOSE,
	HA_HISTORY_SWIPE_DELETE, HA_HISTORY_SWIPE_CLOSE, HA_HISTORY_SWIPE_DRAG,
	HA_FEED_MARK_WATCHED, HA_FEED_SWIPE_CLOSE, HA_FEED_SWIPE_DRAG,
	HA_ST_SHEET_BACKDROP, HA_ST_SHEET_CLOSE, HA_ST_SHEET_CHANGE_PIN, HA_ST_SHEET_REMOVE_PIN,
	HA_ST_SHEET_SIGNOUT_CONFIRM, HA_ST_SHEET_SIGNOUT_CANCEL,
	HA_ST_SHEET_CLEAR_CONFIRM, HA_ST_SHEET_CLEAR_CANCEL,
	HA_ACCOUNT_SIGNOUT_OPEN, HA_ACCOUNT_PRIVACY, HA_UPDATE_ABOUT, HA_UPDATE_NOTES,
	HA_KIDS_CLEAR_OPEN, HA_KIDS_CAT_ADD, HA_KIDS_CAT_HIDE,
	HA_ST_SCROLL_DRAG,
	HA_CHANNEL_SUB, HA_CHANNEL_MORE, HA_CHANNEL_MENU_CLOSE, HA_CHANNEL_BLOCK_TOGGLE, HA_CHANNEL_UNBLOCK,
	HA_SETTINGS_BLOCKED, HA_BLOCKED_UNBLOCK,
	HA_BLOCKED_TAB, HA_BLOCKED_TOPIC_ADD, HA_BLOCKED_TOPIC_REMOVE,
	HA_BLOCKED_TOPIC_FIELD, HA_BLOCKED_TOPIC_CLEAR, HA_BLOCKED_TOPIC_CANCEL
};
struct Hit { SDL_Rect r; int action; int value; };
static std::vector<Hit> gHits;
static int gTouchDragStartX = 0, gTouchDragStartY = 0;
static Hit gTouchPending{};
static bool gTouchHasPending = false;
static int gHeldDir = LB_NONE;
static AppState gHeldState = ST_HOME;
static long long gNextRepeatMs = 0;
static bool gTrigL = false, gTrigR = false;
struct MediaKeyDev { std::string path; int fd = -1; dev_t rdev = 0; };
static std::vector<MediaKeyDev> gMediaKeyDevs;
static long long gMediaKeyScanMs = 0;

struct TouchMsg { int kind; float x, y; long long ms; };

static void addHit(int x, int y, int w, int h, int action, int value = 0)
{
	gHits.push_back(Hit{SDL_Rect{x, y, w, h}, action, value});
}

// ---------- text / drawing helpers ----------
// Replace glyphs the bundled fonts lack (emoji/symbols) so titles don't show tofu boxes.
// Log each code point the bundled fonts lack once (U+XXXX), then strip it so titles/descriptions
// never show tofu boxes. ASCII is always kept; newlines survive for wrapping.
static std::unordered_map<uint64_t, bool> gGlyphSupportCache;
static std::unordered_set<uint32_t> gMissingGlyphsLogged;
static bool fontProvidesCodepoint(TTF_Font* f, uint32_t cp)
{
	if (!f) return true;
	if (cp < 0x80) return true;
	uint64_t key = ((uint64_t)(uintptr_t)f << 32) ^ (uint64_t)cp;
	auto it = gGlyphSupportCache.find(key);
	if (it != gGlyphSupportCache.end()) return it->second;
	bool ok = TTF_GlyphIsProvided32(f, (Uint32)cp) != 0;
	gGlyphSupportCache.emplace(key, ok);
	if (!ok && gMissingGlyphsLogged.insert(cp).second)
		btLog("font: missing glyph U+%04X stripped from text", cp);
	return ok;
}

static std::string filterSupportedGlyphs(TTF_Font* f, const std::string& in)
{
	if (!f || in.empty()) return in;
	bool ascii = true;
	for (unsigned char c : in) if (c >= 0x80) { ascii = false; break; }
	if (ascii) return in;
	std::string out;
	out.reserve(in.size());
	bool lastSpace = false;
	for (size_t i = 0; i < in.size();)
	{
		unsigned char c = (unsigned char)in[i];
		size_t len = 1;
		uint32_t cp = c;
		if (c >= 0xF0) { len = 4; cp = c & 0x07; }
		else if (c >= 0xE0) { len = 3; cp = c & 0x0F; }
		else if (c >= 0xC0) { len = 2; cp = c & 0x1F; }
		if (i + len > in.size()) { len = 1; cp = c; }
		for (size_t k = 1; k < len; k++) cp = (cp << 6) | ((unsigned char)in[i + k] & 0x3F);
		if (cp == '\n')
		{
			out += '\n';
			lastSpace = false;
			i += len;
			continue;
		}
		if (cp == '\t') cp = ' ';
		if (cp < 0x20 && cp != '\n') { i += len; continue; }
		bool keep = cp < 0x80 || fontProvidesCodepoint(f, cp);
		if (!keep)
		{
			i += len;
			continue;
		}
		if (cp == ' ')
		{
			if (!lastSpace && !out.empty() && out.back() != '\n')
			{
				out += ' ';
				lastSpace = true;
			}
			i += len;
			continue;
		}
		out.append(in, i, len);
		lastSpace = false;
		i += len;
	}
	while (!out.empty() && out.back() == ' ') out.pop_back();
	return out;
}

static std::string displayText(const std::string& in)
{
	bool ascii = true;
	for (unsigned char c : in) if (c >= 0x80) { ascii = false; break; }
	if (ascii) return in;
	std::string out;
	out.reserve(in.size());
	bool lastSpace = false;
	for (size_t i = 0; i < in.size();)
	{
		unsigned char c = (unsigned char)in[i];
		size_t len = 1;
		uint32_t cp = c;
		if (c >= 0xF0) { len = 4; cp = c & 0x07; }
		else if (c >= 0xE0) { len = 3; cp = c & 0x0F; }
		else if (c >= 0xC0) { len = 2; cp = c & 0x1F; }
		if (i + len > in.size()) { len = 1; cp = c; }
		for (size_t k = 1; k < len; k++) cp = (cp << 6) | ((unsigned char)in[i + k] & 0x3F);
		if (cp == ' ')
		{
			if (!out.empty() && !lastSpace) { out += ' '; lastSpace = true; }
			i += len;
			continue;
		}
		bool drop = cp == 0x200D || cp == 0x20E3 || (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0x1F000) ||
		            (cp >= 0x2190 && cp <= 0x2BFF);
		if (!drop) { out.append(in, i, len); lastSpace = false; }
		i += len;
	}
	while (!out.empty() && out.back() == ' ') out.pop_back();
	return out;
}

static int textWidth(TTF_Font* f, const std::string& s)
{
	int w = 0, h = 0;
	std::string t = filterSupportedGlyphs(f, displayText(s));
	if (!f || t.empty() || TTF_SizeUTF8(f, t.c_str(), &w, &h) != 0) return 0;
	return (int)lround(w / gUiScale);
}
static int textHeight(TTF_Font* f)
{
	return f ? (int)lround(TTF_FontHeight(f) / gUiScale) : 0;
}
static int drawText(TTF_Font* f, const std::string& s, int x, int y, SDL_Color c)
{
	if (!f || s.empty()) return 0;
	std::string shown = filterSupportedGlyphs(f, displayText(s));
	if (shown.empty()) return 0;
	SDL_Surface* surf = TTF_RenderUTF8_Blended(f, shown.c_str(), c);
	if (!surf) return 0;
	SDL_Texture* tex = SDL_CreateTextureFromSurface(gRen, surf);
	int sw = surf->w, sh = surf->h;
	SDL_FreeSurface(surf);
	if (!tex) return 0;
	SDL_Rect dst{x, y, (int)lround(sw / gUiScale), (int)lround(sh / gUiScale)};
	SDL_RenderCopy(gRen, tex, nullptr, &dst);
	SDL_DestroyTexture(tex);
	return dst.w;
}
static void drawTextCentered(TTF_Font* f, const std::string& s, int cx, int y, SDL_Color c)
{
	int w = textWidth(f, s);
	drawText(f, s, cx - w / 2, y, c);
}
static void drawTextRight(TTF_Font* f, const std::string& s, int rightX, int y, SDL_Color c)
{
	int w = textWidth(f, s);
	drawText(f, s, rightX - w, y, c);
}
static void fillRect(int x, int y, int w, int h, SDL_Color c)
{
	SDL_SetRenderDrawColor(gRen, c.r, c.g, c.b, c.a);
	SDL_Rect r{x, y, w, h};
	SDL_RenderFillRect(gRen, &r);
}
static void fillCircle(int cx, int cy, int r, SDL_Color c)
{
	drawCircleAA(cx, cy, r, c);
}
static void fillRoundRect(int x, int y, int w, int h, int r, SDL_Color c)
{
	drawRoundRectAA(x, y, w, h, r, c);
}
static void fillRoundBorder(int x, int y, int w, int h, int r, SDL_Color border, SDL_Color bg)
{
	drawRoundBorderAA(x, y, w, h, r, 1, border, bg);
}

// Player redesign coordinates are specified in physical 1024x768 pixels while the bottom UI renders
// on a 640x480 logical canvas scaled by gUiScale (1.6 on the RG DS Plus). Convert physical spec px
// to logical px at the edge so the new layout lands on the specified pixels without touching other screens.
static int PX(int px)
{
	return (int)lround((double)px / gUiScale);
}
static bool gPlayerIdle = false;
static bool gPlayerTouchSwallow = false;
static long long gPlayerLastInputMs = 0;
static long long gPlayerIdleRedrawMs = 0;
static void playerIdleClear()
{
	gPlayerIdle = false;
	gPlayerTouchSwallow = false;
	gPlayerLastInputMs = 0;
	gPlayerIdleRedrawMs = 0;
}
static void playerIdleReset(long long now)
{
	playerIdleClear();
	gPlayerLastInputMs = now;
}
static void playerNoteInput(long long now)
{
	if (gState != ST_PLAYING || gShortsMode) return;
	gPlayerLastInputMs = now;
	if (gPlayerIdle)
	{
		gPlayerIdle = false;
		gPlayerIdleRedrawMs = 0;
		gBottomDirty = true;
		btLog("player: idle wake");
	}
}
static void detailsSetMessage(const std::string& msg, long long ms = 2500)
{
	gDetailsMsg = msg;
	gDetailsMsgUntil = btNowMs() + std::max(0LL, ms);
	gBottomDirty = true;
}

static int PXSpan(int startPx, int lengthPx)
{
	int a = PX(startPx);
	int b = PX(startPx + lengthPx);
	return std::max(1, b - a);
}
static int PXTextTop(TTF_Font* f, int baselinePx)
{
	int asc = f ? TTF_FontAscent(f) : 0;
	return (int)lround((double)(baselinePx - asc) / gUiScale);
}
static void drawSpecText(TTF_Font* f, const std::string& s, int xPx, int baselinePx, SDL_Color c)
{
	if (!f || s.empty()) return;
	drawText(f, s, PX(xPx), PXTextTop(f, baselinePx), c);
}
static void drawSpecTextCentered(TTF_Font* f, const std::string& s, int cxPx, int baselinePx, SDL_Color c)
{
	if (!f || s.empty()) return;
	drawText(f, s, PX(cxPx) - textWidth(f, s) / 2, PXTextTop(f, baselinePx), c);
}
static void drawSpecTextRight(TTF_Font* f, const std::string& s, int rightPx, int baselinePx, SDL_Color c)
{
	if (!f || s.empty()) return;
	drawText(f, s, PX(rightPx) - textWidth(f, s), PXTextTop(f, baselinePx), c);
}
static int specTextWidthPx(TTF_Font* f, const std::string& s)
{
	return (int)lround((double)textWidth(f, s) * gUiScale);
}
static SDL_Rect specRect(int x, int y, int w, int h)
{
	return SDL_Rect{PX(x), PX(y), PXSpan(x, w), PXSpan(y, h)};
}
static void fillSpecRoundRect(int x, int y, int w, int h, int r, SDL_Color c)
{
	SDL_Rect R = specRect(x, y, w, h);
	fillRoundRect(R.x, R.y, R.w, R.h, std::max(1, PX(r)), c);
}
static void fillSpecRoundBorder(int x, int y, int w, int h, int r, SDL_Color border, SDL_Color fill, int borderPx = 1)
{
	SDL_Rect R = specRect(x, y, w, h);
	drawRoundBorderAA(R.x, R.y, R.w, R.h, std::max(1, PX(r)),
	                  std::max(1, (int)lround((double)borderPx / gUiScale)), border, fill);
}
static void fillSpecCircle(int cx, int cy, int r, SDL_Color c)
{
	fillCircle(PX(cx), PX(cy), std::max(1, PX(r)), c);
}
static void specHit(int x, int y, int w, int h, int action, int value = 0)
{
	SDL_Rect R = specRect(x, y, w, h);
	addHit(R.x, R.y, R.w, R.h, action, value);
}
static void drawSpecTextCenteredMid(TTF_Font* f, const std::string& s, int cxPx, int cyPx, SDL_Color c)
{
	if (!f || s.empty()) return;
	drawText(f, s, PX(cxPx) - textWidth(f, s) / 2, PX(cyPx) - textHeight(f) / 2, c);
}
static void drawSpecTextLeftMid(TTF_Font* f, const std::string& s, int leftPx, int cyPx, SDL_Color c)
{
	if (!f || s.empty()) return;
	drawText(f, s, PX(leftPx), PX(cyPx) - textHeight(f) / 2, c);
}
static void drawSpecTextRightMid(TTF_Font* f, const std::string& s, int rightPx, int cyPx, SDL_Color c)
{
	if (!f || s.empty()) return;
	drawText(f, s, PX(rightPx) - textWidth(f, s), PX(cyPx) - textHeight(f) / 2, c);
}
static void drawSpecIconCentered(BtIcon ic, int cxPx, int cyPx, int sizePx, SDL_Color c)
{
	int sz = std::max(4, PX(sizePx));
	drawIcon(ic, PX(cxPx) - sz / 2, PX(cyPx) - sz / 2, sz, c);
}
// Small control badge: #0F0F0F fill, 2 px #6B6B6B border, #D0D0D0 18 px text.
static int badgeWidthPx(const std::string& label)
{
	return std::max(28, specTextWidthPx(gFBadge, label) + 14);
}
static void drawBadgeAt(int centerXPx, int centerYPx, const std::string& label)
{
	if (!gFBadge || label.empty()) return;
	int wp = badgeWidthPx(label), hp = 28;
	int leftPx = (int)lround((double)centerXPx - wp * 0.5);
	int topPx = (int)lround((double)centerYPx - hp * 0.5);
	int rx = PX(leftPx), ry = PX(topPx);
	int rw = PXSpan(leftPx, wp), rh = PXSpan(topPx, hp);
	int rad = std::max(2, PX(8));
	drawRoundBorderAA(rx, ry, rw, rh, rad, std::max(1, (int)lround(2.0 / gUiScale)), C_P_BADGE_BORDER, C_BG);
	int tw = textWidth(gFBadge, label), th = textHeight(gFBadge);
	drawText(gFBadge, label, rx + (rw - tw) / 2, ry + (rh - th) / 2, C_P_BADGE_TEXT);
}
// Badge placement for legacy logical-coordinate pages (e.g. You); converts to the physical spec grid.
static void drawBadgeLogical(int centerXLogical, int centerYLogical, const std::string& label)
{
	drawBadgeAt((int)lround(centerXLogical * gUiScale), (int)lround(centerYLogical * gUiScale), label);
}
static std::string fitHead(TTF_Font* f, const std::string& s, int maxW);
static std::vector<std::string> wrapText(TTF_Font* f, const std::string& s, int maxW);
static void settingsSetMessage(const std::string& msg)
{
	gSettingsMsg = msg;
	gSettingsMsgUntil = btNowMs() + setui::kMessageMs;
	gBottomDirty = true;
}
static void drawSettingsFocusHalo(int x, int y, int w, int h, int r)
{
	SDL_Rect R = specRect(x - 4, y - 4, w + 8, h + 8);
	drawRoundRectAA(R.x, R.y, R.w, R.h, std::max(2, PX(r + 4)), C_P_TEXT);
}
static void drawSettingsCardSpec(int x, int y, int w, int h, int r, SDL_Color fill, bool focused)
{
	if (focused) drawSettingsFocusHalo(x, y, w, h, r);
	fillSpecRoundRect(x, y, w, h, r, fill);
}
static void drawSettingsToggleSpec(int x, int y, bool on, bool dim)
{
	SDL_Color track = dim ? C_P_NAV : (on ? C_P_YELLOW : C_SET_TOGGLE_OFF);
	fillSpecRoundRect(x, y, 76, 44, 22, track);
	int cx = on ? x + 76 - 22 : x + 22;
	SDL_Color knob = dim ? C_SET_DIM : (on ? C_P_DARK : C_P_BADGE_TEXT);
	fillSpecCircle(cx, y + 22, 17, knob);
}
static void drawSettingsToggleRowSpec(int x, int y, int w, int h, const std::string& title, const std::string& desc,
                                      bool on, bool focused, bool dim, int action, int value,
                                      int titleBase, int descBase)
{
	drawSettingsCardSpec(x, y, w, h, 20, C_P_PANEL, focused && !dim);
	int avail = std::max(80, w - 32 - 76 - 24 - 32);
	drawSpecText(gFPlayerValue, fitHead(gFPlayerValue, title, PX(avail)), x + 32, y + titleBase,
	             dim ? C_SET_DIM : C_P_TEXT);
	drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, desc, PX(avail)), x + 32, y + descBase,
	             dim ? C_SET_DIM : C_P_SECONDARY);
	drawSettingsToggleSpec(x + w - 32 - 76, y + (h - 44) / 2, on, dim);
	if (!dim && action != 0) specHit(x, y, w, h, action, value);
}
static void drawSettingsChevronRowSpec(int x, int y, int w, int h, const std::string& title, const std::string& desc,
                                       bool focused, int action, int value, int titleBase, int descBase)
{
	drawSettingsCardSpec(x, y, w, h, 20, C_P_PANEL, focused);
	int avail = w - 32 - 40 - 24;
	drawSpecText(gFPlayerValue, fitHead(gFPlayerValue, title, PX(avail)), x + 32, y + titleBase, C_P_TEXT);
	drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, desc, PX(avail)), x + 32, y + descBase, C_P_SECONDARY);
	drawSpecIconCentered(IC_CHEVRON, x + w - 42, y + h / 2, 32, C_P_SECONDARY);
	if (action != 0) specHit(x, y, w, h, action, value);
}
static void drawSettingsButtonSpec(int x, int y, int w, int h, const std::string& label, SDL_Color bg, SDL_Color fg,
                                   bool focused, const std::string& badge, int action, int value, TTF_Font* font = nullptr)
{
	if (!font) font = gFDetailsChannel;
	if (focused) drawSettingsFocusHalo(x, y, w, h, 20);
	fillSpecRoundRect(x, y, w, h, 20, bg);
	int cx = x + w / 2 - (badge.empty() ? 0 : 20);
	drawSpecTextCenteredMid(font, fitHead(font, label, PX(w - (badge.empty() ? 40 : 92))), cx, y + h / 2 + 1, fg);
	if (!badge.empty()) drawBadgeAt(x + w - 32, y + h / 2, badge);
	if (action != 0) specHit(x, y, w, h, action, value);
}
static void drawSettingsBackButton(bool focused, int action)
{
	if (focused) drawSettingsFocusHalo(32, 24, 88, 88, 20);
	fillSpecRoundRect(32, 24, 88, 88, 20, C_P_PANEL);
	drawSpecIconCentered(IC_BACK, 76, 68, 38, C_P_TEXT);
	drawBadgeAt(114, 104, "B");
	if (action != 0) specHit(32, 24, 88, 88, action);
}
static void drawSettingsMessagePill()
{
	long long now = btNowMs();
	if (gSettingsMsg.empty() || now >= gSettingsMsgUntil) return;
	fillSpecRoundRect(setui::kMessageX, setui::kMessageY, setui::kMessageW, setui::kMessageH, 32, C_D_PILL);
	drawSpecTextCenteredMid(gFPlayerBody, fitHead(gFPlayerBody, gSettingsMsg, PX(464)), 512, 580, C_P_TEXT);
}
static void drawBadgeDpadAt(int centerXPx, int centerYPx, bool left)
{
	int wp = 34, hp = 28;
	int leftPx = (int)lround((double)centerXPx - wp * 0.5);
	int topPx = (int)lround((double)centerYPx - hp * 0.5);
	int rx = PX(leftPx), ry = PX(topPx);
	int rw = PXSpan(leftPx, wp), rh = PXSpan(topPx, hp);
	drawRoundBorderAA(rx, ry, rw, rh, std::max(2, PX(8)), std::max(1, (int)lround(2.0 / gUiScale)), C_P_BADGE_BORDER, C_BG);
	drawSpecIconCentered(left ? IC_CHEVRON_LEFT : IC_CHEVRON, centerXPx, centerYPx, 22, C_P_BADGE_TEXT);
}

// Small animated loading spinner (8 fading accent dots) drawn with the existing AA circle primitive.
static void drawRefreshSpinner(int cx, int cy, int radius, int dotRadius, long long nowMs)
{
	int head = (int)((nowMs / 85) % 8);
	SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
	for (int i = 0; i < 8; i++)
	{
		float ang = (-90.0f + (float)i * 45.0f) * 0.01745329252f;
		int px = cx + (int)lroundf(cosf(ang) * (float)radius);
		int py = cy + (int)lroundf(sinf(ang) * (float)radius);
		int behind = (i - head + 8) % 8;
		Uint8 alpha = (Uint8)(50 + (7 - behind) * 28);
		SDL_Color c{C_ACCENT.r, C_ACCENT.g, C_ACCENT.b, alpha};
		fillCircle(px, py, behind == 0 ? dotRadius + 1 : dotRadius, c);
	}
	SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_NONE);
}
static void drawSpinnerLabelRow(int cy, const std::string& label, SDL_Color labelCol, long long nowMs)
{
	int spR = 6, dotR = 2, gap = 8;
	int spW = (spR + dotR) * 2;
	int labelW = textWidth(gFSmall, label);
	int labelH = textHeight(gFSmall);
	int totalW = spW + gap + labelW;
	int x0 = (UI_W - totalW) / 2;
	drawRefreshSpinner(x0 + spR + dotR, cy, spR, dotR, nowMs);
	drawText(gFSmall, label, x0 + spW + gap, cy - labelH / 2, labelCol);
}

static std::string fitTail(TTF_Font* f, const std::string& s, int maxW)
{
	if (textWidth(f, s) <= maxW) return s;
	std::string out = s;
	while (!out.empty() && textWidth(f, out) > maxW)
	{
		out.erase(0, 1);
		while (!out.empty() && ((unsigned char)out[0] & 0xC0) == 0x80) out.erase(0, 1);
	}
	return out;
}
static std::string fitHead(TTF_Font* f, const std::string& s, int maxW)
{
	if (textWidth(f, s) <= maxW) return s;
	std::string out = s;
	while (!out.empty() && textWidth(f, out + "...") > maxW)
	{
		out.pop_back();
		while (!out.empty() && ((unsigned char)out.back() & 0xC0) == 0x80) out.pop_back();
	}
	return out + "...";
}
static std::vector<std::string> wrapText(TTF_Font* f, const std::string& s, int maxW)
{
	std::vector<std::string> lines;
	std::string cur;
	for (size_t i = 0; i < s.size();)
	{
		size_t len = 1;
		unsigned char c = (unsigned char)s[i];
		if (c >= 0xF0) len = 4; else if (c >= 0xE0) len = 3; else if (c >= 0xC0) len = 2;
		if (i + len > s.size()) len = 1;
		std::string cp = s.substr(i, len);
		i += len;
		if (cp == "\n")
		{
			lines.push_back(cur);
			cur.clear();
			continue;
		}
		if (!cur.empty() && textWidth(f, cur + cp) > maxW)
		{
			size_t sp = cur.rfind(' ');
			if (sp != std::string::npos && sp > 0 && sp + 1 < cur.size())
			{
				lines.push_back(cur.substr(0, sp));
				cur = cur.substr(sp + 1) + cp;
			}
			else
			{
				lines.push_back(cur);
				cur = cp;
			}
		}
		else cur += cp;
	}
	if (!cur.empty()) lines.push_back(cur);
	if (lines.empty()) lines.push_back("");
	return lines;
}
static std::string fmtTime(double t)
{
	return playui::formatTime(t);
}
static void drawButton(int x, int y, int w, int h, const std::string& label, SDL_Color bg, SDL_Color fg,
                       SDL_Color border, TTF_Font* font, int action, int value = 0)
{
	int r = h <= 32 ? h / 2 : std::min(12, h / 2);
	fillRoundBorder(x, y, w, h, r, border, bg);
	std::string shown = fitHead(font, label, w - 10);
	int tw = textWidth(font, shown);
	int th = textHeight(font);
	drawText(font, shown, x + (w - tw) / 2, y + (h - th) / 2, fg);
	addHit(x, y, w, h, action, value);
}
static void drawRoundedTexture(SDL_Texture* tex, int x, int y, int w, int h, int r, SDL_Color bg)
{
	drawTextureRoundedAA(tex, x, y, w, h, r, bg);
}

// Keyboard layout matching BananaOS's on-screen keyboard: 4 rows x 10 keys in three layers, plus a wide function row.
// Layer 0: digits/lower-case, layer 1: symbols/upper-case, layer 2: extra symbols.
enum { KEY_CHAR = 0, KEY_SHIFT = 1, KEY_SPACE = 2, KEY_DEL = 3, KEY_SYMS = 4, KEY_DONE = 5 };
struct KbdFKey { const char* name; int c0, span, type; };
static const KbdFKey kKbdFKeys[5] = {
	{"Shift", 0, 2, KEY_SHIFT}, {"#+=", 2, 2, KEY_SYMS}, {"Space", 4, 3, KEY_SPACE},
	{"Del", 7, 1, KEY_DEL}, {"Done", 8, 2, KEY_DONE},
};
static const int KX = 17, KY = 96, KW = 57, KH = 56, KGX = 4, KGY = 6;
static int kbdFKeyAtCol(int col)
{
	for (int i = 0; i < 5; i++)
		if (col >= kKbdFKeys[i].c0 && col < kKbdFKeys[i].c0 + kKbdFKeys[i].span) return i;
	return 0;
}

// ---------- forward declarations ----------
static void triggerPlay();
static void backToIdle();
static void stopPlayback();
static void refreshStream(const std::string& why, bool markRetry = true);
static void startPlayback(const ResolvedMedia& m, double startPos);
static void activateKey(int idx);
static void pressButton(int b);
static double currentDuration();
static void userSeekAbsolute(double target);
static void userSeekRelative(double delta);
// Phase 5 browsing/actions
static void goHome();
static void selectHomeTopic(int idx, bool force, bool keepVisible = false);
static void openSearchInput();
static void openLibrary();
static void openDownloads();
static void selectLibraryTab(int tab);
static void drawDownloads();
static void drawDownloadDialog();
static std::string downloadErrorText(const std::string& err);
static void syncDownloadList();
static void downloadFromDetails();
static void activateDownloadItem();
static void playDownloadedItem(const DownloadEntry& e);
static void deleteDownloadAt(int idx);
static bool downloadKindIsMusic(const DownloadEntry& e);
static int downloadVisibleCountForTab(int tab);
static std::vector<DownloadEntry> downloadsForTab(int tab);
static void selectDownloadsTab(int tab);
static const char* libraryTabName(int tab);
static void submitSearch();
static void drawSearchKeyboard(const char* mainLabelOverride = nullptr);
static void moveSearchTypingFocus(searchui::NavDir dir);
static void strBackspace(std::string& s);
static void openDetails(const YtItem& it, AppState from);
static void openChannel(const std::string& channelId, AppState from, const std::string& fallbackTitle = "");
static bool currentChannelSubscribed();
static void openPlaylist(const std::string& browseId, const std::string& title);
static void clampListTop(int& top, int sel, int count, int visible);
static listscroll::Metrics rowListMetrics(int count, int visible, int listY);
static listscroll::Metrics relatedListMetrics(int count);
static void ensureListSelectionVisible(int& top, int sel, ListScrollState& sc, const listscroll::Metrics& m);
static void syncListScrollForDraw(int& top, int& sel, ListScrollState& sc, const listscroll::Metrics& m);
static void playVideoById(const std::string& videoId, AppState returnState, double startSec = 0);
static void fetchAccountTab(int tab, bool force);
static void fetchAccountTabMore(int tab);
static void fetchAccountChannels(bool force);
static void fetchAccountChannelsMore();
static void openSubChannels();
static void refreshLocalChannelsView();
static void refreshLocalSubsView();
static void loadChannelMore();
static void reloadPlaylist();
static void dispatchYtResult();
static void refreshBrowsePoll();
static std::string selectedBrowseVideoId();
static void syncTopArt(bool force);
static bool scrollListByPx(int deltaPx);
static void stopListFling();
static void updateListFling(long long now);
static void moveActiveSel(int dy);
static void activateActiveItem();
static void playVideoFromDetails();
static void channelReload();
static void cycleSpeed();
static void toggleAudioOnly();
static void playPageSet(int p);
static void loadHistory();
static void recordHistory(const std::string& videoId, const std::string& title, const std::string& channel, double duration);
static int parseDurationSec(const std::string& s);
static void loadLibrary();
static void saveLibrary();
static bool isLikedId(const std::string& id);
static bool isSavedId(const std::string& id);
static void toggleLikeCurrent();
static void toggleSaveCurrent();
static std::string displayTitleFor(const std::string& id, const std::string& original);
static std::string rydLineFor(const std::string& id);
static void settingsTabSet(int tab);
static void featureToggle(int idx);
static void accountPrimaryAction();
static void accountCancelIfPending();
static void onAuthChanged();
static void ensurePlayDetails(const std::string& videoId);
static void sbSaveSettings();
static void sbOpenSettings();
static void sbCloseSettings();
static void enterKidsMode();
static void exitKidsMode();
static bool kidsPinConfigured();
static bool kidsChannelAllowed(const std::string& channelId);
static bool kidsItemAllowed(const YtItem& it);
static bool kidsVideoPlayableId(const std::string& id);
static void kidsInvalidateHomeForSettings();
static void kidsHistoryStart(const std::string& videoId, const std::string& channelId, const std::string& category,
                             double duration);
static void kidsHistoryFinish(double position);
static void kidsHistoryClear();
static void kidsPollFeed();
static void kidsOpenCategoriesPage();
static void kidsResetCategoriesToDefaults();
static void kidsClearActivityAction();
static void homeChipEnsureVisible(int idx);
static void homeChipSnap();
static void pinOpen(int purpose);
static void pinClose();
static void pinDigitKey(int d);
static void pinBackspaceKey();
static void pinClearKey();
static void pinPressButton(int b);
static void drawPinModal();
static void enforceKidsModeState();
static int playPageCount();
static bool isBrowsingState(AppState s);
static bool isListState(AppState s);
static void detailsReload();
static void navBackOrHome();
static void navPush(AppState from);

static void openSubscriptions();
static void openYou();
static void openHistory();
static void openImport();
static void drawImport();
static void drawChannels();
static void reloadLocalHistoryView();
static void loadForYouHome(bool requestRefresh);
static std::vector<YtItem> localCombinedHistory(size_t maxItems);
static bool homeIsForYou();
static bool personalHomeAvailable();
static void syncLocalHomeTopics();
static void loadLocalHomeTab(int idx, bool requestRefresh);
static void showProfileHome();
static int recentHomeTabIndex();
static void reloadHomeFeed(bool keepVisible = false);
static const std::vector<YtItem>& homeItems();
static int homeTabCount();
static std::string homeTabName(int idx);
static void applyQualityChoice(int q);
static void setVideoFillMode(bool on);
static void openQualityMenu();
static void adjustVideoVolume(int delta);
static void drawTopBlank();
static void updateTopOverlayFromHints();
static int dockActiveForState();
static void enterShortsMode(const std::string& seedVideoId = std::string());
static void exitShortsMode();
static void shortsPollServices();
static void shortsHandleAction(int action, int value);
static void shortsPressButton(int b);
static void shortsTouchDown(int x, int y);
static void shortsTouchMove(int x, int y);
static void shortsTouchUp(int x, int y);
static void shortsNavigate(int dir);
static void switchDockPage(int dir);
static void shortsSetCommentsOpen(bool open);
static void shortsResolveCurrent(bool verifyStream = false);
static void drawShortsFrame();
static void drawShortsUI();
static void commentsPollNormal();
static void drawPlayCommentsPage();
static void drawMiniPlayer();

static void clearTopScreen();
static void renderVideo(bool force = false);
static const std::vector<YtItem>& activeLibrary();
static void drawLibrary();
static void drawPlaylist();
static void drawSubs();
static void drawYou();
static void drawHistory();

// ---------- shared chrome: top bar, top-screen instruction overlay, bottom dock ----------
static void drawHints(const std::vector<std::string>& lines)
{
	// Browsing and non-video pages show instructions in the top screen's footer; while a video is playing the
	// top stays clean and the hints live at the bottom of the bottom screen instead.
	if (gState == ST_PLAYING) { gBottomHints = lines; return; }
	gFrameHints = lines;
}
static int searchBoxWidthLogical()
{
	if (gKidsMode && !gPrefKidsSearch) return 0;
	const int padL = 14, padR = 16, gap = 6, iconSize = 16;
	return padL + iconSize + gap + textWidth(gFMed, "Search") + padR;
}
static int searchBoxXLogical()
{
	int w = searchBoxWidthLogical();
	return w > 0 ? 628 - w : 628;
}
static void drawSearchBox()
{
	int w = searchBoxWidthLogical();
	if (w <= 0) return;
	const int padL = 14, gap = 6, iconSize = 16, h = 28;
	const int x = 628 - w;
	const int ty = 6 + (h - textHeight(gFMed)) / 2;
	fillRoundRect(x, 6, w, h, 14, C_PANEL2);
	drawIcon(IC_SEARCH, x + padL, 12, iconSize, C_DIM);
	drawText(gFMed, "Search", x + padL + iconSize + gap, ty, C_DIM);
	addHit(x, 6, w, h, HA_HOME_SEARCH);
}
static void drawHistoryClearButton()
{
	const char* label = "Clear all history";
	const int w = 178, x = 628 - w;
	fillRoundRect(x, 6, w, 28, 14, C_PANEL2);
	int tw = textWidth(gFMed, label);
	int th = textHeight(gFMed);
	drawText(gFMed, label, x + (w - tw) / 2, 6 + (28 - th) / 2, C_RED);
	addHit(x, 6, w, 28, HA_HISTORY_CLEAR);
}
static void drawViewChannelsButton()
{
	const char* label = "View Channels";
	fillRoundRect(468, 6, 160, 28, 14, C_PANEL2);
	int tw = textWidth(gFMed, label), th = textHeight(gFMed);
	drawText(gFMed, label, 468 + (160 - tw) / 2, 6 + (28 - th) / 2, C_TEXT);
	addHit(468, 6, 160, 28, HA_SUBS_CHANNELS);
}
static void drawTopBar(const char* title, bool brand, bool historyClearButton = false, bool viewChannelsButton = false)
{
	int ty = (39 - textHeight(gFTitle)) / 2 - 1;
	if (brand)
	{
		drawLogoBadge(14, 6, 38, 27);
		drawText(gFTitle, (title && *title) ? title : "BananaTube", 59, ty, C_TEXT);
	}
	else
	{
		drawText(gFTitle, title, 14, ty, C_TEXT);
	}
	if (historyClearButton) drawHistoryClearButton();
	else if (viewChannelsButton) drawViewChannelsButton();
	else drawSearchBox();
}
static void drawPlainHeader(const std::string& title, const std::string& right = "")
{
	drawText(gFTitle, title, 14, (39 - textHeight(gFTitle)) / 2 - 1, C_TEXT);
	if (!right.empty()) drawTextRight(gFSmall, right, 626, 13, C_DIM);
}

// ======================= Kids mode / parental controls =======================
static bool kidsHexStr(const std::string& s, size_t n)
{
	if (s.size() != n) return false;
	for (unsigned char c : s)
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
	return true;
}
static bool kidsPinConfigured()
{
	return kidsHexStr(gPinSalt, 32) && kidsHexStr(gPinHash, 64);
}
static bool kidsCtEq(const std::string& a, const std::string& b)
{
	if (a.size() != b.size()) return false;
	unsigned char d = 0;
	for (size_t i = 0; i < a.size(); i++) d |= (unsigned char)(a[i] ^ b[i]);
	return d == 0;
}
static std::string kidsRandomHex(size_t nbytes)
{
	std::string bytes(nbytes, '\0');
	bool ok = false;
	if (FILE* f = fopen("/dev/urandom", "rb"))
	{
		ok = fread(&bytes[0], 1, nbytes, f) == nbytes;
		fclose(f);
	}
	if (!ok)
	{
		uint64_t x = (uint64_t)btNowMs() ^ ((uint64_t)getpid() << 21);
		for (size_t i = 0; i < nbytes; i++)
		{
			x ^= x << 13;
			x ^= x >> 7;
			x ^= x << 17;
			bytes[i] = (char)(x & 0xff);
		}
	}
	static const char* hx = "0123456789abcdef";
	std::string out;
	out.reserve(nbytes * 2);
	for (unsigned char c : bytes)
	{
		out += hx[c >> 4];
		out += hx[c & 15];
	}
	return out;
}
static std::string kidsPinDigest(const std::string& salt, const std::string& pin)
{
	std::string h = btSha256Hex("bananatube-kids-pin-v1|" + salt + "|" + pin);
	for (int i = 0; i < 4095; i++) h = btSha256Hex(h + "|" + salt);
	return h;
}
static const KidsCategoryDef* kidsCategoryCatalog(int level, int* countOut = nullptr)
{
	level = std::max(0, std::min(2, level));
	if (level == 1)
	{
		if (countOut) *countOut = KIDS_YOUNGER_CATEGORY_COUNT;
		return kKidsYoungerCategories;
	}
	if (level == 2)
	{
		if (countOut) *countOut = KIDS_OLDER_CATEGORY_COUNT;
		return kKidsOlderCategories;
	}
	if (countOut) *countOut = KIDS_PRESCHOOL_CATEGORY_COUNT;
	return kKidsPreschoolCategories;
}
static std::vector<std::string> kidsDefaultCategoryIds(int level)
{
	std::vector<std::string> out;
	int n = 0;
	const KidsCategoryDef* cats = kidsCategoryCatalog(level, &n);
	for (int i = 0; i < n; i++)
		if (cats[i].defaultOn) out.push_back(cats[i].id);
	return out;
}
static std::vector<std::string> kidsDefaultCategoryOrderIds(int level)
{
	std::vector<std::string> out;
	int n = 0;
	const KidsCategoryDef* cats = kidsCategoryCatalog(level, &n);
	for (int i = 0; i < n; i++) out.push_back(cats[i].id);
	return out;
}
static const KidsCategoryDef* kidsCategoryById(int level, const std::string& id)
{
	int n = 0;
	const KidsCategoryDef* cats = kidsCategoryCatalog(level, &n);
	for (int i = 0; i < n; i++)
		if (id == cats[i].id) return &cats[i];
	return nullptr;
}
static std::vector<std::string> kidsSplitCsvIds(const std::string& v)
{
	std::vector<std::string> out;
	size_t pos = 0;
	while (pos <= v.size())
	{
		size_t comma = v.find(',', pos);
		std::string id = v.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
		btTrim(id);
		if (!id.empty()) out.push_back(id);
		if (comma == std::string::npos) break;
		pos = comma + 1;
	}
	return out;
}
static void kidsEnsureCategorySelection(int level)
{
	level = std::max(0, std::min(2, level));
	std::vector<std::string> out;
	for (const auto& id : gPrefKidsCats[level])
	{
		if (!kidsCategoryById(level, id)) continue;
		if (std::find(out.begin(), out.end(), id) != out.end()) continue;
		out.push_back(id);
	}
	// Defaults are seeded before settings.conf is read; an explicitly saved empty list means all
	// categories are hidden on Kids Home and must stay empty.
	gPrefKidsCats[level] = std::move(out);
}
static void kidsEnsureCategoryOrder(int level)
{
	level = std::max(0, std::min(2, level));
	std::vector<std::string> out;
	for (const auto& id : gPrefKidsCatOrder[level])
	{
		if (!kidsCategoryById(level, id)) continue;
		if (std::find(out.begin(), out.end(), id) != out.end()) continue;
		out.push_back(id);
	}
	for (const auto& id : gPrefKidsCats[level])
		if (kidsCategoryById(level, id) && std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
	for (const auto& id : kidsDefaultCategoryOrderIds(level))
		if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
	gPrefKidsCatOrder[level] = std::move(out);
}
static void kidsSyncSelectedOrder(int level)
{
	level = std::max(0, std::min(2, level));
	kidsEnsureCategorySelection(level);
	kidsEnsureCategoryOrder(level);
	std::vector<std::string> enabled = gPrefKidsCats[level];
	std::vector<std::string> out;
	for (const auto& id : gPrefKidsCatOrder[level])
		if (std::find(enabled.begin(), enabled.end(), id) != enabled.end()) out.push_back(id);
	gPrefKidsCats[level] = std::move(out);
}
static int kidsSelectedCategoryCount(int level)
{
	level = std::max(0, std::min(2, level));
	return (int)gPrefKidsCats[level].size();
}
static std::vector<const KidsCategoryDef*> kidsSelectedCategories(int level)
{
	level = std::max(0, std::min(2, level));
	kidsEnsureCategorySelection(level);
	std::vector<const KidsCategoryDef*> out;
	out.reserve(gPrefKidsCats[level].size());
	for (const auto& id : gPrefKidsCats[level])
		if (const KidsCategoryDef* c = kidsCategoryById(level, id)) out.push_back(c);
	return out;
}
static bool kidsChannelAllowedForLevel(const std::string& channelId, int level)
{
	if (channelId.empty()) return false;
	const char* const* list = kKidsPreschoolChannels;
	size_t n = sizeof(kKidsPreschoolChannels) / sizeof(kKidsPreschoolChannels[0]);
	if (level == 1) { list = kKidsYoungerChannels; n = sizeof(kKidsYoungerChannels) / sizeof(kKidsYoungerChannels[0]); }
	else if (level == 2) { list = kKidsOlderChannels; n = sizeof(kKidsOlderChannels) / sizeof(kKidsOlderChannels[0]); }
	for (size_t i = 0; i < n; i++)
		if (channelId == list[i]) return true;
	size_t sn = sizeof(kKidsSharedChannels) / sizeof(kKidsSharedChannels[0]);
	for (size_t i = 0; i < sn; i++)
		if (channelId == kKidsSharedChannels[i]) return true;
	return false;
}
static bool kidsChannelAllowed(const std::string& channelId)
{
	return kidsChannelAllowedForLevel(channelId, gPrefKidsLevel);
}
static std::vector<std::string> kidsAllowedChannelsForLevel(int level)
{
	std::vector<std::string> out;
	std::unordered_set<std::string> seen;
	auto add = [&](const char* id) {
		if (id && *id && seen.insert(id).second) out.emplace_back(id);
	};
	for (size_t i = 0; i < sizeof(kKidsSharedChannels) / sizeof(kKidsSharedChannels[0]); i++) add(kKidsSharedChannels[i]);
	const char* const* list = kKidsPreschoolChannels;
	size_t n = sizeof(kKidsPreschoolChannels) / sizeof(kKidsPreschoolChannels[0]);
	if (level == 1) { list = kKidsYoungerChannels; n = sizeof(kKidsYoungerChannels) / sizeof(kKidsYoungerChannels[0]); }
	else if (level == 2) { list = kKidsOlderChannels; n = sizeof(kKidsOlderChannels) / sizeof(kKidsOlderChannels[0]); }
	for (size_t i = 0; i < n; i++) add(list[i]);
	return out;
}
static void kidsValidateCatalog()
{
	for (int lvl = 0; lvl < 3; lvl++)
	{
		int n = 0;
		const KidsCategoryDef* cats = kidsCategoryCatalog(lvl, &n);
		for (int i = 0; i < n; i++)
		{
			if (cats[i].buckets.empty())
			{
				btLog("kids: catalog category %s (level %d) has no buckets", cats[i].id, lvl);
				continue;
			}
			for (const auto& b : cats[i].buckets)
			{
				if (b.channels.empty() && b.queries.empty())
					btLog("kids: catalog bucket %s/%s is empty", cats[i].id, b.label);
				for (const char* ch : b.channels)
					if (!kidsChannelAllowedForLevel(ch ? ch : "", lvl))
						btLog("kids: catalog channel %s not allowed at level %d (%s)", ch ? ch : "?", lvl, cats[i].id);
			}
		}
	}
}
static bool kidsTitleLooksShort(const std::string& title)
{
	std::string lower;
	lower.reserve(title.size());
	for (unsigned char c : title)
		lower += (char)((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
	return lower.find("#short") != std::string::npos;
}
static bool homeTitleLooksShort(const std::string& title)
{
	std::string lower;
	lower.reserve(title.size());
	for (unsigned char c : title)
		lower += (char)((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
	size_t pos = 0;
	while ((pos = lower.find("#short", pos)) != std::string::npos)
	{
		size_t end = pos + 6;
		if (end < lower.size() && lower[end] == 's') end++;
		if (end >= lower.size() ||
		    !((lower[end] >= 'a' && lower[end] <= 'z') || (lower[end] >= '0' && lower[end] <= '9')))
			return true;
		pos += 6;
	}
	return false;
}
static bool homeItemLooksShort(const YtItem& it)
{
	if (it.isChannel || it.isPlaylist) return false;
	return it.isShort || homeTitleLooksShort(it.title);
}
static void filterHomeShortItems(std::vector<YtItem>& items)
{
	items.erase(std::remove_if(items.begin(), items.end(), [](const YtItem& it) { return homeItemLooksShort(it); }),
	            items.end());
}
static void filterHomeShorts(YtPage& p)
{
	filterHomeShortItems(p.items);
	for (auto& sec : p.sections) filterHomeShortItems(sec.items);
	p.sections.erase(std::remove_if(p.sections.begin(), p.sections.end(),
	                                [](const YtSection& s) { return s.items.empty(); }),
	                 p.sections.end());
}

static std::string blockedNameKey(const std::string& s)
{
	std::string o;
	o.reserve(s.size());
	bool lastSpace = false;
	for (unsigned char c : s)
	{
		if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
		{
			if (!o.empty() && !lastSpace) o += ' ';
			lastSpace = true;
		}
		else
		{
			o += (char)c;
			lastSpace = false;
		}
	}
	while (!o.empty() && o.back() == ' ') o.pop_back();
	return o;
}
static void syncBlockedChannels()
{
	gBlockedChannels = gProfile.blockedChannels();
	gBlockedChannelIds.clear();
	gBlockedChannelNames.clear();
	for (const auto& b : gBlockedChannels)
	{
		if (!b.channelId.empty()) gBlockedChannelIds.insert(b.channelId);
		std::string k = blockedNameKey(b.title);
		if (!k.empty()) gBlockedChannelNames.insert(k);
	}
	gBlockedTopics = gProfile.blockedTopics();
	gBlockedTopicTokens.clear();
	for (const auto& t : gBlockedTopics)
	{
		auto toks = blockedtopics::tokens(t.keyword);
		if (!toks.empty()) gBlockedTopicTokens.push_back(std::move(toks));
	}
}
static bool hasBlockFilters()
{
	return !gBlockedChannelIds.empty() || !gBlockedChannelNames.empty() || !gBlockedTopicTokens.empty();
}
static std::string blockedTopicMatchForText(const std::string& text)
{
	if (gBlockedTopicTokens.empty() || text.empty()) return "";
	auto toks = blockedtopics::tokens(text);
	if (toks.empty()) return "";
	for (size_t i = 0; i < gBlockedTopicTokens.size(); i++)
		if (blockedtopics::matchesTokens(toks, gBlockedTopicTokens[i]))
			return i < gBlockedTopics.size() ? gBlockedTopics[i].keyword : std::string("blocked topic");
	return "";
}
static bool textMatchesBlockedTopic(const std::string& text)
{
	return !blockedTopicMatchForText(text).empty();
}
static bool channelIsBlocked(const std::string& channelId)
{
	return !channelId.empty() && gBlockedChannelIds.find(channelId) != gBlockedChannelIds.end();
}
static bool itemIsBlockedChannel(const YtItem& it)
{
	if (channelIsBlocked(it.channelId)) return true;
	if (!it.channelId.empty()) return false;
	std::string k = blockedNameKey(it.channel.empty() ? it.title : it.channel);
	return !k.empty() && gBlockedChannelNames.find(k) != gBlockedChannelNames.end();
}
static bool itemHasBlockedTopic(const YtItem& it)
{
	if (gBlockedTopicTokens.empty()) return false;
	return textMatchesBlockedTopic(it.title) || textMatchesBlockedTopic(it.channel) ||
	       textMatchesBlockedTopic(it.snippet) || textMatchesBlockedTopic(it.description);
}
static bool shortItemIsBlocked(const ShortFeedItem& it)
{
	if (!it.channel.empty() && gBlockedChannelNames.find(blockedNameKey(it.channel)) != gBlockedChannelNames.end())
		return true;
	return textMatchesBlockedTopic(it.title) || textMatchesBlockedTopic(it.channel);
}
static void filterBlockedItems(std::vector<YtItem>& items)
{
	if (!hasBlockFilters() || items.empty()) return;
	if (!gBlockedChannelIds.empty() || !gBlockedChannelNames.empty())
	{
		size_t before = items.size();
		items.erase(std::remove_if(items.begin(), items.end(), [](const YtItem& it) { return itemIsBlockedChannel(it); }),
		            items.end());
		if (items.size() != before && getenv("BT_DEBUG"))
			btLog("ui: blocked channels removed %zu items", before - items.size());
	}
	if (!gBlockedTopicTokens.empty() && !items.empty())
	{
		size_t before = items.size();
		items.erase(std::remove_if(items.begin(), items.end(), [](const YtItem& it) { return itemHasBlockedTopic(it); }),
		            items.end());
		if (items.size() != before && getenv("BT_DEBUG"))
			btLog("ui: blocked topics removed %zu items", before - items.size());
	}
}
static void rebuildLibraryViewsForBlocked()
{
	gLikedView = gLiked;
	gSavedView = gSaved;
	if (hasBlockFilters())
	{
		filterBlockedItems(gLikedView);
		filterBlockedItems(gSavedView);
	}
}
static void filterBlockedPage(YtPage& p)
{
	filterBlockedItems(p.items);
	for (auto& sec : p.sections) filterBlockedItems(sec.items);
	p.sections.erase(std::remove_if(p.sections.begin(), p.sections.end(),
	                                [](const YtSection& s) { return s.items.empty(); }),
	                 p.sections.end());
}
static void filterVisibleListsForBlocked()
{
	filterBlockedPage(gHomePage);
	for (auto& t : gLocalHomeTopics)
	{
		if (textMatchesBlockedTopic(t.name) || textMatchesBlockedTopic(t.id)) t.items.clear();
		else filterBlockedItems(t.items);
	}
	filterBlockedItems(gSearchPage.items);
	filterBlockedItems(gSubs.page.items);
	filterBlockedItems(gChannels.page.items);
	filterBlockedItems(gHist.page.items);
	filterBlockedItems(gPlaylistItems.page.items);
	filterBlockedItems(gPlaylists.page.items);
	filterBlockedItems(gDetails.related);
	filterBlockedItems(gPlayDetails.related);
	filterBlockedItems(gChannel.items);
	if (!gBlockedChannelNames.empty() || !gBlockedTopicTokens.empty())
		gShortItems.erase(std::remove_if(gShortItems.begin(), gShortItems.end(),
		                                 [](const ShortFeedItem& it) { return shortItemIsBlocked(it); }),
		                  gShortItems.end());
	rebuildLibraryViewsForBlocked();
	auto clampSel = [](int& sel, size_t n) {
		if (n == 0) sel = 0;
		else if (sel >= (int)n) sel = (int)n - 1;
	};
	int hn = (int)homeItems().size();
	if (gHomeSel >= hn) gHomeSel = hn > 0 ? hn - 1 : 0;
	clampSel(gSearchSel, gSearchPage.items.size());
	clampSel(gSubsSel, gSubs.page.items.size());
	clampSel(gChannelsSel, gChannels.page.items.size());
	clampSel(gHistSel, gHist.page.items.size());
	clampSel(gPlaylistSel, gPlaylistItems.page.items.size());
	clampSel(gChannelSel, gChannel.items.size());
	clampSel(gPlayRelSel, gPlayDetails.related.size());
	clampSel(gLibSel, (gLibTab == 1 ? gSavedView : gLikedView).size());
}
static bool kidsItemAllowed(const YtItem& it)
{
	if (it.isChannel || it.isPlaylist || it.isShort) return false;
	if (!btValidVideoId(it.videoId)) return false;
	if (it.duration.empty()) return false; // skip live/upcoming/unknown-duration entries
	if (!kidsChannelAllowed(it.channelId)) return false;
	if (kidsTitleLooksShort(it.title)) return false;
	return true;
}
static std::vector<YtItem> kidsFilterItems(const std::vector<YtItem>& in)
{
	std::vector<YtItem> out;
	out.reserve(in.size());
	for (const auto& it : in)
		if (kidsItemAllowed(it)) out.push_back(it);
	return out;
}
static YtPage kidsFilterPage(const YtPage& in)
{
	YtPage out;
	out.items = kidsFilterItems(in.items);
	out.continuation = in.continuation;
	return out;
}
static bool kidsVideoPlayableId(const std::string& id)
{
	if (!btValidVideoId(id)) return false;
	for (const auto& it : gHomePage.items)
		if (it.videoId == id && kidsItemAllowed(it)) return true;
	for (const auto& it : gSearchPage.items)
		if (it.videoId == id && kidsItemAllowed(it)) return true;
	if (gDetailItem.videoId == id && kidsItemAllowed(gDetailItem)) return true;
	return false;
}
static std::string kidsLower(const std::string& s)
{
	std::string o;
	o.reserve(s.size());
	for (unsigned char c : s)
		o += (char)((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
	return o;
}
static std::vector<std::string> kidsTokens(const std::string& lower)
{
	std::vector<std::string> out;
	std::string cur;
	for (unsigned char c : lower)
	{
		bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
		if (alnum) cur += (char)c;
		else if (!cur.empty()) { out.push_back(cur); cur.clear(); }
	}
	if (!cur.empty()) out.push_back(cur);
	return out;
}
static bool kidsQueryHasToken(const std::string& lower, const char* stem)
{
	size_t sl = strlen(stem);
	for (const auto& tok : kidsTokens(lower))
	{
		if (tok == stem) return true;
		if (sl >= 4 && tok.size() > sl && tok.compare(0, sl, stem) == 0) return true;
	}
	return false;
}
struct KidsSearchTerm { const char* stem; const char* query; };
static const KidsSearchTerm kKidsSearchPreschool[] = {
	{"song", "nursery rhymes kids songs"}, {"music", "nursery rhymes kids songs"}, {"rhyme", "nursery rhymes kids songs"},
	{"nursery", "nursery rhymes kids songs"}, {"abc", "abc song cocomelon"}, {"alphabet", "abc song cocomelon"},
	{"letter", "abc song cocomelon"}, {"phonic", "ms rachel toddler learning"}, {"number", "numbers song cocomelon"},
	{"count", "numbers song cocomelon"}, {"math", "numbers song cocomelon"}, {"learn", "ms rachel toddler learning"},
	{"toddler", "ms rachel toddler learning"}, {"preschool", "ms rachel toddler learning"}, {"shape", "ms rachel toddler learning"},
	{"color", "ms rachel toddler learning"}, {"colour", "ms rachel toddler learning"}, {"animal", "animal songs for kids"},
	{"zoo", "animal songs for kids"}, {"farm", "animal songs for kids"}, {"pet", "animal songs for kids"},
	{"dino", "dinosaur songs for kids"}, {"story", "sesame street elmo"}, {"stories", "sesame street elmo"},
	{"book", "sesame street elmo"}, {"bedtime", "sesame street elmo"}, {"space", "space for kids"},
	{"planet", "space for kids"}, {"rocket", "space for kids"}, {"moon", "space for kids"},
	{"weather", "weather for kids"}, {"rain", "weather for kids"}, {"snow", "weather for kids"},
	{"volcano", "volcano for kids"}, {"shark", "sharks for kids"},
	{"cartoon", "cartoons for kids"}, {"anime", "pokemon kids tv"}, {"pokemon", "pokemon kids tv"},
	{"pikachu", "pokemon kids tv"}, {"game", "blippi games"}, {"games", "blippi games"},
	{"gaming", "blippi games"}, {"play", "blippi games"},
	{"disney", "disney kids"}, {"princess", "disney kids"}, {"frozen", "disney kids"}, {"elsa", "disney kids"},
	{"moana", "disney kids"}, {"encanto", "disney kids"},
	{"car", "blippi educational videos for kids"}, {"cars", "blippi educational videos for kids"},
	{"truck", "blippi educational videos for kids"}, {"trucks", "blippi educational videos for kids"},
	{"train", "blippi educational videos for kids"}, {"trains", "blippi educational videos for kids"},
	{"vehicle", "blippi educational videos for kids"}, {"plane", "blippi educational videos for kids"},
	{"toy", "blippi educational videos for kids"}, {"toys", "blippi educational videos for kids"},
	{"fish", "animal songs for kids"}, {"ocean", "animal songs for kids"}, {"sea", "animal songs for kids"},
	{"dog", "animal songs for kids"}, {"dogs", "animal songs for kids"}, {"cat", "animal songs for kids"},
	{"cats", "animal songs for kids"}, {"puppy", "animal songs for kids"}, {"bird", "animal songs for kids"},
	{"birds", "animal songs for kids"}, {"insect", "animal songs for kids"}, {"bug", "animal songs for kids"},
	{"bugs", "animal songs for kids"}, {"baby", "nursery rhymes kids songs"}, {"babies", "nursery rhymes kids songs"},
};
static const KidsSearchTerm kKidsSearchYounger[] = {
	{"science", "science experiments for kids"}, {"experiment", "science experiments for kids"}, {"volcano", "volcano for kids"},
	{"weather", "weather for kids"}, {"robot", "robots for kids"}, {"shark", "sharks for kids"},
	{"yoga", "yoga for kids"}, {"exercise", "yoga for kids"}, {"animal", "nat geo kids animals"},
	{"nature", "nat geo kids animals"}, {"wild", "wild kratts"}, {"zoo", "nat geo kids animals"},
	{"dino", "dinosaur facts for kids"}, {"space", "nasa space place"}, {"planet", "nasa space place"},
	{"solar", "nasa space place"}, {"star", "nasa space place"}, {"moon", "nasa space place"},
	{"rocket", "nasa space place"}, {"astronaut", "nasa space place"}, {"nasa", "nasa space place"},
	{"number", "numberblocks full episodes"}, {"count", "numberblocks full episodes"}, {"math", "numberblocks full episodes"},
	{"add", "numberblocks full episodes"}, {"subtract", "numberblocks full episodes"}, {"letter", "alphablocks full episodes"},
	{"phonic", "alphablocks full episodes"}, {"alphabet", "alphablocks full episodes"}, {"abc", "alphablocks full episodes"},
	{"reading", "alphablocks full episodes"}, {"spell", "alphablocks full episodes"}, {"word", "alphablocks full episodes"},
	{"draw", "how to draw for kids"}, {"art", "how to draw for kids"}, {"craft", "how to draw for kids"},
	{"paint", "how to draw for kids"}, {"color", "how to draw for kids"}, {"story", "storybots full episodes"},
	{"stories", "storybots full episodes"}, {"book", "storybots full episodes"}, {"blippi", "blippi educational videos for kids"},
	{"vehicle", "blippi educational videos for kids"}, {"truck", "blippi educational videos for kids"},
	{"train", "blippi educational videos for kids"}, {"fun", "blippi educational videos for kids"},
	{"car", "blippi educational videos for kids"}, {"plane", "blippi educational videos for kids"},
	{"toy", "blippi educational videos for kids"}, {"toys", "blippi educational videos for kids"},
	{"cartoon", "cartoons for kids"}, {"cartoons", "cartoons for kids"},
	{"anime", "pokemon kids tv"}, {"pokemon", "pokemon kids tv"}, {"pikachu", "pokemon kids tv"},
	{"beyblade", "beyblade burst"}, {"game", "minecraft for kids"}, {"games", "minecraft for kids"},
	{"gaming", "minecraft for kids"}, {"gamer", "minecraft for kids"}, {"minecraft", "minecraft for kids"},
	{"roblox", "minecraft for kids"}, {"mario", "minecraft for kids"}, {"sonic", "minecraft for kids"},
	{"disney", "disney kids"}, {"princess", "disney kids"}, {"frozen", "disney kids"}, {"elsa", "disney kids"},
	{"moana", "disney kids"}, {"encanto", "disney kids"}, {"superhero", "spider man for kids"},
	{"spider", "spider man for kids"}, {"spiderman", "spider man for kids"},
	{"fish", "nat geo kids animals"}, {"ocean", "nat geo kids animals"}, {"sea", "nat geo kids animals"},
	{"bird", "nat geo kids animals"}, {"insect", "nat geo kids animals"}, {"bug", "nat geo kids animals"},
	{"dog", "nat geo kids animals"}, {"cat", "nat geo kids animals"}, {"puppy", "nat geo kids animals"},
	{"pet", "nat geo kids animals"}, {"body", "operation ouch"}, {"bone", "operation ouch"},
	{"blood", "operation ouch"}, {"heart", "operation ouch"}, {"brain", "operation ouch"},
	{"doctor", "operation ouch"}, {"history", "horrible histories full episodes"},
};
static const KidsSearchTerm kKidsSearchOlder[] = {
	{"science", "science experiments for kids"}, {"experiment", "science experiments for kids"}, {"volcano", "volcano for kids"},
	{"weather", "weather for kids"}, {"space", "nasa space place"}, {"planet", "nasa space place"},
	{"solar", "nasa space place"}, {"star", "nasa space place"}, {"moon", "nasa space place"},
	{"rocket", "nasa space place"}, {"astronaut", "nasa space place"}, {"nasa", "nasa space place"},
	{"animal", "nat geo kids animals"}, {"nature", "nat geo kids animals"}, {"wild", "nat geo kids animals"},
	{"zoo", "nat geo kids animals"}, {"ocean", "nat geo kids animals"}, {"shark", "sharks for kids"},
	{"dino", "nat geo kids dinosaurs"}, {"history", "horrible histories full episodes"}, {"ancient", "horrible histories full episodes"},
	{"roman", "horrible histories full episodes"}, {"egypt", "horrible histories full episodes"}, {"king", "horrible histories full episodes"},
	{"queen", "horrible histories full episodes"}, {"engineer", "crash course kids engineering"}, {"robot", "crash course kids engineering"},
	{"build", "crash course kids engineering"}, {"invent", "crash course kids engineering"}, {"machine", "crash course kids engineering"},
	{"math", "math antics"}, {"fraction", "mathantics fractions"}, {"algebra", "math antics"},
	{"number", "math antics"}, {"geometry", "math antics"}, {"multiply", "math antics"},
	{"divide", "math antics"}, {"body", "operation ouch"}, {"human", "operation ouch"},
	{"bone", "operation ouch"}, {"blood", "operation ouch"}, {"doctor", "operation ouch"},
	{"heart", "operation ouch"}, {"brain", "operation ouch"}, {"draw", "how to draw for kids"},
	{"art", "how to draw for kids"}, {"craft", "how to draw for kids"}, {"paint", "how to draw for kids"},
	{"cartoon", "cartoons for kids"}, {"cartoons", "gumball"}, {"gumball", "gumball"},
	{"anime", "pokemon tv"}, {"pokemon", "pokemon tv"}, {"pikachu", "pokemon tv"},
	{"beyblade", "beyblade burst"}, {"yugioh", "yu gi oh official"},
	{"game", "minecraft for kids"}, {"games", "minecraft for kids"}, {"gaming", "minecraft for kids"},
	{"gamer", "minecraft for kids"}, {"minecraft", "minecraft for kids"}, {"roblox", "minecraft for kids"},
	{"mario", "minecraft for kids"}, {"sonic", "minecraft for kids"}, {"preston", "minecraft for kids"},
	{"disney", "disney kids"}, {"princess", "disney kids"}, {"frozen", "disney kids"}, {"elsa", "disney kids"},
	{"moana", "disney kids"}, {"encanto", "disney kids"}, {"superhero", "spider man for kids"},
	{"spider", "spider man for kids"}, {"spiderman", "spider man for kids"},
	{"fish", "nat geo kids animals"}, {"dog", "nat geo kids animals"}, {"cat", "nat geo kids animals"},
	{"puppy", "nat geo kids animals"}, {"bird", "nat geo kids animals"}, {"insect", "nat geo kids animals"},
	{"bug", "nat geo kids animals"}, {"coding", "crash course kids engineering"},
	{"computer", "crash course kids engineering"}, {"technology", "crash course kids engineering"},
	{"programming", "crash course kids engineering"}, {"video", "crash course kids engineering"},
};
static bool kidsQueryIsShowName(const std::string& lower)
{
	static const char* const names[] = {
		"blippi", "cocomelon", "bluey", "peppa", "sesame", "elmo", "ms rachel", "rachel", "super simple",
		"pinkfong", "baby shark", "little baby bum", "little angel", "numberblocks", "alphablocks", "storybots",
		"netflix jr", "wild kratts", "kratts", "nat geo", "scishow", "science max", "operation ouch",
		"horrible histories", "bbc earth", "mark rober", "crash course", "math antics", "mathantics", "ted ed",
		"ted-ed", "art for kids hub", "cosmic kids", "cbeebies", "hey duggee", "dinolings",
		"paw patrol", "octonauts", "masha", "curious george", "bubble guppies", "dora", "pocoyo", "oddbods",
		"hello kitty", "barbie", "gumball", "yu-gi-oh", "yugioh",
	};
	for (const char* n : names)
		if (lower.find(n) != std::string::npos) return true;
	return false;
}
static std::string kidsSearchPrimaryQuery(const std::string& raw)
{
	std::string lower = kidsLower(raw);
	if (kidsQueryIsShowName(lower)) return raw;
	const KidsSearchTerm* list = kKidsSearchPreschool;
	size_t n = sizeof(kKidsSearchPreschool) / sizeof(kKidsSearchPreschool[0]);
	if (gPrefKidsLevel == 1) { list = kKidsSearchYounger; n = sizeof(kKidsSearchYounger) / sizeof(kKidsSearchYounger[0]); }
	else if (gPrefKidsLevel == 2) { list = kKidsSearchOlder; n = sizeof(kKidsSearchOlder) / sizeof(kKidsSearchOlder[0]); }
	for (size_t i = 0; i < n; i++)
		if (kidsQueryHasToken(lower, list[i].stem)) return list[i].query;
	return raw + " kids";
}
static std::string kidsSearchDefaultQuery()
{
	if (gPrefKidsLevel == 1) return "blippi educational videos for kids";
	if (gPrefKidsLevel == 2) return "horrible histories full episodes";
	return "nursery rhymes kids songs";
}
static std::string kidsSearchNextQuery(const std::string& raw, const std::string& current, int& attempt)
{
	// Try up to three fallback queries before giving up: raw + kids, raw + for kids, then a
	// trusted level-appropriate list so a search never dead-ends on an empty page.
	while (attempt < 3)
	{
		std::string q;
		if (attempt == 0) q = raw + " kids";
		else if (attempt == 1) q = raw + " for kids";
		else q = kidsSearchDefaultQuery();
		attempt++;
		if (q != current) return q;
	}
	return "";
}
static bool kidsPinLockActive()
{
	return gPinLockUntil > 0 && btNowMs() < gPinLockUntil;
}
static void pinClose()
{
	gPinPurpose = PIN_NONE;
	gPinStage = PIN_VERIFY;
	gPinEntry.clear();
	gPinFirst.clear();
	gPinError.clear();
	gPinSel = 4;
	gPinCountdownTickMs = 0;
	gPinFocusVisible = false;
	gBottomDirty = true;
}
static void pinOpen(int purpose)
{
	if (gPinPurpose != PIN_NONE) return;
	if (!kidsPinConfigured() && (purpose == PIN_OPEN_SETTINGS || purpose == PIN_EXIT_KIDS || purpose == PIN_REMOVE_PIN))
		return;
	gPinPurpose = purpose;
	gPinStage = PIN_VERIFY;
	if (!kidsPinConfigured() && (purpose == PIN_CHANGE_PIN || purpose == PIN_ENABLE_KIDS)) gPinStage = PIN_CREATE;
	gPinEntry.clear();
	gPinFirst.clear();
	gPinError.clear();
	gPinSel = 4;
	gPinFocusVisible = false;
	gPinCountdownTickMs = 0;
	gBottomDirty = true;
	btLog("kids: pin prompt open purpose=%d stage=%d", gPinPurpose, gPinStage);
}
static void kidsOpenSettingsUnlocked()
{
	gKidsUnlocked = true;
	sbOpenSettings();
	if (gState == ST_SB_SETTINGS)
	{
		settingsTabSet(4);
		// settingsTabSet returns early when already on Kids (e.g. open from Kids mode prompt).
		if (gSettingsTab != 4) settingsTabSet(4);
	}
	btLog("kids: parent settings opened");
}
static void pinTrySubmit()
{
	if (gPinEntry.size() != 4) return;
	std::string entry = gPinEntry;
	for (char c : entry) if (c < '0' || c > '9') return;
	if (gPinStage == PIN_VERIFY)
	{
		if (!kidsPinConfigured())
		{
			gPinEntry.clear();
			gPinError = "PIN is not configured.";
			gBottomDirty = true;
			return;
		}
		std::string got = kidsPinDigest(gPinSalt, entry);
		if (!kidsCtEq(got, gPinHash))
		{
			gPinEntry.clear();
			gPinFails++;
			btLog("kids: pin verification failed");
			if (gPinFails >= setui::kPinMaxFails)
			{
				gPinLockUntil = btNowMs() + setui::kPinLockMs;
				gPinCountdownTickMs = 0;
				btLog("kids: pin locked for 30s after 5 failures");
			}
			else
			{
				gPinError = "Incorrect PIN. Try again.";
			}
			gBottomDirty = true;
			return;
		}
		gPinFails = 0;
		gPinLockUntil = 0;
		gPinEntry.clear();
		gPinError.clear();
		btLog("kids: pin verified purpose=%d", gPinPurpose);
		int purpose = gPinPurpose;
		if (purpose == PIN_OPEN_SETTINGS)
		{
			pinClose();
			kidsOpenSettingsUnlocked();
		}
		else if (purpose == PIN_EXIT_KIDS)
		{
			pinClose();
			exitKidsMode();
			btLog("kids: exited via parent PIN");
		}
		else if (purpose == PIN_REMOVE_PIN)
		{
			pinClose();
			gPinSalt.clear();
			gPinHash.clear();
			gPinFails = 0;
			gPinLockUntil = 0;
			sbSaveSettings();
			settingsSetMessage("Parent PIN removed");
			btLog("kids: pin removed");
			gBottomDirty = true;
		}
		else if (purpose == PIN_CHANGE_PIN)
		{
			gPinStage = PIN_CREATE;
			gPinEntry.clear();
			gPinFirst.clear();
			gPinError.clear();
			gPinSel = 4;
			btLog("kids: new pin entry");
			gBottomDirty = true;
		}
		else if (purpose == PIN_ENABLE_KIDS)
		{
			pinClose();
			enterKidsMode();
			settingsSetMessage("Kids mode enabled");
		}
		return;
	}
	if (gPinStage == PIN_CREATE)
	{
		gPinFirst = entry;
		gPinEntry.clear();
		gPinStage = PIN_CONFIRM;
		gPinError.clear();
		btLog("kids: pin confirm entry");
		gBottomDirty = true;
		return;
	}
	if (gPinStage == PIN_CONFIRM)
	{
		if (entry != gPinFirst)
		{
			gPinEntry.clear();
			gPinFirst.clear();
			gPinStage = PIN_CREATE;
			gPinError = "PINs did not match.\nStart again.";
			btLog("kids: pin confirmation mismatch");
			gBottomDirty = true;
			return;
		}
		bool hadPin = kidsPinConfigured();
		std::string salt = kidsRandomHex(16);
		std::string hash = kidsPinDigest(salt, entry);
		int purpose = gPinPurpose;
		gPinSalt = salt;
		gPinHash = hash;
		gPinEntry.clear();
		gPinFirst.clear();
		gPinError.clear();
		gPinFails = 0;
		gPinLockUntil = 0;
		sbSaveSettings();
		btLog("kids: pin %s", hadPin ? "changed" : "set");
		if (purpose == PIN_ENABLE_KIDS)
		{
			pinClose();
			enterKidsMode();
			settingsSetMessage("Kids mode enabled");
		}
		else
		{
			pinClose();
			settingsSetMessage(hadPin ? "Parent PIN changed" : "Parent PIN set");
		}
		gBottomDirty = true;
	}
}
static void pinDigitKey(int d)
{
	if (gPinPurpose == PIN_NONE || d < 0 || d > 9) return;
	long long now = btNowMs();
	if (gPinLockUntil && now >= gPinLockUntil)
	{
		gPinLockUntil = 0;
		gPinFails = 0;
		gPinError.clear();
	}
	if (gPinLockUntil > now) { gBottomDirty = true; return; }
	if (gPinEntry.size() >= 4) return;
	gPinEntry += (char)('0' + d);
	gPinError.clear();
	if (gPinEntry.size() == 4) pinTrySubmit();
	gBottomDirty = true;
}
static void pinBackspaceKey()
{
	if (gPinPurpose == PIN_NONE || kidsPinLockActive()) return;
	if (!gPinEntry.empty()) gPinEntry.pop_back();
	gPinError.clear();
	gBottomDirty = true;
}
static void pinClearKey()
{
	if (gPinPurpose == PIN_NONE || kidsPinLockActive()) return;
	gPinEntry.clear();
	gPinError.clear();
	gBottomDirty = true;
}
static void pinPressButton(int b)
{
	if (gPinPurpose == PIN_NONE) return;
	if (b == LB_B || b == LB_X)
	{
		btLog("kids: pin prompt cancelled");
		pinClose();
		return;
	}
	if (b == LB_UP || b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT)
	{
		gPinFocusVisible = true;
		if (gPinSel == 12)
		{
			if (b == LB_UP) gPinSel = 9;
			gBottomDirty = true;
			return;
		}
		int row = gPinSel / 3, col = gPinSel % 3;
		if (b == LB_LEFT) col = (col + 2) % 3;
		else if (b == LB_RIGHT) col = (col + 1) % 3;
		else if (b == LB_UP) { if (row > 0) row--; }
		else
		{
			if (row < 3) row++;
			else { gPinSel = 12; gBottomDirty = true; return; }
		}
		gPinSel = row * 3 + col;
		gBottomDirty = true;
	}
	else if (b == LB_A || b == LB_START)
	{
		if (gPinSel == 12)
		{
			btLog("kids: pin prompt cancelled");
			pinClose();
			return;
		}
		if (gPinSel <= 8) pinDigitKey(gPinSel + 1);
		else if (gPinSel == 9) pinClearKey();
		else if (gPinSel == 10) pinDigitKey(0);
		else pinBackspaceKey();
	}
}
static void drawPinModal()
{
	gHits.clear();
	fillRect(0, 0, UI_W, UI_H, C_BG);
	setui::PinUiInfo info = setui::pinUiInfo(gPinPurpose, gPinStage, kidsPinConfigured());
	drawSpecText(gFDetailsTitle, info.title, 32, 142, C_P_TEXT);
	drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, info.reason, PX(448)), 32, 184, C_P_SECONDARY);
	for (int i = 0; i < 4; i++)
	{
		int cx = 56 + i * 78;
		if (i < (int)gPinEntry.size()) fillSpecCircle(cx, 272, 16, C_P_YELLOW);
		else
		{
			fillSpecCircle(cx, 272, 22, C_P_BADGE_BORDER);
			fillSpecCircle(cx, 272, 18, C_BG);
		}
	}
	long long now = btNowMs();
	bool locked = gPinLockUntil > now;
	std::string err = gPinError;
	int lockSecs = 0;
	if (locked)
	{
		lockSecs = setui::pinLockSeconds(gPinLockUntil, now);
		char b[64];
		snprintf(b, sizeof b, "Too many attempts.\nTry again in %ds", lockSecs);
		err = b;
	}
	if (!err.empty())
	{
		auto lines = wrapText(gFDetailsChannel, err, PX(448));
		for (size_t i = 0; i < lines.size() && i < 3; i++)
			drawSpecText(gFDetailsChannel, lines[i], 32, 360 + (int)i * 38, C_SET_ERROR);
	}
	bool cancelFocused = gPinFocusVisible && gPinSel == 12;
	if (cancelFocused)
	{
		SDL_Rect R = specRect(28, 590, 328, 112);
		drawRoundRectAA(R.x, R.y, R.w, R.h, std::max(2, PX(24)), C_P_TEXT);
	}
	fillSpecRoundRect(32, 594, 320, 104, 20, C_D_ROW);
	drawSpecTextCenteredMid(gFDetailsChannel, "Cancel", 32 + 160 - 18, 594 + 52, C_P_TEXT);
	drawBadgeAt(32 + 320 - 30, 594 + 52, "B");
	specHit(32, 594, 320, 104, HA_PIN_CANCEL);
	for (int r = 0; r < 4; r++)
	{
		for (int c = 0; c < 3; c++)
		{
			int idx = r * 3 + c;
			int x = 518 + c * 162, y = 70 + r * 160, w = 150, h = 148;
			bool focused = gPinFocusVisible && !locked && gPinSel == idx;
			if (focused)
			{
				SDL_Rect R = specRect(x - 4, y - 4, w + 8, h + 8);
				drawRoundRectAA(R.x, R.y, R.w, R.h, std::max(2, PX(24)), C_P_TEXT);
			}
			fillSpecRoundRect(x, y, w, h, 20, locked ? C_D_DESC : C_P_PANEL);
			int code = setui::pinKeyCode(r, c);
			SDL_Color fg = locked ? C_SET_DIM : C_P_TEXT;
			if (code == -2)
			{
				drawSpecIconCentered(IC_BACKSPACE, x + 75, y + 74, 44, fg);
				specHit(x, y, w, h, HA_PIN_BACK, 0);
			}
			else
			{
				const char* label = setui::pinKeyLabel(r, c);
				TTF_Font* font = (r == 3 && c == 0) ? gFDetailsChannel : gFDetailsTitle;
				drawSpecTextCenteredMid(font, label, x + 75, y + 74, fg);
				if (code == -1) specHit(x, y, w, h, HA_PIN_CLEAR, 0);
				else specHit(x, y, w, h, HA_PIN_DIGIT, code);
			}
		}
	}
}
static const char* const kKidsLevelNames[3] = {"Preschool 2-5", "Younger 6-8", "Older 9-11"};
static void kidsToggleSearch()
{
	gPrefKidsSearch = !gPrefKidsSearch;
	sbSaveSettings();
	gKidsNotice = gPrefKidsSearch ? "Search enabled for Kids mode" : "Search disabled for Kids mode";
	if (gKidsMode && !gPrefKidsSearch)
	{
		gSearchReq = 0;
		gSearchContReq = 0;
		gSearchLoading = false;
		gSearchLoaded = false;
		gSearchAppending = false;
		gSearchError.clear();
		gSearchPage = YtPage{};
		gSearchAttempt = 0;
		gSearchServiceQuery.clear();
		if (gSbReturnState == ST_SEARCH || gSbReturnState == ST_SEARCH_INPUT) gSbReturnState = ST_HOME;
	}
	btLog("kids: search %s", gPrefKidsSearch ? "on" : "off");
	gBottomDirty = true;
}
static void kidsBlockNormalContent()
{
	kidsHistoryFinish(gPlayer.position());
	if (gExtractor.status() == Extractor::Status::Running) gExtractor.cancel();
	gWatch.cancel();
	gPlayer.stop();
	clearTopScreen();
	gTopArtShown.clear();
	gTopChromeKey.clear();
	gTopOverlayDirty = true;
	gVideoNeedsRedraw = false;
	gMediaLoaded = false;
	gMedia = ResolvedMedia{};
	gPendingSeek = 0;
	gPlayPage = PP_CONTROLS;
	gVideoVolUntil = 0;
	gOfflinePlayback = false;
	gOfflineQuality = 0;
	gOfflineVideoPath.clear();
	gOfflineAudioPath.clear();
	gDownloadsSel = 0;
	resetListScroll(gDownloadsTop, gDownloadsScroll);
	gHomeReq = gHomeContReq = 0;
	gSearchReq = gSearchContReq = 0;
	gDetailsReq = gPlayDetailsReq = 0;
	gChannelReq = gChannelContReq = 0;
	gSubs = AccountListState{};
	gChannels = AccountListState{};
	gHist = AccountListState{};
	gPlaylists = AccountListState{};
	gPlaylistItems = AccountListState{};
	gPlaylistBrowseId.clear();
	gPlaylistTitle.clear();
	gPlaylistSel = 0;
	resetListScroll(gPlaylistTop, gPlaylistScroll);
	gChannelsSel = 0;
	resetListScroll(gChannelsTop, gChannelsScroll);
	gSubsSel = 0;
	gHistSel = 0;
	resetListScroll(gSubsTop, gSubsScroll);
	resetListScroll(gHistTop, gHistScroll);
	gHomePage = YtPage{};
	gHomeTopic = 0;
	gHomeSel = 0;
	resetListScroll(gHomeTop, gHomeScroll);
	gHomeChipScroll = 0;
	gHomeChipDragging = false;
	gHomeLoading = false;
	gHomeLoaded = false;
	gHomeAppending = false;
	gHomeError.clear();
	homeRefreshStateReset();
	gKidsHomeReq = 0;
	gKidsFeed.cancel();
	gKidsFeedSeenVer = gKidsFeed.version();
	gKidsPendingCacheKey.clear();
	gKidsCatsOpen = false;
	gKidsCatNotice.clear();
	gKidsCatClearConfirmUntil = 0;
	gSearchQuery.clear();
	gSearchInput.clear();
	gSearchPage = YtPage{};
	gSearchSel = 0;
	resetListScroll(gSearchTop, gSearchScroll);
	gSearchLoading = false;
	gSearchLoaded = false;
	gSearchAppending = false;
	gSearchError.clear();
	gSearchAttempt = 0;
	gSearchServiceQuery.clear();
	gDetailItem = YtItem{};
	gDetails = YtDetails{};
	gPlayDetails = YtDetails{};
	gDetailsLoading = false;
	gDetailsLoaded = false;
	gDetailsError.clear();
	gDetailsScroll = 0;
	gDetailsMaxScroll = 0;
	gPlayInfoScroll = 0;
	gPlayInfoMaxScroll = 0;
	gChannel = YtChannel{};
	gChannelShownId.clear();
	gChannelLoading = false;
	gChannelLoaded = false;
	gChannelAppending = false;
	gChannelError.clear();
	gChannelSel = 0;
	resetListScroll(gChannelTop, gChannelScroll);
	gExtrasReqId.clear();
	gNavStack.clear();
	gDockFocus = -1;
	gYouSel = 0;
	gYouCount = 0;
	gYouFocusVisible = false;
	gPlaybackReturn = ST_HOME;
}
static void enterKidsMode()
{
	if (gKidsMode) return;
	if (gShortsMode) exitShortsMode();
	bool wasSettings = (gState == ST_SB_SETTINGS);
	gKidsMode = true;
	gKidsUnlocked = wasSettings;
	gProfile.setAccountSyncPaused(true);
	kidsBlockNormalContent();
	gYt.setHideShorts(true);
	if (wasSettings) { gState = ST_SB_SETTINGS; gSbReturnState = ST_HOME; }
	else { gState = ST_HOME; gSbReturnState = ST_HOME; }
	selectHomeTopic(0, true);
	sbSaveSettings();
	gBottomDirty = true;
	btLog("kids: mode enabled (level=%d search=%d signed_in=%d)", gPrefKidsLevel, gPrefKidsSearch ? 1 : 0,
	      gAuth.signedIn() ? 1 : 0);
}
static void exitKidsMode()
{
	if (!gKidsMode) return;
	bool wasSettings = (gState == ST_SB_SETTINGS);
	kidsBlockNormalContent();
	gKidsMode = false;
	gKidsUnlocked = false;
	gProfile.setAccountSyncPaused(false);
	gYt.setHideShorts(gPrefHideShorts);
	gState = wasSettings ? ST_SB_SETTINGS : ST_HOME;
	gSbReturnState = ST_HOME;
	selectHomeTopic(0, true);
	sbSaveSettings();
	gBottomDirty = true;
	btLog("kids: mode disabled");
}
static void kidsResetContentForLevelChange()
{
	if (!gKidsMode) return;
	bool wasSettings = (gState == ST_SB_SETTINGS);
	kidsBlockNormalContent();
	if (wasSettings) { gState = ST_SB_SETTINGS; gSbReturnState = ST_HOME; gKidsUnlocked = true; }
	else { gState = ST_HOME; }
	selectHomeTopic(0, true);
	gBottomDirty = true;
	btLog("kids: content reloaded for level=%d", gPrefKidsLevel);
}
static void kidsSetLevel(int lvl)
{
	lvl = std::max(0, std::min(2, lvl));
	if (lvl == gPrefKidsLevel) return;
	gPrefKidsLevel = lvl;
	static const char* names[3] = {"Preschool (2-5)", "Younger (6-8)", "Older (9-11)"};
	gKidsNotice = std::string("Content level: ") + names[gPrefKidsLevel];
	sbSaveSettings();
	if (gKidsMode) kidsResetContentForLevelChange();
	btLog("kids: level=%d", gPrefKidsLevel);
	gBottomDirty = true;
}
static void kidsToggleFromSettings()
{
	if (!gKidsMode)
	{
		if (!kidsPinConfigured()) { pinOpen(PIN_ENABLE_KIDS); return; }
		gKidsUnlocked = true;
		enterKidsMode();
		settingsSetMessage("Kids mode enabled");
	}
	else
	{
		exitKidsMode();
		settingsSetMessage("Kids mode disabled");
	}
	gBottomDirty = true;
}
static void kidsStartPinRemove()
{
	if (!kidsPinConfigured()) return;
	if (gKidsMode)
	{
		settingsSetMessage("Turn off Kids mode before removing the PIN");
		gBottomDirty = true;
		return;
	}
	pinOpen(PIN_REMOVE_PIN);
}
static void kidsCategoryDragReset()
{
	gKidsCatDragArmed = false;
	gKidsCatDragging = false;
	gKidsCatDragFrom = -1;
	gKidsCatDragTo = -1;
	gKidsCatDragStartY = 0;
	gKidsCatDragY = 0;
}
static void kidsInvalidateHomeForSettings()
{
	kidsFeedCacheClear();
	if (!gKidsMode) return;
	gKidsHomeReq = 0;
	gKidsFeed.cancel();
	gKidsFeedSeenVer = gKidsFeed.version();
	gHomeTopic = 0;
	gHomeSel = 0;
	resetListScroll(gHomeTop, gHomeScroll);
	gHomeLoaded = false;
	gHomeLoading = false;
	gHomeAppending = false;
	gHomePage = YtPage{};
	gHomeError.clear();
	gHomeReq = 0;
	gHomeContReq = 0;
	gHomeChipScroll = 0;
	gHomeChipDragging = false;
	kidsFeedCacheClear();
}
static void kidsPersistCategoryState()
{
	int level = std::max(0, std::min(2, gPrefKidsLevel));
	kidsEnsureCategorySelection(level);
	kidsEnsureCategoryOrder(level);
	gPrefKidsCatOrder[level] = setui::categoryPersistOrder(gPrefKidsCats[level], gPrefKidsCatOrder[level]);
	sbSaveSettings();
	kidsInvalidateHomeForSettings();
}
static std::string kidsCategoryDisplayName(int level, const std::string& id)
{
	const KidsCategoryDef* c = kidsCategoryById(level, id);
	return c ? std::string(c->name) : id;
}
static void kidsOpenCategoriesPage()
{
	gKidsCatsOpen = true;
	gKidsCatFocusMode = 0;
	gKidsCatSide = 0;
	gKidsCatSel = 0;
	gKidsCatOnScroll = 0;
	gKidsCatHiddenScroll = 0;
	kidsCategoryDragReset();
	int level = std::max(0, std::min(2, gPrefKidsLevel));
	kidsEnsureCategorySelection(level);
	kidsEnsureCategoryOrder(level);
	gBottomDirty = true;
	btLog("kids: categories page open level=%d selected=%d", level, kidsSelectedCategoryCount(level));
}
static void kidsCloseCategoriesPage()
{
	kidsCategoryDragReset();
	gKidsCatsOpen = false;
	gKidsCatFocusMode = 0;
	gBottomDirty = true;
	btLog("kids: categories page closed");
}
static void kidsCategoryHideAt(int idx)
{
	int level = std::max(0, std::min(2, gPrefKidsLevel));
	kidsEnsureCategorySelection(level);
	kidsEnsureCategoryOrder(level);
	if (idx < 0 || idx >= (int)gPrefKidsCats[level].size()) return;
	std::string id = gPrefKidsCats[level][(size_t)idx];
	std::string name = kidsCategoryDisplayName(level, id);
	gPrefKidsCats[level] = setui::categoryHide(gPrefKidsCats[level], id);
	kidsPersistCategoryState();
	settingsSetMessage(name + " hidden from Kids Home");
	btLog("kids: category hidden %s (selected=%d)", id.c_str(), (int)gPrefKidsCats[level].size());
}
static void kidsCategoryAddId(const std::string& id)
{
	int level = std::max(0, std::min(2, gPrefKidsLevel));
	if (!kidsCategoryById(level, id)) return;
	std::string name = kidsCategoryDisplayName(level, id);
	gPrefKidsCats[level] = setui::categoryAdd(gPrefKidsCats[level], id);
	kidsPersistCategoryState();
	settingsSetMessage(name + " added to Kids Home");
	btLog("kids: category added %s (selected=%d)", id.c_str(), (int)gPrefKidsCats[level].size());
}
static bool kidsCategoryMoveOn(int from, int to)
{
	int level = std::max(0, std::min(2, gPrefKidsLevel));
	kidsEnsureCategorySelection(level);
	kidsEnsureCategoryOrder(level);
	if (from < 0 || from >= (int)gPrefKidsCats[level].size()) return false;
	int maxIdx = (int)gPrefKidsCats[level].size() - 1;
	to = std::max(0, std::min(maxIdx, to));
	if (to == from) return false;
	std::string id = gPrefKidsCats[level][(size_t)from];
	gPrefKidsCats[level] = setui::categoryMove(gPrefKidsCats[level], from, to);
	kidsPersistCategoryState();
	settingsSetMessage(kidsCategoryDisplayName(level, id) + " moved");
	btLog("kids: category reordered %s to %d (selected=%d)", id.c_str(), to, (int)gPrefKidsCats[level].size());
	return true;
}
static void kidsResetCategoriesToDefaults()
{
	int level = std::max(0, std::min(2, gPrefKidsLevel));
	gPrefKidsCatOrder[level] = kidsDefaultCategoryOrderIds(level);
	gPrefKidsCats[level] = kidsDefaultCategoryIds(level);
	kidsSyncSelectedOrder(level);
	sbSaveSettings();
	kidsInvalidateHomeForSettings();
	gKidsCatSel = 0;
	gKidsCatOnScroll = 0;
	gKidsCatHiddenScroll = 0;
	settingsSetMessage("Kids categories reset to defaults");
	btLog("kids: categories reset to defaults (level=%d selected=%d)", level,
	      (int)gPrefKidsCats[level].size());
	gBottomDirty = true;
}
static void kidsClearActivityAction()
{
	gSettingsSheet = setui::SHEET_KIDS_CLEAR;
	gSheetFocus = kFocusNone;
	gSheetScroll = 0;
	gSheetDrag = false;
	gBottomDirty = true;
}
static void kidsClearActivityNow()
{
	kidsHistoryClear();
	kidsInvalidateHomeForSettings();
	settingsSetMessage("Kids watch activity cleared");
	btLog("kids: watch activity cleared");
	gBottomDirty = true;
}
static void kidsClampListScroll()
{
	int level = std::max(0, std::min(2, gPrefKidsLevel));
	kidsEnsureCategorySelection(level);
	kidsEnsureCategoryOrder(level);
	auto cols = setui::categoryColumns(gPrefKidsCats[level], gPrefKidsCatOrder[level]);
	gKidsCatOnScroll = std::max(0, std::min(setui::categoryMaxScroll((int)cols.on.size()), gKidsCatOnScroll));
	gKidsCatHiddenScroll = std::max(0, std::min(setui::categoryMaxScroll((int)cols.hidden.size()), gKidsCatHiddenScroll));
}
static void kidsCategoryEnsureVisible(int side, int sel)
{
	int level = std::max(0, std::min(2, gPrefKidsLevel));
	kidsEnsureCategorySelection(level);
	kidsEnsureCategoryOrder(level);
	auto cols = setui::categoryColumns(gPrefKidsCats[level], gPrefKidsCatOrder[level]);
	int count = side == 0 ? (int)cols.on.size() : (int)cols.hidden.size();
	if (count <= 0 || sel < 0 || sel >= count) return;
	int& scroll = side == 0 ? gKidsCatOnScroll : gKidsCatHiddenScroll;
	int top = sel * setui::kCatRowPitch;
	int bottom = top + setui::kCatRowH;
	int maxScroll = setui::categoryMaxScroll(count);
	if (top < scroll) scroll = top;
	if (bottom > scroll + setui::kCatVisibleArea) scroll = bottom - setui::kCatVisibleArea;
	scroll = std::max(0, std::min(maxScroll, scroll));
}
static void kidsCatsBeginDrag(int idx, int touchY)
{
	int level = std::max(0, std::min(2, gPrefKidsLevel));
	kidsEnsureCategorySelection(level);
	if (idx < 0 || idx >= (int)gPrefKidsCats[level].size()) return;
	gKidsCatDragArmed = true;
	gKidsCatDragging = false;
	gKidsCatDragFrom = idx;
	gKidsCatDragTo = idx;
	gKidsCatDragStartY = touchY;
	gKidsCatDragY = touchY;
	gKidsCatFocusMode = 2;
	gKidsCatSide = 0;
	gKidsCatSel = idx;
}
static void kidsCatsUpdateDrag(int touchY)
{
	if (!gKidsCatDragArmed) return;
	if (!gKidsCatDragging)
	{
		if (std::abs(touchY - gKidsCatDragStartY) < 6) return;
		gKidsCatDragging = true;
		btLog("kids: category drag start idx=%d", gKidsCatDragFrom);
	}
	gKidsCatDragY = touchY;
	int level = std::max(0, std::min(2, gPrefKidsLevel));
	kidsEnsureCategorySelection(level);
	int n = (int)gPrefKidsCats[level].size();
	if (n <= 0) return;
	// Auto-scroll near the list edges while dragging.
	if (touchY < setui::kCatListTop + 56) gKidsCatOnScroll -= 26;
	else if (touchY > setui::kCatListClipBottom - 56) gKidsCatOnScroll += 26;
	kidsClampListScroll();
	int target = (int)std::lround((double)(touchY - 42 - (setui::kCatListTop + 42) + gKidsCatOnScroll) / (double)setui::kCatRowPitch);
	target = std::max(0, std::min(n - 1, target));
	gKidsCatDragTo = target;
}
static void kidsCatsEndDrag(bool commit)
{
	if (!gKidsCatDragArmed) return;
	bool moved = gKidsCatDragging;
	int from = gKidsCatDragFrom, to = gKidsCatDragTo;
	kidsCategoryDragReset();
	if (moved && commit && from >= 0 && to >= 0 && from != to)
	{
		kidsCategoryMoveOn(from, to);
		int level = std::max(0, std::min(2, gPrefKidsLevel));
		kidsEnsureCategorySelection(level);
		gKidsCatSel = std::max(0, std::min((int)gPrefKidsCats[level].size() - 1, to));
		gKidsCatFocusMode = 2;
		gKidsCatSide = 0;
		kidsCategoryEnsureVisible(0, gKidsCatSel);
	}
	gBottomDirty = true;
}
static void drawKidsCategoriesPage()
{
	gHits.clear();
	int level = std::max(0, std::min(2, gPrefKidsLevel));
	kidsEnsureCategorySelection(level);
	kidsEnsureCategoryOrder(level);
	auto cols = setui::categoryColumns(gPrefKidsCats[level], gPrefKidsCatOrder[level]);
	gKidsCatSel = std::max(0, std::min(std::max(0, (int)(gKidsCatSide == 0 ? cols.on.size() : cols.hidden.size()) - 1), gKidsCatSel));
	kidsClampListScroll();
	drawSettingsBackButton(gKidsCatFocusMode == 1, HA_KIDS_CAT_BACK);
	// Defaults button top-right with Y badge.
	bool defFocused = gKidsCatFocusMode == 4;
	if (defFocused) drawSettingsFocusHalo(792, 30, 200, 76, 20);
	fillSpecRoundRect(792, 30, 200, 76, 20, C_P_SHEET_BTN);
	drawSpecTextCenteredMid(gFDetailsChannel, "Defaults", 792 + 100 - 20, 30 + 38, C_P_TEXT);
	drawBadgeAt(792 + 200 - 32, 30 + 38, "Y");
	specHit(792, 30, 200, 76, HA_KIDS_CAT_DEFAULTS);
	drawSpecText(gFDetailsTitle, "Home categories", 144, 78, C_P_TEXT);
	std::string sub = std::string(kKidsLevelNames[level]) + ". Recommended always comes first.";
	drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, sub, PX(700)), 144, 108, C_P_SECONDARY);
	// Column headers.
	drawSpecText(gFDetailsChannel, "On Home (" + std::to_string(cols.on.size()) + ")", 32, 158, C_P_TEXT);
	drawSpecText(gFDetailsChannel, "Hidden (" + std::to_string(cols.hidden.size()) + ")", 518, 158, C_P_TEXT);
	drawSpecTextRight(gFPlayerLabel, "Move", 398, 158, C_P_SECONDARY);
	drawBadgeAt(432, 147, "L2");
	drawBadgeAt(474, 147, "R2");

	SDL_Rect clip{0, PX(setui::kCatListTop), UI_W, PX(setui::kCatListClipBottom) - PX(setui::kCatListTop)};
	SDL_RenderSetClipRect(gRen, &clip);
	for (int i = 0; i < (int)cols.on.size(); i++)
	{
		int y = setui::kCatListTop + i * setui::kCatRowPitch - gKidsCatOnScroll;
		if (y >= setui::kCatListClipBottom || y + setui::kCatRowH <= setui::kCatListTop) continue;
		if (gKidsCatDragging && gKidsCatDragFrom == i) continue;
		bool focused = gKidsCatFocusMode == 2 && gKidsCatSel == i;
		drawSettingsCardSpec(32, y, 474, setui::kCatRowH, 20, C_P_PANEL, focused);
		SDL_Color hc = focused ? C_P_TEXT : C_P_SECONDARY;
		fillSpecRoundRect(55, y + 32, 26, 3, 1, hc);
		fillSpecRoundRect(55, y + 40, 26, 3, 1, hc);
		fillSpecRoundRect(55, y + 48, 26, 3, 1, hc);
		drawSpecTextLeftMid(gFDetailsChannel, fitHead(gFDetailsChannel, kidsCategoryDisplayName(level, cols.on[(size_t)i]), PX(300)),
		                    32 + 92, y + 42, C_P_TEXT);
		drawSpecIconCentered(IC_MINUS, 32 + 474 - 38, y + 42, 28, C_P_TEXT);
		specHit(32, y, 474, setui::kCatRowH, HA_KIDS_CAT_HIDE, i);
		specHit(32, y, 72, setui::kCatRowH, HA_KIDS_CAT_REORDER, i);
	}
	if (cols.on.empty())
	{
		drawSpecTextCentered(gFPlayerLabel, "All categories are hidden", 32 + 237, 204, C_P_SECONDARY);
	}
	for (int i = 0; i < (int)cols.hidden.size(); i++)
	{
		int y = setui::kCatListTop + i * setui::kCatRowPitch - gKidsCatHiddenScroll;
		if (y >= setui::kCatListClipBottom || y + setui::kCatRowH <= setui::kCatListTop) continue;
		bool focused = gKidsCatFocusMode == 3 && gKidsCatSel == i;
		drawSettingsCardSpec(518, y, 474, setui::kCatRowH, 20, C_P_PANEL, focused);
		drawSpecTextLeftMid(gFDetailsChannel, fitHead(gFDetailsChannel, kidsCategoryDisplayName(level, cols.hidden[(size_t)i]), PX(350)),
		                    518 + 28, y + 42, C_P_SECONDARY);
		drawSpecIconCentered(IC_PLUS, 518 + 474 - 38, y + 42, 28, C_P_YELLOW);
		specHit(518, y, 474, setui::kCatRowH, HA_KIDS_CAT_ADD, i);
	}
	if (cols.hidden.empty())
	{
		drawSpecTextCentered(gFPlayerLabel, "No hidden categories", 518 + 237, 204, C_P_SECONDARY);
	}
	SDL_RenderSetClipRect(gRen, nullptr);
	if (gKidsCatDragging && gKidsCatDragFrom >= 0 && gKidsCatDragFrom < (int)cols.on.size())
	{
		int fy = std::max(176, std::min(646, gKidsCatDragY - 42));
		drawSettingsFocusHalo(32, fy, 474, setui::kCatRowH, 20);
		fillSpecRoundRect(32, fy, 474, setui::kCatRowH, 20, C_P_PANEL);
		fillSpecRoundRect(55, fy + 32, 26, 3, 1, C_P_TEXT);
		fillSpecRoundRect(55, fy + 40, 26, 3, 1, C_P_TEXT);
		fillSpecRoundRect(55, fy + 48, 26, 3, 1, C_P_TEXT);
		drawSpecTextLeftMid(gFDetailsChannel, fitHead(gFDetailsChannel, kidsCategoryDisplayName(level, cols.on[(size_t)gKidsCatDragFrom]), PX(300)),
		                    32 + 92, fy + 42, C_P_TEXT);
		drawSpecIconCentered(IC_MINUS, 32 + 474 - 38, fy + 42, 28, C_P_TEXT);
	}
}
static void settingsKidsCatsPressButton(int b)
{
	int level = std::max(0, std::min(2, gPrefKidsLevel));
	kidsEnsureCategorySelection(level);
	kidsEnsureCategoryOrder(level);
	auto cols = setui::categoryColumns(gPrefKidsCats[level], gPrefKidsCatOrder[level]);
	if (b == LB_Y) { kidsResetCategoriesToDefaults(); return; }
	if (b == LB_B || b == LB_X) { kidsCloseCategoriesPage(); return; }
	if (b == LB_L2 || b == LB_R2)
	{
		if (gKidsCatFocusMode != 2 || cols.on.empty()) return;
		int idx = std::max(0, std::min((int)cols.on.size() - 1, gKidsCatSel));
		int to = idx + (b == LB_R2 ? 1 : -1);
		if (kidsCategoryMoveOn(idx, to))
		{
			gKidsCatSel = to;
			gKidsCatFocusMode = 2;
			gKidsCatSide = 0;
			kidsCategoryEnsureVisible(0, gKidsCatSel);
		}
		gBottomDirty = true;
		return;
	}
	int mode = gKidsCatFocusMode;
	int onN = (int)cols.on.size(), hidN = (int)cols.hidden.size();
	if (b == LB_UP || b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT)
	{
		if (mode == 0)
		{
			if (b == LB_UP || b == LB_LEFT) mode = 1;
			else if (b == LB_RIGHT) mode = 4;
			else mode = onN > 0 ? 2 : (hidN > 0 ? 3 : 1);
			if (mode == 2) { gKidsCatSel = std::max(0, std::min(onN - 1, gKidsCatOnScroll / setui::kCatRowPitch)); gKidsCatSide = 0; }
			if (mode == 3) { gKidsCatSel = std::max(0, std::min(hidN - 1, gKidsCatHiddenScroll / setui::kCatRowPitch)); gKidsCatSide = 1; }
		}
		else if (mode == 1)
		{
			if (b == LB_DOWN) { if (onN > 0) { mode = 2; gKidsCatSel = 0; gKidsCatSide = 0; } else if (hidN > 0) { mode = 3; gKidsCatSel = 0; gKidsCatSide = 1; } else mode = 4; }
			else if (b == LB_RIGHT) mode = 4;
		}
		else if (mode == 4)
		{
			if (b == LB_LEFT) mode = 1;
			else if (b == LB_DOWN) { if (onN > 0) { mode = 2; gKidsCatSel = 0; gKidsCatSide = 0; } else if (hidN > 0) { mode = 3; gKidsCatSel = 0; gKidsCatSide = 1; } }
		}
		else if (mode == 2)
		{
			if (b == LB_UP) { if (gKidsCatSel > 0) gKidsCatSel--; else mode = 1; }
			else if (b == LB_DOWN) { if (gKidsCatSel + 1 < onN) gKidsCatSel++; }
			else if (b == LB_RIGHT) { if (hidN > 0) { mode = 3; gKidsCatSide = 1; gKidsCatSel = std::max(0, std::min(hidN - 1, gKidsCatSel)); } }
		}
		else if (mode == 3)
		{
			if (b == LB_UP) { if (gKidsCatSel > 0) gKidsCatSel--; }
			else if (b == LB_DOWN) { if (gKidsCatSel + 1 < hidN) gKidsCatSel++; }
			else if (b == LB_LEFT) { if (onN > 0) { mode = 2; gKidsCatSide = 0; gKidsCatSel = std::max(0, std::min(onN - 1, gKidsCatSel)); } }
		}
		gKidsCatFocusMode = mode;
		if (mode == 2) kidsCategoryEnsureVisible(0, gKidsCatSel);
		else if (mode == 3) kidsCategoryEnsureVisible(1, gKidsCatSel);
		gBottomDirty = true;
		return;
	}
	if (b == LB_A || b == LB_START)
	{
		if (mode == 1) { kidsCloseCategoriesPage(); return; }
		if (mode == 4) { kidsResetCategoriesToDefaults(); return; }
		if (mode == 2 && onN > 0)
		{
			int idx = std::max(0, std::min(onN - 1, gKidsCatSel));
			std::string id = cols.on[(size_t)idx];
			kidsCategoryHideAt(idx);
			kidsEnsureCategorySelection(level);
			kidsEnsureCategoryOrder(level);
			cols = setui::categoryColumns(gPrefKidsCats[level], gPrefKidsCatOrder[level]);
			onN = (int)cols.on.size(); hidN = (int)cols.hidden.size();
			if (onN > 0)
			{
				gKidsCatFocusMode = 2; gKidsCatSide = 0;
				gKidsCatSel = std::max(0, std::min(onN - 1, idx));
				kidsCategoryEnsureVisible(0, gKidsCatSel);
			}
			else if (hidN > 0)
			{
				// All hidden: move focus to Hidden so the list stays usable.
				int hiddenIdx = -1;
				for (int i = 0; i < hidN; i++) if (cols.hidden[(size_t)i] == id) { hiddenIdx = i; break; }
				gKidsCatFocusMode = 3; gKidsCatSide = 1;
				gKidsCatSel = hiddenIdx >= 0 ? hiddenIdx : 0;
				kidsCategoryEnsureVisible(1, gKidsCatSel);
			}
			else { gKidsCatFocusMode = 0; }
		}
		else if (mode == 3 && hidN > 0)
		{
			int idx = std::max(0, std::min(hidN - 1, gKidsCatSel));
			std::string id = cols.hidden[(size_t)idx];
			kidsCategoryAddId(id);
			kidsEnsureCategorySelection(level);
			kidsEnsureCategoryOrder(level);
			cols = setui::categoryColumns(gPrefKidsCats[level], gPrefKidsCatOrder[level]);
			onN = (int)cols.on.size(); hidN = (int)cols.hidden.size();
			if (hidN > 0)
			{
				gKidsCatFocusMode = 3; gKidsCatSide = 1;
				gKidsCatSel = std::max(0, std::min(hidN - 1, idx));
				kidsCategoryEnsureVisible(1, gKidsCatSel);
			}
			else
			{
				gKidsCatFocusMode = 2; gKidsCatSide = 0;
				gKidsCatSel = std::max(0, onN - 1);
				kidsCategoryEnsureVisible(0, gKidsCatSel);
			}
		}
		gBottomDirty = true;
	}
}
static bool kidsStateAllowed(AppState s)
{
	switch (s)
	{
	case ST_HOME: case ST_SEARCH_INPUT: case ST_SEARCH: case ST_DETAILS: case ST_PLAYING:
	case ST_ENDED: case ST_ERROR: case ST_RESOLVING: case ST_SB_SETTINGS: case ST_YOU:
		return true;
	default: return false;
	}
}
static void enforceKidsModeState()
{
	if (!gKidsMode) return;
	bool bad = !kidsStateAllowed(gState);
	if ((gState == ST_SEARCH || gState == ST_SEARCH_INPUT) && !gPrefKidsSearch) bad = true;
	if (gState == ST_SB_SETTINGS && !gKidsUnlocked) bad = true;
	if (!bad) return;
	btLog("kids: blocked state=%d", (int)gState);
	if (gExtractor.status() == Extractor::Status::Running) gExtractor.cancel();
	gWatch.cancel();
	gPlayer.stop();
	clearTopScreen();
	gMediaLoaded = false;
	gMedia = ResolvedMedia{};
	gPlayPage = PP_CONTROLS;
	gOfflinePlayback = false;
	gOfflineQuality = 0;
	gOfflineVideoPath.clear();
	gOfflineAudioPath.clear();
	gNavStack.clear();
	gDockFocus = -1;
	gState = ST_HOME;
	gSbReturnState = ST_HOME;
	if (!gHomeLoaded && !gHomeLoading) selectHomeTopic(gHomeTopic, true);
	gBottomDirty = true;
}

// Build the RGBA instruction strip shown on the top panel's bottom bar (16:9 content leaves ~96 px on the 4:3 screen).
static void updateTopOverlayFromHints()
{
	// Playing video: top panel is clean (just the video or black in audio-only); remove any browsing footer.
	if (gState == ST_PLAYING)
	{
		if (!gHintKey.empty())
		{
			gHintKey.clear();
			if (gTop && gGl && gTopGlOk)
			{
				SDL_GL_MakeCurrent(gTop, gGl);
				topGlSetOverlay(nullptr, 0, 0);
			}
			gTopOverlayDirty = true;
			gVideoNeedsRedraw = true;
			gTopChromeKey.clear();
		}
		return;
	}
	if (gFrameHints.empty())
	{
		if (!gHintKey.empty())
		{
			gHintKey.clear();
			if (gTop && gGl && gTopGlOk) topGlSetOverlay(nullptr, 0, 0);
			gTopOverlayDirty = true;
			gTopChromeKey.clear();
		}
		return;
	}
	std::string key;
	for (size_t i = 0; i < gFrameHints.size(); i++)
	{
		if (i) key += '\n';
		key += gFrameHints[i];
	}
	if (key == gHintKey) return;
	gHintKey = key;
	if (!gTop || !gGl || !gTopGlOk) return;
	int w = 0, h = 0;
	SDL_GL_GetDrawableSize(gTop, &w, &h);
	if (w <= 0 || h <= 0) return;
	SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
	if (!surf) return;
	SDL_FillRect(surf, nullptr, SDL_MapRGBA(surf->format, 0, 0, 0, 0));
	int stripH = (int)lround(92.0 * h / 768.0);
	const int lines = std::max(1, (int)gFrameHints.size());
	int lineH = gFSmall ? TTF_FontLineSkip(gFSmall) : 20;
	// keep up to 3 lines (96 px strip); a single line sits centered
	if (lines > 3) lineH = std::max(12, (stripH - 8) / lines);
	SDL_Rect strip{0, h - stripH, w, stripH};
	SDL_FillRect(surf, &strip, SDL_MapRGBA(surf->format, 12, 12, 12, 238));
	SDL_SetSurfaceBlendMode(surf, SDL_BLENDMODE_BLEND);
	int padX = (int)lround(20.0 * w / 1024.0);
	int maxLogicalW = std::max(80, (int)((w - 2 * padX) / gUiScale));
	int total = lines * lineH;
	int y = h - stripH + std::max(3, (stripH - total) / 2);
	for (size_t i = 0; i < gFrameHints.size(); i++)
	{
		std::string shown = fitHead(gFSmall, gFrameHints[i], maxLogicalW);
		shown = filterSupportedGlyphs(gFSmall, displayText(shown));
		SDL_Surface* ts = TTF_RenderUTF8_Blended(gFSmall, shown.c_str(), i == 0 ? C_TEXT : C_DIM);
		if (ts)
		{
			SDL_Surface* cv = SDL_ConvertSurfaceFormat(ts, SDL_PIXELFORMAT_RGBA32, 0);
			if (cv)
			{
				SDL_Rect dst{padX, y, cv->w, cv->h};
				SDL_BlitSurface(cv, nullptr, surf, &dst);
				SDL_FreeSurface(cv);
			}
			SDL_FreeSurface(ts);
		}
		y += lineH;
	}
	SDL_GL_MakeCurrent(gTop, gGl);
	topGlSetOverlay((const uint8_t*)surf->pixels, w, h);
	SDL_FreeSurface(surf);
	gTopOverlayDirty = true;
	gTopChromeKey.clear();
	if (gState == ST_PLAYING) gVideoNeedsRedraw = true;
}

static void drawDock(int active)
{
	struct DockItem { int id; const char* label; BtIcon icon, iconActive; int action; bool show; };
	DockItem items[4] = {
		{0, "Home", IC_HOME, IC_HOME_FILLED, HA_DOCK_HOME, true},
		{1, "Shorts", IC_PLAY, IC_PLAY, HA_DOCK_SHORTS, !gKidsMode},
		{2, "Subscriptions", IC_SUBS, IC_SUBS_FILLED, HA_DOCK_SUBS, !gKidsMode},
		{3, "You", IC_YOU, IC_YOU_FILLED, HA_DOCK_YOU, true}
	};
	fillRect(0, 426, 640, 54, C_BG);
	fillRect(0, 426, 640, 1, C_PANEL2);
	int count = 0;
	for (const auto& it : items) if (it.show) count++;
	int slot = count > 0 ? 640 / count : 640;
	int idx = 0;
	for (const auto& it : items)
	{
		if (!it.show) continue;
		int cx = idx * slot + slot / 2;
		bool sel = it.id == active;
		SDL_Color c = sel ? C_ACCENT : C_DIM;
		drawIcon(sel ? it.iconActive : it.icon, cx - 12, 432, 24, c);
		drawTextCentered(gFSmall, it.label, cx, 456, c);
		addHit(idx * slot + 6, 428, slot - 12, 50, it.action);
		idx++;
	}
}

static void drawSysVolumeOverlay(int pct)
{
	addHit(0, 0, 640, 480, 0);
	fillRoundBorder(140, 164, 360, 136, 18, C_P_TEXT, C_PANEL);
	drawIcon(IC_VOLUME, 164, 194, 44, C_ACCENT);
	drawText(gFSmall, "Device volume", 224, 188, C_DIM);
	char b[16];
	snprintf(b, sizeof b, "%d%%", pct);
	drawText(gFTitle, b, 224, 206, C_TEXT);
	drawTextRight(gFSmall, "Handheld buttons", 478, 190, C_DIM);
	int bx = 164, by = 258, bw = 312, bh = 12;
	fillRoundRect(bx, by, bw, bh, bh / 2, C_PANEL2);
	int fw = (int)lround(bw * (std::max(0, std::min(100, pct)) / 100.0));
	if (fw > 0) fillRoundRect(bx, by, std::max(bh, fw), bh, bh / 2, C_ACCENT);
}

// ---------- SponsorBlock preferences / UI state ----------
static void sbToastSet(const std::string& text, long long ms = 4000)
{
	gSbToast = text;
	gSbToastUntil = btNowMs() + ms;
	gSbToastNextRedraw = 0;
	gBottomDirty = true;
}
static void sbLoadSettings()
{
	gSbPrefEnabled = true;
	gSbPrefMask = (1u << SB_CAT_COUNT) - 1;
	gPrefRyd = true;
	gPrefDeArrow = true;
	gPrefHideShorts = true;
	gPrefHistorySync = true;
	gPrefKidsSearch = true;
	gPrefKidsLevel = 0;
	for (int l = 0; l < 3; l++)
	{
		gPrefKidsCats[l] = kidsDefaultCategoryIds(l);
		gPrefKidsCatOrder[l] = kidsDefaultCategoryOrderIds(l);
	}
	gKidsMode = false;
	gKidsUnlocked = false;
	gPinSalt.clear();
	gPinHash.clear();
	gPinPurpose = PIN_NONE;
	gPinStage = PIN_VERIFY;
	gPinEntry.clear();
	gPinFirst.clear();
	gPinError.clear();
	gPinFails = 0;
	gPinLockUntil = 0;
	bool wantKids = false;
	if (!gStateDir.empty())
	{
		std::ifstream f(gStateDir + "/settings.conf");
		std::string line;
		while (std::getline(f, line))
		{
			btTrim(line);
			if (line.empty() || line[0] == '#') continue;
			size_t eq = line.find('=');
			if (eq == std::string::npos) continue;
			std::string k = line.substr(0, eq), v = line.substr(eq + 1);
			btTrim(k); btTrim(v);
			bool on = (v == "1" || v == "yes" || v == "on" || v == "true");
			if (k == "sb_enabled") gSbPrefEnabled = on;
			else if (k == "ryd_enabled") gPrefRyd = on;
			else if (k == "dearrow_enabled") gPrefDeArrow = on;
			else if (k == "hide_shorts") gPrefHideShorts = on;
			else if (k == "history_sync") gPrefHistorySync = on;
			else if (k == "kids_mode") wantKids = on;
			else if (k == "kids_level")
			{
				int lv = atoi(v.c_str());
				if (lv >= 0 && lv <= 2) gPrefKidsLevel = lv;
			}
			else if (k == "kids_search") gPrefKidsSearch = on;
			else if (k.compare(0, 10, "kids_cats_") == 0)
			{
				int lv = atoi(k.c_str() + 10);
				if (lv >= 0 && lv <= 2) gPrefKidsCats[lv] = kidsSplitCsvIds(v);
			}
			else if (k.compare(0, 15, "kids_cat_order_") == 0)
			{
				int lv = atoi(k.c_str() + 15);
				if (lv >= 0 && lv <= 2) gPrefKidsCatOrder[lv] = kidsSplitCsvIds(v);
			}
			else if (k == "parent_pin_salt") gPinSalt = v;
			else if (k == "parent_pin_hash") gPinHash = v;
			else if (k == "video_quality")
			{
				int q = atoi(v.c_str());
				if (q == 360 || q == 480 || q == 720) gQuality = q;
			}
			else if (k.compare(0, 7, "sb_cat_") == 0)
			{
				std::string ck = k.substr(7);
				for (int i = 0; i < SB_CAT_COUNT; i++)
				{
					if (ck == kSbCatKeys[i])
					{
						if (on) gSbPrefMask |= (1u << i); else gSbPrefMask &= ~(1u << i);
					}
				}
			}
		}
	}
	for (int l = 0; l < 3; l++)
	{
		kidsEnsureCategorySelection(l);
		kidsEnsureCategoryOrder(l);
		kidsSyncSelectedOrder(l);
	}
	if (!kidsPinConfigured())
	{
		gPinSalt.clear();
		gPinHash.clear();
	}
	if (wantKids && kidsPinConfigured()) gKidsMode = true;
	else if (wantKids)
	{
		gKidsMode = false;
		btLog("kids: stored mode disabled because parent PIN data is missing or invalid");
	}
	gSbSkip.setMaster(gSbPrefEnabled);
	gSbSkip.setCategoryMask(gSbPrefMask);
	gYt.setHideShorts(gKidsMode ? true : gPrefHideShorts);
	btLog("kids: prefs mode=%d level=%d search=%d pin=%d", gKidsMode ? 1 : 0, gPrefKidsLevel, gPrefKidsSearch ? 1 : 0,
	      kidsPinConfigured() ? 1 : 0);
}
static void sbSaveSettings()
{
	if (gStateDir.empty()) return;
	std::string path = gStateDir + "/settings.conf";
	std::string tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "wb");
	if (!f) { btLog("settings: could not write %s", path.c_str()); return; }
	fprintf(f, "# BananaTube settings (SponsorBlock, features, Kids mode, quality)\n");
	fprintf(f, "sb_enabled=%d\n", gSbPrefEnabled ? 1 : 0);
	for (int i = 0; i < SB_CAT_COUNT; i++)
		fprintf(f, "sb_cat_%s=%d\n", kSbCatKeys[i], (gSbPrefMask & (1u << i)) ? 1 : 0);
	fprintf(f, "ryd_enabled=%d\ndearrow_enabled=%d\nhide_shorts=%d\nhistory_sync=%d\nvideo_quality=%d\n", gPrefRyd ? 1 : 0,
	        gPrefDeArrow ? 1 : 0, gPrefHideShorts ? 1 : 0, gPrefHistorySync ? 1 : 0, gQuality);
	fprintf(f, "kids_mode=%d\nkids_level=%d\nkids_search=%d\n", gKidsMode ? 1 : 0, gPrefKidsLevel, gPrefKidsSearch ? 1 : 0);
	for (int l = 0; l < 3; l++)
	{
		kidsEnsureCategorySelection(l);
		kidsEnsureCategoryOrder(l);
		kidsSyncSelectedOrder(l);
		std::string joined, orderJoined;
		for (const auto& id : gPrefKidsCats[l]) { if (!joined.empty()) joined += ','; joined += id; }
		for (const auto& id : gPrefKidsCatOrder[l]) { if (!orderJoined.empty()) orderJoined += ','; orderJoined += id; }
		fprintf(f, "kids_cats_%d=%s\n", l, joined.c_str());
		fprintf(f, "kids_cat_order_%d=%s\n", l, orderJoined.c_str());
	}
	if (kidsPinConfigured())
		fprintf(f, "parent_pin_salt=%s\nparent_pin_hash=%s\n", gPinSalt.c_str(), gPinHash.c_str());
	else
		fprintf(f, "parent_pin_salt=\nparent_pin_hash=\n");
	fclose(f);
	rename(tmp.c_str(), path.c_str());
}
static void sbToggleMaster()
{
	gSbPrefEnabled = !gSbPrefEnabled;
	if (gSbPrefEnabled) gSbSkip.setVideoEnabled(true);
	gSbSkip.setMaster(gSbPrefEnabled);
	sbSaveSettings();
	gBottomDirty = true;
	btLog("sb: master %s", gSbPrefEnabled ? "on" : "off");
}
static void sbToggleCat(int c)
{
	if (c < 0 || c >= SB_CAT_COUNT) return;
	gSbPrefMask ^= (1u << c);
	gSbSkip.setCategoryMask(gSbPrefMask);
	sbSaveSettings();
	gBottomDirty = true;
	btLog("sb: category %s %s", kSbCatKeys[c], (gSbPrefMask & (1u << c)) ? "on" : "off");
}
static const char* const kFeatureNames[4] = {"Return YouTube Dislike", "DeArrow titles", "Hide Shorts", "Save watch history"};
static bool featurePrefVal(int idx)
{
	if (idx == 0) return gPrefRyd;
	if (idx == 1) return gPrefDeArrow;
	if (idx == 2) return gPrefHideShorts;
	if (idx == 3) return gPrefHistorySync;
	return false;
}
static void featureToggle(int idx)
{
	if (idx == 0) gPrefRyd = !gPrefRyd;
	else if (idx == 1) gPrefDeArrow = !gPrefDeArrow;
	else if (idx == 2)
	{
		gPrefHideShorts = !gPrefHideShorts;
		gYt.setHideShorts(gKidsMode ? true : gPrefHideShorts);
	}
	else if (idx == 3)
	{
		gPrefHistorySync = !gPrefHistorySync;
		if (!gPrefHistorySync) gWatch.cancel();
	}
	else return;
	sbSaveSettings();
	gExtrasReqId.clear();
	if (idx == 0) gExtrasSeenVersion = 0;
	gBottomDirty = true;
	btLog("settings: %s %s", kFeatureNames[idx], featurePrefVal(idx) ? "on" : "off");
}
static void accountCancelIfPending()
{
	GoogleAuthService::Status st = gAuth.status();
	if (st == GoogleAuthService::RequestingCode || st == GoogleAuthService::WaitingForUser ||
	    st == GoogleAuthService::Exchanging)
		gAuth.cancelSignIn();
}
static void settingsOpenSheet(int sheet)
{
	if (gState != ST_SB_SETTINGS || sheet == setui::SHEET_NONE) return;
	gSettingsSheet = sheet;
	gSheetFocus = kFocusNone;
	gSheetScroll = 0;
	gSheetMaxScroll = 0;
	gSheetDrag = false;
	gBottomDirty = true;
}
static void settingsCloseSheet()
{
	gSettingsSheet = setui::SHEET_NONE;
	gSheetFocus = kFocusNone;
	gSheetScroll = 0;
	gSheetMaxScroll = 0;
	gSheetDrag = false;
	gBottomDirty = true;
}
static void settingsTabSet(int tab)
{
	tab = (tab % setui::kTabCount + setui::kTabCount) % setui::kTabCount;
	if (tab == gSettingsTab) return;
	if (gSettingsTab == setui::TAB_ACCOUNT) accountCancelIfPending();
	gSettingsTab = tab;
	gKidsNotice.clear();
	gKidsCatsOpen = false;
	resetBlockedPageUi();
	kidsCategoryDragReset();
	gSettingsSheet = setui::SHEET_NONE;
	gSheetFocus = kFocusNone;
	gSheetScroll = 0;
	gSheetMaxScroll = 0;
	gSheetDrag = false;
	gSbFocus = kFocusNone;
	gFeatFocus = kFocusNone;
	gAcctFocus = kFocusNone;
	gUpdateFocus = kFocusNone;
	gKidsFocus = kFocusNone;
	gKidsCatFocusMode = 0;
	kidsCategoryDragReset();
	if (tab == setui::TAB_SPONSOR) { gSbSel = 0; gSbFocus = kFocusNone; }
	if (tab == setui::TAB_FEATURES) { gSettingsFeatSel = 0; gFeatFocus = kFocusNone; }
	if (tab == setui::TAB_ACCOUNT) { gAcctSel = 0; gAcctFocus = kFocusNone; }
	if (tab == setui::TAB_UPDATES)
	{
		gUpdateSel = 0;
		gUpdateFocus = kFocusNone;
		if (gUpdater.state() == UpdateService::State::Idle) gUpdater.check();
	}
	if (tab == setui::TAB_KIDS) { gKidsSel = 0; gKidsFocus = kFocusNone; }
	gBottomDirty = true;
	btLog("settings: tab %d", tab);
}
static void sbOpenSettings()
{
	if (gState == ST_SB_SETTINGS) return;
	if (gKidsMode && !gKidsUnlocked)
	{
		pinOpen(PIN_OPEN_SETTINGS);
		return;
	}
	gDockFocus = -1;
	gChannelMenuOpen = false;
	if (gChannelFocus == CH_FOCUS_MENU) gChannelFocus = CH_FOCUS_MORE;
	gSbReturnState = gState;
	gState = ST_SB_SETTINGS;
	gSettingsTab = 0;
	gSettingsFeatSel = 0;
	gAcctSel = 0;
	gKidsSel = 0;
	gKidsNotice.clear();
	gKidsCatsOpen = false;
	resetBlockedPageUi();
	gKidsCatSel = 0;
	gKidsCatNotice.clear();
	gKidsCatNoticeUntil = 0;
	gKidsCatClearConfirmUntil = 0;
	gSbToast.clear();
	gSbToastUntil = 0;
	gSettingsSheet = setui::SHEET_NONE;
	gSheetFocus = kFocusNone;
	gSheetScroll = 0;
	gSheetMaxScroll = 0;
	gSheetDrag = false;
	gSbFocus = kFocusNone;
	gFeatFocus = kFocusNone;
	gAcctFocus = kFocusNone;
	gUpdateFocus = kFocusNone;
	gKidsFocus = kFocusNone;
	gKidsCatFocusMode = 0;
	kidsCategoryDragReset();
	gKidsCatOnScroll = 0;
	gKidsCatHiddenScroll = 0;
	gSettingsMsg.clear();
	gSettingsMsgUntil = 0;
	btLog("settings: open from state=%d", (int)gSbReturnState);
	gBottomDirty = true;
}
static void sbCloseSettings()
{
	if (gState != ST_SB_SETTINGS) return;
	accountCancelIfPending();
	gKidsCatsOpen = false;
	resetBlockedPageUi();
	gKidsCatClearConfirmUntil = 0;
	kidsCategoryDragReset();
	gKidsUnlocked = false;
	gSettingsSheet = setui::SHEET_NONE;
	gSheetFocus = kFocusNone;
	gSheetScroll = 0;
	gSheetMaxScroll = 0;
	gSheetDrag = false;
	AppState ret = (gSbReturnState == ST_SB_SETTINGS) ? ST_IDLE : gSbReturnState;
	if (gKidsMode && (!kidsStateAllowed(ret) || ((ret == ST_SEARCH || ret == ST_SEARCH_INPUT) && !gPrefKidsSearch)))
		ret = ST_HOME;
	gState = ret;
	if (!gAuth.signedIn() && gState == ST_PLAYLIST) gState = ST_YOU;
	if (gState == ST_YOU) gYouFocusVisible = false;
	if (gState == ST_LIBRARY)
	{
		gLibTab = 0;
		gLibSel = 0;
		resetListScroll(gLibTop, gLibScroll);
		if (gAuth.signedIn()) fetchAccountTab(4, false);
	}
	if (gState == ST_DOWNLOADS) syncDownloadList();
	if (gState == ST_HOME && !gHomeLoaded && !gHomeLoading) selectHomeTopic(gHomeTopic, true);
	gDockFocus = -1;
	gBottomDirty = true;
	btLog("settings: close -> state=%d", (int)gState);
}
static bool settingsAccountIsPending()
{
	GoogleAuthService::Status st = gAuth.status();
	return st == GoogleAuthService::RequestingCode || st == GoogleAuthService::WaitingForUser ||
	       st == GoogleAuthService::Exchanging;
}
static void settingsBackAction()
{
	if (gState != ST_SB_SETTINGS) return;
	if (gSettingsSheet != setui::SHEET_NONE) { settingsCloseSheet(); return; }
	if (gKidsCatsOpen) { kidsCloseCategoriesPage(); return; }
	if (gBlockedPageOpen)
	{
		resetBlockedPageUi();
		gFeatFocus = 3;
		gBottomDirty = true;
		return;
	}
	if (gSettingsTab == setui::TAB_ACCOUNT && settingsAccountIsPending())
	{
		accountCancelIfPending();
		gAcctFocus = kFocusNone;
		gBottomDirty = true;
		return;
	}
	sbCloseSettings();
}
static void accountPrimaryAction()
{
	if (gAuth.signedIn()) return;
	bool pending = settingsAccountIsPending();
	if (pending)
	{
		if (gAuth.networkTrouble())
		{
			accountCancelIfPending();
			gAuth.startSignIn();
		}
		else accountCancelIfPending();
	}
	else gAuth.startSignIn();
	gAcctFocus = kFocusNone;
	gBottomDirty = true;
}
static std::string cleanDisplayUrl(const std::string& u)
{
	std::string s = u;
	size_t p = s.find("://");
	if (p != std::string::npos) s = s.substr(p + 3);
	if (s.compare(0, 4, "www.") == 0) s = s.substr(4);
	while (!s.empty() && s.back() == '/') s.pop_back();
	return s.empty() ? "google.com/device" : s;
}
static bool updateCanInstall()
{
	UpdateService::State st = gUpdater.state();
	if (st == UpdateService::State::Available) return true;
	if (st == UpdateService::State::Failed)
	{
		std::string av = gUpdater.availableVersion();
		return !av.empty() && UpdateService::compareVersions(av, BT_VERSION) > 0;
	}
	return false;
}
static void updateTriggerAction(setui::UpdateAction action)
{
	UpdateService::State st = gUpdater.state();
	if (action == setui::UACT_CHECK || action == setui::UACT_RETRY_CHECK)
	{
		if (setui::updateCheckAllowed(st)) gUpdater.check();
	}
	else if (action == setui::UACT_DOWNLOAD || action == setui::UACT_RETRY_DOWNLOAD)
	{
		if (st == UpdateService::State::Available || (st == UpdateService::State::Failed && updateCanInstall()))
			gUpdater.download();
	}
	else if (action == setui::UACT_RESTART)
	{
		if (st == UpdateService::State::Ready)
		{
			btLog("update: restart requested for v%s", gUpdater.availableVersion().c_str());
			gExitCode = UpdateService::kRestartCode;
			gQuit = true;
		}
	}
	gBottomDirty = true;
}

// ---------- Settings pages ----------
static void drawSettingsChrome(bool backFocused)
{
	drawSettingsBackButton(backFocused, HA_SB_BACK);
	drawSpecText(gFDetailsTitle, "Settings", 144, 80, C_P_TEXT);
}
// Shared compact bottom-dock height used by Settings and the video player (matches the home dock:
// legacy home dock is 54 logical px tall = 86 px at the RG DS Plus 1.6x scale).
static int compactDockTopPx()
{
	return 768 - (int)lround(54.0 * (double)gUiScale);
}
static int compactDockHeightPx()
{
	return 768 - compactDockTopPx();
}
static void drawSettingsTabs()
{
	const int top = setui::kTabBarY;
	const int h = setui::kTabBarH;
	fillSpecRoundRect(setui::kTabBarX, top, setui::kTabBarW, h, 0, C_P_NAV);
	const int n = setui::kTabCount;
	int widths[n];
	int total = 0;
	for (int i = 0; i < n; i++)
	{
		widths[i] = specTextWidthPx(gFPlayerLabelBold, setui::tabName(i));
		total += widths[i];
	}
	double gap = (double)(setui::kTabBarW - total) / (double)(n + 1);
	double x = gap;
	int cy = top + setui::kTabActiveBarH + (h - setui::kTabActiveBarH) / 2;
	for (int i = 0; i < n; i++)
	{
		bool active = i == gSettingsTab;
		int cx = (int)lround(x + widths[i] * 0.5);
		if (active)
			fillSpecRoundRect(cx - setui::kTabActiveBarW / 2, top,
			                  setui::kTabActiveBarW, setui::kTabActiveBarH, 3, C_P_YELLOW);
		drawSpecTextCenteredMid(active ? gFPlayerLabelBold : gFPlayerLabel, setui::tabName(i), cx, cy,
		                        active ? C_P_TEXT : C_P_SECONDARY);
		specHit(setui::tabLeftX(i), top, setui::tabRightX(i) - setui::tabLeftX(i), h, HA_SETTINGS_TAB, i);
		x += widths[i] + gap;
	}
}
static void drawSponsorBlockPage()
{
	drawSettingsChrome(gSbFocus == -1);
	bool on = gSbPrefEnabled;
	drawSettingsToggleRowSpec(32, 128, 960, 104, "Skip segments", "Jumps past parts marked by the community",
	                          on, gSbFocus == 0, false, HA_SB_MASTER, 0, 52, 86);
	static const char* const descs[SB_CAT_COUNT] = {
		"Paid ads and promotions", "Own merch, donations, plugs", "Like and subscribe reminders",
		"Opening animations", "End cards and credits", "Recaps and previews", "Off-topic jokes and tangents"
	};
	for (int slot = 0; slot < 8; slot++)
	{
		int col = slot % 2, row = slot / 2;
		int x = 32 + col * 486, y = 246 + row * 106;
		int cat = setui::sbGridCategory(slot);
		if (cat < 0)
		{
			drawSpecText(gFPlayerLabel, "Data: sponsor.ajay.app", x + 24, y + 48, C_P_SECONDARY);
			drawSpecText(gFPlayerLabel, "Licence: CC BY-NC-SA 4.0", x + 24, y + 82, C_P_SECONDARY);
			continue;
		}
		bool focused = gSbFocus == cat + 1;
		drawSettingsToggleRowSpec(x, y, 474, 98, kSbCatNames[cat], descs[cat],
		                          (gSbPrefMask & (1u << cat)) != 0, focused, !on,
		                          HA_SB_CAT, cat, 50, 86);
	}
}
static void drawFeaturesPage()
{
	drawSettingsChrome(gFeatFocus == -1);
	static const char* const descs[3] = {
		"Shows community dislike counts on videos",
		"Uses community-voted titles where available",
		"Removes Shorts from your feeds"
	};
	for (int i = 0; i < 3; i++)
	{
		drawSettingsToggleRowSpec(32, 128 + i * 134, 960, 120, kFeatureNames[i], descs[i],
		                          featurePrefVal(i), gFeatFocus == i, false,
		                          HA_SETTINGS_FEAT, i, 48, 84);
	}
	int nc = (int)gBlockedChannels.size(), nt = (int)gBlockedTopics.size();
	std::string blockedDesc;
	if (nc == 0 && nt == 0)
		blockedDesc = "Hide channels and topics from Home and Search";
	else
	{
		if (nc > 0) blockedDesc = std::to_string(nc) + (nc == 1 ? " channel" : " channels");
		if (nt > 0)
		{
			if (!blockedDesc.empty()) blockedDesc += ", ";
			blockedDesc += std::to_string(nt) + (nt == 1 ? " topic" : " topics");
		}
		blockedDesc += " blocked";
	}
	drawSettingsChevronRowSpec(32, 128 + 3 * 134, 960, 120, "Blocked channels & topics", blockedDesc,
	                           gFeatFocus == 3, HA_SETTINGS_BLOCKED, 0, 48, 84);
}

static void drawBlockedPage()
{
	drawSettingsBackButton(gBlockedFocus == -1, HA_SB_BACK);
	drawSpecText(gFDetailsTitle, "Blocked channels & topics", 144, 78, C_P_TEXT);
	drawSpecText(gFPlayerLabel, "Hidden from Home, feeds, search and related videos", 144, 108, C_P_SECONDARY);
	const int tabY = 122, tabH = 56;
	fillSpecRoundRect(32, tabY, 960, tabH, 28, C_P_PANEL);
	for (int i = 0; i < 2; i++)
	{
		bool active = gBlockedTab == i;
		int tx = 36 + i * 480, tw = 472;
		if (active) fillSpecRoundRect(tx, tabY + 4, tw, tabH - 8, 24, C_P_YELLOW);
		const char* label = i == BLOCKED_TAB_CHANNELS ? "Channels" : "Topics";
		drawSpecTextCenteredMid(active ? gFPlayerLabelBold : gFPlayerLabel, label, tx + tw / 2, tabY + tabH / 2,
		                        active ? C_P_DARK : C_P_SECONDARY);
		specHit(32 + i * 480, tabY, 480, tabH, HA_BLOCKED_TAB, i);
	}
	if (gBlockedTab == BLOCKED_TAB_CHANNELS)
	{
		int n = (int)gBlockedChannels.size();
		if (gBlockedFocus == kBlockedFocusTopicAdd) gBlockedFocus = kFocusNone;
		if (n == 0)
		{
			if (gBlockedFocus >= 0) gBlockedFocus = kFocusNone;
			drawSettingsCardSpec(32, 192, 960, 242, 24, C_P_PANEL, false);
			fillSpecCircle(512, 270, 42, C_D_ROW);
			drawSpecIconCentered(IC_BAN, 512, 270, 40, C_P_SECONDARY);
			drawSpecTextCentered(gFDetailsModalTitle, "No blocked channels", 512, 354, C_P_TEXT);
			drawSpecTextCentered(gFPlayerLabel, "Open a channel and use the 3-dot menu to block it.", 512, 394, C_P_SECONDARY);
			drawHints({"D-pad: select   Left/Right: tabs   B: back", "Touch: tabs or Back   SELECT: quit"});
			return;
		}
		if (gBlockedFocus >= n) gBlockedFocus = n - 1;
		if (gBlockedFocus >= 0)
		{
			if (gBlockedFocus < gBlockedScrollRow) gBlockedScrollRow = gBlockedFocus;
			if (gBlockedFocus >= gBlockedScrollRow + 5) gBlockedScrollRow = gBlockedFocus - 4;
		}
		gBlockedScrollRow = std::max(0, std::min(std::max(0, n - 5), gBlockedScrollRow));
		for (int row = 0; row < 5; row++)
		{
			int idx = gBlockedScrollRow + row;
			if (idx >= n) break;
			int y = 192 + row * 96;
			bool focused = gBlockedFocus == idx;
			drawSettingsCardSpec(32, y, 960, 88, 20, C_P_PANEL, focused);
			const auto& b = gBlockedChannels[(size_t)idx];
			drawSpecText(gFPlayerValue, fitHead(gFPlayerValue, b.title.empty() ? b.channelId : b.title, PX(680)),
			             64, y + 38, C_P_TEXT);
			drawSpecText(gFPlayerLabel, "Hidden from Home, feeds, search and related", 64, y + 68, C_P_SECONDARY);
			fillSpecRoundRect(780, y + 17, 180, 54, 18, C_D_ROW);
			drawSpecTextCenteredMid(gFPlayerLabelBold, "Unblock", 870, y + 44, C_P_TEXT);
			specHit(32, y, 960, 88, HA_BLOCKED_UNBLOCK, idx);
		}
		drawHints({"D-pad: select   Left/Right: tabs   A: unblock   B: back",
		           "Touch: tabs, Unblock or Back   SELECT: quit"});
		return;
	}
	int n = (int)gBlockedTopics.size();
	bool addFocused = gBlockedFocus == kBlockedFocusTopicAdd;
	drawSettingsCardSpec(32, 192, 960, 76, 20, C_P_PANEL, addFocused);
	fillSpecCircle(76, 230, 22, C_P_YELLOW);
	drawSpecIconCentered(IC_PLUS, 76, 230, 24, C_P_DARK);
	drawSpecText(gFPlayerValue, "Add topic or keyword", 116, 192 + 34, C_P_TEXT);
	drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, "Blocks related videos, channels and search results", PX(760)),
	             116, 192 + 62, C_P_SECONDARY);
	drawSpecTextRightMid(gFPlayerLabelBold, "Add", 956, 230, C_P_YELLOW);
	specHit(32, 192, 960, 76, HA_BLOCKED_TOPIC_ADD);
	if (gBlockedFocus >= n) gBlockedFocus = n > 0 ? n - 1 : kBlockedFocusTopicAdd;
	if (n == 0)
	{
		drawSettingsCardSpec(32, 288, 960, 180, 24, C_P_PANEL, false);
		fillSpecCircle(512, 336, 34, C_D_ROW);
		drawSpecIconCentered(IC_BAN, 512, 336, 30, C_P_SECONDARY);
		drawSpecTextCentered(gFDetailsModalTitle, "No blocked topics", 512, 408, C_P_TEXT);
		drawSpecTextCentered(gFPlayerLabel, "Type a keyword to hide related videos, channels and search results.", 512, 442,
		                     C_P_SECONDARY);
		drawHints({"D-pad: select   Left/Right: tabs   A: add topic   B: back",
		           "Touch: tabs, Add topic or Back   SELECT: quit"});
		return;
	}
	if (gBlockedFocus >= 0)
	{
		if (gBlockedFocus < gBlockedScrollRow) gBlockedScrollRow = gBlockedFocus;
		if (gBlockedFocus >= gBlockedScrollRow + 5) gBlockedScrollRow = gBlockedFocus - 4;
	}
	gBlockedScrollRow = std::max(0, std::min(std::max(0, n - 5), gBlockedScrollRow));
	for (int row = 0; row < 5; row++)
	{
		int idx = gBlockedScrollRow + row;
		if (idx >= n) break;
		int y = 280 + row * 92;
		bool focused = gBlockedFocus == idx;
		drawSettingsCardSpec(32, y, 960, 84, 20, C_P_PANEL, focused);
		const auto& kw = gBlockedTopics[(size_t)idx].keyword;
		drawSpecText(gFPlayerValue, fitHead(gFPlayerValue, kw, PX(680)), 64, y + 36, C_P_TEXT);
		drawSpecText(gFPlayerLabel, "Hidden from Home, feeds, search and related", 64, y + 66, C_P_SECONDARY);
		fillSpecRoundRect(780, y + 16, 180, 52, 18, C_D_ROW);
		drawSpecTextCenteredMid(gFPlayerLabelBold, "Remove", 870, y + 42, C_P_TEXT);
		specHit(32, y, 960, 84, HA_BLOCKED_TOPIC_REMOVE, idx);
	}
	drawHints({"D-pad: select   Left/Right: tabs   A: add/remove   B: back",
	           "Touch: tabs, Add topic, Remove or Back   SELECT: quit"});
}

static void drawBlockedTopicInput()
{
	gHits.clear();
	const int fieldX = 20, fieldY = 20, fieldW = 800, fieldH = 80;
	bool hasClear = !gBlockedTopicDraft.empty();
	bool fieldFocus = gSearchTypingFocusVisible && searchui::typingFieldFocused(gSearchTypingFocus);
	bool clearFocus = gSearchTypingFocusVisible && searchui::typingClearFocused(gSearchTypingFocus, hasClear);
	if (fieldFocus) drawSettingsFocusHalo(fieldX, fieldY, fieldW, fieldH, searchui::kFieldRadius);
	fillSpecRoundRect(fieldX, fieldY, fieldW, fieldH, searchui::kFieldRadius, C_SEARCH_SURFACE);
	int cy = fieldY + fieldH / 2;
	drawSpecIconCentered(IC_BAN, fieldX + 44, cy, 30, C_SEARCH_SECONDARY);
	int clearBoxX = fieldX + fieldW - 28 - searchui::kClearBox;
	int textX = fieldX + 80;
	int maxTextPx = std::max(40, clearBoxX - 12 - textX - searchui::kCaretW - 4);
	std::string shown;
	if (!gBlockedTopicDraft.empty())
		shown = searchui::fitTailQuery(gBlockedTopicDraft, PX(maxTextPx),
		                               [&](const std::string& t) { return textWidth(gFSearchField, t); });
	if (!shown.empty())
		drawSpecTextLeftMid(gFSearchField, shown, textX, cy, C_SEARCH_TEXT);
	else
		drawSpecTextLeftMid(gFSearchField, "Type a topic or keyword", textX, cy, C_SEARCH_SECONDARY);
	int tw = shown.empty() ? 0 : specTextWidthPx(gFSearchField, shown);
	int caretX = textX + tw + 4;
	int maxCaretX = clearBoxX - 12 - searchui::kCaretW;
	if (caretX > maxCaretX) caretX = maxCaretX;
	fillSpecRoundRect(caretX, cy - searchui::kCaretH / 2, searchui::kCaretW, searchui::kCaretH, 1, C_SEARCH_ACCENT);
	if (hasClear)
	{
		int boxY = cy - searchui::kClearBox / 2;
		if (clearFocus)
		{
			drawSettingsFocusHalo(clearBoxX, boxY, searchui::kClearBox, searchui::kClearBox, searchui::kClearRadius);
			fillSpecRoundRect(clearBoxX, boxY, searchui::kClearBox, searchui::kClearBox, searchui::kClearRadius,
			                  C_SEARCH_SURFACE);
		}
		drawSpecIconCentered(IC_CLOSE, clearBoxX + searchui::kClearBox / 2, cy, SEARCH_CLEAR_ICON_PX,
		                     C_SEARCH_SECONDARY);
	}
	specHit(fieldX, fieldY, fieldW, fieldH, HA_BLOCKED_TOPIC_FIELD);
	if (hasClear)
		specHit(clearBoxX, cy - searchui::kClearBox / 2, searchui::kClearBox, searchui::kClearBox, HA_BLOCKED_TOPIC_CLEAR);
	fillSpecRoundRect(836, 20, 168, 80, 20, C_P_PANEL);
	drawSpecTextCenteredMid(gFPlayerValue, "Cancel", 920, 60, C_P_TEXT);
	specHit(836, 20, 168, 80, HA_BLOCKED_TOPIC_CANCEL);
	drawSearchKeyboard("Add");
	if (!gBlockedTopicNotice.empty())
		drawSpecTextCenteredMid(gFBadge, fitHead(gFBadge, gBlockedTopicNotice, PX(searchui::kContentW)), 512, 755, C_RED);
	drawHints({"D-pad: move   A: type/select   B: cancel   Y: delete   X: Shift   START: add",
	           "Touch: keys, clear, Add, Cancel   SELECT: quit"});
}
static void setBlockedTab(int tab)
{
	tab = tab == BLOCKED_TAB_TOPICS ? BLOCKED_TAB_TOPICS : BLOCKED_TAB_CHANNELS;
	if (tab == gBlockedTab) return;
	gBlockedTab = tab;
	gBlockedFocus = kFocusNone;
	gBlockedScrollRow = 0;
	gBlockedTopicNotice.clear();
	btLog("ui: blocked tab %s", tab == BLOCKED_TAB_TOPICS ? "topics" : "channels");
	gBottomDirty = true;
}

static void openBlockedTopicInput()
{
	gBlockedTab = BLOCKED_TAB_TOPICS;
	gBlockedTopicInput = true;
	gBlockedTopicDraft.clear();
	gBlockedTopicNotice.clear();
	gSettingsMsg.clear();
	gSettingsMsgUntil = 0;
	gSelKey = searchui::kKeyDefault;
	gKbdLayer = 0;
	gSearchTypingFocus = searchui::TypingFocus::Key;
	gSearchTypingFocusVisible = true;
	btLog("ui: topic input open");
	gBottomDirty = true;
}

static void closeBlockedTopicInput()
{
	if (!gBlockedTopicInput) return;
	gBlockedTopicInput = false;
	gBlockedTopicDraft.clear();
	gBlockedTopicNotice.clear();
	gSearchTypingFocusVisible = false;
	gBlockedTab = BLOCKED_TAB_TOPICS;
	btLog("ui: topic input closed");
	gBottomDirty = true;
}

static void commitBlockedTopicDraft()
{
	std::string clean = blockedtopics::normalizeKeyword(gBlockedTopicDraft);
	std::string key = blockedtopics::keywordKey(clean);
	if (key.empty())
	{
		gBlockedTopicNotice = "Enter a topic or keyword";
		gBottomDirty = true;
		return;
	}
	for (const auto& t : gBlockedTopics)
	{
		if (blockedtopics::keywordKey(t.keyword) == key)
		{
			gBlockedTopicNotice = "Topic is already blocked";
			gBottomDirty = true;
			return;
		}
	}
	if (!gProfile.setTopicBlocked(clean, true))
	{
		gBlockedTopicNotice = "Could not block topic";
		gBottomDirty = true;
		return;
	}
	syncBlockedChannels();
	filterVisibleListsForBlocked();
	int idx = -1;
	for (size_t i = 0; i < gBlockedTopics.size(); i++)
		if (blockedtopics::keywordKey(gBlockedTopics[i].keyword) == key) { idx = (int)i; break; }
	btLog("ui: topic blocked %s", clean.c_str());
	settingsSetMessage("Blocked topic: " + clean);
	gBlockedTopicInput = false;
	gBlockedTopicDraft.clear();
	gBlockedTopicNotice.clear();
	gSearchTypingFocusVisible = false;
	gBlockedTab = BLOCKED_TAB_TOPICS;
	gBlockedFocus = idx >= 0 ? idx : kBlockedFocusTopicAdd;
	gBottomDirty = true;
}

static void removeBlockedTopicAt(int idx)
{
	if (idx < 0 || idx >= (int)gBlockedTopics.size()) return;
	std::string kw = gBlockedTopics[(size_t)idx].keyword;
	std::string key = blockedtopics::keywordKey(kw);
	if (!gProfile.setTopicBlocked(kw, false)) return;
	syncBlockedChannels();
	filterVisibleListsForBlocked();
	if (!gSearchBlockedTopic.empty() && blockedtopics::keywordKey(gSearchBlockedTopic) == key)
		gSearchBlockedTopic.clear();
	btLog("ui: topic unblocked %s", kw.c_str());
	settingsSetMessage("Unblocked topic: " + kw);
	if (gBlockedFocus > idx) gBlockedFocus--;
	if (gBlockedFocus >= (int)gBlockedTopics.size())
		gBlockedFocus = gBlockedTopics.empty() ? kBlockedFocusTopicAdd : (int)gBlockedTopics.size() - 1;
	if (gBlockedFocus >= 0 && gBlockedFocus < gBlockedScrollRow) gBlockedScrollRow = gBlockedFocus;
	gBottomDirty = true;
}

static void settingsBlockedTopicInputPress(int b)
{
	if (b == LB_LEFT) moveSearchTypingFocus(searchui::NavDir::Left);
	else if (b == LB_RIGHT) moveSearchTypingFocus(searchui::NavDir::Right);
	else if (b == LB_UP) moveSearchTypingFocus(searchui::NavDir::Up);
	else if (b == LB_DOWN) moveSearchTypingFocus(searchui::NavDir::Down);
	else if (b == LB_A)
	{
		if (gSearchTypingFocus == searchui::TypingFocus::Key) activateKey(gSelKey);
		else if (gSearchTypingFocus == searchui::TypingFocus::Clear)
		{
			gBlockedTopicDraft.clear();
			gBlockedTopicNotice.clear();
			gSearchTypingFocus = searchui::TypingFocus::Field;
		}
		else commitBlockedTopicDraft();
	}
	else if (b == LB_B) closeBlockedTopicInput();
	else if (b == LB_X)
	{
		gKbdLayer = searchui::toggleShift(gKbdLayer);
		gBottomDirty = true;
	}
	else if (b == LB_Y)
	{
		strBackspace(gBlockedTopicDraft);
		gBlockedTopicNotice.clear();
		if (gBlockedTopicDraft.empty() && gSearchTypingFocus == searchui::TypingFocus::Clear)
			gSearchTypingFocus = searchui::TypingFocus::Field;
		gBottomDirty = true;
	}
	else if (b == LB_START) commitBlockedTopicDraft();
}

static std::string settingsAccountError()
{
	std::string raw = gAuth.error();
	if (!raw.empty() && getenv("BT_DEBUG"))
	{
		static std::string lastLogged;
		if (raw != lastLogged)
		{
			lastLogged = raw;
			btLog("settings: sign-in error (%s)", raw.c_str());
		}
	}
	return setui::accountErrorMessage(raw);
}
static void drawAccountSignedOut(const std::string& errText)
{
	drawSettingsCardSpec(32, 128, 960, 136, 20, C_P_PANEL, false);
	fillSpecCircle(92, 196, 44, C_D_ROW);
	drawSpecIconCentered(IC_YOU, 92, 196, 46, C_P_TEXT);
	drawSpecText(gFDetailsModalTitle, "Not signed in", 160, 194, C_P_TEXT);
	drawSpecText(gFPlayerLabel, "Sign in to personalise Home and You", 160, 232, C_P_SECONDARY);
	fillSpecRoundBorder(32, 276, 960, 196, 20, C_SET_WARN_BORDER, C_SET_WARN_BG, 2);
	drawSpecText(gFPlayerValue, "Before you sign in", 64, 324, C_SET_ERROR);
	static const char* const warn =
		"This is an unofficial client. YouTube and Google do not sanction this sign-in and your account "
		"could face restrictions. Sign in only if you accept that risk. Sign out at any time or revoke "
		"access at myaccount.google.com/security.";
	auto lines = wrapText(gFDetailsSize, warn, PX(896));
	for (size_t i = 0; i < lines.size() && i < 4; i++)
		drawSpecText(gFDetailsSize, lines[i], 64, 362 + (int)i * 30, C_P_TEXT);
	drawSettingsButtonSpec(32, 496, 960, 104, errText.empty() ? "Sign in with Google" : "Try again",
	                       C_P_YELLOW, C_P_DARK, gAcctFocus == 0, "", HA_ACCOUNT_PRIMARY, 0, gFDetailsModalTitle);
	if (!errText.empty())
		drawSpecTextCentered(gFDetailsSize, fitHead(gFDetailsSize, errText, PX(944)), 512, 650, C_SET_ERROR);
	else
		drawSpecTextCentered(gFDetailsSize, "Browsing works without an account.", 512, 650, C_P_SECONDARY);
}
static void drawAccountSigningIn(const setui::AccountUi& ui)
{
	std::string code = gAuth.userCode();
	std::string url = cleanDisplayUrl(gAuth.verificationUrl());
	drawSettingsCardSpec(32, 128, 960, 140, 20, C_P_PANEL, false);
	drawSpecText(gFDetailsSize, "1. Open this page on your phone or computer", 64, 178, C_P_SECONDARY);
	drawSpecText(gFPlayerTitle, fitHead(gFPlayerTitle, url, PX(896)), 64, 240, C_P_TEXT);
	fillSpecRoundBorder(32, 280, 960, 184, 20, C_P_TEXT, C_P_PANEL, 2);
	drawSpecText(gFDetailsSize, "2. Enter this one-time code", 64, 330, C_P_SECONDARY);
	if (code.empty())
		drawSpecText(gFPlayerTitle, "Getting your code...", 64, 432, C_P_SECONDARY);
	else
		drawSpecText(gFSettingsCode, fitHead(gFSettingsCode, code, PX(896)), 64, 444, C_P_YELLOW);
	drawSpecText(gFPlayerBodyBold, "3. Approve access for YouTube. This page then updates by itself.", 32, 512, C_P_TEXT);
	if (ui.networkWarning)
		drawSpecText(gFDetailsSize, fitHead(gFDetailsSize, setui::accountNetworkWarningText(), PX(960)), 32, 550, C_SET_ERROR);
	else
		drawSpecText(gFDetailsSize, "Enter your password on Google's page only, never in BananaTube.", 32, 550, C_P_SECONDARY);
	drawSettingsButtonSpec(32, 572, 960, 86, ui.showRetry ? "Try again" : "Cancel sign-in",
	                       C_P_SHEET_BTN, C_P_TEXT, gAcctFocus == 0, "", HA_ACCOUNT_PRIMARY, 0, gFDetailsChannel);
}
static void drawAccountSignedIn()
{
	drawSettingsCardSpec(32, 128, 960, 152, 20, C_P_PANEL, false);
	fillSpecCircle(92, 204, 44, C_D_ROW);
	drawSpecIconCentered(IC_YOU, 92, 204, 46, C_P_TEXT);
	std::string name = gAuth.accountName().empty() ? "Google account" : gAuth.accountName();
	drawSpecText(gFDetailsModalTitle, fitHead(gFDetailsModalTitle, name, PX(560)), 164, 198, C_P_TEXT);
	drawSpecText(gFPlayerLabel, "Signed in with Google", 164, 238, C_P_SECONDARY);
	drawSettingsButtonSpec(772, 162, 196, 84, "Sign out", C_P_SHEET_BTN, C_SET_ERROR,
	                       gAcctFocus == 0, "", HA_ACCOUNT_SIGNOUT_OPEN, 0, gFDetailsChannel);
	drawSettingsToggleRowSpec(32, 292, 960, 170, "Save watch history",
	                          "Sends playback progress to YouTube so Home learns",
	                          gPrefHistorySync, gAcctFocus == 1, false,
	                          HA_SETTINGS_FEAT, 3, 72, 114);
	drawSettingsChevronRowSpec(32, 474, 960, 170, "Privacy and access",
	                           "Unofficial client, stored sign-in, how to revoke access",
	                           gAcctFocus == 2, HA_ACCOUNT_PRIVACY, 0, 72, 114);
}
static void drawAccountPage()
{
	drawSettingsChrome(gAcctFocus == -1);
	setui::AccountUi ui = setui::accountUi(gAuth.status(), gAuth.signedIn(), gAuth.networkTrouble());
	if (ui.view == setui::ACCT_SIGNED_IN) drawAccountSignedIn();
	else if (ui.view == setui::ACCT_REQUESTING || ui.view == setui::ACCT_ENTER_CODE) drawAccountSigningIn(ui);
	else drawAccountSignedOut(ui.view == setui::ACCT_ERROR ? settingsAccountError() : std::string());
}
static void drawUpdateStatusIcon(int cx, int cy, int kind, SDL_Color col)
{
	fillSpecCircle(cx, cy, 46, C_D_ROW);
	if (kind == 1) drawSpecIconCentered(IC_CHECK, cx, cy, 48, col);
	else if (kind == 2) drawSpecTextCenteredMid(gFDetailsModalTitle, "!", cx, cy, col);
	else drawSpecIconCentered(IC_DOWNLOAD, cx, cy, 44, col);
}
static void drawUpdatesPage()
{
	drawSettingsChrome(gUpdateFocus == -1);
	UpdateService::State st = gUpdater.state();
	std::string avail = gUpdater.availableVersion();
	std::string notes = gUpdater.notes();
	std::string msg = gUpdater.message();
	setui::UpdateLayout ui = setui::updateLayout(st, !avail.empty(), !notes.empty());
	const bool hasNews = ui.showWhatsNew;
	const int statusY = 128;
	const int statusH = hasNews ? 190 : 210;
	const int statusMid = statusY + statusH / 2;
	const int actionY = hasNews ? 334 : 354;
	const int actionH = hasNews ? 110 : 122;
	const int aboutY = hasNews ? 460 : 492;
	const int aboutH = hasNews ? 92 : 172;
	drawSettingsCardSpec(32, statusY, 960, statusH, 20, C_P_PANEL, false);
	if (st == UpdateService::State::Downloading)
	{
		int pct = std::max(0, std::min(100, gUpdater.progress()));
		drawUpdateStatusIcon(112, statusMid, 0, C_P_YELLOW);
		drawSpecText(gFDetailsModalTitle, "Downloading update", 188, statusMid - 27, C_P_TEXT);
		std::string pctText = std::to_string(pct) + "%";
		drawSpecTextRight(gFDetailsModalTitle, pctText, 960, statusMid - 27, C_P_TEXT);
		fillSpecRoundRect(188, statusMid + 5, 772, 14, 7, C_D_PILL);
		if (pct > 0)
		{
			int fw = std::max(14, (int)lround(772.0 * pct / 100.0));
			fillSpecRoundRect(188, statusMid + 5, fw, 14, 7, C_P_YELLOW);
		}
		std::string detail = "Installed " + std::string(BT_VERSION);
		if (!avail.empty()) detail += ", latest " + avail;
		drawSpecText(gFDetailsSize, detail, 188, statusMid + 67, C_P_SECONDARY);
	}
	else
	{
		std::string title, detail;
		SDL_Color titleCol = C_P_TEXT;
		int iconKind = 0;
		SDL_Color iconCol = C_P_YELLOW;
		switch (st)
		{
		case UpdateService::State::Idle:
			title = "Software update"; detail = "Installed " + std::string(BT_VERSION); break;
		case UpdateService::State::Checking:
			title = "Checking for updates"; detail = "Installed " + std::string(BT_VERSION); break;
		case UpdateService::State::UpToDate:
			title = "BananaTube is up to date"; detail = "Version " + std::string(BT_VERSION); iconKind = 1; break;
		case UpdateService::State::Available:
			title = "Update available";
			detail = "Installed " + std::string(BT_VERSION) + ", latest " + avail;
			break;
		case UpdateService::State::Ready:
			title = "Update downloaded and verified";
			detail = avail.empty() ? "Restart BananaTube to finish installing"
			                       : ("BananaTube restarts, installs " + avail + " and reopens");
			iconKind = 1; break;
		case UpdateService::State::Failed:
			title = setui::updateErrorTitle(msg);
			detail = setui::updateErrorDetail(msg, BT_VERSION);
			titleCol = C_SET_ERROR; iconKind = 2; iconCol = C_SET_ERROR; break;
		default: break;
		}
		drawUpdateStatusIcon(112, statusMid, iconKind, iconCol);
		drawSpecText(gFDetailsModalTitle, fitHead(gFDetailsModalTitle, title, PX(744)), 188, statusMid - 11, titleCol);
		drawSpecText(gFDetailsSize, fitHead(gFDetailsSize, detail, PX(744)), 188, statusMid + 33, C_P_SECONDARY);
	}
	if (st == UpdateService::State::Downloading)
	{
		drawSpecTextCenteredMid(gFPlayerBody, "Keep the handheld on and connected to Wi-Fi.", 512, actionY + actionH / 2, C_P_TEXT);
	}
	else if (ui.twoButtons)
	{
		bool lf = gUpdateFocus == 0, rf = gUpdateFocus == 1;
		drawSettingsButtonSpec(32, actionY, 312, actionH, ui.leftLabel, C_D_ROW, C_P_TEXT, lf, "",
		                       ui.leftEnabled ? HA_UPDATE_CHECK : 0, 0, gFPlayerValue);
		drawSettingsButtonSpec(356, actionY, 636, actionH, ui.rightLabel, C_P_YELLOW, C_P_DARK, rf, "",
		                       ui.rightEnabled ? HA_UPDATE_INSTALL : 0, 0, gFPlayerValue);
	}
	else
	{
		SDL_Color bg = ui.singlePrimary ? C_P_YELLOW : C_D_ROW;
		SDL_Color fg = ui.singlePrimary ? C_P_DARK : (ui.singleEnabled ? C_P_TEXT : C_SET_DIM);
		int action = 0;
		if (ui.singleEnabled)
		{
			if (ui.singleAction == setui::UACT_CHECK || ui.singleAction == setui::UACT_RETRY_CHECK) action = HA_UPDATE_CHECK;
			else if (ui.singleAction == setui::UACT_DOWNLOAD || ui.singleAction == setui::UACT_RETRY_DOWNLOAD) action = HA_UPDATE_INSTALL;
			else if (ui.singleAction == setui::UACT_RESTART) action = HA_UPDATE_RESTART;
		}
		drawSettingsButtonSpec(32, actionY, 960, actionH, ui.singleLabel, bg, fg, ui.singleEnabled && gUpdateFocus == 0,
		                       "", action, 0, gFPlayerValue);
	}
	drawSettingsChevronRowSpec(32, aboutY, 960, aboutH, "About updates", "Source, verification and requirements",
	                           gUpdateFocus == 2, HA_UPDATE_ABOUT, 0, hasNews ? 48 : 76, hasNews ? 80 : 116);
	if (hasNews)
	{
		bool focused = gUpdateFocus == 3;
		drawSettingsCardSpec(32, 568, 960, 96, 20, C_P_PANEL, focused);
		drawSpecTextLeftMid(gFPlayerValue, setui::whatsNewTitle(avail), 64, 568 + 48, C_P_TEXT);
		drawSpecIconCentered(IC_CHEVRON, 32 + 960 - 42, 568 + 48, 32, C_P_SECONDARY);
		specHit(32, 568, 960, 96, HA_UPDATE_NOTES, 0);
	}
}
static void drawKidsPage()
{
	drawSettingsChrome(gKidsFocus == -1);
	drawSettingsToggleRowSpec(32, 128, 960, 112, "Kids mode",
	                          "Trusted kids channels only. Hides Shorts, Subs, comments and history.",
	                          gKidsMode, gKidsFocus == 0, false, HA_KIDS_TOGGLE, 0, 48, 84);
	drawSpecText(gFPlayerLabel, "Content level", 32, 276, C_P_SECONDARY);
	for (int i = 0; i < 3; i++)
	{
		int x = 32 + i * 324;
		bool sel = gPrefKidsLevel == i;
		bool focused = gKidsFocus == 1 + i;
		if (focused) drawSettingsFocusHalo(x, 286, 312, 96, 20);
		fillSpecRoundRect(x, 286, 312, 96, 20, sel ? C_P_YELLOW : C_P_PANEL);
		drawSpecTextCenteredMid(gFPlayerValue, kKidsLevelNames[i], x + 156, 286 + 48 + 1, sel ? C_P_DARK : C_P_TEXT);
		specHit(x, 286, 312, 96, HA_KIDS_LEVEL, i);
	}
	drawSettingsToggleRowSpec(32, 396, 474, 124, "Allow search", "Kids content only",
	                          gPrefKidsSearch, gKidsFocus == 4, false, HA_KIDS_SEARCH, 0, 58, 94);
	kidsEnsureCategorySelection(gPrefKidsLevel);
	std::string catDesc = std::to_string(kidsSelectedCategoryCount(gPrefKidsLevel)) + " on Home";
	drawSettingsChevronRowSpec(518, 396, 474, 124, "Home categories", catDesc,
	                           gKidsFocus == 5, HA_KIDS_CATEGORIES, 0, 58, 94);
	std::string pinDesc = kidsPinConfigured() ? "On. Change or remove" : "Off. Tap to set";
	drawSettingsChevronRowSpec(32, 536, 474, 124, "Parent PIN", pinDesc,
	                           gKidsFocus == 6, HA_KIDS_PIN_CHANGE, 0, 58, 94);
	drawSettingsChevronRowSpec(518, 536, 474, 124, "Clear kids activity", "Resets Kids Home picks",
	                           gKidsFocus == 7, HA_KIDS_CLEAR_OPEN, 0, 58, 94);
}
static void drawSettingsSheetHeader(int sheet, const std::string& title, const std::string& subtitle)
{
	int top = setui::sheetTop(sheet);
	if (!setui::sheetIsConfirmation(sheet))
	{
		drawSettingsButtonSpec(setui::kSheetCloseX, top + setui::kSheetCloseYOffset,
		                       setui::kSheetCloseW, setui::kSheetCloseH, "Close", C_P_SHEET_BTN, C_P_TEXT,
		                       gSheetFocus == -1, "B", HA_ST_SHEET_CLOSE, 0, gFDetailsChannel);
	}
	drawSpecText(gFDetailsTitle, title, 32, top + 62, C_P_TEXT);
	if (!subtitle.empty())
		drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, subtitle, PX(620)), 32, top + 92, C_P_SECONDARY);
}
static void drawSettingsSheetConfirm(int sheet, const std::string& title, const std::string& sub1,
                                     const std::string& sub2, const char* actionLabel, int cancelAction, int confirmAction)
{
	int top = setui::sheetTop(sheet);
	drawSpecText(gFDetailsTitle, title, 32, top + 62, C_P_TEXT);
	drawSpecText(gFPlayerLabel, sub1, 32, top + 92, C_P_SECONDARY);
	if (!sub2.empty()) drawSpecText(gFPlayerLabel, sub2, 32, top + 120, C_P_SECONDARY);
	drawSettingsButtonSpec(32, 552, 468, 84, "Cancel", C_D_ROW, C_P_TEXT, gSheetFocus == 0, "B",
	                       cancelAction, 0, gFDetailsChannel);
	drawSettingsButtonSpec(520, 552, 472, 84, actionLabel, C_SET_DESTRUCTIVE, C_P_TEXT, gSheetFocus == 1, "",
	                       confirmAction, 0, gFDetailsChannel);
}
static void drawSettingsSheetOverlay()
{
	int sheet = gSettingsSheet;
	if (sheet == setui::SHEET_NONE) return;
	int top = setui::sheetTop(sheet);
	SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
	fillRect(0, 0, UI_W, UI_H, SDL_Color{0, 0, 0, 153});
	SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_NONE);
	SDL_Rect R = specRect(0, top, 1024, 768 - top + 48);
	drawRoundRectAA(R.x, R.y, R.w, R.h, std::max(2, PX(setui::kSheetRadius)), C_P_SHEET);
	gHits.clear();
	specHit(0, 0, 1024, 768, HA_ST_SHEET_BACKDROP);
	specHit(0, top, 1024, 768 - top, 0);
	if (sheet == setui::SHEET_SIGN_OUT)
	{
		drawSettingsSheetConfirm(sheet, "Sign out?", "Local likes and saves stay on this device", "",
		                         "Sign out", HA_ST_SHEET_SIGNOUT_CANCEL, HA_ST_SHEET_SIGNOUT_CONFIRM);
	}
	else if (sheet == setui::SHEET_KIDS_CLEAR)
	{
		drawSettingsSheetConfirm(sheet, "Clear kids activity?",
		                         "Clears Kids watch activity for all content levels, so Kids Home stops",
		                         "using what was watched before. Parent PIN and categories stay.",
		                         "Clear", HA_ST_SHEET_CLEAR_CANCEL, HA_ST_SHEET_CLEAR_CONFIRM);
	}
	else if (sheet == setui::SHEET_PRIVACY)
	{
		drawSettingsSheetHeader(sheet, "Privacy and access", "");
		static const char* const lines[] = {
			"BananaTube is an unofficial YouTube client.",
			"The sign-in token stays on this device in account.conf.",
			"BananaTube never writes the token to logs.",
			"Revoke access at myaccount.google.com/security,",
			"under third-party connections."
		};
		for (int i = 0; i < 5; i++)
			drawSpecText(gFPlayerBody, lines[i], 32, 300 + 150 + i * 45, C_P_TEXT);
	}
	else if (sheet == setui::SHEET_UPDATES_ABOUT)
	{
		drawSettingsSheetHeader(sheet, "About updates", "");
		static const char* const lines[] = {
			"Updates come from GitHub Releases.",
			"Each download is verified with SHA-256.",
			"Your account, settings, history and cache stay in place.",
			"Wi-Fi is required. Keep the handheld on while downloading."
		};
		for (int i = 0; i < 4; i++)
			drawSpecText(gFPlayerBody, lines[i], 32, 300 + 150 + i * 45, C_P_TEXT);
	}
	else if (sheet == setui::SHEET_UPDATES_NOTES)
	{
		std::string avail = gUpdater.availableVersion();
		drawSettingsSheetHeader(sheet, setui::whatsNewTitle(avail), "");
		std::string notes = gUpdater.notes();
		if (notes.empty()) notes = "No release notes were provided for this update.";
		auto lines = wrapText(gFPlayerBody, notes, PX(944));
		int lineH = 40;
		int areaTop = 440, areaBottom = 730;
		gSheetMaxScroll = std::max(0, (int)lines.size() * lineH - (areaBottom - areaTop));
		if (gSheetScroll > gSheetMaxScroll) gSheetScroll = gSheetMaxScroll;
		if (gSheetScroll < 0) gSheetScroll = 0;
		SDL_Rect clip{0, PX(areaTop), UI_W, PX(areaBottom) - PX(areaTop)};
		SDL_RenderSetClipRect(gRen, &clip);
		for (size_t i = 0; i < lines.size(); i++)
		{
			int by = areaTop + 24 + (int)i * lineH - gSheetScroll;
			if (by >= areaTop && by <= areaBottom + 10)
				drawSpecText(gFPlayerBody, lines[i], 32, by, C_P_TEXT);
		}
		SDL_RenderSetClipRect(gRen, nullptr);
		specHit(0, areaTop, 1024, areaBottom - areaTop, HA_ST_SCROLL_DRAG, 0);
	}
	else if (sheet == setui::SHEET_KIDS_PIN)
	{
		drawSettingsSheetHeader(sheet, "Parent PIN", "Protects Settings and leaving Kids mode");
		for (int i = 0; i < 2; i++)
		{
			int y = top + 104 + i * 84;
			bool focused = gSheetFocus == i;
			drawSettingsCardSpec(32, y, 960, 76, 20, C_D_ROW, focused);
			const char* label = i == 0 ? "Change PIN" : "Remove PIN";
			bool blocked = i == 1 && gKidsMode;
			SDL_Color col = i == 0 ? C_P_TEXT : (blocked ? C_SET_DIM : C_SET_ERROR);
			drawSpecTextLeftMid(gFDetailsChannel, label, 64, y + 38, col);
			drawSpecIconCentered(IC_CHEVRON, 32 + 960 - 42, y + 38, 32, C_P_SECONDARY);
			specHit(32, y, 960, 76, i == 0 ? HA_ST_SHEET_CHANGE_PIN : HA_ST_SHEET_REMOVE_PIN, 0);
		}
	}
}

// ---------- Settings D-pad handlers ----------
static void settingsSponsorPress(int b)
{
	if (b == LB_B || b == LB_X) { settingsBackAction(); return; }
	int cur = gSbFocus;
	if (cur == kFocusNone)
	{
		if (b == LB_UP) cur = -1;
		else if (b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT) cur = 0;
	}
	else if (cur == -1)
	{
		if (b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT) cur = 0;
	}
	else if (cur == 0)
	{
		if (b == LB_UP) cur = -1;
		else if (b == LB_DOWN && gSbPrefEnabled) cur = 1;
	}
	else
	{
		int cat = std::max(0, std::min(SB_CAT_COUNT - 1, cur - 1));
		int slot = setui::sbGridSlotForCategory(cat);
		int col = setui::sbGridCol(slot), row = setui::sbGridRow(slot);
		int nextSlot = slot;
		if (b == LB_UP) { if (row == 0) { gSbFocus = 0; gBottomDirty = true; return; } nextSlot = slot - 2; }
		else if (b == LB_DOWN) { if (slot + 2 < 7) nextSlot = slot + 2; }
		else if (b == LB_LEFT) { if (col == 1) nextSlot = slot - 1; }
		else if (b == LB_RIGHT) { if (col == 0 && slot + 1 < 7) nextSlot = slot + 1; }
		int nc = setui::sbGridCategory(nextSlot);
		if (nc >= 0) cur = nc + 1;
	}
	gSbFocus = cur;
	if (b == LB_A || b == LB_START)
	{
		if (cur == -1) settingsBackAction();
		else if (cur == 0) sbToggleMaster();
		else if (gSbPrefEnabled) sbToggleCat(cur - 1);
		else settingsSetMessage("Turn on Skip segments first");
	}
	gBottomDirty = true;
}
static void settingsFeaturesPress(int b)
{
	if (b == LB_B || b == LB_X) { settingsBackAction(); return; }
	if (gFeatFocus == kFocusNone)
	{
		if (b == LB_UP) gFeatFocus = -1;
		else if (b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT) gFeatFocus = 0;
	}
	else if (gFeatFocus == -1)
	{
		if (b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT) gFeatFocus = 0;
	}
	else if (b == LB_UP) gFeatFocus = gFeatFocus > 0 ? gFeatFocus - 1 : -1;
	else if (b == LB_DOWN) { if (gFeatFocus < 3) gFeatFocus++; }
	if (gFeatFocus != kFocusNone) gFeatFocus = std::max(-1, std::min(3, gFeatFocus));
	if (b == LB_A || b == LB_START)
	{
		if (gFeatFocus == -1) settingsBackAction();
		else if (gFeatFocus >= 0 && gFeatFocus < 3) featureToggle(gFeatFocus);
		else if (gFeatFocus == 3) openBlockedPageUi();
	}
	gBottomDirty = true;
}
static void unblockBlockedChannelAt(int idx)
{
	if (idx < 0 || idx >= (int)gBlockedChannels.size()) return;
	LocalBlockedChannel item = gBlockedChannels[(size_t)idx];
	gProfile.setChannelBlocked(item.channelId, item.title, false);
	syncBlockedChannels();
	filterVisibleListsForBlocked();
	settingsSetMessage("Unblocked " + (item.title.empty() ? item.channelId : item.title));
	btLog("ui: unblocked channel %s", item.channelId.c_str());
	if (gBlockedFocus > idx) gBlockedFocus--;
	if (gBlockedFocus >= (int)gBlockedChannels.size())
		gBlockedFocus = gBlockedChannels.empty() ? -1 : (int)gBlockedChannels.size() - 1;
	if (gBlockedFocus >= 0 && gBlockedFocus < gBlockedScrollRow) gBlockedScrollRow = gBlockedFocus;
	gBottomDirty = true;
}
static void settingsBlockedPress(int b)
{
	if (gBlockedTopicInput)
	{
		settingsBlockedTopicInputPress(b);
		return;
	}
	if (b == LB_B || b == LB_X)
	{
		resetBlockedPageUi();
		gFeatFocus = 3;
		gBottomDirty = true;
		return;
	}
	if (b == LB_LEFT || b == LB_RIGHT)
	{
		setBlockedTab(gBlockedTab == BLOCKED_TAB_CHANNELS ? BLOCKED_TAB_TOPICS : BLOCKED_TAB_CHANNELS);
		return;
	}
	bool topics = gBlockedTab == BLOCKED_TAB_TOPICS;
	int n = (int)(topics ? gBlockedTopics.size() : gBlockedChannels.size());
	if (b == LB_UP)
	{
		if (gBlockedFocus == kFocusNone) gBlockedFocus = -1;
		else if (gBlockedFocus > 0) gBlockedFocus--;
		else if (gBlockedFocus == 0) gBlockedFocus = topics ? kBlockedFocusTopicAdd : -1;
		else if (topics && gBlockedFocus == kBlockedFocusTopicAdd) gBlockedFocus = -1;
	}
	else if (b == LB_DOWN)
	{
		if (gBlockedFocus == kFocusNone || gBlockedFocus == -1)
			gBlockedFocus = topics ? kBlockedFocusTopicAdd : (n > 0 ? 0 : -1);
		else if (topics && gBlockedFocus == kBlockedFocusTopicAdd)
		{
			if (n > 0) gBlockedFocus = 0;
		}
		else if (gBlockedFocus >= 0 && gBlockedFocus + 1 < n) gBlockedFocus++;
	}
	if (b == LB_A || b == LB_START)
	{
		if (gBlockedFocus == -1)
		{
			resetBlockedPageUi();
			gFeatFocus = 3;
		}
		else if (topics)
		{
			if (gBlockedFocus == kBlockedFocusTopicAdd) openBlockedTopicInput();
			else if (gBlockedFocus >= 0 && gBlockedFocus < n) removeBlockedTopicAt(gBlockedFocus);
		}
		else if (gBlockedFocus >= 0 && gBlockedFocus < n)
			unblockBlockedChannelAt(gBlockedFocus);
	}
	gBottomDirty = true;
}
static void settingsAccountPress(int b)
{
	if (b == LB_B || b == LB_X) { settingsBackAction(); return; }
	setui::AccountUi ui = setui::accountUi(gAuth.status(), gAuth.signedIn(), gAuth.networkTrouble());
	int count = ui.view == setui::ACCT_SIGNED_IN ? 3 : 1;
	if (gAcctFocus == kFocusNone)
	{
		if (b == LB_UP) gAcctFocus = -1;
		else if (b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT) gAcctFocus = 0;
	}
	else if (gAcctFocus == -1)
	{
		if (b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT) gAcctFocus = 0;
	}
	else if (b == LB_UP) gAcctFocus = gAcctFocus > 0 ? gAcctFocus - 1 : -1;
	else if (b == LB_DOWN) { if (gAcctFocus + 1 < count) gAcctFocus++; }
	else if (b == LB_RIGHT) { if (gAcctFocus + 1 < count) gAcctFocus++; }
	else if (b == LB_LEFT) { if (gAcctFocus > 0) gAcctFocus--; }
	if (b == LB_A || b == LB_START)
	{
		if (gAcctFocus == -1) settingsBackAction();
		else if (ui.view == setui::ACCT_SIGNED_IN)
		{
			if (gAcctFocus == 0) settingsOpenSheet(setui::SHEET_SIGN_OUT);
			else if (gAcctFocus == 1) featureToggle(3);
			else if (gAcctFocus == 2) settingsOpenSheet(setui::SHEET_PRIVACY);
		}
		else if (gAcctFocus == 0) accountPrimaryAction();
	}
	gBottomDirty = true;
}
static void settingsUpdatesPress(int b)
{
	if (b == LB_B || b == LB_X) { settingsBackAction(); return; }
	UpdateService::State st = gUpdater.state();
	std::string avail = gUpdater.availableVersion(), notes = gUpdater.notes();
	setui::UpdateLayout ui = setui::updateLayout(st, !avail.empty(), !notes.empty());
	bool hasAction = !ui.downloading;
	bool two = ui.twoButtons;
	if (gUpdateFocus == 1 && !two) gUpdateFocus = 0;
	if (!hasAction && gUpdateFocus == 0) gUpdateFocus = 2;
	if (!ui.showWhatsNew && gUpdateFocus == 3) gUpdateFocus = 2;
	int first = hasAction ? 0 : 2;
	if (gUpdateFocus == kFocusNone)
	{
		if (b == LB_UP) gUpdateFocus = -1;
		else if (b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT) gUpdateFocus = first;
	}
	else if (gUpdateFocus == -1)
	{
		if (b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT) gUpdateFocus = first;
	}
	else if (gUpdateFocus == 0)
	{
		if (b == LB_UP) gUpdateFocus = -1;
		else if (b == LB_DOWN) gUpdateFocus = 2;
		else if (b == LB_RIGHT && two) gUpdateFocus = 1;
	}
	else if (gUpdateFocus == 1)
	{
		if (b == LB_UP) gUpdateFocus = -1;
		else if (b == LB_DOWN) gUpdateFocus = 2;
		else if (b == LB_LEFT) gUpdateFocus = 0;
	}
	else if (gUpdateFocus == 2)
	{
		if (b == LB_UP) gUpdateFocus = two ? 1 : (hasAction ? 0 : -1);
		else if (b == LB_DOWN) { if (ui.showWhatsNew) gUpdateFocus = 3; }
	}
	else if (gUpdateFocus == 3)
	{
		if (b == LB_UP) gUpdateFocus = 2;
	}
	if (b == LB_A || b == LB_START)
	{
		if (gUpdateFocus == -1) settingsBackAction();
		else if (gUpdateFocus == 0 || (gUpdateFocus == 1 && two))
		{
			setui::UpdateAction act = gUpdateFocus == 0 ? (two ? ui.leftAction : ui.singleAction) : ui.rightAction;
			updateTriggerAction(act);
		}
		else if (gUpdateFocus == 2) settingsOpenSheet(setui::SHEET_UPDATES_ABOUT);
		else if (gUpdateFocus == 3 && ui.showWhatsNew) settingsOpenSheet(setui::SHEET_UPDATES_NOTES);
	}
	gBottomDirty = true;
}
static void kidsPinTileAction()
{
	if (kidsPinConfigured()) settingsOpenSheet(setui::SHEET_KIDS_PIN);
	else pinOpen(PIN_CHANGE_PIN);
}
static void settingsKidsPress(int b)
{
	if (b == LB_B || b == LB_X) { settingsBackAction(); return; }
	if (gKidsFocus == kFocusNone)
	{
		if (b == LB_UP) gKidsFocus = -1;
		else if (b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT) gKidsFocus = 0;
	}
	else if (gKidsFocus == -1)
	{
		if (b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT) gKidsFocus = 0;
	}
	else if (gKidsFocus == 0)
	{
		if (b == LB_UP) gKidsFocus = -1;
		else if (b == LB_DOWN) gKidsFocus = 1 + gPrefKidsLevel;
	}
	else if (gKidsFocus >= 1 && gKidsFocus <= 3)
	{
		int li = gKidsFocus - 1;
		if (b == LB_UP) gKidsFocus = 0;
		else if (b == LB_LEFT && li > 0) gKidsFocus--;
		else if (b == LB_RIGHT && li < 2) gKidsFocus++;
		else if (b == LB_DOWN) gKidsFocus = li == 2 ? 5 : 4;
	}
	else if (gKidsFocus == 4)
	{
		if (b == LB_UP) gKidsFocus = 1;
		else if (b == LB_RIGHT) gKidsFocus = 5;
		else if (b == LB_DOWN) gKidsFocus = 6;
	}
	else if (gKidsFocus == 5)
	{
		if (b == LB_UP) gKidsFocus = 1;
		else if (b == LB_LEFT) gKidsFocus = 4;
		else if (b == LB_DOWN) gKidsFocus = 7;
	}
	else if (gKidsFocus == 6)
	{
		if (b == LB_UP) gKidsFocus = 4;
		else if (b == LB_RIGHT) gKidsFocus = 7;
		else if (b == LB_DOWN) gKidsFocus = 6;
	}
	else if (gKidsFocus == 7)
	{
		if (b == LB_UP) gKidsFocus = 5;
		else if (b == LB_LEFT) gKidsFocus = 6;
	}
	if (b == LB_A || b == LB_START)
	{
		switch (gKidsFocus)
		{
		case -1: settingsBackAction(); break;
		case 0: kidsToggleFromSettings(); break;
		case 1: case 2: case 3: kidsSetLevel(gKidsFocus - 1); break;
		case 4: kidsToggleSearch(); break;
		case 5: kidsOpenCategoriesPage(); break;
		case 6: kidsPinTileAction(); break;
		case 7: settingsOpenSheet(setui::SHEET_KIDS_CLEAR); break;
		default: break;
		}
	}
	gBottomDirty = true;
}
static void settingsConfirmSignOut()
{
	gAuth.signOut();
	gAcctFocus = kFocusNone;
	settingsCloseSheet();
	settingsSetMessage("Signed out");
	btLog("settings: sign out confirmed");
}
static void settingsConfirmClearKids()
{
	kidsClearActivityNow();
	settingsCloseSheet();
}
static void settingsSheetPressButton(int b)
{
	int sheet = gSettingsSheet;
	if (sheet == setui::SHEET_NONE) return;
	if (b == LB_B || b == LB_X) { settingsCloseSheet(); return; }
	if (sheet == setui::SHEET_PRIVACY || sheet == setui::SHEET_UPDATES_ABOUT)
	{
		if (b == LB_A || b == LB_START) settingsCloseSheet();
		else if (gSheetFocus == kFocusNone) gSheetFocus = -1;
		gBottomDirty = true;
		return;
	}
	if (sheet == setui::SHEET_UPDATES_NOTES)
	{
		if (b == LB_UP) gSheetScroll = std::max(0, gSheetScroll - 48);
		else if (b == LB_DOWN) gSheetScroll = std::min(gSheetMaxScroll, gSheetScroll + 48);
		else if (b == LB_L2) gSheetScroll = std::max(0, gSheetScroll - 240);
		else if (b == LB_R2) gSheetScroll = std::min(gSheetMaxScroll, gSheetScroll + 240);
		else if (b == LB_LEFT || b == LB_RIGHT) gSheetFocus = -1;
		else if ((b == LB_A || b == LB_START) && gSheetFocus == -1) settingsCloseSheet();
		gBottomDirty = true;
		return;
	}
	if (sheet == setui::SHEET_KIDS_PIN)
	{
		if (b == LB_UP || b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT)
		{
			if (gSheetFocus == kFocusNone) gSheetFocus = (b == LB_UP) ? -1 : 0;
			else if (gSheetFocus == -1) { if (b == LB_DOWN) gSheetFocus = 0; }
			else if (gSheetFocus == 0) { if (b == LB_UP) gSheetFocus = -1; else if (b == LB_DOWN) gSheetFocus = 1; }
			else if (gSheetFocus == 1) { if (b == LB_UP) gSheetFocus = 0; }
		}
		else if (b == LB_A || b == LB_START)
		{
			if (gSheetFocus == -1) settingsCloseSheet();
			else if (gSheetFocus == 0) { settingsCloseSheet(); pinOpen(PIN_CHANGE_PIN); }
			else if (gSheetFocus == 1) { settingsCloseSheet(); kidsStartPinRemove(); }
		}
		gBottomDirty = true;
		return;
	}
	if (sheet == setui::SHEET_SIGN_OUT || sheet == setui::SHEET_KIDS_CLEAR)
	{
		if (b == LB_UP || b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT)
		{
			if (gSheetFocus == kFocusNone) gSheetFocus = (b == LB_LEFT || b == LB_UP) ? 0 : 1;
			else if (b == LB_LEFT || b == LB_RIGHT) gSheetFocus = 1 - std::max(0, std::min(1, gSheetFocus));
		}
		else if (b == LB_A || b == LB_START)
		{
			if (gSheetFocus == 0) settingsCloseSheet();
			else if (gSheetFocus == 1)
			{
				if (sheet == setui::SHEET_SIGN_OUT) settingsConfirmSignOut();
				else settingsConfirmClearKids();
			}
		}
		gBottomDirty = true;
	}
}
static void drawSBSettings()
{
	if (gKidsCatsOpen)
	{
		drawKidsCategoriesPage();
		drawSettingsMessagePill();
		return;
	}
	if (gBlockedPageOpen)
	{
		if (gBlockedTopicInput) drawBlockedTopicInput();
		else drawBlockedPage();
		drawSettingsMessagePill();
		return;
	}
	switch (gSettingsTab)
	{
	case setui::TAB_SPONSOR: drawSponsorBlockPage(); break;
	case setui::TAB_FEATURES: drawFeaturesPage(); break;
	case setui::TAB_ACCOUNT: drawAccountPage(); break;
	case setui::TAB_UPDATES: drawUpdatesPage(); break;
	case setui::TAB_KIDS: drawKidsPage(); break;
	default: break;
	}
	drawSettingsTabs();
	if (gSettingsSheet != setui::SHEET_NONE) drawSettingsSheetOverlay();
	drawSettingsMessagePill();
}
static void sbDoUndo()
{
	if (gState != ST_PLAYING) return;
	long long now = btNowMs();
	double prev = 0;
	bool wasSponsorSkip = false;
	if (!playui::takeUndo(gUndoState, prev, wasSponsorSkip, now))
	{
		if (getenv("BT_DEBUG")) btLog("player: undo unavailable");
		return;
	}
	gHeadphonePauseMsg = false;
	double target = prev;
	if (wasSponsorSkip)
	{
		double sbTarget = 0;
		std::string toast;
		if (gSbSkip.undo(sbTarget, toast))
		{
			target = sbTarget;
			btLog("sb: undo -> replay segment");
		}
	}
	target = playui::clampSeekTarget(target, currentDuration());
	gSbSkip.onUserSeek(target, now);
	gSbToast.clear();
	gSbToastUntil = 0;
	bool ok = gPlayer.seekAbsolute(target);
	if (!gOfflinePlayback) gWatch.seeked(target);
	gBottomDirty = true;
	btLog("player: undo -> seek %.2f ok=%d", target, ok ? 1 : 0);
}
static void drawKeyboardGrid(bool searchGo)
{
	auto drawKey = [&](int x, int y, int w, int h, const std::string& label, TTF_Font* font, bool sel,
	                   SDL_Color bg, SDL_Color fg, SDL_Color border) {
		fillRoundBorder(x, y, w, h, 10, sel ? C_P_TEXT : border, sel ? C_ACCENT : bg);
		std::string shown = fitHead(font, label, w - 8);
		int tw = textWidth(font, shown), th = textHeight(font);
		drawText(font, shown, x + (w - tw) / 2, y + (h - th) / 2, sel ? C_DARK : fg);
	};
	for (int r = 0; r < 4; r++)
	{
		for (int c = 0; c < 10; c++)
		{
			int x = KX + c * (KW + KGX), y = KY + r * (KH + KGY);
			int idx = r * 10 + c;
			std::string label(1, searchui::keyChar(gKbdLayer, r, c));
			drawKey(x, y, KW, KH, label, gFBig, gSelKey == idx, C_PANEL2, C_TEXT, C_PANEL2);
			addHit(x, y, KW, KH, HA_KEY, idx);
		}
	}
	int y4 = KY + 4 * (KH + KGY);
	for (const auto& fk : kKbdFKeys)
	{
		int x = KX + fk.c0 * (KW + KGX);
		int w = fk.span * KW + (fk.span - 1) * KGX;
		int idx = 40 + fk.c0;
		std::string label = fk.name;
		bool lit = false;
		if (fk.type == KEY_SHIFT) { label = gKbdLayer == 1 ? "SHIFT" : "Shift"; lit = gKbdLayer == 1; }
		else if (fk.type == KEY_SYMS) { label = gKbdLayer == 2 ? "abc" : "#+="; lit = gKbdLayer == 2; }
		else if (fk.type == KEY_DONE) label = searchGo ? "Done" : "Play";
		bool special = fk.type == KEY_DONE || lit;
		drawKey(x, y4, w, KH, label, gFMed, gSelKey == idx, special ? C_ACCENT_BG : C_PANEL2,
		        special ? C_ACCENT : C_TEXT, special ? C_ACCENT_DEEP : C_PANEL2);
		addHit(x, y4, w, KH, HA_KEY, idx);
	}
}

static void drawIdle()
{
	gHits.clear();
	drawPlainHeader("Video URL");
	fillRoundBorder(12, 46, 616, 38, 12, C_PANEL2, C_PANEL);
	int th = textHeight(gFMed);
	int ty = 46 + (38 - th) / 2;
	if (gUrlText.empty())
		drawText(gFMed, "Enter a YouTube URL or 11-character video ID", 22, ty, C_DIM);
	else
	{
		std::string shown = fitTail(gFMed, gUrlText, 584);
		int tw = drawText(gFMed, shown, 22, ty, C_TEXT);
		fillRect(22 + tw + 2, 52, 2, 26, C_ACCENT);
	}
	drawKeyboardGrid(false);
	std::string status = gNotice.empty()
		? ("Quality: " + std::to_string(gQuality) + "p (L/R)  -  pick keys with D-pad or tap")
		: fitHead(gFSmall, gNotice, 604);
	drawText(gFSmall, status, 17, 404, gNotice.empty() ? C_DIM : C_RED);
	drawHints({
		"D-pad: move   A: type   B: delete   X: Shift   Y/START: play",
		"L/R: quality   L3: settings   Touch: keys, Play   SELECT: quit"
	});
}

static void drawResolving()
{
	gHits.clear();
	drawPlainHeader("Resolving");
	fillRoundBorder(12, 46, 616, 38, 12, C_PANEL2, C_PANEL);
	drawText(gFMed, fitTail(gFMed, gUrlText, 584), 22, 56, C_TEXT);
	long long elapsed = btNowMs() - gStateStartMs;
	static const char* dots[] = {"   ", ".  ", ".. ", "..."};
	const char* d = dots[(elapsed / 300) % 4];
	drawTextCentered(gFBig, std::string("Extracting video") + d, 320, 130, C_TEXT);
	char el[64];
	snprintf(el, sizeof el, "Elapsed: %.1f s", elapsed / 1000.0);
	drawTextCentered(gFMed, el, 320, 170, C_ACCENT);
	drawTextCentered(gFSmall, gNotice.empty() ? "Resolving stream with fast extractor" : fitHead(gFSmall, gNotice, 600), 320, 206, C_DIM);
	drawTextCentered(gFSmall, "Usually takes about a second; fallback extractor may take longer.", 320, 230, C_DIM);
	drawButton(220, 300, 200, 54, "Cancel (B)", C_PANEL2, C_TEXT, C_RED, gFMed, HA_CANCEL);
	drawHints({"B: cancel extraction"});
}

static std::string ncommCountText(const std::string& raw)
{
	if (raw.empty()) return "";
	bool digits = true;
	for (unsigned char ch : raw)
		if (ch < '0' || ch > '9') { digits = false; break; }
	if (digits) return raw + " replies";
	return raw;
}

static std::string ncommMetaText(const YtComment& c)
{
	std::string meta;
	if (!c.published.empty()) meta += c.published;
	auto hasDigit = [](const std::string& s) {
		for (unsigned char ch : s)
			if (ch >= '0' && ch <= '9') return true;
		return false;
	};
	std::string lk = c.likes.size() <= 16 ? c.likes : std::string();
	std::string rp = c.replies.size() <= 16 ? c.replies : std::string();
	if (lk != "0" && hasDigit(lk)) meta += (meta.empty() ? "" : "  -  ") + lk + (lk == "1" ? " like" : " likes");
	if (rp != "0" && hasDigit(rp))
	{
		bool digits = true;
		for (unsigned char ch : rp)
			if (ch < '0' || ch > '9') { digits = false; break; }
		meta += (meta.empty() ? "" : "  -  ") + (digits ? rp + (rp == "1" ? " reply" : " replies") : rp);
	}
	return meta;
}

static void drawPlayCommentsPage()
{
	drawMiniPlayer();
	const std::string vid = gMedia.videoId;
	ShortCommentsSnapshot cs = gShortsComments.snapshot(vid);
	const int listX = PX(32);
	const int listY = PX(162);
	const int listW = PXSpan(32, 960);
	const int listH = std::max(40, PX(664) - listY);
	addHit(listX, listY, listW, listH, HA_LIST_DRAG, 0);
	auto listMsg = [&](TTF_Font* f, const std::string& text, int yPhys, SDL_Color col) {
		drawTextCentered(f, text, PX(512), PX(yPhys), col);
	};
	if (!btValidVideoId(vid))
	{
		listMsg(gFPlayerBody, "No video loaded", 430, C_P_SECONDARY);
		return;
	}
	if (cs.state == ShortCommentsState::None || (cs.state == ShortCommentsState::Loading && cs.comments.empty()))
	{
		listMsg(gFPlayerBody, "Loading comments...", 410, C_P_SECONDARY);
		listMsg(gFPlayerLabel, "Fetching the comment thread", 458, C_P_SECONDARY);
		return;
	}
	if (cs.state == ShortCommentsState::Failed && cs.comments.empty())
	{
		listMsg(gFPlayerBody, "Could not load comments", 370, C_RED);
		auto el = wrapText(gFPlayerLabel, cs.error.empty() ? "Network error" : cs.error, PX(760));
		int ey = PX(426);
		for (size_t i = 0; i < el.size() && i < 2; i++) { drawTextCentered(gFPlayerLabel, el[i], PX(512), ey, C_P_SECONDARY); ey += PX(32); }
		drawButton(PX(352), PX(510), PXSpan(352, 320), PXSpan(510, 76), "Retry comments", C_P_SHEET_BTN, C_P_TEXT,
		           C_P_SHEET_BTN, gFPlayerLabel, HA_PLAY_COMMENTS_RETRY);
		return;
	}
	if (cs.state == ShortCommentsState::Disabled)
	{
		listMsg(gFPlayerBody, cs.error.empty() ? "Comments are turned off" : fitHead(gFPlayerBody, cs.error, PX(800)), 410, C_P_SECONDARY);
		listMsg(gFPlayerLabel, "This video has no readable comments", 458, C_P_SECONDARY);
		return;
	}
	if (cs.comments.empty() && cs.state == ShortCommentsState::Ready)
	{
		listMsg(gFPlayerBody, "No comments yet", 420, C_P_SECONDARY);
		return;
	}
	uint64_t sig = 1469598103934665603ULL;
	auto mix = [&](uint64_t v) {
		sig ^= v;
		sig *= 1099511628211ULL;
	};
	mix(cs.comments.size());
	for (const auto& c : cs.comments)
	{
		mix(c.text.size());
		mix(c.author.size());
		mix(c.published.size());
		mix(c.likes.size());
		mix(c.replies.size());
		mix((uint64_t)c.repliesState);
		mix((uint64_t)c.repliesTruncated);
		mix(c.replyList.size());
		for (const auto& r : c.replyList)
		{
			mix(r.text.size());
			mix(r.author.size());
		}
	}
	const int padX = PX(24), padY = PX(20);
	const int textX = listX + padX;
	const int textW = listW - 2 * padX;
	const int lineH = textHeight(gFComment) + PX(8);
	const int authorH = textHeight(gFPlayerBodyBold) + PX(4);
	const int metaH = textHeight(gFPlayerLabel) + PX(8);
	const int replyIndent = PX(24);
	const int buttonH = PX(76);
	const int replyLineH = lineH;
	const int replyAuthorH = textHeight(gFPlayerLabelBold) + PX(4);
	if (gPlayCommentsLayoutSig != sig || gPlayCommentLayouts.size() != cs.comments.size())
	{
		gPlayCommentsLayoutSig = sig;
		gPlayCommentLayouts.clear();
		gPlayCommentLayouts.reserve(cs.comments.size());
		for (const auto& c : cs.comments)
		{
			NormalCommentLayout L;
			L.lines = wrapText(gFComment, c.text.empty() ? " " : c.text, textW);
			if (L.lines.size() > 18)
			{
				L.lines.resize(18);
				L.lines.back() = fitHead(gFComment, L.lines.back() + "...", textW);
			}
			int y = padY + authorH + PX(4) + (int)L.lines.size() * lineH + PX(4);
			y += metaH;
			for (const auto& r : c.replyList)
			{
				NormalReplyBlock rb;
				rb.author = r.author.empty() ? "Viewer" : r.author;
				rb.lines = wrapText(gFComment, r.text.empty() ? " " : r.text, textW - replyIndent);
				if (rb.lines.size() > 10)
				{
					rb.lines.resize(10);
					rb.lines.back() = fitHead(gFComment, rb.lines.back() + "...", textW - replyIndent);
				}
				rb.h = replyAuthorH + (int)rb.lines.size() * replyLineH + PX(10);
				rb.y = y;
				y += rb.h + PX(4);
				L.replies.push_back(std::move(rb));
			}
			bool moreBtn = (c.repliesState == 1 || c.repliesState == 4 || (c.repliesState == 3 && !c.replyToken.empty()));
			if (moreBtn)
			{
				L.buttonY = y;
				L.buttonH = buttonH;
				y += buttonH + PX(6);
				std::string cnt = ncommCountText(c.replies);
				if (c.repliesState == 4) L.buttonLabel = c.replyList.empty() ? "Retry replies" : "Retry loading replies";
				else if (c.repliesState == 3) L.buttonLabel = "Load more replies";
				else L.buttonLabel = "View " + (cnt.empty() ? std::string("replies") : cnt);
			}
			else if (c.repliesState == 2)
			{
				L.stateLine = "Loading replies...";
				L.stateY = y;
				y += PX(32);
			}
			if (c.repliesTruncated)
			{
				L.truncLine = "More replies on YouTube";
				L.truncY = y;
				y += PX(28);
			}
			L.h = y + padY - PX(4);
			gPlayCommentLayouts.push_back(std::move(L));
		}
	}
	int cardsTotal = 0;
	for (const auto& L : gPlayCommentLayouts) cardsTotal += L.h + PX(12);
	bool moreErr = (cs.state == ShortCommentsState::Ready && !cs.error.empty());
	int footerH = (cs.state == ShortCommentsState::More || cs.hasMore) ? PX(104) : PX(64);
	if (moreErr) footerH += PX(32);
	gPlayCommentsTotalH = cardsTotal + footerH;
	gPlayCommentsMaxScroll = std::max(0, gPlayCommentsTotalH - listH);
	gPlayCommentsScroll = std::max(0, std::min(gPlayCommentsMaxScroll, gPlayCommentsScroll));
	SDL_Rect clip{listX, listY, listW, listH};
	SDL_RenderSetClipRect(gRen, &clip);
	int y = listY - gPlayCommentsScroll;
	const int bodyOffset = padY + authorH + PX(4);
	for (size_t i = 0; i < cs.comments.size() && i < gPlayCommentLayouts.size(); i++)
	{
		const NormalCommentLayout& L = gPlayCommentLayouts[i];
		int h = L.h;
		if (y + h < listY || y > listY + listH)
		{
			y += h + PX(12);
			continue;
		}
		const YtComment& c = cs.comments[i];
		fillRoundRect(listX, y, listW, h, PX(20), C_P_PANEL);
		drawText(gFPlayerBodyBold, fitHead(gFPlayerBodyBold, c.author.empty() ? "Viewer" : c.author, textW), textX, y + padY, C_P_TEXT);
		int ty = y + bodyOffset;
		for (const auto& ln : L.lines)
		{
			drawText(gFComment, ln, textX, ty, C_P_TEXT);
			ty += lineH;
		}
		int metaY = y + bodyOffset + (int)L.lines.size() * lineH + PX(4);
		std::string meta = ncommMetaText(c);
		if (!meta.empty()) drawText(gFPlayerLabel, fitHead(gFPlayerLabel, meta, textW), textX, metaY, C_P_SECONDARY);
		for (const auto& rb : L.replies)
		{
			int ry = y + rb.y;
			fillRect(textX + PX(4), ry + PX(4), PX(3), std::max(PX(8), rb.h - PX(8)), C_P_TRACK);
			drawText(gFPlayerLabelBold, fitHead(gFPlayerLabelBold, rb.author, textW - replyIndent), textX + replyIndent, ry, C_P_SECONDARY);
			int ly = ry + replyAuthorH;
			for (const auto& ln : rb.lines)
			{
				drawText(gFComment, ln, textX + replyIndent, ly, C_P_TEXT);
				ly += replyLineH;
			}
		}
		if (L.buttonY >= 0)
		{
			int by = y + L.buttonY;
			int bw = std::min(textW - replyIndent, textWidth(gFPlayerLabel, L.buttonLabel) + PX(36));
			fillRoundBorder(textX + replyIndent, by, bw, L.buttonH, PX(20), C_P_SHEET_BTN, C_P_SHEET_BTN);
			drawText(gFPlayerLabel, fitHead(gFPlayerLabel, L.buttonLabel, bw - PX(24)), textX + replyIndent + PX(18),
			         by + (L.buttonH - textHeight(gFPlayerLabel)) / 2, C_P_TEXT);
			if (by + L.buttonH > listY && by < listY + listH)
			{
				int cy0 = std::max(by, listY), cy1 = std::min(by + L.buttonH, listY + listH);
				addHit(textX + replyIndent, cy0, bw, cy1 - cy0, HA_PLAY_COMMENT_REPLIES, (int)i);
			}
		}
		if (L.stateY >= 0) drawText(gFPlayerLabel, L.stateLine, textX + replyIndent, y + L.stateY, C_P_SECONDARY);
		if (L.truncY >= 0) drawText(gFPlayerLabel, L.truncLine, textX + replyIndent, y + L.truncY, C_P_SECONDARY);
		y += h + PX(12);
	}
	int fy = listY + cardsTotal - gPlayCommentsScroll;
	if (moreErr)
	{
		drawText(gFPlayerLabel, fitHead(gFPlayerLabel, "Load more failed: " + cs.error, textW), textX, fy + PX(4), C_RED);
		fy += PX(32);
	}
	if (cs.state == ShortCommentsState::More)
	{
		drawTextCentered(gFPlayerLabel, "Loading more comments...", PX(512), fy + PX(22), C_P_SECONDARY);
	}
	else if (cs.hasMore)
	{
		int by = fy + PX(8), bh = PX(76);
		fillRoundBorder(textX, by, textW, bh, PX(22), C_P_SHEET_BTN, C_P_SHEET_BTN);
		drawTextCentered(gFPlayerLabelBold, moreErr ? "Retry loading more" : "Load more comments", PX(512),
		                 by + (bh - textHeight(gFPlayerLabelBold)) / 2, C_P_TEXT);
		if (by + bh > listY && by < listY + listH)
		{
			int cy0 = std::max(by, listY), cy1 = std::min(by + bh, listY + listH);
			addHit(textX, cy0, textW, cy1 - cy0, HA_PLAY_COMMENTS_MORE);
		}
	}
	else
	{
		drawTextCentered(gFPlayerLabel, "End of comments", PX(512), fy + PX(12), C_P_SECONDARY);
	}
	SDL_RenderSetClipRect(gRen, nullptr);
	if (gPlayCommentsMaxScroll > 0)
	{
		int sx = listX + listW - PX(8);
		fillRoundRect(sx, listY, PX(4), listH, PX(2), C_P_TRACK);
		int thumbH = std::max(PX(40), listH * listH / std::max(1, gPlayCommentsTotalH));
		int thumbY = listY + (int)lround((double)(listH - thumbH) * gPlayCommentsScroll / gPlayCommentsMaxScroll);
		fillRoundRect(sx, thumbY, PX(4), thumbH, PX(2), C_P_SECONDARY);
	}
}

static const double kPlayerSpeeds[5] = {0.75, 1.0, 1.25, 1.5, 2.0};
static const char* const kPlayerSpeedLabels[5] = {"0.75x", "1x", "1.25x", "1.5x", "2x"};
static const int kPlayerQualityOptions[3] = {360, 480, 720};
static const char* const kPlayerQualityLabels[3] = {"360p", "480p", "720p"};

static void playerSetSpeedIndex(int idx)
{
	if (idx < 0 || idx >= 5) return;
	gPlayer.setSpeed(kPlayerSpeeds[idx]);
	gBottomDirty = true;
	btLog("player: speed %.2f", kPlayerSpeeds[idx]);
}
static int playerSpeedIndexOf(double speed)
{
	int best = 0;
	double bestDiff = 1e9;
	for (int i = 0; i < 5; i++)
	{
		double d = std::fabs(speed - kPlayerSpeeds[i]);
		if (d < bestDiff) { bestDiff = d; best = i; }
	}
	return best;
}
static void openPlayerSheet(int row, int col)
{
	if (gState != ST_PLAYING) return;
	playerIdleReset(btNowMs());
	gPlayerSheetOpen = true;
	gPlayerSheetRow = std::max(0, std::min(4, row));
	if (col < 0)
	{
		if (gPlayerSheetRow == 1) col = qualityIndex(gOfflinePlayback ? (gOfflineQuality > 0 ? gOfflineQuality : 360) : gQuality);
		else if (gPlayerSheetRow == 2) col = playerSpeedIndexOf(gPlayer.speed());
		else if (gPlayerSheetRow == 3) col = gVideoFill ? 1 : 0;
		else col = gPlayerSheetRow == 0 ? 2 : 0;
	}
	gPlayerSheetCol = std::max(0, std::min(playerSheetCols(gPlayerSheetRow) - 1, col));
	gBottomDirty = true;
	btLog("player: options sheet open row=%d col=%d", gPlayerSheetRow, gPlayerSheetCol);
}
static void closePlayerSheet()
{
	if (!gPlayerSheetOpen) return;
	gPlayerSheetOpen = false;
	if (gState == ST_PLAYING) playerIdleReset(btNowMs());
	gBottomDirty = true;
	btLog("player: options sheet close");
}
static void playerSheetMove(int dx, int dy)
{
	if (!gPlayerSheetOpen) return;
	if (dx != 0)
	{
		int cols = playerSheetCols(gPlayerSheetRow);
		gPlayerSheetCol = std::max(0, std::min(cols - 1, gPlayerSheetCol + dx));
	}
	else if (dy != 0)
	{
		int next = std::max(0, std::min(4, gPlayerSheetRow + dy));
		if (next != gPlayerSheetRow)
		{
			gPlayerSheetRow = next;
			gPlayerSheetCol = std::min(gPlayerSheetCol, playerSheetCols(gPlayerSheetRow) - 1);
		}
	}
	gBottomDirty = true;
}
static void playerSheetApplyQuality(int col)
{
	if (col < 0 || col > 2) return;
	int q = kPlayerQualityOptions[col];
	if (!gOfflinePlayback && q != gQuality)
	{
		closePlayerSheet();
		applyQualityChoice(q);
	}
	else
	{
		gBottomDirty = true;
	}
}
static void playerSheetActivate()
{
	if (!gPlayerSheetOpen) return;
	int row = gPlayerSheetRow, col = gPlayerSheetCol;
	if (row == 0)
	{
		if (col == 0) { gPlayerSheetOpen = false; gQuit = true; btLog("player: quit from options sheet"); }
		else if (col == 1) { closePlayerSheet(); sbOpenSettings(); }
		else closePlayerSheet();
	}
	else if (row == 1) playerSheetApplyQuality(col);
	else if (row == 2) playerSetSpeedIndex(col);
	else if (row == 3) setVideoFillMode(col == 1);
	else if (row == 4) adjustVideoVolume(col == 0 ? -5 : 5);
}
struct SheetHeaderGroup
{
	int x = 0, y = 260, w = 0, h = 76, labelX = 0, badgeCx = 0;
};
static SheetHeaderGroup sheetHeaderGroup(const char* label, const char* badge, int centerOrRight, bool alignRight)
{
	SheetHeaderGroup g;
	int lw = specTextWidthPx(gFPlayerLabel, label);
	int bw = badgeWidthPx(badge);
	int total = lw + 10 + bw;
	if (alignRight)
	{
		g.w = total + 24;
		g.x = centerOrRight - g.w;
	}
	else
	{
		g.x = centerOrRight - (total + 24) / 2;
		g.w = total + 24;
	}
	g.labelX = g.x + 12;
	g.badgeCx = g.labelX + lw + 10 + bw / 2;
	return g;
}
static SDL_Rect sheetOptionSpecRect(int row, int col)
{
	int n = playerSheetCols(row);
	int avail = 784 - (n - 1) * 10;
	int base = avail / n, rem = avail % n;
	int x = 208;
	for (int i = 0; i < col; i++)
	{
		int w = base + (i < rem ? 1 : 0);
		x += w + 10;
	}
	int w = base + (col < rem ? 1 : 0);
	int y = 352 + (row - 1) * 98;
	return SDL_Rect{x, y, w, 84};
}
static void drawPlayerSheetOption(int x, int y, int w, const std::string& label, bool selected, bool focused)
{
	SDL_Color bg = selected ? C_P_YELLOW : C_P_SHEET_BTN;
	if (focused) fillSpecRoundBorder(x, y, w, 84, 16, C_P_TEXT, bg, 4);
	else fillSpecRoundRect(x, y, w, 84, 16, bg);
	drawSpecTextCenteredMid(selected ? gFPlayerLabelBold : gFPlayerLabel, label, x + w / 2, y + 42,
	                        selected ? C_P_DARK : C_P_TEXT);
}
static void drawPlayerSheet()
{
	if (!gPlayerSheetOpen) return;
	SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
	fillRect(0, 0, UI_W, UI_H, SDL_Color{0, 0, 0, 153});
	SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_NONE);
	specHit(0, 0, 1024, 768, HA_SHEET_BACKDROP);
	specHit(0, 240, 1024, 528, 0);
	// Sheet with rounded top corners only.
	fillSpecRoundRect(0, 240, 1024, 64, 32, C_P_SHEET);
	{
		SDL_Rect body = specRect(0, 272, 1024, 496);
		fillRect(body.x, body.y, body.w, body.h, C_P_SHEET);
	}

	int hcy = 298;
	drawSpecTextLeftMid(gFPlayerValue, "Options", 32, hcy, C_P_TEXT);
	SheetHeaderGroup quit = sheetHeaderGroup("Quit app", "SELECT", 480, false);
	SheetHeaderGroup apps = sheetHeaderGroup("App settings", "L3", 812, true);
	if (gPlayerSheetRow == 0 && gPlayerSheetCol == 0)
		fillSpecRoundBorder(quit.x, quit.y, quit.w, quit.h, 18, C_P_TEXT, C_P_SHEET, 4);
	if (gPlayerSheetRow == 0 && gPlayerSheetCol == 1)
		fillSpecRoundBorder(apps.x, apps.y, apps.w, apps.h, 18, C_P_TEXT, C_P_SHEET, 4);
	drawSpecTextLeftMid(gFPlayerLabel, "Quit app", quit.labelX, hcy, C_P_SECONDARY);
	drawBadgeAt(quit.badgeCx, hcy, "SELECT");
	specHit(quit.x, quit.y, quit.w, quit.h, HA_SHEET_QUIT);
	drawSpecTextLeftMid(gFPlayerLabel, "App settings", apps.labelX, hcy, C_P_SECONDARY);
	drawBadgeAt(apps.badgeCx, hcy, "L3");
	specHit(apps.x, apps.y, apps.w, apps.h, HA_SHEET_SETTINGS);
	bool doneFocus = gPlayerSheetRow == 0 && gPlayerSheetCol == 2;
	if (doneFocus) fillSpecRoundBorder(832, 260, 160, 76, 20, C_P_TEXT, C_P_SHEET_BTN, 4);
	else fillSpecRoundRect(832, 260, 160, 76, 20, C_P_SHEET_BTN);
	drawSpecTextCenteredMid(gFPlayerLabelBold, "Done", 912, hcy, C_P_TEXT);
	specHit(832, 260, 160, 76, HA_SHEET_DONE);

	const char* rowLabels[4] = {"Quality", "Speed", "Picture", "Volume"};
	for (int r = 1; r <= 4; r++)
	{
		int ry = 352 + (r - 1) * 98;
		drawSpecTextLeftMid(gFPlayerLabel, rowLabels[r - 1], 32, ry + 42, C_P_SECONDARY);
	}
	// Quality row (row 1).
	int curQ = gOfflinePlayback ? (gOfflineQuality > 0 ? gOfflineQuality : 360) : gQuality;
	for (int c = 0; c < 3; c++)
	{
		SDL_Rect orc = sheetOptionSpecRect(1, c);
		bool selected = curQ == kPlayerQualityOptions[c];
		bool focused = gPlayerSheetRow == 1 && gPlayerSheetCol == c;
		drawPlayerSheetOption(orc.x, orc.y, orc.w, kPlayerQualityLabels[c], selected, focused);
		specHit(orc.x, orc.y, orc.w, orc.h, HA_SHEET_QUALITY, kPlayerQualityOptions[c]);
	}
	// Speed row (row 2).
	int curSpeed = playerSpeedIndexOf(gPlayer.speed());
	for (int c = 0; c < 5; c++)
	{
		SDL_Rect orc = sheetOptionSpecRect(2, c);
		bool selected = c == curSpeed;
		bool focused = gPlayerSheetRow == 2 && gPlayerSheetCol == c;
		drawPlayerSheetOption(orc.x, orc.y, orc.w, kPlayerSpeedLabels[c], selected, focused);
		specHit(orc.x, orc.y, orc.w, orc.h, HA_SHEET_SPEED, c);
	}
	// Picture row (row 3).
	for (int c = 0; c < 2; c++)
	{
		SDL_Rect orc = sheetOptionSpecRect(3, c);
		bool selected = (gVideoFill ? 1 : 0) == c;
		bool focused = gPlayerSheetRow == 3 && gPlayerSheetCol == c;
		drawPlayerSheetOption(orc.x, orc.y, orc.w, c == 0 ? "Fit" : "Fill", selected, focused);
		specHit(orc.x, orc.y, orc.w, orc.h, HA_SHEET_PICTURE, c);
	}
	// Volume row (row 4).
	int vy = 646;
	bool fMinus = gPlayerSheetRow == 4 && gPlayerSheetCol == 0;
	if (fMinus) fillSpecRoundBorder(208, vy, 110, 84, 16, C_P_TEXT, C_P_SHEET_BTN, 4);
	else fillSpecRoundRect(208, vy, 110, 84, 16, C_P_SHEET_BTN);
	drawSpecTextCenteredMid(gFPlayerLabelBold, "-", 263, vy + 42, C_P_TEXT);
	specHit(208, vy, 110, 84, HA_SHEET_VOL_DOWN);
	bool fPlus = gPlayerSheetRow == 4 && gPlayerSheetCol == 1;
	if (fPlus) fillSpecRoundBorder(882, vy, 110, 84, 16, C_P_TEXT, C_P_SHEET_BTN, 4);
	else fillSpecRoundRect(882, vy, 110, 84, 16, C_P_SHEET_BTN);
	drawSpecTextCenteredMid(gFPlayerLabelBold, "+", 937, vy + 42, C_P_TEXT);
	specHit(882, vy, 110, 84, HA_SHEET_VOL_UP);
	double vol = std::max(0.0, std::min(150.0, gPlayer.volume()));
	const int bx = 328, by = vy + 34, bw = 474, bh = 16, br = 8;
	fillSpecRoundRect(bx, by, bw, bh, br, C_P_TRACK);
	const int boundary = (int)lround((double)bw * (100.0 / 150.0));
	const int fw = (int)lround((double)bw * (vol / 150.0));
	const int baseW = std::min(fw, boundary);
	if (baseW > 0)
	{
		fillSpecRoundRect(bx, by, std::max(bh, baseW), bh, br, C_P_TEXT);
		if (fw > boundary)
		{
			SDL_Rect bridge = specRect(bx + boundary - std::min(br, baseW), by, std::min(br, baseW), bh);
			fillRect(bridge.x, bridge.y, bridge.w, bridge.h, C_P_TEXT);
		}
	}
	if (fw > boundary)
	{
		int boostW = std::max(1, fw - boundary);
		fillSpecRoundRect(bx + boundary, by, boostW, bh, br, C_P_YELLOW);
		SDL_Rect bridge = specRect(bx + boundary, by, std::min(br, boostW), bh);
		fillRect(bridge.x, bridge.y, bridge.w, bridge.h, C_P_YELLOW);
	}
	// 100% marker: the bar spans 0-150%, so boosts above 100% are visible.
	SDL_Rect tick = specRect(bx + boundary - 1, by - 4, 2, bh + 8);
	fillRect(tick.x, tick.y, tick.w, tick.h, C_P_SECONDARY);
	char pct[16];
	snprintf(pct, sizeof pct, "%d%%", (int)lround(vol));
	drawSpecTextRightMid(gFPlayerLabel, pct, 872, vy + 42, C_P_TEXT);
}
static void drawPlayerMessageSlot(long long nowMs)
{
	bool undoVis = playui::undoAvailable(gUndoState, nowMs);
	playui::Message msg = playui::slotMessage(gHeadphonePauseMsg, undoVis);
	if (msg == playui::Message::Headphones)
	{
		drawSpecTextCenteredMid(gFPlayerBody, "Headphones unplugged. Press A to resume.", 512, 458, C_P_YELLOW);
	}
	else if (msg == playui::Message::Undo)
	{
		fillSpecRoundRect(392, 426, 240, 64, 32, C_P_PANEL);
		drawSpecTextCenteredMid(gFPlayerBodyBold, "Undo skip", 512, 458, C_P_TEXT);
		specHit(392, 420, 240, 76, HA_UNDO_SKIP);
	}
}

static const int kPlayerTabOrder[PLAY_PAGE_COUNT] = {PP_CONTROLS, PP_RELATED, PP_COMMENTS, PP_INFO};
static int playerTabSlot(int page)
{
	for (int i = 0; i < PLAY_PAGE_COUNT; i++)
		if (kPlayerTabOrder[i] == page) return i;
	return 0;
}
static const char* playerTabLabel(int page)
{
	if (page == PP_CONTROLS) return "Player";
	if (page == PP_RELATED) return "Up next";
	if (page == PP_COMMENTS) return "Comments";
	return "Info";
}
static bool playerTabAvailable(int page)
{
	if (page == PP_CONTROLS || page == PP_INFO) return true;
	if (gKidsMode || gOfflinePlayback) return false;
	return true;
}
static int nextPlayerTab(int page, int dir)
{
	int slot = playerTabSlot(page);
	for (int step = 0; step < PLAY_PAGE_COUNT; step++)
	{
		slot = (slot + dir + PLAY_PAGE_COUNT) % PLAY_PAGE_COUNT;
		int p = kPlayerTabOrder[slot];
		if (playerTabAvailable(p)) return p;
	}
	return PP_CONTROLS;
}
static void cyclePlayerTab(int dir)
{
	int p = nextPlayerTab(gPlayPage, dir);
	if (p != gPlayPage) playPageSet(p);
}
static std::string playerSpeedValue()
{
	char b[32];
	snprintf(b, sizeof b, "%.3gx", gPlayer.speed());
	return b;
}
static std::string playerQualityValue()
{
	if (gOfflinePlayback && gOfflineVideoPath.empty() && !gOfflineAudioPath.empty()) return "Music";
	int q = gOfflinePlayback ? gOfflineQuality : gQuality;
	if (q <= 0) return "Music";
	return std::to_string(q) + "p";
}
static void drawPlayerBottomNav()
{
	const int top = compactDockTopPx();
	const int h = compactDockHeightPx();
	SDL_Rect nav = specRect(0, top, 1024, h);
	fillRect(nav.x, nav.y, nav.w, nav.h, C_P_NAV);
	int count = 0;
	for (int i = 0; i < PLAY_PAGE_COUNT; i++)
		if (playerTabAvailable(kPlayerTabOrder[i])) count++;
	if (count <= 0) return;
	int cy = top + 6 + (h - 6) / 2;
	int idx = 0;
	for (int i = 0; i < PLAY_PAGE_COUNT; i++)
	{
		int page = kPlayerTabOrder[i];
		if (!playerTabAvailable(page)) continue;
		int x0 = (idx * 1024) / count;
		int x1 = ((idx + 1) * 1024) / count;
		int cx = (x0 + x1) / 2;
		bool active = gPlayPage == page;
		if (active)
		{
			SDL_Rect bar = specRect(cx - 75, top, 150, 6);
			fillRect(bar.x, bar.y, bar.w, bar.h, C_P_YELLOW);
		}
		drawSpecTextCenteredMid(active ? gFPlayerLabelBold : gFPlayerLabel, playerTabLabel(page), cx, cy,
		                        active ? C_P_TEXT : C_P_SECONDARY);
		specHit(x0, top, x1 - x0, h, HA_PLAY_PAGE, page);
		idx++;
	}
	drawBadgeAt(50, cy, "L");
	drawBadgeAt(974, cy, "R");
}
static void drawPlayerControlsPage(long long nowMs)
{
	(void)nowMs;
	bool offlineMusic = gOfflinePlayback && gOfflineVideoPath.empty() && !gOfflineAudioPath.empty();
	std::string title = displayTitleFor(gMedia.videoId, gMedia.title.empty() ? gMedia.videoId : gMedia.title);
	int fitW = std::max(20, (int)floor(840.0 / gUiScale));
	drawSpecText(gFPlayerTitle, fitHead(gFPlayerTitle, title, fitW), 32, 74, C_P_TEXT);
	std::string ch = gPlayDetails.channel.empty() ? gMedia.uploader : gPlayDetails.channel;
	if (ch.empty()) ch = "Unknown channel";
	drawSpecText(gFPlayerBody, fitHead(gFPlayerBody, ch, fitW), 32, 116, C_P_SECONDARY);

	// Neutral close button + B badge.
	fillSpecRoundRect(904, 28, 88, 88, 20, C_P_PANEL);
	drawSpecIconCentered(IC_CLOSE, 948, 72, 36, C_P_TEXT);
	specHit(904, 28, 88, 88, HA_STOP);
	drawBadgeAt(981, 105, "B");

	// Seek track + knob + generous seek hit area.
	double pos = gPlayer.position();
	if (!std::isfinite(pos) || pos < 0) pos = 0;
	double dur = currentDuration();
	if (!std::isfinite(dur) || dur < 0) dur = 0;
	bool hasDur = dur > 0.0;
	double frac = hasDur ? std::max(0.0, std::min(1.0, pos / dur)) : 0.0;
	fillSpecRoundRect(32, 170, 960, 12, 6, C_P_TRACK);
	if (hasDur)
	{
		int knobX = 32 + (int)lround(960.0 * frac);
		int fillW = knobX - 32;
		if (fillW > 0) fillSpecRoundRect(32, 170, std::min(960, std::max(12, fillW)), 12, 6, C_P_YELLOW);
		fillSpecCircle(knobX, 176, 18, C_P_YELLOW);
	}
	specHit(32, 138, 960, 76, HA_SEEK_ABS, 0);
	drawSpecText(gFPlayerBody, fmtTime(pos), 32, 230, C_P_TEXT);
	drawSpecTextRight(gFPlayerBody, hasDur ? fmtTime(dur) : std::string("--:--"), 992, 230, C_P_SECONDARY);

	// -30 / +30 secondary text controls.
	drawSpecTextCenteredMid(gFPlayerLarge, "-30", 124, 334, C_P_SECONDARY);
	drawBadgeAt(124, 374, "L2");
	specHit(60, 280, 128, 108, HA_SEEK_REL, -30);
	drawSpecTextCenteredMid(gFPlayerLarge, "+30", 900, 334, C_P_SECONDARY);
	drawBadgeAt(900, 374, "R2");
	specHit(836, 280, 128, 108, HA_SEEK_REL, 30);

	// -10 / +10 panel circles with D-pad badges.
	fillSpecCircle(312, 334, 60, C_P_PANEL);
	drawSpecTextCenteredMid(gFPlayerValue, "-10", 312, 334, C_P_TEXT);
	drawBadgeDpadAt(357, 379, true);
	specHit(252, 274, 120, 120, HA_SEEK_REL, -10);
	fillSpecCircle(712, 334, 60, C_P_PANEL);
	drawSpecTextCenteredMid(gFPlayerValue, "+10", 712, 334, C_P_TEXT);
	drawBadgeDpadAt(757, 379, false);
	specHit(652, 274, 120, 120, HA_SEEK_REL, 10);

	// Primary play/pause circle.
	bool paused = gPlayer.paused();
	fillSpecCircle(512, 334, 78, C_P_YELLOW);
	drawSpecIconCentered(paused ? IC_PLAY : IC_PAUSE, 512, 334, 96, C_P_DARK);
	drawBadgeAt(568, 392, "A");
	specHit(434, 256, 156, 156, HA_TOGGLE_PAUSE);

	// Four quick tiles.
	const int tileY = 496, tileH = 168;
	SDL_Color tileBg = C_P_PANEL;
	bool audioOn = offlineMusic ? true : gPlayer.audioOnly();
	if (audioOn) fillSpecRoundBorder(518, tileY, 231, tileH, 20, C_P_TEXT, tileBg, 2);
	else fillSpecRoundRect(518, tileY, 231, tileH, 20, tileBg);
	fillSpecRoundRect(32, tileY, 231, tileH, 20, tileBg);
	fillSpecRoundRect(275, tileY, 231, tileH, 20, tileBg);
	fillSpecRoundRect(761, tileY, 231, tileH, 20, tileBg);
	struct PlayerTile { int x; const char* label; std::string value; int action; const char* badge; int badgeDy; };
	PlayerTile tiles[4] = {
		{32, "Quality", playerQualityValue(), HA_QUALITY_OPEN, "Y", 48},
		{275, "Speed", playerSpeedValue(), HA_PLAYER_SPEED, nullptr, 48},
		{518, "Audio only", audioOn ? "On" : "Off", HA_AUDIO_ONLY, nullptr, 48},
		{761, "Picture, volume", "More", HA_PLAYER_MORE, "X", 120},
	};
	for (int i = 0; i < 4; i++)
	{
		const PlayerTile& t = tiles[i];
		drawSpecText(gFDetailsSize, t.label, t.x + 16, tileY + 56, C_P_SECONDARY);
		SDL_Color vc = (i == 2 && audioOn) ? C_P_YELLOW : C_P_TEXT;
		drawSpecText(gFDetailsModalTitle, t.value, t.x + 16, tileY + 128, vc);
		specHit(t.x, tileY, 231, tileH, t.action);
		if (t.badge) drawBadgeAt(t.x + 231 - 32, tileY + t.badgeDy, t.badge);
	}
	drawPlayerMessageSlot(nowMs);
}

static void drawMiniPlayer()
{
	std::string vid = gPlayDetails.videoId.empty() ? gMedia.videoId : gPlayDetails.videoId;
	std::string origTitle = gPlayDetails.title.empty() ? (gMedia.title.empty() ? vid : gMedia.title) : gPlayDetails.title;
	std::string title = displayTitleFor(vid, origTitle);
	fillSpecCircle(84, 72, 48, C_P_YELLOW);
	bool paused = gPlayer.paused();
	drawSpecIconCentered(paused ? IC_PLAY : IC_PAUSE, 84, 72, 60, C_P_DARK);
	specHit(30, 18, 108, 108, HA_TOGGLE_PAUSE);
	int fitW = std::max(20, (int)floor(804.0 / gUiScale));
	drawSpecText(gFPlayerBodyBold, fitHead(gFPlayerBodyBold, title, fitW), 156, 66, C_P_TEXT);
	double pos = gPlayer.position();
	if (!std::isfinite(pos) || pos < 0) pos = 0;
	double dur = currentDuration();
	if (!std::isfinite(dur) || dur < 0) dur = 0;
	bool hasDur = dur > 0;
	std::string tstr = fmtTime(pos) + " / " + (hasDur ? fmtTime(dur) : std::string("--:--"));
	drawSpecText(gFPlayerLabel, tstr, 156, 102, C_P_SECONDARY);
	fillSpecRoundRect(32, 136, 960, 6, 3, C_P_TRACK);
	if (hasDur)
	{
		double frac = std::max(0.0, std::min(1.0, pos / dur));
		int fw = (int)lround(960.0 * frac);
		if (fw > 0) fillSpecRoundRect(32, 136, std::max(6, std::min(960, fw)), 6, 3, C_P_YELLOW);
	}
}

static void drawPlayerInfoPage()
{
	drawMiniPlayer();
	std::string vid = gPlayDetails.videoId.empty() ? gMedia.videoId : gPlayDetails.videoId;
	bool de = !gKidsMode && gPrefDeArrow && !gExtras.deTitle(vid).empty();
	std::string ch = gPlayDetails.channel.empty() ? gMedia.uploader : gPlayDetails.channel;
	if (ch.empty()) ch = "Unknown channel";
	int fitW = std::max(20, (int)floor((de ? 700.0 : 960.0) / gUiScale));
	drawSpecText(gFPlayerBodyBold, fitHead(gFPlayerBodyBold, ch, fitW), 32, 198, C_P_TEXT);
	if (de) drawSpecTextRight(gFPlayerLabel, "DeArrow title", 992, 198, C_P_SECONDARY);
	std::string meta;
	if (!gPlayDetails.views.empty()) meta += gPlayDetails.views;
	if (!gPlayDetails.published.empty()) meta += (meta.empty() ? "" : "  -  ") + gPlayDetails.published;
	if (!meta.empty())
		drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, meta, (int)floor(960.0 / gUiScale)), 32, 234, C_P_SECONDARY);
	std::string rl = rydLineFor(vid);
	if (!rl.empty())
		drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, rl, (int)floor(960.0 / gUiScale)), 32, 268, C_P_SECONDARY);
	SDL_Rect box = specRect(32, 294, 960, 370);
	fillRoundRect(box.x, box.y, box.w, box.h, std::max(1, PX(20)), C_P_PANEL);
	specHit(32, 294, 960, 370, HA_INFO_DRAG, 0);
	std::string desc = gPlayDetails.description;
	int pad = PX(24);
	if (desc.empty() && (gPlayDetailsReq != 0 || gPlayDetails.videoId.empty()))
	{
		drawSpecTextCenteredMid(gFPlayerBody, "Loading video info...", 512, 479, C_P_SECONDARY);
	}
	else if (desc.empty())
	{
		drawSpecTextCenteredMid(gFPlayerBody, "No description available.", 512, 479, C_P_SECONDARY);
		gPlayInfoMaxScroll = 0;
		gPlayInfoScroll = 0;
	}
	else
	{
		int textW = std::max(20, box.w - 2 * pad);
		auto lines = wrapText(gFPlayerLabel, desc, textW);
		int lineStep = PX(34);
		int vis = std::max(1, (box.h - 2 * pad) / std::max(1, lineStep));
		gPlayInfoMaxScroll = std::max(0, (int)lines.size() - vis);
		gPlayInfoScroll = std::max(0, std::min(gPlayInfoMaxScroll, gPlayInfoScroll));
		SDL_Rect clip{box.x, box.y, box.w, box.h};
		SDL_RenderSetClipRect(gRen, &clip);
		for (int i = 0; i < vis && gPlayInfoScroll + i < (int)lines.size(); i++)
			drawText(gFPlayerLabel, lines[gPlayInfoScroll + i], box.x + pad, box.y + pad + i * lineStep, C_P_TEXT);
		SDL_RenderSetClipRect(gRen, nullptr);
		if (gPlayInfoMaxScroll > 0)
		{
			int sx = box.x + box.w - PX(10);
			fillRoundRect(sx, box.y + pad, PX(4), box.h - 2 * pad, PX(2), C_P_TRACK);
			int thumbH = std::max(PX(30), (box.h - 2 * pad) * vis / std::max(1, (int)lines.size()));
			int thumbY = box.y + pad + (int)lround((double)(box.h - 2 * pad - thumbH) * gPlayInfoScroll / gPlayInfoMaxScroll);
			fillRoundRect(sx, thumbY, PX(4), thumbH, PX(2), C_P_SECONDARY);
		}
	}
}

static void drawPlayerUpNextPage()
{
	drawMiniPlayer();
	const auto& vec = gPlayDetails.related;
	if (vec.empty())
	{
		specHit(32, 162, 960, 502, HA_LIST_DRAG, 0);
		drawSpecTextCenteredMid(gFPlayerBody, gPlayDetails.videoId.empty() ? "Loading related videos..." : "No related videos",
		                        512, 413, C_P_SECONDARY);
		return;
	}
	int total = (int)vec.size();
	listscroll::Metrics m = relatedListMetrics(total);
	syncListScrollForDraw(gPlayRelTop, gPlayRelSel, gPlayRelScroll, m);
	int clipTop = PX(REL_ROWS_Y_PX - 4);
	SDL_Rect clip{0, clipTop, UI_W, DOCK_SPLIT_LOGICAL_Y - clipTop};
	SDL_RenderSetClipRect(gRen, &clip);
	specHit(32, REL_ROWS_Y_PX, 960, searchui::kDockY - REL_ROWS_Y_PX, HA_LIST_DRAG, 0);
	int first = listscroll::firstDrawRow(gPlayRelScroll.offset, REL_ROW_PITCH);
	for (int idx = first; idx < total; idx++)
	{
		int rowY = listscroll::rowTop(idx, gPlayRelScroll.offset, m);
		if (rowY >= searchui::kDockY) break;
		int visTop = listscroll::visibleTop(rowY, m);
		int visH = listscroll::visibleHeight(rowY, m);
		if (visH <= 0) continue;
		const YtItem& it = vec[idx];
		bool selected = idx == gPlayRelSel && gBrowseFocusVisible;
		if (selected) fillSpecRoundBorder(32, rowY, 960, REL_ROW_H, 20, C_P_TEXT, C_P_PANEL, 2);
		else fillSpecRoundRect(32, rowY, 960, REL_ROW_H, 20, C_P_PANEL);
		SDL_Rect tr = specRect(48, rowY + 20, 208, 117);
		SDL_Texture* tex = nullptr;
		if (btValidVideoId(it.videoId))
		{
			gThumbs.ensureSmall(it.videoId);
			tex = gThumbs.smallTexture(it.videoId, gRen);
		}
		if (tex) drawRoundedTexture(tex, tr.x, tr.y, tr.w, tr.h, std::max(1, PX(12)), C_P_PANEL);
		else
		{
			fillRoundRect(tr.x, tr.y, tr.w, tr.h, std::max(1, PX(12)), C_P_SHEET);
			drawSpecIconCentered(IC_PLAY, 152, rowY + 78, 42, C_P_SECONDARY);
		}
		std::string title = displayTitleFor(it.videoId, it.title.empty() ? it.videoId : it.title);
		int titleMax = std::max(20, (int)floor(700.0 / gUiScale));
		drawSpecText(gFPlayerBodyBold, fitHead(gFPlayerBodyBold, title, titleMax), 272, rowY + 66, C_P_TEXT);
		std::string ch = it.channel.empty() ? "Unknown channel" : it.channel;
		int chMax = std::max(20, (int)floor(600.0 / gUiScale));
		drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, ch, chMax), 272, rowY + 108, C_P_SECONDARY);
		if (!it.duration.empty())
		{
			int durMax = std::max(10, (int)floor(96.0 / gUiScale));
			drawSpecTextRight(gFPlayerLabel, fitHead(gFPlayerLabel, it.duration, durMax), 972, rowY + 108, C_P_SECONDARY);
		}
		specHit(32, visTop, 960, visH, HA_CARD, idx);
	}
	SDL_RenderSetClipRect(gRen, nullptr);
}

static void drawPlayerIdleScreen()
{
	gHits.clear();
	if (getenv("BT_DEBUG")) btLog("player: idle redraw pos=%.2f", gPlayer.position());
	SDL_Rect full = specRect(0, 0, 1024, 768);
	fillRect(full.x, full.y, full.w, full.h, C_P_IDLE_BG);
	SDL_Color idleText{107, 107, 107, 255};
	std::string vid = gMedia.videoId;
	std::string title = displayTitleFor(vid, gMedia.title.empty() ? vid : gMedia.title);
	int fitW = std::max(20, (int)floor(960.0 / gUiScale));
	drawSpecText(gFPlayerValue, fitHead(gFPlayerValue, title, fitW), 32, 330, idleText);
	double pos = gPlayer.position();
	if (!std::isfinite(pos) || pos < 0) pos = 0;
	double dur = currentDuration();
	if (!std::isfinite(dur) || dur < 0) dur = 0;
	bool hasDur = dur > 0;
	double frac = hasDur ? std::max(0.0, std::min(1.0, pos / dur)) : 0.0;
	fillSpecRoundRect(32, 362, 960, 4, 2, C_P_PANEL);
	if (hasDur)
	{
		int fw = (int)lround(960.0 * frac);
		if (fw > 0) fillSpecRoundRect(32, 362, std::max(4, std::min(960, fw)), 4, 2, idleText);
	}
	drawSpecText(gFPlayerLabel, fmtTime(pos), 32, 404, idleText);
	drawSpecTextRight(gFPlayerLabel, hasDur ? fmtTime(dur) : std::string("--:--"), 992, 404, idleText);
}

static void drawPlaying()
{
	gHits.clear();
	long long nowMs = btNowMs();
	if (gPlayPage == PP_CONTROLS) drawPlayerControlsPage(nowMs);
	else if (gPlayPage == PP_INFO) drawPlayerInfoPage();
	else if (gPlayPage == PP_RELATED) drawPlayerUpNextPage();
	else drawPlayCommentsPage();
	drawPlayerBottomNav();
	if (gPlayerSheetOpen) drawPlayerSheet();
}

// ======================= Phase 5 browsing UI / actions =======================

static bool isBrowsingState(AppState s)
{
	return s == ST_HOME || s == ST_SEARCH_INPUT || s == ST_SEARCH || s == ST_DETAILS || s == ST_CHANNEL ||
	       s == ST_SUBS || s == ST_CHANNELS || s == ST_YOU || s == ST_HISTORY || s == ST_LIBRARY || s == ST_PLAYLIST ||
	       s == ST_DOWNLOADS || s == ST_IMPORT;
}
static bool isListState(AppState s)
{
	return s == ST_HOME || s == ST_SEARCH || s == ST_CHANNEL || s == ST_SUBS || s == ST_CHANNELS || s == ST_YOU ||
	       s == ST_HISTORY || s == ST_LIBRARY || s == ST_PLAYLIST || s == ST_DOWNLOADS;
}
// D-pad directions that auto-repeat while held. List screens scroll vertically with up/down only;
// the legacy URL input keeps all four directions.
static bool heldNavEligible(AppState st, int b)
{
	if (b != LB_UP && b != LB_DOWN && b != LB_LEFT && b != LB_RIGHT) return false;
	if (st == ST_IDLE) return true;
	if (b != LB_UP && b != LB_DOWN) return false;
	if (st == ST_HOME || st == ST_SUBS)
		return !gFeedSwipeActive && !gFeedSwipeSettling && gFeedSwipeOpenIndex < 0;
	if (st == ST_HISTORY)
		return !gHistClearDialogOpen && gHistMenuIndex < 0 && !gHistSwipeActive && !gHistSwipeSettling &&
		       gHistSwipeOpenIndex < 0;
	if (isListState(st)) return true;
	if (st == ST_DETAILS) return !gDlDialogOpen;
	if (st == ST_PLAYING)
		return !gPlayerSheetOpen && !gPlayerIdle &&
		       (gPlayPage == PP_INFO || gPlayPage == PP_RELATED || gPlayPage == PP_COMMENTS);
	return false;
}

static std::string sanitizeField(const std::string& s)
{
	std::string o;
	for (char c : s)
		if (c != '\t' && c != '\n' && c != '\r') o += c;
	return o;
}

static void saveHistory()
{
	if (gStateDir.empty()) return;
	std::string path = gStateDir + "/history.tsv";
	std::string tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "wb");
	if (!f) return;
	for (const auto& h : gHistory)
		fprintf(f, "%s\t%s\t%s\t%s\n", h.videoId.c_str(), h.duration.c_str(), sanitizeField(h.title).c_str(),
		        sanitizeField(h.channel).c_str());
	fclose(f);
	rename(tmp.c_str(), path.c_str());
}

static void loadHistory()
{
	gHistory.clear();
	if (gStateDir.empty()) return;
	std::ifstream f(gStateDir + "/history.tsv");
	std::string line;
	while (std::getline(f, line) && gHistory.size() < 50)
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		size_t p1 = line.find('\t');
		if (p1 == std::string::npos) continue;
		size_t p2 = line.find('\t', p1 + 1);
		if (p2 == std::string::npos) continue;
		size_t p3 = line.find('\t', p2 + 1);
		if (p3 == std::string::npos) continue;
		YtItem h;
		h.videoId = line.substr(0, p1);
		h.duration = line.substr(p1 + 1, p2 - p1 - 1);
		h.title = line.substr(p2 + 1, p3 - p2 - 1);
		h.channel = line.substr(p3 + 1);
		if (!btValidVideoId(h.videoId)) continue;
		gHistory.push_back(std::move(h));
	}
}

static void recordHistory(const std::string& videoId, const std::string& title, const std::string& channel, double duration)
{
	if (gKidsMode) return;
	if (!btValidVideoId(videoId)) return;
	for (size_t i = 0; i < gHistory.size(); i++)
		if (gHistory[i].videoId == videoId) { gHistory.erase(gHistory.begin() + (long)i); break; }
	YtItem h;
	h.videoId = videoId;
	h.title = title.empty() ? videoId : title;
	h.channel = channel;
	h.duration = duration > 0 ? fmtTime(duration) : "";
	gHistory.insert(gHistory.begin(), std::move(h));
	if (gHistory.size() > 50) gHistory.resize(50);
	saveHistory();
}

static bool isLocalWatchedId(const std::string& videoId)
{
	if (!btValidVideoId(videoId)) return false;
	for (const auto& h : gHistory)
		if (h.videoId == videoId) return true;
	return false;
}

static void filterLocalWatched(std::vector<YtItem>& items)
{
	items.erase(std::remove_if(items.begin(), items.end(), [](const YtItem& it) {
		return !it.isChannel && !it.isPlaylist && isLocalWatchedId(it.videoId);
	}), items.end());
}

static std::string kidsHistoryFilePath()
{
	return gStateDir.empty() ? std::string() : gStateDir + "/kids_history.tsv";
}
static void kidsHistoryClear()
{
	gKidsHistActive = false;
	std::string path = kidsHistoryFilePath();
	if (!path.empty())
	{
		unlink(path.c_str());
		unlink((path + ".tmp").c_str());
	}
}
static void kidsHistoryStart(const std::string& videoId, const std::string& channelId, const std::string& category,
                             double duration)
{
	if (!gKidsMode || !btValidVideoId(videoId)) return;
	if (gKidsHistActive) kidsHistoryFinish(gPlayer.position());
	gKidsHistActive = true;
	gKidsHistVideo = videoId;
	gKidsHistChannel = channelId;
	gKidsHistCat = category.empty() ? "recommended" : category;
	gKidsHistLevel = std::max(0, std::min(2, gPrefKidsLevel));
	gKidsHistStartedAt = (long long)time(nullptr);
	gKidsHistDuration = duration > 0 ? (int)std::lround(std::min(7200.0, duration)) : 0;
}
static void kidsHistoryFinish(double position)
{
	if (!gKidsHistActive) return;
	gKidsHistActive = false;
	std::string path = kidsHistoryFilePath();
	if (gKidsMode && !path.empty() && btValidVideoId(gKidsHistVideo))
	{
		long long watched = 0;
		if (std::isfinite(position) && position > 0) watched = (long long)std::lround(position);
		watched = std::max(0LL, std::min(7200LL, watched));
		int dur = gKidsHistDuration;
		if (dur <= 0 && gMedia.videoId == gKidsHistVideo && gMedia.duration > 0)
			dur = (int)std::lround(std::min(7200.0, gMedia.duration));
		std::vector<std::string> old;
		{
			std::ifstream f(path);
			std::string line;
			while (std::getline(f, line) && old.size() < 399)
			{
				if (!line.empty() && line.back() == '\r') line.pop_back();
				if (!line.empty() && line[0] != '#') old.push_back(line);
			}
		}
		std::string tmp = path + ".tmp";
		FILE* f = fopen(tmp.c_str(), "wb");
		if (f)
		{
			fprintf(f, "# BananaTube local Kids watch activity (video, channel, category, level, started, watched, duration)\n");
			fprintf(f, "%s\t%s\t%s\t%d\t%lld\t%lld\t%d\n", gKidsHistVideo.c_str(),
			        sanitizeField(gKidsHistChannel).substr(0, 40).c_str(),
			        sanitizeField(gKidsHistCat).substr(0, 32).c_str(), gKidsHistLevel,
			        (long long)(gKidsHistStartedAt > 0 ? gKidsHistStartedAt : time(nullptr)), watched, dur);
			for (const auto& line : old) fprintf(f, "%s\n", line.c_str());
			fclose(f);
			if (rename(tmp.c_str(), path.c_str()) == 0)
				btLog("kids: watch activity saved (level=%d watched=%lld dur=%d)", gKidsHistLevel, watched, dur);
			else unlink(tmp.c_str());
		}
	}
	gKidsHistVideo.clear();
	gKidsHistChannel.clear();
	gKidsHistCat.clear();
}
static std::string kidsLookupChannelId(const std::string& videoId)
{
	for (const auto& it : gHomePage.items)
		if (it.videoId == videoId && !it.channelId.empty()) return it.channelId;
	for (const auto& it : gSearchPage.items)
		if (it.videoId == videoId && !it.channelId.empty()) return it.channelId;
	if (gDetailItem.videoId == videoId && !gDetailItem.channelId.empty()) return gDetailItem.channelId;
	return "";
}
static std::string kidsLookupCategoryId(const std::string& videoId)
{
	for (const auto& it : gHomePage.items)
		if (it.videoId == videoId && !it.kidsCategory.empty()) return it.kidsCategory;
	for (const auto& it : gSearchPage.items)
		if (it.videoId == videoId && !it.kidsCategory.empty()) return it.kidsCategory;
	if (gDetailItem.videoId == videoId && !gDetailItem.kidsCategory.empty()) return gDetailItem.kidsCategory;
	if (gPlaybackReturn == ST_SEARCH || gPlaybackReturn == ST_SEARCH_INPUT) return "search";
	if (gPlaybackReturn == ST_HOME)
	{
		int n = std::max(1, homeTabCount());
		int idx = std::max(0, std::min(n - 1, gHomeTopic));
		if (idx > 0)
		{
			auto cats = kidsSelectedCategories(gPrefKidsLevel);
			if (idx - 1 < (int)cats.size()) return cats[idx - 1]->id;
		}
		return "recommended";
	}
	return "recommended";
}

// ---------- Local profile: imported subscriptions / history and signed-out For You ----------
static std::string historyDateLabel(long long epoch)
{
	if (epoch <= 0) return "";
	time_t t = (time_t)epoch;
	struct tm tmv{};
	if (!gmtime_r(&t, &tmv)) return "";
	char b[32];
	if (!strftime(b, sizeof b, "%b %d, %Y", &tmv)) return "";
	return b;
}

static std::vector<YtItem> localCombinedHistory(size_t maxItems)
{
	std::vector<YtItem> out;
	std::unordered_set<std::string> seen;
	size_t limit = maxItems == 0 ? (size_t)-1 : maxItems;
	out.reserve(std::min<size_t>(limit, gHistory.size() + 256));
	for (const auto& it : gHistory)
	{
		if (out.size() >= limit) break;
		if (!btValidVideoId(it.videoId)) continue;
		if (!seen.insert(it.videoId).second) continue;
		out.push_back(it);
	}
	for (const auto& h : gProfile.history())
	{
		if (out.size() >= limit) break;
		if (!btValidVideoId(h.videoId)) continue;
		if (!seen.insert(h.videoId).second) continue;
		YtItem it;
		it.videoId = h.videoId;
		it.title = h.title.empty() ? h.videoId : h.title;
		it.channel = h.channel;
		it.channelId = h.channelId;
		it.published = historyDateLabel(h.watchedAt);
		out.push_back(std::move(it));
	}
	filterBlockedItems(out);
	return out;
}

static void refreshLocalSubsView()
{
	resetFeedSwipe();
	gSubs.page = YtPage{};
	gSubs.page.items = gProfile.subscriptionFeed();
	filterLocalWatched(gSubs.page.items);
	filterBlockedItems(gSubs.page.items);
	bool building = gProfile.recBuilding();
	bool staleFeed = gProfile.subsCount() > 0 && gProfile.subFeedBuiltAt() <= 0;
	bool failed = gSubs.page.items.empty() && !building && !gProfile.recError().empty();
	gSubs.loading = gSubs.page.items.empty() && (building || (staleFeed && !failed));
	gSubs.loaded = !gSubs.loading;
	gSubs.loadingMore = false;
	gSubs.moreError.clear();
	gSubs.error = failed ? gProfile.recError() : "";
	if (gSubs.page.items.empty()) { gSubsSel = 0; resetListScroll(gSubsTop, gSubsScroll); }
	else
	{
		gSubsSel = std::max(0, std::min((int)gSubs.page.items.size() - 1, gSubsSel));
		clampListTop(gSubsTop, gSubsSel, (int)gSubs.page.items.size(), SUBS_VISIBLE);
	}
	gBottomDirty = true;
	btLog("ui: local subscription feed loaded %zu items (subs=%zu building=%d)", gSubs.page.items.size(),
	      gProfile.subsCount(), building ? 1 : 0);
}

static void sortChannelsForYou(std::vector<YtItem>& items)
{
	if (items.size() < 2) return;
	auto lower = [](const std::string& s) {
		std::string o;
		o.reserve(s.size());
		for (unsigned char c : s) o += (char)((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
		return o;
	};
	std::unordered_map<std::string, double> cidScore, titleScore;
	// Device playback history (newest first).
	for (size_t i = 0; i < gHistory.size() && i < 60; i++)
		if (!gHistory[i].channel.empty())
			titleScore[lower(gHistory[i].channel)] += std::max(1.0, 14.0 - (double)i * 0.3);
	// Imported watch history.
	auto hist = gProfile.history();
	for (size_t i = 0; i < hist.size() && i < 200; i++)
	{
		if (!hist[i].channelId.empty())
			cidScore[hist[i].channelId] += std::max(1.0, 12.0 - (double)i * 0.08);
		if (!hist[i].channel.empty())
			titleScore[lower(hist[i].channel)] += std::max(1.0, 8.0 - (double)i * 0.04);
	}
	// Account watch history already loaded in this session.
	for (size_t i = 0; i < gHist.page.items.size() && i < 100; i++)
	{
		const auto& h = gHist.page.items[i];
		double w = std::max(1.0, 10.0 - (double)i * 0.06);
		if (!h.channelId.empty()) cidScore[h.channelId] += w;
		if (!h.channel.empty()) titleScore[lower(h.channel)] += w * 0.5;
	}
	// Subscription feed order (YouTube's algorithmic feed when signed in, or the locally
	// ranked subscription feed when signed out) is a strong "currently active/relevant" signal.
	for (size_t i = 0; i < gSubs.page.items.size() && i < 80; i++)
	{
		const auto& f = gSubs.page.items[i];
		double w = std::max(0.5, 4.5 - (double)i * 0.06);
		if (!f.channelId.empty()) cidScore[f.channelId] += w;
		if (!f.channel.empty()) titleScore[lower(f.channel)] += w;
	}
	auto scoreOf = [&](const YtItem& it) {
		double sc = 0.0;
		auto ci = cidScore.find(it.channelId);
		if (ci != cidScore.end()) sc += ci->second;
		auto ti = titleScore.find(lower(it.title.empty() ? it.channel : it.title));
		if (ti != titleScore.end()) sc += ti->second;
		return sc;
	};
	std::stable_sort(items.begin(), items.end(), [&](const YtItem& a, const YtItem& b) {
		return scoreOf(a) > scoreOf(b);
	});
}

static void refreshLocalChannelsView()
{
	gChannels.page = YtPage{};
	gChannels.page.items = gProfile.subscriptionItems();
	sortChannelsForYou(gChannels.page.items);
	filterBlockedItems(gChannels.page.items);
	gChannels.loading = false;
	gChannels.loaded = true;
	gChannels.loadingMore = false;
	gChannels.error.clear();
	gChannels.moreError.clear();
	if (gChannels.page.items.empty()) { gChannelsSel = 0; resetListScroll(gChannelsTop, gChannelsScroll); }
	else
	{
		gChannelsSel = std::max(0, std::min((int)gChannels.page.items.size() - 1, gChannelsSel));
		clampListTop(gChannelsTop, gChannelsSel, (int)gChannels.page.items.size(), PAGE_VISIBLE);
	}
	gBottomDirty = true;
	btLog("ui: local channels loaded %zu", gChannels.page.items.size());
}

static void reloadLocalHistoryView()
{
	gHistMenuIndex = -1;
	resetHistorySwipe();
	gHist.page = YtPage{};
	gHist.page.items = localCombinedHistory(0);
	gHist.loading = false;
	gHist.loaded = true;
	gHist.loadingMore = false;
	gHist.error.clear();
	gHist.moreError.clear();
	if (gHist.page.items.empty()) { gHistSel = 0; resetListScroll(gHistTop, gHistScroll); }
	else
	{
		gHistSel = std::max(0, std::min((int)gHist.page.items.size() - 1, gHistSel));
		clampListTop(gHistTop, gHistSel, (int)gHist.page.items.size(), PAGE_VISIBLE);
	}
	gBottomDirty = true;
	btLog("ui: local history loaded %zu items", gHist.page.items.size());
}

// Clears both local playback history (history.tsv) and imported YouTube watch history, keeping
// imported subscriptions and recommendations. Caller updates the visible History view.
static void clearLocalWatchHistoryData(bool reloadLocalView)
{
	gHistory.clear();
	saveHistory();
	gProfile.clearImportedHistory();
	if (reloadLocalView) reloadLocalHistoryView();
}

// Removes one video from local playback history (history.tsv) and imported watch history.
static void removeLocalWatchHistoryItemData(const std::string& videoId)
{
	bool removed = false;
	for (auto it = gHistory.begin(); it != gHistory.end();)
	{
		if (it->videoId == videoId) { it = gHistory.erase(it); removed = true; }
		else ++it;
	}
	if (removed) saveHistory();
	if (gProfile.removeImportedHistory(videoId)) removed = true;
	if (!removed) return;
}

static void removeHistoryItemAt(int idx)
{
	if (gHistClearDialogOpen || gHistClearBusy) return;
	if (idx < 0 || idx >= (int)gHist.page.items.size()) return;
	YtItem item = gHist.page.items[(size_t)idx];
	if (!btValidVideoId(item.videoId)) return;
	gHistMenuIndex = -1;
	resetHistorySwipe();
	if (!gAuth.signedIn())
	{
		removeLocalWatchHistoryItemData(item.videoId);
		reloadLocalHistoryView();
		if (!gHist.page.items.empty())
		{
			gHistSel = std::max(0, std::min((int)gHist.page.items.size() - 1, idx));
			clampListTop(gHistTop, gHistSel, (int)gHist.page.items.size(), PAGE_VISIBLE);
		}
		else { gHistSel = 0; resetListScroll(gHistTop, gHistScroll); }
		showActionToast("Removed from history");
		btLog("ui: local history item removed");
		gBottomDirty = true;
		return;
	}
	if (item.removeToken.empty())
	{
		gHistClearNotice = "Couldn't remove from history";
		gHistClearNoticeUntil = btNowMs() + 4500;
		btLog("ui: account history item remove failed: no remove token");
		gBottomDirty = true;
		return;
	}
	gHist.page.items.erase(gHist.page.items.begin() + idx);
	if (gHist.page.items.empty()) { gHistSel = 0; resetListScroll(gHistTop, gHistScroll); }
	else
	{
		gHistSel = std::max(0, std::min((int)gHist.page.items.size() - 1, idx));
		clampListTop(gHistTop, gHistSel, (int)gHist.page.items.size(), PAGE_VISIBLE);
	}
	uint64_t req = gYt.feedback(item.removeToken);
	gHistPendingRemoves.push_back(HistPendingRemove{req, item, idx});
	showActionToast("Removed from history");
	btLog("ui: account history item remove requested");
	gBottomDirty = true;
}

static void openHistoryItemMenu(int idx)
{
	if (gKidsMode || gState != ST_HISTORY || gHistClearDialogOpen) return;
	if (idx < 0 || idx >= (int)gHist.page.items.size()) return;
	gHistMenuIndex = idx;
	gHistSel = idx;
	resetHistorySwipe();
	gBottomDirty = true;
	btLog("ui: history item menu open");
}

static void handleYtFeedbackResults()
{
	std::vector<YtFeedbackResult> results = gYt.takeFeedbackResults();
	for (const auto& r : results)
	{
		size_t pi = gHistPendingRemoves.size();
		for (size_t i = 0; i < gHistPendingRemoves.size(); i++)
			if (gHistPendingRemoves[i].req == r.id) { pi = i; break; }
		if (pi == gHistPendingRemoves.size()) continue;
		HistPendingRemove pr = gHistPendingRemoves[pi];
		gHistPendingRemoves.erase(gHistPendingRemoves.begin() + (long)pi);
		if (r.ok)
		{
			removeLocalWatchHistoryItemData(pr.item.videoId);
			if (gAuth.signedIn()) gProfile.forgetAccountHistoryItem(pr.item.videoId);
			if (gAuth.signedIn())
			{
				for (auto it = gHist.page.items.begin(); it != gHist.page.items.end();)
				{
					if (it->videoId == pr.item.videoId && it->channelId == pr.item.channelId) it = gHist.page.items.erase(it);
					else ++it;
				}
				if (!gHist.page.items.empty())
					gHistSel = std::max(0, std::min((int)gHist.page.items.size() - 1, gHistSel));
				else { gHistSel = 0; resetListScroll(gHistTop, gHistScroll); }
			}
			btLog("ui: account history item removed");
		}
		else
		{
			btLog("ui: account history item remove failed: %s", r.error.c_str());
			if (gAuth.signedIn() && gState == ST_HISTORY)
			{
				bool exists = false;
				for (const auto& x : gHist.page.items)
					if (x.videoId == pr.item.videoId && x.channelId == pr.item.channelId) { exists = true; break; }
				if (!exists)
				{
					int pos = std::max(0, std::min((int)gHist.page.items.size(), pr.index));
					gHist.page.items.insert(gHist.page.items.begin() + pos, pr.item);
					gHistSel = std::min(pos, (int)gHist.page.items.size() - 1);
					clampListTop(gHistTop, gHistSel, (int)gHist.page.items.size(), PAGE_VISIBLE);
				}
			}
			showActionToast("Couldn't remove from history", 3200);
		}
		gBottomDirty = true;
	}
}

static bool personalHomeAvailable()
{
	if (gKidsMode || !gProfile.hasData()) return false;
	if (gAuth.signedIn())
	{
		// Keep the signed-in TV home visible (and usable) until the local account-backed profile
		// has finished its first build, then switch to the algorithm For You/topic tabs.
		if (gProfile.recBuiltAt() <= 0) return false;
		if (gProfile.recCount() == 0 && gProfile.topicsCount() == 0) return false;
	}
	return true;
}

static bool homeRefreshBusy()
{
	if (gHomeLoading || gHomeRefreshing) return true;
	if (personalHomeAvailable() && gProfile.recBuilding()) return true;
	return false;
}

static bool subsRefreshBusy()
{
	if (gSubsRefreshing) return true;
	if (gAuth.signedIn()) return gSubs.loading;
	return gProfile.recBuilding();
}

static void refreshSubsFeed()
{
	resetFeedSwipe();
	if (gAuth.signedIn())
	{
		gSubsRefreshing = true;
		gSubsRefreshMinUntil = btNowMs() + 500;
		gSubsProfileRefreshPending = false;
		gSubsProfileRefreshSawBuild = false;
		fetchAccountTab(2, true);
		btLog("ui: subscription feed refresh (signed in)");
		gBottomDirty = true;
		return;
	}
	if (gProfile.subsCount() == 0)
	{
		openImport();
		return;
	}
	bool already = gProfile.recBuilding();
	gProfile.refreshRecommendations(true, true);
	gSubsRefreshing = true;
	gSubsRefreshMinUntil = btNowMs() + 500;
	gSubsProfileRefreshPending = true;
	gSubsProfileRefreshSawBuild = false;
	gBottomDirty = true;
	btLog("ui: local subscription feed refresh%s", already ? " (restarting build)" : "");
}

static bool homeIsForYou()
{
	return personalHomeAvailable() && gHomeTopic == 0;
}

static void loadForYouHome(bool requestRefresh)
{
	if (!personalHomeAvailable() || gHomeTopic != 0) return;
	resetFeedSwipe();
	gHomeForYouLoaded = true;
	gHomeProfileDirty = false;
	gHomeReq = 0;
	gHomeContReq = 0;
	gHomeAppending = false;
	if (requestRefresh && !gProfile.recBuilding()) gProfile.refreshRecommendations(true);
	std::vector<YtItem> recs = gProfile.recommendations();
	filterLocalWatched(recs);
	filterHomeShortItems(recs);
	filterBlockedItems(recs);
	gHomeError.clear();
	if (!recs.empty())
	{
		gHomePage = YtPage{};
		gHomePage.items = std::move(recs);
		gHomeLoaded = true;
		gHomeLoading = false;
		gHomeSel = std::max(0, std::min((int)gHomePage.items.size() - 1, gHomeSel));
		resetListScroll(gHomeTop, gHomeScroll);
		ensureListSelectionVisible(gHomeTop, gHomeSel, gHomeScroll,
		                           rowListMetrics((int)gHomePage.items.size(), HOME_VISIBLE, HOME_ROWS_Y_PX));
		btLog("ui: home For You %zu items", gHomePage.items.size());
		gBottomDirty = true;
		return;
	}
	if (gProfile.recBuilding())
	{
		gHomePage = YtPage{};
		gHomeLoaded = false;
		gHomeLoading = true;
		btLog("ui: home For You loading (building)");
		gBottomDirty = true;
		return;
	}
	if (!gProfile.recError().empty())
	{
		gHomePage = YtPage{};
		gHomeLoaded = true;
		gHomeLoading = false;
		gHomeError = gProfile.recError();
		btLog("ui: home For You failed: %s", gHomeError.c_str());
		gBottomDirty = true;
		return;
	}
	if (gProfile.recBuiltAt() > 0)
	{
		gHomePage = YtPage{};
		gHomeLoaded = true;
		gHomeLoading = false;
		gHomeError.clear();
		btLog("ui: home For You empty");
		gBottomDirty = true;
		return;
	}
	gHomePage = YtPage{};
	gHomeLoaded = false;
	gHomeLoading = true;
	gProfile.refreshRecommendations(true);
	btLog("ui: home For You loading (requested build)");
	gBottomDirty = true;
}

static void syncLocalHomeTopics()
{
	uint64_t rv = gProfile.recVersion();
	if (rv == gLocalHomeTopicsSynced) return;
	gLocalHomeTopicsSynced = rv;
	gLocalHomeTopics = gProfile.homeTopics();
}

static void loadLocalHomeTab(int idx, bool requestRefresh)
{
	if (!personalHomeAvailable()) return;
	resetFeedSwipe();
	int n = (int)gLocalHomeTopics.size();
	int total = 1 + n + 1;
	idx = std::max(0, std::min(total - 1, idx));
	gHomeTopic = idx;
	gHomeReq = 0;
	gHomeContReq = 0;
	gHomeAppending = false;
	gHomeForYouLoaded = false;
	gHomeProfileDirty = false;
	if (idx == 0)
	{
		loadForYouHome(requestRefresh);
		return;
	}
	gHomeError.clear();
	if (idx <= n)
	{
		gHomePage = YtPage{};
		gHomePage.items = gLocalHomeTopics[(size_t)idx - 1].items;
		filterLocalWatched(gHomePage.items);
		filterHomeShortItems(gHomePage.items);
		filterBlockedItems(gHomePage.items);
		gHomeLoaded = true;
		gHomeLoading = false;
		gHomeSel = gHomePage.items.empty() ? 0 : std::max(0, std::min((int)gHomePage.items.size() - 1, gHomeSel));
		resetListScroll(gHomeTop, gHomeScroll);
		ensureListSelectionVisible(gHomeTop, gHomeSel, gHomeScroll,
		                           rowListMetrics((int)gHomePage.items.size(), HOME_VISIBLE, HOME_ROWS_Y_PX));
		btLog("ui: home personal topic '%s' (%zu items)", homeTabName(idx).c_str(), gHomePage.items.size());
		gBottomDirty = true;
		return;
	}
	gHomePage = YtPage{};
	gHomePage.items = localCombinedHistory(50);
	gHomeLoaded = true;
	gHomeLoading = false;
	gHomeSel = gHomePage.items.empty() ? 0 : std::max(0, std::min((int)gHomePage.items.size() - 1, gHomeSel));
	resetListScroll(gHomeTop, gHomeScroll);
	ensureListSelectionVisible(gHomeTop, gHomeSel, gHomeScroll,
	                           rowListMetrics((int)gHomePage.items.size(), HOME_VISIBLE, HOME_ROWS_Y_PX));
	btLog("ui: home personal recent (%zu items)", gHomePage.items.size());
	gBottomDirty = true;
}

// Shows the algorithm Home for the current tab; when the signed-in TV shelf fallback is being
// replaced by the account-backed profile, start on For You instead of reusing a shelf index.
static void showProfileHome()
{
	if (!personalHomeAvailable()) return;
	if (gAuth.signedIn() && !gHomePage.sections.empty())
	{
		gHomeTopic = 0;
		gHomeSel = 0;
		resetListScroll(gHomeTop, gHomeScroll);
		gHomeReq = 0;
		gHomeContReq = 0;
		gHomeLoading = false;
		gHomeAppending = false;
		gHomeError.clear();
	}
	int n = homeTabCount();
	if (gHomeTopic < 0 || gHomeTopic >= n)
	{
		gHomeTopic = 0;
		gHomeSel = 0;
		resetListScroll(gHomeTop, gHomeScroll);
	}
	loadLocalHomeTab(gHomeTopic, false);
	gHomeProfileDirty = false;
}

// ---------- Phase 6 local library (account-free Liked / Saved) ----------
static void saveLibrary()
{
	if (gStateDir.empty()) return;
	std::string path = gStateDir + "/library.tsv";
	std::string tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "wb");
	if (!f) { btLog("library: could not write %s", path.c_str()); return; }
	fprintf(f, "# BananaTube local library (liked/saved; never synced to a Google account)\n");
	auto writeList = [&](const char* kind, const std::vector<YtItem>& vec) {
		for (const auto& it : vec)
			if (btValidVideoId(it.videoId))
				fprintf(f, "%s\t%s\t%s\t%s\t%s\n", kind, it.videoId.c_str(), sanitizeField(it.duration).c_str(),
				        sanitizeField(it.title).c_str(), sanitizeField(it.channel).c_str());
	};
	writeList("liked", gLiked);
	writeList("saved", gSaved);
	fclose(f);
	rename(tmp.c_str(), path.c_str());
}

static void loadLibrary()
{
	gLiked.clear();
	gSaved.clear();
	if (gStateDir.empty()) return;
	std::ifstream f(gStateDir + "/library.tsv");
	std::string line;
	while (std::getline(f, line))
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty() || line[0] == '#') continue;
		size_t p1 = line.find('\t');
		if (p1 == std::string::npos) continue;
		size_t p2 = line.find('\t', p1 + 1);
		if (p2 == std::string::npos) continue;
		size_t p3 = line.find('\t', p2 + 1);
		if (p3 == std::string::npos) continue;
		size_t p4 = line.find('\t', p3 + 1);
		if (p4 == std::string::npos) continue;
		std::string kind = line.substr(0, p1);
		YtItem it;
		it.videoId = line.substr(p1 + 1, p2 - p1 - 1);
		it.duration = line.substr(p2 + 1, p3 - p2 - 1);
		it.title = line.substr(p3 + 1, p4 - p3 - 1);
		it.channel = line.substr(p4 + 1);
		if (!btValidVideoId(it.videoId)) continue;
		if (kind != "liked" && kind != "saved") continue;
		auto& vec = kind == "liked" ? gLiked : gSaved;
		bool dup = false;
		for (const auto& ex : vec) if (ex.videoId == it.videoId) { dup = true; break; }
		if (!dup && vec.size() < 200) vec.push_back(std::move(it));
	}
	rebuildLibraryViewsForBlocked();
	btLog("library: loaded liked=%zu saved=%zu", gLiked.size(), gSaved.size());
}

static bool isLikedId(const std::string& id)
{
	for (const auto& it : gLiked) if (it.videoId == id) return true;
	return false;
}
static bool isSavedId(const std::string& id)
{
	for (const auto& it : gSaved) if (it.videoId == id) return true;
	return false;
}

static void toggleLibraryItem(bool liked, const std::string& id, const std::string& title, const std::string& channel, const std::string& duration)
{
	if (!btValidVideoId(id)) return;
	auto& vec = liked ? gLiked : gSaved;
	for (size_t i = 0; i < vec.size(); i++)
	{
		if (vec[i].videoId == id)
		{
			vec.erase(vec.begin() + (long)i);
			saveLibrary();
			rebuildLibraryViewsForBlocked();
			btLog("library: %s removed %s (count=%zu)", liked ? "liked" : "saved", id.c_str(), vec.size());
			gBottomDirty = true;
			return;
		}
	}
	YtItem it;
	it.videoId = id;
	it.title = title.empty() ? id : title;
	it.channel = channel;
	it.duration = duration;
	vec.insert(vec.begin(), it);
	if (vec.size() > 200) vec.resize(200);
	saveLibrary();
	rebuildLibraryViewsForBlocked();
	btLog("library: %s added %s (count=%zu)", liked ? "liked" : "saved", id.c_str(), vec.size());
	gBottomDirty = true;
}

static void toggleLikeCurrent()
{
	if (gKidsMode) return;
	if (gState != ST_PLAYING || !btValidVideoId(gMedia.videoId)) return;
	std::string title = gPlayDetails.title.empty() ? gMedia.title : gPlayDetails.title;
	std::string ch = gPlayDetails.channel.empty() ? gMedia.uploader : gPlayDetails.channel;
	double d = gPlayer.duration() > 0 ? gPlayer.duration() : gMedia.duration;
	toggleLibraryItem(true, gMedia.videoId, title, ch, d > 0 ? fmtTime(d) : "");
}
static void toggleSaveCurrent()
{
	if (gKidsMode) return;
	if (gState != ST_PLAYING || !btValidVideoId(gMedia.videoId)) return;
	std::string title = gPlayDetails.title.empty() ? gMedia.title : gPlayDetails.title;
	std::string ch = gPlayDetails.channel.empty() ? gMedia.uploader : gPlayDetails.channel;
	double d = gPlayer.duration() > 0 ? gPlayer.duration() : gMedia.duration;
	toggleLibraryItem(false, gMedia.videoId, title, ch, d > 0 ? fmtTime(d) : "");
}
static void toggleLibraryFromDetails(bool liked)
{
	if (gKidsMode || gAuth.signedIn() || gState != ST_DETAILS || !btValidVideoId(gDetailItem.videoId)) return;
	std::string title = gDetails.title.empty() ? gDetailItem.title : gDetails.title;
	std::string ch = gDetails.channel.empty() ? gDetailItem.channel : gDetails.channel;
	std::string dur = gDetailItem.duration;
	if (dur.empty() && gCurrentVideoId == gDetailItem.videoId && gPlayer.duration() > 0) dur = fmtTime(gPlayer.duration());
	toggleLibraryItem(liked, gDetailItem.videoId, title, ch, dur);
	bool nowOn = liked ? isLikedId(gDetailItem.videoId) : isSavedId(gDetailItem.videoId);
	detailsSetMessage(liked ? detailsui::likeMessage(nowOn) : detailsui::saveMessage(nowOn));
}

// ---------- Phase 6 third-party metadata display helpers ----------
static std::string fmtCount(long long n)
{
	char b[32];
	if (n >= 1000000) snprintf(b, sizeof b, "%.1fM", (double)n / 1000000.0);
	else if (n >= 1000) snprintf(b, sizeof b, "%.1fK", (double)n / 1000.0);
	else snprintf(b, sizeof b, "%lld", n);
	return b;
}
static std::string displayTitleFor(const std::string& id, const std::string& original)
{
	if (gKidsMode) return original;
	if (gPrefDeArrow && btValidVideoId(id))
	{
		std::string t = gExtras.deTitle(id);
		if (!t.empty()) return t;
	}
	return original;
}
static std::string rydLineFor(const std::string& id)
{
	if (gKidsMode) return "";
	if (!gPrefRyd || !btValidVideoId(id)) return "";
	RydInfo r = gExtras.ryd(id);
	if (r.ok)
	{
		char b[160];
		snprintf(b, sizeof b, "%s likes | %s dislikes | rating %.2f/5 (RYD)", fmtCount(r.likes).c_str(),
		         fmtCount(r.dislikes).c_str(), r.rating);
		return b;
	}
	if (!gExtras.rydTried(id)) return "Return YouTube Dislike: loading...";
	return "Return YouTube Dislike: no data";
}

static void setVideoFillMode(bool on)
{
	if (gShortsMode) return;
	if (gVideoFill == on) return;
	if (!gPlayer.setFillMode(on)) return;
	gVideoFill = on;
	gVideoNeedsRedraw = true;
	gBottomDirty = true;
	btLog("player: screen mode %s", on ? "Fill" : "Fit");
}

static void toggleAudioOnly()
{
	if (gState != ST_PLAYING) return;
	if (gOfflinePlayback && gOfflineVideoPath.empty() && !gOfflineAudioPath.empty()) return;
	bool want = !gPlayer.audioOnly();
	if (!gPlayer.setAudioOnly(want)) return;
	gTopArtShown = want ? "#audioonly" : "#video";
	if (want)
	{
		clearTopScreen();
		gTopChromeKey.clear();
		gTopOverlayDirty = true;
		sbToastSet("Audio-only mode ON - video decode off; tap Audio only to restore", 3500);
	}
	else
	{
		gRenderPending = false;
		gVideoNeedsRedraw = true;
		sbToastSet("Video restored", 1800);
	}
	gLastProgressMs = btNowMs();
	gBottomDirty = true;
	btLog("player: audio-only %s at %.2f s", want ? "on" : "off", gPlayer.position());
}

static const std::vector<YtItem>& homeItems()
{
	if (gKidsMode || personalHomeAvailable()) return gHomePage.items;
	if (gAuth.signedIn())
	{
		int si = gHomeTopic - 1;
		if (si >= 0 && si < (int)gHomePage.sections.size()) return gHomePage.sections[si].items;
	}
	return gHomePage.items;
}
static int homeTabCount()
{
	if (gKidsMode)
		return 1 + (int)kidsSelectedCategories(gPrefKidsLevel).size();
	if (personalHomeAvailable()) return 1 + (int)gLocalHomeTopics.size() + 1;
	if (gAuth.signedIn()) return 1 + (int)gHomePage.sections.size();
	return HOME_TOPIC_COUNT;
}
static int recentHomeTabIndex()
{
	if (personalHomeAvailable()) return std::max(0, homeTabCount() - 1);
	return HOME_TOPIC_COUNT - 1;
}
static std::string homeTabName(int idx)
{
	if (gKidsMode)
	{
		if (idx <= 0) return "Recommended";
		auto cats = kidsSelectedCategories(gPrefKidsLevel);
		int ci = idx - 1;
		if (ci >= 0 && ci < (int)cats.size()) return cats[ci]->name;
		return "Recommended";
	}
	if (personalHomeAvailable())
	{
		if (idx <= 0) return "For You";
		int n = (int)gLocalHomeTopics.size();
		if (idx >= 1 && idx <= n)
		{
			const LocalHomeTopic& t = gLocalHomeTopics[(size_t)idx - 1];
			return t.name.empty() ? t.id : t.name;
		}
		if (idx == n + 1) return "Recent";
		return "";
	}
	if (idx <= 0) return "All";
	if (gAuth.signedIn())
	{
		int si = idx - 1;
		if (si >= 0 && si < (int)gHomePage.sections.size() && !gHomePage.sections[si].title.empty())
			return gHomePage.sections[si].title;
		return "More";
	}
	if (idx < HOME_TOPIC_COUNT) return kHomeTopics[idx].name;
	return "All";
}
static void refreshRecentTopic()
{
	if (gKidsMode) return;
	if (personalHomeAvailable())
	{
		if (gHomeTopic == recentHomeTabIndex()) loadLocalHomeTab(gHomeTopic, false);
		return;
	}
	if (!gAuth.signedIn() && gHomeTopic >= 0 && gHomeTopic < HOME_TOPIC_COUNT &&
	    kHomeTopics[gHomeTopic].query == nullptr)
	{
		gHomePage = YtPage{};
		gHomePage.items = localCombinedHistory(50);
		gHomeSel = std::max(0, std::min(gHomeSel, (int)gHomePage.items.size() - 1));
		resetListScroll(gHomeTop, gHomeScroll);
		gHomeLoaded = true;
		gHomeLoading = false;
		gBottomDirty = true;
	}
}

static const std::vector<YtItem>* feedSwipeItemsForState(AppState st)
{
	if (st == ST_HOME) return &homeItems();
	if (st == ST_SUBS) return &gSubs.page.items;
	return nullptr;
}

static bool feedSwipeItemEligible(const YtItem& it)
{
	return feedui::markWatchedEligible(markWatchedFeatureAvailable(), it.isChannel, it.isPlaylist) &&
	       btValidVideoId(it.videoId);
}

static void eraseFeedItemById(std::vector<YtItem>& items, const std::string& videoId)
{
	items.erase(std::remove_if(items.begin(), items.end(), [&](const YtItem& it) {
		return !it.isChannel && !it.isPlaylist && it.videoId == videoId;
	}), items.end());
}

// Signed-out only: record a full watch in local history and remove the item from the current list.
// No recommendation rebuild is started here: the user may mark several videos in a row and can refresh
// the feed themselves when they want to.
static void markWatchedFromFeed(AppState st, int idx, const std::string& expectedVideoId)
{
	if (!markWatchedFeatureAvailable()) return;
	const std::vector<YtItem>* items = feedSwipeItemsForState(st);
	if (!items || idx < 0 || idx >= (int)items->size()) return;
	YtItem item = (*items)[(size_t)idx];
	if (item.videoId != expectedVideoId || !feedSwipeItemEligible(item)) return;
	double duration = (double)std::max(0, parseDurationSec(item.duration));
	recordHistory(item.videoId, item.title.empty() ? item.videoId : item.title, item.channel, duration);
	gProfile.ignoreCurrentHistoryEdit();
	if (st == ST_HOME)
	{
		bool recentTab = personalHomeAvailable()
		                     ? (gHomeTopic == recentHomeTabIndex())
		                     : (gHomeTopic >= 0 && gHomeTopic < HOME_TOPIC_COUNT && kHomeTopics[gHomeTopic].query == nullptr);
		if (recentTab)
		{
			refreshRecentTopic();
		}
		else
		{
			auto& vec = gHomePage.items;
			eraseFeedItemById(vec, item.videoId);
			if (vec.empty())
			{
				gHomeSel = 0;
				resetListScroll(gHomeTop, gHomeScroll);
			}
			else
			{
				gHomeSel = std::max(0, std::min((int)vec.size() - 1, gHomeSel));
				clampListTop(gHomeTop, gHomeSel, (int)vec.size(), HOME_VISIBLE);
			}
		}
	}
	else if (st == ST_SUBS)
	{
		auto& vec = gSubs.page.items;
		eraseFeedItemById(vec, item.videoId);
		if (vec.empty())
		{
			gSubsSel = 0;
			resetListScroll(gSubsTop, gSubsScroll);
		}
		else
		{
			gSubsSel = std::max(0, std::min((int)vec.size() - 1, gSubsSel));
			clampListTop(gSubsTop, gSubsSel, (int)vec.size(), SUBS_VISIBLE);
		}
	}
	btLog("ui: marked watched from %s id=%s history=%zu", st == ST_HOME ? "home" : "subscriptions",
	      item.videoId.c_str(), gHistory.size());
	showActionToast("Marked as watched");
	gBottomDirty = true;
}

static void reloadHomeFeed(bool keepVisible)
{
	resetFeedSwipe();
	btLog("ui: home refresh requested (%s%s)", homeTabName(gHomeTopic).c_str(), keepVisible ? ", keep list" : "");
	if (gKidsMode)
	{
		if (keepVisible && gHomeLoaded && !gHomePage.items.empty())
		{
			gHomeRefreshing = true;
			gHomeRefreshingMinUntil = btNowMs() + 500;
			gHomeProfileRefreshPending = false;
			gHomeProfileRefreshSawBuild = false;
			selectHomeTopic(gHomeTopic, true, true);
			gBottomDirty = true;
			return;
		}
		gHomeRefreshing = false;
		gHomeProfileRefreshPending = false;
		gHomeProfileRefreshSawBuild = false;
		selectHomeTopic(gHomeTopic, true);
		return;
	}
	if (personalHomeAvailable())
	{
		if (gHomeTopic == recentHomeTabIndex())
		{
			// Recent is already local; show the spinner briefly while re-reading it.
			gHomeRefreshing = true;
			gHomeRefreshingMinUntil = btNowMs() + 1000;
			gHomeProfileRefreshPending = false;
			gHomeProfileRefreshSawBuild = false;
			gHomeRefreshResetTopic = -1;
			loadLocalHomeTab(gHomeTopic, false);
			if (gAuth.signedIn()) gProfile.requestAccountSync(true);
			btLog("ui: home recent refresh requested");
			gBottomDirty = true;
			return;
		}
		// Manual refresh bypasses the helper's caches and rebuilds For You plus every
		// personal topic tab; a fresh request supersedes any in-flight cached build.
		gProfile.refreshRecommendations(true, true);
		if (gAuth.signedIn()) gProfile.requestAccountSync(true);
		gHomeRefreshing = true;
		gHomeRefreshingMinUntil = btNowMs() + 500;
		gHomeProfileRefreshPending = true;
		gHomeProfileRefreshSawBuild = false;
		gHomeRefreshResetTopic = gHomeTopic;
		if (!keepVisible)
		{
			gHomeSel = 0;
			resetListScroll(gHomeTop, gHomeScroll);
		}
		loadLocalHomeTab(gHomeTopic, false);
		btLog("ui: home personal feed refresh requested (%s%s)", homeTabName(gHomeTopic).c_str(),
		      keepVisible ? ", keep list" : "");
		gBottomDirty = true;
		return;
	}
	if (gAuth.signedIn())
	{
		// TV shelves remain the signed-in fallback until the account-backed profile has built;
		// a manual refresh also asks the background sync for fresh account subscriptions/history.
		gProfile.requestAccountSync(true);
		if (gProfile.hasData() && !gProfile.recBuilding()) gProfile.refreshRecommendations(true, true);
		if (keepVisible && gHomeLoaded && !homeItems().empty())
		{
			gHomeRefreshRestoreTopic = gHomeTopic;
			gHomeError.clear();
			gHomeRefreshing = true;
			gHomeRefreshingMinUntil = btNowMs() + 500;
			gHomeProfileRefreshPending = false;
			gHomeProfileRefreshSawBuild = false;
			gHomeAppending = false;
			gHomeReq = gYt.homeFeed();
			btLog("ui: home refresh keep list (signed in TV fallback)");
			gBottomDirty = true;
			return;
		}
		gHomeRefreshRestoreTopic = gHomeTopic;
		gHomeTopic = 0;
		gHomeSel = 0;
		resetListScroll(gHomeTop, gHomeScroll);
		gHomeError.clear();
		gHomePage = YtPage{};
		gHomeLoaded = false;
		gHomeLoading = true;
		gHomeAppending = false;
		gHomeReq = gYt.homeFeed();
		btLog("ui: home All loading (signed in TV fallback)");
		gBottomDirty = true;
		return;
	}
	if (gHomeTopic == recentHomeTabIndex())
	{
		gHomeRefreshing = true;
		gHomeRefreshingMinUntil = btNowMs() + 1000;
		gHomeProfileRefreshPending = false;
		gHomeProfileRefreshSawBuild = false;
		selectHomeTopic(gHomeTopic, true, keepVisible);
		btLog("ui: home recent refresh requested");
		gBottomDirty = true;
		return;
	}
	if (keepVisible && gHomeLoaded && !homeItems().empty())
	{
		gHomeRefreshing = true;
		gHomeRefreshingMinUntil = btNowMs() + 500;
		gHomeProfileRefreshPending = false;
		gHomeProfileRefreshSawBuild = false;
		selectHomeTopic(gHomeTopic, true, true);
		btLog("ui: home topic refresh requested (keep list, %s)", homeTabName(gHomeTopic).c_str());
		gBottomDirty = true;
		return;
	}
	selectHomeTopic(gHomeTopic, true);
}

static void selectHomeTopic(int idx, bool force, bool keepVisible)
{
	setBrowseFocusVisible(false);
	gHomeRefreshRestoreTopic = -1;
	int n = homeTabCount();
	idx = std::max(0, std::min(n - 1, idx));
	if (!force && idx == gHomeTopic && (gHomeLoaded || gHomeLoading)) return;
	resetFeedSwipe();
	gHomeTopic = idx;
	if (!keepVisible)
	{
		gHomeSel = 0;
		resetListScroll(gHomeTop, gHomeScroll);
	}
	gHomeError.clear();
	gHomeForYouLoaded = false;
	homeChipEnsureVisible(idx);
	if (gKidsMode)
	{
		if (!keepVisible)
		{
			gHomePage = YtPage{};
			gHomeLoaded = false;
			gHomeLoading = true;
		}
		gHomeAppending = false;
		gHomeReq = 0;
		gHomeContReq = 0;
		auto selected = kidsSelectedCategories(gPrefKidsLevel);
		std::string activeId = (idx > 0 && idx - 1 < (int)selected.size()) ? selected[idx - 1]->id : "";
		std::string mode = activeId.empty() ? "recommended" : "category";
		std::string cacheKey = std::to_string(gPrefKidsLevel) + "|" + mode + "|" + (mode == "category" ? activeId : "*");
		for (const KidsCategoryDef* c : selected)
		{
			cacheKey += "|";
			cacheKey += c->id;
		}
		if (!force)
		{
			auto ci = gKidsFeedCache.find(cacheKey);
			long long nowMs = btNowMs();
			if (ci != gKidsFeedCache.end() && ci->second.atMs > 0 && nowMs >= ci->second.atMs &&
			    nowMs - ci->second.atMs < KIDS_FEED_CACHE_TTL_MS && !ci->second.items.empty())
			{
				gHomePage = YtPage{};
				gHomePage.items = ci->second.items;
				gHomeLoaded = true;
				gHomeLoading = false;
				gHomeAppending = false;
				gHomeError.clear();
				gHomeReq = 0;
				gHomeContReq = 0;
				gKidsHomeReq = 0;
				gKidsFeed.cancel();
				gKidsFeedSeenVer = gKidsFeed.version();
				gKidsPendingCacheKey.clear();
				btLog("ui: kids home cached %zu items (%s)", gHomePage.items.size(), homeTabName(idx).c_str());
				gBottomDirty = true;
				return;
			}
		}
		auto toFeedCat = [](const KidsCategoryDef* c) {
			KidsFeedCategory rc;
			rc.id = c->id;
			rc.name = c->name;
			for (const auto& b : c->buckets)
			{
				KidsFeedBucket rb;
				rb.label = b.label ? b.label : "";
				for (const char* ch : b.channels)
					if (ch && *ch) rb.channels.emplace_back(ch);
				for (const char* q : b.queries)
					if (q && *q) rb.queries.emplace_back(q);
				rb.searchOnly = b.searchOnly;
				rc.buckets.push_back(std::move(rb));
			}
			return rc;
		};
		std::vector<KidsFeedCategory> reqCats;
		if (mode == "recommended")
		{
			for (const KidsCategoryDef* c : selected) reqCats.push_back(toFeedCat(c));
		}
		else
		{
			for (const KidsCategoryDef* c : selected)
				if (activeId == c->id) { reqCats.push_back(toFeedCat(c)); break; }
		}
		std::vector<std::string> allowed = kidsAllowedChannelsForLevel(gPrefKidsLevel);
		long long nonce = (long long)time(nullptr) * 131 + (long long)(++gKidsFeedNonce) * 17 + (long long)gPrefKidsLevel;
		gKidsPendingCacheKey = cacheKey;
		gKidsHomeReq = gKidsFeed.request(gPrefKidsLevel, mode, mode == "category" ? activeId : "", reqCats, allowed, nonce);
		btLog("ui: kids home '%s' loading (mode=%s)", homeTabName(idx).c_str(), mode.c_str());
		gBottomDirty = true;
		return;
	}
	if (personalHomeAvailable())
	{
		loadLocalHomeTab(idx, false);
		gBottomDirty = true;
		return;
	}
	if (gAuth.signedIn())
	{
		if (idx == 0)
		{
			if (!keepVisible)
			{
				gHomePage = YtPage{};
				gHomeLoaded = false;
				gHomeLoading = true;
			}
			gHomeAppending = false;
			gHomeReq = gYt.homeFeed();
			btLog("ui: home All loading (signed in)");
		}
		else
		{
			gHomeLoading = false;
			gHomeLoaded = true;
			btLog("ui: home shelf %d '%s' (%zu items)", idx, homeTabName(idx).c_str(), homeItems().size());
		}
	}
	else if (kHomeTopics[idx].query == nullptr)
	{
		gHomeLoading = false;
		gHomeLoaded = true;
		gHomePage = YtPage{};
		gHomePage.items = localCombinedHistory(50);
		btLog("ui: home topic %s (%zu local items)", homeTabName(idx).c_str(), gHomePage.items.size());
	}
	else
	{
		if (!keepVisible)
		{
			gHomePage = YtPage{};
			gHomeLoaded = false;
			gHomeLoading = true;
		}
		gHomeAppending = false;
		gHomeReq = gYt.search(kHomeTopics[idx].query, "");
		btLog("ui: home topic %s loading (query='%s')", homeTabName(idx).c_str(), kHomeTopics[idx].query);
	}
	gBottomDirty = true;
}

static void kidsPollFeed()
{
	gKidsFeed.poll();
	uint64_t v = gKidsFeed.version();
	if (v == gKidsFeedSeenVer) return;
	gKidsFeedSeenVer = v;
	uint64_t rid = gKidsFeed.resultId();
	if (!gKidsMode || rid == 0 || rid != gKidsHomeReq) return;
	gKidsHomeReq = 0;
	gHomeLoading = false;
	gHomeAppending = false;
	gHomeReq = 0;
	gHomeContReq = 0;
	std::string cacheKey = gKidsPendingCacheKey;
	gKidsPendingCacheKey.clear();
	if (!gKidsFeed.resultError().empty())
	{
		gHomeError = gKidsFeed.resultError();
		if (!(gHomeRefreshing && gHomeLoaded && !gHomePage.items.empty()))
		{
			gHomeLoaded = false;
			gHomePage = YtPage{};
			gHomeSel = 0;
			resetListScroll(gHomeTop, gHomeScroll);
		}
		btLog("ui: kids home failed: %s", gHomeError.c_str());
	}
	else
	{
		YtPage p;
		std::unordered_set<std::string> seen;
		for (const auto& it : gKidsFeed.resultItems())
		{
			if (!kidsItemAllowed(it)) continue;
			if (!seen.insert(it.videoId).second) continue;
			p.items.push_back(it);
			if (p.items.size() >= MAX_LIST_ITEMS) break;
		}
		gHomePage = std::move(p);
		gHomeSel = 0;
		resetListScroll(gHomeTop, gHomeScroll);
		gHomeLoaded = true;
		gHomeError.clear();
		if (!gHomePage.items.empty() && !cacheKey.empty())
		{
			KidsFeedCacheEntry entry;
			entry.atMs = btNowMs();
			entry.items = gHomePage.items;
			gKidsFeedCache[cacheKey] = std::move(entry);
		}
		btLog("ui: kids home loaded %zu items (%s)", gHomePage.items.size(), homeTabName(gHomeTopic).c_str());
	}
	gBottomDirty = true;
}

static void onAuthChanged()
{
	bool s = gAuth.signedIn();
	gProfile.setSignedIn(s);
	resetFeedSwipe();
	gWatch.cancel();
	gSubs = AccountListState{};
	gChannels = AccountListState{};
	gHist = AccountListState{};
	gPlaylists = AccountListState{};
	gPlaylistItems = AccountListState{};
	gPlaylistBrowseId.clear();
	gPlaylistTitle.clear();
	gPlaylistSel = 0;
	resetListScroll(gPlaylistTop, gPlaylistScroll);
	gChannelsSel = 0;
	resetListScroll(gChannelsTop, gChannelsScroll);
	gSubsSel = 0;
	gHistSel = 0;
	resetListScroll(gSubsTop, gSubsScroll);
	resetListScroll(gHistTop, gHistScroll);
	gDockFocus = -1;
	gYouSel = 0;
	gYouFocusVisible = false;
	gLibTab = 0;
	gLibSel = 0;
	resetListScroll(gLibTop, gLibScroll);
	if (!s)
	{
		if (gState == ST_PLAYLIST || gState == ST_HISTORY || gState == ST_SUBS) gState = ST_YOU;
		if (gState == ST_SB_SETTINGS && (gSbReturnState == ST_PLAYLIST || gSbReturnState == ST_HISTORY || gSbReturnState == ST_SUBS))
			gSbReturnState = ST_YOU;
	}
	if (gState == ST_CHANNELS || (gState == ST_SB_SETTINGS && gSbReturnState == ST_CHANNELS))
	{
		if (s) fetchAccountChannels(false);
		else refreshLocalChannelsView();
	}
	gHomeLoaded = false;
	gHomeLoading = false;
	gHomeAppending = false;
	gHomePage = YtPage{};
	gHomeReq = 0;
	gHomeContReq = 0;
	gHomeError.clear();
	gHomeTopic = 0;
	gHomeSel = 0;
	resetListScroll(gHomeTop, gHomeScroll);
	gHomeChipScroll = 0;
	gHomeChipDragging = false;
	gHomeProfileDirty = false;
	homeRefreshStateReset();
	if (gKidsMode) { gKidsHomeReq = 0; gKidsFeed.cancel(); gKidsFeedSeenVer = gKidsFeed.version(); gKidsPendingCacheKey.clear(); }
	if (gState == ST_HOME || (gState == ST_SB_SETTINGS && gSbReturnState == ST_HOME))
		selectHomeTopic(0, true);
	if (gKidsMode) btLog("auth: signed %s; Kids Home reloaded", s ? "in" : "out");
	else if (!s && gProfile.hasData()) btLog("auth: signed out; Home switched to For You (local profile)");
	else if (s && personalHomeAvailable()) btLog("auth: signed in; Home switched to For You (local account profile)");
	else if (s) btLog("auth: signed in; Home switched to All (personalised TV; account profile sync/build pending)");
	else btLog("auth: signed out; Home switched to All (trending)");
	gBottomDirty = true;
}

static void navPush(AppState from)
{
	if (!isBrowsingState(from) || from == ST_SEARCH_INPUT) return;
	gNavStack.push_back(from);
	if (gNavStack.size() > 24) gNavStack.erase(gNavStack.begin());
}

static void navBackOrHome()
{
	gDockFocus = -1;
	if (!gNavStack.empty())
	{
		AppState s = gNavStack.back();
		gNavStack.pop_back();
		gState = isBrowsingState(s) ? s : ST_HOME;
	}
	else gState = ST_HOME;
	if (gKidsMode && !kidsStateAllowed(gState)) gState = ST_HOME;
	if (gState == ST_HOME)
	{
		gNavStack.clear();
		if (!gKidsMode && personalHomeAvailable())
		{
			if (gHomeProfileDirty || (gAuth.signedIn() && !gHomePage.sections.empty())) showProfileHome();
			else if (gHomeTopic == recentHomeTabIndex()) refreshRecentTopic();
			if (!gHomeLoaded && !gHomeLoading) selectHomeTopic(gHomeTopic, true);
		}
		else
		{
			if (!gHomeLoaded && !gHomeLoading) selectHomeTopic(gHomeTopic, true);
			else if (!gKidsMode && !gAuth.signedIn() && gHomeTopic == recentHomeTabIndex()) refreshRecentTopic();
		}
	}
	if (!gKidsMode && !gAuth.signedIn() && gState == ST_PLAYLIST) gState = ST_YOU;
	if (gState == ST_YOU) gYouFocusVisible = false;
	if (!gKidsMode && !gAuth.signedIn())
	{
		if (gState == ST_SUBS) refreshLocalSubsView();
		else if (gState == ST_CHANNELS) refreshLocalChannelsView();
		else if (gState == ST_HISTORY) reloadLocalHistoryView();
	}
	if (!gKidsMode && !gAuth.signedIn() && gState == ST_IMPORT)
	{
		if (!gProfile.importSessionActive())
		{
			gImportClearConfirmUntil = 0;
			gImportNotice.clear();
			gImportNoticeUntil = 0;
			gProfile.startImportSession((int)getpid());
		}
	}
	btLog("ui: back -> state=%d (stack=%zu)", (int)gState, gNavStack.size());
	gBottomDirty = true;
}

static void goHome()
{
	resetFeedSwipe();
	gDockFocus = -1;
	gNavStack.clear();
	gDlDialogOpen = false;
	gState = ST_HOME;
	if (!gKidsMode && personalHomeAvailable())
	{
		showProfileHome();
		gBottomDirty = true;
		return;
	}
	if (!gKidsMode && !gAuth.signedIn())
	{
		if (gHomeTopic == 0 && gHomeForYouLoaded)
		{
			gHomeForYouLoaded = false;
			gHomePage = YtPage{};
			gHomeLoaded = false;
			gHomeLoading = false;
			gHomeError.clear();
			selectHomeTopic(0, true);
			gBottomDirty = true;
			return;
		}
	}
	if (!gHomeLoaded && !gHomeLoading) selectHomeTopic(gHomeTopic, true);
	else if (!gKidsMode && !gAuth.signedIn() && gHomeTopic == recentHomeTabIndex()) refreshRecentTopic();
	gBottomDirty = true;
}

static void openSearchInput()
{
	if (gKidsMode && !gPrefKidsSearch) { btLog("kids: blocked search (disabled)"); return; }
	if (gState == ST_SEARCH_INPUT) return;
	if (!isBrowsingState(gState)) return;
	gDockFocus = -1;
	navPush(gState);
	gState = ST_SEARCH_INPUT;
	gSearchInput = gSearchQuery;
	gSelKey = searchui::kKeyDefault; // First D-pad reveal selects 'q'.
	gSearchTypingFocus = searchui::TypingFocus::Key;
	gSearchTypingFocusVisible = false;
	gKbdLayer = 0;
	gNotice.clear();
	gBottomDirty = true;
}

static void clearSearchAndOpenTyping()
{
	if (gState == ST_SEARCH)
	{
		gSearchInput.clear();
		gSearchQuery.clear();
		gSearchPage = YtPage{};
		gSearchLoading = false;
		gSearchLoaded = false;
		gSearchAppending = false;
		gSearchError.clear();
		gSearchBlockedTopic.clear();
		gSearchAttempt = 0;
		gSearchServiceQuery.clear();
		gSearchIdFallback.clear();
		gSearchReq = 0;
		gSearchContReq = 0;
		gNotice.clear();
	}
	openSearchInput();
}

static void openSubscriptions()
{
	if (gKidsMode) { btLog("kids: blocked local subscriptions"); return; }
	if (!isBrowsingState(gState)) return;
	resetFeedSwipe();
	gDockFocus = -1;
	if (gState == ST_SUBS)
	{
		gSubsSel = 0;
		resetListScroll(gSubsTop, gSubsScroll);
		gSubsRefreshCandidate = false;
		gSubsRefreshDragging = false;
		gSubsRefreshStartTop = false;
		gSubsRefreshOffset = 0;
		gBottomDirty = true;
		btLog("ui: subscriptions dock -> top");
		return;
	}
	gNavStack.clear();
	gState = ST_SUBS;
	gSubsSel = 0;
	resetListScroll(gSubsTop, gSubsScroll);
	gSubsRefreshCandidate = false;
	gSubsRefreshDragging = false;
	gSubsRefreshStartTop = false;
	gSubsRefreshOffset = 0;
	gSubsRefreshVisual = 0.0;
	gSubsRefreshTarget = 0;
	gSubsRefreshAnimLastMs = 0;
	gBottomDirty = true;
	btLog("ui: subscriptions open signed_in=%d", gAuth.signedIn() ? 1 : 0);
	if (gAuth.signedIn()) fetchAccountTab(2, false);
	else
	{
		gSubs = AccountListState{};
		if (gProfile.subsCount() > 0 && gProfile.subscriptionFeed().empty() && !gProfile.recBuilding() &&
		    gProfile.recError().empty())
			gProfile.refreshRecommendations(false);
		refreshLocalSubsView();
	}
}

static void openSubChannels()
{
	if (gKidsMode) { btLog("kids: blocked channels"); return; }
	if (!isBrowsingState(gState)) return;
	gDockFocus = -1;
	if (gState == ST_CHANNELS)
	{
		if (gAuth.signedIn())
		{
			if (gChannels.loaded)
			{
				sortChannelsForYou(gChannels.page.items);
				if (!gChannels.page.items.empty())
				{
					gChannelsSel = std::max(0, std::min(gChannelsSel, (int)gChannels.page.items.size() - 1));
					clampListTop(gChannelsTop, gChannelsSel, (int)gChannels.page.items.size(), PAGE_VISIBLE);
				}
			}
			fetchAccountChannels(true);
		}
		else refreshLocalChannelsView();
		return;
	}
	navPush(gState);
	gState = ST_CHANNELS;
	gChannelsSel = 0;
	resetListScroll(gChannelsTop, gChannelsScroll);
	gBottomDirty = true;
	btLog("ui: channels open signed_in=%d", gAuth.signedIn() ? 1 : 0);
	if (gAuth.signedIn())
	{
		if (gChannels.loaded)
		{
			sortChannelsForYou(gChannels.page.items);
			fetchAccountChannels(true);
		}
		else fetchAccountChannels(false);
	}
	else refreshLocalChannelsView();
}
static void openYou()
{
	if (!isBrowsingState(gState) && gState != ST_SB_SETTINGS) return;
	gDockFocus = -1;
	if (gState != ST_YOU)
	{
		gNavStack.clear();
		gState = ST_YOU;
		gYouSel = 0;
	}
	gYouFocusVisible = false;
	gBottomDirty = true;
	btLog("ui: you open signed_in=%d", gAuth.signedIn() ? 1 : 0);
}
static void openHistory()
{
	if (gKidsMode) { btLog("kids: blocked history"); return; }
	if (!isBrowsingState(gState)) return;
	gDockFocus = -1;
	if (gState != ST_HISTORY)
	{
		navPush(gState);
		gState = ST_HISTORY;
		gHistSel = 0;
		resetListScroll(gHistTop, gHistScroll);
	}
	gHistClearDialogOpen = false;
	gHistClearBusy = false;
	gHistClearDialogSel = 0;
	gHistClearError.clear();
	gHistClearNotice.clear();
	gHistClearNoticeUntil = 0;
	gHistMenuIndex = -1;
	resetHistorySwipe();
	gBottomDirty = true;
	bool signedIn = gAuth.signedIn();
	btLog("ui: %s history open", signedIn ? "account" : "local");
	if (signedIn) fetchAccountTab(3, true);
	else reloadLocalHistoryView();
}
static void openLibrary()
{
	if (gKidsMode) { btLog("kids: blocked library"); return; }
	if (gState == ST_LIBRARY) return;
	if (!isBrowsingState(gState)) return;
	gDockFocus = -1;
	navPush(gState);
	gState = ST_LIBRARY;
	gLibTab = 0;
	gLibSel = 0;
	resetListScroll(gLibTop, gLibScroll);
	gBottomDirty = true;
	btLog("ui: library open signed_in=%d tab=%s", gAuth.signedIn() ? 1 : 0, libraryTabName(gLibTab));
	if (gAuth.signedIn()) fetchAccountTab(4, false);
}

static void searchAppend()
{
	if (!gSearchBlockedTopic.empty()) return;
	if (gSearchPage.continuation.empty() || gSearchLoading || gSearchAppending) return;
	gSearchAppending = true;
	std::string sq = gKidsMode ? gSearchServiceQuery : gSearchQuery;
	if (sq.empty()) sq = gSearchQuery;
	gSearchContReq = gYt.search(sq, gSearchPage.continuation);
	btLog("ui: search loading next page (query_len=%zu)", sq.size());
	gBottomDirty = true;
}

static void beginSearchQuery(const std::string& q)
{
	if (gState == ST_SEARCH_INPUT && !gNavStack.empty() && gNavStack.back() == ST_SEARCH) gNavStack.pop_back();
	gNotice.clear();
	gSearchQuery = q;
	gSearchInput = q;
	gState = ST_SEARCH;
	gSearchSel = 0;
	resetListScroll(gSearchTop, gSearchScroll);
	gSearchError.clear();
	gSearchPage = YtPage{};
	gSearchLoaded = false;
	gSearchLoading = true;
	gSearchAppending = false;
	gSearchAttempt = 0;
	gSearchIdFallback.clear();
	gSearchBlockedTopic.clear();
	gSearchResultsFocus = searchui::ResultsFocus::Row;
	gSearchResultsFocusVisible = false;
	std::string blockedTopic = blockedTopicMatchForText(q);
	if (!blockedTopic.empty())
	{
		gSearchLoaded = true;
		gSearchLoading = false;
		gSearchBlockedTopic = blockedTopic;
		gSearchReq = 0;
		gSearchContReq = 0;
		btLog("ui: search blocked by topic %s", blockedTopic.c_str());
		gBottomDirty = true;
		return;
	}
	gSearchServiceQuery = gKidsMode ? kidsSearchPrimaryQuery(q) : q;
	gSearchReq = gYt.search(gSearchServiceQuery, "");
	btLog("ui: %ssearch (query_len=%zu)", gKidsMode ? "kids " : "", q.size());
	gBottomDirty = true;
}

static void submitSearch()
{
	if (gKidsMode && !gPrefKidsSearch)
	{
		gNotice = "Search is turned off in Kids mode";
		gBottomDirty = true;
		return;
	}
	gDockFocus = -1;
	std::string q = gSearchInput;
	btTrim(q);
	if (q.empty())
	{
		gNotice = gKidsMode ? "Type something to search for" : "Enter a search query or YouTube URL/ID";
		gBottomDirty = true;
		return;
	}
	std::string canon, id, err;
	if (btNormalizeYouTubeUrl(q, canon, id, err))
	{
		bool bareToken = (q == id);
		if (!bareToken)
		{
			if (gKidsMode)
			{
				gNotice = "Links and video IDs can't be opened in Kids mode";
				gBottomDirty = true;
				return;
			}
			if (!gNavStack.empty() && gNavStack.back() == ST_SEARCH) gNavStack.pop_back();
			YtItem it;
			it.videoId = id;
			it.title = id;
			openDetails(it, ST_HOME);
			return;
		}
		// Bare 11-character tokens: in Kids mode always run the filtered Kids search (never open an
		// arbitrary ID); in normal mode only auto-open tokens that look like IDs, and fall back to
		// search if that ID does not resolve.
		if (!gKidsMode && searchui::bareTokenLooksLikeId(q))
		{
			if (!gNavStack.empty() && gNavStack.back() == ST_SEARCH) gNavStack.pop_back();
			YtItem it;
			it.videoId = id;
			it.title = id;
			openDetails(it, ST_HOME);
			gSearchIdFallback = q;
			return;
		}
	}
	beginSearchQuery(q);
}

static void openDetails(const YtItem& it, AppState from)
{
	if (!btValidVideoId(it.videoId)) return;
	if (gKidsMode && !kidsItemAllowed(it)) { btLog("kids: blocked details for %s", it.videoId.c_str()); return; }
	gSearchIdFallback.clear();
	gDockFocus = -1;
	navPush(from);
	gDlDialogOpen = false;
	gDetailItem = it;
	gDetailsReturnState = from;
	gDetails = YtDetails{};
	gDetails.videoId = it.videoId;
	gDetails.title = it.title.empty() ? it.videoId : it.title;
	gDetails.channel = it.channel;
	gDetails.channelId = it.channelId;
	gDetails.channelAvatarUrl = it.avatarUrl;
	gDetails.views = it.views;
	gDetails.published = it.published;
	gDetails.subscribers = it.subscribers;
	gDetailsLoading = true;
	gDetailsLoaded = false;
	gDetailsError.clear();
	gDetailsScroll = 0;
	gDetailsMaxScroll = 0;
	gDetailsExpanded = false;
	gDetailsDescKey.clear();
	gDetailsDescLines.clear();
	gDetailsTitleCacheKey.clear();
	gDetailsTitleCacheLines.clear();
	gDetailsMsg.clear();
	gDetailsMsgUntil = 0;
	gDetailsModalClosedMs = 0;
	{
		DownloadEntry cur = gDl.statusFor(it.videoId);
		gDetailsDlFailKey = (cur.videoId == it.videoId && cur.state == DownloadState::Failed)
		                        ? (it.videoId + ":" + std::to_string(cur.jobId))
		                        : std::string();
	}
	gState = ST_DETAILS;
	gThumbs.ensureSmall(it.videoId);
	gThumbs.ensureBig(it.videoId);
	gDetailsReq = gYt.videoDetails(it.videoId);
	btLog("ui: details open %s", it.videoId.c_str());
	gBottomDirty = true;
}

static void detailsReload()
{
	if (!btValidVideoId(gDetailItem.videoId)) return;
	gDetailsLoading = true;
	gDetailsError.clear();
	gDetailsScroll = 0;
	gDetailsReq = gYt.videoDetails(gDetailItem.videoId);
	btLog("ui: details refresh %s", gDetailItem.videoId.c_str());
	gBottomDirty = true;
}

static void channelReload()
{
	if (gChannelShownId.empty()) return;
	gChannelMenuOpen = false;
	if (gChannelFocus == CH_FOCUS_MENU) gChannelFocus = CH_FOCUS_MORE;
	gChannelLoading = true;
	gChannelAppending = false;
	gChannelContReq = 0;
	gChannelError.clear();
	gChannelReq = gYt.channel(gChannelShownId);
	btLog("ui: channel refresh %s", gChannelShownId.c_str());
	gBottomDirty = true;
}

static void openChannel(const std::string& channelId, AppState from, const std::string& fallbackTitle)
{
	if (gKidsMode) { btLog("kids: blocked channel"); return; }
	if (channelId.size() < 10) return;
	gDockFocus = -1;
	navPush(from);
	gChannelShownId = channelId;
	gChannelReturnState = from;
	gChannelMenuOpen = false;
	gChannelFocus = channelIsBlocked(channelId) ? CH_FOCUS_SUBSCRIBE : CH_FOCUS_VIDEO;
	gChannel = YtChannel{};
	gChannel.channelId = channelId;
	gChannel.title = fallbackTitle.empty() ? channelId : fallbackTitle;
	gChannelSel = 0;
	resetListScroll(gChannelTop, gChannelScroll);
	gChannelError.clear();
	gChannelLoaded = false;
	gChannelLoading = true;
	gChannelAppending = false;
	gChannelContReq = 0;
	gState = ST_CHANNEL;
	gChannelReq = gYt.channel(channelId);
	btLog("ui: channel open %s", channelId.c_str());
	gBottomDirty = true;
}

static void loadChannelMore()
{
	if (gState != ST_CHANNEL || !gChannelLoaded || gChannelLoading || gChannelAppending) return;
	if (gChannelShownId.empty() || gChannel.continuation.empty() || gChannel.items.size() >= MAX_LIST_ITEMS) return;
	gChannelAppending = true;
	gChannelError.clear();
	gChannelContReq = gYt.channel(gChannelShownId, gChannel.continuation);
	btLog("ui: channel loading more");
	gBottomDirty = true;
}

static void reloadPlaylist()
{
	if (gPlaylistBrowseId.empty()) return;
	gPlaylistItems.loading = true;
	gPlaylistItems.error.clear();
	gPlaylistItems.req = gYt.accountBrowse(gPlaylistBrowseId);
	btLog("ui: playlist reload %s", gPlaylistBrowseId.c_str());
	gBottomDirty = true;
}

static void openPlaylist(const std::string& browseId, const std::string& title)
{
	if (gKidsMode) { btLog("kids: blocked playlist"); return; }
	if (browseId.empty()) return;
	gDockFocus = -1;
	navPush(gState);
	gState = ST_PLAYLIST;
	gPlaylistBrowseId = browseId;
	gPlaylistTitle = title.empty() ? browseId : title;
	gPlaylistSel = 0;
	resetListScroll(gPlaylistTop, gPlaylistScroll);
	gPlaylistItems = AccountListState{};
	gPlaylistItems.loading = true;
	gPlaylistItems.req = gYt.accountBrowse(browseId);
	btLog("ui: playlist open %s '%s'", browseId.c_str(), gPlaylistTitle.c_str());
	gBottomDirty = true;
}

static void playVideoById(const std::string& videoId, AppState returnState, double startSec)
{
	if (!btValidVideoId(videoId)) return;
	if (gKidsMode && !kidsVideoPlayableId(videoId)) return;
	gOfflinePlayback = false;
	gOfflineQuality = 0;
	gOfflineVideoPath.clear();
	gOfflineAudioPath.clear();
	gPlaybackReturn = returnState;
	gResumeSeconds = (std::isfinite(startSec) && startSec > 0) ? startSec : 0;
	gUrlText = "https://www.youtube.com/watch?v=" + videoId;
	gPlayPage = PP_CONTROLS;
	gPlayInfoScroll = 0;
	gPlayRelSel = 0;
	resetListScroll(gPlayRelTop, gPlayRelScroll);
	triggerPlay();
}

static void playVideoFromDetails()
{
	if (!btValidVideoId(gDetailItem.videoId)) return;
	if (gKidsMode && !kidsItemAllowed(gDetailItem)) return;
	gOfflinePlayback = false;
	gOfflineQuality = 0;
	gOfflineVideoPath.clear();
	gOfflineAudioPath.clear();
	gPlaybackReturn = ST_DETAILS;
	gResumeSeconds = (std::isfinite(gDetailItem.resumeSeconds) && gDetailItem.resumeSeconds > 0) ? gDetailItem.resumeSeconds : 0;
	gUrlText = "https://www.youtube.com/watch?v=" + gDetailItem.videoId;
	gPlayPage = PP_CONTROLS;
	gPlayInfoScroll = 0;
	gPlayRelSel = 0;
	resetListScroll(gPlayRelTop, gPlayRelScroll);
	triggerPlay();
}

static void ensurePlayDetails(const std::string& videoId)
{
	if (!btValidVideoId(videoId)) return;
	if (gDetails.videoId == videoId && gDetailsLoaded)
	{
		gPlayDetails = gDetails;
		return;
	}
	gPlayDetails = YtDetails{};
	gPlayDetails.videoId = videoId;
	if (gDetailItem.videoId == videoId)
	{
		gPlayDetails.title = gDetailItem.title;
		gPlayDetails.channel = gDetailItem.channel;
		gPlayDetails.channelId = gDetailItem.channelId;
		gPlayDetails.views = gDetailItem.views;
		gPlayDetails.published = gDetailItem.published;
	}
	if (gDetails.videoId == videoId && gDetailsLoading)
		return; // the in-flight details request will be copied when it arrives
	gPlayDetailsReq = gYt.videoDetails(videoId);
}

static void cycleSpeed()
{
	int idx = 0;
	for (int i = 0; i < 5; i++)
		if (kPlayerSpeeds[i] > gPlayer.speed() + 0.01) { idx = i; break; }
	playerSetSpeedIndex(idx);
}

static int playPageCount()
{
	if (gOfflinePlayback) return 2;
	return gKidsMode ? 2 : PLAY_PAGE_COUNT;
}

static void playPageSet(int p)
{
	p = std::max(0, std::min(playPageCount() - 1, p));
	if (gKidsMode && (p == PP_RELATED || p == PP_COMMENTS)) p = PP_CONTROLS;
	if (gOfflinePlayback && (p == PP_RELATED || p == PP_COMMENTS)) p = PP_CONTROLS;
	if (p == gPlayPage) return;
	if (gPlayerSheetOpen) { gPlayerSheetOpen = false; }
	if (gPlayPage == PP_RELATED && p != PP_RELATED) gThumbs.releaseSmall(gRen);
	gPlayPage = p;
	playerIdleReset(btNowMs());
	if (p == PP_INFO) gPlayInfoScroll = 0;
	if (p == PP_RELATED)
	{
		gPlayRelSel = 0;
		resetListScroll(gPlayRelTop, gPlayRelScroll);
	}
	if (p == PP_COMMENTS && !gKidsMode)
	{
		gPlayCommentsScroll = 0;
		gPlayCommentsMaxScroll = 0;
		gPlayCommentsAutoMoreArmed = true;
		gPlayCommentsLayoutSig = 0;
		gPlayCommentLayouts.clear();
		if (btValidVideoId(gMedia.videoId)) gShortsComments.open(gMedia.videoId);
		btLog("player: comments tab open id=%s", gMedia.videoId.c_str());
	}
	gBottomDirty = true;
	btLog("player: tab %d", p);
}

static std::string listItemKey(const YtItem& it)
{
	if (it.isPlaylist && !it.playlistId.empty()) return "p:" + it.playlistId;
	if (it.isChannel && !it.channelId.empty()) return "c:" + it.channelId;
	if (!it.videoId.empty()) return "v:" + it.videoId;
	if (!it.channelId.empty()) return "c:" + it.channelId;
	return "";
}

static size_t appendUniqueItems(std::vector<YtItem>& dst, const std::vector<YtItem>& add)
{
	if (dst.size() >= MAX_LIST_ITEMS) return 0;
	std::unordered_set<std::string> seen;
	seen.reserve(dst.size() + add.size() + 1);
	for (const auto& it : dst)
	{
		std::string k = listItemKey(it);
		if (!k.empty()) seen.insert(std::move(k));
	}
	size_t before = dst.size();
	for (const auto& it : add)
	{
		if (dst.size() >= MAX_LIST_ITEMS) break;
		std::string k = listItemKey(it);
		if (k.empty() || !seen.insert(k).second) continue;
		dst.push_back(it);
	}
	return dst.size() - before;
}

static void dispatchYtResult()
{
	uint64_t id = gYt.resultId();
	YouTubeService::Kind kind = gYt.resultKind();
	bool ok = gYt.status() == YouTubeService::Ready;
	std::string err = gYt.error();
	if (kind == YouTubeService::HomeFeed)
	{
		if (id == gHomeReq)
		{
			gHomeLoading = false;
			gHomeReq = 0;
			if (ok)
			{
				YtPage p = gYt.page();
				filterHomeShorts(p);
				filterBlockedPage(p);
				gHomePage = std::move(p);
				gHomeLoaded = true;
				gHomeError.clear();
				int maxTab = std::max(0, (int)gHomePage.sections.size());
				if (gHomeRefreshRestoreTopic >= 0)
				{
					gHomeTopic = std::max(0, std::min(maxTab, gHomeRefreshRestoreTopic));
					gHomeRefreshRestoreTopic = -1;
					gHomeSel = 0;
					resetListScroll(gHomeTop, gHomeScroll);
				}
				else if (gHomeTopic > maxTab) gHomeTopic = 0;
				gHomeSel = std::max(0, std::min(gHomeSel, (int)homeItems().size() - 1));
				resetListScroll(gHomeTop, gHomeScroll);
				btLog("ui: home loaded %zu items (%zu shelves)", gHomePage.items.size(), gHomePage.sections.size());
				for (size_t si = 0; si < gHomePage.sections.size(); si++)
					btLog("ui: home shelf %zu '%s' (%zu items)", si + 1, gHomePage.sections[si].title.c_str(),
					      gHomePage.sections[si].items.size());
				if (gAutoShelf > 0 && gAuth.signedIn() && gAutoShelf <= maxTab)
				{
					int want = gAutoShelf;
					gAutoShelf = 0;
					selectHomeTopic(want, false);
				}
			}
			else
			{
				gHomeError = err;
				if (!(gHomeRefreshing && gHomeLoaded))
					gHomeLoaded = false;
				gHomeRefreshRestoreTopic = -1;
				btLog("ui: home failed: %s", err.c_str());
			}
			gBottomDirty = true;
		}
		return;
	}
	if (kind == YouTubeService::ClearHistory)
	{
		if (id == gHistClearReq)
		{
			gHistClearReq = 0;
			gHistClearBusy = false;
			if (ok)
			{
				gHistClearDialogOpen = false;
				gHistClearDialogSel = 0;
				gHistClearError.clear();
				clearLocalWatchHistoryData(false);
				gProfile.clearAccountHistory();
				gHist.page = YtPage{};
				gHist.loading = false;
				gHist.loaded = true;
				gHist.loadingMore = false;
				gHist.error.clear();
				gHist.moreError.clear();
				gHist.req = 0;
				gHist.contReq = 0;
				gHistSel = 0;
				resetListScroll(gHistTop, gHistScroll);
				gHistAutoSteps = 0;
				gHistPendingRemoves.clear();
				gHistMenuIndex = -1;
				resetHistorySwipe();
				gHistClearNotice = "Watch history cleared";
				gHistClearNoticeUntil = btNowMs() + 5000;
				btLog("ui: account watch history cleared");
			}
			else
			{
				// Keep the dialog open so the user sees why nothing was removed and can retry.
				gHistClearError = err;
				btLog("ui: account watch history clear failed: %s", err.c_str());
			}
			gBottomDirty = true;
		}
		return;
	}
	if (kind == YouTubeService::AccountBrowse)
	{
		YtPage p;
		if (ok) p = gYt.page();
		bool handled = false;
		bool initialSubs = gSubs.req != 0 && id == gSubs.req;
		bool initialHist = gHist.req != 0 && id == gHist.req;
		bool moreHist = gHist.contReq != 0 && id == gHist.contReq;
		auto handle = [&](AccountListState& st, const char* label, bool resetSel) {
			if (st.req != 0 && id == st.req)
			{
				handled = true;
				st.loading = false;
				st.req = 0;
				st.loaded = true;
				st.loadingMore = false;
				st.contReq = 0;
				st.moreError.clear();
				if (ok)
				{
					YtPage fp = p;
					filterBlockedItems(fp.items);
					st.page = std::move(fp);
					if (st.page.items.size() >= MAX_LIST_ITEMS) st.page.continuation.clear();
					st.error.clear();
					if (resetSel)
					{
						gPlaylistSel = 0;
						resetListScroll(gPlaylistTop, gPlaylistScroll);
					}
					btLog("ui: %s loaded %zu items", label, st.page.items.size());
				}
				else
				{
					st.error = err;
					btLog("ui: %s failed: %s", label, err.c_str());
				}
			}
			else if (st.contReq != 0 && id == st.contReq)
			{
				handled = true;
				st.loadingMore = false;
				st.contReq = 0;
				if (ok)
				{
					YtPage fp = p;
					filterBlockedItems(fp.items);
					size_t added = appendUniqueItems(st.page.items, fp.items);
					st.page.continuation = (added > 0 && st.page.items.size() < MAX_LIST_ITEMS) ? p.continuation : std::string();
					st.moreError.clear();
					btLog("ui: %s loaded more %zu items (total=%zu)", label, added, st.page.items.size());
				}
				else
				{
					st.moreError = err;
					btLog("ui: %s more failed: %s", label, err.c_str());
				}
			}
		};
		handle(gSubs, "subscriptions", false);
		handle(gChannels, "channels", false);
		handle(gHist, "history", false);
		handle(gPlaylists, "library playlists", false);
		handle(gPlaylistItems, "playlist items", true);
		if (!handled) return;
		if (ok && gHistAutoSteps < 12 && !gHist.page.continuation.empty() &&
		    gHist.page.items.size() < HIST_AUTO_TARGET && (initialHist || moreHist))
		{
			gHistAutoSteps++;
			fetchAccountTabMore(3);
		}
		if (!gSubs.page.items.empty())
		{
			gSubsSel = std::max(0, std::min(gSubsSel, (int)gSubs.page.items.size() - 1));
			clampListTop(gSubsTop, gSubsSel, (int)gSubs.page.items.size(), SUBS_VISIBLE);
		}
		if (!gChannels.page.items.empty())
		{
			sortChannelsForYou(gChannels.page.items);
			gChannelsSel = std::max(0, std::min(gChannelsSel, (int)gChannels.page.items.size() - 1));
			clampListTop(gChannelsTop, gChannelsSel, (int)gChannels.page.items.size(), PAGE_VISIBLE);
		}
		if (!gHist.page.items.empty())
		{
			gHistSel = std::max(0, std::min(gHistSel, (int)gHist.page.items.size() - 1));
			clampListTop(gHistTop, gHistSel, (int)gHist.page.items.size(), LIB_VISIBLE);
		}
		if (!gPlaylists.page.items.empty())
		{
			gLibSel = std::max(0, std::min(gLibSel, (int)gPlaylists.page.items.size() - 1));
			clampListTop(gLibTop, gLibSel, (int)gPlaylists.page.items.size(), libraryVisibleRows());
		}
		if (ok && gAutoMore)
		{
			if (initialSubs && !gSubs.page.continuation.empty()) { gAutoMore = false; fetchAccountTabMore(2); }
			else if (initialHist && !gHist.page.continuation.empty()) { gAutoMore = false; fetchAccountTabMore(3); }
		}
		gBottomDirty = true;
		return;
	}
	if (kind == YouTubeService::Search)
	{
		if (id == gHomeReq || id == gHomeContReq)
		{
			bool append = (id == gHomeContReq);
			gHomeLoading = false;
			gHomeAppending = false;
			if (ok)
			{
				YtPage p = gYt.page();
				filterHomeShorts(p);
				filterBlockedPage(p);
				if (!gAuth.signedIn() && !gKidsMode) filterLocalWatched(p.items);
				if (append)
				{
					for (auto& it : p.items)
					{
						bool dup = false;
						for (const auto& ex : gHomePage.items) if (ex.videoId == it.videoId && ex.channelId == it.channelId) { dup = true; break; }
						if (!dup) gHomePage.items.push_back(it);
					}
					gHomePage.continuation = p.continuation;
				}
				else gHomePage = p;
				gHomeLoaded = true;
				gHomeError.clear();
				btLog("ui: home loaded %zu items (%s, append=%d)", gHomePage.items.size(),
				      homeTabName(gHomeTopic).c_str(), append ? 1 : 0);
			}
			else
			{
				gHomeError = err;
				btLog("ui: home failed: %s", err.c_str());
			}
			if (id == gHomeReq) gHomeReq = 0; else gHomeContReq = 0;
		}
		else if (id == gSearchReq || id == gSearchContReq)
		{
			bool append = (id == gSearchContReq);
			gSearchLoading = false;
			gSearchAppending = false;
			if (ok)
			{
				YtPage p = gYt.page();
				if (gKidsMode)
				{
					size_t raw = p.items.size();
					p = kidsFilterPage(p);
					btLog("ui: kids search filter kept %zu of %zu items (level=%d)", p.items.size(), raw, gPrefKidsLevel);
					if (!append && p.items.empty() && gSearchAttempt < 3)
					{
						int attempt = gSearchAttempt;
						std::string fb = kidsSearchNextQuery(gSearchQuery, gSearchServiceQuery, attempt);
						gSearchAttempt = attempt;
						if (!fb.empty())
						{
							gSearchServiceQuery = fb;
							gSearchReq = gYt.search(fb, "");
							gSearchLoading = true;
							gSearchLoaded = false;
							gSearchAppending = false;
							btLog("ui: kids search fallback attempt=%d (query_len=%zu)", gSearchAttempt, gSearchQuery.size());
							gBottomDirty = true;
							return;
						}
					}
				}
				filterBlockedItems(p.items);
				if (append)
				{
					for (auto& it : p.items)
					{
						bool dup = false;
						for (const auto& ex : gSearchPage.items) if (ex.videoId == it.videoId && ex.channelId == it.channelId) { dup = true; break; }
						if (!dup) gSearchPage.items.push_back(it);
					}
					if (gKidsMode) gSearchPage.continuation = p.items.empty() ? std::string() : p.continuation;
					else gSearchPage.continuation = p.continuation;
				}
				else gSearchPage = p;
				gSearchLoaded = true;
				gSearchError.clear();
				btLog("ui: %ssearch loaded %zu items (total=%zu, append=%d)", gKidsMode ? "kids " : "", p.items.size(),
				      gSearchPage.items.size(), append ? 1 : 0);
				if (!append && gAutoMore && !gSearchPage.continuation.empty())
				{
					gAutoMore = false;
					gSearchSel = std::max(0, (int)gSearchPage.items.size() - 1);
					gSearchTop = std::max(0, std::min(std::max(0, (int)gSearchPage.items.size() - HOME_VISIBLE),
					                                  gSearchSel - HOME_VISIBLE + 1));
					lockListScroll(gSearchTop, gSearchScroll);
					searchAppend();
				}
			}
			else
			{
				gSearchError = err;
				gSearchLoaded = true;
				btLog("ui: search failed: %s", err.c_str());
			}
			if (id == gSearchReq) gSearchReq = 0; else gSearchContReq = 0;
		}
	}
	else if (kind == YouTubeService::Next)
	{
		YtDetails d = gYt.details();
		filterBlockedItems(d.related);
		if (gKidsMode) d.related.clear();
		if (id == gDetailsReq)
		{
			gDetailsLoading = false;
			gDetailsLoaded = true;
			gDetailsReq = 0;
			if (ok)
			{
				gSearchIdFallback.clear();
				gDetails = d;
				gDetailsError.clear();
				if (gDetails.title.empty()) gDetails.title = gDetailItem.title;
				if (gDetails.channel.empty()) gDetails.channel = gDetailItem.channel;
				if (gDetails.channelId.empty()) gDetails.channelId = gDetailItem.channelId;
				if (gDetails.views.empty()) gDetails.views = gDetailItem.views;
				btLog("ui: details loaded %s (title_len=%zu, related=%zu)", d.videoId.c_str(),
				      gDetails.title.size(), d.related.size());
				if (gCurrentVideoId == d.videoId) gPlayDetails = d;
			}
			else
			{
				gDetailsError = err;
				btLog("ui: details failed for %s: %s", gDetailItem.videoId.c_str(), err.c_str());
				if (!gSearchIdFallback.empty() && gDetailItem.videoId == gSearchIdFallback && gState == ST_DETAILS)
				{
					std::string q = gSearchIdFallback;
					gSearchIdFallback.clear();
					btLog("ui: bare token %s is not a video - searching instead", q.c_str());
					beginSearchQuery(q);
					return;
				}
			}
		}
		if (id == gPlayDetailsReq)
		{
			gPlayDetailsReq = 0;
			if (ok) gPlayDetails = d;
			gBottomDirty = true;
			if (ok)
				btLog("ui: playback details loaded %s (related=%zu)", d.videoId.c_str(), d.related.size());
		}
	}
	else if (kind == YouTubeService::Channel)
	{
		bool initial = (gChannelReq != 0 && id == gChannelReq);
		if (initial)
		{
			gChannelLoading = false;
			gChannelLoaded = true;
			gChannelReq = 0;
			gChannelAppending = false;
			gChannelContReq = 0;
			if (ok)
			{
				gChannel = gYt.channelInfo();
				filterBlockedItems(gChannel.items);
				if (gChannel.items.size() >= MAX_LIST_ITEMS) gChannel.continuation.clear();
				gChannelError.clear();
				gChannelSel = std::max(0, std::min(gChannelSel, (int)gChannel.items.size() - 1));
				resetListScroll(gChannelTop, gChannelScroll);
				btLog("ui: channel loaded items=%zu meta=%d%d%d subscribed=%d", gChannel.items.size(),
				      gChannel.handle.empty() ? 0 : 1, gChannel.subscribers.empty() ? 0 : 1,
				      gChannel.videoCount.empty() ? 0 : 1, currentChannelSubscribed() ? 1 : 0);
				if (gAutoMore && !gChannel.continuation.empty())
				{
					gAutoMore = false;
					loadChannelMore();
				}
			}
			else
			{
				gChannelError = err;
				gChannelLoaded = true;
				btLog("ui: channel failed: %s", err.c_str());
			}
		}
		else if (gChannelContReq != 0 && id == gChannelContReq)
		{
			gChannelAppending = false;
			gChannelContReq = 0;
			if (ok)
			{
				YtChannel c = gYt.channelInfo();
				filterBlockedItems(c.items);
				size_t added = appendUniqueItems(gChannel.items, c.items);
				gChannel.continuation = (added > 0 && gChannel.items.size() < MAX_LIST_ITEMS) ? c.continuation : std::string();
				gChannelError.clear();
				btLog("ui: channel loaded more %zu items (total=%zu)", added, gChannel.items.size());
			}
			else
			{
				gChannelError = err;
				btLog("ui: channel more failed: %s", err.c_str());
			}
		}
	}
	gBottomDirty = true;
}

static void settleSupersededRequests()
{
	uint64_t cur = gYt.latestId();
	if (!cur) return;
	bool dirty = false;
	auto clearReq = [&](uint64_t& req, bool& loading) {
		if (req != 0 && req != cur)
		{
			req = 0;
			loading = false;
			dirty = true;
		}
	};
	auto clearList = [&](AccountListState& st) {
		if (st.req != 0 && st.req != cur)
		{
			st.req = 0;
			st.loading = false;
			dirty = true;
		}
		if (st.contReq != 0 && st.contReq != cur)
		{
			st.contReq = 0;
			st.loadingMore = false;
			dirty = true;
		}
	};
	clearReq(gHomeReq, gHomeLoading);
	clearReq(gHomeContReq, gHomeAppending);
	clearReq(gSearchReq, gSearchLoading);
	clearReq(gSearchContReq, gSearchAppending);
	clearReq(gDetailsReq, gDetailsLoading);
	clearReq(gChannelReq, gChannelLoading);
	clearReq(gChannelContReq, gChannelAppending);
	if (gPlayDetailsReq != 0 && gPlayDetailsReq != cur)
	{
		gPlayDetailsReq = 0;
		dirty = true;
	}
	clearList(gSubs);
	clearList(gChannels);
	clearList(gHist);
	clearList(gPlaylists);
	clearList(gPlaylistItems);
	if (gHistClearReq != 0 && gHistClearReq != cur)
	{
		gHistClearReq = 0;
		gHistClearBusy = false;
		gHistClearError = "Request interrupted";
		dirty = true;
	}
	if (dirty) gBottomDirty = true;
}

static void ensureCurrentScreenLoaded()
{
	// A request superseded by a newer search/details/channel job is cancelled by YouTubeService; when the
	// user returns to that screen, restart the missing load instead of leaving a permanent spinner.
	if (gState == ST_HOME && !gHomeLoaded && !gHomeLoading && gHomeReq == 0 && gHomeError.empty())
		selectHomeTopic(gHomeTopic, true);
	else if (gState == ST_DETAILS && !gDetailsLoaded && !gDetailsLoading && gDetailsReq == 0 &&
	         btValidVideoId(gDetailItem.videoId))
		detailsReload();
	else if (gState == ST_CHANNEL && !gChannelLoaded && !gChannelLoading && gChannelReq == 0 && !gChannelShownId.empty())
		channelReload();
	else if (gState == ST_SUBS && gAuth.signedIn() && !gSubs.loaded && !gSubs.loading && gSubs.req == 0)
		fetchAccountTab(2, false);
	else if (gState == ST_CHANNELS && gAuth.signedIn() && !gChannels.loaded && !gChannels.loading && gChannels.req == 0)
		fetchAccountChannels(false);
	else if (gState == ST_HISTORY && gAuth.signedIn() && !gHist.loaded && !gHist.loading && gHist.req == 0)
		fetchAccountTab(3, false);
	else if (gState == ST_LIBRARY && gAuth.signedIn() && !gPlaylists.loaded && !gPlaylists.loading && gPlaylists.req == 0)
		fetchAccountTab(4, false);
	else if (gState == ST_PLAYLIST && !gPlaylistItems.loaded && !gPlaylistItems.loading && gPlaylistItems.req == 0 &&
	         !gPlaylistBrowseId.empty())
		reloadPlaylist();
}

static void refreshBrowsePoll()
{
	gThumbs.poll(gRen);
	if (gThumbs.version() != gThumbsSeenVersion)
	{
		gThumbsSeenVersion = gThumbs.version();
		gBottomDirty = true;
	}
	settleSupersededRequests();
	uint64_t fv = gYt.feedbackVersion();
	if (fv != gYtFeedbackSeenVersion)
	{
		gYtFeedbackSeenVersion = fv;
		handleYtFeedbackResults();
	}
	uint64_t v = gYt.version();
	if (v != gYtSeenVersion)
	{
		gYtSeenVersion = v;
		dispatchYtResult();
	}
	settleSupersededRequests();
	ensureCurrentScreenLoaded();
	if (gExtras.version() != gExtrasSeenVersion)
	{
		gExtrasSeenVersion = gExtras.version();
		gBottomDirty = true;
	}
	if (gKidsMode || (!gPrefRyd && !gPrefDeArrow)) gExtrasReqId.clear();
	else
	{
		std::string want;
		if (gState == ST_PLAYING) want = !gMedia.videoId.empty() ? gMedia.videoId : gCurrentVideoId;
		else if (isBrowsingState(gState)) want = selectedBrowseVideoId();
		if (btValidVideoId(want) && want != gExtrasReqId)
		{
			gExtrasReqId = want;
			btLog("extras: request %s (ryd=%d dearrow=%d)", want.c_str(), gPrefRyd ? 1 : 0, gPrefDeArrow ? 1 : 0);
			gExtras.request(want, gStateDir, gPrefRyd, gPrefDeArrow);
		}
	}
	uint64_t av = gAuth.version();
	if (av != gAuthSeenVersion)
	{
		gAuthSeenVersion = av;
		bool s = gAuth.signedIn();
		if (s != gAuthWasSignedIn)
		{
			gAuthWasSignedIn = s;
			onAuthChanged();
		}
		gBottomDirty = true;
	}
	uint64_t upv = gUpdater.version();
	if (upv != gUpdateSeenVersion)
	{
		gUpdateSeenVersion = upv;
		gBottomDirty = true;
	}
	uint64_t dv = gDl.version();
	if (dv != gDlSeenVersion)
	{
		gDlSeenVersion = dv;
		syncDownloadList();
		if (gState == ST_DETAILS && !gKidsMode && !gDetailItem.videoId.empty())
		{
			DownloadEntry e = gDl.statusFor(gDetailItem.videoId);
			if (e.videoId == gDetailItem.videoId && e.state == DownloadState::Failed)
			{
				std::string key = e.videoId + ":" + std::to_string(e.jobId);
				if (key != gDetailsDlFailKey)
				{
					gDetailsDlFailKey = key;
					std::string reason = e.error.empty() ? std::string("Download failed") : downloadErrorText(e.error);
					detailsSetMessage(reason);
					btLog("details: download failed notice %s", reason.c_str());
				}
			}
		}
		gBottomDirty = true;
	}
	uint64_t puv = gProfile.uiVersion();
	if (puv != gProfileUiSeenVersion)
	{
		gProfileUiSeenVersion = puv;
		gBottomDirty = true;
	}
	uint64_t psv = gProfile.accountSubscriptionVersion();
	if (psv != gProfileSubSeenVersion)
	{
		gProfileSubSeenVersion = psv;
		std::string notice = gProfile.accountSubscriptionNotice();
		if (!notice.empty()) showActionToast(notice, gProfile.accountSubscriptionNoticeOk() ? 2400 : 3200);
		gBottomDirty = true;
	}
	uint64_t pv = gProfile.version();
	if (pv != gProfileSeenVersion)
	{
		gProfileSeenVersion = pv;
		syncLocalHomeTopics();
		syncBlockedChannels();
		filterVisibleListsForBlocked();
		if (!gAuth.signedIn())
		{
			if (gState == ST_SUBS) refreshLocalSubsView();
			else if (gState == ST_CHANNELS) refreshLocalChannelsView();
			else if (gState == ST_HISTORY) reloadLocalHistoryView();
			else if (gState == ST_HOME && !gKidsMode)
			{
				if (personalHomeAvailable()) showProfileHome();
				else selectHomeTopic(0, true);
			}
		}
		gBottomDirty = true;
	}
	uint64_t prv = gProfile.recVersion();
	if (prv != gProfileRecSeenVersion)
	{
		gProfileRecSeenVersion = prv;
		syncLocalHomeTopics();
		if (!gProfile.recBuilding())
		{
			if (gState == ST_SUBS && !gAuth.signedIn()) refreshLocalSubsView();
			if (!gKidsMode)
			{
				if (gState == ST_HOME)
				{
					if (personalHomeAvailable())
					{
						showProfileHome();
						btLog("ui: home profile loaded (%zu recs, %zu topics, tab=%s)", gProfile.recCount(),
						      gProfile.topicsCount(), homeTabName(gHomeTopic).c_str());
					}
					else if (!gAuth.signedIn())
					{
						gHomeProfileDirty = false;
						selectHomeTopic(0, true);
					}
				}
				else if (personalHomeAvailable())
				{
					gHomeProfileDirty = true;
				}
			}
		}
		gBottomDirty = true;
	}
	long long homeNow = btNowMs();
	if (gHomeProfileRefreshPending)
	{
		if (gProfile.recBuilding()) gHomeProfileRefreshSawBuild = true;
		else if (gHomeProfileRefreshSawBuild || homeNow >= gHomeRefreshingMinUntil + 3000)
		{
			gHomeProfileRefreshPending = false;
			gHomeProfileRefreshSawBuild = false;
			gHomeRefreshing = false;
			int resetTopic = gHomeRefreshResetTopic;
			gHomeRefreshResetTopic = -1;
			if (resetTopic >= 0 && gState == ST_HOME && personalHomeAvailable() && gHomeTopic == resetTopic)
			{
				// The rebuilt tab is already loaded above; return it to the top so new picks show.
				gHomeSel = 0;
				resetListScroll(gHomeTop, gHomeScroll);
			}
			gBottomDirty = true;
		}
	}
	bool homeRefreshReqPending = gHomeReq != 0 || (gKidsMode && gKidsHomeReq != 0);
	if (gHomeRefreshing && !gHomeProfileRefreshPending && !homeRefreshReqPending && homeNow >= gHomeRefreshingMinUntil)
	{
		gHomeRefreshing = false;
		gBottomDirty = true;
	}
	long long subsNow = btNowMs();
	if (gSubsProfileRefreshPending)
	{
		if (gProfile.recBuilding()) gSubsProfileRefreshSawBuild = true;
		else if (gSubsProfileRefreshSawBuild || subsNow >= gSubsRefreshMinUntil + 3000)
		{
			gSubsProfileRefreshPending = false;
			gSubsProfileRefreshSawBuild = false;
			gSubsRefreshing = false;
			gBottomDirty = true;
		}
	}
	if (gSubsRefreshing && !gSubsProfileRefreshPending && !gSubs.loading && subsNow >= gSubsRefreshMinUntil)
	{
		gSubsRefreshing = false;
		gBottomDirty = true;
	}
}

static const char* libraryTabName(int tab)
{
	switch (tab)
	{
	case 0: return gAuth.signedIn() ? "library" : "liked";
	case 1: return "saved";
	case 2: return "subscriptions";
	case 3: return "history";
	case 4: return "library";
	default: return "?";
	}
}

static AccountListState& accountTabState(int tab)
{
	if (tab == 2) return gSubs;
	if (tab == 3) return gHist;
	if (tab == 4) return gPlaylists;
	static AccountListState dummy;
	return dummy;
}

static const char* accountBrowseIdForTab(int tab)
{
	if (tab == 2) return "FEsubscriptions";
	if (tab == 3) return "FEhistory";
	if (tab == 4) return "FEplaylist_aggregation";
	return "";
}

static void fetchAccountTab(int tab, bool force)
{
	if (!gAuth.signedIn() || tab < 2 || tab > 4) return;
	AccountListState& st = accountTabState(tab);
	if (!force && (st.loading || st.loaded)) return;
	st.loading = true;
	st.loadingMore = false;
	st.contReq = 0;
	st.error.clear();
	st.moreError.clear();
	if (tab == 3)
	{
		gHistAutoSteps = 0;
		gHistMenuIndex = -1;
		resetHistorySwipe();
	}
	if (force) st.loaded = false;
	st.req = gYt.accountBrowse(accountBrowseIdForTab(tab));
	btLog("ui: library %s loading%s", libraryTabName(tab), force ? " (refresh)" : "");
	gBottomDirty = true;
}

static void fetchAccountTabMore(int tab)
{
	if (!gAuth.signedIn() || tab < 2 || tab > 4) return;
	AccountListState& st = accountTabState(tab);
	if (!st.loaded || st.loading || st.loadingMore || st.page.continuation.empty()) return;
	if (st.page.items.size() >= MAX_LIST_ITEMS) return;
	st.loadingMore = true;
	st.moreError.clear();
	st.contReq = gYt.accountBrowse(accountBrowseIdForTab(tab), st.page.continuation);
	btLog("ui: %s loading more", libraryTabName(tab));
	gBottomDirty = true;
}

static void fetchAccountChannels(bool force)
{
	if (!gAuth.signedIn())
	{
		refreshLocalChannelsView();
		return;
	}
	AccountListState& st = gChannels;
	if (!force && (st.loading || st.loaded)) return;
	st.loading = true;
	st.loadingMore = false;
	st.contReq = 0;
	st.error.clear();
	st.moreError.clear();
	if (force) st.loaded = false;
	st.req = gYt.accountBrowse("FEchannels");
	btLog("ui: channels loading%s", force ? " (refresh)" : "");
	gBottomDirty = true;
}

static void fetchAccountChannelsMore()
{
	if (!gAuth.signedIn()) return;
	AccountListState& st = gChannels;
	if (!st.loaded || st.loading || st.loadingMore || st.page.continuation.empty()) return;
	if (st.page.items.size() >= MAX_LIST_ITEMS) return;
	st.loadingMore = true;
	st.moreError.clear();
	st.contReq = gYt.accountBrowse("FEchannels", st.page.continuation);
	btLog("ui: channels loading more");
	gBottomDirty = true;
}

static const std::vector<YtItem>& activeLibrary()
{
	if (gAuth.signedIn()) return gPlaylists.page.items;
	return gLibTab == 1 ? gSavedView : gLikedView;
}

static void selectLibraryTab(int tab)
{
	setBrowseFocusVisible(false);
	if (gAuth.signedIn()) return; // signed-in Library is the playlists list (no local Liked/Saved tabs)
	tab = (tab % 2 + 2) % 2;
	if (tab == gLibTab) return;
	gLibTab = tab;
	gLibSel = 0;
	resetListScroll(gLibTop, gLibScroll);
	gBottomDirty = true;
	btLog("ui: library tab %d (%s)", tab, libraryTabName(tab));
}

static std::string selectedBrowseVideoId()
{
	if (gState == ST_HOME)
	{
		const auto& items = homeItems();
		if (gHomeSel >= 0 && gHomeSel < (int)items.size() && !items[gHomeSel].isChannel && !items[gHomeSel].isPlaylist)
			return items[gHomeSel].videoId;
	}
	else if (gState == ST_SEARCH || gState == ST_SEARCH_INPUT)
	{
		if (gSearchSel >= 0 && gSearchSel < (int)gSearchPage.items.size() && !gSearchPage.items[gSearchSel].isChannel)
			return gSearchPage.items[gSearchSel].videoId;
	}
	else if (gState == ST_DETAILS) return gDetailItem.videoId;
	else if (gState == ST_CHANNEL)
	{
		if (gChannelSel >= 0 && gChannelSel < (int)gChannel.items.size()) return gChannel.items[gChannelSel].videoId;
	}
	else if (gState == ST_SUBS)
	{
		if (gSubsSel >= 0 && gSubsSel < (int)gSubs.page.items.size() && !gSubs.page.items[gSubsSel].isPlaylist &&
		    !gSubs.page.items[gSubsSel].isChannel)
			return gSubs.page.items[gSubsSel].videoId;
	}
	else if (gState == ST_HISTORY)
	{
		if (gHistSel >= 0 && gHistSel < (int)gHist.page.items.size() && !gHist.page.items[gHistSel].isPlaylist)
			return gHist.page.items[gHistSel].videoId;
	}
	else if (gState == ST_LIBRARY)
	{
		const auto& vec = activeLibrary();
		if (gLibSel >= 0 && gLibSel < (int)vec.size() && !vec[gLibSel].isPlaylist && btValidVideoId(vec[gLibSel].videoId))
			return vec[gLibSel].videoId;
	}
	else if (gState == ST_PLAYLIST)
	{
		if (gPlaylistSel >= 0 && gPlaylistSel < (int)gPlaylistItems.page.items.size())
		{
			const auto& it = gPlaylistItems.page.items[gPlaylistSel];
			if (!it.isPlaylist && btValidVideoId(it.videoId)) return it.videoId;
		}
	}
	else if (gState == ST_DOWNLOADS)
	{
		std::vector<DownloadEntry> vis = downloadsForTab(gDownloadsTab);
		if (gDownloadsSel >= 0 && gDownloadsSel < (int)vis.size() && btValidVideoId(vis[gDownloadsSel].videoId))
			return vis[gDownloadsSel].videoId;
	}
	return "";
}

static void drawTopBlank()
{
	if (!gTop || !gGl) return;
	SDL_GL_MakeCurrent(gTop, gGl);
	topGlClear();
	topGlDrawOverlay();
	SDL_GL_SwapWindow(gTop);
	gTopArtShown = "#blank";
	gTopOverlayDirty = false;
	gTopChromeKey = std::to_string((int)gState) + "|" + gHintKey;
}

static bool browseListScrollActive()
{
	if (!isListState(gState) || gState == ST_YOU) return false;
	if (gHistSwipeActive || gFeedSwipeActive) return false;
	return gListFling.active || (gTouchDrag && gTouchMoved && !gTouchHoriz);
}

static void syncTopArt(bool force)
{
	if (!isBrowsingState(gState) || !gTopGlOk) return;
	std::string id = selectedBrowseVideoId();
	if (id.empty())
	{
		if (force || gTopArtShown != "#blank")
		{
			SDL_GL_MakeCurrent(gTop, gGl);
			topGlClear();
			topGlDrawOverlay();
			SDL_GL_SwapWindow(gTop);
			gTopArtShown = "#blank";
		}
		gTopOverlayDirty = false;
		gTopChromeKey.clear();
		return;
	}
	gThumbs.ensureSmall(id);
	// Keep the top artwork for the very top visible row loaded, but do not queue large
	// thumbnails for every row passed while touch scrolling/flinging; load once scrolling stops.
	if (!browseListScrollActive()) gThumbs.ensureBig(id);
	const ThumbImage* img = gThumbs.bigImage(id);
	if (!img)
	{
		if (force || (gTopArtShown != "#blank" && gTopArtShown != id))
		{
			SDL_GL_MakeCurrent(gTop, gGl);
			topGlClear();
			topGlDrawOverlay();
			SDL_GL_SwapWindow(gTop);
			gTopArtShown = "#blank";
		}
		gTopOverlayDirty = false;
		return;
	}
	if (force || gTopArtShown != id)
	{
		SDL_GL_MakeCurrent(gTop, gGl);
		topGlShowRGBA(img->rgba.data(), img->w, img->h);
		SDL_GL_SwapWindow(gTop);
		gTopArtShown = id;
	}
	gTopOverlayDirty = false;
	gTopChromeKey.clear();
}

static void clampListTop(int& top, int sel, int count, int visible)
{
	if (sel < top) top = sel;
	if (sel >= top + visible) top = sel - visible + 1;
	int maxTop = std::max(0, count - visible);
	top = std::max(0, std::min(top, maxTop));
}

static listscroll::Metrics rowListMetrics(int count, int visible, int listY)
{
	return listscroll::Metrics{count, visible, searchui::kRowPitch, searchui::kRowH, listY, searchui::kDockY};
}
static listscroll::Metrics relatedListMetrics(int count)
{
	return listscroll::Metrics{count, REL_VISIBLE, REL_ROW_PITCH, REL_ROW_H, REL_ROWS_Y_PX, searchui::kDockY};
}

// Keeps the selected row fully visible (with room for its focus halo) and updates the row
// index that corresponds to the top of the list.
static void ensureListSelectionVisible(int& top, int sel, ListScrollState& sc, const listscroll::Metrics& m)
{
	if (m.count <= 0)
	{
		top = 0;
		sc.offset = 0;
		sc.free = false;
		return;
	}
	sel = std::max(0, std::min(m.count - 1, sel));
	sc.offset = listscroll::offsetForSelection(sc.offset, sel, m);
	sc.free = false;
	top = std::max(0, std::min(m.count - 1, sc.offset / std::max(1, m.rowPitch)));
}

static void lockListSelection(int& top, int sel, ListScrollState& sc, const listscroll::Metrics& m)
{
	ensureListSelectionVisible(top, sel, sc, m);
	if (getenv("BT_DEBUG")) btLog("ui: list lock offset=%d", sc.offset);
}

// Keeps top/sel and the pixel offset in sync in both modes:
//  - locked (D-pad): the selected row stays fully visible; offset may be a partial row
//  - free (touch):   offset drives the list and the first drawn row is the selection
static void syncListScrollForDraw(int& top, int& sel, ListScrollState& sc, const listscroll::Metrics& m)
{
	if (m.count <= 0)
	{
		top = 0;
		sel = 0;
		sc.offset = 0;
		sc.free = false;
		return;
	}
	sel = std::max(0, std::min(m.count - 1, sel));
	if (sc.free)
	{
		sc.offset = listscroll::clampOffset(sc.offset, m);
		top = std::max(0, std::min(m.count - 1, sc.offset / std::max(1, m.rowPitch)));
		sel = top;
	}
	else
	{
		ensureListSelectionVisible(top, sel, sc, m);
	}
}

// First D-pad press: snap the list to the first video visible on screen and return to
// row-locked selection.
static void snapListScrollForDpad(int& top, int& sel, ListScrollState& sc, const listscroll::Metrics& m)
{
	if (m.count <= 0)
	{
		top = 0;
		sel = 0;
		sc.offset = 0;
		sc.free = false;
		return;
	}
	int offset = listscroll::clampOffset(sc.offset, m);
	if (sc.free || sel != top)
	{
		int first = listscroll::firstVisibleRow(offset, m);
		top = first;
		sel = first;
	}
	sc.free = false;
	int pitch = std::max(1, m.rowPitch);
	sc.offset = std::min(listscroll::maxOffset(m), top * pitch);
	// If the alignment offset had to be clamped at the very bottom, the selected row can
	// sit slightly below the list top; it is still fully visible, so keep it selected.
	int selY = m.listY + sel * pitch - sc.offset;
	if (selY < m.listY || selY + m.rowH + listscroll::kFocusPadPx > m.viewportBottom)
		sc.offset = listscroll::offsetForSelection(sc.offset, sel, m);
	if (getenv("BT_DEBUG")) btLog("ui: dpad snap state=%d offset=%d top=%d sel=%d", (int)gState, offset, top, sel);
}

static bool snapActiveListForDpad()
{
	if (gState == ST_HOME)
	{
		snapListScrollForDpad(gHomeTop, gHomeSel, gHomeScroll,
		                      rowListMetrics((int)homeItems().size(), HOME_VISIBLE, HOME_ROWS_Y_PX));
		return true;
	}
	if (gState == ST_SEARCH)
	{
		snapListScrollForDpad(gSearchTop, gSearchSel, gSearchScroll,
		                      rowListMetrics((int)gSearchPage.items.size(), HOME_VISIBLE, searchui::kRowY));
		return true;
	}
	if (gState == ST_CHANNEL)
	{
		snapListScrollForDpad(gChannelTop, gChannelSel, gChannelScroll,
		                      rowListMetrics((int)gChannel.items.size(), CHANNEL_VISIBLE, CHANNEL_ROWS_Y_PX));
		return true;
	}
	if (gState == ST_SUBS)
	{
		snapListScrollForDpad(gSubsTop, gSubsSel, gSubsScroll,
		                      rowListMetrics((int)gSubs.page.items.size(), SUBS_VISIBLE, SUBS_ROWS_Y_PX));
		return true;
	}
	if (gState == ST_CHANNELS)
	{
		snapListScrollForDpad(gChannelsTop, gChannelsSel, gChannelsScroll,
		                      rowListMetrics((int)gChannels.page.items.size(), PAGE_VISIBLE, CHANNELS_ROWS_Y_PX));
		return true;
	}
	if (gState == ST_HISTORY)
	{
		snapListScrollForDpad(gHistTop, gHistSel, gHistScroll,
		                      rowListMetrics((int)gHist.page.items.size(), HISTORY_VISIBLE, HISTORY_ROWS_Y_PX));
		return true;
	}
	if (gState == ST_LIBRARY)
	{
		snapListScrollForDpad(gLibTop, gLibSel, gLibScroll,
		                      rowListMetrics((int)activeLibrary().size(), libraryVisibleRows(), libraryRowsY()));
		return true;
	}
	if (gState == ST_PLAYLIST)
	{
		snapListScrollForDpad(gPlaylistTop, gPlaylistSel, gPlaylistScroll,
		                      rowListMetrics((int)gPlaylistItems.page.items.size(), PLAYLIST_VISIBLE, PLAYLIST_ROWS_Y_PX));
		return true;
	}
	if (gState == ST_DOWNLOADS)
	{
		snapListScrollForDpad(gDownloadsTop, gDownloadsSel, gDownloadsScroll,
		                      rowListMetrics(downloadVisibleCountForTab(gDownloadsTab), DOWNLOADS_VISIBLE,
		                                     DOWNLOADS_ROWS_Y_PX));
		return true;
	}
	if (gState == ST_PLAYING && gPlayPage == PP_RELATED)
	{
		snapListScrollForDpad(gPlayRelTop, gPlayRelSel, gPlayRelScroll, relatedListMetrics((int)gPlayDetails.related.size()));
		return true;
	}
	return false;
}

static bool scrollListOffset(int& top, int& sel, ListScrollState& sc, const listscroll::Metrics& m, int deltaPx)
{
	if (m.count <= 0) return false;
	int before = sc.offset;
	int offset = listscroll::clampOffset(before + deltaPx, m);
	sc.offset = offset;
	sc.free = true;
	top = std::max(0, std::min(m.count - 1, offset / std::max(1, m.rowPitch)));
	sel = top;
	if (offset == before) return false;
	if (getenv("BT_DEBUG"))
		btLog("ui: scroll state=%d offset=%d top=%d sel=%d delta=%d", (int)gState, offset, top, sel, deltaPx);
	gBottomDirty = true;
	return true;
}

static void moveYouSelection(int dy)
{
	int n = gKidsMode ? 2 : 5;
	if (!gYouFocusVisible)
	{
		gYouFocusVisible = true;
		gYouSel = dy < 0 ? n - 1 : 0;
	}
	else
	{
		gYouSel = ((gYouSel + dy) % n + n) % n;
	}
	gBottomDirty = true;
}
static void moveActiveSel(int dy)
{
	if (dy == 0) return;
	stopListFling();
	if (getenv("BT_DEBUG")) btLog("ui: list move state=%d dy=%d", (int)gState, dy);
	bool focusList = (isListState(gState) && gState != ST_SEARCH) ||
	                 (gState == ST_PLAYING && gPlayPage == PP_RELATED);
	if (!gBrowseFocusVisible && focusList)
	{
		// First D-pad press selects the first video visible on screen and snaps the list
		// back to row-locked focus instead of skipping a row.
		snapActiveListForDpad();
		setBrowseFocusVisible(true);
		return;
	}
	setBrowseFocusVisible(true);
	if (gState == ST_HOME)
	{
		const auto& items = homeItems();
		if (items.empty()) return;
		gHomeSel = std::max(0, std::min((int)items.size() - 1, gHomeSel + dy));
		lockListSelection(gHomeTop, gHomeSel, gHomeScroll,
		                  rowListMetrics((int)items.size(), HOME_VISIBLE, HOME_ROWS_Y_PX));
		gBottomDirty = true;
	}
	else if (gState == ST_SEARCH)
	{
		if (gSearchPage.items.empty()) return;
		gSearchSel = std::max(0, std::min((int)gSearchPage.items.size() - 1, gSearchSel + dy));
		lockListSelection(gSearchTop, gSearchSel, gSearchScroll,
		                  rowListMetrics((int)gSearchPage.items.size(), HOME_VISIBLE, searchui::kRowY));
		if (gSearchSel >= (int)gSearchPage.items.size() - 3) searchAppend();
		gBottomDirty = true;
	}
	else if (gState == ST_CHANNEL)
	{
		if (gChannel.items.empty()) return;
		gChannelSel = std::max(0, std::min((int)gChannel.items.size() - 1, gChannelSel + dy));
		lockListSelection(gChannelTop, gChannelSel, gChannelScroll,
		                  rowListMetrics((int)gChannel.items.size(), CHANNEL_VISIBLE, CHANNEL_ROWS_Y_PX));
		if (gChannelSel >= (int)gChannel.items.size() - 3) loadChannelMore();
		gBottomDirty = true;
	}
	else if (gState == ST_SUBS)
	{
		if (gSubs.page.items.empty()) return;
		gSubsSel = std::max(0, std::min((int)gSubs.page.items.size() - 1, gSubsSel + dy));
		lockListSelection(gSubsTop, gSubsSel, gSubsScroll,
		                  rowListMetrics((int)gSubs.page.items.size(), SUBS_VISIBLE, SUBS_ROWS_Y_PX));
		gBottomDirty = true;
	}
	else if (gState == ST_CHANNELS)
	{
		if (gChannels.page.items.empty()) return;
		gChannelsSel = std::max(0, std::min((int)gChannels.page.items.size() - 1, gChannelsSel + dy));
		lockListSelection(gChannelsTop, gChannelsSel, gChannelsScroll,
		                  rowListMetrics((int)gChannels.page.items.size(), PAGE_VISIBLE, CHANNELS_ROWS_Y_PX));
		if (gAuth.signedIn() && gChannelsSel >= (int)gChannels.page.items.size() - 3)
			fetchAccountChannelsMore();
		gBottomDirty = true;
	}
	else if (gState == ST_HISTORY)
	{
		if (gHist.page.items.empty()) return;
		gHistSel = std::max(0, std::min((int)gHist.page.items.size() - 1, gHistSel + dy));
		lockListSelection(gHistTop, gHistSel, gHistScroll,
		                  rowListMetrics((int)gHist.page.items.size(), HISTORY_VISIBLE, HISTORY_ROWS_Y_PX));
		gBottomDirty = true;
	}
	else if (gState == ST_YOU)
	{
		moveYouSelection(dy);
	}
	else if (gState == ST_LIBRARY)
	{
		const auto& vec = activeLibrary();
		if (vec.empty()) return;
		gLibSel = std::max(0, std::min((int)vec.size() - 1, gLibSel + dy));
		lockListSelection(gLibTop, gLibSel, gLibScroll,
		                  rowListMetrics((int)vec.size(), libraryVisibleRows(), libraryRowsY()));
		gBottomDirty = true;
	}
	else if (gState == ST_PLAYLIST)
	{
		const auto& vec = gPlaylistItems.page.items;
		if (vec.empty()) return;
		gPlaylistSel = std::max(0, std::min((int)vec.size() - 1, gPlaylistSel + dy));
		lockListSelection(gPlaylistTop, gPlaylistSel, gPlaylistScroll,
		                  rowListMetrics((int)vec.size(), PLAYLIST_VISIBLE, PLAYLIST_ROWS_Y_PX));
		gBottomDirty = true;
	}
	else if (gState == ST_PLAYING && gPlayPage == PP_RELATED)
	{
		if (gPlayDetails.related.empty()) return;
		gPlayRelSel = std::max(0, std::min((int)gPlayDetails.related.size() - 1, gPlayRelSel + dy));
		lockListSelection(gPlayRelTop, gPlayRelSel, gPlayRelScroll,
		                  relatedListMetrics((int)gPlayDetails.related.size()));
		gBottomDirty = true;
	}
	else if (gState == ST_PLAYING && gPlayPage == PP_INFO)
	{
		gPlayInfoScroll = std::max(0, std::min(gPlayInfoMaxScroll, gPlayInfoScroll + dy));
		gBottomDirty = true;
	}
	else if (gState == ST_DOWNLOADS)
	{
		int n = downloadVisibleCountForTab(gDownloadsTab);
		if (n <= 0) return;
		gDownloadsSel = std::max(0, std::min(n - 1, gDownloadsSel + dy));
		lockListSelection(gDownloadsTop, gDownloadsSel, gDownloadsScroll,
		                  rowListMetrics(n, DOWNLOADS_VISIBLE, DOWNLOADS_ROWS_Y_PX));
		gBottomDirty = true;
	}
	else if (gState == ST_DETAILS)
	{
		gDetailsScroll = std::max(0, std::min(gDetailsMaxScroll, gDetailsScroll + dy));
		gBottomDirty = true;
	}
}

static bool scrollListByPx(int deltaPx)
{
	if (deltaPx == 0) return false;
	if (gState == ST_HOME)
	{
		const auto& items = homeItems();
		return scrollListOffset(gHomeTop, gHomeSel, gHomeScroll,
		                        rowListMetrics((int)items.size(), HOME_VISIBLE, HOME_ROWS_Y_PX), deltaPx);
	}
	else if (gState == ST_SEARCH)
	{
		int n = (int)gSearchPage.items.size();
		bool moved = scrollListOffset(gSearchTop, gSearchSel, gSearchScroll,
		                              rowListMetrics(n, HOME_VISIBLE, searchui::kRowY), deltaPx);
		if (n > 0 && gSearchTop + HOME_VISIBLE >= n - 2) searchAppend();
		return moved;
	}
	else if (gState == ST_CHANNEL)
	{
		int n = (int)gChannel.items.size();
		bool moved = scrollListOffset(gChannelTop, gChannelSel, gChannelScroll,
		                              rowListMetrics(n, CHANNEL_VISIBLE, CHANNEL_ROWS_Y_PX), deltaPx);
		if (n > 0 && gChannelTop + CHANNEL_VISIBLE >= n - 2) loadChannelMore();
		return moved;
	}
	else if (gState == ST_SUBS)
	{
		int n = (int)gSubs.page.items.size();
		return scrollListOffset(gSubsTop, gSubsSel, gSubsScroll, rowListMetrics(n, SUBS_VISIBLE, SUBS_ROWS_Y_PX),
		                        deltaPx);
	}
	else if (gState == ST_HISTORY)
	{
		int n = (int)gHist.page.items.size();
		return scrollListOffset(gHistTop, gHistSel, gHistScroll,
		                        rowListMetrics(n, HISTORY_VISIBLE, HISTORY_ROWS_Y_PX), deltaPx);
	}
	else if (gState == ST_CHANNELS)
	{
		int n = (int)gChannels.page.items.size();
		bool moved = scrollListOffset(gChannelsTop, gChannelsSel, gChannelsScroll,
		                              rowListMetrics(n, PAGE_VISIBLE, CHANNELS_ROWS_Y_PX), deltaPx);
		if (gAuth.signedIn() && n > 0 && gChannelsTop + PAGE_VISIBLE >= n - 2) fetchAccountChannelsMore();
		return moved;
	}
	else if (gState == ST_LIBRARY)
	{
		int n = (int)activeLibrary().size();
		return scrollListOffset(gLibTop, gLibSel, gLibScroll,
		                        rowListMetrics(n, libraryVisibleRows(), libraryRowsY()), deltaPx);
	}
	else if (gState == ST_PLAYLIST)
	{
		int n = (int)gPlaylistItems.page.items.size();
		return scrollListOffset(gPlaylistTop, gPlaylistSel, gPlaylistScroll,
		                        rowListMetrics(n, PLAYLIST_VISIBLE, PLAYLIST_ROWS_Y_PX), deltaPx);
	}
	else if (gState == ST_PLAYING && gPlayPage == PP_RELATED)
	{
		int n = (int)gPlayDetails.related.size();
		return scrollListOffset(gPlayRelTop, gPlayRelSel, gPlayRelScroll, relatedListMetrics(n), deltaPx);
	}
	else if (gState == ST_DOWNLOADS)
	{
		int n = downloadVisibleCountForTab(gDownloadsTab);
		return scrollListOffset(gDownloadsTop, gDownloadsSel, gDownloadsScroll,
		                        rowListMetrics(n, DOWNLOADS_VISIBLE, DOWNLOADS_ROWS_Y_PX), deltaPx);
	}
	return false;
}

// Momentum after a real touch flick. Velocities are in spec px/s (positive = toward later items).
static const double LIST_FLING_MIN_SPEED = 650.0;
static const double LIST_FLING_MAX_SPEED = 7000.0;
static const double LIST_FLING_TAU_MS = 280.0;
static const double LIST_FLING_STOP_SPEED = 180.0;

static void stopListFling()
{
	gListFling.active = false;
	gListFling.velocity = 0.0;
}

static void resetListDragVelocity()
{
	gListDragVelocityValid = false;
	gListDragLastMs = 0;
	gListDragPendingPx = 0;
	gListDragVelocity = 0.0;
}

static void recordListDragPx(int deltaPx, long long ms)
{
	if (ms <= 0 || deltaPx == 0) return;
	gListDragPendingPx += deltaPx;
	if (!gListDragVelocityValid || gListDragLastMs <= 0)
	{
		gListDragVelocityValid = true;
		gListDragLastMs = ms;
		return;
	}
	long long dt = ms - gListDragLastMs;
	if (dt <= 0) return;
	if (dt > 120) gListDragVelocity = 0.0;
	double inst = (double)gListDragPendingPx * 1000.0 / (double)dt;
	double alpha = std::min(0.7, (double)dt / 50.0);
	gListDragVelocity += (inst - gListDragVelocity) * alpha;
	gListDragPendingPx = 0;
	gListDragLastMs = ms;
}

static void maybeStartListFling(long long ms)
{
	if (ms <= 0 || !gListDragVelocityValid || gListDragLastMs <= 0) return;
	if (gState == ST_YOU) return;
	if (ms - gListDragLastMs > 90) return;
	double v = std::max(-LIST_FLING_MAX_SPEED, std::min(LIST_FLING_MAX_SPEED, gListDragVelocity));
	if (std::fabs(v) < LIST_FLING_MIN_SPEED) return;
	gListFling.active = true;
	gListFling.state = gState;
	gListFling.velocity = v;
	gListFling.lastMs = ms;
	if (getenv("BT_DEBUG")) btLog("ui: fling start state=%d velocity=%.0f", (int)gState, v);
}

static void updateListFling(long long now)
{
	if (!gListFling.active) return;
	bool eligible = gListFling.state == gState &&
	                ((isListState(gState) && gState != ST_YOU) || (gState == ST_PLAYING && gPlayPage == PP_RELATED));
	if (!eligible)
	{
		stopListFling();
		return;
	}
	long long dt = now - gListFling.lastMs;
	if (dt < 4) return;
	if (dt > 40) dt = 40;
	gListFling.lastMs = now;
	int step = (int)lround(gListFling.velocity * (double)dt / 1000.0);
	if (step != 0 && !scrollListByPx(step))
	{
		if (getenv("BT_DEBUG")) btLog("ui: fling stop state=%d boundary velocity=%.0f", (int)gState, gListFling.velocity);
		stopListFling();
		return;
	}
	gListFling.velocity *= std::exp(-(double)dt / LIST_FLING_TAU_MS);
	if (std::fabs(gListFling.velocity) < LIST_FLING_STOP_SPEED)
	{
		if (getenv("BT_DEBUG")) btLog("ui: fling stop state=%d done", (int)gState);
		stopListFling();
	}
}

// Legacy step scrolling for the description / info / comments panes (not row lists).
static void scrollPageStep(int steps)
{
	if (steps == 0) return;
	if (gState == ST_PLAYING && gPlayPage == PP_INFO)
	{
		gPlayInfoScroll = std::max(0, std::min(gPlayInfoMaxScroll, gPlayInfoScroll + steps));
		gBottomDirty = true;
	}
	else if (gState == ST_PLAYING && gPlayPage == PP_COMMENTS)
	{
		gPlayCommentsScroll = std::max(0, std::min(gPlayCommentsMaxScroll, gPlayCommentsScroll + steps * 24));
		gPlayCommentsAutoMoreArmed = true;
		gBottomDirty = true;
	}
	else if (gState == ST_DETAILS)
	{
		gDetailsScroll = std::max(0, std::min(gDetailsMaxScroll, gDetailsScroll + steps));
		gBottomDirty = true;
	}
}

static void activateYouRow()
{
	gYouFocusVisible = false;
	if (gKidsMode)
	{
		gYouSel = std::max(0, std::min(1, gYouSel));
		if (gYouSel == 0) pinOpen(PIN_OPEN_SETTINGS);
		else pinOpen(PIN_EXIT_KIDS);
		return;
	}
	bool s = gAuth.signedIn();
	(void)s;
	int n = 5;
	gYouSel = std::max(0, std::min(n - 1, gYouSel));
	if (gYouSel == 0) openHistory();
	else if (gYouSel == 1) openLibrary();
	else if (gYouSel == 2) openDownloads();
	else if (gYouSel == 3) sbOpenSettings();
	else { btLog("ui: quit from You"); gQuit = true; }
}

static void activateActiveItem()
{
	if (gState == ST_HOME)
	{
		const auto& items = homeItems();
		if (gHomeSel < 0 || gHomeSel >= (int)items.size()) return;
		YtItem it = items[gHomeSel];
		if (it.isChannel) openChannel(it.channelId, ST_HOME, it.title);
		else if (!it.isPlaylist) openDetails(it, ST_HOME);
		else openPlaylist(it.playlistId, it.title);
	}
	else if (gState == ST_SEARCH)
	{
		if (gSearchSel < 0 || gSearchSel >= (int)gSearchPage.items.size()) return;
		YtItem it = gSearchPage.items[gSearchSel];
		if (it.isChannel) openChannel(it.channelId, ST_SEARCH, it.title);
		else openDetails(it, ST_SEARCH);
	}
	else if (gState == ST_CHANNEL)
	{
		if (gChannelSel < 0 || gChannelSel >= (int)gChannel.items.size()) return;
		openDetails(gChannel.items[gChannelSel], ST_CHANNEL);
	}
	else if (gState == ST_SUBS)
	{
		if (!gAuth.signedIn() && gSubs.page.items.empty()) { openImport(); return; }
		if (gSubsSel < 0 || gSubsSel >= (int)gSubs.page.items.size()) return;
		const auto& it = gSubs.page.items[gSubsSel];
		if (it.isChannel) openChannel(it.channelId, ST_SUBS, it.title);
		else if (it.isPlaylist) openPlaylist(it.playlistId, it.title);
		else openDetails(it, ST_SUBS);
	}
	else if (gState == ST_CHANNELS)
	{
		if (gChannelsSel < 0 || gChannelsSel >= (int)gChannels.page.items.size()) return;
		const auto& it = gChannels.page.items[gChannelsSel];
		if (it.isChannel) openChannel(it.channelId, ST_CHANNELS, it.title);
	}
	else if (gState == ST_HISTORY)
	{
		if (gHistSel < 0 || gHistSel >= (int)gHist.page.items.size()) return;
		const auto& it = gHist.page.items[gHistSel];
		if (it.isPlaylist) openPlaylist(it.playlistId, it.title);
		else openDetails(it, ST_HISTORY);
	}
	else if (gState == ST_YOU)
	{
		activateYouRow();
	}
	else if (gState == ST_LIBRARY)
	{
		const auto& vec = activeLibrary();
		if (gLibSel < 0 || gLibSel >= (int)vec.size()) return;
		if (gAuth.signedIn() || vec[gLibSel].isPlaylist)
		{
			if (vec[gLibSel].isPlaylist) openPlaylist(vec[gLibSel].playlistId, vec[gLibSel].title);
			return;
		}
		openDetails(vec[gLibSel], ST_LIBRARY);
	}
	else if (gState == ST_PLAYLIST)
	{
		const auto& vec = gPlaylistItems.page.items;
		if (gPlaylistSel < 0 || gPlaylistSel >= (int)vec.size()) return;
		openDetails(vec[gPlaylistSel], ST_PLAYLIST);
	}
	else if (gState == ST_DOWNLOADS)
	{
		activateDownloadItem();
	}
	else if (gState == ST_PLAYING && gPlayPage == PP_RELATED)
	{
		if (gPlayRelSel < 0 || gPlayRelSel >= (int)gPlayDetails.related.size()) return;
		YtItem it = gPlayDetails.related[gPlayRelSel];
		btLog("ui: open related %s", it.videoId.c_str());
		gPlayer.stop();
		clearTopScreen();
		gMediaLoaded = false;
		gThumbs.releaseSmall(gRen);
		gPlayPage = PP_CONTROLS;
		openDetails(it, ST_HOME);
	}
}

// ---------- shared card drawing ----------
struct ClipSave
{
	bool enabled = false;
	SDL_Rect rect{0, 0, 0, 0};
};
static ClipSave pushClipIntersect(const SDL_Rect& r)
{
	ClipSave s;
	s.enabled = SDL_RenderIsClipEnabled(gRen) == SDL_TRUE;
	SDL_Rect cur{0, 0, UI_W, UI_H};
	if (s.enabled) SDL_RenderGetClipRect(gRen, &cur);
	s.rect = cur;
	int x0 = std::max(r.x, cur.x), y0 = std::max(r.y, cur.y);
	int x1 = std::min(r.x + r.w, cur.x + cur.w), y1 = std::min(r.y + r.h, cur.y + cur.h);
	SDL_Rect inter{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
	SDL_RenderSetClipRect(gRen, &inter);
	return s;
}
static void popClip(const ClipSave& s)
{
	if (s.enabled) SDL_RenderSetClipRect(gRen, &s.rect);
	else SDL_RenderSetClipRect(gRen, nullptr);
}

static void drawVideoDurationBadgePx(const std::string& duration, int thumbX, int thumbY)
{
	std::string text = searchui::durationBadgeText(duration);
	if (text.empty()) return;
	int tw = specTextWidthPx(gFSearchBadge, text);
	int maxW = searchui::kThumbW - 2 * searchui::kBadgeInset;
	int bw = std::min(maxW, tw + 2 * searchui::kBadgePadX);
	int bh = searchui::kBadgeHeight;
	int bx = thumbX + searchui::kThumbW - searchui::kBadgeInset - bw;
	int by = thumbY + searchui::kThumbH - searchui::kBadgeInset - bh;
	fillSpecRoundRect(bx, by, bw, bh, searchui::kBadgeRadius, C_SEARCH_BG);
	std::string shown = fitHead(gFSearchBadge, text, PX(std::max(8, bw - 2 * searchui::kBadgePadX)));
	drawSpecTextCenteredMid(gFSearchBadge, shown, bx + bw / 2, by + bh / 2, C_SEARCH_TEXT);
}

// Unified row style used by Search, Home, Subscriptions, History, Channel, Channels, Library and Playlist.
// Unfocused rows have no border/fill; focused rows use the shared white halo + dark surface.
static void drawVideoRowContent(const YtItem& it, int rowY, bool focused, int rightReservePx = 0, int offsetXSpec = 0)
{
	const int rowX = searchui::kRowX, rowW = searchui::kRowW, rowH = searchui::kRowH;
	if (focused)
	{
		drawSettingsFocusHalo(rowX, rowY, rowW, rowH, searchui::kRowRadius);
		fillSpecRoundRect(rowX, rowY, rowW, rowH, searchui::kRowRadius, C_SEARCH_SURFACE);
	}
	int thumbX = searchui::kThumbX + offsetXSpec;
	int thumbY = rowY + (rowH - searchui::kThumbH) / 2;
	SDL_Color thumbBg = focused ? C_SEARCH_SURFACE : C_SEARCH_BG;
	SDL_Texture* tex = nullptr;
	bool isChannel = it.isChannel;
	if (isChannel)
	{
		if (!it.channelId.empty())
		{
			gThumbs.ensureAvatar(it.channelId, it.avatarUrl);
			tex = gThumbs.avatarTexture(it.channelId, gRen);
		}
	}
	else if (searchui::shouldRequestThumbnail(it.videoId, isChannel))
	{
		gThumbs.ensureSmall(it.videoId);
		tex = gThumbs.smallTexture(it.videoId, gRen);
	}
	if (isChannel)
	{
		const int av = 88, avR = av / 2;
		int ax = thumbX + (searchui::kThumbW - av) / 2;
		int ay = thumbY + (searchui::kThumbH - av) / 2;
		if (tex)
		{
			SDL_Rect ar = specRect(ax, ay, av, av);
			int rad = std::max(1, PX(avR));
			drawTextureAspectFillRoundedAA(tex, ar.x, ar.y, ar.w, ar.h, rad, thumbBg);
		}
		else
		{
			fillSpecRoundRect(ax, ay, av, av, avR, C_SEARCH_KEY);
			drawSpecIconCentered(IC_YOU, ax + av / 2, ay + av / 2, 42, C_SEARCH_SECONDARY);
		}
	}
	else if (tex)
	{
		SDL_Rect tr = specRect(thumbX, thumbY, searchui::kThumbW, searchui::kThumbH);
		int rad = std::max(1, PX(searchui::kThumbRadius));
		drawTextureAspectFillRoundedAA(tex, tr.x, tr.y, tr.w, tr.h, rad, thumbBg);
	}
	else
	{
		fillSpecRoundRect(thumbX, thumbY, searchui::kThumbW, searchui::kThumbH, searchui::kThumbRadius, C_SEARCH_KEY);
		BtIcon ic = it.isPlaylist ? IC_LIBRARY : IC_TABLER_PHOTO;
		drawSpecIconCentered(ic, thumbX + searchui::kThumbW / 2, thumbY + searchui::kThumbH / 2, 42,
		                     C_SEARCH_SECONDARY);
	}
	if (!isChannel) drawVideoDurationBadgePx(it.duration, thumbX, thumbY);
	std::string title = it.title.empty() ? (isChannel ? it.channelId : it.videoId) : it.title;
	if (!isChannel && btValidVideoId(it.videoId)) title = displayTitleFor(it.videoId, title);
	int maxTextLogical = PX(std::max(80, searchui::kRowTextW - rightReservePx));
	auto wrapped = wrapText(gFSearchRowTitle, title, maxTextLogical);
	auto lines = searchui::clampTitleLines(std::move(wrapped), maxTextLogical,
	                                       [&](const std::string& t) { return textWidth(gFSearchRowTitle, t); });
	std::string meta;
	if (isChannel)
		meta = searchui::joinMetadata({it.subscribers, it.description});
	else
		meta = searchui::videoMetadata(it.channel, it.views, it.published);
	if (!meta.empty()) meta = fitHead(gFSearchRowMeta, meta, maxTextLogical);
	int lineH = PX(searchui::kTitleLinePx);
	int metaH = meta.empty() ? 0 : PX(searchui::kMetaLinePx);
	int contentH = (int)lines.size() * lineH + metaH;
	int top = PX(rowY) + (PX(rowH) - contentH) / 2;
	int textX = PX(searchui::kRowTextX + offsetXSpec);
	for (size_t i = 0; i < lines.size(); i++)
		drawText(gFSearchRowTitle, lines[i], textX, top + (int)i * lineH, C_SEARCH_TEXT);
	if (!meta.empty())
		drawText(gFSearchRowMeta, meta, textX, top + (int)lines.size() * lineH, C_SEARCH_SECONDARY);
}

static void drawSimpleRowList(const std::vector<YtItem>& items, int sel, int offsetPx, int yPx, int rightReservePx = 0)
{
	if (items.empty()) return;
	int clipTop = PX(yPx - 4);
	SDL_Rect clip{0, clipTop, UI_W, std::max(0, DOCK_SPLIT_LOGICAL_Y - clipTop)};
	SDL_RenderSetClipRect(gRen, &clip);
	int listH = std::max(0, searchui::kDockY - yPx);
	if (listH > 0) specHit(searchui::kRowX, yPx, searchui::kRowW, listH, HA_LIST_DRAG, 0);
	listscroll::Metrics m = rowListMetrics((int)items.size(), 0, yPx);
	int first = listscroll::firstDrawRow(offsetPx, searchui::kRowPitch);
	for (int idx = first; idx < (int)items.size(); idx++)
	{
		int ry = listscroll::rowTop(idx, offsetPx, m);
		if (ry >= searchui::kDockY) break;
		int visTop = listscroll::visibleTop(ry, m);
		int visH = listscroll::visibleHeight(ry, m);
		if (visH <= 0) continue;
		bool focused = gBrowseFocusVisible && idx == sel;
		drawVideoRowContent(items[(size_t)idx], ry, focused, rightReservePx);
		specHit(searchui::kRowX, visTop, searchui::kRowW, visH, HA_CARD, idx);
	}
	SDL_RenderSetClipRect(gRen, nullptr);
}

static const int SWIPE_ACTION_ICON_PX = 36;
static const int SWIPE_ACTION_ICON_PAD_PX = 20;

static int swipeActionRevealPhysical()
{
	return feedui::swipeActionRevealWidth(searchui::kRowH, SWIPE_ACTION_ICON_PX, SWIPE_ACTION_ICON_PAD_PX);
}

static int swipeActionRevealPx()
{
	return std::max(1, PX(swipeActionRevealPhysical()));
}

static int markWatchedRevealPx()
{
	return swipeActionRevealPx();
}

static int historyDeleteRevealPx()
{
	return swipeActionRevealPx();
}

static void updateFeedSwipeAnimation(long long now)
{
	if (!gFeedSwipeSettling) return;
	if (!markWatchedFeatureAvailable() || (gState != ST_HOME && gState != ST_SUBS) || gFeedSwipeState != gState)
	{
		resetFeedSwipe();
		gBottomDirty = true;
		return;
	}
	int reveal = markWatchedRevealPx();
	double target = gFeedSwipeOpenIndex >= 0 ? (double)reveal : 0.0;
	long long dt = now - gFeedSwipeAnimLastMs;
	if (dt < 15 && gFeedSwipeAnimLastMs != 0) return;
	if (dt < 0) dt = 0;
	gFeedSwipeVisual = feedui::markWatchedSwipeStep(gFeedSwipeVisual, target, dt);
	if (gFeedSwipeVisual < 0.0) gFeedSwipeVisual = 0.0;
	if (gFeedSwipeVisual > (double)reveal) gFeedSwipeVisual = (double)reveal;
	gFeedSwipeAnimLastMs = now;
	if (std::fabs(target - gFeedSwipeVisual) <= 0.5)
	{
		bool settledOpen = gFeedSwipeOpenIndex >= 0;
		if (getenv("BT_DEBUG")) btLog("ui: feed swipe settled %s", settledOpen ? "open" : "closed");
		gFeedSwipeVisual = target;
		gFeedSwipeSettling = false;
		if (gFeedSwipeOpenIndex >= 0)
		{
			gFeedSwipeDragIndex = -1;
		}
		else
		{
			gFeedSwipeDragIndex = -1;
			gFeedSwipeState = ST_HOME;
			gFeedSwipeVideoId.clear();
			gFeedSwipeAnimLastMs = 0;
		}
	}
	gBottomDirty = true;
}

static void updateHistorySwipeAnimation(long long now)
{
	if (!gHistSwipeSettling) return;
	if (gHistClearDialogOpen || gHistMenuIndex >= 0 || gState != ST_HISTORY)
	{
		resetHistorySwipe();
		gBottomDirty = true;
		return;
	}
	int reveal = historyDeleteRevealPx();
	double target = gHistSwipeOpenIndex >= 0 ? (double)reveal : 0.0;
	long long dt = now - gHistSwipeAnimLastMs;
	if (dt < 15 && gHistSwipeAnimLastMs != 0) return;
	if (dt < 0) dt = 0;
	gHistSwipeVisual = feedui::markWatchedSwipeStep(gHistSwipeVisual, target, dt);
	if (gHistSwipeVisual < 0.0) gHistSwipeVisual = 0.0;
	if (gHistSwipeVisual > (double)reveal) gHistSwipeVisual = (double)reveal;
	gHistSwipeAnimLastMs = now;
	if (std::fabs(target - gHistSwipeVisual) <= 0.5)
	{
		bool settledOpen = gHistSwipeOpenIndex >= 0;
		if (getenv("BT_DEBUG")) btLog("ui: history swipe settled %s", settledOpen ? "open" : "closed");
		gHistSwipeVisual = target;
		gHistSwipeSettling = false;
		gHistDragIndex = -1;
		if (!settledOpen) gHistSwipeAnimLastMs = 0;
	}
	gBottomDirty = true;
}

static void drawSwipeActionPx(int cy, int slideSpec, int revealSpec, BtIcon icon, SDL_Color fill, SDL_Color fg)
{
	if (slideSpec <= 0 || revealSpec <= 0) return;
	int rowRight = searchui::kRowX + searchui::kRowW;
	int visibleW = std::max(0, std::min(slideSpec, revealSpec));
	if (visibleW <= 0) return;
	SDL_Rect panel = specRect(rowRight - revealSpec, cy, revealSpec, searchui::kRowH);
	SDL_Rect visible = specRect(rowRight - visibleW, cy, visibleW, searchui::kRowH);
	ClipSave saved = pushClipIntersect(visible);
	fillRect(panel.x, panel.y, panel.w, panel.h, fill);
	drawSpecIconCentered(icon, rowRight - revealSpec / 2, cy + searchui::kRowH / 2, SWIPE_ACTION_ICON_PX, fg);
	popClip(saved);
}

static void drawMarkWatchedActionPx(int cy, int slidePhys, int revealPhys)
{
	drawSwipeActionPx(cy, slidePhys, revealPhys, IC_TABLER_EYE, C_MARK_GREEN, C_SEARCH_DARK);
}

static void drawHistoryDeleteActionPx(int cy, int slidePhys, int revealPhys)
{
	drawSwipeActionPx(cy, slidePhys, revealPhys, IC_DELETE, C_RED, C_SEARCH_DARK);
}

static void drawFeedCardList(const std::vector<YtItem>& items, AppState state, int sel, int offsetPx, int yPx)
{
	int listH = std::max(0, searchui::kDockY - yPx);
	if (listH > 0) specHit(searchui::kRowX, yPx, searchui::kRowW, listH, HA_LIST_DRAG, 0);
	bool canSwipe = markWatchedFeatureAvailable();
	if ((gFeedSwipeActive || gFeedSwipeSettling || gFeedSwipeOpenIndex >= 0) &&
	    (!canSwipe || gFeedSwipeState != state))
		resetFeedSwipe();
	if (canSwipe && (gFeedSwipeActive || gFeedSwipeSettling || gFeedSwipeOpenIndex >= 0))
	{
		int vi = gFeedSwipeActive ? gFeedSwipeDragIndex
		                          : (gFeedSwipeOpenIndex >= 0 ? gFeedSwipeOpenIndex : gFeedSwipeDragIndex);
		bool valid = vi >= 0 && vi < (int)items.size() &&
		             items[(size_t)vi].videoId == gFeedSwipeVideoId &&
		             feedSwipeItemEligible(items[(size_t)vi]);
		if (!valid) resetFeedSwipe();
	}
	int revealLogical = canSwipe ? markWatchedRevealPx() : 0;
	int revealPhys = (int)lround((double)revealLogical * gUiScale);
	int openIdx = (canSwipe && gFeedSwipeState == state) ? gFeedSwipeOpenIndex : -1;
	int visualIdx = -1;
	if (canSwipe && gFeedSwipeState == state)
	{
		if (gFeedSwipeActive) visualIdx = gFeedSwipeDragIndex;
		else if (gFeedSwipeOpenIndex >= 0) visualIdx = gFeedSwipeOpenIndex;
		else if (gFeedSwipeSettling) visualIdx = gFeedSwipeDragIndex;
	}
	bool showFocus = gBrowseFocusVisible && state == gState;
	listscroll::Metrics m = rowListMetrics((int)items.size(), 0, yPx);
	int first = listscroll::firstDrawRow(offsetPx, searchui::kRowPitch);
	for (int idx = first; idx < (int)items.size(); idx++)
	{
		int ry = listscroll::rowTop(idx, offsetPx, m);
		if (ry >= searchui::kDockY) break;
		int visTop = listscroll::visibleTop(ry, m);
		int visH = listscroll::visibleHeight(ry, m);
		if (visH <= 0) continue;
		int slidePhys = 0;
		if (canSwipe && visualIdx == idx && items[(size_t)idx].videoId == gFeedSwipeVideoId &&
		    feedSwipeItemEligible(items[(size_t)idx]))
		{
			double off = std::max(0.0, std::min((double)revealLogical, gFeedSwipeVisual));
			slidePhys = (int)lround(off * gUiScale);
		}
		if (slidePhys > 0)
		{
			int actionSlide = std::min(slidePhys, revealPhys);
			drawMarkWatchedActionPx(ry, actionSlide, revealPhys);
			drawVideoRowContent(items[(size_t)idx], ry, false, 0, -actionSlide);
			specHit(searchui::kRowX, visTop, std::max(0, searchui::kRowW - actionSlide), visH, HA_CARD, idx);
		}
		else
		{
			drawVideoRowContent(items[(size_t)idx], ry, idx == sel && showFocus, 0);
			specHit(searchui::kRowX, visTop, searchui::kRowW, visH, HA_CARD, idx);
		}
	}
	if (openIdx >= 0 && openIdx < (int)items.size())
	{
		int ry = listscroll::rowTop(openIdx, offsetPx, m);
		int visTop = listscroll::visibleTop(ry, m);
		int visH = listscroll::visibleHeight(ry, m);
		if (visH > 0)
		{
			addHit(0, 0, UI_W, UI_H, HA_FEED_SWIPE_CLOSE, 0);
			double off = std::max(0.0, std::min((double)revealLogical, gFeedSwipeVisual));
			int slidePx = std::min(revealPhys, (int)lround(off * gUiScale));
			int fgW = std::max(0, searchui::kRowW - slidePx);
			if (fgW > 0) specHit(0, visTop, searchui::kRowX + fgW, visH, HA_FEED_SWIPE_DRAG, openIdx);
			if (!gFeedSwipeSettling)
				specHit(searchui::kRowX + searchui::kRowW - revealPhys, visTop, revealPhys, visH,
				        HA_FEED_MARK_WATCHED, openIdx);
		}
	}
}

static bool accountListHasMore(const AccountListState& st)
{
	return st.loaded && !st.loading && !st.page.continuation.empty() && st.page.items.size() < MAX_LIST_ITEMS;
}
static bool subsListAtBottom()
{
	listscroll::Metrics m = rowListMetrics((int)gSubs.page.items.size(), SUBS_VISIBLE, SUBS_ROWS_Y_PX);
	return gSubsScroll.offset >= listscroll::maxOffset(m);
}
static bool subsCanLoadMore()
{
	return gAuth.signedIn() && !gSubs.page.items.empty() && !gSubs.loadingMore && accountListHasMore(gSubs);
}
static bool histCanLoadMore()
{
	return gAuth.signedIn() && !gHist.page.items.empty() && !gHist.loadingMore && accountListHasMore(gHist);
}

static bool channelHasMore()
{
	return gChannelLoaded && !gChannelLoading && !gChannel.continuation.empty() && gChannel.items.size() < MAX_LIST_ITEMS;
}

static std::string hintWithMore(const std::string& base, bool more)
{
	return more ? base + "   R: more" : base;
}

// ---------- Home (All + account shelves, or generic topics when signed out) ----------
static int homeChipWidth(int idx)
{
	return std::max(64, std::min(232, textWidth(gFMed, homeTabName(idx)) + 34));
}
static long long homeChipTotalWidth()
{
	int n = std::max(1, homeTabCount());
	long long total = 0;
	for (int i = 0; i < n; i++)
	{
		if (i) total += 8;
		total += homeChipWidth(i);
	}
	return total;
}
static long long homeChipMaxScroll()
{
	return std::max(0LL, homeChipTotalWidth() - 620);
}
static void homeChipEnsureVisible(int idx)
{
	int n = std::max(1, homeTabCount());
	idx = std::max(0, std::min(n - 1, idx));
	long long maxScroll = homeChipMaxScroll();
	if (maxScroll <= 0)
	{
		gHomeChipScroll = 0;
		return;
	}
	long long lx = 0;
	for (int i = 0; i < idx; i++) lx += homeChipWidth(i) + 8;
	long long w = homeChipWidth(idx);
	// Keep room for a visible slice of the next chip on the right so it is obvious the row scrolls.
	long long peekReserve = (idx + 1 < n) ? 46 : 0;
	long long maxRight = 620 - peekReserve;
	if (lx - gHomeChipScroll < 0) gHomeChipScroll = lx;
	else if (lx + w - gHomeChipScroll > maxRight) gHomeChipScroll = lx + w - maxRight;
	gHomeChipScroll = std::max(0LL, std::min(maxScroll, gHomeChipScroll));
}
static void homeChipSnap()
{
	int n = std::max(1, homeTabCount());
	long long maxScroll = homeChipMaxScroll();
	gHomeChipScroll = std::max(0LL, std::min(maxScroll, gHomeChipScroll));
	long long best = gHomeChipScroll, bestDist = -1;
	auto consider = [&](long long v) {
		v = std::max(0LL, std::min(maxScroll, v));
		long long d = v >= gHomeChipScroll ? v - gHomeChipScroll : gHomeChipScroll - v;
		if (bestDist < 0 || d < bestDist)
		{
			bestDist = d;
			best = v;
		}
	};
	consider(0);
	long long lx = 0;
	for (int i = 0; i < n; i++)
	{
		consider(lx);
		lx += homeChipWidth(i) + 8;
	}
	consider(maxScroll);
	gHomeChipScroll = best;
}
static void drawHome()
{
	gHits.clear();
	drawTopBar(gKidsMode ? "BananaTube Kids" : "BananaTube", true);
	int n = std::max(1, homeTabCount());
	if (gHomeTopic >= n) gHomeTopic = 0;
	if (gHomeTopic < 0) gHomeTopic = 0;
	gHomeChipScroll = std::max(0LL, std::min(homeChipMaxScroll(), gHomeChipScroll));
	SDL_Rect chipClip{10, 42, 620, 36};
	SDL_RenderSetClipRect(gRen, &chipClip);
	long long pos = 0;
	for (int i = 0; i < n; i++)
	{
		int w = homeChipWidth(i);
		long long x = 10 + pos - gHomeChipScroll;
		if (x >= 630) break;
		if (x + w > 10)
		{
			bool sel = i == gHomeTopic;
			int ix = (int)x;
			fillRoundBorder(ix, 45, w, 30, 15, sel ? C_P_TEXT : C_PANEL2, sel ? C_ACCENT : C_PANEL);
			std::string nm = fitHead(gFMed, homeTabName(i), w - 16);
			drawText(gFMed, nm, ix + (w - textWidth(gFMed, nm)) / 2, 51, sel ? C_DARK : C_TEXT);
			int hx = (int)std::max<long long>(10, x);
			int hw = (int)std::min<long long>(630, x + w) - hx;
			if (hw > 0) addHit(hx, 45, hw, 30, HA_TOPIC, i);
		}
		pos += w + 8;
	}
	SDL_RenderSetClipRect(gRen, nullptr);
	if (gKidsMode && gHomeChipScroll + 620 < homeChipTotalWidth() - 2)
	{
		// Tiny right-edge arrow on Kids Home: more categories are off-screen to the right.
		fillRoundRect(610, 47, 22, 26, 13, C_PANEL2);
		drawIcon(IC_CHEVRON, 614, 51, 18, C_ACCENT);
	}
	const auto& items = homeItems();
	long long homeNow = btNowMs();
	bool pulling = gHomePullDragging && gHomePullOffset > 0;
	bool bigLoading = gHomeLoading && items.empty();
	int pullOffset = (int)lround(gHomePullVisual);
	if (pullOffset < 0) pullOffset = 0;
	if (bigLoading)
	{
		specHit(searchui::kRowX, HOME_ROWS_Y_PX, searchui::kRowW, searchui::kDockY - HOME_ROWS_Y_PX, HA_LIST_DRAG, 0);
		drawRefreshSpinner(320, 178, 18, 4, homeNow);
		drawTextCentered(gFBig, gKidsMode ? "Loading Kids feed..." : (homeIsForYou() ? "Building For You..." : "Loading feed..."),
		                320, 224, C_ACCENT);
		if (gKidsMode)
			drawTextCentered(gFSmall, "Curated videos from trusted kids channels", 320, 256, C_DIM);
		else if (homeIsForYou())
			drawTextCentered(gFSmall, gAuth.signedIn() ? "Mixing your account subscriptions, history and likes"
			                                           : "Mixing your imported subscriptions and watch history",
			                 320, 256, C_DIM);
		else
			drawTextCentered(gFSmall, gAuth.signedIn() ? "Loading your personalised Home feed from your Google account"
			                                           : "Non-personalised topic feed from YouTube search", 320, 256, C_DIM);
	}
	else if (!gHomeError.empty() && items.empty())
	{
		specHit(searchui::kRowX, HOME_ROWS_Y_PX, searchui::kRowW, searchui::kDockY - HOME_ROWS_Y_PX, HA_LIST_DRAG, 0);
		drawTextCentered(gFMed, gKidsMode ? "Could not load Kids feed" : (homeIsForYou() ? "Could not build For You" : "Could not load feed"),
		                 320, 208, C_RED);
		drawTextCentered(gFSmall, fitHead(gFSmall, gHomeError, 580), 320, 234, C_DIM);
		drawButton(210, 270, 220, 44, "Refresh (Y)", C_ACCENT_BG, C_ACCENT, C_P_TEXT, gFMed, HA_DETAILS_REFRESH);
	}
	else if (items.empty())
	{
		specHit(searchui::kRowX, HOME_ROWS_Y_PX, searchui::kRowW, searchui::kDockY - HOME_ROWS_Y_PX, HA_LIST_DRAG, 0);
		if (gKidsMode)
		{
			drawTextCentered(gFMed, "No videos for this topic", 320, 220, C_DIM);
			drawTextCentered(gFSmall, "Try another topic or press Y to refresh.", 320, 246, C_DIM);
		}
		else if (homeIsForYou())
		{
			drawTextCentered(gFMed, "No recommendations yet", 320, 220, C_DIM);
			drawTextCentered(gFSmall, gAuth.signedIn() ? "Watch videos or press Y to rebuild For You."
			                                           : "Import subscriptions or history, or press Y to rebuild For You.",
			                 320, 246, C_DIM);
		}
		else if (personalHomeAvailable())
		{
			bool recent = gHomeTopic == recentHomeTabIndex();
			drawTextCentered(gFMed, recent ? "No recently watched videos yet" : "No videos in this topic yet", 320, 220, C_DIM);
			drawTextCentered(gFSmall, recent ? "Videos you play are listed here."
			                                 : "Press Y to rebuild your personal recommendations.", 320, 246, C_DIM);
		}
		else
		{
			bool recent = !gAuth.signedIn() && gHomeTopic == recentHomeTabIndex();
			drawTextCentered(gFMed, gHomeTopic == 0 && gAuth.signedIn() ? "No recommendations returned yet" :
			                  (recent ? "No recently watched videos yet" : "No results"), 320, 220, C_DIM);
			if (recent) drawTextCentered(gFSmall, "Videos you play are listed here.", 320, 246, C_DIM);
		}
	}
	else
	{
		syncListScrollForDraw(gHomeTop, gHomeSel, gHomeScroll, rowListMetrics((int)items.size(), HOME_VISIBLE, HOME_ROWS_Y_PX));
		int clipTop = PX(HOME_ROWS_Y_PX - 4);
		SDL_Rect listClip{0, clipTop, UI_W, DOCK_SPLIT_LOGICAL_Y - clipTop};
		SDL_RenderSetClipRect(gRen, &listClip);
		drawFeedCardList(items, ST_HOME, gHomeSel, gHomeScroll.offset,
		                  HOME_ROWS_Y_PX + (int)lround((double)pullOffset * gUiScale));
		SDL_RenderSetClipRect(gRen, nullptr);
	}
	// Pull-to-refresh row appears in the gap opened between the categories and the shifted cards.
	bool busyIndicator = homeRefreshBusy() && !bigLoading && !items.empty();
	if (pullOffset >= HOME_INDICATOR_MIN && (pulling || busyIndicator))
	{
		bool armed = pulling && gHomePullOffset >= HOME_PULL_TRIGGER;
		const char* label = pulling ? (armed ? "Release to refresh" : "Pull down to refresh") : "Refreshing...";
		drawSpinnerLabelRow(HOME_REFRESH_CY, label, pulling && !armed ? C_P_SECONDARY : C_ACCENT, homeNow);
	}
	if (gKidsMode)
	{
		std::string h2 = "Y: refresh";
		if (gPrefKidsSearch) h2 += "   X: search";
		h2 += "   L3: parent controls   SELECT: quit";
		drawHints({"D-pad: select   Left/Right: topics   A: open   START: play   L/R: dock", h2});
	}
	else
	{
		drawHints({
			"D-pad: select   Left/Right: tabs   A: open   START: play   X: search",
			"Y: refresh   L/R: dock   L3: settings   SELECT: quit"
		});
	}
}

// ---------- Search ----------
static void drawSearchFieldVisual(int fieldY, int fieldH, bool fieldFocus, bool clearFocus, bool hasClear,
                                  bool showCaret)
{
	if (fieldFocus)
		drawSettingsFocusHalo(searchui::kMarginX, fieldY, searchui::kContentW, fieldH, searchui::kFieldRadius);
	fillSpecRoundRect(searchui::kMarginX, fieldY, searchui::kContentW, fieldH, searchui::kFieldRadius,
	                  C_SEARCH_SURFACE);
	int cy = fieldY + fieldH / 2;
	drawSpecIconCentered(IC_SEARCH, SEARCH_FIELD_ICON_X + searchui::kFieldIconSize / 2, cy,
	                     searchui::kFieldIconSize, C_SEARCH_SECONDARY);
	const std::string& q = (gState == ST_SEARCH_INPUT) ? gSearchInput : gSearchQuery;
	int maxTextLogical = PX(SEARCH_QUERY_MAX_TEXT_W);
	std::string shown;
	if (!q.empty())
		shown = searchui::fitTailQuery(q, maxTextLogical,
		                               [&](const std::string& t) { return textWidth(gFSearchField, t); });
	if (!shown.empty())
		drawSpecTextLeftMid(gFSearchField, shown, searchui::kFieldQueryX, cy, C_SEARCH_TEXT);
	if (showCaret)
	{
		int tw = shown.empty() ? 0 : specTextWidthPx(gFSearchField, shown);
		int caretX = searchui::kFieldQueryX + tw + 4;
		int maxCaretX = searchui::kMarginX + searchui::kContentW - searchui::kFieldRightPad - searchui::kCaretW;
		if (caretX > maxCaretX) caretX = maxCaretX;
		fillSpecRoundRect(caretX, cy - searchui::kCaretH / 2, searchui::kCaretW, searchui::kCaretH, 1,
		                  C_SEARCH_ACCENT);
	}
	if (hasClear)
	{
		int boxX = SEARCH_CLEAR_BOX_X;
		int boxY = cy - searchui::kClearBox / 2;
		if (clearFocus)
		{
			drawSettingsFocusHalo(boxX, boxY, searchui::kClearBox, searchui::kClearBox, searchui::kClearRadius);
			fillSpecRoundRect(boxX, boxY, searchui::kClearBox, searchui::kClearBox, searchui::kClearRadius,
			                  C_SEARCH_SURFACE);
		}
		drawSpecIconCentered(IC_CLOSE, boxX + searchui::kClearBox / 2, cy, SEARCH_CLEAR_ICON_PX,
		                     C_SEARCH_SECONDARY);
	}
}

static void addSearchFieldHits(int fieldY, int fieldH, bool typing)
{
	specHit(searchui::kMarginX, fieldY, searchui::kContentW, fieldH, typing ? HA_SEARCH_FIELD : HA_SEARCH_EDIT);
	bool hasClear = typing ? !gSearchInput.empty() : !gSearchQuery.empty();
	if (hasClear)
	{
		int boxY = fieldY + fieldH / 2 - searchui::kClearBox / 2;
		specHit(SEARCH_CLEAR_BOX_X, boxY, searchui::kClearBox, searchui::kClearBox, HA_SEARCH_CLEAR);
	}
}

static void drawSearchNormalKey(const searchui::KeyGeom& g, bool focused, const std::string& label,
                                bool backspaceIcon, bool shiftIcon)
{
	if (focused) drawSettingsFocusHalo(g.x, g.y, g.w, g.h, searchui::kKeyRadius);
	fillSpecRoundRect(g.x, g.y, g.w, g.h, searchui::kKeyRadius, C_SEARCH_KEY);
	int cy = g.y + g.h / 2;
	if (backspaceIcon)
	{
		drawSpecIconCentered(IC_BACKSPACE, g.x + g.w / 2, cy, 34, C_SEARCH_TEXT);
	}
	else if (shiftIcon)
	{
		int iconSize = 28, gap = 8;
		int tw = specTextWidthPx(gFSearchKey, label);
		int total = iconSize + gap + tw;
		int startX = g.x + (g.w - total) / 2;
		drawSpecIconCentered(IC_TABLER_SHIFT, startX + iconSize / 2, cy, iconSize, C_SEARCH_TEXT);
		drawSpecTextLeftMid(gFSearchKey, label, startX + iconSize + gap, cy, C_SEARCH_TEXT);
	}
	else
	{
		std::string shown = fitHead(gFSearchKey, label, PX(std::max(8, g.w - 12)));
		drawSpecTextCenteredMid(gFSearchKey, shown, g.x + g.w / 2, cy, C_SEARCH_TEXT);
	}
}

static void drawSearchMainKey(const searchui::KeyGeom& g, bool focused, const std::string& label)
{
	if (focused)
	{
		drawSettingsFocusHalo(g.x, g.y, g.w, g.h, searchui::kKeyRadius);
		fillSpecRoundRect(g.x, g.y, g.w, g.h, searchui::kKeyRadius, C_SEARCH_BG);
	}
	searchui::KeyGeom fill = searchui::mainKeyFillGeom(focused);
	int radius = std::max(1, searchui::kKeyRadius - (focused ? searchui::kMainKeyFocusGapPx : 0));
	fillSpecRoundRect(fill.x, fill.y, fill.w, fill.h, radius, C_SEARCH_ACCENT);
	std::string shown = fitHead(gFSearchKeyMain, label, PX(std::max(8, g.w - 16)));
	drawSpecTextCenteredMid(gFSearchKeyMain, shown, g.x + g.w / 2, g.y + g.h / 2, C_SEARCH_DARK);
}

static void drawSearchKeyboard(const char* mainLabelOverride)
{
	bool keyFocus = gSearchTypingFocusVisible && searchui::typingKeyFocused(gSearchTypingFocus);
	for (int r = 0; r < searchui::kGridRows; r++)
	{
		for (int c = 0; c < searchui::kKeyCols; c++)
		{
			int idx = r * 10 + c;
			searchui::KeyGeom g = searchui::keyGeomFor(idx);
			if (!g.valid) continue;
			std::string label(1, searchui::keyChar(gKbdLayer, r, c));
			drawSearchNormalKey(g, keyFocus && gSelKey == idx, label, false, false);
			specHit(g.x, g.y, g.w, g.h, HA_KEY, idx);
		}
	}
	for (int fi = 0; fi < searchui::functionKeyCount(); fi++)
	{
		int idx = searchui::functionKeyIndex(fi);
		searchui::KeyGeom g = searchui::keyGeomFor(idx);
		if (!g.valid) continue;
		const KbdFKey& fk = kKbdFKeys[fi];
		bool focused = keyFocus && gSelKey == idx;
		if (fk.type == KEY_DONE)
			drawSearchMainKey(g, focused, mainLabelOverride ? std::string(mainLabelOverride)
			                                                 : std::string(searchui::mainKeyLabel(gSearchInput, gKidsMode)));
		else if (fk.type == KEY_DEL)
			drawSearchNormalKey(g, focused, "", true, false);
		else if (fk.type == KEY_SHIFT)
			drawSearchNormalKey(g, focused, "Shift", false, true);
		else if (fk.type == KEY_SYMS)
			drawSearchNormalKey(g, focused, gKbdLayer == 2 ? "abc" : "#+=", false, false);
		else
			drawSearchNormalKey(g, focused, fk.name, false, false);
		specHit(g.x, g.y, g.w, g.h, HA_KEY, idx);
	}
}

static void drawSearchInput()
{
	gHits.clear();
	bool hasClear = !gSearchInput.empty();
	bool fieldFocus = gSearchTypingFocusVisible && searchui::typingFieldFocused(gSearchTypingFocus);
	bool clearFocus = gSearchTypingFocusVisible && searchui::typingClearFocused(gSearchTypingFocus, hasClear);
	drawSearchFieldVisual(searchui::kFieldY, searchui::kFieldH, fieldFocus, clearFocus, hasClear, true);
	addSearchFieldHits(searchui::kFieldY, searchui::kFieldH, true);
	drawSearchKeyboard();
	if (!gNotice.empty())
		drawSpecTextCenteredMid(gFBadge, fitHead(gFBadge, gNotice, PX(searchui::kContentW)), 512, 755, C_RED);
	bool openVideo = searchui::inputOpensVideo(gSearchInput, gKidsMode);
	std::string hint1 = "D-pad: move   A: type/select   B: back   Y: delete   X: Shift   START: ";
	hint1 += openVideo ? "open" : "search";
	if (gKidsMode)
		drawHints({hint1, "L3: parent controls   Touch: keys, Search   SELECT: quit"});
	else
		drawHints({hint1, "L3: settings   Touch: keys, clear, Search   SELECT: quit"});
}

static void drawSearchResults()
{
	gHits.clear();
	bool hasClear = !gSearchQuery.empty();
	bool fieldFocus = gSearchResultsFocusVisible && searchui::resultsFieldFocused(gSearchResultsFocus);
	bool clearFocus = gSearchResultsFocusVisible && searchui::resultsClearFocused(gSearchResultsFocus, hasClear);
	drawSearchFieldVisual(searchui::kFieldY, searchui::kResultsFieldH, fieldFocus, clearFocus, hasClear, false);
	addSearchFieldHits(searchui::kFieldY, searchui::kResultsFieldH, false);
	int count = (int)gSearchPage.items.size();
	searchui::ResultsStatus status = searchui::resultsStatus(gSearchLoading, !gSearchError.empty(), count > 0);
	if (status == searchui::ResultsStatus::Results)
	{
		listscroll::Metrics m = rowListMetrics(count, searchui::kVisibleRows, searchui::kRowY);
		syncListScrollForDraw(gSearchTop, gSearchSel, gSearchScroll, m);
		int clipTop = PX(searchui::kRowY - 4);
		SDL_Rect listClip{0, clipTop, UI_W, DOCK_SPLIT_LOGICAL_Y - clipTop};
		SDL_RenderSetClipRect(gRen, &listClip);
		specHit(searchui::kRowX, searchui::kRowY, searchui::kRowW, searchui::kDockY - searchui::kRowY,
		        HA_LIST_DRAG, 0);
		bool rowFocus = gSearchResultsFocusVisible && gSearchResultsFocus == searchui::ResultsFocus::Row;
		int first = listscroll::firstDrawRow(gSearchScroll.offset, searchui::kRowPitch);
		for (int idx = first; idx < count; idx++)
		{
			int ry = listscroll::rowTop(idx, gSearchScroll.offset, m);
			if (ry >= searchui::kDockY) break;
			int visTop = listscroll::visibleTop(ry, m);
			int visH = listscroll::visibleHeight(ry, m);
			if (visH <= 0) continue;
			drawVideoRowContent(gSearchPage.items[(size_t)idx], ry, rowFocus && idx == gSearchSel);
			specHit(searchui::kRowX, visTop, searchui::kRowW, visH, HA_CARD, idx);
		}
		SDL_RenderSetClipRect(gRen, nullptr);
	}
	else if (status == searchui::ResultsStatus::Loading)
	{
		drawSpecTextCenteredMid(gFSearchStatusTitle,
		                        gKidsMode ? "Searching trusted kids channels..." : "Searching...", 512, 360,
		                        C_SEARCH_TEXT);
		if (!gSearchQuery.empty())
		{
			std::string q = fitTail(gFSearchStatusBody, gSearchQuery, PX(820));
			drawSpecTextCenteredMid(gFSearchStatusBody, q, 512, 408, C_SEARCH_SECONDARY);
		}
	}
	else if (status == searchui::ResultsStatus::Error)
	{
		drawSpecTextCenteredMid(gFSearchStatusTitle, "Could not load results", 512, 360, C_SEARCH_TEXT);
		std::string err = fitHead(gFSearchStatusBody, gSearchError, PX(820));
		drawSpecTextCenteredMid(gFSearchStatusBody, err, 512, 408, C_SEARCH_SECONDARY);
	}
	else
	{
		std::string title = gKidsMode ? "No Kids results" : "No results";
		std::string sub = gKidsMode ? "Only trusted kids channels are shown. Try another search."
		                            : "Try a different search.";
		if (!gSearchBlockedTopic.empty())
		{
			title = "Blocked topic";
			sub = "\"" + gSearchBlockedTopic + "\" is hidden. Remove it in Settings > Blocked topics.";
		}
		else if (gSearchQuery.empty())
		{
			title = "Search YouTube";
			sub = "Tap the field above to start typing.";
		}
		drawSpecTextCenteredMid(gFSearchStatusTitle, title, 512, 360, C_SEARCH_TEXT);
		drawSpecTextCenteredMid(gFSearchStatusBody, fitHead(gFSearchStatusBody, sub, PX(820)), 512, 408,
		                        C_SEARCH_SECONDARY);
	}
	if (gKidsMode)
		drawHints({
			"D-pad: select   A: open   START: play   B: back   X: edit   Y: refresh",
			"L3: parent controls   Touch: field, clear, rows, dock   SELECT: quit"
		});
	else
		drawHints({
			"D-pad: select   A: open   START: play   B: back   X: edit   Y: refresh",
			"L3: settings   Touch: field, clear, rows, dock   SELECT: quit"
		});
}

// ---------- Video details ----------
static std::string fmtGroupedCount(long long n)
{
	if (n < 0) n = 0;
	char raw[32];
	snprintf(raw, sizeof raw, "%lld", n);
	std::string sraw = raw, out;
	int cnt = 0;
	for (int i = (int)sraw.size() - 1; i >= 0; i--)
	{
		out.push_back(sraw[(size_t)i]);
		if (++cnt == 3 && i > 0)
		{
			out.push_back(',');
			cnt = 0;
		}
	}
	std::reverse(out.begin(), out.end());
	return out;
}

static std::string channelInitial(const std::string& name)
{
	for (size_t i = 0; i < name.size();)
	{
		unsigned char c = (unsigned char)name[i];
		if (c == ' ' || c == '\t')
		{
			i++;
			continue;
		}
		size_t len = 1;
		if (c >= 0xF0) len = 4; else if (c >= 0xE0) len = 3; else if (c >= 0xC0) len = 2;
		if (i + len > name.size()) len = 1;
		std::string ch = name.substr(i, len);
		if (len == 1 && ch[0] >= 'a' && ch[0] <= 'z') ch[0] = (char)(ch[0] - 'a' + 'A');
		return ch;
	}
	return "?";
}

static const std::vector<std::string>& detailsTitleLinesCached(const std::string& vid, const std::string& rawTitle)
{
	std::string key = vid + "\n" + rawTitle;
	if (key == gDetailsTitleCacheKey) return gDetailsTitleCacheLines;
	gDetailsTitleCacheKey = key;
	gDetailsTitleCacheLines.clear();
	std::string title = filterSupportedGlyphs(gFDetailsTitle, displayText(rawTitle));
	if (title.empty()) title = "Untitled";
	int maxW = PX(736);
	if (textWidth(gFDetailsTitle, title) <= maxW)
	{
		gDetailsTitleCacheLines.push_back(title);
		return gDetailsTitleCacheLines;
	}
	auto lines = wrapText(gFDetailsTitle, title, maxW);
	if (lines.empty()) lines.push_back(title);
	if (lines.size() <= 2)
	{
		gDetailsTitleCacheLines = lines;
		return gDetailsTitleCacheLines;
	}
	std::string rest = lines[1];
	for (size_t i = 2; i < lines.size(); i++) rest += " " + lines[i];
	gDetailsTitleCacheLines.push_back(lines[0]);
	gDetailsTitleCacheLines.push_back(fitHead(gFDetailsTitle, rest, maxW));
	return gDetailsTitleCacheLines;
}

static void drawDetailsActionButton(int x, int w, const std::string& label, const char* badge, BtIcon icon, bool play,
                                   bool active)
{
	if (play)
	{
		fillSpecRoundRect(x, 248, w, 104, 20, C_P_YELLOW);
		int iconSize = 40, gap = 20;
		int tw = specTextWidthPx(gFDetailsModalTitle, label);
		int total = iconSize + gap + tw;
		int sx = x + (w - total) / 2;
		drawSpecIconCentered(icon, sx + iconSize / 2, 300, iconSize, C_P_DARK);
		drawSpecTextLeftMid(gFDetailsModalTitle, label, sx + iconSize + gap, 300, C_P_DARK);
	}
	else
	{
		fillSpecRoundRect(x, 248, w, 104, 20, C_P_PANEL);
		if (active) fillSpecRoundBorder(x, 248, w, 104, 20, C_P_TEXT, C_P_PANEL, 2);
		SDL_Color col = active ? C_P_YELLOW : C_P_TEXT;
		int cx = x + w / 2;
		drawSpecIconCentered(icon, cx, 288, 36, col);
		drawSpecTextCenteredMid(gFPlayerBodyBold, label, cx, 326, col);
	}
	drawBadgeAt(x + w - 30, 248 + 28, badge);
}

static void drawDetailsChannelRow(bool kidsMode)
{
	fillSpecRoundBorder(32, 136, 960, 96, 20, C_D_BORDER, C_P_PANEL, 1);
	std::string ch = gDetails.channel.empty() ? gDetailItem.channel : gDetails.channel;
	if (ch.empty()) ch = "Unknown channel";
	std::string subs = gDetails.subscribers.empty() ? gDetailItem.subscribers : gDetails.subscribers;
	std::string cid = !gDetails.channelId.empty() ? gDetails.channelId : gDetailItem.channelId;
	std::string avUrl = !gDetails.channelAvatarUrl.empty() ? gDetails.channelAvatarUrl : gDetailItem.avatarUrl;
	if (!cid.empty()) gThumbs.ensureAvatar(cid, avUrl);
	SDL_Texture* tex = cid.empty() ? nullptr : gThumbs.avatarTexture(cid, gRen);
	SDL_Rect ar = specRect(52, 152, 64, 64);
	if (tex) drawRoundedTexture(tex, ar.x, ar.y, ar.w, ar.h, std::max(1, PX(32)), C_P_PANEL);
	else
	{
		fillSpecCircle(84, 184, 32, C_D_ROW);
		drawSpecTextCenteredMid(gFDetailsChannel, channelInitial(ch), 84, 184, C_P_TEXT);
	}
	bool canOpen = detailsui::channelLinkEnabled(kidsMode);
	int nameMaxPx = canOpen ? 650 : 820;
	if (subs.empty())
		drawSpecText(gFDetailsChannel, fitHead(gFDetailsChannel, ch, PX(nameMaxPx)), 132, 193, C_P_TEXT);
	else
	{
		drawSpecText(gFDetailsChannel, fitHead(gFDetailsChannel, ch, PX(nameMaxPx)), 132, 178, C_P_TEXT);
		drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, subs, PX(nameMaxPx)), 132, 210, C_P_SECONDARY);
	}
	if (canOpen)
	{
		int chevCx = 960;
		int badgeRight = chevCx - 24;
		int bw = badgeWidthPx("X");
		int badgeCx = badgeRight - bw / 2;
		int labelRight = badgeRight - bw - 16;
		drawSpecTextRightMid(gFPlayerLabel, "Channel", labelRight, 184, C_P_SECONDARY);
		drawBadgeAt(badgeCx, 184, "X");
		drawSpecIconCentered(IC_CHEVRON, chevCx, 184, 26, C_P_SECONDARY);
		specHit(32, 136, 960, 96, HA_DETAILS_CHANNEL);
	}
}

static void drawDetailsDescriptionCard(long long nowMs)
{
	(void)nowMs;
	std::string raw = gDetails.description;
	std::string desc = filterSupportedGlyphs(gFPlayerBody, displayText(raw));
	if (gDetailsDescKey != raw)
	{
		gDetailsDescKey = raw;
		gDetailsDescLines.clear();
		if (!desc.empty())
		{
			auto wrapped = wrapText(gFPlayerBody, desc, PX(904));
			for (const auto& ln : wrapped)
			{
				size_t a = ln.find_first_not_of(" \t\r");
				if (a == std::string::npos) continue;
				size_t b = ln.find_last_not_of(" \t\r");
				gDetailsDescLines.push_back(ln.substr(a, b - a + 1));
			}
		}
	}
	int total = (int)gDetailsDescLines.size();
	int collapsedMax = detailsui::descriptionVisibleLines(false);
	if (gDetailsExpanded && total <= collapsedMax) gDetailsExpanded = false;
	int cardY = gDetailsExpanded ? 136 : 368;
	int cardH = gDetailsExpanded ? 528 : 296;
	fillSpecRoundRect(32, cardY, 960, cardH, 20, C_D_DESC);

	RydInfo ryd = gExtras.ryd(gDetailItem.videoId);
	std::vector<std::string> fields;
	if (!gDetails.views.empty()) fields.push_back(gDetails.views);
	if (!gDetails.published.empty()) fields.push_back(gDetails.published);
	if (ryd.ok)
	{
		fields.push_back(fmtGroupedCount(ryd.likes) + " likes");
		fields.push_back(fmtGroupedCount(ryd.dislikes) + " dislikes");
	}
	std::string header = detailsui::joinFields(fields);
	if (!header.empty())
		drawSpecText(gFDetailsMeta, fitHead(gFDetailsMeta, header, PX(720)), 60, cardY + 42, C_P_SECONDARY);
	SDL_Rect div = specRect(60, cardY + 66, 904, 1);
	fillRect(div.x, div.y, div.w, std::max(1, div.h), C_D_BORDER);

	drawSpecTextRightMid(gFPlayerLabel, "Refresh", 926, cardY + 33, C_P_SECONDARY);
	drawBadgeAt(950, cardY + 33, "Y");

	specHit(32, cardY + 66, 960, cardH - 66, HA_INFO_DRAG, 0);
	specHit(800, cardY, 192, 66, HA_DETAILS_REFRESH);

	if (desc.empty())
	{
		int cy = cardY + 66 + (cardH - 66) / 2;
		if (gDetailsLoading && !gDetailsLoaded)
			drawSpecTextCenteredMid(gFPlayerBody, "Loading details...", 512, cy, C_P_SECONDARY);
		else if (!gDetailsError.empty())
		{
			drawSpecTextCenteredMid(gFPlayerBody, "Could not load description", 512, cy - 18, C_RED);
			drawSpecTextCenteredMid(gFPlayerLabel, fitHead(gFPlayerLabel, gDetailsError, PX(760)), 512, cy + 20, C_P_SECONDARY);
		}
		else drawSpecTextCenteredMid(gFPlayerBody, "No description", 512, cy, C_P_SECONDARY);
		gDetailsMaxScroll = 0;
		gDetailsScroll = 0;
		return;
	}

	int visible = detailsui::descriptionVisibleLines(gDetailsExpanded);
	gDetailsMaxScroll = std::max(0, total - visible);
	gDetailsScroll = detailsui::clampScroll(gDetailsScroll, total, visible);
	SDL_Rect clip = specRect(32, cardY + 68, 960, cardH - 68 - 52);
	SDL_RenderSetClipRect(gRen, &clip);
	int baseY = cardY + 100;
	int step = 38;
	for (int i = 0; i < visible && gDetailsScroll + i < total; i++)
		drawSpecText(gFPlayerBody, gDetailsDescLines[gDetailsScroll + i], 60, baseY + i * step, C_P_TEXT);
	SDL_RenderSetClipRect(gRen, nullptr);
	if (total > collapsedMax)
	{
		const char* lbl = gDetailsExpanded ? "Show less" : "Show more";
		drawSpecTextRight(gFPlayerLabelBold, lbl, 964, cardY + cardH - 28, C_P_TEXT);
	}
}

static int detailsNavActive()
{
	AppState s = gDetailsReturnState;
	if (s == ST_SUBS || s == ST_CHANNELS) return 2;
	if (s == ST_YOU || s == ST_HISTORY || s == ST_LIBRARY || s == ST_PLAYLIST || s == ST_DOWNLOADS || s == ST_IMPORT)
		return 3;
	return 0;
}

static void drawDetailsMessagePill(long long nowMs)
{
	if (gDetailsMsg.empty() || nowMs >= gDetailsMsgUntil) return;
	fillSpecRoundRect(262, 548, 500, 64, 32, C_D_PILL);
	drawSpecTextCenteredMid(gFPlayerBody, fitHead(gFPlayerBody, gDetailsMsg, PX(460)), 512, 580, C_P_TEXT);
	specHit(262, 548, 500, 64, 0);
}

static void drawActionToast()
{
	if (gActionToast.empty() || btNowMs() >= gActionToastUntil) return;
	fillSpecRoundRect(262, 594, 500, 64, 32, C_D_PILL);
	drawSpecTextCenteredMid(gFPlayerBody, fitHead(gFPlayerBody, gActionToast, PX(460)), 512, 626, C_P_TEXT);
	specHit(262, 594, 500, 64, 0);
}

static void drawDetails()
{
	gHits.clear();
	long long now = btNowMs();
	bool signedIn = gAuth.signedIn();
	bool kids = gKidsMode;
	std::string vid = gDetailItem.videoId;

	fillSpecRoundRect(32, 24, 88, 88, 20, C_P_PANEL);
	drawSpecIconCentered(IC_BACK, 76, 68, 36, C_P_TEXT);
	drawBadgeAt(109, 101, "B");
	specHit(32, 24, 88, 88, HA_DETAILS_BACK);
	fillSpecRoundRect(904, 24, 88, 88, 20, C_P_PANEL);
	drawSpecIconCentered(IC_SEARCH, 948, 66, 36, C_P_TEXT);
	specHit(904, 24, 88, 88, HA_HOME_SEARCH);

	std::string origTitle = gDetails.title.empty() ? gDetailItem.title : gDetails.title;
	if (origTitle.empty()) origTitle = vid;
	std::string title = displayTitleFor(vid, origTitle);
	if (title.empty()) title = "Untitled";
	const auto& tl = detailsTitleLinesCached(vid, title);
	if (tl.size() <= 1)
		drawSpecText(gFDetailsTitle, tl.empty() ? title : tl[0], 144, 80, C_P_TEXT);
	else
	{
		drawSpecText(gFDetailsTitle, tl[0], 144, 62, C_P_TEXT);
		drawSpecText(gFDetailsTitle, tl[1], 144, 104, C_P_TEXT);
	}

	DownloadEntry dlCur = gDl.statusFor(vid);
	bool downloaded = dlCur.videoId == vid && dlCur.state == DownloadState::Done;
	const char* dlLabel = downloaded ? "Downloaded" : "Download";
	if (!gDetailsExpanded)
	{
		drawDetailsChannelRow(kids);
		if (kids)
		{
			drawDetailsActionButton(32, 960, "Play", "A", IC_PLAY, true, false);
			specHit(32, 248, 960, 104, HA_DETAILS_PLAY);
		}
		else if (signedIn)
		{
			drawDetailsActionButton(32, 752, "Play", "A", IC_PLAY, true, false);
			specHit(32, 248, 752, 104, HA_DETAILS_PLAY);
			drawDetailsActionButton(796, 196, dlLabel, "R", IC_DOWNLOAD, false, downloaded);
			specHit(796, 248, 196, 104, HA_DETAILS_DOWNLOAD);
		}
		else
		{
			drawDetailsActionButton(32, 336, "Play", "A", IC_PLAY, true, false);
			specHit(32, 248, 336, 104, HA_DETAILS_PLAY);
			bool liked = isLikedId(vid), saved = isSavedId(vid);
			drawDetailsActionButton(380, 196, liked ? "Liked" : "Like", "L2", IC_LIKE, false, liked);
			specHit(380, 248, 196, 104, HA_DETAILS_LIKE);
			drawDetailsActionButton(588, 196, saved ? "Saved" : "Save", "R2", IC_BOOKMARK, false, saved);
			specHit(588, 248, 196, 104, HA_DETAILS_SAVE);
			drawDetailsActionButton(796, 196, dlLabel, "R", IC_DOWNLOAD, false, downloaded);
			specHit(796, 248, 196, 104, HA_DETAILS_DOWNLOAD);
		}
	}
	drawDetailsDescriptionCard(now);
	drawDock(detailsNavActive());
	drawDetailsMessagePill(now);
	if (gDlDialogOpen) drawDownloadDialog();
}

// ---------- Channel ----------
static bool channelIdLooksValid(const std::string& id)
{
	if (id.size() != 24 || id.compare(0, 2, "UC") != 0) return false;
	for (size_t i = 2; i < id.size(); i++)
	{
		unsigned char c = (unsigned char)id[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
			return false;
	}
	return true;
}

static std::string currentChannelId()
{
	return !gChannelShownId.empty() ? gChannelShownId : gChannel.channelId;
}

static bool currentChannelSubscribed()
{
	std::string cid = currentChannelId();
	if (!channelIdLooksValid(cid)) return false;
	return gAuth.signedIn() ? gProfile.isAccountSubscribed(cid) : gProfile.isSubscribed(cid);
}

static void toggleChannelSubscription()
{
	if (gKidsMode || gState != ST_CHANNEL) return;
	std::string cid = currentChannelId();
	if (!channelIdLooksValid(cid)) return;
	std::string title = !gChannel.title.empty() ? gChannel.title : cid;
	if (gAuth.signedIn())
	{
		if (gProfile.accountSubscriptionBusy()) return;
		bool subbed = gProfile.isAccountSubscribed(cid);
		gProfile.setAccountSubscription(cid, title, !subbed);
		btLog("ui: account subscription %s requested %s", subbed ? "unsubscribe" : "subscribe", cid.c_str());
	}
	else
	{
		bool subbed = gProfile.toggleSubscription(cid, title);
		btLog("ui: local subscription %s %s", subbed ? "on" : "off", cid.c_str());
		showActionToast((subbed ? "Subscribed to " : "Unsubscribed from ") + title);
	}
	gBottomDirty = true;
}

static bool channelHeaderButtonsVisible()
{
	return !gKidsMode && channelIdLooksValid(currentChannelId());
}

static void openChannelMenu(bool showFocus)
{
	gChannelMenuOpen = true;
	gChannelFocus = CH_FOCUS_MENU;
	if (showFocus) setBrowseFocusVisible(true);
	gBottomDirty = true;
}

static void closeChannelMenuToMore(bool showFocus)
{
	gChannelMenuOpen = false;
	gChannelFocus = CH_FOCUS_MORE;
	if (showFocus) setBrowseFocusVisible(true);
	gBottomDirty = true;
}

static void focusChannelFirstVideo()
{
	gChannelFocus = CH_FOCUS_VIDEO;
	if (!gChannel.items.empty())
	{
		gChannelSel = 0;
		gChannelTop = 0;
		gChannelScroll.offset = 0;
		gChannelScroll.free = false;
	}
	setBrowseFocusVisible(true);
	gBottomDirty = true;
}

static void toggleCurrentChannelBlocked()
{
	std::string cid = currentChannelId();
	if (!channelIdLooksValid(cid)) return;
	std::string title = !gChannel.title.empty() ? gChannel.title : cid;
	bool block = !channelIsBlocked(cid);
	gProfile.setChannelBlocked(cid, title, block);
	syncBlockedChannels();
	filterVisibleListsForBlocked();
	gChannelMenuOpen = false;
	gChannelFocus = CH_FOCUS_SUBSCRIBE;
	showActionToast((block ? "Blocked " : "Unblocked ") + title);
	btLog("ui: channel %s %s", block ? "blocked" : "unblocked", cid.c_str());
	gBottomDirty = true;
}

static void drawChannelButtonFocusRect(int x, int y, int w, int h, int r)
{
	fillSpecRoundRect(x - 9, y - 9, w + 18, h + 18, r + 9, C_CH_FOCUS);
	fillSpecRoundRect(x - 4, y - 4, w + 8, h + 8, r + 4, C_BG);
}

static void drawChannelButtonFocusCircle(int cx, int cy, int r)
{
	fillSpecCircle(cx, cy, r + 9, C_CH_FOCUS);
	fillSpecCircle(cx, cy, r + 4, C_BG);
}

static void drawChannelSubscribeButton(bool focused)
{
	const int x = 660, y = 20, w = 244, h = 68, radius = h / 2;
	bool pending = gAuth.signedIn() && gProfile.accountSubscriptionBusy();
	bool subbed = currentChannelSubscribed();
	if (focused) drawChannelButtonFocusRect(x, y, w, h, radius);
	if (pending)
	{
		fillSpecRoundRect(x, y, w, h, radius, C_CH_SURFACE);
		const char* label = subbed ? "Unsubscribing..." : "Subscribing...";
		drawSpecTextCenteredMid(gFDetailsChannel, fitHead(gFDetailsChannel, label, PX(w - 32)),
		                        x + w / 2, y + h / 2 + 1, C_CH_MENU_SUB);
	}
	else
	{
		fillSpecRoundRect(x, y, w, h, radius, subbed ? C_CH_SURFACE : C_P_YELLOW);
		const char* label = subbed ? "Subscribed" : "Subscribe";
		const SDL_Color fg = subbed ? C_CH_TEXT : C_CH_DARK;
		const int icon = 28, gap = 10;
		int tw = specTextWidthPx(gFDetailsChannel, label);
		int gx = x + (w - (icon + gap + tw)) / 2;
		int cy = y + h / 2;
		drawSpecIconCentered(subbed ? IC_CHECK : IC_PLUS, gx + icon / 2, cy, icon,
		                     subbed ? C_P_YELLOW : C_CH_DARK);
		drawSpecTextLeftMid(gFDetailsChannel, label, gx + icon + gap, cy + 1, fg);
	}
	specHit(x, y, w, h, HA_CHANNEL_SUB, 0);
}

static void drawChannelMoreButton(bool open, bool focused)
{
	const int x = 924, y = 20, size = 68, r = size / 2, cx = x + r, cy = y + r;
	if (focused) drawChannelButtonFocusCircle(cx, cy, r);
	fillSpecCircle(cx, cy, r, open ? C_CH_TEXT : C_CH_SURFACE);
	SDL_Color dotCol = open ? C_BG : C_CH_TEXT;
	for (int d = -1; d <= 1; d++) fillSpecCircle(cx + d * 14, cy, 4, dotCol);
	specHit(x, y, size, size, HA_CHANNEL_MORE, 0);
}

static void drawChannelUnblockButton(bool focused)
{
	const int x = 748, y = 20, w = 244, h = 68, radius = h / 2;
	if (focused) drawChannelButtonFocusRect(x, y, w, h, radius);
	fillSpecRoundBorder(x, y, w, h, radius, C_CH_MENU_BORDER, C_BG, 1);
	const char* label = "Unblock";
	const int icon = 24, gap = 10;
	int tw = specTextWidthPx(gFPlayerLabelBold, label);
	int gx = x + (w - (icon + gap + tw)) / 2;
	int cy = y + h / 2;
	drawSpecIconCentered(IC_BAN, gx + icon / 2, cy, icon, C_CH_TEXT);
	drawSpecTextLeftMid(gFPlayerLabelBold, label, gx + icon + gap, cy + 1, C_CH_TEXT);
	specHit(x, y, w, h, HA_CHANNEL_UNBLOCK, 0);
}

static void drawChannelBlockedState()
{
	specHit(0, CHANNEL_ROWS_Y_PX, 1024, searchui::kDockY - CHANNEL_ROWS_Y_PX, 0, 0);
	drawSpecIconCentered(IC_BAN, 512, 360, 36, C_P_SECONDARY);
	drawSpecTextCentered(gFDetailsChannel, "You blocked this channel", 512, 424, C_CH_TEXT);
	drawSpecTextCentered(gFPlayerLabel, "Unblock to see videos again.", 512, 460, C_P_SECONDARY);
}

static void drawChannelMenuOverlay()
{
	if (!gChannelMenuOpen) return;
	SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
	fillRect(0, 0, UI_W, UI_H, SDL_Color{0, 0, 0, 153});
	SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_NONE);

	gHits.clear();
	addHit(0, 0, UI_W, UI_H, HA_CHANNEL_MENU_CLOSE, 0);
	drawChannelMoreButton(true, false);

	const int mx = 562, my = 98, mw = 430, pad = 6, itemH = 84;
	const int mh = itemH + 2 * pad;
	const int ix = mx + pad, iy = my + pad, iw = mw - 2 * pad;
	fillSpecRoundBorder(mx, my, mw, mh, 14, C_CH_MENU_BORDER, C_CH_MENU_BG, 1);
	bool focused = gBrowseFocusVisible;
	if (focused) fillSpecRoundBorder(ix, iy, iw, itemH, 8, C_CH_FOCUS, C_CH_MENU_FOCUS, 2);
	bool blocked = channelIsBlocked(currentChannelId());
	SDL_Color accent = blocked ? C_P_YELLOW : C_CH_MENU_DANGER;
	drawSpecIconCentered(blocked ? IC_CHECK : IC_BAN, ix + 42, iy + itemH / 2, 34, accent);
	const char* title = blocked ? "Unblock channel" : "Block channel";
	const char* subtitle = blocked ? "Show videos from this channel" : "Hide videos from this channel";
	int textX = ix + 78;
	drawSpecTextLeftMid(gFDetailsChannel, fitHead(gFDetailsChannel, title, PX(iw - 100)),
	                    textX, iy + 29, accent);
	drawSpecTextLeftMid(gFPlayerLabel, fitHead(gFPlayerLabel, subtitle, PX(iw - 100)),
	                    textX, iy + 60, C_CH_MENU_SUB);
	specHit(ix, iy, iw, itemH, HA_CHANNEL_BLOCK_TOGGLE, 0);
}

static void drawChannel()
{
	gHits.clear();
	std::string cid = currentChannelId();
	bool validId = channelIdLooksValid(cid);
	std::string title = gChannel.title.empty() ? (gChannel.channelId.empty() ? cid : gChannel.channelId) : gChannel.title;
	drawSpecText(gFDetailsTitle, fitHead(gFDetailsTitle, title, PX(600)), 32, 54, C_P_TEXT);
	std::string handle = gChannel.handle;
	if (handle.empty() && validId) handle = "@" + cid;
	if (!handle.empty())
		drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, handle, PX(600)), 32, 90, C_P_SECONDARY);
	std::string meta = searchui::joinMetadata({gChannel.subscribers, gChannel.videoCount});
	if (!meta.empty())
		drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, meta, PX(960)), 32, 122, C_P_SECONDARY);

	bool blocked = validId && !gKidsMode && channelIsBlocked(cid);
	if (validId && !gKidsMode)
	{
		if (blocked) drawChannelUnblockButton(gBrowseFocusVisible && gChannelFocus == CH_FOCUS_SUBSCRIBE && !gChannelMenuOpen);
		else
		{
			drawChannelSubscribeButton(gBrowseFocusVisible && gChannelFocus == CH_FOCUS_SUBSCRIBE && !gChannelMenuOpen);
			drawChannelMoreButton(gChannelMenuOpen, gBrowseFocusVisible && gChannelFocus == CH_FOCUS_MORE && !gChannelMenuOpen);
		}
	}

	if (blocked) drawChannelBlockedState();
	else if (gChannelLoading && !gChannelLoaded)
	{
		specHit(searchui::kRowX, CHANNEL_ROWS_Y_PX, searchui::kRowW, searchui::kDockY - CHANNEL_ROWS_Y_PX,
		        HA_LIST_DRAG, 0);
		drawTextCentered(gFBig, "Loading channel...", 320, 230, C_ACCENT);
	}
	else if (gChannel.items.empty())
	{
		specHit(searchui::kRowX, CHANNEL_ROWS_Y_PX, searchui::kRowW, searchui::kDockY - CHANNEL_ROWS_Y_PX,
		        HA_LIST_DRAG, 0);
		drawTextCentered(gFMed, "No videos found", 320, 240, C_DIM);
		if (!gChannelError.empty()) drawTextCentered(gFSmall, fitHead(gFSmall, gChannelError, 580), 320, 268, C_RED);
	}
	else
	{
		syncListScrollForDraw(gChannelTop, gChannelSel, gChannelScroll,
		                      rowListMetrics((int)gChannel.items.size(), CHANNEL_VISIBLE, CHANNEL_ROWS_Y_PX));
		int rowSel = gChannelFocus == CH_FOCUS_VIDEO ? gChannelSel : -1;
		drawSimpleRowList(gChannel.items, rowSel, gChannelScroll.offset, CHANNEL_ROWS_Y_PX);
	}
	if (gChannelMenuOpen)
	{
		drawHints({"A/START: block or unblock   B: close menu",
		           "Touch: option or tap outside   SELECT: quit"});
	}
	else if (blocked)
	{
		drawHints({"A: unblock   B: back   X: search   L: Library   L3: settings",
		           "Touch: Unblock, dock   SELECT: quit"});
	}
	else
	{
		bool channelMore = channelHasMore() || gChannelAppending;
		drawHints({
			hintWithMore("D-pad: select   A: open   START: play   B: back   X: search   Y: refresh", channelMore),
			"L2: subscribe   R2: options   L: Library   L3: settings   Touch: buttons   SELECT: quit"
		});
	}
}

// ---------- You: History, Library, Settings ----------
static void drawListMessage(const char* msg, const char* sub, SDL_Color color, bool refreshBtn, int listY, int visible)
{
	addHit(CARD_X, listY, CARD_W, visible * CARD_PITCH, HA_LIST_DRAG, 0);
	drawTextCentered(gFMed, msg, 320, 214, color);
	if (sub && *sub) drawTextCentered(gFSmall, fitHead(gFSmall, sub, 580), 320, 242, C_DIM);
	if (refreshBtn) drawButton(210, 278, 220, 44, "Refresh (Y)", C_ACCENT_BG, C_ACCENT, C_P_TEXT, gFMed, HA_LIB_REFRESH);
}

static void drawBrowseHeader(const std::string& title, const std::string& subtitle)
{
	drawSettingsBackButton(false, HA_NAV_BACK);
	drawSpecText(gFDetailsTitle, title, 144, 78, C_P_TEXT);
	drawSpecText(gFPlayerLabel, fitHead(gFPlayerLabel, subtitle, PX(680)), 144, 108, C_P_SECONDARY);
}

static void drawEmptyStateCard(int topY, BtIcon icon, const std::string& title, const std::string& sub)
{
	drawSettingsCardSpec(32, topY, 960, 242, 24, C_P_PANEL, false);
	fillSpecCircle(512, topY + 78, 42, C_D_ROW);
	drawSpecIconCentered(icon, 512, topY + 78, 40, C_P_SECONDARY);
	drawSpecTextCentered(gFDetailsModalTitle, title, 512, topY + 162, C_P_TEXT);
	drawSpecTextCentered(gFPlayerLabel, fitHead(gFPlayerLabel, sub, PX(860)), 512, topY + 202, C_P_SECONDARY);
}

static void drawSubs()
{
	gHits.clear();
	drawTopBar("Subscriptions", false, false, true);
	const auto& vec = gSubs.page.items;
	int subsPullOffset = (int)lround(gSubsPullVisual);
	if (subsPullOffset < 0) subsPullOffset = 0;
	bool subsPulling = gSubsPullDragging && gSubsPullOffset > 0;
	int subsRefreshOffset = (int)lround(gSubsRefreshVisual);
	if (subsRefreshOffset < 0) subsRefreshOffset = 0;
	bool subsRefreshPulling = gSubsRefreshDragging && gSubsRefreshOffset > 0;
	auto drawSubsRefreshIndicator = [&]() {
		if (subsRefreshOffset < SUBS_REFRESH_INDICATOR_MIN) return;
		if (!(subsRefreshPulling || subsRefreshBusy())) return;
		bool armed = subsRefreshPulling && gSubsRefreshOffset >= SUBS_REFRESH_TRIGGER;
		const char* label = subsRefreshPulling ? (armed ? "Release to refresh" : "Pull down to refresh") : "Refreshing...";
		drawSpinnerLabelRow(SUBS_REFRESH_CY, label, subsRefreshPulling && !armed ? C_P_SECONDARY : C_ACCENT, btNowMs());
	};
	if (!gAuth.signedIn())
	{
		if (gProfile.subsCount() == 0)
		{
			drawListMessage("No subscriptions yet", "Import your YouTube subscriptions from Google Takeout.", C_DIM, false,
			                SUBS_FEED_Y, SUBS_VISIBLE);
			drawButton(190, 278, 260, 44, "Import YouTube data", C_ACCENT, C_DARK, C_ACCENT, gFMed, HA_IMPORT_OPEN);
			drawHints({"B: back   X: channels   L3: settings",
			           "Touch: View Channels, Import, dock   SELECT: quit"});
			return;
		}
		if (gSubs.loading && vec.empty())
		{
			drawListMessage("Building subscription feed...", "New videos from channels you're subscribed to", C_ACCENT, false,
			                SUBS_FEED_Y, SUBS_VISIBLE);
			drawHints({"B: back   X: channels   L3: settings", "Touch: View Channels, dock   SELECT: quit"});
			return;
		}
		if (!gSubs.error.empty() && vec.empty())
		{
			drawListMessage("Could not load subscription videos", fitHead(gFSmall, gSubs.error, 580).c_str(), C_RED, true,
			                SUBS_FEED_Y, SUBS_VISIBLE);
			drawHints({"B: back   X: channels   Y: retry   L3: settings",
			           "Touch: Refresh, View Channels, dock   SELECT: quit"});
			return;
		}
		if (vec.empty())
		{
			drawListMessage("No new videos", "No new uploads from your subscribed channels right now.", C_DIM, true,
			                SUBS_FEED_Y, SUBS_VISIBLE);
			drawHints({"B: back   X: channels   Y: refresh   L3: settings",
			           "Touch: Refresh, View Channels, dock   SELECT: quit"});
			return;
		}
		syncListScrollForDraw(gSubsTop, gSubsSel, gSubsScroll, rowListMetrics((int)vec.size(), SUBS_VISIBLE, SUBS_ROWS_Y_PX));
		int clipTop = PX(SUBS_ROWS_Y_PX - 4);
		SDL_Rect listClip{0, clipTop, UI_W, DOCK_SPLIT_LOGICAL_Y - clipTop};
		SDL_RenderSetClipRect(gRen, &listClip);
		drawFeedCardList(vec, ST_SUBS, gSubsSel, gSubsScroll.offset,
		                  SUBS_ROWS_Y_PX + (int)lround((double)subsRefreshOffset * gUiScale));
		SDL_RenderSetClipRect(gRen, nullptr);
		if (gProfile.recBuilding())
			drawTextRight(gFSmall, "Updating...", 618, 44, C_ACCENT);
		else
		{
			char cnt[64];
			snprintf(cnt, sizeof cnt, "%zu videos", vec.size());
			drawTextRight(gFSmall, cnt, 618, 44, C_DIM);
		}
		drawSubsRefreshIndicator();
		drawHints({"D-pad: select   A: open   START: play   B: back   X: channels   Y: refresh",
		           "L3: settings   Touch: View Channels, cards, swipe   SELECT: quit"});
		return;
	}
	if (gSubs.loading && vec.empty())
		drawListMessage("Loading subscriptions...", "From your signed-in YouTube account", C_ACCENT, false, SUBS_FEED_Y, SUBS_VISIBLE);
	else if (!gSubs.error.empty() && vec.empty())
		drawListMessage("Could not load subscriptions", fitHead(gFSmall, gSubs.error, 580).c_str(), C_RED, true, SUBS_FEED_Y, SUBS_VISIBLE);
	else if (vec.empty())
		drawListMessage("No subscription videos", "Subscribe on YouTube to fill this feed.", C_DIM, false, SUBS_FEED_Y, SUBS_VISIBLE);
	else
	{
		syncListScrollForDraw(gSubsTop, gSubsSel, gSubsScroll, rowListMetrics((int)vec.size(), SUBS_VISIBLE, SUBS_ROWS_Y_PX));
		int clipTop = PX(SUBS_ROWS_Y_PX - 4);
		SDL_Rect listClip{0, clipTop, UI_W, DOCK_SPLIT_LOGICAL_Y - clipTop};
		SDL_RenderSetClipRect(gRen, &listClip);
		drawFeedCardList(vec, ST_SUBS, gSubsSel, gSubsScroll.offset,
		                  SUBS_ROWS_Y_PX + (int)lround((double)subsRefreshOffset * gUiScale) -
		                      (int)lround((double)subsPullOffset * gUiScale));
		SDL_RenderSetClipRect(gRen, nullptr);
		if (gSubs.loading)
			drawTextRight(gFSmall, "Updating...", 618, 44, C_ACCENT);
		else
		{
			char cnt[64];
			snprintf(cnt, sizeof cnt, "%zu videos", vec.size());
			drawTextRight(gFSmall, cnt, 618, 44, C_DIM);
		}
	}
	drawSubsRefreshIndicator();
	bool subsLoadingMore = gSubs.loadingMore;
	if (subsPullOffset >= SUBS_INDICATOR_MIN && (subsPulling || subsLoadingMore))
	{
		bool armed = subsPulling && gSubsPullOffset >= SUBS_PULL_TRIGGER;
		const char* label = subsPulling ? (armed ? "Release to load more" : "Pull up to load more") : "Loading more...";
		drawSpinnerLabelRow(SUBS_INDICATOR_CY, label, subsPulling && !armed ? C_P_SECONDARY : C_ACCENT, btNowMs());
	}
	drawHints({
		"D-pad: select   Down at end: more   A: open   START: play   B: back   X: channels",
		"L/R: dock   Y: refresh   L3: settings   Touch: pull up at bottom   SELECT: quit"
	});
}

static void drawChannelsBackButton()
{
	const char* label = "Back";
	const int w = 102, gap = 8;
	int x = searchBoxWidthLogical() > 0 ? searchBoxXLogical() - gap - w : 628 - w;
	fillRoundRect(x, 6, w, 28, 14, C_PANEL2);
	int tw = textWidth(gFMed, label), th = textHeight(gFMed);
	drawText(gFMed, label, x + (w - tw) / 2, 6 + (28 - th) / 2, C_TEXT);
	addHit(x, 6, w, 28, HA_NAV_BACK);
}

static void drawChannels()
{
	gHits.clear();
	drawTopBar("Channels", false);
	drawChannelsBackButton();
	const auto& vec = gChannels.page.items;
	if (!gAuth.signedIn())
	{
		if (vec.empty())
		{
			drawListMessage("No subscribed channels", "Import your YouTube subscriptions or subscribe to channels.", C_DIM, false,
			                PAGE_LIST_Y, PAGE_VISIBLE);
			drawButton(190, 278, 260, 44, "Import YouTube data", C_ACCENT, C_DARK, C_ACCENT, gFMed, HA_IMPORT_OPEN);
			drawHints({"B: back   X: search   R: import   L3: settings",
			           "Touch: Back, Import, dock   SELECT: quit"});
			return;
		}
		syncListScrollForDraw(gChannelsTop, gChannelsSel, gChannelsScroll,
		                      rowListMetrics((int)vec.size(), PAGE_VISIBLE, CHANNELS_ROWS_Y_PX));
		drawSimpleRowList(vec, gChannelsSel, gChannelsScroll.offset, CHANNELS_ROWS_Y_PX);
		char cnt[64];
		snprintf(cnt, sizeof cnt, "%zu channels", vec.size());
		drawTextRight(gFSmall, cnt, 618, 44, C_DIM);
		drawHints({"D-pad: select   A: open channel   B: back   X: search   Y: refresh   R: import",
		           "L3: settings   Touch: Back, dock, cards, swipe   SELECT: quit"});
		return;
	}
	if (gChannels.loading && vec.empty())
		drawListMessage("Loading channels...", "From your signed-in YouTube account", C_ACCENT, false, PAGE_LIST_Y, PAGE_VISIBLE);
	else if (!gChannels.error.empty() && vec.empty())
		drawListMessage("Could not load channels", fitHead(gFSmall, gChannels.error, 580).c_str(), C_RED, true, PAGE_LIST_Y, PAGE_VISIBLE);
	else if (vec.empty())
		drawListMessage("No subscribed channels", "Subscribe on YouTube to see your channels here.", C_DIM, false, PAGE_LIST_Y, PAGE_VISIBLE);
	else
	{
		syncListScrollForDraw(gChannelsTop, gChannelsSel, gChannelsScroll,
		                      rowListMetrics((int)vec.size(), PAGE_VISIBLE, CHANNELS_ROWS_Y_PX));
		drawSimpleRowList(vec, gChannelsSel, gChannelsScroll.offset, CHANNELS_ROWS_Y_PX);
		char cnt[64];
		snprintf(cnt, sizeof cnt, "%zu channels", vec.size());
		drawTextRight(gFSmall, cnt, 618, 44, C_DIM);
	}
	bool channelsMore = accountListHasMore(gChannels) || gChannels.loadingMore;
	drawHints({
		hintWithMore("D-pad: select   A: open channel   B: back   X: search   Y: refresh", channelsMore),
		"L3: settings   Touch: Back, dock, cards, swipe   SELECT: quit"
	});
}

static void openHistoryClearDialog()
{
	if (gKidsMode || gState != ST_HISTORY || gHistClearDialogOpen) return;
	gHistMenuIndex = -1;
	resetHistorySwipe();
	gHistClearDialogOpen = true;
	gHistClearBusy = false;
	gHistClearDialogSel = 0; // default to the safe Cancel option
	gHistClearError.clear();
	gBottomDirty = true;
	btLog("ui: history clear dialog open signed_in=%d", gAuth.signedIn() ? 1 : 0);
}

static void cancelHistoryClearDialog()
{
	if (!gHistClearDialogOpen || gHistClearBusy) return;
	gHistClearDialogOpen = false;
	gHistClearError.clear();
	gBottomDirty = true;
	btLog("ui: history clear dialog cancel");
}

static void confirmHistoryClearDialog()
{
	if (!gHistClearDialogOpen || gHistClearBusy || gState != ST_HISTORY) return;
	if (!gAuth.signedIn())
	{
		clearLocalWatchHistoryData(true);
		gHistClearDialogOpen = false;
		gHistClearError.clear();
		gHistClearNotice = "Watch history cleared";
		gHistClearNoticeUntil = btNowMs() + 5000;
		btLog("ui: local watch history cleared");
		gBottomDirty = true;
		return;
	}
	gHistClearBusy = true;
	gHistClearError.clear();
	gHistClearReq = gYt.clearWatchHistory();
	btLog("ui: account watch history clear requested");
	gBottomDirty = true;
}

static void drawHistoryClearDialog()
{
	if (!gHistClearDialogOpen) return;
	gHits.clear();
	int top = setui::sheetTop(setui::SHEET_HISTORY_CLEAR);
	SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
	fillRect(0, 0, UI_W, UI_H, SDL_Color{0, 0, 0, 153});
	SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_NONE);
	SDL_Rect sheet = specRect(0, top, 1024, 768 - top + 48);
	drawRoundRectAA(sheet.x, sheet.y, sheet.w, sheet.h, std::max(2, PX(setui::kSheetRadius)), C_P_SHEET);
	specHit(0, 0, 1024, 768, HA_HISTORY_CLEAR_CANCEL);
	specHit(0, top, 1024, 768 - top, 0);

	bool signedIn = gAuth.signedIn();
	drawSpecText(gFDetailsTitle, "Clear all watch history?", 32, top + 62, C_P_TEXT);
	drawSpecText(gFPlayerLabel,
	             signedIn ? "Clears watch history from your YouTube account and this device."
	                      : "Clears local watch history and imported YouTube watch history.",
	             32, top + 92, C_P_SECONDARY);
	drawSpecText(gFPlayerLabel, "This cannot be undone. Subscriptions stay.", 32, top + 120, C_P_SECONDARY);

	bool canAct = !gHistClearBusy;
	std::string clearLabel = gHistClearBusy ? "Clearing..." : (gHistClearError.empty() ? "Clear history" : "Try again");
	drawSettingsButtonSpec(32, 552, 468, 84, "Cancel", C_D_ROW, canAct ? C_P_TEXT : C_SET_DIM,
	                       canAct && gHistClearDialogSel == 0, "B", HA_HISTORY_CLEAR_CANCEL, 0, gFDetailsChannel);
	drawSettingsButtonSpec(520, 552, 472, 84, clearLabel, C_SET_DESTRUCTIVE, canAct ? C_P_TEXT : C_SET_DIM,
	                       canAct && gHistClearDialogSel == 1, "", HA_HISTORY_CLEAR_CONFIRM, 0, gFDetailsChannel);
	if (gHistClearBusy)
		drawSpecTextCenteredMid(gFPlayerLabel, "Clearing your YouTube watch history...", 512, 688, C_ACCENT);
	else if (!gHistClearError.empty())
	{
		drawSpecTextCenteredMid(gFPlayerLabelBold, "Could not clear YouTube watch history", 512, 676, C_RED);
		drawSpecTextCenteredMid(gFPlayerLabel, fitHead(gFPlayerLabel, gHistClearError, PX(900)), 512, 708, C_RED);
	}
	drawHints({"D-pad Left/Right: Cancel / Clear   A/START: confirm   B: cancel",
	           "Touch: Cancel, Clear history or outside   SELECT: quit"});
}

static void drawHistoryList(const std::vector<YtItem>& items, int sel, int offsetPx, int yPx)
{
	if (items.empty()) return;
	int clipTop = PX(yPx - 4);
	SDL_Rect clip{0, clipTop, UI_W, std::max(0, DOCK_SPLIT_LOGICAL_Y - clipTop)};
	SDL_RenderSetClipRect(gRen, &clip);
	int listH = std::max(0, searchui::kDockY - yPx);
	if (listH > 0) specHit(searchui::kRowX, yPx, searchui::kRowW, listH, HA_LIST_DRAG, 0);
	int histRevealLogical = historyDeleteRevealPx();
	int revealPhys = (int)lround((double)histRevealLogical * gUiScale);
	int visualIdx = -1;
	if (gHistSwipeActive) visualIdx = gHistDragIndex;
	else if (gHistSwipeOpenIndex >= 0) visualIdx = gHistSwipeOpenIndex;
	else if (gHistSwipeSettling) visualIdx = gHistDragIndex;
	listscroll::Metrics m = rowListMetrics((int)items.size(), HISTORY_VISIBLE, yPx);
	int first = listscroll::firstDrawRow(offsetPx, searchui::kRowPitch);
	for (int idx = first; idx < (int)items.size(); idx++)
	{
		int ry = listscroll::rowTop(idx, offsetPx, m);
		if (ry >= searchui::kDockY) break;
		int visTop = listscroll::visibleTop(ry, m);
		int visH = listscroll::visibleHeight(ry, m);
		if (visH <= 0) continue;
		int slidePhys = 0;
		if (idx == visualIdx)
		{
			double off = std::max(0.0, std::min((double)histRevealLogical, gHistSwipeVisual));
			if (!gHistSwipeActive && !gHistSwipeSettling && gHistSwipeOpenIndex == idx)
				off = (double)histRevealLogical;
			slidePhys = std::min(revealPhys, (int)lround(off * gUiScale));
		}
		bool selected = idx == sel && gBrowseFocusVisible;
		if (slidePhys > 0)
		{
			drawHistoryDeleteActionPx(ry, slidePhys, revealPhys);
			drawVideoRowContent(items[(size_t)idx], ry, false, 48, -slidePhys);
			int dotX = searchui::kRowX + searchui::kRowW - 22 - slidePhys;
			int dotY = ry + searchui::kRowH / 2;
			for (int d = -1; d <= 1; d++)
				fillSpecCircle(dotX, dotY + d * 14, 3, C_TEXT);
			specHit(searchui::kRowX, visTop, std::max(0, searchui::kRowW - slidePhys), visH, HA_CARD, idx);
		}
		else
		{
			const int menuReserve = 48;
			drawVideoRowContent(items[(size_t)idx], ry, selected, menuReserve);
			int dotX = searchui::kRowX + searchui::kRowW - 22;
			int dotY = ry + searchui::kRowH / 2;
			for (int d = -1; d <= 1; d++)
				fillSpecCircle(dotX, dotY + d * 14, 3, selected ? C_ACCENT : C_TEXT);
			specHit(searchui::kRowX, visTop, searchui::kRowW, visH, HA_CARD, idx);
			int mh = std::min(84, visH);
			if (mh > 0)
				specHit(searchui::kRowX + searchui::kRowW - 56, visTop + (visH - mh) / 2, 56, mh,
				        HA_HISTORY_ITEM_MENU, idx);
		}
	}
	if (gHistSwipeOpenIndex >= 0 && gHistSwipeOpenIndex < (int)items.size())
	{
		addHit(0, 0, UI_W, UI_H, HA_HISTORY_SWIPE_CLOSE, 0);
		int ry = listscroll::rowTop(gHistSwipeOpenIndex, offsetPx, m);
		int visTop = listscroll::visibleTop(ry, m);
		int visH = listscroll::visibleHeight(ry, m);
		if (visH > 0 && !gHistSwipeSettling)
		{
			specHit(0, visTop, searchui::kRowX + searchui::kRowW - revealPhys, visH, HA_HISTORY_SWIPE_DRAG,
			        gHistSwipeOpenIndex);
			specHit(searchui::kRowX + searchui::kRowW - revealPhys, visTop, revealPhys, visH,
			        HA_HISTORY_SWIPE_DELETE, gHistSwipeOpenIndex);
		}
	}
	SDL_RenderSetClipRect(gRen, nullptr);
}

static void drawHistoryItemMenu(const std::vector<YtItem>& items)
{
	if (gHistMenuIndex < 0 || gHistMenuIndex >= (int)items.size())
	{
		gHistMenuIndex = -1;
		return;
	}
	int rowY = HISTORY_ROWS_Y_PX + gHistMenuIndex * searchui::kRowPitch - gHistScroll.offset;
	if (rowY + searchui::kRowH <= HISTORY_ROWS_Y_PX || rowY >= searchui::kDockY)
	{
		gHistMenuIndex = -1;
		return;
	}
	int mw = 368, mh = 70;
	int mx = searchui::kRowX + searchui::kRowW - mw - 12;
	int my = rowY + (searchui::kRowH - mh) / 2;
	my = std::max(HISTORY_ROWS_Y_PX + 4, std::min(searchui::kDockY - mh - 4, my));
	addHit(0, 0, UI_W, UI_H, HA_HISTORY_MENU_CLOSE, 0);
	fillSpecRoundBorder(mx, my, mw, mh, 16, C_RED, C_PANEL, 2);
	drawSpecIconCentered(IC_DELETE, mx + 38, my + mh / 2, 32, C_RED);
	drawSpecTextLeftMid(gFSearchRowTitle, "Remove from history", mx + 68, my + mh / 2, C_TEXT);
	specHit(mx, my, mw, mh, HA_HISTORY_ITEM_DELETE, gHistMenuIndex);
	drawHints({"A/START: remove from history   B: close menu",
	           "Touch: Remove from history or tap outside   SELECT: quit"});
}

static void drawHistory()
{
	gHits.clear();
	bool signedIn = gAuth.signedIn();
	drawBrowseHeader("History", signedIn ? "Videos you've watched on YouTube" : "Local and imported watch history");
	fillSpecRoundRect(792, 20, 200, 56, 28, C_P_PANEL);
	drawSpecTextCenteredMid(gFPlayerLabelBold, "Clear history", 892, 48, C_RED);
	specHit(792, 20, 200, 56, HA_HISTORY_CLEAR);
	bool clearNotice = gHistClearNoticeUntil && btNowMs() < gHistClearNoticeUntil;
	auto drawSummary = [&](const std::string& text, SDL_Color col) {
		if (!text.empty()) drawSpecTextRight(gFPlayerLabel, fitHead(gFPlayerLabel, text, PX(340)), 992, 108, col);
	};
	if (clearNotice) drawSummary(gHistClearNotice, C_ACCENT);
	if (!signedIn)
	{
		const auto& lv = gHist.page.items;
		if (gHistMenuIndex >= (int)lv.size()) gHistMenuIndex = -1;
		if (lv.empty())
		{
			drawEmptyStateCard(132, IC_HISTORY, "No history yet",
			                   "Watch videos here or import your YouTube watch history.");
			drawSettingsButtonSpec(380, 394, 264, 64, "Import YouTube data", C_P_YELLOW, C_P_DARK, false, "",
			                       HA_IMPORT_OPEN, 0, gFPlayerLabelBold);
			drawHints({"B: back   X: clear history   L3: settings", "Touch: Clear history, Import, dock   SELECT: quit"});
		}
		else
		{
			if (!clearNotice) drawSummary(std::to_string(lv.size()) + (lv.size() == 1 ? " video" : " videos"), C_P_SECONDARY);
			syncListScrollForDraw(gHistTop, gHistSel, gHistScroll,
			                      rowListMetrics((int)lv.size(), HISTORY_VISIBLE, HISTORY_ROWS_Y_PX));
			drawHistoryList(lv, gHistSel, gHistScroll.offset, HISTORY_ROWS_Y_PX);
			drawHints({"D-pad: select   A: open   START: play   B: back   X: clear history   Y: refresh",
			           "L3: settings   Touch: Clear history, swipe left then delete, or 3-dot menu   SELECT: quit"});
		}
		if (gHistClearDialogOpen) drawHistoryClearDialog();
		else if (gHistMenuIndex >= 0) drawHistoryItemMenu(lv);
		return;
	}
	const auto& vec = gHist.page.items;
	if (gHistMenuIndex >= (int)vec.size()) gHistMenuIndex = -1;
	if (gHist.loading && vec.empty())
		drawEmptyStateCard(132, IC_HISTORY, "Loading watch history...", "From your signed-in YouTube account");
	else if (!gHist.error.empty() && vec.empty())
	{
		drawEmptyStateCard(132, IC_HISTORY, "Could not load history", gHist.error);
		drawSettingsButtonSpec(380, 394, 264, 64, "Refresh (Y)", C_D_ROW, C_P_TEXT, false, "", HA_LIB_REFRESH, 0,
		                       gFPlayerLabelBold);
	}
	else if (vec.empty())
		drawEmptyStateCard(132, IC_HISTORY, "No watch history yet", "Videos you watch while signed in appear here.");
	else
	{
		syncListScrollForDraw(gHistTop, gHistSel, gHistScroll,
		                      rowListMetrics((int)vec.size(), HISTORY_VISIBLE, HISTORY_ROWS_Y_PX));
		drawHistoryList(vec, gHistSel, gHistScroll.offset, HISTORY_ROWS_Y_PX);
	}
	bool histMore = accountListHasMore(gHist) || gHist.loadingMore;
	if (!clearNotice)
	{
		if (gHist.loadingMore) drawSummary("Loading more...", C_ACCENT);
		else if (gHist.loaded && !gHist.loading && !vec.empty())
			drawSummary(std::to_string(vec.size()) + (vec.size() == 1 ? " video" : " videos"), C_P_SECONDARY);
	}
	std::string histHint =
	    histMore ? "D-pad: select   Down at end: more   A: open   START: play   B: back   X: clear   Y: refresh"
	             : "D-pad: select   A: open   START: play (resumes)   B: back   X: clear history   Y: refresh";
	drawHints({
		histHint,
		"L3: settings   Touch: Clear history, swipe left then delete, or 3-dot menu   SELECT: quit"
	});
	if (gHistClearDialogOpen) drawHistoryClearDialog();
	else if (gHistMenuIndex >= 0) drawHistoryItemMenu(vec);
}

static void drawKidsYou()
{
	gHits.clear();
	drawTopBar("You", false);
	static const char* levelNames[3] = {"Preschool (2-5)", "Younger (6-8)", "Older (9-11)"};
	fillRoundBorder(12, 48, 616, 104, 14, C_PANEL2, C_PANEL);
	fillCircle(66, 100, 30, C_ACCENT);
	drawIcon(IC_YOU, 49, 83, 34, C_DARK);
	drawText(gFBig, "Kids mode", 112, 64, C_TEXT);
	std::string sub = std::string(levelNames[std::max(0, std::min(2, gPrefKidsLevel))]) + "  -  Search " +
	                  (gPrefKidsSearch ? "on" : "off");
	drawText(gFSmall, fitHead(gFSmall, sub, 500), 112, 92, C_ACCENT);
	drawText(gFSmall, "Trusted kids channels only. Account and history are off.", 112, 116, C_DIM);
	struct KidsYouRow { BtIcon icon; const char* title; const char* sub; int action; };
	KidsYouRow rows[2] = {
		{IC_SETTINGS, "Parent controls", "Enter parent PIN to change Kids settings", HA_YOU_KIDS_PARENT},
		{IC_HOME, "Exit Kids mode", "Parent PIN required", HA_YOU_KIDS_EXIT},
	};
	gYouCount = 2;
	gYouSel = std::max(0, std::min(1, gYouSel));
	for (int i = 0; i < 2; i++)
	{
		int y = 168 + i * 72;
		bool sel = gYouFocusVisible && gYouSel == i;
		fillRoundBorder(12, y, 616, 64, 12, sel ? C_P_TEXT : C_PANEL2, C_PANEL);
		drawIcon(rows[i].icon, 30, y + 18, 28, C_TEXT);
		drawText(gFBig, rows[i].title, 76, y + 9, C_TEXT);
		drawText(gFSmall, rows[i].sub, 76, y + 36, C_DIM);
		drawIcon(IC_CHEVRON, 594, y + 21, 20, C_DIM);
		addHit(12, y, 616, 64, rows[i].action);
	}
	std::string h1 = "D-pad: select   A: open   B: back to Home";
	if (gPrefKidsSearch) h1 += "   X: search";
	h1 += "   L3: parent controls";
	drawHints({h1, "Touch: rows, dock   SELECT: quit"});
}

static std::string accountAvatarKey(const std::string& name, const std::string& url)
{
	std::string seed = name + "\n" + url;
	uint64_t a = 1469598103934665603ULL;
	uint64_t b = 1099511628211ULL;
	for (unsigned char c : seed)
	{
		a = (a ^ c) * 1099511628211ULL;
		b = (b + c + 97ULL) * 1099511628211ULL;
	}
	char key[32];
	snprintf(key, sizeof key, "UC%016llx%06llx", (unsigned long long)a, (unsigned long long)(b & 0xFFFFFFULL));
	return key;
}

static void drawYou()
{
	if (gKidsMode)
	{
		drawKidsYou();
		return;
	}
	gHits.clear();
	drawTopBar("You", false);
	bool s = gAuth.signedIn();
	// account card (tap opens Settings > Account)
	fillRoundBorder(12, 48, 616, 86, 14, C_PANEL2, C_PANEL);
	addHit(12, 48, 616, 86, HA_YOU_ACCOUNT);
	std::string name = gAuth.accountName();
	SDL_Texture* avatarTex = nullptr;
	if (s)
	{
		std::string avUrl = gAuth.accountAvatarUrl();
		if (!avUrl.empty())
		{
			std::string key = accountAvatarKey(name, avUrl);
			gThumbs.ensureAvatar(key, avUrl);
			avatarTex = gThumbs.avatarTexture(key, gRen);
		}
	}
	if (avatarTex)
		drawRoundedTexture(avatarTex, 36, 65, 52, 52, 26, C_PANEL);
	else
	{
		fillCircle(62, 91, 26, C_PANEL2);
		drawIcon(IC_YOU, 49, 78, 26, s ? C_TEXT : C_DIM);
	}
	if (s)
	{
		drawText(gFBig, fitHead(gFBig, name.empty() ? "Signed in" : name, 500), 104, 54, C_TEXT);
		drawText(gFSmall, fitHead(gFSmall, "Google account connected  -  Home's All feed is personalised", 500), 104, 79, C_ACCENT);
		drawText(gFSmall, std::string("Watch history reporting: ") + (gPrefHistorySync ? "ON" : "OFF") + "  (Settings > Features)", 104, 98, C_DIM);
	}
	else
	{
		drawText(gFBig, "Not signed in", 104, 53, C_TEXT);
		drawText(gFSmall, fitHead(gFSmall, "Sign in to sync YouTube, or import", 300), 104, 77, C_DIM);
		drawText(gFSmall, fitHead(gFSmall, "Takeout data without an account.", 300), 104, 95, C_DIM);
		drawButton(436, 56, 172, 30, "Sign in", C_PANEL2, C_TEXT, C_PANEL2, gFMed, HA_YOU_SIGNIN);
		drawButton(436, 92, 172, 30, "Import YouTube", C_ACCENT, C_DARK, C_ACCENT, gFMed, HA_IMPORT_OPEN);
	}
	struct YouRow { BtIcon icon; const char* title; const char* sub; int action; };
	YouRow rows[5];
	int count = 0;
	if (s)
	{
		rows[count++] = {IC_HISTORY, "History", "Videos you've watched on YouTube", HA_YOU_HISTORY};
		rows[count++] = {IC_LIBRARY, "Library", "Your YouTube playlists", HA_YOU_LIBRARY};
		rows[count++] = {IC_DOWNLOAD, "Downloads", "Videos saved on this device for offline viewing", HA_YOU_DOWNLOADS};
		rows[count++] = {IC_SETTINGS, "Settings", "SponsorBlock, features and account", HA_YOU_SETTINGS};
	}
	else
	{
		rows[count++] = {IC_HISTORY, "History", "Local watch history and imported YouTube history", HA_YOU_HISTORY};
		rows[count++] = {IC_LIBRARY, "Library", "Liked and Saved videos on this device", HA_YOU_LIBRARY};
		rows[count++] = {IC_DOWNLOAD, "Downloads", "Videos saved on this device for offline viewing", HA_YOU_DOWNLOADS};
		rows[count++] = {IC_SETTINGS, "Settings", "SponsorBlock, imports and account", HA_YOU_SETTINGS};
	}
	rows[count++] = {IC_CLOSE, "Quit app", "Close BananaTube", HA_YOU_QUIT};
	gYouCount = count;
	gYouSel = std::max(0, std::min(count - 1, gYouSel));
	// Five taller rows fill the space down to the dock (140..422 logical).
	const int rowY = 140, rowH = 54, rowPitch = 57;
	for (int i = 0; i < count; i++)
	{
		int y = rowY + i * rowPitch;
		bool sel = gYouFocusVisible && gYouSel == i;
		fillRoundBorder(12, y, 616, rowH, 12, sel ? C_P_TEXT : C_PANEL2, C_PANEL);
		drawIcon(rows[i].icon, 30, y + 12, 30, C_TEXT);
		drawText(gFBig, fitHead(gFBig, rows[i].title, 400), 78, y + 4, C_TEXT);
		drawText(gFSmall, fitHead(gFSmall, rows[i].sub, 448), 78, y + 28, C_DIM);
		if (rows[i].action == HA_YOU_SETTINGS) drawBadgeLogical(554, y + rowH / 2, "L3");
		else if (rows[i].action == HA_YOU_QUIT) drawBadgeLogical(548, y + rowH / 2, "SELECT");
		drawIcon(IC_CHEVRON, 594, y + 17, 20, C_DIM);
		addHit(12, y, 616, rowH, rows[i].action);
	}
	if (s)
		drawHints({
			"D-pad: select   A: open   B: back to Home   X: search   L3: settings",
			"L/R: dock   Touch: rows, profile, dock, Search   SELECT: quit"
		});
	else
		drawHints({
			"D-pad: select   A: open   B: back to Home   X: search   Y: import",
			"L/R: dock   L3: settings   Touch: rows, profile, Import, dock, Search   SELECT: quit"
		});
}

// ---------- Library (YouTube playlists when signed in; local Liked / Saved when signed out) ----------
static void drawLibrary()
{
	gHits.clear();
	bool acct = gAuth.signedIn();
	const auto& vec = activeLibrary();
	drawBrowseHeader("Library", acct ? "Your YouTube playlists" : "Liked and Saved videos on this device");
	if (acct)
	{
		std::string summary;
		SDL_Color summaryCol = C_P_SECONDARY;
		if (gPlaylists.loading && vec.empty())
		{
			summary = "Loading...";
			summaryCol = C_ACCENT;
		}
		else if (!vec.empty())
			summary = std::to_string(vec.size()) + (vec.size() == 1 ? " playlist" : " playlists");
		if (!summary.empty())
			drawSpecTextRight(gFPlayerLabel, fitHead(gFPlayerLabel, summary, PX(300)), 992, 78, summaryCol);
		if (gPlaylists.loading && vec.empty())
			drawEmptyStateCard(LIB_ROWS_Y_PX, IC_LIBRARY, "Loading library...", "Your YouTube playlists");
		else if (!gPlaylists.error.empty() && vec.empty())
		{
			drawEmptyStateCard(LIB_ROWS_Y_PX, IC_LIBRARY, "Could not load library", gPlaylists.error);
			drawSettingsButtonSpec(380, LIB_ROWS_Y_PX + 262, 264, 64, "Refresh (Y)", C_D_ROW, C_P_TEXT, false, "",
			                       HA_LIB_REFRESH, 0, gFPlayerLabelBold);
		}
		else if (vec.empty())
			drawEmptyStateCard(LIB_ROWS_Y_PX, IC_LIBRARY, "No playlists",
			                   "Your YouTube playlists appear here when signed in.");
		else
		{
			syncListScrollForDraw(gLibTop, gLibSel, gLibScroll,
			                      rowListMetrics((int)vec.size(), libraryVisibleRows(), libraryRowsY()));
			drawSimpleRowList(vec, gLibSel, gLibScroll.offset, libraryRowsY());
		}
		drawHints({
			"D-pad: select   A: open playlist   B: back   X: search   Y: refresh",
			"L3: settings   Touch: cards, dock, swipe   SELECT: quit"
		});
		return;
	}
	drawSpecTextRight(gFPlayerLabel, "Stored only on this device", 992, 78, C_P_SECONDARY);
	if (gLibTab > 1) gLibTab = 0;
	const int tabY = 122, tabH = 56;
	fillSpecRoundRect(32, tabY, 960, tabH, 28, C_P_PANEL);
	for (int i = 0; i < 2; i++)
	{
		const auto& lv = i == 0 ? gLikedView : gSavedView;
		bool active = gLibTab == i;
		int tx = 36 + i * 480, tw = 472;
		if (active) fillSpecRoundRect(tx, tabY + 4, tw, tabH - 8, 24, C_P_YELLOW);
		std::string label = std::string(i == 0 ? "Liked" : "Saved") + " (" + std::to_string(lv.size()) + ")";
		drawSpecTextCenteredMid(active ? gFPlayerLabelBold : gFPlayerLabel, label, tx + tw / 2, tabY + tabH / 2,
		                        active ? C_P_DARK : C_P_SECONDARY);
		specHit(32 + i * 480, tabY, 480, tabH, HA_LIB_TAB, i);
	}
	if (vec.empty())
	{
		if (gLibTab == 1)
			drawEmptyStateCard(LIB_LOCAL_ROWS_Y_PX, IC_BOOKMARK, "No saved videos yet",
			                   "Press R2 or tap Save on a video's Details page.");
		else
			drawEmptyStateCard(LIB_LOCAL_ROWS_Y_PX, IC_LIKE, "No liked videos yet",
			                   "Press L2 or tap Like on a video's Details page.");
	}
	else
	{
		syncListScrollForDraw(gLibTop, gLibSel, gLibScroll,
		                      rowListMetrics((int)vec.size(), libraryVisibleRows(), libraryRowsY()));
		drawSimpleRowList(vec, gLibSel, gLibScroll.offset, libraryRowsY());
	}
	drawHints({
		"D-pad: select   A: details   START: play   Left/Right: Liked/Saved   X: search",
		"B: back   L3: settings   Touch: tabs, cards, dock   SELECT: quit"
	});
}

static void drawPlaylist()
{
	gHits.clear();
	drawTopBar("Playlist", false);
	drawText(gFBig, fitHead(gFBig, gPlaylistTitle.empty() ? gPlaylistBrowseId : gPlaylistTitle, 608), 14, 46, C_TEXT);
	const auto& items = gPlaylistItems.page.items;
	if (gPlaylistItems.loading && items.empty())
		drawListMessage("Loading playlist...", "From your signed-in YouTube account", C_ACCENT, false, PLAYLIST_LIST_Y, PLAYLIST_VISIBLE);
	else if (!gPlaylistItems.error.empty() && items.empty())
		drawListMessage("Could not load playlist", fitHead(gFSmall, gPlaylistItems.error, 580).c_str(), C_RED, true, PLAYLIST_LIST_Y, PLAYLIST_VISIBLE);
	else if (items.empty())
		drawListMessage("Playlist is empty", "", C_DIM, false, PLAYLIST_LIST_Y, PLAYLIST_VISIBLE);
	else
	{
		syncListScrollForDraw(gPlaylistTop, gPlaylistSel, gPlaylistScroll,
		                      rowListMetrics((int)items.size(), PLAYLIST_VISIBLE, PLAYLIST_ROWS_Y_PX));
		drawSimpleRowList(items, gPlaylistSel, gPlaylistScroll.offset, PLAYLIST_ROWS_Y_PX);
	}
	drawHints({
		"D-pad: select   A: open   START: play   B: back   X: search   Y: refresh",
		"L3: settings   Touch: dock, cards, swipe   SELECT: quit"
	});
}

// ---------- Downloads (offline saved videos; stored only on this device) ----------
static std::string formatBytes(long long bytes)
{
	if (bytes < 0) bytes = 0;
	char b[48];
	if (bytes >= 1024LL * 1024 * 1024) snprintf(b, sizeof b, "%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
	else if (bytes >= 1024LL * 1024) snprintf(b, sizeof b, "%.1f MB", bytes / (1024.0 * 1024.0));
	else if (bytes >= 1024) snprintf(b, sizeof b, "%lld KB", (bytes + 512) / 1024);
	else snprintf(b, sizeof b, "%lld B", bytes);
	return b;
}

static int parseDurationSec(const std::string& s)
{
	int total = 0;
	bool any = false;
	for (size_t i = 0; i < s.size();)
	{
		if (s[i] >= '0' && s[i] <= '9')
		{
			int v = 0;
			while (i < s.size() && s[i] >= '0' && s[i] <= '9') { v = v * 10 + (s[i] - '0'); i++; }
			total = total * 60 + v;
			any = true;
		}
		else i++;
	}
	return any && total > 0 ? total : 0;
}

static bool downloadKindIsMusic(const DownloadEntry& e)
{
	return e.kind == DownloadKind::Music;
}

static int downloadVisibleCountForTab(int tab)
{
	int n = 0;
	for (const auto& e : gDlItems)
		if (downloadKindIsMusic(e) == (tab == 1)) n++;
	return n;
}

static std::vector<DownloadEntry> downloadsForTab(int tab)
{
	std::vector<DownloadEntry> out;
	for (const auto& e : gDlItems)
		if (downloadKindIsMusic(e) == (tab == 1)) out.push_back(e);
	return out;
}


static void syncDownloadList()
{
	gDlItems = gDl.snapshot();
	int n = downloadVisibleCountForTab(gDownloadsTab);
	if (n <= 0)
	{
		gDownloadsSel = 0;
		resetListScroll(gDownloadsTop, gDownloadsScroll);
		return;
	}
	syncListScrollForDraw(gDownloadsTop, gDownloadsSel, gDownloadsScroll,
	                      rowListMetrics(n, DOWNLOADS_VISIBLE, DOWNLOADS_ROWS_Y_PX));
}

static void selectDownloadsTab(int tab)
{
	setBrowseFocusVisible(false);
	tab = std::max(0, std::min(1, tab));
	if (tab == gDownloadsTab) return;
	gDownloadsTab = tab;
	gDownloadsSel = 0;
	resetListScroll(gDownloadsTop, gDownloadsScroll);
	syncDownloadList();
	gBottomDirty = true;
	btLog("ui: downloads tab=%s", tab == 1 ? "music" : "videos");
}

static void openImport()
{
	if (gKidsMode) { btLog("kids: blocked import"); return; }
	if (gAuth.signedIn()) { btLog("import: already signed in; skipped"); return; }
	if (gState == ST_IMPORT) return;
	if (!isBrowsingState(gState)) return;
	gDockFocus = -1;
	navPush(gState);
	gState = ST_IMPORT;
	gImportClearConfirmUntil = 0;
	gImportNotice.clear();
	gImportNoticeUntil = 0;
	gProfile.startImportSession((int)getpid());
	gBottomDirty = true;
	btLog("ui: import open");
}

static void openDownloads()
{
	if (gKidsMode) { btLog("kids: blocked downloads"); return; }
	if (gState == ST_DOWNLOADS) return;
	if (!isBrowsingState(gState)) return;
	gDockFocus = -1;
	navPush(gState);
	gState = ST_DOWNLOADS;
	gDownloadsSel = 0;
	resetListScroll(gDownloadsTop, gDownloadsScroll);
	syncDownloadList();
	gBottomDirty = true;
	btLog("ui: downloads open count=%zu", gDlItems.size());
}

static const int DOWNLOAD_DIALOG_OPTIONS = 4;
static void openDownloadDialog()
{
	if (gKidsMode) { btLog("kids: blocked download"); return; }
	if (gState != ST_DETAILS) return;
	if (gDlDialogOpen) return;
	const std::string id = gDetailItem.videoId;
	if (!btValidVideoId(id)) return;
	DownloadEntry cur = gDl.statusFor(id);
	if (cur.videoId == id)
	{
		if (cur.state == DownloadState::Done)
		{
			detailsSetMessage("Downloaded");
			btLog("dl: already saved %s", id.c_str());
			return;
		}
		if (cur.state == DownloadState::Queued || cur.state == DownloadState::Resolving ||
		    cur.state == DownloadState::Downloading)
		{
			detailsSetMessage("Download in progress");
			btLog("dl: already active %s", id.c_str());
			return;
		}
	}
	gDlDialogSel = 0;
	gDlDialogOpen = true;
	gBottomDirty = true;
	btLog("ui: download dialog open %s sel=0", id.c_str());
}

static void startDownloadOption(int opt)
{
	if (!gDlDialogOpen || gKidsMode) return;
	if (gState != ST_DETAILS) { gDlDialogOpen = false; return; }
	if (opt < 0 || opt >= DOWNLOAD_DIALOG_OPTIONS) return;
	const std::string id = gDetailItem.videoId;
	if (!btValidVideoId(id))
	{
		gDlDialogOpen = false;
		gDetailsModalClosedMs = btNowMs();
		gBottomDirty = true;
		return;
	}
	DownloadEntry cur = gDl.statusFor(id);
	if (cur.videoId == id)
	{
		if (cur.state == DownloadState::Done)
		{
			gDlDialogOpen = false;
			gDetailsModalClosedMs = btNowMs();
			detailsSetMessage("Downloaded");
			btLog("dl: already saved %s", id.c_str());
			return;
		}
		if (cur.state == DownloadState::Queued || cur.state == DownloadState::Resolving ||
		    cur.state == DownloadState::Downloading)
		{
			gDlDialogOpen = false;
			gDetailsModalClosedMs = btNowMs();
			detailsSetMessage("Download in progress");
			btLog("dl: already active %s", id.c_str());
			return;
		}
	}
	bool music = opt == 3;
	int quality = opt == 0 ? 360 : (opt == 1 ? 480 : 720);
	if (music) quality = 0;
	std::string title = !gDetails.title.empty() ? gDetails.title : gDetailItem.title;
	if (title.empty()) title = id;
	std::string channel = !gDetails.channel.empty() ? gDetails.channel : gDetailItem.channel;
	gDlDialogOpen = false;
	gDetailsModalClosedMs = btNowMs();
	bool ok = gDl.request(id, title, channel, gDetailItem.duration, quality, music ? DownloadKind::Music : DownloadKind::Video);
	syncDownloadList();
	gBottomDirty = true;
	if (ok)
	{
		gDetailsDlFailKey.clear();
		detailsSetMessage("Download started");
	}
	else
	{
		std::string reason = "Could not start download";
		DownloadEntry after = gDl.statusFor(id);
		if (after.videoId == id)
		{
			if (after.state == DownloadState::Done) reason = "Downloaded";
			else if (after.state == DownloadState::Queued || after.state == DownloadState::Resolving ||
			         after.state == DownloadState::Downloading)
				reason = "Download in progress";
			else if (after.state == DownloadState::Failed && !after.error.empty())
				reason = downloadErrorText(after.error);
		}
		detailsSetMessage(reason);
	}
	btLog("dl: request %s -> %d (%s)", id.c_str(), ok ? 1 : 0, music ? "music" : ("video " + std::to_string(quality) + "p").c_str());
}


static void cancelDownloadDialog()
{
	if (!gDlDialogOpen) return;
	gDlDialogOpen = false;
	gDetailsModalClosedMs = btNowMs();
	gBottomDirty = true;
	btLog("ui: download dialog cancel");
}

static void downloadFromDetails()
{
	openDownloadDialog();
}

static void showOfflineFileError(const DownloadEntry& e, const std::string& msg)
{
	gPlaybackReturn = ST_DOWNLOADS;
	gOfflinePlayback = true;
	gOfflineQuality = e.quality;
	gOfflineVideoPath = e.videoPath;
	gOfflineAudioPath = e.audioPath;
	gMedia = ResolvedMedia{};
	gMedia.videoId = e.videoId;
	gMedia.title = e.title;
	gMedia.uploader = e.channel;
	gMedia.duration = (double)parseDurationSec(e.duration);
	gMedia.videoUrl = e.videoPath;
	gMedia.audioUrl = e.audioPath;
	gVideoNeedsRedraw = false;
	gMediaLoaded = false;
	gState = ST_ERROR;
	gErrorMsg = msg;
	clearTopScreen();
	gTopArtShown.clear();
	gBottomDirty = true;
}

static void playDownloadedItem(const DownloadEntry& e)
{
	if (gKidsMode) { btLog("kids: blocked offline playback"); return; }
	if (!btValidVideoId(e.videoId) || e.state != DownloadState::Done) return;
	struct stat vs, as;
	bool music = e.kind == DownloadKind::Music;
	if (music)
	{
		if (e.audioPath.empty() || stat(e.audioPath.c_str(), &as) != 0 || !S_ISREG(as.st_mode) || as.st_size <= 0)
		{
			btLog("dl: saved music file missing for %s", e.videoId.c_str());
			showOfflineFileError(e, "Saved music file is missing. Go back and download it again.");
			return;
		}
	}
	else
	{
		if (e.videoPath.empty() || stat(e.videoPath.c_str(), &vs) != 0 || !S_ISREG(vs.st_mode) || vs.st_size <= 0)
		{
			btLog("dl: saved video file missing for %s", e.videoId.c_str());
			showOfflineFileError(e, "Saved video file is missing. Go back and download it again.");
			return;
		}
		if (!e.audioPath.empty() && (stat(e.audioPath.c_str(), &as) != 0 || !S_ISREG(as.st_mode) || as.st_size <= 0))
		{
			btLog("dl: saved audio file missing for %s", e.videoId.c_str());
			showOfflineFileError(e, "Saved audio file is missing. Go back and download it again.");
			return;
		}
	}
	ResolvedMedia m;
	m.videoId = e.videoId;
	m.canonicalUrl = "https://www.youtube.com/watch?v=" + e.videoId;
	m.title = displayTitleFor(e.videoId, e.title.empty() ? e.videoId : e.title);
	m.uploader = e.channel;
	m.duration = (double)parseDurationSec(e.duration);
	m.videoUrl = music ? std::string() : e.videoPath;
	m.audioUrl = e.audioPath;
	gPlaybackReturn = ST_DOWNLOADS;
	gOfflinePlayback = true;
	gOfflineQuality = music ? 0 : e.quality;
	gOfflineVideoPath = music ? std::string() : e.videoPath;
	gOfflineAudioPath = e.audioPath;
	gMedia = m;
	gUrlText = m.canonicalUrl;
	gCanonical = m.canonicalUrl;
	gResumeSeconds = 0;
	gPlayDetails = YtDetails{};
	gPlayDetails.videoId = e.videoId;
	gPlayDetails.title = m.title;
	gPlayDetails.channel = e.channel;
	gPlayDetailsReq = 0;
	gPlayPage = PP_CONTROLS;
	gPlayInfoScroll = 0;
	gPlayRelSel = 0;
	resetListScroll(gPlayRelTop, gPlayRelScroll);
	btLog("dl: play offline %s %s bytes=%lld", e.videoId.c_str(), music ? "music" : "video", e.bytes);
	triggerPlay();
}

static void activateDownloadItem()
{
	if (gKidsMode) return;
	std::vector<DownloadEntry> vis = downloadsForTab(gDownloadsTab);
	if (gDownloadsSel < 0 || gDownloadsSel >= (int)vis.size()) return;
	DownloadEntry e = vis[gDownloadsSel];
	if (e.state == DownloadState::Done)
	{
		playDownloadedItem(e);
		return;
	}
	if (e.state == DownloadState::Failed)
	{
		bool ok = gDl.request(e.videoId, e.title, e.channel, e.duration, e.quality, e.kind);
		syncDownloadList();
		gBottomDirty = true;
		btLog("dl: retry %s -> %d", e.videoId.c_str(), ok ? 1 : 0);
	}
}

static void deleteDownloadAt(int idx)
{
	if (gKidsMode) return;
	std::vector<DownloadEntry> vis = downloadsForTab(gDownloadsTab);
	if (idx < 0 || idx >= (int)vis.size()) return;
	DownloadEntry e = vis[idx];
	bool active = e.state == DownloadState::Queued || e.state == DownloadState::Resolving ||
	              e.state == DownloadState::Downloading;
	gDl.remove(e.videoId);
	syncDownloadList();
	int n = downloadVisibleCountForTab(gDownloadsTab);
	if (n > 0)
	{
		gDownloadsSel = std::max(0, std::min(n - 1, idx));
		clampListTop(gDownloadsTop, gDownloadsSel, n, DOWNLOADS_VISIBLE);
	}
	else
	{
		gDownloadsSel = 0;
		resetListScroll(gDownloadsTop, gDownloadsScroll);
	}
	gBottomDirty = true;
	btLog("dl: %s %s", active ? "cancel" : "delete", e.videoId.c_str());
}

static void drawDownloadProgress(int x, int y, int w, int h, int pct, bool indeterminate, long long now)
{
	fillRoundRect(x, y, w, h, h / 2, C_PANEL2);
	if (indeterminate)
	{
		int seg = std::max(18, w / 4);
		int span = std::max(1, w - seg);
		int pos = (int)((now / 6) % (long long)(span * 2));
		if (pos > span) pos = span * 2 - pos;
		fillRoundRect(x + pos, y, seg, h, h / 2, C_ACCENT);
	}
	else
	{
		pct = std::max(0, std::min(100, pct));
		int fw = (int)lround(w * pct / 100.0);
		if (fw > 0) fillRoundRect(x, y, std::max(h, fw), h, h / 2, C_ACCENT);
	}
}

static std::string downloadErrorText(const std::string& err)
{
	std::string low;
	low.reserve(err.size());
	for (char c : err)
		low += (char)((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
	if (low.find("unavailable") != std::string::npos) return "Video unavailable";
	if (low.find("private video") != std::string::npos) return "Private video";
	if (low.find("live streams") != std::string::npos || low.find("live videos") != std::string::npos ||
	    low.find("upcoming") != std::string::npos)
		return "Live streams can't be saved";
	if (low.find("too large") != std::string::npos) return "File is too large to save";
	if (low.find("free space") != std::string::npos) return "Not enough free storage";
	if (low.find("audio-only") != std::string::npos) return "No audio-only stream found";
	if (low.find("no downloadable") != std::string::npos) return "No downloadable streams found";
	if (low.find("timed out") != std::string::npos || low.find("timeout") != std::string::npos) return "Video lookup timed out";
	if (low.find("403") != std::string::npos || low.find("410") != std::string::npos || low.find("restricted") != std::string::npos)
		return "Video is restricted";
	if (low.find("network") != std::string::npos || low.find("download error") != std::string::npos ||
	    low.find("connect") != std::string::npos)
		return "Network error";
	if (low.find("cancelled") != std::string::npos) return "Download cancelled";
	if (low.find("could not resolve") != std::string::npos || low.find("extractor failed") != std::string::npos)
		return "Could not resolve video";
	return "Download failed";
}

static void drawDownloadRow(const DownloadEntry& e, int idx, int rowY, bool selected, long long now)
{
	const int rowX = searchui::kRowX, rowW = searchui::kRowW, rowH = searchui::kRowH;
	if (selected)
	{
		drawSettingsFocusHalo(rowX, rowY, rowW, rowH, searchui::kRowRadius);
		fillSpecRoundRect(rowX, rowY, rowW, rowH, searchui::kRowRadius, C_SEARCH_SURFACE);
	}
	int thumbX = searchui::kThumbX;
	int thumbY = rowY + (rowH - searchui::kThumbH) / 2;
	SDL_Color thumbBg = selected ? C_SEARCH_SURFACE : C_SEARCH_BG;
	SDL_Texture* tex = nullptr;
	if (btValidVideoId(e.videoId))
	{
		gThumbs.ensureSmall(e.videoId);
		tex = gThumbs.smallTexture(e.videoId, gRen);
	}
	if (tex)
	{
		SDL_Rect tr = specRect(thumbX, thumbY, searchui::kThumbW, searchui::kThumbH);
		int rad = std::max(1, PX(searchui::kThumbRadius));
		drawTextureAspectFillRoundedAA(tex, tr.x, tr.y, tr.w, tr.h, rad, thumbBg);
	}
	else
	{
		fillSpecRoundRect(thumbX, thumbY, searchui::kThumbW, searchui::kThumbH, searchui::kThumbRadius, C_SEARCH_KEY);
		drawSpecIconCentered(e.kind == DownloadKind::Music ? IC_MUSIC : IC_DOWNLOAD,
		                     thumbX + searchui::kThumbW / 2, thumbY + searchui::kThumbH / 2, 42,
		                     C_SEARCH_SECONDARY);
	}
	if (!e.duration.empty()) drawVideoDurationBadgePx(e.duration, thumbX, thumbY);

	bool trashOnly = e.state == DownloadState::Done || e.state == DownloadState::Failed;
	const int btnW = trashOnly ? 72 : 132, btnH = 46, btnPad = 24;
	int btnX = rowX + rowW - btnPad - btnW;
	int btnY = rowY + (rowH - btnH) / 2;
	int textX = searchui::kRowTextX;
	int textW = std::max(120, btnX - 20 - textX);
	int maxTextLogical = PX(textW);

	std::string title = displayTitleFor(e.videoId, e.title.empty() ? e.videoId : e.title);
	auto wrapped = wrapText(gFSearchRowTitle, title, maxTextLogical);
	auto lines = searchui::clampTitleLines(std::move(wrapped), maxTextLogical,
	                                       [&](const std::string& t) { return textWidth(gFSearchRowTitle, t); });
	std::string meta;
	SDL_Color metaCol = C_SEARCH_SECONDARY;
	bool showBar = false, indeterminate = false;
	int barPct = 0;
	switch (e.state)
	{
	case DownloadState::Queued:
		meta = "Queued - waiting to start";
		showBar = true;
		indeterminate = true;
		break;
	case DownloadState::Resolving:
		meta = "Preparing - finding downloadable streams...";
		showBar = true;
		indeterminate = true;
		break;
	case DownloadState::Downloading:
		meta = (e.kind == DownloadKind::Music ? "Saving music " : "Saving ") + std::to_string(e.progress) + "%";
		if (e.bytesDone > 0 && e.totalBytes > e.bytesDone)
			meta += "  -  " + formatBytes(e.bytesDone) + " of " + formatBytes(e.totalBytes);
		else if (e.bytesDone > 0) meta += "  -  " + formatBytes(e.bytesDone);
		metaCol = C_ACCENT;
		showBar = true;
		barPct = e.progress;
		break;
	case DownloadState::Failed:
		meta = "Failed: " + downloadErrorText(e.error);
		metaCol = C_RED;
		break;
	case DownloadState::Done:
	default:
	{
		std::vector<std::string> parts;
		if (!e.channel.empty()) parts.push_back(e.channel);
		parts.push_back(e.kind == DownloadKind::Music ? "Music (M4A)" : (std::to_string(e.quality) + "p"));
		parts.push_back(formatBytes(e.bytes));
		meta = searchui::joinMetadata(parts);
		break;
	}
	}
	if (!meta.empty()) meta = fitHead(gFSearchRowMeta, meta, maxTextLogical);
	int lineH = PX(34);
	int metaH = meta.empty() ? 0 : PX(26);
	int barH = showBar ? PX(6) : 0;
	int barGap = showBar ? PX(4) : 0;
	int contentH = (int)lines.size() * lineH + metaH + barH + barGap;
	int top = PX(rowY) + (PX(rowH) - contentH) / 2;
	for (size_t i = 0; i < lines.size(); i++)
		drawText(gFSearchRowTitle, lines[i], PX(textX), top + (int)i * lineH, C_SEARCH_TEXT);
	if (!meta.empty())
		drawText(gFSearchRowMeta, meta, PX(textX), top + (int)lines.size() * lineH, metaCol);
	if (showBar)
		drawDownloadProgress(PX(textX), top + (int)lines.size() * lineH + metaH + barGap, PX(textW),
		                     std::max(2, barH), barPct, indeterminate, now);

	if (trashOnly)
	{
		fillSpecRoundRect(btnX, btnY, btnW, btnH, 23, C_PANEL2);
		drawSpecIconCentered(IC_DELETE, btnX + btnW / 2, btnY + btnH / 2, 28, C_RED);
	}
	else
	{
		fillSpecRoundRect(btnX, btnY, btnW, btnH, 14, C_PANEL2);
		std::string shown = fitHead(gFSearchRowMeta, "Cancel", PX(btnW - 16));
		drawSpecTextCenteredMid(gFSearchRowMeta, shown, btnX + btnW / 2, btnY + btnH / 2, C_ACCENT);
	}
	specHit(btnX, btnY, btnW, btnH, HA_DOWNLOAD_DELETE, idx);
}

static std::string downloadOptionSizeText(int idx)
{
	if (idx < 0 || idx >= DOWNLOAD_DIALOG_OPTIONS) return "";
	DownloadEntry cur = gDl.statusFor(gDetailItem.videoId);
	if (cur.videoId != gDetailItem.videoId) return "";
	bool music = idx == 3;
	int q = idx == 0 ? 360 : (idx == 1 ? 480 : 720);
	if (music) q = 0;
	if ((cur.kind == DownloadKind::Music) != music) return "";
	if (!music && cur.quality != q) return "";
	long long sz = cur.totalBytes > 0 ? cur.totalBytes : (cur.bytesDone > 0 ? cur.bytesDone : cur.bytes);
	return sz > 0 ? formatBytes(sz) : "";
}

static void drawDownloadDialog()
{
	if (!gDlDialogOpen) return;
	SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
	fillRect(0, 0, UI_W, UI_H, SDL_Color{0, 0, 0, 153});
	SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_NONE);
	specHit(0, 0, 1024, 768, HA_DL_BACKDROP);
	specHit(0, 220, 1024, 548, 0);
	fillSpecRoundRect(0, 220, 1024, 64, 32, C_P_SHEET);
	SDL_Rect body = specRect(0, 252, 1024, 516);
	fillRect(body.x, body.y, body.w, body.h, C_P_SHEET);

	drawSpecText(gFDetailsModalTitle, "Download", 32, 282, C_P_TEXT);
	drawSpecText(gFPlayerLabel, "Choose a format to start", 32, 320, C_P_SECONDARY);

	fillSpecRoundRect(812, 244, 180, 76, 20, C_P_SHEET_BTN);
	drawSpecTextCenteredMid(gFPlayerLabelBold, "Cancel", 882, 282, C_P_TEXT);
	drawBadgeAt(958, 282, "B");
	specHit(812, 244, 180, 76, HA_DL_CANCEL);

	static const char* const kLabels[DOWNLOAD_DIALOG_OPTIONS] = {"Video 360p", "Video 480p", "Video 720p", "Audio only"};
	if (DOWNLOAD_DIALOG_OPTIONS <= 0)
	{
		drawSpecTextCenteredMid(gFPlayerBody, "No download options available", 512, 480, C_P_SECONDARY);
		return;
	}
	int sel = std::max(0, std::min(DOWNLOAD_DIALOG_OPTIONS - 1, gDlDialogSel));
	detailsui::ModalWindow win = detailsui::modalWindow(DOWNLOAD_DIALOG_OPTIONS, sel, 4);
	for (int slot = 0; slot < win.visible; slot++)
	{
		int idx = win.top + slot;
		int y = 344 + slot * 102;
		bool focused = idx == sel;
		if (focused) fillSpecRoundBorder(32, y, 960, 90, 20, C_P_TEXT, C_D_ROW, 4);
		else fillSpecRoundRect(32, y, 960, 90, 20, C_D_ROW);
		int cy = y + 45;
		drawSpecIconCentered(idx == 3 ? IC_MUSIC : IC_VIDEO, 78, cy, 38, C_P_TEXT);
		std::string size = downloadOptionSizeText(idx);
		int contentRight = 964;
		if (focused)
		{
			drawBadgeAt(958, cy, "A");
			contentRight = 932;
		}
		if (!size.empty())
		{
			drawSpecTextRightMid(gFDetailsSize, size, contentRight, cy, C_P_SECONDARY);
			contentRight -= specTextWidthPx(gFDetailsSize, size) + 20;
		}
		int nameMaxPx = std::max(60, contentRight - 126);
		drawSpecTextLeftMid(gFPlayerValue, fitHead(gFPlayerValue, kLabels[idx], PX(nameMaxPx)), 126, cy, C_P_TEXT);
		specHit(32, y, 960, 90, HA_DL_OPTION, idx);
	}
}

static void drawDownloads()
{
	if (gKidsMode) return;
	gHits.clear();
	syncDownloadList();
	int totalV = 0, totalM = 0, activeCount = 0;
	long long used = 0;
	for (const auto& e : gDlItems)
	{
		if (e.kind == DownloadKind::Music) totalM++;
		else totalV++;
		if (e.state == DownloadState::Done) used += e.bytes;
		else if (e.state != DownloadState::Failed) activeCount++;
	}
	if (gDownloadsTab > 1) gDownloadsTab = 0;
	// Header + segmented two-tab control matching the Blocked channels & topics screen.
	drawSettingsBackButton(false, HA_NAV_BACK);
	drawSpecText(gFDetailsTitle, "Downloads", 144, 78, C_P_TEXT);
	drawSpecText(gFPlayerLabel, "Saved on this device for offline viewing", 144, 108, C_P_SECONDARY);
	std::string summary;
	if (activeCount > 0) summary += std::to_string(activeCount) + " active  -  ";
	summary += formatBytes(used) + " used  -  " + formatBytes(gDl.freeBytes()) + " free";
	drawSpecTextRight(gFPlayerLabel, fitHead(gFPlayerLabel, summary, PX(420)), 992, 78, C_P_SECONDARY);
	const int tabY = 122, tabH = 56;
	fillSpecRoundRect(32, tabY, 960, tabH, 28, C_P_PANEL);
	for (int i = 0; i < 2; i++)
	{
		bool active = gDownloadsTab == i;
		int tx = 36 + i * 480, tw = 472;
		if (active) fillSpecRoundRect(tx, tabY + 4, tw, tabH - 8, 24, C_P_YELLOW);
		std::string label = std::string(i == 0 ? "Videos" : "Music") + " (" +
		                    std::to_string(i == 0 ? totalV : totalM) + ")";
		drawSpecTextCenteredMid(active ? gFPlayerLabelBold : gFPlayerLabel, label, tx + tw / 2, tabY + tabH / 2,
		                        active ? C_P_DARK : C_P_SECONDARY);
		specHit(32 + i * 480, tabY, 480, tabH, HA_DOWNLOAD_TAB, i);
	}
	std::vector<DownloadEntry> vis = downloadsForTab(gDownloadsTab);
	if (vis.empty())
	{
		bool music = gDownloadsTab == 1;
		drawSettingsCardSpec(32, 192, 960, 242, 24, C_P_PANEL, false);
		fillSpecCircle(512, 270, 42, C_D_ROW);
		drawSpecIconCentered(music ? IC_MUSIC : IC_DOWNLOAD, 512, 270, 40, C_P_SECONDARY);
		drawSpecTextCentered(gFDetailsModalTitle, music ? "No music saved" : "No videos saved", 512, 354, C_P_TEXT);
		drawSpecTextCentered(gFPlayerLabel,
		                     music ? "Open a video's Details page, press R and choose Music only."
		                           : "Open a video's Details page, press R and choose a video quality.",
		                     512, 394, C_P_SECONDARY);
		drawHints({"D-pad: select   Left/Right: tabs   A/START: play offline   X: delete/cancel   B: back",
		           "L3: settings   Touch: tabs, rows, Delete, dock   SELECT: quit"});
		return;
	}
	int n = (int)vis.size();
	listscroll::Metrics dlMetrics = rowListMetrics(n, DOWNLOADS_VISIBLE, DOWNLOADS_ROWS_Y_PX);
	syncListScrollForDraw(gDownloadsTop, gDownloadsSel, gDownloadsScroll, dlMetrics);
	int clipTop = PX(DOWNLOADS_ROWS_Y_PX - 4);
	SDL_Rect listClip{0, clipTop, UI_W, DOCK_SPLIT_LOGICAL_Y - clipTop};
	SDL_RenderSetClipRect(gRen, &listClip);
	int listH = std::max(0, searchui::kDockY - DOWNLOADS_ROWS_Y_PX);
	if (listH > 0) specHit(searchui::kRowX, DOWNLOADS_ROWS_Y_PX, searchui::kRowW, listH, HA_LIST_DRAG, 0);
	long long now = btNowMs();
	int first = listscroll::firstDrawRow(gDownloadsScroll.offset, searchui::kRowPitch);
	for (int idx = first; idx < n; idx++)
	{
		int ry = listscroll::rowTop(idx, gDownloadsScroll.offset, dlMetrics);
		if (ry >= searchui::kDockY) break;
		int visTop = listscroll::visibleTop(ry, dlMetrics);
		int visH = listscroll::visibleHeight(ry, dlMetrics);
		if (visH <= 0) continue;
		specHit(searchui::kRowX, visTop, searchui::kRowW, visH, HA_CARD, idx);
		size_t hitsBefore = gHits.size();
		drawDownloadRow(vis[idx], idx, ry, idx == gDownloadsSel && gBrowseFocusVisible, now);
		// Clip the row's inner button hit to the part of the row that is actually on screen.
		SDL_Rect rowClip = specRect(searchui::kRowX, visTop, searchui::kRowW, visH);
		for (size_t hi = hitsBefore; hi < gHits.size(); hi++)
		{
			SDL_Rect& h = gHits[hi].r;
			int x0 = std::max(h.x, rowClip.x), y0 = std::max(h.y, rowClip.y);
			int x1 = std::min(h.x + h.w, rowClip.x + rowClip.w);
			int y1 = std::min(h.y + h.h, rowClip.y + rowClip.h);
			h = SDL_Rect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
		}
	}
	SDL_RenderSetClipRect(gRen, nullptr);
	const DownloadEntry& sel = vis[gDownloadsSel];
	std::string h1;
	if (sel.state == DownloadState::Done)
		h1 = sel.kind == DownloadKind::Music
		         ? "D-pad: select   L/R: tabs   A/START: play music   X: delete   B: back"
		         : "D-pad: select   L/R: tabs   A/START: play offline   X: delete   B: back";
	else if (sel.state == DownloadState::Failed) h1 = "D-pad: select   L/R: tabs   A/START: retry   X: remove   B: back";
	else h1 = "D-pad: select   L/R: tabs   X: cancel download   B: back";
	drawHints({h1, "L3: settings   Touch: tabs, rows, Delete, dock   SELECT: quit"});
}

static void drawImport()
{
	gHits.clear();
	drawTopBar("Import from YouTube", false);
	drawText(gFSmall, fitHead(gFSmall, "Import subscriptions & watch history without signing in.", 604), 14, 47, C_DIM);
	std::string phase = gProfile.importPhase();
	std::string url = gProfile.importUrl();
	std::string msg = gProfile.importMessage();
	long long now = btNowMs();
	bool has = gProfile.hasData();
	fillRoundBorder(12, 66, 616, 76, 14, url.empty() ? C_PANEL2 : C_P_TEXT, C_PANEL);
	if (url.empty())
	{
		std::string line = phase == "starting" ? "Starting local upload page..." : (msg.empty() ? "Preparing upload page..." : msg);
		drawTextCentered(gFMed, fitHead(gFMed, line, 580), 320, 92, phase == "error" ? C_RED : C_ACCENT);
	}
	else
	{
		drawTextCentered(gFSmall, "On your phone or PC (same Wi-Fi), open:", 320, 73, C_DIM);
		drawTextCentered(gFBig, fitHead(gFBig, url, 580), 320, 100, C_ACCENT);
	}
	drawText(gFSmall, fitHead(gFSmall, "1. takeout.google.com > YouTube and YouTube Music.", 604), 14, 152, C_TEXT);
	drawText(gFSmall, fitHead(gFSmall, "2. All YouTube data included > Deselect all > tick History + Subscriptions.", 604), 14, 171, C_TEXT);
	drawText(gFSmall, fitHead(gFSmall, "3. Next step > Multiple formats: History = JSON (or HTML) > Create export.", 604), 14, 190, C_TEXT);
	drawText(gFSmall, fitHead(gFSmall, "4. Download ZIP and upload above (or subscriptions.csv / watch-history.json).", 604), 14, 209, C_DIM);
	if (phase == "parsing")
		drawTextCentered(gFMed, fitHead(gFMed, msg.empty() ? "Parsing uploaded file..." : msg, 600), 320, 240, C_ACCENT);
	else if (phase == "error" && !url.empty())
	{
		auto el = wrapText(gFSmall, msg, 600);
		for (size_t i = 0; i < el.size() && i < 2; i++)
			drawTextCentered(gFSmall, el[i], 320, 232 + (int)i * 18, C_RED);
	}
	else if (!gProfile.lastImportMessage().empty())
		drawTextCentered(gFMed, fitHead(gFMed, gProfile.lastImportMessage(), 600), 320, 240, C_ACCENT);
	else
		drawTextCentered(gFSmall, "Waiting for your Takeout upload...", 320, 240, C_DIM);
	if (!gImportNotice.empty() && now < gImportNoticeUntil)
		drawTextCentered(gFSmall, fitHead(gFSmall, gImportNotice, 600), 320, 262, C_ACCENT);
	char buf[160];
	snprintf(buf, sizeof buf, "Saved locally: %zu subscriptions, %zu history items", gProfile.subsCount(),
	         gProfile.historyCount());
	drawTextCentered(gFSmall, buf, 320, 282, C_TEXT);
	std::string rline;
	SDL_Color rc = C_DIM;
	if (!has)
		rline = "Import data to enable For You recommendations";
	else if (gProfile.recBuilding())
	{
		rline = "Building For You recommendations...";
		rc = C_ACCENT;
	}
	else if (!gProfile.recError().empty())
	{
		rline = "For You: " + gProfile.recError();
		rc = C_RED;
	}
	else if (gProfile.recCount() > 0)
	{
		size_t topicsN = gLocalHomeTopics.size();
		if (topicsN > 0)
			snprintf(buf, sizeof buf, "For You ready: %zu videos + %zu personal topics", gProfile.recCount(), topicsN);
		else
			snprintf(buf, sizeof buf, "For You ready: %zu recommended videos", gProfile.recCount());
		rline = buf;
		rc = C_ACCENT;
	}
	else
		rline = "For You not built yet - press Rebuild For You";
	drawTextCentered(gFSmall, fitHead(gFSmall, rline, 600), 320, 302, rc);
	bool confirmClear = gImportClearConfirmUntil && now < gImportClearConfirmUntil;
	drawButton(12, 330, 196, 38, "Rebuild For You", has ? C_PANEL2 : C_PANEL, has ? C_TEXT : C_DIM,
	           (has && !gProfile.recBuilding()) ? C_P_TEXT : C_PANEL2, gFSmall, HA_IMPORT_REBUILD);
	drawButton(218, 330, 196, 38, confirmClear ? "Tap again to clear" : "Clear imported data", C_PANEL2,
	           has ? C_RED : C_DIM, confirmClear ? C_RED : C_PANEL2, gFSmall, HA_IMPORT_CLEAR);
	drawButton(426, 330, 202, 38, "Back (B)", C_PANEL2, C_TEXT, C_PANEL2, gFMed, HA_IMPORT_BACK);
	if (url.empty() && (phase == "error" || phase == "idle"))
		drawButton(190, 376, 260, 34, "Retry upload page", C_ACCENT_BG, C_ACCENT, C_P_TEXT, gFSmall, HA_IMPORT_RETRY);
	drawHints({"B: back   Y: rebuild For You   Import is local to this device", "Touch: Rebuild, Clear, Back, dock   SELECT: quit"});
}

static void drawEnded()
{
	gHits.clear();
	drawPlainHeader("Finished");
	std::string title = gMedia.title.empty() ? gMedia.videoId : gMedia.title;
	auto tl = wrapText(gFBig, title, 600);
	for (size_t i = 0; i < tl.size() && i < 2; i++)
		drawText(gFBig, tl[i], 16, 50 + (int)i * 23, C_TEXT);
	drawTextCentered(gFBig, "Playback finished", 320, 126, C_ACCENT);
	drawButton(74, 200, 230, 64, "Replay (A)", C_ACCENT_BG, C_ACCENT, C_P_TEXT, gFMed, HA_REPLAY);
	bool backToIdleUrl = gPlaybackReturn == ST_IDLE || gPlaybackReturn == ST_SB_SETTINGS;
	std::string backLabel = gOfflinePlayback ? "Back to Downloads (B)" : (backToIdleUrl ? "Edit URL (B)" : "Back (B)");
	drawButton(336, 200, 230, 64, backLabel, C_PANEL2, C_TEXT, C_PANEL2, gFMed, HA_EDIT);
	if (gOfflinePlayback) drawHints({"A: replay   B: back to Downloads   SELECT: quit"});
	else if (backToIdleUrl) drawHints({"A: replay   B: edit URL   SELECT: quit"});
	else drawHints({"A: replay   B: back to browsing   SELECT: quit"});
}

static void drawError()
{
	gHits.clear();
	drawPlainHeader("Error");
	drawTextCentered(gFBig, "Could not play that video", 320, 54, C_RED);
	auto lines = wrapText(gFMed, gErrorMsg, 600);
	int y = 96;
	for (size_t i = 0; i < lines.size() && i < 8; i++)
	{
		drawText(gFMed, lines[i], 20, y, C_TEXT);
		y += 21;
	}
	if (gOfflinePlayback)
		drawText(gFSmall, "Saved file: " + fitHead(gFSmall, gMedia.videoId, 540), 20, 290, C_DIM);
	else
		drawText(gFSmall, "URL: " + fitHead(gFSmall, gUrlText, 560), 20, 290, C_DIM);
	drawButton(74, 324, 230, 58, "Retry (Y)", C_ACCENT_BG, C_ACCENT, C_P_TEXT, gFMed, HA_RETRY);
	bool editUrl = gPlaybackReturn == ST_IDLE || gPlaybackReturn == ST_SB_SETTINGS;
	std::string backLabel = gOfflinePlayback ? "Back to Downloads (B)" : (editUrl ? "Edit URL (B)" : "Back (B)");
	drawButton(336, 324, 230, 58, backLabel, C_PANEL2, C_TEXT, C_PANEL2, gFMed, HA_EDIT);
	if (gOfflinePlayback) drawHints({"Y / START: retry   B: back to Downloads   SELECT: quit"});
	else drawHints({editUrl ? "Y / START: retry   B: edit URL   SELECT: quit" : "Y / START: retry   B: back to browsing   SELECT: quit"});
}

static int dockActiveForState()
{
	if (gState == ST_HOME) return 0;
	if (gState == ST_SUBS || gState == ST_CHANNELS) return 2;
	if (gState == ST_YOU || gState == ST_HISTORY || gState == ST_LIBRARY || gState == ST_PLAYLIST || gState == ST_DOWNLOADS ||
	    gState == ST_IMPORT)
		return 3;
	return -1;
}

// ---------- Shorts mode: portrait 480x640 UI rendered rotated onto the bottom panel ----------
static const int SHORTS_W = 480, SHORTS_H = 640;

// ---------- Shorts swapped screens: mpv FBO capture for the bottom video panel ----------
namespace {
typedef unsigned int SglUint;
typedef int SglInt;
typedef int SglSizei;
typedef void (*PFN_SglGenTextures)(SglSizei, SglUint*);
typedef void (*PFN_SglDeleteTextures)(SglSizei, const SglUint*);
typedef void (*PFN_SglBindTexture)(SglUint, SglUint);
typedef void (*PFN_SglTexParameteri)(SglUint, SglUint, SglInt);
typedef void (*PFN_SglTexImage2D)(SglUint, SglInt, SglInt, SglSizei, SglSizei, SglInt, SglUint, SglUint, const void*);
typedef void (*PFN_SglGenFramebuffers)(SglSizei, SglUint*);
typedef void (*PFN_SglDeleteFramebuffers)(SglSizei, const SglUint*);
typedef void (*PFN_SglBindFramebuffer)(SglUint, SglUint);
typedef void (*PFN_SglFramebufferTexture2D)(SglUint, SglUint, SglUint, SglUint, SglInt);
typedef SglUint (*PFN_SglCheckFramebufferStatus)(SglUint);
typedef void (*PFN_SglReadPixels)(SglInt, SglInt, SglSizei, SglSizei, SglUint, SglUint, void*);
static PFN_SglGenTextures p_sglGenTextures = nullptr;
static PFN_SglDeleteTextures p_sglDeleteTextures = nullptr;
static PFN_SglBindTexture p_sglBindTexture = nullptr;
static PFN_SglTexParameteri p_sglTexParameteri = nullptr;
static PFN_SglTexImage2D p_sglTexImage2D = nullptr;
static PFN_SglGenFramebuffers p_sglGenFramebuffers = nullptr;
static PFN_SglDeleteFramebuffers p_sglDeleteFramebuffers = nullptr;
static PFN_SglBindFramebuffer p_sglBindFramebuffer = nullptr;
static PFN_SglFramebufferTexture2D p_sglFramebufferTexture2D = nullptr;
static PFN_SglCheckFramebufferStatus p_sglCheckFramebufferStatus = nullptr;
static PFN_SglReadPixels p_sglReadPixels = nullptr;
static bool gSglLoaded = false, gSglOk = false;
const unsigned int SGL_TEXTURE_2D = 0x0DE1, SGL_RGBA = 0x1908, SGL_UNSIGNED_BYTE = 0x1401;
const unsigned int SGL_TEXTURE_MIN_FILTER = 0x2801, SGL_TEXTURE_MAG_FILTER = 0x2800, SGL_LINEAR = 0x2601;
const unsigned int SGL_TEXTURE_WRAP_S = 0x2802, SGL_TEXTURE_WRAP_T = 0x2803, SGL_CLAMP_TO_EDGE = 0x812F;
const unsigned int SGL_FRAMEBUFFER = 0x8D40, SGL_COLOR_ATTACHMENT0 = 0x8CE0, SGL_FRAMEBUFFER_COMPLETE = 0x8CD5;

template <typename T>
bool loadSgl(T& fn, const char* name)
{
	fn = (T)SDL_GL_GetProcAddress(name);
	if (!fn) btLog("shorts: missing GL symbol %s", name);
	return fn != nullptr;
}

bool shortsGlLoad()
{
	if (gSglLoaded) return gSglOk;
	gSglLoaded = true;
	bool ok = true;
	ok &= loadSgl(p_sglGenTextures, "glGenTextures");
	ok &= loadSgl(p_sglDeleteTextures, "glDeleteTextures");
	ok &= loadSgl(p_sglBindTexture, "glBindTexture");
	ok &= loadSgl(p_sglTexParameteri, "glTexParameteri");
	ok &= loadSgl(p_sglTexImage2D, "glTexImage2D");
	ok &= loadSgl(p_sglGenFramebuffers, "glGenFramebuffers");
	ok &= loadSgl(p_sglDeleteFramebuffers, "glDeleteFramebuffers");
	ok &= loadSgl(p_sglBindFramebuffer, "glBindFramebuffer");
	ok &= loadSgl(p_sglFramebufferTexture2D, "glFramebufferTexture2D");
	ok &= loadSgl(p_sglCheckFramebufferStatus, "glCheckFramebufferStatus");
	ok &= loadSgl(p_sglReadPixels, "glReadPixels");
	gSglOk = ok;
	return ok;
}
} // namespace

static void shortsGlCleanup()
{
	if (!gSglOk) return;
	if (!gTop || !gGl) return;
	SDL_GL_MakeCurrent(gTop, gGl);
	if (p_sglDeleteFramebuffers && gShortsVidFbo) p_sglDeleteFramebuffers(1, &gShortsVidFbo);
	if (p_sglDeleteTextures && gShortsVidGlTex) p_sglDeleteTextures(1, &gShortsVidGlTex);
	gShortsVidFbo = 0;
	gShortsVidGlTex = 0;
	gShortsVidW = gShortsVidH = 0;
}

static void shortsSwapCleanup()
{
	shortsGlCleanup();
	if (gRen)
	{
		if (gShortsOverlayTarget) SDL_DestroyTexture(gShortsOverlayTarget);
		if (gShortsTopUiTarget) SDL_DestroyTexture(gShortsTopUiTarget);
		if (gShortsLandscapeTarget) SDL_DestroyTexture(gShortsLandscapeTarget);
		if (gShortsVideoTex) SDL_DestroyTexture(gShortsVideoTex);
	}
	gShortsOverlayTarget = nullptr;
	gShortsTopUiTarget = nullptr;
	gShortsLandscapeTarget = nullptr;
	gShortsVideoTex = nullptr;
	gShortsOverlayW = gShortsOverlayH = 0;
	gShortsTopUiW = gShortsTopUiH = 0;
	gShortsLandscapeW = gShortsLandscapeH = 0;
	gShortsVideoFrameValid = false;
	gShortsVideoTexId.clear();
	gShortsTopUiDirty = true;
	gShortsBottomOverlayDirty = true;
	gShortsTopOverlayDirty = true;
	gShortsSeenOverlayKey = 0;
}

static bool shortsEnsureSwapTargets()
{
	if (!gRen) return false;
	int portraitW = std::max(1, (int)lround(SHORTS_W * gUiScale));
	int portraitH = std::max(1, (int)lround(SHORTS_H * gUiScale));
	if (!gShortsOverlayTarget || gShortsOverlayW != portraitW || gShortsOverlayH != portraitH)
	{
		if (gShortsOverlayTarget) SDL_DestroyTexture(gShortsOverlayTarget);
		gShortsOverlayTarget = SDL_CreateTexture(gRen, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, portraitW,
		                                        portraitH);
		if (!gShortsOverlayTarget)
		{
			btLog("shorts: overlay target failed: %s", SDL_GetError());
			return false;
		}
		SDL_SetTextureBlendMode(gShortsOverlayTarget, SDL_BLENDMODE_BLEND);
		gShortsOverlayW = portraitW;
		gShortsOverlayH = portraitH;
		gShortsBottomOverlayDirty = true;
	}
	if (!gShortsTopUiTarget || gShortsTopUiW != portraitW || gShortsTopUiH != portraitH)
	{
		if (gShortsTopUiTarget) SDL_DestroyTexture(gShortsTopUiTarget);
		gShortsTopUiTarget = SDL_CreateTexture(gRen, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, portraitW, portraitH);
		if (!gShortsTopUiTarget)
		{
			btLog("shorts: top UI target failed: %s", SDL_GetError());
			return false;
		}
		SDL_SetTextureBlendMode(gShortsTopUiTarget, SDL_BLENDMODE_NONE);
		gShortsTopUiW = portraitW;
		gShortsTopUiH = portraitH;
		gShortsTopUiDirty = true;
	}
	int dw = 0, dh = 0;
	if (gTop) SDL_GL_GetDrawableSize(gTop, &dw, &dh);
	if (dw <= 0 || dh <= 0) { dw = 1024; dh = 768; }
	if (!gShortsLandscapeTarget || gShortsLandscapeW != dw || gShortsLandscapeH != dh)
	{
		if (gShortsLandscapeTarget) SDL_DestroyTexture(gShortsLandscapeTarget);
		gShortsLandscapeTarget = SDL_CreateTexture(gRen, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, dw, dh);
		if (!gShortsLandscapeTarget)
		{
			btLog("shorts: landscape target failed: %s", SDL_GetError());
			return false;
		}
		SDL_SetTextureBlendMode(gShortsLandscapeTarget, SDL_BLENDMODE_NONE);
		gShortsLandscapeW = dw;
		gShortsLandscapeH = dh;
	}
	return true;
}

static bool shortsEnsureVideoTexture()
{
	if (!gRen) return false;
	if (!gShortsVideoTex)
	{
		gShortsVideoTex = SDL_CreateTexture(gRen, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, SHORTS_W, SHORTS_H);
		if (!gShortsVideoTex)
		{
			btLog("shorts: video texture failed: %s", SDL_GetError());
			return false;
		}
		SDL_SetTextureBlendMode(gShortsVideoTex, SDL_BLENDMODE_NONE);
	}
	return true;
}

static bool shortsEnsureVideoFbo()
{
	if (gShortsVidFbo && gShortsVidGlTex && gShortsVidW == SHORTS_W && gShortsVidH == SHORTS_H) return true;
	if (!gTop || !gGl || !shortsGlLoad()) return false;
	SDL_GL_MakeCurrent(gTop, gGl);
	shortsGlCleanup();
	p_sglGenTextures(1, &gShortsVidGlTex);
	p_sglBindTexture(SGL_TEXTURE_2D, gShortsVidGlTex);
	p_sglTexParameteri(SGL_TEXTURE_2D, SGL_TEXTURE_MIN_FILTER, SGL_LINEAR);
	p_sglTexParameteri(SGL_TEXTURE_2D, SGL_TEXTURE_MAG_FILTER, SGL_LINEAR);
	p_sglTexParameteri(SGL_TEXTURE_2D, SGL_TEXTURE_WRAP_S, SGL_CLAMP_TO_EDGE);
	p_sglTexParameteri(SGL_TEXTURE_2D, SGL_TEXTURE_WRAP_T, SGL_CLAMP_TO_EDGE);
	p_sglTexImage2D(SGL_TEXTURE_2D, 0, SGL_RGBA, SHORTS_W, SHORTS_H, 0, SGL_RGBA, SGL_UNSIGNED_BYTE, nullptr);
	p_sglGenFramebuffers(1, &gShortsVidFbo);
	p_sglBindFramebuffer(SGL_FRAMEBUFFER, gShortsVidFbo);
	p_sglFramebufferTexture2D(SGL_FRAMEBUFFER, SGL_COLOR_ATTACHMENT0, SGL_TEXTURE_2D, gShortsVidGlTex, 0);
	SglUint status = p_sglCheckFramebufferStatus(SGL_FRAMEBUFFER);
	p_sglBindFramebuffer(SGL_FRAMEBUFFER, 0);
	if (status != SGL_FRAMEBUFFER_COMPLETE)
	{
		btLog("shorts: video FBO incomplete status=0x%x", status);
		shortsGlCleanup();
		return false;
	}
	gShortsVidW = SHORTS_W;
	gShortsVidH = SHORTS_H;
	gShortsVidPixels.assign((size_t)SHORTS_W * SHORTS_H * 4, 0);
	return true;
}

static bool shortsCaptureVideoFrame(bool block)
{
	if (!gShortsMode || !gShortsVideoOnBottom || !gTop || !gGl) return false;
	if (!shortsEnsureVideoFbo() || !shortsEnsureVideoTexture()) return false;
	SDL_GL_MakeCurrent(gTop, gGl);
	p_sglBindFramebuffer(SGL_FRAMEBUFFER, gShortsVidFbo);
	int rc = gPlayer.renderFrameToFbo(gShortsVidFbo, SHORTS_W, SHORTS_H, block);
	p_sglBindFramebuffer(SGL_FRAMEBUFFER, gShortsVidFbo);
	if (rc >= 0)
		p_sglReadPixels(0, 0, SHORTS_W, SHORTS_H, SGL_RGBA, SGL_UNSIGNED_BYTE, gShortsVidPixels.data());
	p_sglBindFramebuffer(SGL_FRAMEBUFFER, 0);
	if (rc < 0) return false;
	size_t stride = (size_t)SHORTS_W * 4;
	gShortsVidRows.resize(gShortsVidPixels.size());
	for (int row = 0; row < SHORTS_H; row++)
		memcpy(gShortsVidRows.data() + (size_t)row * stride,
		       gShortsVidPixels.data() + (size_t)(SHORTS_H - 1 - row) * stride, stride);
	if (SDL_UpdateTexture(gShortsVideoTex, nullptr, gShortsVidRows.data(), (int)stride) != 0)
	{
		btLog("shorts: video texture update failed: %s", SDL_GetError());
		return false;
	}
	gShortsVideoFrameValid = true;
	gShortsVideoTexId = gMedia.videoId;
	gPlayer.reportSwap();
	return true;
}

static bool shortsEnsureTarget()
{
	if (gShortsTarget) return true;
	if (!gRen || !SDL_RenderTargetSupported(gRen))
	{
		btLog("shorts: renderer does not support target textures");
		return false;
	}
	gShortsTargetW = std::max(1, (int)lround(480.0 * gUiScale));
	gShortsTargetH = std::max(1, (int)lround(640.0 * gUiScale));
	gShortsTarget = SDL_CreateTexture(gRen, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, gShortsTargetW,
	                                  gShortsTargetH);
	if (!gShortsTarget)
	{
		btLog("shorts: portrait target texture failed: %s", SDL_GetError());
		return false;
	}
	SDL_SetTextureBlendMode(gShortsTarget, SDL_BLENDMODE_NONE);
	return true;
}

// ---------- Shorts mode: portrait 480x640 UI rendered rotated onto a panel ----------
static bool shortsCurrentLoading()
{
	if (!gShortError.empty()) return false;
	return gShortsResolving || !gMediaLoaded || gPlayer.buffering();
}

static bool shortsVideoErrorShowing() { return !gShortItems.empty() && !gShortError.empty(); }
static bool shortsFeedErrorShowing() { return gShortItems.empty() && gShortFeedFailed; }

static void shortsDrawSpinner(int cx, int cy, int size, SDL_Color col, long long nowMs)
{
	int phase = (int)((nowMs / 80) % 12);
	drawSpinnerAA(cx, cy, size, col, phase);
}

static int shortsKeyWidth(const std::string& key)
{
	return std::max(shortsui::kKeyH, textWidth(gFShortsKey, key) + shortsui::kKeyPadX * 2);
}

static void shortsDrawKeyHint(const std::string& key, int x, int cy, SDL_Color fg, SDL_Color bg)
{
	int w = shortsKeyWidth(key);
	int h = shortsui::kKeyH;
	int th = textHeight(gFShortsKey);
	fillRoundBorder(x, cy - h / 2, w, h, h / 2, fg, bg);
	drawText(gFShortsKey, key, x + (w - textWidth(gFShortsKey, key)) / 2, cy - th / 2, fg);
}

static int shortsCompactButtonWidth(const std::string& label, const std::string& key, int iconW)
{
	int pad = shortsui::kHeaderButtonPadX;
	return pad * 2 + iconW + shortsui::kKeyGap + textWidth(gFShortsLabel, label) + shortsui::kKeyGap + shortsKeyWidth(key);
}

static void shortsDrawHeaderButton(int x, int y, int w, int h, BtIcon icon, const std::string& label,
                                   const std::string& key, int action, bool touch)
{
	if (touch) fillRoundBorder(x, y, w, h, shortsui::kHeaderButtonRadius, S_BUTTON, S_BUTTON);
	int iw = shortsui::kSmallIconSize;
	int gap = shortsui::kKeyGap;
	int lw = textWidth(gFShortsLabel, label);
	int kw = shortsKeyWidth(key);
	int total = iw + gap + lw + gap + kw;
	int cx = x + (w - total) / 2;
	int cy = y + h / 2;
	drawIcon(icon, cx, cy - iw / 2, iw, S_TEXT);
	drawText(gFShortsLabel, label, cx + iw + gap, cy - textHeight(gFShortsLabel) / 2, S_TEXT);
	shortsDrawKeyHint(key, cx + iw + gap + lw + gap, cy, S_TEXT, touch ? S_BUTTON : S_BG);
	addHit(x, y, w, h, action);
}

static void shortsDrawRightHeaderButtons(bool showSwap, bool showHome, bool touch)
{
	int right = shortsui::kPanelW - shortsui::kPadX;
	if (showHome)
	{
		int w = shortsCompactButtonWidth(shortsui::kHome, "B", shortsui::kSmallIconSize);
		right -= w;
		shortsDrawHeaderButton(right, shortsui::kHeaderButtonY, w, shortsui::kHeaderButtonH, IC_TABLER_HOME,
		                       shortsui::kHome, "B", HA_SHORTS_HOME, touch);
	}
	if (showSwap)
	{
		int w = shortsCompactButtonWidth(shortsui::kSwap, "L3", shortsui::kSmallIconSize);
		right -= shortsui::kHeaderButtonGap + w;
		shortsDrawHeaderButton(right, shortsui::kHeaderButtonY, w, shortsui::kHeaderButtonH, IC_TABLER_SWAP,
		                       shortsui::kSwap, "L3", HA_SHORTS_SWAP, touch);
	}
}

static void shortsDrawHeader(const char* title, bool withLogo, bool showSwap, bool showHome, bool touch)
{
	int th = textHeight(gFShortsHeader);
	if (withLogo)
	{
		drawLogoBadge(shortsui::kLogoX, shortsui::kLogoY, shortsui::kLogoW, shortsui::kLogoH);
		drawText(gFShortsHeader, title, shortsui::kLogoTitleX, (shortsui::kHeaderH - th) / 2, S_TEXT);
	}
	else
	{
		drawText(gFShortsHeader, title, shortsui::kPadX, (shortsui::kHeaderH - th) / 2, S_TEXT);
	}
	shortsDrawRightHeaderButtons(showSwap, showHome, touch);
}

// Shared error block used by feed, comments and current-video failures. The copy is fixed mockup text;
// raw network/player errors are only written to the log.
static void shortsDrawErrorBlock(const char* title, int action, bool touch, int areaTop, int areaBottom, SDL_Color flatBg)
{
	int titleH = textHeight(gFShortsErrorTitle);
	int bodyH = textHeight(gFShortsBody);
	int btnH = 54;
	std::string label = shortsui::kRetry;
	int labelW = textWidth(gFShortsButton, label);
	int keyW = shortsKeyWidth("A");
	int gap = shortsui::kKeyGap;
	int pad = 35;
	int btnW = pad * 2 + labelW + gap + keyW;
	int gapTitleBody = 8;
	int gapBodyButton = 14;
	int total = titleH + gapTitleBody + bodyH + gapBodyButton + btnH;
	int top = areaTop + (areaBottom - areaTop - total) / 2;
	if (top < areaTop) top = areaTop;
	drawTextCentered(gFShortsErrorTitle, title, shortsui::kPanelW / 2, top, S_TEXT);
	drawTextCentered(gFShortsBody, shortsui::kErrorBody, shortsui::kPanelW / 2, top + titleH + gapTitleBody, S_SECONDARY);
	int bx = (shortsui::kPanelW - btnW) / 2;
	int by = top + titleH + gapTitleBody + bodyH + gapBodyButton;
	if (touch) fillRoundBorder(bx, by, btnW, btnH, shortsui::kButtonRadius, S_ACCENT, S_ACCENT);
	SDL_Color fg = touch ? S_ON_ACCENT : S_ACCENT;
	int groupW = labelW + gap + keyW;
	int gx = bx + (btnW - groupW) / 2;
	int cy = by + btnH / 2;
	drawText(gFShortsButton, label, gx, cy - textHeight(gFShortsButton) / 2, fg);
	shortsDrawKeyHint("A", gx + labelW + gap, cy, fg, touch ? S_ACCENT : flatBg);
	if (action) addHit(bx, by, btnW, btnH, action);
}

static bool shortsOverlaySpinnerVisible()
{
	if (gShortItems.empty()) return !gShortFeedFailed;
	if (!gShortError.empty()) return false;
	if (gShortsCommentsOpen) return false;
	return shortsCurrentLoading();
}

static bool shortsVideoOverlayVisible()
{
	if (gShortItems.empty()) return true;
	if (!gShortError.empty()) return true;
	if (gShortsCommentsOpen) return false;
	return shortsCurrentLoading() || gPlayer.paused();
}

static bool shortsAnySpinnerVisible()
{
	if (gShortItems.empty()) return !gShortFeedFailed;
	if (gShortsCommentsOpen)
	{
		if (gShortIndex < 0 || gShortIndex >= (int)gShortItems.size()) return false;
		ShortCommentsSnapshot cs = gShortsComments.snapshot(gShortItems[gShortIndex].videoId);
		return (cs.state == ShortCommentsState::None || cs.state == ShortCommentsState::Loading) && cs.comments.empty();
	}
	if (!gShortError.empty()) return false;
	return shortsCurrentLoading();
}

// Video-panel controls/overlays. Drawn directly over the video (bottom panel) or into a transparent
// target for the top panel. The video remains clean while playing and while comments are open.
static void shortsDrawVideoOverlayUI(bool touch, long long nowMs)
{
	if (gShortItems.empty())
	{
		if (gShortFeedFailed)
		{
			shortsDrawErrorBlock(shortsui::kFeedErrorTitle, HA_SHORTS_RETRY_FEED, touch, 0, shortsui::kPanelH, S_BLACK);
		}
		else
		{
			shortsDrawSpinner(shortsui::kPanelW / 2, shortsui::kPanelH / 2, 34, S_SECONDARY, nowMs);
		}
		return;
	}
	if (!gShortError.empty())
	{
		shortsDrawErrorBlock(shortsui::kVideoErrorTitle, HA_SHORTS_RETRY, touch, 0, shortsui::kPanelH, S_BLACK);
		return;
	}
	if (gShortsCommentsOpen) return;
	bool loading = shortsCurrentLoading();
	if (loading)
	{
		if (touch) shortsDrawRightHeaderButtons(true, true, true);
		shortsDrawSpinner(shortsui::kPanelW / 2, 305, 30, S_SECONDARY, nowMs);
		drawTextCentered(gFShortsBody, shortsui::kLoadingVideo, shortsui::kPanelW / 2, 329, S_SECONDARY);
		return;
	}
	if (gPlayer.paused())
	{
		if (touch) shortsDrawRightHeaderButtons(true, true, true);
		int cx = shortsui::kPanelW / 2, cy = shortsui::kPanelH / 2;
		int r = shortsui::kPausedCircle / 2;
		fillCircle(cx, cy, r, S_BG);
		drawIcon(IC_TABLER_PLAYER_PLAY, cx - 15, cy - 15, 30, S_TEXT);
	}
}

static void shortsDrawBottomOverlayUI()
{
	gHits.clear();
	shortsDrawVideoOverlayUI(true, btNowMs());
}

static void shortsDrawTallActionButton(int x, int y, int w, int h, BtIcon icon, int iconSize, const std::string& label,
                                       const std::string& key, bool accent, bool enabled, bool touch, int action)
{
	SDL_Color bg = !enabled ? S_DISABLED : (accent ? S_ACCENT : S_BUTTON);
	SDL_Color fg = !enabled ? S_DISABLED_TEXT : (accent ? (touch ? S_ON_ACCENT : S_ACCENT) : S_TEXT);
	if (touch) fillRoundBorder(x, y, w, h, shortsui::kButtonRadius, bg, bg);
	int cx = x + w / 2;
	int iconTop = y + (accent ? 20 : 23);
	drawIcon(icon, cx - iconSize / 2, iconTop, iconSize, fg);
	int cy = y + 79;
	std::string shown = fitHead(gFShortsButton, label, w - 18);
	int lw = textWidth(gFShortsButton, shown);
	int kw = key.empty() ? 0 : shortsKeyWidth(key);
	int total = lw + (key.empty() ? 0 : shortsui::kKeyGap + kw);
	int sx = cx - total / 2;
	drawText(gFShortsButton, shown, sx, cy - textHeight(gFShortsButton) / 2, fg);
	if (!key.empty())
		shortsDrawKeyHint(key, sx + lw + shortsui::kKeyGap, cy, fg, touch ? bg : S_BG);
	if (enabled) addHit(x, y, w, h, action);
}

static void shortsDrawCommentsButton(int x, int y, int w, int h, bool touch, int action)
{
	if (touch) fillRoundBorder(x, y, w, h, shortsui::kButtonRadius, S_BUTTON, S_BUTTON);
	int iw = 22;
	int lw = textWidth(gFShortsButton, shortsui::kComments);
	int kw = shortsKeyWidth("X");
	int gapIcon = 10;
	int gapKey = shortsui::kKeyGap;
	int total = iw + gapIcon + lw + gapKey + kw;
	int sx = x + (w - total) / 2;
	int cy = y + h / 2;
	drawIcon(IC_TABLER_MESSAGE, sx, cy - iw / 2, iw, S_TEXT);
	drawText(gFShortsButton, shortsui::kComments, sx + iw + gapIcon, cy - textHeight(gFShortsButton) / 2, S_TEXT);
	shortsDrawKeyHint("X", sx + iw + gapIcon + lw + gapKey, cy, S_TEXT, touch ? S_BUTTON : S_BG);
	addHit(x, y, w, h, action);
}

static void shortsDrawVolumeReadout(int x, int y, int w, int h, bool touch)
{
	if (touch) fillRoundBorder(x, y, w, h, shortsui::kButtonRadius, S_BUTTON, S_BUTTON);
	int pct = (int)lround(gPlayer.volume());
	pct = std::max(0, std::min(150, pct));
	char buf[24];
	snprintf(buf, sizeof buf, "%d%%", pct);
	const int cy = y + h / 2;
	const int zoneW = 64;
	const int iconSize = 20;
	const int gap = 6;
	const int tw = textWidth(gFShortsLabel, buf);
	const int total = iconSize + gap + tw;
	int cx = x + (w - total) / 2;
	if (touch)
	{
		// Volume down on the left and volume up on the right, with the percentage in the middle.
		drawIcon(IC_MINUS, x + (zoneW - iconSize) / 2, cy - iconSize / 2, iconSize, S_TEXT);
		drawIcon(IC_PLUS, x + w - zoneW + (zoneW - iconSize) / 2, cy - iconSize / 2, iconSize, S_TEXT);
		cx = x + zoneW + (w - zoneW * 2 - total) / 2;
		addHit(x, y, zoneW, h, HA_SHORTS_VOL_DOWN);
		addHit(x + w - zoneW, y, zoneW, h, HA_SHORTS_VOL_UP);
	}
	drawIcon(IC_TABLER_VOLUME, cx, cy - iconSize / 2, iconSize, S_TEXT);
	drawText(gFShortsLabel, buf, cx + iconSize + gap, cy - textHeight(gFShortsLabel) / 2, S_TEXT);
}

static void drawShortsCommentsView(bool touch)
{
	if (gShortItems.empty() || gShortIndex < 0 || gShortIndex >= (int)gShortItems.size()) return;
	const std::string curId = gShortItems[gShortIndex].videoId;
	ShortCommentsSnapshot cs = gShortsComments.snapshot(curId);
	int backW = shortsCompactButtonWidth(shortsui::kBack, "B", shortsui::kSmallIconSize);
	shortsDrawHeaderButton(shortsui::kPadX, shortsui::kHeaderButtonY, backW, shortsui::kHeaderButtonH, IC_TABLER_ARROW_LEFT,
	                       shortsui::kBack, "B", HA_SHORTS_CLOSE_COMMENTS, touch);
	drawText(gFShortsHeader, shortsui::kComments, shortsui::kPadX + backW + 10,
	         (shortsui::kHeaderH - textHeight(gFShortsHeader)) / 2, S_TEXT);

	const int listX = shortsui::kPadX, listY = shortsui::kCommentsListTop;
	const int listW = shortsui::kContentW, listH = shortsui::kPanelH - shortsui::kCommentsListTop;
	addHit(0, listY, shortsui::kPanelW, listH, HA_SHORTS_DRAG);

	if (cs.state == ShortCommentsState::None || (cs.state == ShortCommentsState::Loading && cs.comments.empty()))
	{
		long long now = btNowMs();
		shortsDrawSpinner(shortsui::kPanelW / 2, 337, 30, S_SECONDARY, now);
		drawTextCentered(gFShortsBody, shortsui::kLoadingComments, shortsui::kPanelW / 2, 361, S_SECONDARY);
		return;
	}
	if (cs.state == ShortCommentsState::Failed && cs.comments.empty())
	{
		shortsDrawErrorBlock(shortsui::kCommentsErrorTitle, HA_SHORTS_COMMENTS_RETRY, touch, listY, shortsui::kPanelH, S_BG);
		return;
	}
	if (cs.state == ShortCommentsState::Disabled)
	{
		drawText(gFShortsBody, shortsui::commentsEmptyMessage(true), shortsui::kPadX, listY + 22, S_SECONDARY);
		return;
	}
	if (cs.comments.empty() && cs.state == ShortCommentsState::Ready)
	{
		drawText(gFShortsBody, shortsui::commentsEmptyMessage(false), shortsui::kPadX, listY + 22, S_SECONDARY);
		return;
	}
	const int authorH = textHeight(gFShortsSmall);
	const int textLineH = 25;
	const int topPad = 16, bottomPad = 16, authorGap = 3;
	if (gShortsCommentLayoutId != curId || gShortsCommentLayoutCount != cs.comments.size())
	{
		gShortsCommentLayoutId = curId;
		gShortsCommentLayoutCount = cs.comments.size();
		gShortsCommentLines.clear();
		gShortsCommentHeights.clear();
		for (const auto& c : cs.comments)
		{
			std::vector<std::string> lines = wrapText(gFShortsBody, c.text.empty() ? " " : c.text, listW);
			if (lines.size() > 24)
			{
				lines.resize(24);
				lines.back() = fitHead(gFShortsBody, lines.back() + "...", listW);
			}
			int commentH = topPad + authorH + authorGap + (int)lines.size() * textLineH + bottomPad;
			gShortsCommentLines.push_back(std::move(lines));
			gShortsCommentHeights.push_back(commentH);
		}
	}
	int cardsTotal = 0;
	for (int h : gShortsCommentHeights) cardsTotal += h;
	gShortsCommentTotalH = cardsTotal + 16;
	gShortsCommentMaxScroll = std::max(0, gShortsCommentTotalH - listH);
	gShortsCommentScroll = std::max(0, std::min(gShortsCommentMaxScroll, gShortsCommentScroll));
	SDL_Rect clip{listX, listY, listW, listH};
	SDL_RenderSetClipRect(gRen, &clip);
	int y = listY - gShortsCommentScroll;
	for (size_t i = 0; i < cs.comments.size(); i++)
	{
		int h = gShortsCommentHeights[i];
		if (y + h < listY || y > listY + listH)
		{
			y += h;
			continue;
		}
		const YtComment& c = cs.comments[i];
		std::string author = c.author.empty() ? "Viewer" : c.author;
		drawText(gFShortsSmall, fitHead(gFShortsSmall, author, listW), listX, y + topPad, S_SECONDARY);
		int ty = y + topPad + authorH + authorGap;
		for (const auto& ln : gShortsCommentLines[i])
		{
			drawText(gFShortsBody, ln, listX, ty, S_TEXT);
			ty += textLineH;
		}
		fillRect(listX, y + h - 1, listW, 1, S_DIVIDER);
		y += h;
	}
	SDL_RenderSetClipRect(gRen, nullptr);
}

static short shortsNextPrefetchState(bool hasNext)
{
	if (!hasNext || gShortIndex + 1 >= (int)gShortItems.size()) return 0; // Missing
	ShortMediaSnapshot ns = gShortsPrefetch.stateFor(gShortItems[gShortIndex + 1].videoId);
	switch (ns.state)
	{
	case ShortPrefetchState::Ready: return 1;
	case ShortPrefetchState::Resolving: return 2;
	case ShortPrefetchState::Downloading: return 3;
	case ShortPrefetchState::Failed: return 4;
	default: return 0;
	}
}

static shortsui::NextPrefetch shortsNextPrefetch(bool hasNext)
{
	switch (shortsNextPrefetchState(hasNext))
	{
	case 1: return shortsui::NextPrefetch::Ready;
	case 2: return shortsui::NextPrefetch::Resolving;
	case 3: return shortsui::NextPrefetch::Downloading;
	case 4: return shortsui::NextPrefetch::Failed;
	default: return shortsui::NextPrefetch::Missing;
	}
}

static void drawShortsUI()
{
	gHits.clear();
	const long long now = btNowMs();
	const bool touch = !gShortsVideoOnBottom;

	if (gShortItems.empty())
	{
		if (gShortFeedFailed)
		{
			shortsDrawHeader(shortsui::kShorts, false, false, true, touch);
			shortsDrawErrorBlock(shortsui::kFeedErrorTitle, HA_SHORTS_RETRY_FEED, touch, shortsui::kHeaderH, shortsui::kPanelH, S_BG);
		}
		else
		{
			shortsDrawHeader(shortsui::kShorts, true, false, true, touch);
			shortsDrawSpinner(shortsui::kPanelW / 2, 301, 32, S_SECONDARY, now);
			drawTextCentered(gFShortsBody, shortsui::kLoadingShorts, shortsui::kPanelW / 2, 330, S_SECONDARY);
		}
		return;
	}
	if (gShortIndex < 0) gShortIndex = 0;
	if (gShortIndex >= (int)gShortItems.size()) gShortIndex = (int)gShortItems.size() - 1;
	if (gShortsCommentsOpen)
	{
		drawShortsCommentsView(touch);
		return;
	}
	if (!gShortError.empty())
	{
		shortsDrawHeader(shortsui::kShorts, true, true, true, touch);
		shortsDrawErrorBlock(shortsui::kVideoErrorTitle, HA_SHORTS_RETRY, touch, shortsui::kHeaderH, shortsui::kPanelH, S_BG);
		return;
	}

	const ShortFeedItem& cur = gShortItems[gShortIndex];
	shortsDrawHeader(shortsui::kShorts, true, true, true, touch);
	const bool loading = shortsCurrentLoading();
	const bool paused = !loading && gPlayer.paused();

	// Title (max two lines, ellipsis on the second) and channel. Stale async metadata is ignored.
	const bool metaCurrent = gShortMetaId == cur.videoId;
	shortsui::ItemMeta itemMeta{cur.videoId, cur.title, cur.channel};
	shortsui::SelectedMeta selectedMeta{gShortMetaId, gShortTitle, gShortChannel};
	std::string title = shortsui::titleFor(itemMeta, selectedMeta);
	if (title.empty()) title = "Short";
	auto wrapped = wrapText(gFShortsTitle, title, shortsui::kContentW);
	auto lines = shortsui::titleLines(wrapped, shortsui::kContentW,
	                                 [](const std::string& s) { return textWidth(gFShortsTitle, s); });
	for (size_t i = 0; i < lines.size(); i++)
	{
		if (textWidth(gFShortsTitle, lines[i]) > shortsui::kContentW)
			lines[i] = fitHead(gFShortsTitle, lines[i], shortsui::kContentW);
		drawText(gFShortsTitle, lines[i], shortsui::kTitleX, shortsui::kTitleY + (int)i * shortsui::kTitleLineH, S_TEXT);
	}
	std::string channel = shortsui::channelLabel(shortsui::channelFor(itemMeta, selectedMeta));
	int channelY = shortsui::kTitleY + (int)lines.size() * shortsui::kTitleLineH + shortsui::kChannelGap;
	drawText(gFShortsButton, fitHead(gFShortsButton, channel, shortsui::kContentW), shortsui::kTitleX, channelY, S_SECONDARY);

	// Real playback progress/duration/volume. While loading, elapsed is zero; duration uses known metadata.
	double dur = 0;
	if (metaCurrent && gShortDuration > 0) dur = gShortDuration;
	if (gMediaLoaded && gPlayer.duration() > 0) dur = gPlayer.duration();
	double pos = (gState == ST_PLAYING && gMediaLoaded) ? std::max(0.0, gPlayer.position()) : 0.0;
	if (dur > 0) pos = std::min(pos, dur);
	int fillW = 0;
	if (dur > 0 && pos > 0) fillW = (int)lround((double)shortsui::kProgressW * (pos / dur));
	fillRoundRect(shortsui::kProgressX, shortsui::kProgressY, shortsui::kProgressW, shortsui::kProgressH, 3, S_TRACK);
	if (fillW > 0)
		fillRoundRect(shortsui::kProgressX, shortsui::kProgressY, std::max(fillW, 4), shortsui::kProgressH, 3, S_ACCENT);
	drawText(gFShortsSmall, playui::formatTime(pos), shortsui::kProgressX, shortsui::kTimeY, S_SECONDARY);
	drawTextRight(gFShortsSmall, playui::formatTime(dur), shortsui::kProgressX + shortsui::kProgressW, shortsui::kTimeY, S_SECONDARY);

	const bool hasNext = gShortIndex + 1 < (int)gShortItems.size();
	const char* status = shortsui::statusLine(loading, hasNext, shortsNextPrefetch(hasNext));
	if (status && *status)
		drawTextCentered(gFShortsSmall, status, shortsui::kPanelW / 2, shortsui::kTimeY, S_SECONDARY);

	// Action grid: Previous / Play-Pause / Next, then Comments + volume readout.
	bool prevOn = shortsui::previousEnabled(gShortIndex);
	bool playOn = shortsui::playPauseEnabled(loading, false);
	bool nextOn = hasNext || (!gShortFeedEnded && !gShortFeedFailed);
	shortsDrawTallActionButton(shortsui::kProgressX, shortsui::kRow1Y, shortsui::kPrevW, shortsui::kRow1H,
	                           IC_TABLER_CHEVRON_UP, shortsui::kButtonIconSize, shortsui::kPrevious, "", false, prevOn, touch,
	                           HA_SHORTS_PREV);
	shortsDrawTallActionButton(shortsui::kProgressX + shortsui::kPrevW + shortsui::kGridGap, shortsui::kRow1Y,
	                           shortsui::kPlayW, shortsui::kRow1H,
	                           paused ? IC_TABLER_PLAYER_PLAY : IC_TABLER_PLAYER_PAUSE, shortsui::kPlayIconSize,
	                           paused ? shortsui::kPlay : shortsui::kPause, "A", true, playOn, touch, HA_SHORTS_PAUSE);
	shortsDrawTallActionButton(shortsui::kProgressX + shortsui::kPrevW + shortsui::kPlayW + shortsui::kGridGap * 2,
	                           shortsui::kRow1Y, shortsui::kNextW, shortsui::kRow1H, IC_TABLER_CHEVRON_DOWN,
	                           shortsui::kButtonIconSize, shortsui::kNext, "", false, nextOn, touch, HA_SHORTS_NEXT);
	shortsDrawCommentsButton(shortsui::kProgressX, shortsui::kRow2Y, shortsui::kHalfW, shortsui::kRow2H, touch,
	                         HA_SHORTS_COMMENTS);
	shortsDrawVolumeReadout(shortsui::kProgressX + shortsui::kHalfW + shortsui::kGridGap, shortsui::kRow2Y,
	                        shortsui::kHalfW, shortsui::kRow2H, touch);
}

static void fillShortsVolumeBar(int x, int y, int w, int h, double vol)
{
	vol = std::max(0.0, std::min(150.0, vol));
	fillRoundRect(x, y, w, h, h / 2, S_TRACK);
	const int boundary = (int)lround((double)w * (100.0 / 150.0));
	const int fw = (int)lround((double)w * (vol / 150.0));
	const int baseW = std::min(fw, boundary);
	if (baseW > 0)
	{
		fillRoundRect(x, y, std::max(h, baseW), h, h / 2, S_TEXT);
		if (fw > boundary)
		{
			int bw = std::min(h / 2, baseW);
			if (bw > 0) fillRect(x + boundary - bw, y, bw, h, S_TEXT);
		}
	}
	if (fw > boundary)
	{
		int boostW = std::max(1, fw - boundary);
		fillRoundRect(x + boundary, y, boostW, h, h / 2, S_ACCENT);
		int bw = std::min(h / 2, boostW);
		if (bw > 0) fillRect(x + boundary, y, bw, h, S_ACCENT);
	}
	// 100% tick: the bar continues to the 150% boost limit.
	fillRect(x + boundary - 1, y - 3, 2, h + 6, S_SECONDARY);
}

static void drawShortsVideoVolumeIndicator(long long nowMs)
{
	if (nowMs >= gVideoVolUntil) return;
	int pct = (int)lround(gPlayer.volume());
	pct = std::max(0, std::min(150, pct));
	const int x = 80, y = 300, w = 320, h = 58;
	fillRoundBorder(x, y, w, h, 14, S_TEXT, S_BUTTON);
	drawText(gFShortsSmall, "Video volume", x + 18, y + 9, S_SECONDARY);
	char b[16];
	snprintf(b, sizeof b, "%d%%", pct);
	drawTextRight(gFShortsButton, b, x + w - 18, y + 7, S_ACCENT);
	fillShortsVolumeBar(x + 18, y + 40, w - 36, 8, (double)pct);
}

static void drawShortsSysVolumeOverlay(int pct)
{
	addHit(0, 0, SHORTS_W, SHORTS_H, 0);
	fillRoundBorder(60, 236, 360, 148, 18, S_TEXT, S_BUTTON);
	drawIcon(IC_VOLUME, 84, 264, 44, S_ACCENT);
	drawText(gFSmall, "Device volume", 144, 260, S_SECONDARY);
	char b[16];
	snprintf(b, sizeof b, "%d%%", pct);
	drawText(gFTitle, b, 144, 280, S_TEXT);
	drawTextRight(gFSmall, "Handheld buttons", 404, 262, S_SECONDARY);
	int bx = 84, by = 344, bw = 312, bh = 12;
	fillRoundRect(bx, by, bw, bh, bh / 2, S_TRACK);
	int fw = (int)lround(bw * (std::max(0, std::min(100, pct)) / 100.0));
	if (fw > 0) fillRoundRect(bx, by, std::max(bh, fw), bh, bh / 2, S_ACCENT);
}

static bool shortsRenderTopUi()
{
	if (!gShortsMode || !gTop || !gGl || !gTopGlOk || !gRen) return false;
	if (!shortsEnsureSwapTargets()) return false;
	// Full controls page on the top panel when the video is on the bottom touch panel.
	SDL_SetRenderTarget(gRen, gShortsTopUiTarget);
	SDL_RenderSetLogicalSize(gRen, SHORTS_W, SHORTS_H);
	SDL_SetRenderDrawColor(gRen, S_BG.r, S_BG.g, S_BG.b, 255);
	SDL_RenderClear(gRen);
	std::vector<Hit> keepHits = gHits;
	drawShortsUI();
	long long nowMs = btNowMs();
	drawShortsVideoVolumeIndicator(nowMs);
	if (gSysVol >= 0 && gSysVolUntil > nowMs) drawShortsSysVolumeOverlay(gSysVol);
	gHits.swap(keepHits);
	SDL_SetRenderTarget(gRen, gShortsLandscapeTarget);
	SDL_RenderSetLogicalSize(gRen, UI_W, UI_H);
	SDL_SetRenderDrawColor(gRen, 0, 0, 0, 255);
	SDL_RenderClear(gRen);
	SDL_Rect dst{(UI_W - SHORTS_W) / 2, (UI_H - SHORTS_H) / 2, SHORTS_W, SHORTS_H};
	SDL_RenderCopyEx(gRen, gShortsTopUiTarget, nullptr, &dst, (double)gShortsRot, nullptr, SDL_FLIP_NONE);
	int w = gShortsLandscapeW, h = gShortsLandscapeH;
	gShortsTopPixels.resize((size_t)w * (size_t)h * 4);
	bool ok = SDL_RenderReadPixels(gRen, nullptr, SDL_PIXELFORMAT_RGBA32, gShortsTopPixels.data(), w * 4) == 0;
	SDL_SetRenderTarget(gRen, nullptr);
	SDL_RenderSetLogicalSize(gRen, UI_W, UI_H);
	SDL_SetRenderDrawColor(gRen, S_BG.r, S_BG.g, S_BG.b, 255);
	if (!ok)
	{
		btLog("shorts: top UI readback failed: %s", SDL_GetError());
		return false;
	}
	SDL_GL_MakeCurrent(gTop, gGl);
	topGlSetOverlay(gShortsTopPixels.data(), w, h);
	topGlClear();
	topGlDrawOverlay();
	SDL_GL_SwapWindow(gTop);
	return true;
}

// Upload the transparent video overlay for the top panel (swapped layout). SDL's transparent
// targets hold premultiplied colour; unpremultiply before the standard straight-alpha GL blend.
static bool shortsPrepareTopVideoOverlay()
{
	if (!gShortsMode || !gRen) return false;
	if (!shortsEnsureSwapTargets()) return false;
	bool visible = shortsVideoOverlayVisible();
	if (!visible)
	{
		if (gTop && gGl && gTopGlOk)
		{
			SDL_GL_MakeCurrent(gTop, gGl);
			topGlSetOverlay(nullptr, 0, 0);
		}
		return true;
	}
	std::vector<Hit> keepHits = gHits;
	SDL_SetRenderTarget(gRen, gShortsOverlayTarget);
	SDL_RenderSetLogicalSize(gRen, SHORTS_W, SHORTS_H);
	SDL_SetRenderDrawColor(gRen, 0, 0, 0, 0);
	SDL_RenderClear(gRen);
	shortsDrawVideoOverlayUI(false, btNowMs());
	gHits.swap(keepHits);
	SDL_SetRenderTarget(gRen, gShortsLandscapeTarget);
	SDL_RenderSetLogicalSize(gRen, UI_W, UI_H);
	SDL_SetRenderDrawColor(gRen, 0, 0, 0, 0);
	SDL_RenderClear(gRen);
	SDL_Rect dst{(UI_W - SHORTS_W) / 2, (UI_H - SHORTS_H) / 2, SHORTS_W, SHORTS_H};
	SDL_SetTextureBlendMode(gShortsOverlayTarget, SDL_BLENDMODE_NONE);
	SDL_RenderCopyEx(gRen, gShortsOverlayTarget, nullptr, &dst, (double)gShortsRot, nullptr, SDL_FLIP_NONE);
	SDL_SetTextureBlendMode(gShortsOverlayTarget, SDL_BLENDMODE_BLEND);
	int w = gShortsLandscapeW, h = gShortsLandscapeH;
	gShortsTopPixels.resize((size_t)w * (size_t)h * 4);
	bool ok = SDL_RenderReadPixels(gRen, nullptr, SDL_PIXELFORMAT_RGBA32, gShortsTopPixels.data(), w * 4) == 0;
	SDL_SetRenderTarget(gRen, nullptr);
	SDL_RenderSetLogicalSize(gRen, UI_W, UI_H);
	SDL_SetRenderDrawColor(gRen, S_BG.r, S_BG.g, S_BG.b, 255);
	if (!ok)
	{
		btLog("shorts: top overlay readback failed: %s", SDL_GetError());
		return false;
	}
	for (size_t i = 0; i + 3 < gShortsTopPixels.size(); i += 4)
	{
		uint8_t a = gShortsTopPixels[i + 3];
		if (a == 0)
		{
			gShortsTopPixels[i] = gShortsTopPixels[i + 1] = gShortsTopPixels[i + 2] = 0;
		}
		else if (a < 255)
		{
			int scale = 255;
			gShortsTopPixels[i] = (uint8_t)std::min(255, (gShortsTopPixels[i] * scale + a / 2) / a);
			gShortsTopPixels[i + 1] = (uint8_t)std::min(255, (gShortsTopPixels[i + 1] * scale + a / 2) / a);
			gShortsTopPixels[i + 2] = (uint8_t)std::min(255, (gShortsTopPixels[i + 2] * scale + a / 2) / a);
		}
	}
	SDL_GL_MakeCurrent(gTop, gGl);
	topGlSetOverlay(gShortsTopPixels.data(), w, h);
	return true;
}

static uint64_t shortsOverlayKey(long long now)
{
	uint64_t h = 1469598103934665603ULL;
	auto add = [&](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
	add(gShortItems.empty() ? 1 : 0);
	add(gShortFeedFailed ? 1 : 0);
	add(gShortError.empty() ? 0 : 1);
	add(gShortsCommentsOpen ? 1 : 0);
	bool loading = shortsCurrentLoading();
	add(loading ? 1 : 0);
	add((!loading && gMediaLoaded && gPlayer.paused()) ? 1 : 0);
	add(gShortsVideoOnBottom ? 1 : 0);
	if (shortsVideoOverlayVisible() && shortsOverlaySpinnerVisible()) add((uint64_t)((now / 80) % 12));
	return h;
}

static void drawShortsFrame()
{
	if (!gShortsMode) return;
	if (!shortsEnsureTarget())
	{
		SDL_SetRenderDrawColor(gRen, S_BG.r, S_BG.g, S_BG.b, 255);
		SDL_RenderClear(gRen);
		drawTextCentered(gFMed, "Portrait renderer unavailable", UI_W / 2, UI_H / 2 - 10, C_RED);
		SDL_RenderPresent(gRen);
		gBottomDirty = false;
		return;
	}
	// The top-screen mpv GL context is current after every video frame; SDL's GLES2 renderer binds render targets
	// directly (without activating its context), so first flush a trivial window clear through the renderer to
	// make its context current again before switching to an offscreen render target.
	SDL_SetRenderDrawColor(gRen, 0, 0, 0, 255);
	SDL_RenderClear(gRen);
	SDL_RenderFlush(gRen);
	if (gShortsVideoOnBottom)
	{
		// Video + overlay are composed in a portrait target, then rotated once onto the bottom panel.
		SDL_SetRenderTarget(gRen, gShortsTarget);
		SDL_RenderSetLogicalSize(gRen, SHORTS_W, SHORTS_H);
		SDL_SetRenderDrawColor(gRen, 0, 0, 0, 255);
		SDL_RenderClear(gRen);
		SDL_Rect full{0, 0, SHORTS_W, SHORTS_H};
		if (gShortsVideoTex && gShortsVideoFrameValid && gShortError.empty() && !shortsCurrentLoading())
			SDL_RenderCopy(gRen, gShortsVideoTex, nullptr, &full);
		shortsDrawBottomOverlayUI();
		SDL_SetRenderTarget(gRen, nullptr);
		SDL_RenderSetLogicalSize(gRen, UI_W, UI_H);
		SDL_SetRenderDrawColor(gRen, 0, 0, 0, 255);
		SDL_RenderClear(gRen);
		SDL_Rect dst{(UI_W - SHORTS_W) / 2, (UI_H - SHORTS_H) / 2, SHORTS_W, SHORTS_H};
		SDL_RenderCopyEx(gRen, gShortsTarget, nullptr, &dst, (double)gShortsRot, nullptr, SDL_FLIP_NONE);
		SDL_RenderPresent(gRen);
		gBottomDirty = false;
		return;
	}
	// Controls on the bottom panel (video on top).
	SDL_SetRenderTarget(gRen, gShortsTarget);
	SDL_RenderSetLogicalSize(gRen, SHORTS_W, SHORTS_H);
	SDL_SetRenderDrawColor(gRen, S_BG.r, S_BG.g, S_BG.b, 255);
	SDL_RenderClear(gRen);
	drawShortsUI();
	long long overlayNow = btNowMs();
	drawShortsVideoVolumeIndicator(overlayNow);
	if (gSysVol >= 0 && gSysVolUntil > overlayNow) drawShortsSysVolumeOverlay(gSysVol);
	SDL_SetRenderTarget(gRen, nullptr);
	SDL_SetRenderDrawColor(gRen, 0, 0, 0, 255);
	SDL_RenderClear(gRen);
	SDL_Rect dst{(UI_W - SHORTS_W) / 2, (UI_H - SHORTS_H) / 2, SHORTS_W, SHORTS_H};
	SDL_RenderCopyEx(gRen, gShortsTarget, nullptr, &dst, (double)gShortsRot, nullptr, SDL_FLIP_NONE);
	SDL_RenderPresent(gRen);
	gBottomDirty = false;
}

// ---------- Music visualizer (mirrored pill bars, bright thumbnail-derived palette) ----------
static const int VIS_W = 640, VIS_H = 480;
static const int VIS_BANDS = 64;
static const int VIS_SPEC_W = 128, VIS_SPEC_H = 32;
static const int VIS_SPEC_COLS = 124; // skip the silent top columns so all 64 bars carry signal
static std::string gVisVideoId, gVisPaletteId;
static float gVisLevels[VIS_BANDS] = {0};
static bool gVisPaletteFromThumb = false;
static unsigned int gVisSpecFbo = 0, gVisSpecGlTex = 0;
static std::vector<uint8_t> gVisSpecPixels, gVisBg, gVisFrame;
static uint8_t gVisColA[3] = {255, 220, 80};
static uint8_t gVisColB[3] = {90, 220, 240};

static void visHsvToRgb(float h, float s, float v, uint8_t out[3])
{
	h = fmodf(h, 1.0f);
	if (h < 0) h += 1.0f;
	float hh = h * 6.0f;
	int i = (int)floorf(hh);
	float f = hh - (float)i;
	float p = v * (1.0f - s);
	float q = v * (1.0f - s * f);
	float t = v * (1.0f - s * (1.0f - f));
	float r = 0, g = 0, b = 0;
	switch (i % 6)
	{
	case 0: r = v; g = t; b = p; break;
	case 1: r = q; g = v; b = p; break;
	case 2: r = p; g = v; b = t; break;
	case 3: r = p; g = q; b = v; break;
	case 4: r = t; g = p; b = v; break;
	default: r = v; g = p; b = q; break;
	}
	auto cv = [](float x) { return (uint8_t)std::max(0, std::min(255, (int)lroundf(x * 255.0f))); };
	out[0] = cv(r);
	out[1] = cv(g);
	out[2] = cv(b);
}

static void visFallbackPalette(const std::string& id, uint8_t a[3], uint8_t b[3])
{
	uint32_t h = 2166136261u;
	for (unsigned char c : id) { h ^= c; h *= 16777619u; }
	float hue = (float)(h % 360u) / 360.0f;
	visHsvToRgb(hue, 0.78f, 1.0f, a);
	float hb = fmodf(hue + 0.14f + (float)((h >> 9) % 60u) / 1000.0f, 1.0f);
	visHsvToRgb(hb, 0.68f, 1.0f, b);
}

static bool visPaletteFromImage(const ThumbImage& img, uint8_t a[3], uint8_t b[3])
{
	if (!img.ok()) return false;
	float hist[24] = {0};
	float wsum = 0;
	int sx = std::max(1, img.w / 48), sy = std::max(1, img.h / 27);
	for (int y = 0; y < img.h; y += sy)
	{
		for (int x = 0; x < img.w; x += sx)
		{
			size_t o = ((size_t)y * img.w + x) * 4;
			float r = img.rgba[o] / 255.0f, g = img.rgba[o + 1] / 255.0f, bl = img.rgba[o + 2] / 255.0f;
			float cmax = std::max(r, std::max(g, bl)), cmin = std::min(r, std::min(g, bl));
			if (cmax < 0.25f || cmax <= 0.0f) continue;
			float s = (cmax - cmin) / cmax;
			if (s < 0.22f) continue;
			float hue = 0;
			float d = cmax - cmin;
			if (cmax == r) hue = (g - bl) / d + (g < bl ? 6.0f : 0.0f);
			else if (cmax == g) hue = (bl - r) / d + 2.0f;
			else hue = (r - g) / d + 4.0f;
			hue /= 6.0f;
			int bin = std::max(0, std::min(23, (int)(hue * 24.0f)));
			float w = s * cmax;
			hist[bin] += w;
			wsum += w;
		}
	}
	if (wsum < 0.25f) return false;
	int top = 0;
	for (int i = 1; i < 24; i++)
		if (hist[i] > hist[top]) top = i;
	float hueA = ((float)top + 0.5f) / 24.0f;
	int second = -1;
	float bestW = 0;
	for (int i = 0; i < 24; i++)
	{
		int d = std::abs(i - top);
		d = std::min(d, 24 - d);
		if ((float)d / 24.0f < 0.10f) continue;
		if (hist[i] > bestW) { bestW = hist[i]; second = i; }
	}
	float hueB = second >= 0 && bestW > wsum * 0.04f ? ((float)second + 0.5f) / 24.0f : fmodf(hueA + 0.14f, 1.0f);
	float hd = fabsf(hueA - hueB);
	hd = std::min(hd, 1.0f - hd);
	if (hd < 0.08f) hueB = fmodf(hueA + 0.13f, 1.0f);
	// Always bright: full value, strong saturation.
	visHsvToRgb(hueA, 0.82f, 1.0f, a);
	visHsvToRgb(hueB, 0.72f, 1.0f, b);
	return true;
}

static void visBuildBackground()
{
	gVisBg.resize((size_t)VIS_W * VIS_H * 4);
	for (int y = 0; y < VIS_H; y++)
	{
		float vt = (float)y / (float)(VIS_H - 1);
		for (int x = 0; x < VIS_W; x++)
		{
			float dx = ((float)x - VIS_W * 0.5f) / (VIS_W * 0.46f);
			float dy = ((float)y - VIS_H * 0.5f) / (VIS_H * 0.42f);
			float glow = 1.0f / (1.0f + 4.0f * (dx * dx + dy * dy));
			float mixA = 0.17f * glow, mixB = 0.08f * glow * (float)x / (float)(VIS_W - 1);
			float br = 10.0f - 5.0f * vt, bg = 12.0f - 6.0f * vt, bb = 16.0f - 7.0f * vt;
			auto cv = [](float v) { return (uint8_t)std::max(0, std::min(255, (int)lroundf(v))); };
			uint8_t* o = &gVisBg[((size_t)y * VIS_W + x) * 4];
			o[0] = cv(br + gVisColA[0] * mixA + gVisColB[0] * mixB);
			o[1] = cv(bg + gVisColA[1] * mixA + gVisColB[1] * mixB);
			o[2] = cv(bb + gVisColA[2] * mixA + gVisColB[2] * mixB);
			o[3] = 255;
		}
	}
}

static bool visUpdatePalette()
{
	if (gVisVideoId.empty()) return false;
	const ThumbImage* img = gThumbs.smallImage(gVisVideoId);
	if (!img) img = gThumbs.bigImage(gVisVideoId);
	if (img && gVisPaletteId == gVisVideoId && gVisPaletteFromThumb) return false;
	if (img)
	{
		uint8_t a[3], b[3];
		if (visPaletteFromImage(*img, a, b))
		{
			if (!gVisPaletteFromThumb || gVisPaletteId != gVisVideoId || memcmp(a, gVisColA, 3) || memcmp(b, gVisColB, 3))
			{
				memcpy(gVisColA, a, 3);
				memcpy(gVisColB, b, 3);
				gVisPaletteId = gVisVideoId;
				gVisPaletteFromThumb = true;
				visBuildBackground();
				return true;
			}
		}
	}
	if (gVisPaletteId != gVisVideoId)
	{
		visFallbackPalette(gVisVideoId, gVisColA, gVisColB);
		gVisPaletteId = gVisVideoId;
		gVisPaletteFromThumb = false;
		visBuildBackground();
		return true;
	}
	return false;
}

static void musicVisualizerBegin(const std::string& videoId)
{
	gVisVideoId = videoId;
	memset(gVisLevels, 0, sizeof gVisLevels);
	gVisPaletteId.clear();
	gVisPaletteFromThumb = false;
	if (!videoId.empty())
	{
		gThumbs.ensureSmall(videoId);
		visFallbackPalette(videoId, gVisColA, gVisColB);
		gVisPaletteId = videoId;
		visBuildBackground();
	}
}

static void visDrawFrame()
{
	if ((int)gVisBg.size() != VIS_W * VIS_H * 4) visBuildBackground();
	if ((int)gVisFrame.size() != VIS_W * VIS_H * 4) gVisFrame.resize((size_t)VIS_W * VIS_H * 4);
	memcpy(gVisFrame.data(), gVisBg.data(), gVisBg.size());
	const int barW = 3, gap = 4;
	const int total = VIS_BANDS * barW + (VIS_BANDS - 1) * gap;
	const int startX = (VIS_W - total) / 2;
	const float centerY = VIS_H * 0.5f;
	for (int i = 0; i < VIS_BANDS; i++)
	{
		float lvl = std::max(0.0f, std::min(1.0f, gVisLevels[i]));
		lvl = powf(lvl, 1.15f);
		float h = 8.0f + (88.0f - 8.0f) * lvl;
		float x0 = (float)(startX + i * (barW + gap));
		float halfW = barW * 0.5f, halfH = h * 0.5f;
		float r = halfW;
		float t = (float)i / (float)(VIS_BANDS - 1);
		uint8_t cr = (uint8_t)lroundf(gVisColA[0] * (1.0f - t) + gVisColB[0] * t);
		uint8_t cg = (uint8_t)lroundf(gVisColA[1] * (1.0f - t) + gVisColB[1] * t);
		uint8_t cb = (uint8_t)lroundf(gVisColA[2] * (1.0f - t) + gVisColB[2] * t);
		cr = (uint8_t)std::min(255, (int)cr + 10);
		cg = (uint8_t)std::min(255, (int)cg + 10);
		cb = (uint8_t)std::min(255, (int)cb + 10);
		int xMin = (int)floorf(x0 - 1.0f), xMax = (int)ceilf(x0 + barW + 1.0f);
		int yMin = (int)floorf(centerY - halfH - 1.0f), yMax = (int)ceilf(centerY + halfH + 1.0f);
		xMin = std::max(0, xMin); xMax = std::min(VIS_W - 1, xMax);
		yMin = std::max(0, yMin); yMax = std::min(VIS_H - 1, yMax);
		for (int py = yMin; py <= yMax; py++)
		{
			for (int px = xMin; px <= xMax; px++)
			{
				float cx = ((float)px + 0.5f) - (x0 + halfW);
				float cy = ((float)py + 0.5f) - centerY;
				float qx = fabsf(cx);
				float qy = fabsf(cy) - std::max(0.0f, halfH - r);
				float ax = std::max(qx, 0.0f), ay = std::max(qy, 0.0f);
				float d = sqrtf(ax * ax + ay * ay) + std::min(std::max(qx, qy), 0.0f) - r;
				if (d > 0.5f) continue;
				uint8_t* o = &gVisFrame[((size_t)py * VIS_W + px) * 4];
				float a = std::max(0.0f, std::min(1.0f, 0.5f - d));
				o[0] = (uint8_t)lroundf(o[0] * (1.0f - a) + cr * a);
				o[1] = (uint8_t)lroundf(o[1] * (1.0f - a) + cg * a);
				o[2] = (uint8_t)lroundf(o[2] * (1.0f - a) + cb * a);
				o[3] = 255;
			}
		}
	}
}

static bool visEnsureSpectrumFbo()
{
	if (gVisSpecFbo && gVisSpecGlTex) return true;
	if (!gTop || !gGl || !shortsGlLoad()) return false;
	SDL_GL_MakeCurrent(gTop, gGl);
	p_sglGenTextures(1, &gVisSpecGlTex);
	p_sglBindTexture(SGL_TEXTURE_2D, gVisSpecGlTex);
	p_sglTexParameteri(SGL_TEXTURE_2D, SGL_TEXTURE_MIN_FILTER, SGL_LINEAR);
	p_sglTexParameteri(SGL_TEXTURE_2D, SGL_TEXTURE_MAG_FILTER, SGL_LINEAR);
	p_sglTexParameteri(SGL_TEXTURE_2D, SGL_TEXTURE_WRAP_S, SGL_CLAMP_TO_EDGE);
	p_sglTexParameteri(SGL_TEXTURE_2D, SGL_TEXTURE_WRAP_T, SGL_CLAMP_TO_EDGE);
	p_sglTexImage2D(SGL_TEXTURE_2D, 0, SGL_RGBA, VIS_SPEC_W, VIS_SPEC_H, 0, SGL_RGBA, SGL_UNSIGNED_BYTE, nullptr);
	p_sglGenFramebuffers(1, &gVisSpecFbo);
	p_sglBindFramebuffer(SGL_FRAMEBUFFER, gVisSpecFbo);
	p_sglFramebufferTexture2D(SGL_FRAMEBUFFER, SGL_COLOR_ATTACHMENT0, SGL_TEXTURE_2D, gVisSpecGlTex, 0);
	SglUint status = p_sglCheckFramebufferStatus(SGL_FRAMEBUFFER);
	p_sglBindFramebuffer(SGL_FRAMEBUFFER, 0);
	if (status != SGL_FRAMEBUFFER_COMPLETE)
	{
		btLog("visualizer: spectrum FBO incomplete status=0x%x", status);
		if (gVisSpecFbo) p_sglDeleteFramebuffers(1, &gVisSpecFbo);
		if (gVisSpecGlTex) p_sglDeleteTextures(1, &gVisSpecGlTex);
		gVisSpecFbo = gVisSpecGlTex = 0;
		return false;
	}
	gVisSpecPixels.assign((size_t)VIS_SPEC_W * VIS_SPEC_H * 4, 0);
	return true;
}

static bool visGrabSpectrum(bool block)
{
	if (!visEnsureSpectrumFbo()) return false;
	SDL_GL_MakeCurrent(gTop, gGl);
	p_sglBindFramebuffer(SGL_FRAMEBUFFER, gVisSpecFbo);
	int rc = gPlayer.renderFrameToFbo(gVisSpecFbo, VIS_SPEC_W, VIS_SPEC_H, block);
	p_sglBindFramebuffer(SGL_FRAMEBUFFER, gVisSpecFbo);
	if (rc >= 0)
		p_sglReadPixels(0, 0, VIS_SPEC_W, VIS_SPEC_H, SGL_RGBA, SGL_UNSIGNED_BYTE, gVisSpecPixels.data());
	p_sglBindFramebuffer(SGL_FRAMEBUFFER, 0);
	if (rc < 0) return false;
	float col[VIS_SPEC_W] = {0};
	for (int x = 0; x < VIS_SPEC_W; x++)
	{
		float sum = 0;
		for (int y = 0; y < VIS_SPEC_H; y++)
		{
			const uint8_t* q = &gVisSpecPixels[((size_t)y * VIS_SPEC_W + x) * 4];
			int v = std::max(q[0], std::max(q[1], q[2]));
			sum += (float)v / 255.0f;
		}
		col[x] = sum / (float)VIS_SPEC_H;
	}
	for (int b = 0; b < VIS_BANDS; b++)
	{
		int c0 = b * VIS_SPEC_COLS / VIS_BANDS;
		int c1 = (b + 1) * VIS_SPEC_COLS / VIS_BANDS;
		if (c1 <= c0) c1 = c0 + 1;
		float sum = 0, mx = 0;
		for (int x = c0; x < c1 && x < VIS_SPEC_COLS; x++) { sum += col[x]; mx = std::max(mx, col[x]); }
		float v = (sum / (float)std::max(1, c1 - c0)) * 0.6f + mx * 0.4f;
		// Expand the useful showfreqs range: quiet detail falls to the baseline and only strong
		// peaks reach the top, so bars stay lively instead of sitting near maximum.
		float target = std::max(0.0f, std::min(1.0f, (v - 0.36f) / 0.56f));
		float cur = gVisLevels[b];
		float a = target > cur ? 0.70f : 0.28f;
		gVisLevels[b] = cur + (target - cur) * a;
		if (gVisLevels[b] < 0.02f) gVisLevels[b] = 0;
	}
	return true;
}

static void renderMusicVisualizer(bool force)
{
	if (!gTop || !gGl) return;
	SDL_GL_MakeCurrent(gTop, gGl);
	bool paletteChanged = visUpdatePalette();
	bool due = force || gPlayer.frameDue();
	if (due) visGrabSpectrum(!force);
	if (!due && !paletteChanged) return;
	visDrawFrame();
	topGlShowRGBA(gVisFrame.data(), VIS_W, VIS_H);
	SDL_GL_SwapWindow(gTop);
	gPlayer.reportSwap();
}

static void drawBottom()
{
	gFrameHints.clear();
	gBottomHints.clear();
	if (gShortsMode)
	{
		drawShortsFrame();
		return;
	}
	gThumbs.beginFrame();
	SDL_SetRenderDrawColor(gRen, C_BG.r, C_BG.g, C_BG.b, C_BG.a);
	SDL_RenderClear(gRen);
	switch (gState)
	{
	case ST_IDLE: drawIdle(); break;
	case ST_RESOLVING: drawResolving(); break;
	case ST_PLAYING:
		if (gPlayerIdle) drawPlayerIdleScreen();
		else drawPlaying();
		break;
	case ST_ENDED: drawEnded(); break;
	case ST_ERROR: drawError(); break;
	case ST_SB_SETTINGS: drawSBSettings(); break;
	case ST_HOME: drawHome(); break;
	case ST_SEARCH_INPUT: drawSearchInput(); break;
	case ST_SEARCH: drawSearchResults(); break;
	case ST_DETAILS: drawDetails(); break;
	case ST_CHANNEL: drawChannel(); break;
	case ST_SUBS: drawSubs(); break;
	case ST_CHANNELS: drawChannels(); break;
	case ST_YOU: drawYou(); break;
	case ST_HISTORY: drawHistory(); break;
	case ST_LIBRARY: drawLibrary(); break;
	case ST_PLAYLIST: drawPlaylist(); break;
	case ST_DOWNLOADS: drawDownloads(); break;
	case ST_IMPORT: drawImport(); break;
	}
	if (isBrowsingState(gState) && gState != ST_DETAILS && gState != ST_SEARCH_INPUT &&
	    !(gState == ST_HISTORY && (gHistClearDialogOpen || gHistMenuIndex >= 0)) &&
	    searchui::dockVisible(gState == ST_SEARCH_INPUT))
		drawDock(dockActiveForState());
	if (gState == ST_CHANNEL && gChannelMenuOpen && gPinPurpose == PIN_NONE)
		drawChannelMenuOverlay();
	if ((gState == ST_HOME || gState == ST_SUBS || gState == ST_HISTORY) && gPinPurpose == PIN_NONE &&
	    !(gState == ST_HISTORY && (gHistClearDialogOpen || gHistMenuIndex >= 0)))
		drawActionToast();
	if (gPinPurpose != PIN_NONE) drawPinModal();
	if (gSysVol >= 0 && gSysVolUntil > btNowMs()) drawSysVolumeOverlay(gSysVol);
	gThumbs.endFrame();
	SDL_RenderPresent(gRen);
	gBottomDirty = false;
	updateTopOverlayFromHints();
}

// ---------- GL top screen ----------
typedef void (*PFN_glClearColor)(float, float, float, float);
typedef void (*PFN_glClear)(unsigned int);
static PFN_glClearColor pglClearColor = nullptr;
static PFN_glClear pglClear = nullptr;

static void clearTopScreen()
{
	if (!gGl || !gTop) return;
	if (!pglClearColor)
	{
		pglClearColor = (PFN_glClearColor)SDL_GL_GetProcAddress("glClearColor");
		pglClear = (PFN_glClear)SDL_GL_GetProcAddress("glClear");
	}
	SDL_GL_MakeCurrent(gTop, gGl);
	if (pglClearColor) pglClearColor(0.0f, 0.0f, 0.0f, 1.0f);
	if (pglClear) pglClear(0x00004000);
	SDL_GL_SwapWindow(gTop);
}

static void renderVideo(bool force)
{
	if (!gTop || !gGl) return;
	if (gPlayer.audioOnly()) return;
	if (gPlayer.visualizer())
	{
		renderMusicVisualizer(force);
		return;
	}
	SDL_GL_MakeCurrent(gTop, gGl);
	int w = 0, h = 0;
	SDL_GL_GetDrawableSize(gTop, &w, &h);
	if (w <= 0 || h <= 0) return;
	if (force || gPlayer.frameDue())
	{
		long long r0 = btNowMs();
		int r = gPlayer.renderFrame(w, h, !force);
		topGlDrawOverlay();
		SDL_GL_SwapWindow(gTop);
		gPlayer.reportSwap();
		long long rdt = btNowMs() - r0;
		if (getenv("BT_DEBUG") && rdt > 20) btLog("render: frame took %lld ms (force=%d r=%d)", rdt, force ? 1 : 0, r);
		if (r < 0 && getenv("BT_DEBUG")) btLog("render: frame failed %d", r);
	}
}

static long long procStatusKb(const char* key)
{
	std::ifstream f("/proc/self/status");
	std::string line;
	size_t kl = strlen(key);
	while (std::getline(f, line))
	{
		if (line.compare(0, kl, key) == 0)
		{
			const char* p = line.c_str() + kl;
			while (*p == ' ' || *p == '\t' || *p == ':') p++;
			return atoll(p);
		}
	}
	return 0;
}
static void logBench(const char* tag)
{
	btLog("bench %s pos=%.2f dur=%.2f vo_drop=%lld dec_drop=%lld rss_kb=%lld hwm_kb=%lld threads=%lld paused=%d buffering=%d",
	      tag, gPlayer.position(), gPlayer.duration(), (long long)gPlayer.voDrops(), (long long)gPlayer.decDrops(),
	      procStatusKb("VmRSS"), procStatusKb("VmHWM"), procStatusKb("Threads"), gPlayer.paused() ? 1 : 0,
	      gPlayer.buffering() ? 1 : 0);
}

static double currentDuration()
{
	double d = gPlayer.duration();
	if (d <= 0) d = gMedia.duration;
	return d;
}
static void userSeekAbsolute(double target)
{
	if (gState != ST_PLAYING) return;
	double pos = gPlayer.position();
	if (!std::isfinite(pos) || pos < 0) pos = 0;
	double dur = currentDuration();
	double tgt = playui::clampSeekTarget(target, dur);
	long long now = btNowMs();
	if (std::fabs(tgt - pos) > 0.01) playui::recordUndo(gUndoState, pos, now, 5000, false);
	gHeadphonePauseMsg = false;
	gSbSkip.onUserSeek(tgt, now);
	gSbToast.clear();
	gSbToastUntil = 0;
	gPlayer.seekAbsolute(tgt);
	if (!gOfflinePlayback) gWatch.seeked(tgt);
	gBottomDirty = true;
	btLog("player: seek abs -> %.2f (from %.2f dur=%.2f, undo=%d)", tgt, pos, dur, playui::undoAvailable(gUndoState, now) ? 1 : 0);
}
static void userSeekRelative(double delta)
{
	if (gState != ST_PLAYING) return;
	double pos = gPlayer.position();
	if (!std::isfinite(pos) || pos < 0) pos = 0;
	double dur = currentDuration();
	double target = playui::relativeSeekTarget(pos, delta, dur);
	long long now = btNowMs();
	if (std::fabs(target - pos) > 0.01) playui::recordUndo(gUndoState, pos, now, 5000, false);
	gHeadphonePauseMsg = false;
	gSbSkip.onUserSeek(target, now);
	gSbToast.clear();
	gSbToastUntil = 0;
	gPlayer.seekAbsolute(target);
	if (!gOfflinePlayback) gWatch.seeked(target);
	gBottomDirty = true;
	btLog("player: seek %+.0f -> %.2f (dur=%.2f)", delta, target, dur);
}

static void cancelResolve()
{
	gExtractor.cancel();
	AppState ret = gPlaybackReturn;
	if (!(ret == ST_IDLE || isBrowsingState(ret))) ret = ST_IDLE;
	gState = ret;
	gOfflinePlayback = false;
	gOfflineQuality = 0;
	gOfflineVideoPath.clear();
	gOfflineAudioPath.clear();
	gNotice = ret == ST_IDLE ? "Extraction cancelled" : "";
	gMediaLoaded = false;
	gErrorMsg.clear();
	gBottomDirty = true;
	btLog("app: extraction cancelled -> state=%d", (int)ret);
}

static void sbApplyServiceResult(const std::string& id)
{
	auto st = gSb.status();
	if (st == SponsorBlockService::Ready)
	{
		auto segs = gSb.segmentsCopy();
		gSbSkip.loadSegments(segs);
		btLog("sb: loaded %zu segments -> %d ranges for %s (cache=%d)", segs.size(), gSbSkip.rangeCount(), id.c_str(),
		      gSb.fromCache() ? 1 : 0);
	}
	else if (st == SponsorBlockService::Empty)
	{
		gSbSkip.loadSegments({});
		btLog("sb: no segments for %s%s", id.c_str(), gSb.fromCache() ? " (cached)" : "");
	}
	else if (st == SponsorBlockService::Failed)
	{
		gSbSkip.loadSegments({});
		btLog("sb: lookup failed for %s: %s", id.c_str(), gSb.error().c_str());
	}
	gBottomDirty = true;
}
static void sbBeginVideo(const std::string& id)
{
	gCurrentVideoId = id;
	gSbSkip.clearVideo(true);
	gSbSkip.setMaster(gSbPrefEnabled);
	gSbSkip.setCategoryMask(gSbPrefMask);
	gSb.request(id, gStateDir);
	gSbSeenVersion = gSb.version();
	if (gSb.currentVideoId() == id)
	{
		auto st = gSb.status();
		if (st == SponsorBlockService::Ready || st == SponsorBlockService::Empty || st == SponsorBlockService::Failed)
			sbApplyServiceResult(id);
	}
}

static void adjustVideoVolume(int delta)
{
	if (gState != ST_PLAYING) return;
	if (!gPlayer.adjustVolume(delta)) return;
	gVideoVolUntil = btNowMs() + 1700;
	gBottomDirty = true;
	btLog("player: video volume %d%%", (int)lround(gPlayer.volume()));
}

static void openQualityMenu()
{
	if (gState != ST_PLAYING) return;
	openPlayerSheet(1, -1);
}

static void applyQualityChoice(int q)
{
	gPlayerSheetOpen = false;
	if (gOfflinePlayback)
	{
		gBottomDirty = true;
		return;
	}
	q = qualityClamp(q);
	bool changed = q != gQuality;
	gQuality = q;
	sbSaveSettings();
	gBottomDirty = true;
	if (!changed)
	{
		btLog("player: quality stays %dp", gQuality);
		return;
	}
	if (gState == ST_PLAYING)
	{
		double pos = gPlayer.position();
		btLog("player: quality switch to %dp at %.1f s", gQuality, pos);
		refreshStream(std::string("Switching to ") + std::to_string(gQuality) + "p...", false);
	}
	else btLog("player: quality set to %dp", gQuality);
}

static void triggerPlay()
{
	gKbdLayer = 0;
	gPlayerSheetOpen = false;
	gHeadphonePauseMsg = false;
	playui::clearUndo(gUndoState);
	playerIdleReset(btNowMs());
	if (gOfflinePlayback)
	{
		if (gState == ST_RESOLVING) return;
		gNotice.clear();
		gErrorMsg.clear();
		gRetryUsed = false;
		gVideoVolUntil = 0;
		gMediaLoaded = false;
		gPendingSeek = 0;
		gResumeSeconds = 0;
		gSbToast.clear();
		gSbToastUntil = 0;
		gAutoLoadedAtMs = 0;
		gStateStartMs = gResolveStartMs = btNowMs();
		ResolvedMedia m = gMedia;
		m.videoUrl = gOfflineVideoPath;
		m.audioUrl = gOfflineAudioPath;
		struct stat vs, as;
		if (m.videoUrl.empty())
		{
			// Music-only download: play the saved audio file as the primary local file.
			if (m.audioUrl.empty() || stat(m.audioUrl.c_str(), &as) != 0 || !S_ISREG(as.st_mode) || as.st_size <= 0)
			{
				gState = ST_ERROR;
				gErrorMsg = "Saved music file is missing. Go back and download it again.";
				gBottomDirty = true;
				btLog("offline: missing music file for %s", m.videoId.c_str());
				return;
			}
			m.videoUrl = m.audioUrl;
			m.audioUrl.clear();
		}
		else
		{
			if (stat(m.videoUrl.c_str(), &vs) != 0 || !S_ISREG(vs.st_mode) || vs.st_size <= 0)
			{
				gState = ST_ERROR;
				gErrorMsg = "Saved video file is missing. Go back and download it again.";
				gBottomDirty = true;
				btLog("offline: missing video file for %s", m.videoId.c_str());
				return;
			}
			if (!m.audioUrl.empty() &&
			    (stat(m.audioUrl.c_str(), &as) != 0 || !S_ISREG(as.st_mode) || as.st_size <= 0))
			{
				gState = ST_ERROR;
				gErrorMsg = "Saved audio file is missing. Go back and download it again.";
				gBottomDirty = true;
				btLog("offline: missing audio file for %s", m.videoId.c_str());
				return;
			}
		}
		gSbSkip.clearVideo(true);
		gSbSkip.setMaster(false);
		gCurrentVideoId = m.videoId;
		startPlayback(m, 0);
		gBottomDirty = true;
		return;
	}
	if (gState == ST_RESOLVING) return;
	if (gState == ST_IDLE) gPlaybackReturn = ST_IDLE;
	std::string canon, id, err;
	if (!btNormalizeYouTubeUrl(gUrlText, canon, id, err))
	{
		gNotice = err;
		gBottomDirty = true;
		btLog("app: invalid URL: %s", err.c_str());
		return;
	}
	if (gKidsMode && !kidsVideoPlayableId(id))
	{
		gNotice = "This video isn't available in Kids mode";
		gBottomDirty = true;
		btLog("kids: blocked playback %s", id.c_str());
		return;
	}
	gCanonical = canon;
	gNotice.clear();
	gErrorMsg.clear();
	gRetryUsed = false;
	gPreflightRetries = 0;
	gPendingSeek = gAutoSeek > 0 ? gAutoSeek : gResumeSeconds;
	gAutoSeek = 0;
	gResumeSeconds = 0;
	gVideoVolUntil = 0;
	gMediaLoaded = false;
	gMedia = ResolvedMedia{};
	gSbToast.clear();
	gSbToastUntil = 0;
	gAutoLoadedAtMs = 0;
	gAutoActionDone.assign(gAutoActions.size(), false);
	gState = ST_RESOLVING;
	gStateStartMs = btNowMs();
	gResolveStartMs = gStateStartMs;
	std::string e;
	btLog("app: resolving %s quality=%dp", canon.c_str(), gQuality);
	sbBeginVideo(id);
	gPlayPage = PP_CONTROLS;
	gPlayInfoScroll = 0;
	gPlayRelSel = 0;
	resetListScroll(gPlayRelTop, gPlayRelScroll);
	ensurePlayDetails(id);
	if (!gExtractor.start(canon, gAppRoot, gQuality, e, gAutoClient, gStateDir, false, true))
	{
		gState = ST_ERROR;
		gErrorMsg = e;
	}
	gBottomDirty = true;
}

static void startPlayback(const ResolvedMedia& m, double startPos)
{
	// A new video always starts in Fit; quality/stream refresh for the same video keeps the chosen mode.
	bool keepFill = (gState == ST_RESOLVING && !m.videoId.empty() && gMedia.videoId == m.videoId);
	bool musicOnly = gOfflinePlayback && gOfflineVideoPath.empty() && !gOfflineAudioPath.empty();
	gMedia = m;
	if (!keepFill) gVideoFill = false;
	gMediaLoaded = false;
	gPendingSeek = startPos > 0.5 ? startPos : 0;
	gState = ST_PLAYING;
	gStateStartMs = btNowMs();
	gNotice.clear();
	btLog("app: resolved in %lld ms; starting playback title_len=%zu dur=%.1f start=%.1f adaptive=%d",
	      btNowMs() - gResolveStartMs, m.title.size(), m.duration, gPendingSeek, m.audioUrl.empty() ? 0 : 1);
	gTopArtShown = "#video";
	gPlayerSheetOpen = false;
	gHeadphonePauseMsg = false;
	playui::clearUndo(gUndoState);
	playerIdleReset(btNowMs());
	gThumbs.releaseSmall(gRen);
	gVideoNeedsRedraw = true;
	gTopChromeKey.clear();
	gPlayPage = PP_CONTROLS;
	gPlayInfoScroll = 0;
	gPlayRelSel = 0;
	resetListScroll(gPlayRelTop, gPlayRelScroll);
	recordHistory(m.videoId, m.title, m.uploader, m.duration);
	if (gKidsMode)
		kidsHistoryStart(m.videoId, kidsLookupChannelId(m.videoId), kidsLookupCategoryId(m.videoId), m.duration);
	if (gBench) gLastBenchMs = btNowMs();
	gPlayer.setFillMode(gVideoFill);
	if (musicOnly) musicVisualizerBegin(m.videoId);
	bool visOk = gPlayer.setVisualizer(musicOnly);
	if (!gPlayer.load(m.videoUrl, m.audioUrl))
	{
		gState = ST_ERROR;
		gErrorMsg = std::string("Could not start playback: ") + gHttp.takeLastError();
	}
	else if (musicOnly && !visOk)
	{
		// If the filter graph could not be applied, fall back to the clean audio-only screen.
		gPlayer.setAudioOnly(true);
		gTopArtShown = "#audioonly";
		clearTopScreen();
		gTopChromeKey.clear();
		gTopOverlayDirty = true;
		gVideoNeedsRedraw = false;
	}
	gBottomDirty = true;
}

static void refreshStream(const std::string& why, bool markRetry)
{
	if (gOfflinePlayback)
	{
		btLog("offline: ignoring stream refresh (%s)", why.c_str());
		return;
	}
	double pos = gPlayer.position();
	if (pos < 0.5) pos = 0;
	if (gShortsMode)
	{
		btLog("shorts: refreshing stream at %.1f s (%s)", pos, why.c_str());
		gWatch.finish(pos);
		gShortError.clear();
		gShortsResolving = false;
		gShortsLocalPlayback = false;
		shortsResolveCurrent(true);
		gRetryUsed = markRetry;
		return;
	}
	gWatch.finish(pos);
	gPendingSeek = pos;
	gRetryUsed = markRetry;
	gPreflightRetries = 0;
	gVideoVolUntil = 0;
	gPlayer.stop();
	clearTopScreen();
	gState = ST_RESOLVING;
	gStateStartMs = btNowMs();
	gResolveStartMs = gStateStartMs;
	gNotice = why;
	gErrorMsg.clear();
	gMediaLoaded = false;
	gTopChromeKey.clear();
	gTopOverlayDirty = true;
	btLog("app: refreshing stream at %.1f s (%s)", pos, why.c_str());
	std::string e;
	if (!gExtractor.start(gCanonical, gAppRoot, gQuality, e, 0, gStateDir))
	{
		gState = ST_ERROR;
		gErrorMsg = e;
	}
	gBottomDirty = true;
}

static void stopPlayback()
{
	bool offline = gOfflinePlayback;
	if (gKidsMode) kidsHistoryFinish(gPlayer.position());
	if (!offline) gWatch.finish(gPlayer.position());
	gPlayer.stop();
	clearTopScreen();
	gTopArtShown.clear();
	gPlayerSheetOpen = false;
	gHeadphonePauseMsg = false;
	playui::clearUndo(gUndoState);
	playerIdleClear();
	gThumbs.releaseSmall(gRen);
	gVideoVolUntil = 0;
	gMediaLoaded = false;
	gPendingSeek = 0;
	gNotice.clear();
	gErrorMsg.clear();
	AppState ret = gPlaybackReturn;
	if (!(ret == ST_IDLE || isBrowsingState(ret))) ret = ST_IDLE;
	gState = ret;
	gOfflinePlayback = false;
	gOfflineQuality = 0;
	gOfflineVideoPath.clear();
	gOfflineAudioPath.clear();
	if (ret == ST_IDLE) gNotice = "Stopped";
	else if (ret == ST_HOME)
	{
		if (personalHomeAvailable()) showProfileHome();
		else if (gAuth.signedIn()) reloadHomeFeed(); // refresh TV fallback Home after watching
		else selectHomeTopic(gHomeTopic, true);
	}
	gPlayPage = PP_CONTROLS;
	gBottomDirty = true;
	btLog("app: stopped -> state=%d", (int)ret);
}

static void backToIdle()
{
	if (gExtractor.status() == Extractor::Status::Running) gExtractor.cancel();
	if (gState == ST_PLAYING)
	{
		if (gKidsMode) kidsHistoryFinish(gPlayer.position());
		if (!gOfflinePlayback) gWatch.finish(gPlayer.position());
		gPlayer.stop();
	}
	clearTopScreen();
	gTopArtShown.clear();
	gPlayerSheetOpen = false;
	gHeadphonePauseMsg = false;
	playui::clearUndo(gUndoState);
	playerIdleClear();
	gThumbs.releaseSmall(gRen);
	gVideoVolUntil = 0;
	AppState ret = gPlaybackReturn;
	if (!(ret == ST_IDLE || isBrowsingState(ret))) ret = ST_IDLE;
	gState = ret;
	gOfflinePlayback = false;
	gOfflineQuality = 0;
	gOfflineVideoPath.clear();
	gOfflineAudioPath.clear();
	gMediaLoaded = false;
	gPendingSeek = 0;
	gNotice.clear();
	gErrorMsg.clear();
	if (ret == ST_HOME)
	{
		if (personalHomeAvailable()) showProfileHome();
		else if (gAuth.signedIn()) reloadHomeFeed();
		else selectHomeTopic(gHomeTopic, true);
	}
	gBottomDirty = true;
}

static void shortsUpdatePrefetchPlan()
{
	if (!gShortsMode) return;
	std::vector<std::string> pf, keep;
	if (gShortIndex >= 0 && gShortIndex < (int)gShortItems.size())
	{
		for (int ahead = 1; ahead <= 3; ahead++)
			if (gShortIndex + ahead < (int)gShortItems.size()) pf.push_back(gShortItems[gShortIndex + ahead].videoId);
		for (int i = gShortIndex - 1; i <= gShortIndex + 3; i++)
			if (i >= 0 && i < (int)gShortItems.size()) keep.push_back(gShortItems[i].videoId);
		gShortsPrefetch.setPlan(pf, keep, gShortItems[gShortIndex].videoId);
	}
	else gShortsPrefetch.setPlan({}, {}, "");
}

static void shortsApplyMeta(const ResolvedMedia& m)
{
	if (!btValidVideoId(m.videoId)) return;
	gShortMetaId = m.videoId;
	gShortTitle = m.title;
	gShortChannel = m.uploader;
	gShortDuration = m.duration;
	for (auto& it : gShortItems)
	{
		if (it.videoId == m.videoId)
		{
			if (!m.title.empty()) it.title = m.title;
			if (!m.uploader.empty()) it.channel = m.uploader;
		}
	}
}

static void shortsSelectMetaForIndex()
{
	gShortTitle.clear();
	gShortChannel.clear();
	gShortDuration = 0;
	gShortMetaId.clear();
	if (gShortIndex < 0 || gShortIndex >= (int)gShortItems.size()) return;
	const auto& it = gShortItems[gShortIndex];
	gShortMetaId = it.videoId;
	gShortTitle = it.title;
	gShortChannel = it.channel;
	ShortMediaSnapshot ms = gShortsPrefetch.stateFor(it.videoId);
	if (ms.state == ShortPrefetchState::Ready && ms.media.videoId == it.videoId)
	{
		if (!ms.media.title.empty()) gShortTitle = ms.media.title;
		if (!ms.media.uploader.empty()) gShortChannel = ms.media.uploader;
		gShortDuration = ms.media.duration;
	}
}

static void shortsLogVideoError(const std::string& cause)
{
	if (gShortsVideoErrorLogged) return;
	gShortsVideoErrorLogged = true;
	btLog("shorts: error request=video attempt=%d cause=%s", std::max(1, gShortsVideoAttempt), cause.c_str());
}

static void shortsSetPlaybackError(const std::string& msg)
{
	gShortsResolving = false;
	gShortError = msg;
	gMediaLoaded = false;
	gShortsLocalPlayback = false;
	gShortsVideoFrameValid = false;
	gShortsVideoTexId.clear();
	gWatch.finish(gPlayer.position());
	gPlayer.stop();
	clearTopScreen();
	gBottomDirty = true;
	shortsLogVideoError(msg);
}

static void shortsResolveCurrent(bool verifyStream)
{
	if (!gShortsMode || gShortItems.empty()) return;
	if (gShortIndex < 0 || gShortIndex >= (int)gShortItems.size()) return;
	const std::string id = gShortItems[gShortIndex].videoId;
	if (gExtractor.status() == Extractor::Status::Running) gExtractor.cancel();
	gWatch.finish(gPlayer.position());
	gPlayer.stop();
	gPlayer.setPaused(false);
	clearTopScreen();
	gMediaLoaded = false;
	gMedia = ResolvedMedia{};
	gVideoNeedsRedraw = false;
	gShortsVideoFrameValid = false;
	gShortsVideoTexId.clear();
	gShortsLocalPlayback = false;
	gShortError.clear();
	gShortsResolving = true;
	gBottomDirty = true;
	std::string e;
	std::string url = "https://www.youtube.com/watch?v=" + id;
	btLog("shorts: resolve stream id=%s quality=%dp attempt=%d", id.c_str(), gQuality, std::max(1, gShortsVideoAttempt));
	if (!gExtractor.start(url, gAppRoot, gQuality, e, 0, gStateDir, true, !verifyStream))
	{
		gShortsResolving = false;
		gShortError = e.empty() ? "Could not start stream resolution" : e;
		shortsLogVideoError(gShortError);
		gBottomDirty = true;
	}
}

static void shortsStartLocalPlayback(const ShortMediaSnapshot& ms)
{
	if (!gShortsMode) return;
	if (gShortIndex < 0 || gShortIndex >= (int)gShortItems.size() ||
	    gShortItems[gShortIndex].videoId != ms.media.videoId)
	{
		btLog("shorts: ignoring stale local playback id=%s", ms.media.videoId.c_str());
		return;
	}
	if (gExtractor.status() == Extractor::Status::Running) gExtractor.cancel();
	gShortsResolving = false;
	gShortError.clear();
	gShortsLocalPlayback = true;
	shortsApplyMeta(ms.media);
	gMedia = ms.media;
	gMediaLoaded = false;
	gRetryUsed = false;
	gVideoNeedsRedraw = true;
	gShortsVideoFrameValid = false;
	gShortsVideoTexId.clear();
	gState = ST_PLAYING;
	if (gPlayer.paused()) gPlayer.setPaused(false);
	gPlayer.setFillMode(false);
	if (!gPlayer.load(ms.videoPath, ms.audioPath))
	{
		std::string cause = "could not queue prefetched Short";
		shortsSetPlaybackError(cause);
		return;
	}
	btLog("shorts: play local id=%s resolve=%lld ms download=%lld ms bytes=%lld", ms.media.videoId.c_str(), ms.resolveMs,
	      ms.downloadMs, ms.bytes);
	gBottomDirty = true;
}

static void shortsStartStreamPlayback(const ResolvedMedia& m)
{
	if (!gShortsMode) return;
	if (gShortIndex < 0 || gShortIndex >= (int)gShortItems.size() ||
	    gShortItems[gShortIndex].videoId != m.videoId)
	{
		btLog("shorts: ignoring stale stream playback id=%s", m.videoId.c_str());
		return;
	}
	if (gExtractor.status() == Extractor::Status::Running) gExtractor.cancel();
	gShortsResolving = false;
	gShortsLocalPlayback = false;
	gShortError.clear();
	shortsApplyMeta(m);
	gMedia = m;
	gMediaLoaded = false;
	gVideoNeedsRedraw = true;
	gShortsVideoFrameValid = false;
	gShortsVideoTexId.clear();
	gState = ST_PLAYING;
	if (gPlayer.paused()) gPlayer.setPaused(false);
	gPlayer.setFillMode(false);
	if (!gPlayer.load(m.videoUrl, m.audioUrl))
	{
		shortsSetPlaybackError("could not queue stream");
		return;
	}
	btLog("shorts: play stream id=%s wait=%lld ms", m.videoId.c_str(), btNowMs() - gShortsNavStartMs);
	gBottomDirty = true;
}

static void shortsSelectIndex(int idx, const char* reason)
{
	if (!gShortsMode || gShortItems.empty()) return;
	if (idx < 0 || idx >= (int)gShortItems.size()) return;
	bool sameVideo = gShortIndex == idx && gShortIndex >= 0 && gShortIndex < (int)gShortItems.size() &&
	                 gShortMetaId == gShortItems[gShortIndex].videoId;
	if (!sameVideo) gShortsVideoAttempt = 0;
	gShortsVideoAttempt++;
	gShortsVideoErrorLogged = false;
	gShortsNavStartMs = btNowMs();
	gWatch.finish(gPlayer.position());
	gShortIndex = idx;
	gShortsVideoFrameValid = false;
	gShortsVideoTexId.clear();
	gShortPendingNext = false;
	gRetryUsed = false;
	gShortError.clear();
	gShortNotice.clear();
	gShortNoticeUntil = 0;
	gShortsCommentsOpen = false;
	gShortsCommentAutoMoreArmed = true;
	gShortsCommentScroll = 0;
	gShortsCommentMaxScroll = 0;
	gShortsCommentLayoutId.clear();
	gShortsCommentLayoutCount = 0;
	gShortsCommentLines.clear();
	gShortsCommentHeights.clear();
	gShortsCommentTotalH = 0;
	gShortsPlayStarted = true;
	shortsSelectMetaForIndex();
	btLog("shorts: debug %s (attempt=%d)", shortsui::debugMeta(gShortIndex, gQuality).c_str(), gShortsVideoAttempt);
	if (gShortIndex + 3 >= (int)gShortItems.size() && !gShortFeedEnded && !gShortFeedFailed)
		gShortsFeed.requestMore();
	const std::string id = gShortItems[gShortIndex].videoId;
	ShortMediaSnapshot ms = gShortsPrefetch.stateFor(id);
	bool localOk = ms.state == ShortPrefetchState::Ready && !ms.videoPath.empty() && !ms.audioPath.empty() &&
	               access(ms.videoPath.c_str(), R_OK) == 0 && access(ms.audioPath.c_str(), R_OK) == 0;
	if (localOk)
	{
		btLog("shorts: select idx=%d id=%s source=local (%s)", gShortIndex, id.c_str(), reason ? reason : "?");
		shortsStartLocalPlayback(ms);
	}
	else if (ms.media.videoId == id && ms.media.videoUrl.compare(0, 8, "https://") == 0)
	{
		// The prefetcher already resolved this Short (still resolving/prefetching or marked too long):
		// play straight from the resolved stream URLs instead of running the resolver again. If its
		// small audio track was already prefetched, use that local audio so audio and video start in sync.
		ResolvedMedia sm = ms.media;
		bool localAudio = !ms.audioPath.empty() && access(ms.audioPath.c_str(), R_OK) == 0;
		if (localAudio) sm.audioUrl = ms.audioPath;
		btLog("shorts: select idx=%d id=%s source=stream-resolved audio=%s (%s)", gShortIndex, id.c_str(),
		      localAudio ? "local" : "remote", reason ? reason : "?");
		shortsStartStreamPlayback(sm);
	}
	else
	{
		btLog("shorts: select idx=%d id=%s source=stream (%s)", gShortIndex, id.c_str(), reason ? reason : "?");
		shortsResolveCurrent();
	}
	shortsUpdatePrefetchPlan();
	gBottomDirty = true;
	gShortsTopUiDirty = true;
	gShortsTopOverlayDirty = true;
}

static void shortsRetryFeed()
{
	if (!gShortsMode) return;
	if (gShortsFeedAttempt <= 0) gShortsFeedAttempt = 1;
	else gShortsFeedAttempt++;
	gShortsFeedErrorLogged = false;
	gShortFeedFailed = false;
	gShortFeedError.clear();
	gShortFeedLoading = true;
	gShortError.clear();
	gShortsFeed.retry();
	gBottomDirty = true;
	gShortsTopUiDirty = true;
	gShortsTopOverlayDirty = true;
	btLog("shorts: feed retry requested attempt=%d", gShortsFeedAttempt);
}

static void shortsRetryComments()
{
	if (!gShortsMode || !gShortsCommentsOpen || gShortItems.empty() || gShortIndex < 0 ||
	    gShortIndex >= (int)gShortItems.size())
		return;
	const std::string id = gShortItems[gShortIndex].videoId;
	if (gShortsCommentsAttemptId != id)
	{
		gShortsCommentsAttemptId = id;
		gShortsCommentsAttempt = 0;
	}
	gShortsCommentsAttempt++;
	gShortsCommentsErrorLogged = false;
	gShortsComments.open(id);
	gBottomDirty = true;
	btLog("shorts: comments retry requested attempt=%d", gShortsCommentsAttempt);
}

static void shortsRetryVideo()
{
	if (!gShortsMode || gShortItems.empty()) return;
	gShortError.clear();
	gShortsVideoErrorLogged = false;
	shortsSelectIndex(gShortIndex, "retry");
}

static void shortsNavigate(int dir)
{
	if (!gShortsMode) return;
	if (gShortItems.empty())
	{
		return;
	}
	if (gShortsCommentsOpen)
	{
		gShortsCommentsOpen = false;
		gBottomDirty = true;
	}
	if (dir > 0)
	{
		if (gShortIndex + 1 < (int)gShortItems.size()) shortsSelectIndex(gShortIndex + 1, "next");
		else if (!gShortFeedEnded)
		{
			if (gShortFeedFailed) gShortsFeed.retry();
			else gShortsFeed.requestMore();
			gShortPendingNext = true;
			gShortNotice = "Loading more Shorts...";
			gShortNoticeUntil = btNowMs() + 4000;
			gBottomDirty = true;
		}
		else
		{
			gShortNotice = "End of Shorts";
			gShortNoticeUntil = btNowMs() + 2000;
			gBottomDirty = true;
		}
	}
	else if (dir < 0)
	{
		if (gShortIndex > 0) shortsSelectIndex(gShortIndex - 1, "prev");
	}
}

static void shortsSetCommentsOpen(bool open)
{
	if (!gShortsMode) return;
	if (open)
	{
		if (gShortItems.empty() || gShortIndex < 0 || gShortIndex >= (int)gShortItems.size()) return;
		const std::string id = gShortItems[gShortIndex].videoId;
		if (gShortsCommentsAttemptId != id)
		{
			gShortsCommentsAttemptId = id;
			gShortsCommentsAttempt = 0;
		}
		gShortsCommentsAttempt++;
		gShortsCommentsErrorLogged = false;
		gShortsCommentsOpen = true;
		gShortsCommentAutoMoreArmed = true;
		gShortsCommentScroll = 0;
		gShortsCommentMaxScroll = 0;
		gShortsCommentLayoutId.clear();
		gShortsCommentLayoutCount = 0;
		gShortsCommentLines.clear();
		gShortsCommentHeights.clear();
		gShortsCommentTotalH = 0;
		gShortsComments.open(id);
		btLog("shorts: comments open id=%s attempt=%d", id.c_str(), gShortsCommentsAttempt);
	}
	else
	{
		gShortsCommentsOpen = false;
		btLog("shorts: comments close");
	}
	gBottomDirty = true;
}

static void shortsToggleScreens()
{
	if (!gShortsMode) return;
	bool wasPaused = gPlayer.paused();
	double wasPos = gPlayer.position();
	double wasVol = gPlayer.volume();
	gShortsVideoOnBottom = !gShortsVideoOnBottom;
	gPlayer.setVideoRotate(gShortsVideoOnBottom ? 0 : gShortsRot);
	// Changing mpv's rotation must never change the playback session. Re-assert pause/volume if the
	// backend reported a transient state; position stays with mpv (no seek/reload).
	if (gPlayer.paused() != wasPaused) gPlayer.setPaused(wasPaused);
	if (std::fabs(gPlayer.volume() - wasVol) > 0.01) gPlayer.adjustVolume(wasVol - gPlayer.volume());
	btLog("shorts: screens swapped video=%s paused=%d pos=%.2f vol=%.0f (before paused=%d pos=%.2f vol=%.0f)",
	      gShortsVideoOnBottom ? "bottom" : "top", gPlayer.paused() ? 1 : 0, gPlayer.position(), gPlayer.volume(),
	      wasPaused ? 1 : 0, wasPos, wasVol);
	if (!gShortsVideoOnBottom && gTop && gGl && gTopGlOk)
	{
		SDL_GL_MakeCurrent(gTop, gGl);
		topGlSetOverlay(nullptr, 0, 0);
	}
	std::string curId = (!gShortItems.empty() && gShortIndex >= 0 && gShortIndex < (int)gShortItems.size())
	                        ? gShortItems[gShortIndex].videoId
	                        : std::string();
	if (!gShortsVideoOnBottom || !gShortsVideoFrameValid || gShortsVideoTexId != curId || !gMediaLoaded)
	{
		gShortsVideoFrameValid = false;
		if (gShortsVideoTexId != curId) gShortsVideoTexId.clear();
	}
	gShortsTopUiDirty = true;
	gShortsBottomOverlayDirty = true;
	gShortsTopOverlayDirty = true;
	gShortsSeenOverlayKey = 0;
	gVideoNeedsRedraw = true;
	gBottomDirty = true;
}

static std::string signedOutShortsSeed()
{
	if (gAuth.signedIn() || gKidsMode) return "";
	static uint64_t rotation = 0;
	std::vector<std::string> seeds = gProfile.shortsSeedIds(16);
	for (const auto& h : gHistory)
	{
		if (!btValidVideoId(h.videoId)) continue;
		if (std::find(seeds.begin(), seeds.end(), h.videoId) == seeds.end())
		{
			if (seeds.size() >= 24) break;
			seeds.push_back(h.videoId);
		}
	}
	if (seeds.empty()) return "";
	return seeds[(rotation++) % seeds.size()];
}

static void enterShortsMode(const std::string& seedVideoId)
{
	if (gKidsMode) { btLog("kids: blocked Shorts"); return; }
	if (gShortsMode) return;
	AppState ret = gState;
	if (!isBrowsingState(ret)) ret = ST_HOME;
	gShortsReturnState = ret;
	if (gExtractor.status() == Extractor::Status::Running) gExtractor.cancel();
	gPlayer.stop();
	gPlayer.setFillMode(false);
	gPlayer.setVisualizer(false);
	shortsSwapCleanup();
	gPlayer.setVideoRotate(gShortsVideoOnBottom ? 0 : gShortsRot);
	gPlayer.setLoopFile(true);
	gPlayer.setSpeed(1.0);
	gPlayer.setPaused(false);
	if (gTop && gGl && gTopGlOk)
	{
		SDL_GL_MakeCurrent(gTop, gGl);
		topGlSetOverlay(nullptr, 0, 0);
	}
	clearTopScreen();
	gTopChromeKey.clear();
	gTopArtShown.clear();
	gTopOverlayDirty = false;
	gVideoNeedsRedraw = false;
	gShortsMode = true;
	gState = ST_PLAYING;
	gMediaLoaded = false;
	gMedia = ResolvedMedia{};
	gShortItems.clear();
	gShortIndex = 0;
	gShortPendingNext = false;
	gShortsPlayStarted = false;
	gShortsResolving = false;
	gShortsLocalPlayback = false;
	gShortError.clear();
	gShortNotice.clear();
	gShortNoticeUntil = 0;
	gShortTitle.clear();
	gShortChannel.clear();
	gShortMetaId.clear();
	gShortDuration = 0;
	gShortFeedLoading = false;
	gShortFeedFailed = false;
	gShortFeedEnded = false;
	gShortFeedError.clear();
	gShortsCommentsOpen = false;
	gShortsCommentScroll = 0;
	gShortsCommentMaxScroll = 0;
	gShortsCommentLayoutId.clear();
	gShortsCommentLayoutCount = 0;
	gShortsCommentLines.clear();
	gShortsCommentHeights.clear();
	gShortsCommentTotalH = 0;
	gShortsSeenFeedVer = 0;
	gShortsSeenPrefetchVer = 0;
	gShortsSeenCommentsVer = 0;
	gShortsTopUiDirty = true;
	gShortsBottomOverlayDirty = true;
	gShortsTopOverlayDirty = true;
	gShortsSeenOverlayKey = 0;
	gShortsVideoFrameValid = false;
	gShortsVideoTexId.clear();
	gShortsFeedAttempt = 1;
	gShortsFeedErrorLogged = false;
	gShortsCommentsAttempt = 0;
	gShortsCommentsAttemptId.clear();
	gShortsCommentsErrorLogged = false;
	gShortsVideoAttempt = 0;
	gShortsVideoErrorLogged = false;
	gShortsSpinTickMs = 0;
	gLastDrawnSec = -1;
	gVideoNeedsRedraw = true;
	gSbToast.clear();
	gSbToastUntil = 0;
	gRetryUsed = false;
	gPendingSeek = 0;
	gAutoLoadedAtMs = 0;
	gAutoActionDone.assign(gAutoActions.size(), false);
	gShortsActionsBaseMs = 0;
	gShortsEnterMs = btNowMs();
	gShortsPrefetch.start(gAppRoot, gStateDir, gQuality);
	std::string shortsSeed = btValidVideoId(seedVideoId) ? seedVideoId : signedOutShortsSeed();
	gShortsFeed.start(shortsSeed, btValidVideoId(seedVideoId));
	btLog("shorts: enter rot=%d quality=%dp video=%s seed=%d", gShortsRot, gQuality,
	      gShortsVideoOnBottom ? "bottom" : "top", btValidVideoId(shortsSeed) ? 1 : 0);
	gBottomDirty = true;
}

static void exitShortsMode()
{
	if (!gShortsMode) return;
	btLog("shorts: exit elapsed=%lld ms items=%zu idx=%d", btNowMs() - gShortsEnterMs, gShortItems.size(), gShortIndex);
	gWatch.finish(gPlayer.position());
	gShortsMode = false;
	gShortsFeed.stop();
	gShortsPrefetch.stop();
	if (gExtractor.status() == Extractor::Status::Running) gExtractor.cancel();
	gPlayer.stop();
	gPlayer.setFillMode(false);
	gPlayer.setVisualizer(false);
	gPlayer.setLoopFile(false);
	gPlayer.setVideoRotate(0);
	gPlayer.setPaused(false);
	clearTopScreen();
	if (gTop && gGl && gTopGlOk)
	{
		SDL_GL_MakeCurrent(gTop, gGl);
		topGlSetOverlay(nullptr, 0, 0);
	}
	if (gRen)
	{
		SDL_SetRenderTarget(gRen, nullptr);
		SDL_RenderSetLogicalSize(gRen, UI_W, UI_H);
	}
	shortsSwapCleanup();
	gTopChromeKey.clear();
	gHintKey.clear();
	gTopArtShown.clear();
	gTopOverlayDirty = false;
	gVideoNeedsRedraw = false;
	gMediaLoaded = false;
	gMedia = ResolvedMedia{};
	gShortsResolving = false;
	gShortsLocalPlayback = false;
	gShortItems.clear();
	gShortsCommentsOpen = false;
	gShortError.clear();
	gShortNotice.clear();
	gShortsPlayStarted = false;
	gShortsFeedAttempt = 0;
	gShortsFeedErrorLogged = false;
	gShortsVideoAttempt = 0;
	gShortsVideoErrorLogged = false;
	gShortsVideoFrameValid = false;
	gShortsVideoTexId.clear();
	gShortsTopOverlayDirty = true;
	gShortsSeenOverlayKey = 0;
	gState = isBrowsingState(gShortsReturnState) ? gShortsReturnState : ST_HOME;
	if (gState == ST_HOME && (!gHomeLoaded || homeItems().empty()) && !gHomeLoading)
	{
		if (personalHomeAvailable()) showProfileHome();
		else if (gAuth.signedIn()) reloadHomeFeed();
		else selectHomeTopic(gHomeTopic, true);
	}
	gBottomDirty = true;
	btLog("shorts: exited -> state=%d", (int)gState);
}

static void shortsPollServices()
{
	if (!gShortsMode) return;
	// Hold prefetch downloads until the current Short has played for a bit, so rapid swiping streams the already
	// resolved Shorts with full bandwidth (no download contention) while settled viewers still get local prefetch.
	bool streamSettled = gMediaLoaded && gAutoLoadedAtMs > 0 && btNowMs() - gAutoLoadedAtMs >= 1500;
	gShortsPrefetch.setDownloadGate(streamSettled || gShortsLocalPlayback || !gShortError.empty());
	// Audio is much smaller than video: after the current Short is loaded, prefetch its audio track (serialized
	// in swipe order) so the next swipe can pair local audio with streaming video without sound delay.
	gShortsPrefetch.setAudioGate(gMediaLoaded || gShortsLocalPlayback || !gShortError.empty());
	ShortFeedSnapshot fs = gShortsFeed.snapshot();
	if (fs.version != gShortsSeenFeedVer)
	{
		gShortsSeenFeedVer = fs.version;
		bool grew = fs.items.size() > gShortItems.size();
		std::vector<ShortFeedItem> merged;
		merged.reserve(fs.items.size());
		for (const auto& n : fs.items)
		{
			ShortFeedItem m = n;
			if (shortItemIsBlocked(m))
				continue;
			if (m.title.empty() || m.channel.empty())
			{
				for (const auto& o : gShortItems)
				{
					if (o.videoId != n.videoId) continue;
					if (m.title.empty()) m.title = o.title;
					if (m.channel.empty()) m.channel = o.channel;
					break;
				}
			}
			if (shortItemIsBlocked(m)) continue;
			merged.push_back(std::move(m));
		}
		gShortItems.swap(merged);
		gShortFeedLoading = fs.loading;
		gShortFeedFailed = fs.failed;
		gShortFeedEnded = fs.ended;
		gShortFeedError = fs.error;
		if (fs.failed)
		{
			if (!gShortsFeedErrorLogged)
			{
				gShortsFeedErrorLogged = true;
				btLog("shorts: error request=feed attempt=%d cause=%s", std::max(1, gShortsFeedAttempt),
				      fs.error.empty() ? "unknown" : fs.error.c_str());
			}
		}
		else
		{
			gShortsFeedErrorLogged = false;
		}
		shortsUpdatePrefetchPlan();
		if (!gShortsPlayStarted && !gShortItems.empty())
		{
			gShortsPlayStarted = true;
			shortsSelectIndex(0, "feed");
		}
		else if (grew)
		{
			if (gShortPendingNext && gShortIndex + 1 < (int)gShortItems.size())
			{
				gShortPendingNext = false;
				gShortNotice.clear();
				gShortNoticeUntil = 0;
				shortsSelectIndex(gShortIndex + 1, "next");
			}
			else if (gShortIndex + 3 >= (int)gShortItems.size() && !gShortFeedEnded && !gShortFeedFailed)
			{
				gShortsFeed.requestMore();
			}
		}
		gBottomDirty = true;
		btLog("shorts: ui feed items=%zu loading=%d failed=%d ended=%d idx=%d", gShortItems.size(), gShortFeedLoading ? 1 : 0,
		      gShortFeedFailed ? 1 : 0, gShortFeedEnded ? 1 : 0, gShortIndex);
	}
	uint64_t pv = gShortsPrefetch.version();
	if (pv != gShortsSeenPrefetchVer)
	{
		gShortsSeenPrefetchVer = pv;
		if (!gShortItems.empty() && gShortIndex >= 0 && gShortIndex < (int)gShortItems.size())
		{
			int lo = std::max(0, gShortIndex - 1), hi = std::min((int)gShortItems.size() - 1, gShortIndex + 3);
			for (int i = lo; i <= hi; i++)
			{
				const std::string vid = gShortItems[i].videoId;
				ShortMediaSnapshot ms = gShortsPrefetch.stateFor(vid);
				if (ms.media.videoId != vid) continue;
				if (!ms.media.title.empty() && gShortItems[i].title.empty()) gShortItems[i].title = ms.media.title;
				if (!ms.media.uploader.empty() && gShortItems[i].channel.empty()) gShortItems[i].channel = ms.media.uploader;
				if (i == gShortIndex && gShortMetaId == vid)
				{
					if (!ms.media.title.empty()) gShortTitle = ms.media.title;
					if (!ms.media.uploader.empty()) gShortChannel = ms.media.uploader;
					if (ms.media.duration > 0) gShortDuration = ms.media.duration;
				}
			}
		}
		gBottomDirty = true;
	}
	uint64_t cv = gShortsComments.version();
	if (cv != gShortsSeenCommentsVer)
	{
		gShortsSeenCommentsVer = cv;
		gBottomDirty = true;
	}
	if (gShortsCommentsOpen && !gShortItems.empty() && gShortIndex >= 0 && gShortIndex < (int)gShortItems.size())
	{
		ShortCommentsSnapshot cs = gShortsComments.snapshot(gShortItems[gShortIndex].videoId);
		if (cs.state == ShortCommentsState::Failed && cs.comments.empty() && !gShortsCommentsErrorLogged)
		{
			gShortsCommentsErrorLogged = true;
			btLog("shorts: error request=comments attempt=%d cause=%s", std::max(1, gShortsCommentsAttempt),
			      cs.error.empty() ? "unknown" : cs.error.c_str());
		}
		if (cs.state == ShortCommentsState::Ready && cs.hasMore && cs.error.empty() && gShortsCommentAutoMoreArmed &&
		    gShortsCommentMaxScroll > 0 && gShortsCommentScroll >= gShortsCommentMaxScroll - 2)
		{
			gShortsCommentAutoMoreArmed = false;
			gShortsComments.loadMore(gShortItems[gShortIndex].videoId);
		}
	}
}

static void commentsPollNormal()
{
	if (gKidsMode) return;
	if (gShortsMode) return;
	if (gState != ST_PLAYING || gPlayPage != PP_COMMENTS) return;
	uint64_t cv = gShortsComments.version();
	if (cv != gShortsSeenCommentsVer)
	{
		gShortsSeenCommentsVer = cv;
		gBottomDirty = true;
	}
	if (!btValidVideoId(gMedia.videoId)) return;
	if (gPlayCommentsAutoMoreArmed && gPlayCommentsMaxScroll > 0 && gPlayCommentsScroll >= gPlayCommentsMaxScroll - 2)
	{
		ShortCommentsSnapshot cs = gShortsComments.snapshot(gMedia.videoId);
		if (cs.state == ShortCommentsState::Ready && cs.hasMore && cs.error.empty())
		{
			gPlayCommentsAutoMoreArmed = false;
			gShortsComments.loadMore(gMedia.videoId);
		}
	}
}

static void shortsHandleAction(int action, int value)
{
	(void)value;
	if (!gShortsMode) return;
	switch (action)
	{
	case HA_SHORTS_EXIT: exitShortsMode(); break;
	case HA_SHORTS_HOME:
		gShortsReturnState = ST_HOME;
		exitShortsMode();
		break;
	case HA_SHORTS_PREV: shortsNavigate(-1); break;
	case HA_SHORTS_NEXT: shortsNavigate(1); break;
	case HA_SHORTS_PAUSE:
		if (gState == ST_PLAYING && gMediaLoaded && gShortError.empty() && !shortsCurrentLoading())
		{
			gPlayer.togglePause();
			gVideoNeedsRedraw = true;
			gBottomDirty = true;
			gShortsTopOverlayDirty = true;
		}
		break;
	case HA_SHORTS_COMMENTS: shortsSetCommentsOpen(true); break;
	case HA_SHORTS_VOL_DOWN:
		if (gState == ST_PLAYING) adjustVideoVolume(-5);
		break;
	case HA_SHORTS_VOL_UP:
		if (gState == ST_PLAYING) adjustVideoVolume(5);
		break;
	case HA_SHORTS_CLOSE_COMMENTS: shortsSetCommentsOpen(false); break;
	case HA_SHORTS_MORE:
		if (gShortsCommentsOpen && !gShortItems.empty() && gShortIndex >= 0 && gShortIndex < (int)gShortItems.size())
			gShortsComments.retryMore(gShortItems[gShortIndex].videoId);
		break;
	case HA_SHORTS_COMMENTS_RETRY:
		shortsRetryComments();
		break;
	case HA_SHORTS_RETRY:
		if (!gShortError.empty()) shortsRetryVideo();
		break;
	case HA_SHORTS_RETRY_FEED:
		shortsRetryFeed();
		break;
	case HA_SHORTS_ENTER:
		if (!gShortsMode && isBrowsingState(gState)) enterShortsMode();
		break;
	case HA_SHORTS_SWAP:
		shortsToggleScreens();
		break;
	default: break;
	}
}

static int shortsUiDirection(int b)
{
	if (b != LB_UP && b != LB_DOWN && b != LB_LEFT && b != LB_RIGHT) return b;
	// Match the touch coordinate mapping for the rotated portrait Shorts UI: physical D-pad
	// presses are converted into logical screen directions before handling.
	if (gShortsRot == 90)
	{
		if (b == LB_UP) return LB_LEFT;
		if (b == LB_DOWN) return LB_RIGHT;
		if (b == LB_LEFT) return LB_DOWN;
		return LB_UP; // LB_RIGHT
	}
	if (b == LB_UP) return LB_RIGHT;
	if (b == LB_DOWN) return LB_LEFT;
	if (b == LB_LEFT) return LB_UP;
	return LB_DOWN; // LB_RIGHT
}

static void shortsScrollComments(int delta)
{
	gShortsCommentScroll = std::max(0, std::min(gShortsCommentMaxScroll, gShortsCommentScroll + delta));
	gShortsCommentAutoMoreArmed = true;
	gBottomDirty = true;
}

static void shortsPressButton(int b)
{
	if (!gShortsMode) return;
	b = shortsUiDirection(b);
	if (b == LB_L3) { shortsToggleScreens(); return; }
	// Keep the existing L/R behaviour: dock page switching when comments are closed; comments stay on the
	// controls panel and D-pad left/right navigate once comments are open (handled below).
	if (!gShortsCommentsOpen && (b == LB_L || b == LB_R))
	{
		switchDockPage(b == LB_R ? 1 : -1);
		return;
	}
	if (gShortsCommentsOpen)
	{
		if (b == LB_B) { shortsSetCommentsOpen(false); return; }
		if (b == LB_A || b == LB_START)
		{
			if (!gShortItems.empty() && gShortIndex >= 0 && gShortIndex < (int)gShortItems.size())
			{
				ShortCommentsSnapshot cs = gShortsComments.snapshot(gShortItems[gShortIndex].videoId);
				if (cs.state == ShortCommentsState::Failed && cs.comments.empty()) shortsRetryComments();
			}
			return;
		}
		if (b == LB_UP) { shortsScrollComments(-70); return; }
		if (b == LB_DOWN) { shortsScrollComments(70); return; }
		if (b == LB_L || b == LB_LEFT)
		{
			shortsSetCommentsOpen(false);
			shortsNavigate(-1);
			return;
		}
		if (b == LB_R || b == LB_RIGHT)
		{
			shortsSetCommentsOpen(false);
			shortsNavigate(1);
			return;
		}
		if (b == LB_L2) { shortsScrollComments(-240); return; }
		if (b == LB_R2) { shortsScrollComments(240); return; }
		return;
	}

	if (b == LB_B)
	{
		if (shortsui::actionOnB(false) == shortsui::BAction::ExitShorts) exitShortsMode();
		return;
	}
	const bool feedErr = shortsFeedErrorShowing();
	const bool videoErr = shortsVideoErrorShowing();
	if (b == LB_A || b == LB_START)
	{
		shortsui::AAction act = shortsui::actionOnA(feedErr, false, false, videoErr, shortsCurrentLoading());
		if (act == shortsui::AAction::RetryFeed) shortsRetryFeed();
		else if (act == shortsui::AAction::RetryVideo) shortsRetryVideo();
		else if (act == shortsui::AAction::TogglePause && gState == ST_PLAYING && gMediaLoaded)
		{
			gPlayer.togglePause();
			gVideoNeedsRedraw = true;
			gBottomDirty = true;
			gShortsTopOverlayDirty = true;
		}
		return;
	}
	if (b == LB_X)
	{
		if (!feedErr && !videoErr) shortsSetCommentsOpen(true);
		return;
	}
	if (b == LB_UP || b == LB_LEFT || b == LB_L2)
	{
		shortsNavigate(-1);
		return;
	}
	if (b == LB_DOWN || b == LB_RIGHT || b == LB_R2)
	{
		shortsNavigate(1);
		return;
	}
}

static bool shortsFindHit(int x, int y, Hit& out)
{
	for (auto it = gHits.rbegin(); it != gHits.rend(); ++it)
	{
		const SDL_Rect& r = it->r;
		if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
		{
			out = *it;
			return true;
		}
	}
	return false;
}

static void shortsTouchDown(int x, int y)
{
	if (!gShortsMode) return;
	gShortsTouchHasButton = false;
	gShortsTouchDrag = false;
	gShortsTouchSwipe = false;
	gShortsTouchMoved = false;
	gShortsTouchSwipeUsed = false;
	gShortsTouchStartX = x;
	gShortsTouchStartY = y;
	gShortsTouchLastY = y;
	Hit h;
	if (shortsFindHit(x, y, h))
	{
		if (h.action == HA_SHORTS_DRAG)
		{
			gShortsTouchDrag = true;
			gShortsTouchLastY = y;
		}
		else if (h.action != 0)
		{
			gShortsTouchHasButton = true;
			gShortsTouchAction = h.action;
			gShortsTouchValue = h.value;
		}
		return;
	}
	if (gShortsCommentsOpen && !gShortsVideoOnBottom)
	{
		if (x >= 8 && x <= 472 && y >= 62 && y <= 636)
		{
			gShortsTouchDrag = true;
			gShortsTouchLastY = y;
		}
	}
	else if (gShortsCommentsOpen && gShortsVideoOnBottom)
	{
		// Default layout: comments live on the non-touch top panel; drag on the video screen scrolls
		// them and a tap closes comments (without showing any controls on the clean video screen).
		gShortsTouchDrag = true;
		gShortsTouchLastY = y;
	}
	else gShortsTouchSwipe = true;
}

static void shortsTouchMove(int x, int y)
{
	if (!gShortsMode) return;
	if (gShortsTouchHasButton)
	{
		if (std::abs(x - gShortsTouchStartX) > 18 || std::abs(y - gShortsTouchStartY) > 18)
		{
			gShortsTouchHasButton = false;
			gShortsTouchMoved = true;
			if (!gShortsCommentsOpen && std::abs(y - gShortsTouchStartY) > std::abs(x - gShortsTouchStartX) &&
			    std::abs(y - gShortsTouchStartY) >= 32)
			{
				gShortsTouchSwipeUsed = true;
				shortsNavigate(y < gShortsTouchStartY ? 1 : -1);
			}
		}
		return;
	}
	if (gShortsTouchDrag)
	{
		int dy = y - gShortsTouchLastY;
		gShortsTouchLastY = y;
		if (dy != 0)
		{
			gShortsCommentScroll = std::max(0, std::min(gShortsCommentMaxScroll, gShortsCommentScroll - dy));
			gShortsCommentAutoMoreArmed = true;
			gShortsTouchMoved = true;
			gBottomDirty = true;
		}
		return;
	}
	if (gShortsTouchSwipe && !gShortsTouchSwipeUsed)
	{
		int dx = x - gShortsTouchStartX, dy = y - gShortsTouchStartY;
		if (std::abs(dy) >= 34 && std::abs(dy) > std::abs(dx))
		{
			gShortsTouchSwipeUsed = true;
			gShortsTouchMoved = true;
			shortsNavigate(dy < 0 ? 1 : -1);
		}
	}
}

static void shortsTouchUp(int x, int y)
{
	(void)x;
	(void)y;
	if (!gShortsMode) return;
	if (gShortsTouchHasButton && !gShortsTouchMoved) shortsHandleAction(gShortsTouchAction, gShortsTouchValue);
	else if (gShortsVideoOnBottom)
	{
		shortsui::VideoTapAction tap = shortsui::videoTapAction(gShortsCommentsOpen, shortsCurrentLoading(), gMediaLoaded);
		if (tap == shortsui::VideoTapAction::CloseComments && !gShortsTouchMoved)
		{
			shortsSetCommentsOpen(false);
		}
		else if (tap == shortsui::VideoTapAction::TogglePause && gShortsTouchSwipe && !gShortsTouchMoved &&
		         !gShortsTouchSwipeUsed && gState == ST_PLAYING)
		{
			gPlayer.togglePause();
			gVideoNeedsRedraw = true;
			gBottomDirty = true;
			gShortsTopOverlayDirty = true;
		}
	}
	gShortsTouchHasButton = false;
	gShortsTouchDrag = false;
	gShortsTouchSwipe = false;
	gShortsTouchMoved = false;
	gShortsTouchSwipeUsed = false;
}

static void processExtractor()
{
	if (gShortsMode)
	{
		if (gExtractor.status() == Extractor::Status::Done)
		{
			if (!gShortsResolving) return;
			const ResolvedMedia& m = gExtractor.media();
			if (!gShortItems.empty() && gShortIndex >= 0 && gShortIndex < (int)gShortItems.size() &&
			    m.videoId == gShortItems[gShortIndex].videoId)
			{
				gShortsResolving = false;
				shortsStartStreamPlayback(m);
			}
			else
			{
				gShortsResolving = false;
				gShortError = "Stream resolver returned an unexpected video";
				shortsLogVideoError(gShortError + " expected=" +
				                    (gShortItems.empty() ? std::string("?") : gShortItems[gShortIndex].videoId) +
				                    " got=" + m.videoId);
				clearTopScreen();
				gBottomDirty = true;
			}
			return;
		}
		if (gExtractor.status() == Extractor::Status::Failed)
		{
			if (!gShortsResolving) return;
			std::string e = gExtractor.error();
			if (e == "Cancelled") return;
			gShortsResolving = false;
			gShortError = e.empty() ? "Extraction failed" : e;
			std::string he = gHttp.takeLastError();
			if (!he.empty()) gShortError += " (" + he + ")";
			shortsLogVideoError(gShortError);
			clearTopScreen();
			gMediaLoaded = false;
			gShortsLocalPlayback = false;
			gShortsVideoFrameValid = false;
			gShortsVideoTexId.clear();
			gBottomDirty = true;
			return;
		}
		return;
	}
	if (gState == ST_RESOLVING && gExtractor.status() == Extractor::Status::Done)
	{
		const ResolvedMedia& m = gExtractor.media();
		// Fast-resolver results skip the duplicate sequential probe on the UI thread: unverified fast
		// URLs go straight to mpv and a playback error re-resolves with URL verification; yt-dlp results
		// still get the preflight probe (and TV-client retry) before playback.
		HttpStreams::ProbeResult pr = HttpStreams::ProbeOk;
		if (!gExtractor.urlsVerified() && !gExtractor.usedFastResolver())
		{
			pr = gHttp.probeUrl(m.videoUrl);
			if (pr == HttpStreams::ProbeOk && !m.audioUrl.empty()) pr = gHttp.probeUrl(m.audioUrl);
		}
		if (pr == HttpStreams::ProbeDenied)
		{
			if (gPreflightRetries < 2)
			{
				gPreflightRetries++;
				int nextClient = gPreflightRetries >= 2 ? 1 : 0;
				btLog("app: extracted URL is restricted (HTTP 403 beyond the first MiB) - re-extracting (retry %d/2, client=%s)",
				      gPreflightRetries, nextClient ? "tv" : "visionos");
				gNotice = nextClient ? "Restricted URL - retrying with fallback extractor..." : "YouTube returned a restricted stream URL - retrying extraction...";
				std::string e;
				gResolveStartMs = btNowMs();
				if (!gExtractor.start(gCanonical, gAppRoot, gQuality, e, nextClient, gStateDir))
				{
					gState = ST_ERROR;
					gErrorMsg = e;
				}
				gBottomDirty = true;
				return;
			}
			gState = ST_ERROR;
			gErrorMsg = "YouTube returned a restricted stream URL (HTTP 403). Press Y to retry.";
			gBottomDirty = true;
			btLog("app: stream URL restricted after %d extraction attempts", gPreflightRetries + 1);
			return;
		}
		startPlayback(gExtractor.media(), gPendingSeek);
	}
	else if (gState == ST_RESOLVING && gExtractor.status() == Extractor::Status::Failed)
	{
		std::string e = gExtractor.error();
		if (e == "Cancelled")
		{
			AppState ret = gPlaybackReturn;
			if (!(ret == ST_IDLE || isBrowsingState(ret))) ret = ST_IDLE;
			gState = ret;
			gNotice = ret == ST_IDLE ? "Extraction cancelled" : "";
		}
		else
		{
			std::string he = gHttp.takeLastError();
			gState = ST_ERROR;
			gErrorMsg = e + (he.empty() ? "" : " (" + he + ")");
			btLog("app: resolve failed: %s", gErrorMsg.c_str());
		}
		gBottomDirty = true;
	}
}

static void failPlayback(const std::string& msg)
{
	if (gKidsMode) kidsHistoryFinish(gPlayer.position());
	if (!gOfflinePlayback) gWatch.finish(gPlayer.position());
	gPlayer.stop();
	clearTopScreen();
	gTopArtShown.clear();
	gPlayerSheetOpen = false;
	gHeadphonePauseMsg = false;
	playui::clearUndo(gUndoState);
	playerIdleClear();
	gThumbs.releaseSmall(gRen);
	gVideoNeedsRedraw = false;
	gVideoVolUntil = 0;
	gMediaLoaded = false;
	gState = ST_ERROR;
	gErrorMsg = msg;
	gBottomDirty = true;
}

static void processPlayerEvents()
{
	for (;;)
	{
		Player::Event ev = gPlayer.takeEvent();
		if (ev.kind == Player::Event::None) break;
		if (ev.kind == Player::Event::FileLoaded)
		{
			if (gShortsMode)
			{
				bool currentFile = !gShortItems.empty() && gShortIndex >= 0 && gShortIndex < (int)gShortItems.size() &&
				                   gMedia.videoId == gShortItems[gShortIndex].videoId;
				if (!currentFile)
				{
					btLog("shorts: ignoring stale file loaded id=%s", gMedia.videoId.c_str());
					continue;
				}
				long long nowMs = btNowMs();
				gMediaLoaded = true;
				gAutoLoadedAtMs = nowMs;
				gLastDrawnSec = -1;
				gShortsVideoFrameValid = false;
				gShortsVideoTexId.clear();
				gVideoNeedsRedraw = true;
				gBottomDirty = true;
				gShortsTopOverlayDirty = true;
				if (!gShortsActionsBaseMs) gShortsActionsBaseMs = nowMs;
				gLastProgressPos = -1;
				gLastProgressMs = nowMs;
				gLoadErrSeq = gHttp.errorSeq();
				gLoadAuthSeq = gHttp.authErrorSeq();
				gNotice.clear();
				btLog("shorts: file loaded in %lld ms (local=%d duration=%.1f pos=%.1f)", nowMs - gShortsNavStartMs,
				      gShortsLocalPlayback ? 1 : 0, gPlayer.duration(), gPlayer.position());
				if (gPrefHistorySync && gAuth.signedIn() && !gKidsMode && btValidVideoId(gMedia.videoId))
				{
					double len = gMedia.duration > 0 ? gMedia.duration : gPlayer.duration();
					gWatch.begin(gMedia.videoId, std::max(0.0, gPlayer.position()), len);
				}
				if (gBench) logBench("loaded");
				continue;
			}
			gMediaLoaded = true;
			gAutoLoadedAtMs = btNowMs();
			gLastProgressPos = -1;
			gLastProgressMs = btNowMs();
			gLoadErrSeq = gHttp.errorSeq();
			gLoadAuthSeq = gHttp.authErrorSeq();
			double startPos = gPendingSeek > 0.5 ? gPendingSeek : gPlayer.position();
			if (gPendingSeek > 0.5)
			{
				gPlayer.seekAbsolute(gPendingSeek);
				gPendingSeek = 0;
			}
			if (!gOfflinePlayback && gPrefHistorySync && gAuth.signedIn() && !gKidsMode && btValidVideoId(gMedia.videoId))
			{
				double len = gMedia.duration > 0 ? gMedia.duration : gPlayer.duration();
				gWatch.begin(gMedia.videoId, std::max(0.0, startPos), len);
			}
			gNotice.clear();
			gBottomDirty = true;
			playerIdleReset(btNowMs());
			btLog("app: file loaded after %lld ms (duration=%.1f)", btNowMs() - gResolveStartMs, gPlayer.duration());
			if (gBench) logBench("loaded");
		}
		else if (ev.kind == Player::Event::EndEof)
		{
			if (!(gState == ST_PLAYING || (gState == ST_SB_SETTINGS && gSbReturnState == ST_PLAYING))) continue;
			if (gShortsMode)
			{
				btLog("shorts: reversing to start after eof (pos=%.1f dur=%.1f)", gPlayer.position(), gPlayer.duration());
				gWatch.finish(gPlayer.position());
				bool reloaded = false;
				if (gShortsLocalPlayback && !gShortItems.empty() && gShortIndex >= 0 && gShortIndex < (int)gShortItems.size())
				{
					ShortMediaSnapshot ms = gShortsPrefetch.stateFor(gShortItems[gShortIndex].videoId);
					if (ms.state == ShortPrefetchState::Ready)
					{
						gPlayer.setPaused(false);
						reloaded = gPlayer.load(ms.videoPath, ms.audioPath);
					}
				}
				if (!reloaded && !gMedia.videoUrl.empty())
				{
					gPlayer.setPaused(false);
					reloaded = gPlayer.load(gMedia.videoUrl, gMedia.audioUrl);
				}
				if (reloaded)
				{
					gMediaLoaded = false;
					gVideoNeedsRedraw = true;
					gBottomDirty = true;
				}
				else refreshStream("Restarting short...");
				continue;
			}
			double pos = gPlayer.position(), dur = gPlayer.duration();
			bool early = (dur > 0 && pos > 1.0 && pos < dur - 5.0);
			if (!gOfflinePlayback && early && !gRetryUsed)
			{
				refreshStream("Stream ended early - refreshing link");
			}
			else
			{
				if (gKidsMode) kidsHistoryFinish(pos);
				if (!gOfflinePlayback) gWatch.finish(pos);
				gThumbs.releaseSmall(gRen);
				gState = ST_ENDED;
				gBottomDirty = true;
				btLog("%s: playback finished pos=%.1f dur=%.1f", gOfflinePlayback ? "offline" : "app", pos, dur);
			}
		}
		else if (ev.kind == Player::Event::EndError)
		{
			if (!(gState == ST_PLAYING || (gState == ST_SB_SETTINGS && gSbReturnState == ST_PLAYING))) continue;
			std::string he = gHttp.takeLastError();
			if (gShortsMode)
			{
				std::string cause = "mpv playback error: " + ev.error + (he.empty() ? "" : " (" + he + ")");
				if (!gRetryUsed) refreshStream("Playback error - refreshing link");
				else shortsSetPlaybackError(cause);
				continue;
			}
			if (gOfflinePlayback)
			{
				failPlayback("Could not play saved file: " + ev.error + (he.empty() ? "" : " (" + he + ")"));
				btLog("offline: playback failed: %s %s", ev.error.c_str(), he.c_str());
				continue;
			}
			if (!gRetryUsed)
			{
				refreshStream("Playback error - refreshing link");
			}
			else
			{
				failPlayback("Playback failed: " + ev.error + (he.empty() ? "" : " (" + he + ")"));
				btLog("app: playback failed: %s %s", ev.error.c_str(), he.c_str());
			}
		}
	}
}


static void backspaceUrl()
{
	if (gUrlText.empty()) return;
	gUrlText.pop_back();
	while (!gUrlText.empty() && ((unsigned char)gUrlText.back() & 0xC0) == 0x80) gUrlText.pop_back();
	gNotice.clear();
	gBottomDirty = true;
}
static void toggleQuality()
{
	if (gState != ST_IDLE) return;
	gQuality = qualityFromIndex((qualityIndex(gQuality) + 1) % 3);
	sbSaveSettings();
	gNotice = "Quality: " + std::to_string(gQuality) + "p adaptive (H.264 video + AAC audio)" +
	          (gQuality == 360 ? " - lower CPU" : (gQuality == 720 ? " - higher CPU/data" : ""));
	gBottomDirty = true;
	btLog("app: quality set to %dp", gQuality);
}

static void strBackspace(std::string& s)
{
	if (s.empty()) return;
	s.pop_back();
	while (!s.empty() && ((unsigned char)s.back() & 0xC0) == 0x80) s.pop_back();
}

static void activateKey(int idx)
{
	if (idx < 0) return;
	int row = idx / 10, col = idx % 10;
	if (gBlockedTopicInput)
	{
		if (row >= 0 && row < 4)
		{
			if (col < 0 || col >= 10) return;
			char ch = searchui::keyChar(gKbdLayer, row, col);
			if (gBlockedTopicDraft.size() < 80) gBlockedTopicDraft += ch;
			gBlockedTopicNotice.clear();
			gBottomDirty = true;
			return;
		}
		if (row != 4) return;
		const KbdFKey& fk = kKbdFKeys[kbdFKeyAtCol(col)];
		switch (fk.type)
		{
		case KEY_SHIFT:
			gKbdLayer = searchui::toggleShift(gKbdLayer);
			gBottomDirty = true;
			break;
		case KEY_SYMS:
			gKbdLayer = searchui::toggleSymbols(gKbdLayer);
			gBottomDirty = true;
			break;
		case KEY_SPACE:
			if (gBlockedTopicDraft.size() < 80) gBlockedTopicDraft += ' ';
			gBlockedTopicNotice.clear();
			gBottomDirty = true;
			break;
		case KEY_DEL:
			strBackspace(gBlockedTopicDraft);
			gBlockedTopicNotice.clear();
			gBottomDirty = true;
			break;
		case KEY_DONE:
			commitBlockedTopicDraft();
			break;
		default: break;
		}
		return;
	}
	if (row >= 0 && row < 4)
	{
		if (col < 0 || col >= 10) return;
		char ch = searchui::keyChar(gKbdLayer, row, col);
		if (gState == ST_SEARCH_INPUT)
		{
			gSearchTypingFocus = searchui::TypingFocus::Key;
			if (gSearchInput.size() < 120) gSearchInput += ch;
			gNotice.clear();
			gBottomDirty = true;
			return;
		}
		if (gUrlText.size() < 320) gUrlText += ch;
		gNotice.clear();
		gBottomDirty = true;
		return;
	}
	if (row != 4) return;
	const KbdFKey& fk = kKbdFKeys[kbdFKeyAtCol(col)];
	switch (fk.type)
	{
	case KEY_SHIFT:
		gKbdLayer = searchui::toggleShift(gKbdLayer);
		gBottomDirty = true;
		break;
	case KEY_SYMS:
		gKbdLayer = searchui::toggleSymbols(gKbdLayer);
		gBottomDirty = true;
		break;
	case KEY_SPACE:
		if (gState == ST_SEARCH_INPUT) { if (gSearchInput.size() < 120) gSearchInput += ' '; }
		else if (gUrlText.size() < 320) gUrlText += ' ';
		gNotice.clear();
		gBottomDirty = true;
		break;
	case KEY_DEL:
		if (gState == ST_SEARCH_INPUT) { strBackspace(gSearchInput); gNotice.clear(); gBottomDirty = true; }
		else backspaceUrl();
		break;
	case KEY_DONE:
		if (gState == ST_SEARCH_INPUT) submitSearch();
		else triggerPlay();
		break;
	default: break;
	}
}
static void moveSel(int dx, int dy)
{
	int row = gSelKey / 10, col = gSelKey % 10;
	row = std::max(0, std::min(4, row));
	col = std::max(0, std::min(9, col));
	if (row == 4) col = kKbdFKeys[kbdFKeyAtCol(col)].c0;
	if (dx)
	{
		if (row < 4) col = std::max(0, std::min(9, col + dx));
		else
		{
			int fi = kbdFKeyAtCol(col);
			fi = std::max(0, std::min(4, fi + dx));
			col = kKbdFKeys[fi].c0;
		}
	}
	if (dy)
	{
		int nextRow = std::max(0, std::min(4, row + dy));
		if (nextRow == 4) col = kKbdFKeys[kbdFKeyAtCol(col)].c0;
		row = nextRow;
	}
	gSelKey = row * 10 + col;
	gBottomDirty = true;
}

static void moveSearchTypingFocus(searchui::NavDir dir)
{
	if (!gSearchTypingFocusVisible)
	{
		gSearchTypingFocusVisible = true;
		gSearchTypingFocus = searchui::TypingFocus::Key;
		gSelKey = searchui::kKeyDefault; // 'q' is the first outlined key.
		gBottomDirty = true;
		return;
	}
	bool hasClear = gBlockedTopicInput ? !gBlockedTopicDraft.empty() : !gSearchInput.empty();
	searchui::TypingNav nav =
	    searchui::moveTypingFocus(gSearchTypingFocus, gSelKey, dir, hasClear);
	gSearchTypingFocus = nav.focus;
	gSelKey = nav.key;
	gBottomDirty = true;
}

static void clearSearchTypingField()
{
	gSearchInput.clear();
	gNotice.clear();
	gSearchTypingFocus = searchui::TypingFocus::Field;
	gBottomDirty = true;
}

static void moveSearchResultsFocus(searchui::NavDir dir)
{
	if (!gSearchResultsFocusVisible)
	{
		if (dir == searchui::NavDir::Up || dir == searchui::NavDir::Down)
		{
			gSearchResultsFocusVisible = true;
			gSearchResultsFocus = searchui::ResultsFocus::Row;
			// Select the first result visible on screen and snap back to row-locked focus.
			snapListScrollForDpad(gSearchTop, gSearchSel, gSearchScroll,
			                      rowListMetrics((int)gSearchPage.items.size(), HOME_VISIBLE, searchui::kRowY));
			gBottomDirty = true;
		}
		return;
	}
	searchui::ResultsNav nav = searchui::moveResultsFocus(gSearchResultsFocus, gSearchSel,
	                                                      (int)gSearchPage.items.size(), dir,
	                                                      !gSearchQuery.empty());
	gSearchResultsFocus = nav.focus;
	if (nav.rowDelta != 0) moveActiveSel(nav.rowDelta);
	else gBottomDirty = true;
}

static void switchDockPage(int dir)
{
	int ids[4], n = 0;
	ids[n++] = 0;
	if (!gKidsMode)
	{
		ids[n++] = 1;
		ids[n++] = 2;
	}
	ids[n++] = 3;
	int active = gShortsMode ? 1 : dockActiveForState();
	int cur = 0;
	for (int i = 0; i < n; i++)
		if (ids[i] == active) { cur = i; break; }
	int next = (cur + dir + n) % n;
	int id = ids[next];
	gDockFocus = -1;
	if (gShortsMode) exitShortsMode();
	if (id == 0)
	{
		if (gState != ST_HOME) goHome();
	}
	else if (id == 1)
	{
		if (!gKidsMode && !gShortsMode) enterShortsMode();
	}
	else if (id == 2)
	{
		if (!gKidsMode && gState != ST_SUBS) openSubscriptions();
	}
	else if (id == 3)
	{
		if (gState != ST_YOU) openYou();
	}
	gBottomDirty = true;
	btLog("ui: dock page -> %d (state=%d)", id, (int)gState);
}

static void pressButton(int b)
{
	if (b == LB_SELECT) { gQuit = true; return; }
	if (gState == ST_PLAYING && !gShortsMode) playerNoteInput(btNowMs());
	if (gPinPurpose != PIN_NONE)
	{
		pinPressButton(b);
		return;
	}
	if (gShortsMode)
	{
		shortsPressButton(b);
		return;
	}
	if ((gState == ST_HOME || gState == ST_SUBS) && (gFeedSwipeOpenIndex >= 0 || gFeedSwipeActive))
	{
		closeFeedSwipeAnimated();
		return;
	}
	if (gState == ST_HISTORY && (gHistSwipeOpenIndex >= 0 || gHistSwipeActive))
	{
		closeHistorySwipeAnimated();
		if (b == LB_X) openHistoryClearDialog();
		return;
	}
	if (b == LB_DOWN && gState == ST_SUBS && gAuth.signedIn() && !gSubs.page.items.empty() &&
	    gSubsSel >= (int)gSubs.page.items.size() - 1 && (subsCanLoadMore() || gSubs.loadingMore))
	{
		if (!gSubs.loadingMore) fetchAccountTabMore(2);
		gBottomDirty = true;
		return;
	}
	if (b == LB_DOWN && gState == ST_HISTORY && !gHistClearDialogOpen && gHistMenuIndex < 0 &&
	    gHistSwipeOpenIndex < 0 && gAuth.signedIn() && gBrowseFocusVisible && !gHist.page.items.empty() &&
	    gHistSel >= (int)gHist.page.items.size() - 1 && (histCanLoadMore() || gHist.loadingMore))
	{
		if (!gHist.loadingMore) fetchAccountTabMore(3);
		gBottomDirty = true;
		return;
	}
	if (gState == ST_IDLE)
	{
		if (b == LB_LEFT) moveSel(-1, 0);
		else if (b == LB_RIGHT) moveSel(1, 0);
		else if (b == LB_UP) moveSel(0, -1);
		else if (b == LB_DOWN) moveSel(0, 1);
		else if (b == LB_A) activateKey(gSelKey);
		else if (b == LB_B)
		{
			if (gUrlText.empty() || gUrlText == "https://www.youtube.com/watch?v=" || gUrlText == "https://youtu.be/") goHome();
			else backspaceUrl();
		}
		else if (b == LB_X) { gKbdLayer = gKbdLayer == 1 ? 0 : 1; gBottomDirty = true; }
		else if (b == LB_Y || b == LB_START) triggerPlay();
		else if (b == LB_L || b == LB_R) toggleQuality();
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_RESOLVING)
	{
		if (b == LB_B) cancelResolve();
	}
	else if (gState == ST_PLAYING)
	{
		if (gPlayerSheetOpen)
		{
			if (b == LB_UP) playerSheetMove(0, -1);
			else if (b == LB_DOWN) playerSheetMove(0, 1);
			else if (b == LB_LEFT) playerSheetMove(-1, 0);
			else if (b == LB_RIGHT) playerSheetMove(1, 0);
			else if (b == LB_A) playerSheetActivate();
			else if (b == LB_B) closePlayerSheet();
			else if (b == LB_L3) { closePlayerSheet(); sbOpenSettings(); }
			return;
		}
		if (gPlayPage == PP_CONTROLS)
		{
			if (b == LB_A || b == LB_START) { gPlayer.togglePause(); gVideoNeedsRedraw = true; gBottomDirty = true; }
			else if (b == LB_B) stopPlayback();
			else if (b == LB_LEFT) userSeekRelative(-10);
			else if (b == LB_RIGHT) userSeekRelative(10);
			else if (b == LB_L) cyclePlayerTab(-1);
			else if (b == LB_L2) userSeekRelative(-30);
			else if (b == LB_R2) userSeekRelative(30);
			else if (b == LB_X) openPlayerSheet(1, -1);
			else if (b == LB_Y) openQualityMenu();
			else if (b == LB_L3) sbOpenSettings();
			else if (b == LB_R) cyclePlayerTab(1);
		}
		else if (gPlayPage == PP_INFO)
		{
			if (b == LB_UP) moveActiveSel(-1);
			else if (b == LB_DOWN) moveActiveSel(1);
			else if (b == LB_B || b == LB_RIGHT) playPageSet(PP_CONTROLS);
			else if (b == LB_LEFT) cyclePlayerTab(-1);
			else if (b == LB_A || b == LB_START) { gPlayer.togglePause(); gVideoNeedsRedraw = true; gBottomDirty = true; }
			else if (b == LB_L) cyclePlayerTab(-1);
			else if (b == LB_Y) openQualityMenu();
			else if (b == LB_X) openPlayerSheet(1, -1);
			else if (b == LB_L3) sbOpenSettings();
			else if (b == LB_R) cyclePlayerTab(1);
		}
		else if (gPlayPage == PP_RELATED)
		{
			if (b == LB_UP) moveActiveSel(-1);
			else if (b == LB_DOWN) moveActiveSel(1);
			else if (b == LB_A || b == LB_START) activateActiveItem();
			else if (b == LB_B || b == LB_LEFT) playPageSet(PP_CONTROLS);
			else if (b == LB_RIGHT) cyclePlayerTab(1);
			else if (b == LB_L) cyclePlayerTab(-1);
			else if (b == LB_Y) openQualityMenu();
			else if (b == LB_X) openPlayerSheet(1, -1);
			else if (b == LB_L3) sbOpenSettings();
			else if (b == LB_R) cyclePlayerTab(1);
		}
		else
		{
			if (b == LB_UP) { gPlayCommentsScroll = std::max(0, gPlayCommentsScroll - 30); gPlayCommentsAutoMoreArmed = true; gBottomDirty = true; }
			else if (b == LB_DOWN) { gPlayCommentsScroll = std::min(gPlayCommentsMaxScroll, gPlayCommentsScroll + 30); gPlayCommentsAutoMoreArmed = true; gBottomDirty = true; }
			else if (b == LB_L2) { gPlayCommentsScroll = std::max(0, gPlayCommentsScroll - 220); gPlayCommentsAutoMoreArmed = true; gBottomDirty = true; }
			else if (b == LB_R2) { gPlayCommentsScroll = std::min(gPlayCommentsMaxScroll, gPlayCommentsScroll + 220); gPlayCommentsAutoMoreArmed = true; gBottomDirty = true; }
			else if (b == LB_A || b == LB_START) { gPlayer.togglePause(); gVideoNeedsRedraw = true; gBottomDirty = true; }
			else if (b == LB_B) playPageSet(PP_CONTROLS);
			else if (b == LB_LEFT) cyclePlayerTab(-1);
			else if (b == LB_RIGHT) cyclePlayerTab(1);
			else if (b == LB_L) cyclePlayerTab(-1);
			else if (b == LB_Y) openQualityMenu();
			else if (b == LB_X) openPlayerSheet(1, -1);
			else if (b == LB_L3) sbOpenSettings();
			else if (b == LB_R) cyclePlayerTab(1);
		}
	}
	else if (gState == ST_ENDED)
	{
		if (b == LB_A || b == LB_Y || b == LB_START) triggerPlay();
		else if (b == LB_B || b == LB_X) backToIdle();
	}
	else if (gState == ST_ERROR)
	{
		if (b == LB_Y || b == LB_START || b == LB_A) triggerPlay();
		else if (b == LB_B || b == LB_X) backToIdle();
	}
	else if (gState == ST_SB_SETTINGS)
	{
		if (gSettingsSheet != setui::SHEET_NONE) { settingsSheetPressButton(b); return; }
		if (gBlockedPageOpen) { settingsBlockedPress(b); return; }
		if (gKidsCatsOpen) { settingsKidsCatsPressButton(b); return; }
		if (b == LB_L) { settingsTabSet(gSettingsTab - 1); return; }
		if (b == LB_R) { settingsTabSet(gSettingsTab + 1); return; }
		if (b == LB_B || b == LB_X) { settingsBackAction(); return; }
		if (gSettingsTab == setui::TAB_SPONSOR) settingsSponsorPress(b);
		else if (gSettingsTab == setui::TAB_FEATURES) settingsFeaturesPress(b);
		else if (gSettingsTab == setui::TAB_ACCOUNT) settingsAccountPress(b);
		else if (gSettingsTab == setui::TAB_UPDATES) settingsUpdatesPress(b);
		else if (gSettingsTab == setui::TAB_KIDS) settingsKidsPress(b);
	}
	else if (gState == ST_HOME)
	{
		if (b == LB_UP) moveActiveSel(-1);
		else if (b == LB_DOWN) moveActiveSel(1);
		else if (b == LB_LEFT || b == LB_RIGHT)
		{
			int n = std::max(1, homeTabCount());
			int next = (gHomeTopic + (b == LB_RIGHT ? 1 : -1) + n) % n;
			selectHomeTopic(next, false);
		}
		else if (b == LB_A) activateActiveItem();
		else if (b == LB_START)
		{
			const auto& items = homeItems();
			if (!items.empty() && gHomeSel >= 0 && gHomeSel < (int)items.size())
			{
				const YtItem& it = items[gHomeSel];
				if (it.isChannel) openChannel(it.channelId, ST_HOME, it.title);
				else if (it.isPlaylist) openPlaylist(it.playlistId, it.title);
				else playVideoById(it.videoId, ST_HOME);
			}
		}
		else if (b == LB_X) openSearchInput();
		else if (b == LB_L) switchDockPage(-1);
		else if (b == LB_R) switchDockPage(1);
		else if (b == LB_L3) sbOpenSettings();
		else if (b == LB_Y) reloadHomeFeed();
	}
	else if (gState == ST_SEARCH_INPUT)
	{
		if (b == LB_LEFT) moveSearchTypingFocus(searchui::NavDir::Left);
		else if (b == LB_RIGHT) moveSearchTypingFocus(searchui::NavDir::Right);
		else if (b == LB_UP) moveSearchTypingFocus(searchui::NavDir::Up);
		else if (b == LB_DOWN) moveSearchTypingFocus(searchui::NavDir::Down);
		else if (b == LB_A)
		{
			if (gSearchTypingFocus == searchui::TypingFocus::Key) activateKey(gSelKey);
			else if (gSearchTypingFocus == searchui::TypingFocus::Clear) clearSearchTypingField();
			else submitSearch();
		}
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_X) { gKbdLayer = searchui::toggleShift(gKbdLayer); gBottomDirty = true; }
		else if (b == LB_Y)
		{
			strBackspace(gSearchInput);
			gNotice.clear();
			if (gSearchInput.empty() && gSearchTypingFocus == searchui::TypingFocus::Clear)
				gSearchTypingFocus = searchui::TypingFocus::Field;
			gBottomDirty = true;
		}
		else if (b == LB_START) submitSearch();
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_SEARCH)
	{
		if (b == LB_UP) moveSearchResultsFocus(searchui::NavDir::Up);
		else if (b == LB_DOWN) moveSearchResultsFocus(searchui::NavDir::Down);
		else if (b == LB_LEFT) moveSearchResultsFocus(searchui::NavDir::Left);
		else if (b == LB_RIGHT) moveSearchResultsFocus(searchui::NavDir::Right);
		else if (b == LB_A || b == LB_START)
		{
			if (gSearchResultsFocus == searchui::ResultsFocus::Row)
			{
				if (b == LB_A) activateActiveItem();
				else if (!gSearchPage.items.empty() && gSearchSel >= 0 &&
				         gSearchSel < (int)gSearchPage.items.size())
				{
					const YtItem& it = gSearchPage.items[gSearchSel];
					if (it.isChannel) openChannel(it.channelId, ST_SEARCH, it.title);
					else playVideoById(it.videoId, ST_SEARCH);
				}
			}
			else if (gSearchResultsFocus == searchui::ResultsFocus::Field) openSearchInput();
			else clearSearchAndOpenTyping();
		}
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_X) openSearchInput();
		else if (b == LB_Y)
		{
			gSearchLoading = true;
			gSearchLoaded = false;
			gSearchError.clear();
			gSearchPage = YtPage{};
			gSearchSel = 0;
			resetListScroll(gSearchTop, gSearchScroll);
			gSearchResultsFocus = searchui::ResultsFocus::Row;
			gSearchResultsFocusVisible = false;
			gSearchAttempt = 0;
			gSearchServiceQuery = gKidsMode ? kidsSearchPrimaryQuery(gSearchQuery) : gSearchQuery;
			gSearchReq = gYt.search(gSearchServiceQuery, "");
			btLog("ui: %ssearch refresh (query_len=%zu)", gKidsMode ? "kids " : "", gSearchQuery.size());
			gBottomDirty = true;
		}
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_DETAILS)
	{
		if (gDlDialogOpen)
		{
			if (b == LB_UP)
			{
				gDlDialogSel = detailsui::modalMove(gDlDialogSel, -1, DOWNLOAD_DIALOG_OPTIONS);
				gBottomDirty = true;
			}
			else if (b == LB_DOWN)
			{
				gDlDialogSel = detailsui::modalMove(gDlDialogSel, 1, DOWNLOAD_DIALOG_OPTIONS);
				gBottomDirty = true;
			}
			else if (b == LB_A || b == LB_START) startDownloadOption(gDlDialogSel);
			else if (b == LB_B) cancelDownloadDialog();
			return;
		}
		if (gDetailsModalClosedMs > 0 && btNowMs() - gDetailsModalClosedMs < 300) return;
		if (b == LB_UP) moveActiveSel(-1);
		else if (b == LB_DOWN) moveActiveSel(1);
		else if (b == LB_A || b == LB_START) playVideoFromDetails();
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_X && detailsui::channelLinkEnabled(gKidsMode))
		{
			std::string cid = !gDetails.channelId.empty() ? gDetails.channelId : gDetailItem.channelId;
			if (!cid.empty()) openChannel(cid, ST_DETAILS, gDetails.channel.empty() ? gDetailItem.channel : gDetails.channel);
		}
		else if (b == LB_R && detailsui::downloadEnabled(gKidsMode)) downloadFromDetails();
		else if (b == LB_Y) detailsReload();
		else if (b == LB_L3) sbOpenSettings();
		else if (b == LB_L2 && detailsui::localLikeSaveEnabled(gAuth.signedIn(), gKidsMode)) toggleLibraryFromDetails(true);
		else if (b == LB_R2 && detailsui::localLikeSaveEnabled(gAuth.signedIn(), gKidsMode)) toggleLibraryFromDetails(false);
	}
	else if (gState == ST_CHANNEL)
	{
		if (gChannelMenuOpen)
		{
			if (b == LB_A || b == LB_START)
			{
				toggleCurrentChannelBlocked();
				if (gState == ST_CHANNEL && !gChannelMenuOpen) setBrowseFocusVisible(true);
			}
			else if (b == LB_B) closeChannelMenuToMore(true);
			return;
		}
		bool headerButtons = channelHeaderButtonsVisible();
		if (headerButtons && channelIsBlocked(currentChannelId()))
		{
			if (b == LB_UP || b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT)
			{
				if (gChannelFocus != CH_FOCUS_SUBSCRIBE || !gBrowseFocusVisible)
				{
					gChannelFocus = CH_FOCUS_SUBSCRIBE;
					setBrowseFocusVisible(true);
					gBottomDirty = true;
				}
			}
			else if (b == LB_A)
			{
				toggleCurrentChannelBlocked();
				setBrowseFocusVisible(true);
			}
			else if (b == LB_B) navBackOrHome();
			else if (b == LB_X) openSearchInput();
			else if (b == LB_L) openLibrary();
			else if (b == LB_L3) sbOpenSettings();
			return;
		}
		bool headerFocus = headerButtons &&
		                   (gChannelFocus == CH_FOCUS_SUBSCRIBE || gChannelFocus == CH_FOCUS_MORE);
		if (b == LB_LEFT || b == LB_RIGHT)
		{
			if (headerFocus)
			{
				gChannelFocus = gChannelFocus == CH_FOCUS_SUBSCRIBE ? CH_FOCUS_MORE : CH_FOCUS_SUBSCRIBE;
				setBrowseFocusVisible(true);
				gBottomDirty = true;
			}
		}
		else if (b == LB_UP)
		{
			if (headerButtons && gChannelFocus == CH_FOCUS_VIDEO)
			{
				if (gChannelScroll.free ||
				    (!gBrowseFocusVisible && !gChannel.items.empty() && gChannelSel > 0))
				{
					snapActiveListForDpad();
					setBrowseFocusVisible(true);
					gBottomDirty = true;
				}
				else if (gChannel.items.empty() || gChannelSel <= 0)
				{
					gChannelFocus = CH_FOCUS_SUBSCRIBE;
					setBrowseFocusVisible(true);
					gBottomDirty = true;
				}
				else moveActiveSel(-1);
			}
			else if (!headerFocus)
			{
				gChannelFocus = CH_FOCUS_VIDEO;
				moveActiveSel(-1);
			}
		}
		else if (b == LB_DOWN)
		{
			if (headerFocus) focusChannelFirstVideo();
			else
			{
				gChannelFocus = CH_FOCUS_VIDEO;
				moveActiveSel(1);
			}
		}
		else if (b == LB_A)
		{
			if (headerFocus)
			{
				if (gChannelFocus == CH_FOCUS_SUBSCRIBE)
				{
					toggleChannelSubscription();
					setBrowseFocusVisible(true);
				}
				else openChannelMenu(true);
			}
			else activateActiveItem();
		}
		else if (b == LB_START)
		{
			if (!headerFocus && !gChannel.items.empty() && gChannelSel >= 0 &&
			    gChannelSel < (int)gChannel.items.size())
				playVideoById(gChannel.items[gChannelSel].videoId, ST_CHANNEL);
		}
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_X) openSearchInput();
		else if (b == LB_Y) channelReload();
		else if (b == LB_R) loadChannelMore();
		else if (b == LB_L) openLibrary();
		else if (b == LB_L2 && !gKidsMode) toggleChannelSubscription();
		else if (b == LB_R2 && !gKidsMode) openChannelMenu(true);
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_SUBS)
	{
		if (b == LB_UP) moveActiveSel(-1);
		else if (b == LB_DOWN) moveActiveSel(1);
		else if (b == LB_A) activateActiveItem();
		else if (b == LB_START)
		{
			const auto& vec = gSubs.page.items;
			if (!gAuth.signedIn())
			{
				if (vec.empty()) openImport();
				else if (gSubsSel >= 0 && gSubsSel < (int)vec.size())
				{
					const auto& it = vec[gSubsSel];
					if (it.isChannel) openChannel(it.channelId, ST_SUBS, it.title);
					else if (!it.isPlaylist) playVideoById(it.videoId, ST_SUBS, it.resumeSeconds);
				}
			}
			else if (!vec.empty() && gSubsSel >= 0 && gSubsSel < (int)vec.size() && !vec[gSubsSel].isPlaylist &&
			         !vec[gSubsSel].isChannel)
				playVideoById(vec[gSubsSel].videoId, ST_SUBS, vec[gSubsSel].resumeSeconds);
		}
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_X) openSubChannels();
		else if (b == LB_Y) refreshSubsFeed();
		else if (b == LB_L) switchDockPage(-1);
		else if (b == LB_R) switchDockPage(1);
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_CHANNELS)
	{
		if (b == LB_UP) moveActiveSel(-1);
		else if (b == LB_DOWN) moveActiveSel(1);
		else if (b == LB_A || b == LB_START) activateActiveItem();
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_X) openSearchInput();
		else if (b == LB_Y)
		{
			if (gAuth.signedIn()) fetchAccountChannels(true);
			else refreshLocalChannelsView();
		}
		else if (b == LB_R)
		{
			if (gAuth.signedIn()) fetchAccountChannelsMore();
		}
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_YOU)
	{
		if (b == LB_UP) moveYouSelection(-1);
		else if (b == LB_DOWN) moveYouSelection(1);
		else if (b == LB_A || b == LB_START)
		{
			if (!gYouFocusVisible) { gYouFocusVisible = true; gYouSel = 0; gBottomDirty = true; }
			else activateYouRow();
		}
		else if (b == LB_B) goHome();
		else if (b == LB_X) openSearchInput();
		else if (b == LB_Y && !gKidsMode && !gAuth.signedIn()) openImport();
		else if (b == LB_L) switchDockPage(-1);
		else if (b == LB_R) switchDockPage(1);
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_HISTORY)
	{
		if (gHistClearDialogOpen)
		{
			if (gHistClearBusy) return;
			if (b == LB_LEFT || b == LB_RIGHT || b == LB_UP || b == LB_DOWN)
			{
				gHistClearDialogSel = 1 - gHistClearDialogSel;
				gBottomDirty = true;
			}
			else if (b == LB_A || b == LB_START)
			{
				if (gHistClearDialogSel == 0) cancelHistoryClearDialog();
				else confirmHistoryClearDialog();
			}
			else if (b == LB_B) cancelHistoryClearDialog();
			return;
		}
		if (gHistMenuIndex >= 0)
		{
			if (b == LB_A || b == LB_START)
			{
				int idx = gHistMenuIndex;
				gHistMenuIndex = -1;
				gBottomDirty = true;
				removeHistoryItemAt(idx);
			}
			else if (b == LB_B)
			{
				gHistMenuIndex = -1;
				gBottomDirty = true;
			}
			else if (b == LB_X) openHistoryClearDialog();
			return;
		}
		if (b == LB_UP) moveActiveSel(-1);
		else if (b == LB_DOWN) moveActiveSel(1);
		else if (b == LB_A) activateActiveItem();
		else if (b == LB_START)
		{
			const auto& vec = gHist.page.items;
			if (!vec.empty() && gHistSel >= 0 && gHistSel < (int)vec.size() && !vec[gHistSel].isPlaylist)
				playVideoById(vec[gHistSel].videoId, ST_HISTORY, vec[gHistSel].resumeSeconds);
		}
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_X) openHistoryClearDialog();
		else if (b == LB_Y)
		{
			if (gAuth.signedIn()) fetchAccountTab(3, true);
			else reloadLocalHistoryView();
		}
		else if (b == LB_R)
		{
			if (gAuth.signedIn()) fetchAccountTabMore(3);
			else openImport();
		}
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_LIBRARY)
	{
		if (b == LB_UP) moveActiveSel(-1);
		else if (b == LB_DOWN) moveActiveSel(1);
		else if (b == LB_LEFT && !gAuth.signedIn()) selectLibraryTab(gLibTab - 1);
		else if (b == LB_RIGHT && !gAuth.signedIn()) selectLibraryTab(gLibTab + 1);
		else if (b == LB_A) activateActiveItem();
		else if (b == LB_START)
		{
			const auto& vec = activeLibrary();
			if (!vec.empty() && gLibSel >= 0 && gLibSel < (int)vec.size())
			{
				if (vec[gLibSel].isPlaylist) openPlaylist(vec[gLibSel].playlistId, vec[gLibSel].title);
				else if (!gAuth.signedIn()) playVideoById(vec[gLibSel].videoId, ST_LIBRARY, vec[gLibSel].resumeSeconds);
			}
		}
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_X) openSearchInput();
		else if (b == LB_Y && gAuth.signedIn()) fetchAccountTab(4, true);
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_PLAYLIST)
	{
		if (b == LB_UP) moveActiveSel(-1);
		else if (b == LB_DOWN) moveActiveSel(1);
		else if (b == LB_A) activateActiveItem();
		else if (b == LB_START)
		{
			const auto& vec = gPlaylistItems.page.items;
			if (!vec.empty() && gPlaylistSel >= 0 && gPlaylistSel < (int)vec.size())
				playVideoById(vec[gPlaylistSel].videoId, ST_PLAYLIST, vec[gPlaylistSel].resumeSeconds);
		}
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_X) openSearchInput();
		else if (b == LB_Y) reloadPlaylist();
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_DOWNLOADS)
	{
		if (b == LB_UP) moveActiveSel(-1);
		else if (b == LB_DOWN) moveActiveSel(1);
		else if (b == LB_LEFT) selectDownloadsTab(gDownloadsTab - 1);
		else if (b == LB_RIGHT) selectDownloadsTab(gDownloadsTab + 1);
		else if (b == LB_A || b == LB_START) activateDownloadItem();
		else if (b == LB_X) deleteDownloadAt(gDownloadsSel);
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_IMPORT)
	{
		if (b == LB_B) navBackOrHome();
		else if (b == LB_Y && gProfile.hasData())
		{
			gProfile.refreshRecommendations(true, true);
			gImportNotice = "Rebuilding For You recommendations...";
			gImportNoticeUntil = btNowMs() + 4000;
			gBottomDirty = true;
			btLog("profile: user requested recommendation rebuild");
		}
	}
}

static int fromPad(Uint8 b)
{
	switch (b)
	{
	case SDL_CONTROLLER_BUTTON_B: return LB_A;
	case SDL_CONTROLLER_BUTTON_A: return LB_B;
	case SDL_CONTROLLER_BUTTON_X: return LB_X;
	case SDL_CONTROLLER_BUTTON_Y: return LB_Y;
	case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return LB_L;
	case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return LB_R;
	case SDL_CONTROLLER_BUTTON_START: return LB_START;
	case SDL_CONTROLLER_BUTTON_BACK: return LB_SELECT;
	case SDL_CONTROLLER_BUTTON_LEFTSTICK: return LB_L3;
	case SDL_CONTROLLER_BUTTON_DPAD_UP: return LB_UP;
	case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return LB_DOWN;
	case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return LB_LEFT;
	case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return LB_RIGHT;
	default: return LB_NONE;
	}
}
static int fromKey(SDL_Keycode k)
{
	switch (k)
	{
	case SDLK_RETURN: case SDLK_SPACE: return LB_A;
	case SDLK_ESCAPE: case SDLK_BACKSPACE: case SDLK_AC_BACK: return LB_B;
	case SDLK_x: return LB_X;
	case SDLK_y: return LB_Y;
	case SDLK_PAGEUP: case SDLK_q: return LB_L;
	case SDLK_PAGEDOWN: case SDLK_e: return LB_R;
	case SDLK_s: return LB_START;
	case SDLK_TAB: return LB_SELECT;
	case SDLK_r: return LB_L3;
	case SDLK_LEFTBRACKET: return LB_L2;
	case SDLK_RIGHTBRACKET: return LB_R2;
	case SDLK_UP: return LB_UP;
	case SDLK_DOWN: return LB_DOWN;
	case SDLK_LEFT: return LB_LEFT;
	case SDLK_RIGHT: return LB_RIGHT;
	default: return LB_NONE;
	}
}

static void onButtonDown(int b)
{
	if (b == LB_NONE) return;
	stopListFling();
	if (b != LB_UP && b != LB_DOWN) setBrowseFocusVisible(false);
	if (heldNavEligible(gState, b))
	{
		gHeldDir = b;
		gHeldState = gState;
		gNextRepeatMs = navui::firstRepeatAt(btNowMs());
	}
	pressButton(b);
}
static void onButtonUp(int b)
{
	if (gHeldDir == b)
	{
		gHeldDir = LB_NONE;
		gHeldState = ST_HOME;
	}
}

static void handleHit(const Hit& hit, int clickX)
{
	if (hit.action != 0 && isBrowsingState(gState)) gDockFocus = -1;
	switch (hit.action)
	{
	case HA_KEY:
		gSelKey = hit.value;
		if (gState == ST_SEARCH_INPUT || gBlockedTopicInput)
		{
			gSearchTypingFocus = searchui::TypingFocus::Key;
			gSearchTypingFocusVisible = true;
		}
		activateKey(hit.value);
		break;
	case HA_PLAY:
	case HA_REPLAY:
	case HA_RETRY:
		triggerPlay();
		break;
	case HA_CANCEL:
		cancelResolve();
		break;
	case HA_EDIT:
		backToIdle();
		break;
	case HA_TOGGLE_PAUSE:
		if (gState == ST_PLAYING) { gPlayer.togglePause(); gVideoNeedsRedraw = true; gBottomDirty = true; }
		break;
	case HA_STOP:
		if (gState == ST_PLAYING) stopPlayback();
		break;
	case HA_SEEK_REL:
		if (gState == ST_PLAYING) userSeekRelative(hit.value);
		break;
	case HA_SEEK_ABS:
		if (gState == ST_PLAYING)
		{
			double frac = (double)(clickX - hit.r.x) / (double)std::max(1, hit.r.w);
			frac = std::max(0.0, std::min(1.0, frac));
			double dur = currentDuration();
			if (dur > 0) userSeekAbsolute(frac * dur);
		}
		break;
	case HA_SB_SETTINGS:
		if (gState == ST_IDLE || gState == ST_PLAYING || isBrowsingState(gState)) sbOpenSettings();
		break;
	case HA_SB_BACK:
		if (gState == ST_SB_SETTINGS) settingsBackAction();
		break;
	case HA_SB_MASTER:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_SPONSOR && gSettingsSheet == setui::SHEET_NONE)
			sbToggleMaster();
		break;
	case HA_SB_CAT:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_SPONSOR && gSettingsSheet == setui::SHEET_NONE)
		{
			if (gSbPrefEnabled) sbToggleCat(hit.value);
			else settingsSetMessage("Turn on Skip segments first");
		}
		break;
	case HA_SETTINGS_TAB:
		if (gState == ST_SB_SETTINGS && gSettingsSheet == setui::SHEET_NONE && !gKidsCatsOpen)
			settingsTabSet(hit.value);
		break;
	case HA_SETTINGS_FEAT:
		if (gState == ST_SB_SETTINGS && gSettingsSheet == setui::SHEET_NONE)
		{
			if (gSettingsTab == setui::TAB_FEATURES && hit.value >= 0 && hit.value < 3)
			{
				gSettingsFeatSel = hit.value;
				featureToggle(hit.value);
			}
			else if (gSettingsTab == setui::TAB_ACCOUNT && hit.value == 3) featureToggle(3);
		}
		break;
	case HA_SETTINGS_BLOCKED:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_FEATURES &&
		    gSettingsSheet == setui::SHEET_NONE && !gKidsCatsOpen)
		{
			gFeatFocus = 3;
			openBlockedPageUi();
			gBottomDirty = true;
		}
		break;
	case HA_BLOCKED_UNBLOCK:
		if (gState == ST_SB_SETTINGS && gBlockedPageOpen && !gBlockedTopicInput &&
		    gBlockedTab == BLOCKED_TAB_CHANNELS)
			unblockBlockedChannelAt(hit.value);
		break;
	case HA_BLOCKED_TAB:
		if (gState == ST_SB_SETTINGS && gBlockedPageOpen && !gBlockedTopicInput) setBlockedTab(hit.value);
		break;
	case HA_BLOCKED_TOPIC_ADD:
		if (gState == ST_SB_SETTINGS && gBlockedPageOpen && !gBlockedTopicInput) openBlockedTopicInput();
		break;
	case HA_BLOCKED_TOPIC_REMOVE:
		if (gState == ST_SB_SETTINGS && gBlockedPageOpen && !gBlockedTopicInput)
			removeBlockedTopicAt(hit.value);
		break;
	case HA_BLOCKED_TOPIC_FIELD:
		if (gState == ST_SB_SETTINGS && gBlockedTopicInput)
		{
			gSearchTypingFocus = searchui::TypingFocus::Field;
			gSearchTypingFocusVisible = true;
			gBottomDirty = true;
		}
		break;
	case HA_BLOCKED_TOPIC_CLEAR:
		if (gState == ST_SB_SETTINGS && gBlockedTopicInput)
		{
			gBlockedTopicDraft.clear();
			gBlockedTopicNotice.clear();
			gSearchTypingFocus = searchui::TypingFocus::Field;
			gBottomDirty = true;
		}
		break;
	case HA_BLOCKED_TOPIC_CANCEL:
		if (gState == ST_SB_SETTINGS && gBlockedTopicInput) closeBlockedTopicInput();
		break;
	case HA_ACCOUNT_PRIMARY:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_ACCOUNT && gSettingsSheet == setui::SHEET_NONE)
			accountPrimaryAction();
		break;
	case HA_ACCOUNT_SIGNOUT_OPEN:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_ACCOUNT && gAuth.signedIn() &&
		    gSettingsSheet == setui::SHEET_NONE)
			settingsOpenSheet(setui::SHEET_SIGN_OUT);
		break;
	case HA_ACCOUNT_PRIVACY:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_ACCOUNT && gSettingsSheet == setui::SHEET_NONE)
			settingsOpenSheet(setui::SHEET_PRIVACY);
		break;
	case HA_UPDATE_ABOUT:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_UPDATES && gSettingsSheet == setui::SHEET_NONE)
			settingsOpenSheet(setui::SHEET_UPDATES_ABOUT);
		break;
	case HA_UPDATE_NOTES:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_UPDATES && gSettingsSheet == setui::SHEET_NONE)
			settingsOpenSheet(setui::SHEET_UPDATES_NOTES);
		break;
	case HA_KIDS_CLEAR_OPEN:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_KIDS && gSettingsSheet == setui::SHEET_NONE)
			kidsClearActivityAction();
		break;
	case HA_ST_SHEET_BACKDROP:
	case HA_ST_SHEET_CLOSE:
		if (gState == ST_SB_SETTINGS && gSettingsSheet != setui::SHEET_NONE) settingsCloseSheet();
		break;
	case HA_ST_SHEET_SIGNOUT_CANCEL:
	case HA_ST_SHEET_CLEAR_CANCEL:
		if (gState == ST_SB_SETTINGS && gSettingsSheet != setui::SHEET_NONE) settingsCloseSheet();
		break;
	case HA_ST_SHEET_SIGNOUT_CONFIRM:
		if (gState == ST_SB_SETTINGS && gSettingsSheet == setui::SHEET_SIGN_OUT) settingsConfirmSignOut();
		break;
	case HA_ST_SHEET_CLEAR_CONFIRM:
		if (gState == ST_SB_SETTINGS && gSettingsSheet == setui::SHEET_KIDS_CLEAR) settingsConfirmClearKids();
		break;
	case HA_ST_SHEET_CHANGE_PIN:
		if (gState == ST_SB_SETTINGS && gSettingsSheet == setui::SHEET_KIDS_PIN)
		{
			settingsCloseSheet();
			pinOpen(PIN_CHANGE_PIN);
		}
		break;
	case HA_ST_SHEET_REMOVE_PIN:
		if (gState == ST_SB_SETTINGS && gSettingsSheet == setui::SHEET_KIDS_PIN)
		{
			settingsCloseSheet();
			kidsStartPinRemove();
		}
		break;
	case HA_AUDIO_ONLY:
		if (gState == ST_PLAYING) toggleAudioOnly();
		break;
	case HA_VIDEO_ASPECT:
		if (gState == ST_PLAYING && !gShortsMode) setVideoFillMode(hit.value != 0);
		break;
	case HA_OPEN_LIBRARY:
		if (isBrowsingState(gState)) openLibrary();
		break;
	case HA_DETAILS_LIKE:
		if (gState == ST_DETAILS && !gDlDialogOpen && detailsui::localLikeSaveEnabled(gAuth.signedIn(), gKidsMode))
			toggleLibraryFromDetails(true);
		break;
	case HA_DETAILS_SAVE:
		if (gState == ST_DETAILS && !gDlDialogOpen && detailsui::localLikeSaveEnabled(gAuth.signedIn(), gKidsMode))
			toggleLibraryFromDetails(false);
		break;
	case HA_DETAILS_DOWNLOAD:
		if (gState == ST_DETAILS && !gDlDialogOpen && detailsui::downloadEnabled(gKidsMode))
		{
			if (gDetailsModalClosedMs > 0 && btNowMs() - gDetailsModalClosedMs < 300) break;
			downloadFromDetails();
		}
		break;
	case HA_DL_OPTION:
		if (gState == ST_DETAILS && gDlDialogOpen && hit.value >= 0 && hit.value < DOWNLOAD_DIALOG_OPTIONS)
		{
			gDlDialogSel = hit.value;
			startDownloadOption(hit.value);
		}
		break;
	case HA_DL_CONFIRM:
		if (gState == ST_DETAILS && gDlDialogOpen) startDownloadOption(gDlDialogSel);
		break;
	case HA_DL_CANCEL:
	case HA_DL_BACKDROP:
		if (gState == ST_DETAILS && gDlDialogOpen) cancelDownloadDialog();
		break;
	case HA_DOWNLOAD_TAB:
		if (gState == ST_DOWNLOADS && !gKidsMode) selectDownloadsTab(hit.value);
		break;
	case HA_DOWNLOAD_DELETE:
		if (gState == ST_DOWNLOADS && !gKidsMode) deleteDownloadAt(hit.value);
		break;
	case HA_DOCK_HOME:
		if (isBrowsingState(gState))
		{
			if (gState == ST_HOME)
			{
				resetFeedSwipe();
				gDockFocus = -1;
				gHomeSel = 0;
				resetListScroll(gHomeTop, gHomeScroll);
				gBottomDirty = true;
				btLog("ui: home dock -> top");
			}
			else
			{
				gHomeSel = 0;
				resetListScroll(gHomeTop, gHomeScroll);
				goHome();
			}
		}
		break;
	case HA_DOCK_SHORTS:
		if (isBrowsingState(gState) && !gKidsMode) enterShortsMode();
		break;
	case HA_DOCK_SUBS:
		if (isBrowsingState(gState) && !gKidsMode) openSubscriptions();
		break;
	case HA_DOCK_YOU:
		if (isBrowsingState(gState)) openYou();
		break;
	case HA_YOU_HISTORY:
		if (gState == ST_YOU && !gKidsMode) { gYouSel = 0; activateYouRow(); }
		break;
	case HA_HISTORY_CLEAR:
		if (gState == ST_HISTORY && !gKidsMode) openHistoryClearDialog();
		break;
	case HA_HISTORY_CLEAR_CANCEL:
		if (gState == ST_HISTORY && gHistClearDialogOpen) cancelHistoryClearDialog();
		break;
	case HA_HISTORY_CLEAR_CONFIRM:
		if (gState == ST_HISTORY && gHistClearDialogOpen) confirmHistoryClearDialog();
		break;
	case HA_HISTORY_ITEM_MENU:
		if (gState == ST_HISTORY && !gKidsMode) openHistoryItemMenu(hit.value);
		break;
	case HA_HISTORY_ITEM_DELETE:
		if (gState == ST_HISTORY && gHistMenuIndex >= 0)
		{
			int idx = hit.value;
			gHistMenuIndex = -1;
			gBottomDirty = true;
			removeHistoryItemAt(idx);
		}
		break;
	case HA_HISTORY_MENU_CLOSE:
		if (gState == ST_HISTORY && gHistMenuIndex >= 0)
		{
			gHistMenuIndex = -1;
			gBottomDirty = true;
		}
		break;
	case HA_HISTORY_SWIPE_DELETE:
		if (gState == ST_HISTORY && gHistSwipeOpenIndex >= 0)
		{
			int idx = gHistSwipeOpenIndex;
			resetHistorySwipe();
			gBottomDirty = true;
			removeHistoryItemAt(idx);
		}
		break;
	case HA_HISTORY_SWIPE_CLOSE:
		if (gState == ST_HISTORY &&
		    (gHistSwipeOpenIndex >= 0 || gHistSwipeActive || gHistSwipeSettling))
			closeHistorySwipeAnimated();
		break;
	case HA_HISTORY_SWIPE_DRAG:
		if (gState == ST_HISTORY && gHistSwipeOpenIndex >= 0) closeHistorySwipeAnimated();
		break;
	case HA_FEED_MARK_WATCHED:
		if ((gState == ST_HOME || gState == ST_SUBS) && gFeedSwipeOpenIndex >= 0 && markWatchedFeatureAvailable())
		{
			int idx = gFeedSwipeOpenIndex;
			std::string vid = gFeedSwipeVideoId;
			AppState st = gState;
			resetFeedSwipe();
			gBottomDirty = true;
			markWatchedFromFeed(st, idx, vid);
		}
		break;
	case HA_FEED_SWIPE_CLOSE:
		if ((gState == ST_HOME || gState == ST_SUBS) &&
		    (gFeedSwipeOpenIndex >= 0 || gFeedSwipeActive || gFeedSwipeSettling))
			closeFeedSwipeAnimated();
		break;
	case HA_FEED_SWIPE_DRAG:
		if ((gState == ST_HOME || gState == ST_SUBS) && gFeedSwipeOpenIndex >= 0)
			closeFeedSwipeAnimated();
		break;
	case HA_YOU_LIBRARY:
		if (gState == ST_YOU && !gKidsMode) { gYouSel = 1; activateYouRow(); }
		break;
	case HA_YOU_DOWNLOADS:
		if (gState == ST_YOU && !gKidsMode) { gYouSel = 2; activateYouRow(); }
		break;
	case HA_YOU_SETTINGS:
		if (gState == ST_YOU && !gKidsMode) { gYouSel = 3; gYouFocusVisible = false; sbOpenSettings(); }
		break;
	case HA_YOU_QUIT:
		if (gState == ST_YOU && !gKidsMode) { gYouSel = 4; activateYouRow(); }
		break;
	case HA_IMPORT_OPEN:
		if (!gKidsMode) openImport();
		break;
	case HA_IMPORT_BACK:
		if (gState == ST_IMPORT) navBackOrHome();
		break;
	case HA_IMPORT_REBUILD:
		if (gState == ST_IMPORT && gProfile.hasData())
		{
			gProfile.refreshRecommendations(true, true);
			gImportNotice = "Rebuilding For You recommendations...";
			gImportNoticeUntil = btNowMs() + 4000;
			gBottomDirty = true;
			btLog("profile: user requested recommendation rebuild");
		}
		break;
	case HA_IMPORT_CLEAR:
		if (gState == ST_IMPORT && gProfile.hasData())
		{
			long long now = btNowMs();
			if (gImportClearConfirmUntil && now < gImportClearConfirmUntil)
			{
				gImportClearConfirmUntil = 0;
				gProfile.clearImported();
				gImportNotice = "Imported subscriptions and history removed";
				gImportNoticeUntil = now + 4000;
				btLog("profile: user cleared imported data");
			}
			else
			{
				gImportClearConfirmUntil = now + 4000;
				gImportNotice = "Tap Clear again to remove imported subscriptions & history";
				gImportNoticeUntil = now + 4000;
			}
			gBottomDirty = true;
		}
		break;
	case HA_IMPORT_RETRY:
		if (gState == ST_IMPORT) gProfile.startImportSession((int)getpid());
		break;
	case HA_CHANNEL_LOCAL_SUB:
	case HA_CHANNEL_SUB:
		if (gState == ST_CHANNEL && !gKidsMode) toggleChannelSubscription();
		break;
	case HA_CHANNEL_UNBLOCK:
		if (gState == ST_CHANNEL && !gKidsMode && channelIsBlocked(currentChannelId()))
			toggleCurrentChannelBlocked();
		break;
	case HA_CHANNEL_MORE:
		if (gState == ST_CHANNEL && !gKidsMode)
		{
			if (gChannelMenuOpen) closeChannelMenuToMore(false);
			else openChannelMenu(false);
		}
		break;
	case HA_CHANNEL_MENU_CLOSE:
		if (gState == ST_CHANNEL && gChannelMenuOpen) closeChannelMenuToMore(false);
		break;
	case HA_CHANNEL_BLOCK_TOGGLE:
		if (gState == ST_CHANNEL && gChannelMenuOpen && !gKidsMode) toggleCurrentChannelBlocked();
		break;
	case HA_SUBS_CHANNELS:
		if (gState == ST_SUBS && !gKidsMode) openSubChannels();
		break;
	case HA_YOU_ACCOUNT:
		if (gState == ST_YOU && !gKidsMode) { gYouFocusVisible = false; sbOpenSettings(); settingsTabSet(2); }
		break;
	case HA_YOU_SIGNIN:
		if (gState == ST_YOU && !gAuth.signedIn() && !gKidsMode) { gYouFocusVisible = false; sbOpenSettings(); settingsTabSet(2); }
		break;
	case HA_YOU_KIDS_PARENT:
		if (gState == ST_YOU && gKidsMode) { gYouSel = 0; gYouFocusVisible = false; pinOpen(PIN_OPEN_SETTINGS); }
		break;
	case HA_YOU_KIDS_EXIT:
		if (gState == ST_YOU && gKidsMode) { gYouSel = 1; gYouFocusVisible = false; pinOpen(PIN_EXIT_KIDS); }
		break;
	case HA_KIDS_TOGGLE:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_KIDS && gSettingsSheet == setui::SHEET_NONE)
		{
			gKidsFocus = kFocusNone;
			kidsToggleFromSettings();
		}
		break;
	case HA_KIDS_LEVEL:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_KIDS && gSettingsSheet == setui::SHEET_NONE)
		{
			gKidsFocus = kFocusNone;
			kidsSetLevel(hit.value);
		}
		break;
	case HA_KIDS_SEARCH:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_KIDS && gSettingsSheet == setui::SHEET_NONE)
		{
			gKidsFocus = kFocusNone;
			kidsToggleSearch();
		}
		break;
	case HA_KIDS_CATEGORIES:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_KIDS && gSettingsSheet == setui::SHEET_NONE)
		{
			gKidsFocus = kFocusNone;
			kidsOpenCategoriesPage();
		}
		break;
	case HA_KIDS_CAT_DEFAULTS:
		if (gState == ST_SB_SETTINGS && gKidsCatsOpen) kidsResetCategoriesToDefaults();
		break;
	case HA_KIDS_CAT_BACK:
		if (gState == ST_SB_SETTINGS && gKidsCatsOpen) kidsCloseCategoriesPage();
		break;
	case HA_KIDS_CAT_HIDE:
		if (gState == ST_SB_SETTINGS && gKidsCatsOpen)
		{
			gKidsCatSel = hit.value;
			gKidsCatSide = 0;
			kidsCategoryHideAt(hit.value);
		}
		break;
	case HA_KIDS_CAT_ADD:
		if (gState == ST_SB_SETTINGS && gKidsCatsOpen)
		{
			int level = std::max(0, std::min(2, gPrefKidsLevel));
			kidsEnsureCategorySelection(level);
			kidsEnsureCategoryOrder(level);
			auto cols = setui::categoryColumns(gPrefKidsCats[level], gPrefKidsCatOrder[level]);
			if (hit.value >= 0 && hit.value < (int)cols.hidden.size())
			{
				gKidsCatSide = 1;
				gKidsCatSel = hit.value;
				kidsCategoryAddId(cols.hidden[(size_t)hit.value]);
			}
		}
		break;
	case HA_KIDS_CAT_REORDER:
		break;
	case HA_KIDS_PIN_CHANGE:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_KIDS && gSettingsSheet == setui::SHEET_NONE)
		{
			gKidsFocus = kFocusNone;
			kidsPinTileAction();
		}
		break;
	case HA_KIDS_PIN_REMOVE:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_KIDS && gSettingsSheet == setui::SHEET_NONE)
			kidsStartPinRemove();
		break;
	case HA_KIDS_BACK:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_KIDS) sbCloseSettings();
		break;
	case HA_PIN_DIGIT:
		if (gPinPurpose != PIN_NONE) { gPinFocusVisible = false; pinDigitKey(hit.value); }
		break;
	case HA_PIN_CLEAR:
		if (gPinPurpose != PIN_NONE) { gPinFocusVisible = false; pinClearKey(); }
		break;
	case HA_PIN_BACK:
		if (gPinPurpose != PIN_NONE) { gPinFocusVisible = false; pinBackspaceKey(); }
		break;
	case HA_PIN_CANCEL:
		if (gPinPurpose != PIN_NONE) { btLog("kids: pin prompt cancelled"); pinClose(); }
		break;
	case HA_QUALITY_OPEN:
		if (gState == ST_PLAYING) openPlayerSheet(1, -1);
		break;
	case HA_PLAYER_SPEED:
		if (gState == ST_PLAYING) openPlayerSheet(2, -1);
		break;
	case HA_PLAYER_MORE:
		if (gState == ST_PLAYING) openPlayerSheet(1, -1);
		break;
	case HA_SHEET_DONE:
	case HA_SHEET_BACKDROP:
		if (gState == ST_PLAYING && gPlayerSheetOpen) closePlayerSheet();
		break;
	case HA_SHEET_QUIT:
		if (gState == ST_PLAYING && gPlayerSheetOpen) { gPlayerSheetOpen = false; gQuit = true; btLog("player: quit from options sheet"); }
		break;
	case HA_SHEET_SETTINGS:
		if (gState == ST_PLAYING && gPlayerSheetOpen) { closePlayerSheet(); sbOpenSettings(); }
		break;
	case HA_SHEET_QUALITY:
		if (gState == ST_PLAYING && gPlayerSheetOpen && hit.value >= 360)
		{
			gPlayerSheetRow = 1;
			gPlayerSheetCol = std::max(0, std::min(2, qualityIndex(hit.value)));
			playerSheetApplyQuality(gPlayerSheetCol);
		}
		break;
	case HA_SHEET_SPEED:
		if (gState == ST_PLAYING && gPlayerSheetOpen)
		{
			gPlayerSheetRow = 2;
			gPlayerSheetCol = std::max(0, std::min(4, hit.value));
			playerSetSpeedIndex(gPlayerSheetCol);
		}
		break;
	case HA_SHEET_PICTURE:
		if (gState == ST_PLAYING && gPlayerSheetOpen)
		{
			gPlayerSheetRow = 3;
			gPlayerSheetCol = hit.value ? 1 : 0;
			setVideoFillMode(gPlayerSheetCol == 1);
		}
		break;
	case HA_SHEET_VOL_DOWN:
		if (gState == ST_PLAYING && gPlayerSheetOpen) { gPlayerSheetRow = 4; gPlayerSheetCol = 0; adjustVideoVolume(-5); }
		break;
	case HA_SHEET_VOL_UP:
		if (gState == ST_PLAYING && gPlayerSheetOpen) { gPlayerSheetRow = 4; gPlayerSheetCol = 1; adjustVideoVolume(5); }
		break;
	case HA_UNDO_SKIP:
		if (gState == ST_PLAYING) sbDoUndo();
		break;
	case HA_UPDATE_CHECK:
		gUpdateSel = 0;
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_UPDATES && gSettingsSheet == setui::SHEET_NONE)
			updateTriggerAction(setui::UACT_CHECK);
		break;
	case HA_UPDATE_INSTALL:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_UPDATES && gSettingsSheet == setui::SHEET_NONE)
		{
			gUpdateSel = 1;
			updateTriggerAction(setui::UACT_DOWNLOAD);
		}
		break;
	case HA_UPDATE_RESTART:
		if (gState == ST_SB_SETTINGS && gSettingsTab == setui::TAB_UPDATES && gSettingsSheet == setui::SHEET_NONE)
			updateTriggerAction(setui::UACT_RESTART);
		break;
	case HA_LIB_TAB:
		if (gState == ST_LIBRARY) selectLibraryTab(hit.value);
		break;
	case HA_LIB_REFRESH:
		if (gState == ST_SUBS) refreshSubsFeed();
		else if (gState == ST_CHANNELS)
		{
			if (gAuth.signedIn()) fetchAccountChannels(true);
			else refreshLocalChannelsView();
		}
		else if (gState == ST_HISTORY) fetchAccountTab(3, true);
		else if (gState == ST_LIBRARY && gAuth.signedIn()) fetchAccountTab(4, true);
		else if (gState == ST_PLAYLIST) reloadPlaylist();
		break;
	case HA_LIST_MORE:
		if (gState == ST_SUBS) fetchAccountTabMore(2);
		else if (gState == ST_CHANNELS) fetchAccountChannelsMore();
		else if (gState == ST_HISTORY) fetchAccountTabMore(3);
		else if (gState == ST_CHANNEL) loadChannelMore();
		break;
	case HA_SB_UNDO:
		if (gState == ST_PLAYING) sbDoUndo();
		break;
	case HA_HOME_URL:
		if (gKidsMode) break;
		gUrlText = "https://www.youtube.com/watch?v=";
		gNotice.clear();
		gState = ST_IDLE;
		gBottomDirty = true;
		break;
	case HA_HOME_SEARCH:
		openSearchInput();
		break;
	case HA_GO_HOME:
		if (isBrowsingState(gState)) goHome();
		break;
	case HA_NAV_BACK:
		if (isBrowsingState(gState) && gState != ST_HOME) navBackOrHome();
		break;
	case HA_TOPIC:
		if (gState == ST_HOME) selectHomeTopic(hit.value, false);
		break;
	case HA_CARD:
		if (gState == ST_HOME) { gHomeSel = hit.value; activateActiveItem(); }
		else if (gState == ST_SEARCH)
		{
			gSearchSel = hit.value;
			gSearchResultsFocus = searchui::ResultsFocus::Row;
			activateActiveItem();
		}
		else if (gState == ST_CHANNEL) { gChannelSel = hit.value; activateActiveItem(); }
		else if (gState == ST_SUBS) { gSubsSel = hit.value; activateActiveItem(); }
		else if (gState == ST_CHANNELS) { gChannelsSel = hit.value; activateActiveItem(); }
		else if (gState == ST_HISTORY) { gHistSel = hit.value; activateActiveItem(); }
		else if (gState == ST_LIBRARY) { gLibSel = hit.value; activateActiveItem(); }
		else if (gState == ST_PLAYLIST) { gPlaylistSel = hit.value; activateActiveItem(); }
		else if (gState == ST_DOWNLOADS) { gDownloadsSel = hit.value; activateDownloadItem(); }
		else if (gState == ST_PLAYING && gPlayPage == PP_RELATED) { gPlayRelSel = hit.value; activateActiveItem(); }
		break;
	case HA_LIST_DRAG:
		break;
	case HA_INFO_DRAG:
		if (gState == ST_DETAILS && !gDlDialogOpen &&
		    (int)gDetailsDescLines.size() > detailsui::descriptionVisibleLines(false))
		{
			gDetailsExpanded = !gDetailsExpanded;
			gDetailsScroll = 0;
			gBottomDirty = true;
			btLog("details: description %s", gDetailsExpanded ? "expanded" : "collapsed");
		}
		break;
	case HA_SEARCH_EDIT:
		openSearchInput();
		break;
	case HA_SEARCH_FIELD:
		if (gState == ST_SEARCH_INPUT)
		{
			gSearchTypingFocus = searchui::TypingFocus::Field;
			gSearchTypingFocusVisible = true;
			gBottomDirty = true;
		}
		break;
	case HA_SEARCH_CLEAR:
		if (gState == ST_SEARCH_INPUT) clearSearchTypingField();
		else if (gState == ST_SEARCH) clearSearchAndOpenTyping();
		break;
	case HA_SEARCH_SUBMIT:
		submitSearch();
		break;
	case HA_SEARCH_BACK:
		if (gState == ST_SEARCH) navBackOrHome();
		break;
	case HA_SEARCH_CANCEL:
		if (gState == ST_SEARCH_INPUT) navBackOrHome();
		break;
	case HA_DETAILS_PLAY:
		if (gState == ST_DETAILS) playVideoFromDetails();
		break;
	case HA_DETAILS_CHANNEL:
		if (gState == ST_DETAILS && !gDlDialogOpen && detailsui::channelLinkEnabled(gKidsMode))
		{
			std::string cid = !gDetails.channelId.empty() ? gDetails.channelId : gDetailItem.channelId;
			if (!cid.empty()) openChannel(cid, ST_DETAILS, gDetails.channel.empty() ? gDetailItem.channel : gDetails.channel);
		}
		break;
	case HA_DETAILS_REFRESH:
		if (gState == ST_DETAILS && !gDlDialogOpen) detailsReload();
		else if (gState == ST_HOME) reloadHomeFeed();
		break;
	case HA_DETAILS_BACK:
		if (gDlDialogOpen) break;
		if (gState == ST_IDLE) goHome();
		else if (isBrowsingState(gState) && gState != ST_HOME) navBackOrHome();
		break;
	case HA_CHANNEL_BACK:
		if (isBrowsingState(gState) && gState != ST_HOME) navBackOrHome();
		break;
	case HA_CHANNEL_REFRESH:
		if (gState == ST_CHANNEL) channelReload();
		break;
	case HA_PLAY_PAGE:
		if (gState == ST_PLAYING) playPageSet(hit.value);
		break;
	case HA_SPEED:
		if (gState == ST_PLAYING) cycleSpeed();
		break;
	case HA_VOL_DOWN:
		if (gState == ST_PLAYING) adjustVideoVolume(-5);
		break;
	case HA_VOL_UP:
		if (gState == ST_PLAYING) adjustVideoVolume(5);
		break;
	case HA_RELATED_OPEN:
		if (gState == ST_PLAYING && gPlayPage == PP_RELATED) { gPlayRelSel = hit.value; activateActiveItem(); }
		break;
	case HA_SHORTS_ENTER:
		if (!gShortsMode && isBrowsingState(gState)) enterShortsMode();
		break;
	case HA_PLAY_COMMENTS_MORE:
		if (gState == ST_PLAYING && gPlayPage == PP_COMMENTS && btValidVideoId(gMedia.videoId))
		{
			gPlayCommentsAutoMoreArmed = true;
			gShortsComments.retryMore(gMedia.videoId);
		}
		break;
	case HA_PLAY_COMMENTS_RETRY:
		if (gState == ST_PLAYING && gPlayPage == PP_COMMENTS && btValidVideoId(gMedia.videoId))
			gShortsComments.open(gMedia.videoId);
		break;
	case HA_PLAY_COMMENT_REPLIES:
		if (gState == ST_PLAYING && gPlayPage == PP_COMMENTS && btValidVideoId(gMedia.videoId))
		{
			ShortCommentsSnapshot cs = gShortsComments.snapshot(gMedia.videoId);
			if (hit.value >= 0 && hit.value < (int)cs.comments.size())
				gShortsComments.requestReplies(gMedia.videoId, cs.comments[hit.value].id);
		}
		break;
	case HA_SHORTS_EXIT: case HA_SHORTS_HOME: case HA_SHORTS_PREV: case HA_SHORTS_NEXT: case HA_SHORTS_PAUSE:
	case HA_SHORTS_COMMENTS: case HA_SHORTS_VOL_DOWN: case HA_SHORTS_VOL_UP:
	case HA_SHORTS_CLOSE_COMMENTS: case HA_SHORTS_MORE: case HA_SHORTS_COMMENTS_RETRY: case HA_SHORTS_RETRY:
	case HA_SHORTS_RETRY_FEED:
		if (gShortsMode) shortsHandleAction(hit.action, hit.value);
		break;
	default:
		break;
	}
}

static bool isScrollableHit(const Hit& h)
{
	if (h.action == HA_LIST_DRAG || h.action == HA_INFO_DRAG) return true;
	if (h.action == HA_FEED_SWIPE_DRAG || h.action == HA_HISTORY_SWIPE_DRAG) return true;
	if (h.action == HA_CARD && (isListState(gState) || (gState == ST_PLAYING && gPlayPage == PP_RELATED))) return true;
	return false;
}

static bool stateAllowsDrag()
{
	return isListState(gState) || gState == ST_DETAILS ||
	       (gState == ST_PLAYING && (gPlayPage == PP_INFO || gPlayPage == PP_RELATED || gPlayPage == PP_COMMENTS));
}

static int touchStepPx()
{
	if (gState == ST_DETAILS) return 24;
	if (gState == ST_PLAYING && gPlayPage == PP_INFO) return 18;
	if (gState == ST_PLAYING && gPlayPage == PP_COMMENTS) return 24;
	return std::max(1, PX(searchui::kRowPitch));
}

static void handleTouchDown(int x, int y)
{
	setBrowseFocusVisible(false);
	if (gState == ST_SEARCH) gSearchResultsFocusVisible = false;
	stopListFling();
	resetListDragVelocity();
	gTouchDrag = false;
	gTouchMoved = false;
	gTouchHoriz = false;
	gTouchHasPending = false;
	gTouchAccum = 0;
	gTouchAccumX = 0;
	gTouchLastY = y;
	gTouchLastX = x;
	gTouchDragStartX = x;
	gTouchDragStartY = y;
	if (gState == ST_DETAILS && !gDlDialogOpen && gDetailsModalClosedMs > 0 &&
	    btNowMs() - gDetailsModalClosedMs < 300)
		return;
	if (gState == ST_PLAYING && !gShortsMode)
	{
		if (gPlayerIdle)
		{
			playerNoteInput(btNowMs());
			gPlayerTouchSwallow = true;
			return;
		}
		playerNoteInput(btNowMs());
	}
	gHomePullCandidate = false;
	gHomePullDragging = false;
	gHomePullOffset = 0;
	gHomePullStartTop = false;
	gHomePullAnimLastMs = btNowMs();
	gSubsPullCandidate = false;
	gSubsPullDragging = false;
	gSubsPullStartBottom = false;
	gSubsPullOffset = 0;
	gSubsPullLastY = y;
	gSubsPullAnimLastMs = btNowMs();
	gSubsRefreshCandidate = false;
	gSubsRefreshDragging = false;
	gSubsRefreshStartTop = false;
	gSubsRefreshOffset = 0;
	gSubsRefreshAnimLastMs = btNowMs();
	if (gState == ST_HOME && gPinPurpose == PIN_NONE && y >= HOME_FEED_Y && y < DOCK_SPLIT_LOGICAL_Y &&
	    !homeRefreshBusy())
	{
		gHomePullCandidate = true;
		gHomePullStartTop = (gHomeScroll.offset <= 0);
	}
	if (gState == ST_SUBS && gPinPurpose == PIN_NONE && y >= PX(SUBS_ROWS_Y_PX) && y < DOCK_SPLIT_LOGICAL_Y &&
	    !gSubs.page.items.empty() && !subsRefreshBusy())
	{
		gSubsRefreshCandidate = true;
		gSubsRefreshStartTop = (gSubsScroll.offset <= 0);
	}
	if (gState == ST_SUBS && gPinPurpose == PIN_NONE && y >= SUBS_FEED_Y && y < DOCK_SPLIT_LOGICAL_Y && subsCanLoadMore())
	{
		gSubsPullCandidate = true;
		gSubsPullStartBottom = subsListAtBottom();
	}
	if (gState == ST_SB_SETTINGS && gPinPurpose == PIN_NONE && gSettingsSheet == setui::SHEET_NONE && gKidsCatsOpen)
	{
		for (auto it = gHits.rbegin(); it != gHits.rend(); ++it)
		{
			const SDL_Rect& r = it->r;
			if (!(x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)) continue;
			if (it->action == HA_KIDS_CAT_REORDER)
			{
				if (getenv("BT_DEBUG")) btLog("touch: hit action=%d val=%d at %d,%d", it->action, it->value, x, y);
				kidsCatsBeginDrag(it->value, (int)lround(y * gUiScale));
				gTouchDrag = true;
				gTouchDragStartY = y;
				gTouchLastY = y;
				gCatTouchSide = 0;
				return;
			}
			if (it->action == HA_KIDS_CAT_HIDE || it->action == HA_KIDS_CAT_ADD)
			{
				if (getenv("BT_DEBUG")) btLog("touch: hit action=%d val=%d at %d,%d", it->action, it->value, x, y);
				gTouchPending = *it;
				gTouchHasPending = true;
				gTouchDrag = true;
				gTouchHoriz = false;
				gTouchDragStartY = y;
				gTouchLastY = y;
				gCatTouchSide = it->action == HA_KIDS_CAT_ADD ? 1 : 0;
				return;
			}
			break;
		}
		if (y >= PX(setui::kCatListTop) && y < PX(setui::kCatListClipBottom) && x >= PX(32) && x < PX(992))
		{
			gTouchDrag = true;
			gTouchHoriz = false;
			gTouchHasPending = false;
			gTouchDragStartY = y;
			gTouchLastY = y;
			gCatTouchSide = x >= PX(512) ? 1 : 0;
			return;
		}
	}
	if (gState == ST_HOME && gPinPurpose == PIN_NONE && y >= 42 && y < 78)
	{
		// Horizontal category strip: tap selects a chip, drag scrolls it with a peek of the next chip.
		gTouchDrag = true;
		gTouchHoriz = true;
		gHomeChipDragging = true;
		for (auto it = gHits.rbegin(); it != gHits.rend(); ++it)
		{
			const SDL_Rect& r = it->r;
			if (it->action == HA_TOPIC && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
			{
				gTouchPending = *it;
				gTouchHasPending = true;
				break;
			}
		}
		return;
	}
	for (auto it = gHits.rbegin(); it != gHits.rend(); ++it)
	{
		const SDL_Rect& r = it->r;
		if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
		{
			if (getenv("BT_DEBUG")) btLog("touch: hit action=%d val=%d at %d,%d", it->action, it->value, x, y);
			if (it->action == HA_ST_SCROLL_DRAG)
			{
				gTouchDrag = true;
				gSheetDrag = true;
				gTouchHasPending = false;
				gTouchLastY = y;
				return;
			}
			if (isScrollableHit(*it))
			{
				gTouchDrag = true;
				if (it->action == HA_CARD || it->action == HA_FEED_SWIPE_DRAG ||
				    it->action == HA_HISTORY_SWIPE_DRAG || (gState == ST_DETAILS && it->action == HA_INFO_DRAG))
				{
					gTouchPending = *it;
					gTouchHasPending = true;
				}
				return;
			}
			handleHit(*it, x);
			return;
		}
	}
	if (gPinPurpose != PIN_NONE) return;
	if (gState == ST_HISTORY && gHistClearDialogOpen) return;
	if (stateAllowsDrag()) gTouchDrag = true;
}

static void handleTouchMove(int x, int y)
{
	if (gPlayerTouchSwallow) return;
	if (!gTouchDrag) return;
	if (gSheetDrag && gSettingsSheet == setui::SHEET_UPDATES_NOTES)
	{
		int dy = y - gTouchLastY;
		gTouchLastY = y;
		if (dy != 0)
		{
			gSheetScroll = std::max(0, std::min(gSheetMaxScroll, gSheetScroll - (int)lround(dy * gUiScale)));
			gBottomDirty = true;
		}
		return;
	}
	if (gState == ST_SB_SETTINGS && gKidsCatsOpen && gPinPurpose == PIN_NONE && gSettingsSheet == setui::SHEET_NONE)
	{
		if (gKidsCatDragArmed)
		{
			kidsCatsUpdateDrag((int)lround(y * gUiScale));
			gTouchMoved = true;
			gBottomDirty = true;
			return;
		}
		int dy = y - gTouchLastY;
		gTouchLastY = y;
		if (!gTouchMoved)
		{
			if (std::abs(y - gTouchDragStartY) < 6) return;
			gTouchMoved = true;
		}
		int& scroll = gCatTouchSide == 1 ? gKidsCatHiddenScroll : gKidsCatOnScroll;
		scroll -= (int)lround(dy * gUiScale);
		kidsClampListScroll();
		gBottomDirty = true;
		return;
	}
	if (gState == ST_HISTORY && gTouchPending.action == HA_CARD && !gHistClearDialogOpen && gHistMenuIndex < 0)
	{
		int dx = x - gTouchDragStartX;
		int dy = y - gTouchDragStartY;
		int reveal = historyDeleteRevealPx();
		if (!gHistSwipeActive)
		{
			if (dx < -18 && (-dx) * 5 > std::abs(dy) * 6)
			{
				gHistSwipeActive = true;
				gHistSwipeSettling = false;
				gHistSwipeDragFromOpen = false;
				gHistDragIndex = gTouchPending.value;
				gHistSwipeDragStartOffset = 0.0;
				gHistSwipeVisual = std::max(0.0, std::min((double)reveal, (double)(-dx)));
				gHistSwipeOpenIndex = -1;
				gHistSel = std::max(0, std::min((int)gHist.page.items.size() - 1, gHistDragIndex));
				gTouchMoved = true;
				gBottomDirty = true;
				return;
			}
			if (std::abs(dx) > 10 && std::abs(dx) > std::abs(dy))
			{
				// Horizontal gesture that is not a left swipe: swallow it so releasing on the
				// card does not open the video.
				gTouchMoved = true;
				return;
			}
		}
		else
		{
			gHistSwipeVisual = std::max(0.0, std::min((double)reveal, (double)(-dx)));
			gTouchMoved = true;
			gBottomDirty = true;
			return;
		}
	}
	if (gState == ST_HISTORY && gTouchPending.action == HA_HISTORY_SWIPE_DRAG && !gHistClearDialogOpen &&
	    gHistMenuIndex < 0)
	{
		int dx = x - gTouchDragStartX;
		int dy = y - gTouchDragStartY;
		int reveal = historyDeleteRevealPx();
		if (!gHistSwipeActive)
		{
			if (std::abs(dx) > 6 && std::abs(dx) > std::abs(dy))
			{
				gHistSwipeActive = true;
				gHistSwipeSettling = false;
				gHistSwipeDragFromOpen = true;
				gHistSwipeOpenIndex = -1;
				gHistDragIndex = gTouchPending.value;
				gHistSwipeDragStartOffset = std::max(0.0, std::min((double)reveal, gHistSwipeVisual > 0.0 ? gHistSwipeVisual : (double)reveal));
				gHistSwipeVisual = std::max(0.0, std::min((double)reveal, gHistSwipeDragStartOffset - dx));
				gTouchMoved = true;
				gBottomDirty = true;
				return;
			}
			else if (std::abs(dy) > 10)
			{
				gTouchMoved = true;
				return;
			}
		}
		gHistSwipeVisual = std::max(0.0, std::min((double)reveal, gHistSwipeDragStartOffset - dx));
		gTouchMoved = true;
		gBottomDirty = true;
		return;
	}
	if ((gState == ST_HOME || gState == ST_SUBS) && gTouchPending.action == HA_FEED_SWIPE_DRAG)
	{
		int dx = x - gTouchDragStartX;
		int dy = y - gTouchDragStartY;
		int reveal = markWatchedRevealPx();
		if (!gFeedSwipeActive)
		{
			if (std::abs(dx) > 6 && std::abs(dx) > std::abs(dy))
			{
				gFeedSwipeActive = true;
				gFeedSwipeDragFromOpen = true;
				gFeedSwipeSettling = false;
				gFeedSwipeOpenIndex = -1;
				gFeedSwipeState = gState;
				gFeedSwipeDragIndex = gTouchPending.value;
				gFeedSwipeDragStartOffset =
				    std::max(0.0, std::min((double)reveal, gFeedSwipeVisual > 0.0 ? gFeedSwipeVisual : (double)reveal));
				gFeedSwipeVisual = std::max(0.0, std::min((double)reveal, gFeedSwipeDragStartOffset - dx));
				gTouchMoved = true;
				gBottomDirty = true;
			}
			else if (std::abs(dy) > 10)
			{
				gTouchMoved = true;
			}
			return;
		}
		gFeedSwipeVisual = std::max(0.0, std::min((double)reveal, gFeedSwipeDragStartOffset - dx));
		gTouchMoved = true;
		gBottomDirty = true;
		return;
	}
	if ((gState == ST_HOME || gState == ST_SUBS) && gTouchPending.action == HA_CARD)
	{
		int dx = x - gTouchDragStartX;
		int dy = y - gTouchDragStartY;
		int reveal = markWatchedRevealPx();
		if (!gFeedSwipeActive)
		{
			if (markWatchedFeatureAvailable() && dx < -18 && (-dx) * 5 > std::abs(dy) * 6)
			{
				int idx = gTouchPending.value;
				const std::vector<YtItem>* items = feedSwipeItemsForState(gState);
				if (items && idx >= 0 && idx < (int)items->size() && feedSwipeItemEligible((*items)[(size_t)idx]))
				{
					gFeedSwipeActive = true;
					gFeedSwipeDragFromOpen = false;
					gFeedSwipeSettling = false;
					gFeedSwipeState = gState;
					gFeedSwipeDragIndex = idx;
					gFeedSwipeVideoId = (*items)[(size_t)idx].videoId;
					gFeedSwipeDragStartOffset = 0.0;
					gFeedSwipeVisual = std::max(0.0, std::min((double)reveal, (double)(-dx)));
					gFeedSwipeOpenIndex = -1;
					if (gState == ST_HOME && !homeItems().empty())
						gHomeSel = std::max(0, std::min((int)homeItems().size() - 1, idx));
					else if (gState == ST_SUBS && !gSubs.page.items.empty())
						gSubsSel = std::max(0, std::min((int)gSubs.page.items.size() - 1, idx));
					gTouchMoved = true;
					gBottomDirty = true;
					return;
				}
			}
			if (std::abs(dx) > 10 && std::abs(dx) > std::abs(dy))
			{
				// Horizontal gesture on a card (including signed-in or ineligible cards): swallow it
				// so releasing over the card does not open the video.
				gTouchMoved = true;
				return;
			}
			// Vertical movement falls through to pull-to-refresh / list scrolling.
		}
		else
		{
			gFeedSwipeVisual = std::max(0.0, std::min((double)reveal, gFeedSwipeDragStartOffset - dx));
			gTouchMoved = true;
			gBottomDirty = true;
			return;
		}
	}
	if (gTouchHoriz)
	{
		int dx = x - gTouchLastX;
		gTouchLastX = x;
		if (dx == 0) return;
		gTouchAccumX += dx;
		if (!gTouchMoved && std::abs(gTouchAccumX) >= 8) gTouchMoved = true;
		if (!gTouchMoved) return;
		long long maxScroll = homeChipMaxScroll();
		gHomeChipScroll = std::max(0LL, std::min(maxScroll, gHomeChipScroll - (long long)gTouchAccumX));
		gTouchAccumX = 0;
		gBottomDirty = true;
		return;
	}
	if (gState == ST_HOME && gTouchDrag && !gTouchHoriz && gHomePullCandidate && gHomePullStartTop &&
	    !gFeedSwipeActive && !gFeedSwipeSettling && gFeedSwipeOpenIndex < 0)
	{
		int dx = x - gTouchDragStartX;
		int dy = y - gTouchDragStartY;
		if (!gHomePullDragging)
		{
			if (gHomeScroll.offset > 0) gHomePullCandidate = false;
			else if (dy > PULL_START_SLOP && dy * 2 > std::abs(dx) * 3)
			{
				gHomePullDragging = true;
				gTouchMoved = true;
				gTouchHasPending = false;
				gTouchAccum = 0;
			}
			else if (std::abs(dx) > 10 && std::abs(dx) >= dy) gHomePullCandidate = false;
			else if (dy > PULL_START_SLOP || dy < -PULL_START_SLOP) gHomePullCandidate = false;
		}
		if (gHomePullDragging)
		{
			int raw = std::max(0, dy - PULL_START_SLOP);
			gHomePullOffset = std::min(HOME_PULL_MAX, raw * 4 / 5);
			gHomePullVisual = (double)gHomePullOffset;
			gHomePullTarget = gHomePullOffset;
			gHomePullAnimLastMs = btNowMs();
			gBottomDirty = true;
			return;
		}
	}
	if (gState == ST_SUBS && gTouchDrag && !gTouchHoriz && gSubsRefreshCandidate && gSubsRefreshStartTop &&
	    !gFeedSwipeActive && !gFeedSwipeSettling && gFeedSwipeOpenIndex < 0 && !gSubsPullDragging)
	{
		int dx = x - gTouchDragStartX;
		int dy = y - gTouchDragStartY;
		if (!gSubsRefreshDragging)
		{
			if (gSubsScroll.offset > 0) gSubsRefreshCandidate = false;
			else if (dy > PULL_START_SLOP && dy * 2 > std::abs(dx) * 3)
			{
				gSubsRefreshDragging = true;
				gTouchMoved = true;
				gTouchHasPending = false;
				gTouchAccum = 0;
			}
			else if (std::abs(dx) > 10 && std::abs(dx) >= dy) gSubsRefreshCandidate = false;
			else if (dy > PULL_START_SLOP || dy < -PULL_START_SLOP) gSubsRefreshCandidate = false;
		}
		if (gSubsRefreshDragging)
		{
			int raw = std::max(0, dy - PULL_START_SLOP);
			gSubsRefreshOffset = std::min(SUBS_REFRESH_MAX, raw * 4 / 5);
			gSubsRefreshVisual = (double)gSubsRefreshOffset;
			gSubsRefreshTarget = gSubsRefreshOffset;
			gSubsRefreshAnimLastMs = btNowMs();
			gBottomDirty = true;
			return;
		}
	}
	if (gState == ST_SUBS && gTouchDrag && !gTouchHoriz && gSubsPullCandidate && !gSubsRefreshDragging)
	{
		if (gSubsPullDragging)
		{
			int delta = gSubsPullLastY - y;
			gSubsPullLastY = y;
			if (delta != 0)
			{
				int next = gSubsPullOffset + (int)lround(delta * 0.8);
				next = std::max(0, std::min(SUBS_PULL_MAX, next));
				gSubsPullOffset = next;
				gSubsPullVisual = (double)next;
				gSubsPullTarget = next;
				gSubsPullAnimLastMs = btNowMs();
				gBottomDirty = true;
			}
			return;
		}
		if (gSubsPullStartBottom && subsListAtBottom())
		{
			int dx = x - gTouchDragStartX;
			int dy = y - gTouchDragStartY;
			if (dy < -12 && (-dy) * 4 > std::abs(dx) * 5)
			{
				gSubsPullDragging = true;
				gTouchMoved = true;
				gTouchHasPending = false;
				gTouchAccum = 0;
				gSubsPullLastY = y;
				int raw = std::max(0, -dy - 10);
				int off = std::min(SUBS_PULL_MAX, raw * 4 / 5);
				gSubsPullOffset = off;
				gSubsPullVisual = (double)off;
				gSubsPullTarget = off;
				gSubsPullAnimLastMs = btNowMs();
				gBottomDirty = true;
				return;
			}
		}
	}
	(void)x;
	int dy = y - gTouchLastY;
	gTouchLastY = y;
	if (dy == 0) return;
	gTouchAccum += dy;
	bool listDrag = isListState(gState) || (gState == ST_PLAYING && gPlayPage == PP_RELATED);
	if (listDrag)
	{
		if (!gTouchMoved)
		{
			if (std::abs(gTouchAccum) < 8) return;
			gTouchMoved = true;
		}
		int moveLogical = gTouchAccum;
		gTouchAccum = 0;
		int deltaPx = -(int)lround((double)moveLogical * gUiScale);
		if (gState == ST_SUBS && gSubsPullCandidate && !gSubsPullDragging && !gSubsRefreshDragging &&
		    subsCanLoadMore() && deltaPx > 0 && subsListAtBottom())
		{
			gSubsPullDragging = true;
			gTouchHasPending = false;
			gSubsPullLastY = y;
			int raw = std::max(0, -moveLogical);
			int off = std::min(SUBS_PULL_MAX, raw * 4 / 5);
			gSubsPullOffset = off;
			gSubsPullVisual = (double)off;
			gSubsPullTarget = off;
			gSubsPullAnimLastMs = btNowMs();
			gBottomDirty = true;
			return;
		}
		if (deltaPx != 0)
		{
			if (gTouchEventMs > 0) recordListDragPx(deltaPx, gTouchEventMs);
			scrollListByPx(deltaPx);
		}
		return;
	}
	if (!gTouchMoved)
	{
		if (std::abs(gTouchAccum) < 8) return;
		gTouchMoved = true;
	}
	int step = touchStepPx();
	while (gTouchAccum >= step) { gTouchAccum -= step; scrollPageStep(-1); }
	while (gTouchAccum <= -step) { gTouchAccum += step; scrollPageStep(1); }
}

static void handleTouchUp(int x, int y)
{
	if (gPlayerTouchSwallow)
	{
		gPlayerTouchSwallow = false;
		return;
	}
	bool wasHomePull = gHomePullDragging;
	int homePullOff = gHomePullOffset;
	bool wasSubsPull = gSubsPullDragging;
	int subsPullOff = gSubsPullOffset;
	bool wasSubsRefresh = gSubsRefreshDragging;
	int subsRefreshOff = gSubsRefreshOffset;
	gHomePullCandidate = false;
	gHomePullDragging = false;
	gHomePullStartTop = false;
	gHomePullOffset = 0;
	gSubsPullCandidate = false;
	gSubsPullDragging = false;
	gSubsPullStartBottom = false;
	gSubsPullOffset = 0;
	gSubsRefreshCandidate = false;
	gSubsRefreshDragging = false;
	gSubsRefreshStartTop = false;
	gSubsRefreshOffset = 0;
	gSheetDrag = false;
	if (gState == ST_SB_SETTINGS && gKidsCatsOpen && gPinPurpose == PIN_NONE && gSettingsSheet == setui::SHEET_NONE)
	{
		bool handled = false;
		if (gKidsCatDragArmed)
		{
			kidsCatsEndDrag(true);
			handled = true;
		}
		else if (gTouchDrag)
		{
			if (!gTouchMoved && gTouchHasPending)
			{
				const SDL_Rect& r = gTouchPending.r;
				if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) handleHit(gTouchPending, x);
			}
			handled = true;
		}
		if (handled)
		{
			gTouchDrag = false;
			gTouchHoriz = false;
			gTouchHasPending = false;
			gTouchMoved = false;
			gTouchAccum = 0;
			gTouchAccumX = 0;
			return;
		}
	}
	if (gFeedSwipeActive)
	{
		int idx = gFeedSwipeDragIndex;
		double offset = gFeedSwipeVisual;
		bool dragFromOpen = gFeedSwipeDragFromOpen;
		AppState st = gFeedSwipeState;
		std::string vid = gFeedSwipeVideoId;
		gFeedSwipeActive = false;
		gFeedSwipeDragFromOpen = false;
		gFeedSwipeDragStartOffset = 0.0;
		const std::vector<YtItem>* items = feedSwipeItemsForState(st);
		bool valid = markWatchedFeatureAvailable() && st == gState && items && idx >= 0 && idx < (int)items->size() &&
		             (*items)[(size_t)idx].videoId == vid && feedSwipeItemEligible((*items)[(size_t)idx]);
		int reveal = markWatchedRevealPx();
		if (getenv("BT_DEBUG"))
			btLog("ui: feed swipe release offset=%.0f threshold=%d valid=%d from_open=%d", offset,
			      feedui::markWatchedOpenThreshold(reveal), valid ? 1 : 0, dragFromOpen ? 1 : 0);
		bool opens = dragFromOpen ? !feedui::markWatchedCloses((int)lround(offset), reveal)
		                          : feedui::markWatchedOpens((int)lround(offset), reveal);
		if (valid && opens)
		{
			gFeedSwipeState = st;
			gFeedSwipeOpenIndex = idx;
			gFeedSwipeVideoId = vid;
			gFeedSwipeDragIndex = idx;
			gFeedSwipeVisual = std::max(0.0, std::min((double)reveal, offset));
			gFeedSwipeSettling = true;
			gFeedSwipeAnimLastMs = btNowMs();
		}
		else if (valid && offset > 0.5)
		{
			gFeedSwipeState = st;
			gFeedSwipeOpenIndex = -1;
			gFeedSwipeVideoId = vid;
			gFeedSwipeDragIndex = idx;
			gFeedSwipeVisual = std::max(0.0, std::min((double)reveal, offset));
			gFeedSwipeSettling = true;
			gFeedSwipeAnimLastMs = btNowMs();
		}
		else
		{
			resetFeedSwipe();
		}
		gTouchDrag = false;
		gTouchHoriz = false;
		gTouchHasPending = false;
		gTouchMoved = false;
		gTouchAccum = 0;
		gTouchAccumX = 0;
		gBottomDirty = true;
		return;
	}
	if (gHistSwipeActive)
	{
		int idx = gHistDragIndex;
		double offset = gHistSwipeVisual;
		bool dragFromOpen = gHistSwipeDragFromOpen;
		gHistSwipeActive = false;
		gHistSwipeDragFromOpen = false;
		gHistSwipeDragStartOffset = 0.0;
		const auto& items = gHist.page.items;
		bool valid = idx >= 0 && idx < (int)items.size() && !gHistClearDialogOpen && gHistMenuIndex < 0;
		int reveal = historyDeleteRevealPx();
		if (getenv("BT_DEBUG"))
			btLog("ui: history swipe release offset=%.0f threshold=%d valid=%d from_open=%d", offset,
			      feedui::markWatchedOpenThreshold(reveal), valid ? 1 : 0, dragFromOpen ? 1 : 0);
		bool opens = dragFromOpen ? !feedui::markWatchedCloses((int)lround(offset), reveal)
		                          : feedui::markWatchedOpens((int)lround(offset), reveal);
		if (valid && opens)
		{
			gHistSwipeOpenIndex = idx;
			gHistDragIndex = idx;
			gHistSwipeVisual = std::max(0.0, std::min((double)reveal, offset));
			gHistSwipeSettling = true;
			gHistSwipeAnimLastMs = btNowMs();
		}
		else if (valid && offset > 0.5)
		{
			gHistSwipeOpenIndex = -1;
			gHistDragIndex = idx;
			gHistSwipeVisual = std::max(0.0, std::min((double)reveal, offset));
			gHistSwipeSettling = true;
			gHistSwipeAnimLastMs = btNowMs();
		}
		else
		{
			resetHistorySwipe();
		}
		gTouchDrag = false;
		gTouchHoriz = false;
		gTouchHasPending = false;
		gTouchMoved = false;
		gTouchAccum = 0;
		gTouchAccumX = 0;
		gBottomDirty = true;
		return;
	}
	if (wasHomePull)
	{
		gTouchDrag = false;
		gTouchHoriz = false;
		gTouchHasPending = false;
		gTouchMoved = false;
		gTouchAccum = 0;
		gTouchAccumX = 0;
		gHomePullVisual = (double)homePullOff;
		gHomePullAnimLastMs = btNowMs();
		gBottomDirty = true;
		if (homePullOff >= HOME_PULL_TRIGGER) reloadHomeFeed(true);
		return;
	}
	if (wasSubsRefresh)
	{
		gTouchDrag = false;
		gTouchHoriz = false;
		gTouchHasPending = false;
		gTouchMoved = false;
		gTouchAccum = 0;
		gTouchAccumX = 0;
		gSubsRefreshVisual = (double)subsRefreshOff;
		gSubsRefreshAnimLastMs = btNowMs();
		gBottomDirty = true;
		if (subsRefreshOff >= SUBS_REFRESH_TRIGGER) refreshSubsFeed();
		return;
	}
	if (wasSubsPull)
	{
		gTouchDrag = false;
		gTouchHoriz = false;
		gTouchHasPending = false;
		gTouchMoved = false;
		gTouchAccum = 0;
		gTouchAccumX = 0;
		gSubsPullVisual = (double)subsPullOff;
		gSubsPullAnimLastMs = btNowMs();
		gBottomDirty = true;
		if (subsPullOff >= SUBS_PULL_TRIGGER) fetchAccountTabMore(2);
		return;
	}
	if (gTouchDrag && gTouchHoriz)
	{
		gHomeChipDragging = false;
		if (!gTouchMoved && gTouchHasPending)
		{
			const SDL_Rect& r = gTouchPending.r;
			if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) handleHit(gTouchPending, x);
		}
		else if (gTouchMoved)
		{
			homeChipSnap();
			gBottomDirty = true;
		}
		gTouchDrag = false;
		gTouchHoriz = false;
		gTouchHasPending = false;
		gTouchMoved = false;
		gTouchAccum = 0;
		gTouchAccumX = 0;
		return;
	}
	if (gTouchDrag && gTouchHasPending && !gTouchMoved)
	{
		const SDL_Rect& r = gTouchPending.r;
		if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) handleHit(gTouchPending, x);
	}
	if (gTouchDrag && gTouchMoved && gTouchEventMs > 0 &&
	    ((isListState(gState) && gState != ST_YOU) || (gState == ST_PLAYING && gPlayPage == PP_RELATED)))
		maybeStartListFling(gTouchEventMs);
	resetListDragVelocity();
	gTouchDrag = false;
	gTouchHoriz = false;
	gTouchHasPending = false;
	gTouchMoved = false;
	gTouchAccum = 0;
	gTouchAccumX = 0;
}

// Wired and Bluetooth earbud transport buttons (KEY_PLAYPAUSE / KEY_PLAYCD / KEY_PAUSECD, etc.) arrive as
// Linux evdev key events from BlueZ's AVRCP uinput device or the headset itself. BananaOS has no MPRIS
// player, so without this listener earbud pause/play presses would be unhandled. Devices are rescanned
// periodically because BlueZ creates/removes its uinput node when earbuds connect/disconnect.
static const char* mediaKeyName(int code)
{
	switch (code)
	{
	case KEY_PLAYPAUSE: return "play/pause";
	case KEY_PLAY: return "play";
	case KEY_PLAYCD: return "play";
	case KEY_PAUSE: return "pause";
	case KEY_PAUSECD: return "pause";
	default: return "";
	}
}
static void handleMediaKeyEvent(int code)
{
	const char* name = mediaKeyName(code);
	if (!*name) return;
	if (gPinPurpose != PIN_NONE) return;
	if (gState == ST_PLAYING && !gShortsMode) playerNoteInput(btNowMs());
	if (gState != ST_PLAYING || !gMediaLoaded)
	{
		if (getenv("BT_DEBUG")) btLog("input: media key %s ignored (state=%d)", name, (int)gState);
		return;
	}
	bool before = gPlayer.paused();
	// Earbuds using BlueZ AVRCP send PLAY/PAUSE depending on their own (sometimes stale) state; treat those
	// and the standard PLAYPAUSE key as a toggle so a single earbud button press always works.
	if (code == KEY_PLAYPAUSE || code == KEY_PLAYCD || code == KEY_PAUSECD) gPlayer.togglePause();
	else if (code == KEY_PLAY)
	{
		if (before) gPlayer.setPaused(false);
	}
	else if (code == KEY_PAUSE)
	{
		if (!before) gPlayer.setPaused(true);
	}
	if (gPlayer.paused() != before)
	{
		gVideoNeedsRedraw = true;
		gBottomDirty = true;
		btLog("input: media key %s -> %s", name, gPlayer.paused() ? "paused" : "playing");
	}
	else if (getenv("BT_DEBUG"))
	{
		btLog("input: media key %s ignored (already %s)", name, before ? "paused" : "playing");
	}
}
static void closeMediaKeyDevs()
{
	for (auto& d : gMediaKeyDevs)
		if (d.fd >= 0) close(d.fd);
	gMediaKeyDevs.clear();
}
static void scanMediaKeyDevs()
{
	DIR* dir = opendir("/dev/input");
	if (!dir) return;
	std::unordered_set<std::string> seen;
	dirent* e;
	while ((e = readdir(dir)))
	{
		if (strncmp(e->d_name, "event", 5) != 0) continue;
		char* end = nullptr;
		long num = strtol(e->d_name + 5, &end, 10);
		if (!end || *end || num < 0) continue;
		std::string path = std::string("/dev/input/") + e->d_name;
		struct stat st{};
		if (stat(path.c_str(), &st) != 0) continue;
		seen.insert(path);
		auto it = std::find_if(gMediaKeyDevs.begin(), gMediaKeyDevs.end(),
		                       [&](const MediaKeyDev& d) { return d.path == path; });
		if (it == gMediaKeyDevs.end())
		{
			int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
			if (fd >= 0)
			{
				gMediaKeyDevs.push_back(MediaKeyDev{path, fd, st.st_rdev});
				btLog("input: media keys watching %s", path.c_str());
			}
		}
		else if (it->rdev != st.st_rdev)
		{
			if (it->fd >= 0) close(it->fd);
			it->rdev = st.st_rdev;
			it->fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		}
	}
	closedir(dir);
	for (auto it = gMediaKeyDevs.begin(); it != gMediaKeyDevs.end();)
	{
		if (!seen.count(it->path) || it->fd < 0)
		{
			if (it->fd >= 0) close(it->fd);
			it = gMediaKeyDevs.erase(it);
		}
		else ++it;
	}
}
static void pollMediaKeys()
{
	long long now = btNowMs();
	if (gMediaKeyScanMs == 0 || now - gMediaKeyScanMs >= 1000)
	{
		gMediaKeyScanMs = now;
		scanMediaKeyDevs();
	}
	for (size_t i = 0; i < gMediaKeyDevs.size();)
	{
		MediaKeyDev& d = gMediaKeyDevs[i];
		bool dead = false;
		for (;;)
		{
			struct input_event ev{};
			ssize_t n = read(d.fd, &ev, sizeof ev);
			if (n == (ssize_t)sizeof ev)
			{
				if (ev.type == EV_KEY && ev.value == 1) handleMediaKeyEvent((int)ev.code);
				continue;
			}
			if (n < 0 && errno == EINTR) continue;
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
			if (n <= 0) dead = true;
			break;
		}
		if (dead)
		{
			close(d.fd);
			gMediaKeyDevs.erase(gMediaKeyDevs.begin() + (long)i);
		}
		else i++;
	}
}

// ---------- SDL callbacks ----------
static void onMpvWakeup(void*)
{
	if (gMpvPending.exchange(true)) return;
	SDL_Event e{};
	e.type = EV_MPV;
	SDL_PushEvent(&e);
}
static void onMpvRender(void*)
{
	if (gRenderPending.exchange(true)) return;
	SDL_Event e{};
	e.type = EV_RENDER;
	SDL_PushEvent(&e);
}
static void* glProc(void*, const char* name)
{
	return SDL_GL_GetProcAddress(name);
}
static void onTouchPointer(BtPointer p)
{
	auto* m = new TouchMsg{p.kind == BtPointer::Down ? 0 : (p.kind == BtPointer::Up ? 2 : 1), p.x, p.y, btNowMs()};
	SDL_Event e{};
	e.type = EV_TOUCH;
	e.user.data1 = m;
	SDL_PushEvent(&e);
}
static void pollBananaOsd(long long now)
{
	struct stat st;
	if (stat("/run/banana/osd", &st) != 0) return;
	long long stamp = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
	if (!gOsdInited)
	{
		gOsdInited = true;
		gOsdStamp = stamp;
		return; // an OSD line from before this app started is not news
	}
	if (stamp == gOsdStamp) return;
	gOsdStamp = stamp;
	std::ifstream f("/run/banana/osd");
	std::string what;
	int pct = -1;
	if (!(f >> what >> pct) || pct < 0) return;
	if (what == "volume" && pct <= 100)
	{
		gSysVol = pct;
		gSysVolUntil = now + 1800;
		gBottomDirty = true;
		btLog("level: device volume %d%%", pct);
	}
}

static int autoButtonByName(const std::string& n)
{
	if (n == "up") return LB_UP;
	if (n == "down") return LB_DOWN;
	if (n == "left") return LB_LEFT;
	if (n == "right") return LB_RIGHT;
	if (n == "a") return LB_A;
	if (n == "b") return LB_B;
	if (n == "x") return LB_X;
	if (n == "y") return LB_Y;
	if (n == "l") return LB_L;
	if (n == "r") return LB_R;
	if (n == "start") return LB_START;
	if (n == "select") return LB_SELECT;
	if (n == "l2") return LB_L2;
	if (n == "r2") return LB_R2;
	if (n == "l3") return LB_L3;
	return LB_NONE;
}
static void autoUiRun(const std::string& a)
{
	if (a.compare(0, 4, "tap:") == 0)
	{
		int x = 0, y = 0;
		if (sscanf(a.c_str() + 4, "%d:%d", &x, &y) == 2)
		{
			gTouchEventMs = btNowMs();
			handleTouchDown(x, y);
			handleTouchUp(x, y);
			gTouchEventMs = 0;
		}
	}
	else if (a.compare(0, 6, "swipe:") == 0)
	{
		int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
		if (sscanf(a.c_str() + 6, "%d:%d:%d:%d", &x1, &y1, &x2, &y2) == 4)
		{
			gTouchEventMs = btNowMs(); // one timestamp: swipe actions never fling
			handleTouchDown(x1, y1);
			for (int i = 1; i <= 8; i++) handleTouchMove(x1 + (x2 - x1) * i / 8, y1 + (y2 - y1) * i / 8);
			handleTouchUp(x2, y2);
			gTouchEventMs = 0;
		}
	}
	else if (a.compare(0, 10, "touchdown:") == 0)
	{
		int x = 0, y = 0;
		if (sscanf(a.c_str() + 10, "%d:%d", &x, &y) == 2)
		{
			gTouchEventMs = btNowMs();
			handleTouchDown(x, y);
			gTouchEventMs = 0;
		}
	}
	else if (a.compare(0, 10, "touchmove:") == 0)
	{
		int x = 0, y = 0;
		if (sscanf(a.c_str() + 10, "%d:%d", &x, &y) == 2)
		{
			gTouchEventMs = btNowMs();
			handleTouchMove(x, y);
			gTouchEventMs = 0;
		}
	}
	else if (a.compare(0, 8, "touchup:") == 0)
	{
		int x = 0, y = 0;
		if (sscanf(a.c_str() + 8, "%d:%d", &x, &y) == 2)
		{
			gTouchEventMs = btNowMs();
			handleTouchUp(x, y);
			gTouchEventMs = 0;
		}
	}
	else if (a.compare(0, 7, "button:") == 0)
	{
		int b = autoButtonByName(a.substr(7));
		if (b != LB_NONE) pressButton(b);
	}
	else if (a.compare(0, 11, "buttondown:") == 0)
	{
		int b = autoButtonByName(a.substr(11));
		if (b != LB_NONE) onButtonDown(b);
	}
	else if (a.compare(0, 9, "buttonup:") == 0)
	{
		int b = autoButtonByName(a.substr(9));
		if (b != LB_NONE) onButtonUp(b);
	}
	else if (a.compare(0, 4, "pin:") == 0)
	{
		for (size_t i = 4; i < a.size(); i++)
			if (a[i] >= '0' && a[i] <= '9') pinDigitKey(a[i] - '0');
	}
	else if (a == "pinclear") pinClearKey();
	else if (a == "pinback") pinBackspaceKey();
	else if (a == "pincancel") pinClose();
	else if (a == "authrefresh")
	{
		btLog("autotest: authrefresh");
		gAuth.accessToken();
	}
}

static void onSigTerm(int) { gSigTerm = 1; }
static void onSigCont(int) { gSigCont = 1; }

// Redraw both screens after a lid-open or a real wake: KMSDRM can drop a presented frame across a
// sleep, and a panel backlight may be left dark. Called from the main loop only.
static void refreshScreensAfterLid(bool relight)
{
	gBottomDirty = true;
	gTopOverlayDirty = true;
	gTopChromeKey.clear();
	if (gState == ST_PLAYING) gVideoNeedsRedraw = true;
	if (gShortsMode)
	{
		gShortsTopUiDirty = true;
		gShortsBottomOverlayDirty = true;
	}
	if (relight) lidBacklightsOn();
}

// ---------- main ----------
int main(int argc, char** argv)
{
	(void)argc;
	(void)argv;
	umask(077); // state/log/cache files are private where the filesystem honours modes
	// app root from /proc/self/exe -> .../BananaTube/bin/bananatube
	char exe[4096];
	ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (n > 0)
	{
		exe[n] = 0;
		std::string p = exe;
		size_t s = p.rfind('/');
		if (s != std::string::npos) p = p.substr(0, s);
		s = p.rfind('/');
		if (s != std::string::npos) gAppRoot = p.substr(0, s);
	}
	btLog("bananatube %s starting (appRoot=%s)", BT_VERSION, gAppRoot.c_str());
	{
		const char* xc = getenv("XDG_CONFIG_HOME");
		std::string cfg;
		if (xc && *xc) cfg = xc;
		else
		{
			const char* hm = getenv("HOME");
			cfg = std::string(hm && *hm ? hm : "/data/home") + "/.config";
		}
		gStateDir = cfg + "/bananatube";
	}
	{
		const char* rot = getenv("BT_SHORTS_ROT");
		if (rot && (strcmp(rot, "270") == 0 || strcmp(rot, "ccw") == 0)) gShortsRot = 270;
		else gShortsRot = 90;
	}
	gLidGuard.configure(gStateDir);
	gLidGuard.recover();
	sbLoadSettings();
	kidsValidateCatalog();
	btLog("sb: prefs skip=%d categories=0x%02x", gSbPrefEnabled ? 1 : 0, gSbPrefMask);
	pollBananaOsd(0); // remember the existing /run/banana/osd stamp so old levels are ignored
	gYt.setAuth(&gAuth);
	gAuth.init(gStateDir);
	gWatch.init(&gAuth);
	gShortsFeed.setAuth(&gAuth);
	gUpdater.init(gStateDir, BT_VERSION);
	gUpdater.check(); // background check; silent on failure, result shown in Settings > Updates
	gDl.init(gAppRoot, gStateDir);
	syncDownloadList();
	gDlSeenVersion = gDl.version();
	gProfile.setAuth(&gAuth);
	gProfile.setAccountSyncPaused(gKidsMode);
	gProfile.init(gAppRoot, gStateDir);
	syncLocalHomeTopics();
	syncBlockedChannels();
	filterVisibleListsForBlocked();
	gKidsFeed.init(gAppRoot, gStateDir);
	gKidsFeedSeenVer = gKidsFeed.version();
	gProfileSeenVersion = gProfile.version();
	gProfileRecSeenVersion = gProfile.recVersion();
	gProfileUiSeenVersion = gProfile.uiVersion();
	gProfileSubSeenVersion = gProfile.accountSubscriptionVersion();
	gAuthSeenVersion = gAuth.version();
	gAuthWasSignedIn = gAuth.signedIn();
	gShortsComments.start();
	btLog("auth: %s (opt-in Google TV code flow)", gAuthWasSignedIn ? "saved account loaded" : "signed out");

	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = onSigTerm;
	sigaction(SIGTERM, &sa, nullptr);
	sigaction(SIGINT, &sa, nullptr);
	sigaction(SIGHUP, &sa, nullptr);
	sa.sa_handler = onSigCont;
	sigaction(SIGCONT, &sa, nullptr);
	signal(SIGPIPE, SIG_IGN);

	SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1"); // linear texture filtering (smooth thumbs and edges)
	SDL_SetHint(SDL_HINT_RENDER_VSYNC, "1");
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) < 0 || TTF_Init() < 0)
	{
		btLog("fatal: SDL/TTF init failed: %s / %s", SDL_GetError(), TTF_GetError());
		return 1;
	}
	EV_MPV = SDL_RegisterEvents(3);
	EV_RENDER = EV_MPV + 1;
	EV_TOUCH = EV_MPV + 2;

	int displays = SDL_GetNumVideoDisplays();
	btLog("display: driver=%s displays=%d", SDL_GetCurrentVideoDriver(), displays);
	int topDisplay = 0;
	std::string topConnector = getenv("BP_TOP_CONNECTOR") ? getenv("BP_TOP_CONNECTOR")
	                       : (getenv("BANANA_TOP") ? getenv("BANANA_TOP") : "DSI-2");
	for (int i = 0; i < displays; i++)
	{
		const char* nm = SDL_GetDisplayName(i);
		btLog("display %d: %s", i, nm ? nm : "?");
		if (nm && strstr(nm, topConnector.c_str())) topDisplay = i;
	}
	int bottomDisplay = displays > 1 && topDisplay == 0 ? 1 : 0;
	if (getenv("BT_TOP_DISPLAY")) topDisplay = atoi(getenv("BT_TOP_DISPLAY"));
	if (getenv("BT_BOTTOM_DISPLAY")) bottomDisplay = atoi(getenv("BT_BOTTOM_DISPLAY"));
	if (topDisplay >= displays) topDisplay = 0;
	if (bottomDisplay >= displays) bottomDisplay = displays > 1 ? (topDisplay == 0 ? 1 : 0) : 0;

	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

	gTop = SDL_CreateWindow("bananatube", SDL_WINDOWPOS_UNDEFINED_DISPLAY(topDisplay),
	                        SDL_WINDOWPOS_UNDEFINED_DISPLAY(topDisplay), 640, 480,
	                        SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN_DESKTOP);
	if (!gTop)
	{
		btLog("fatal: top window: %s", SDL_GetError());
		return 1;
	}
	if (displays >= 2)
	{
		int bd = bottomDisplay;
		gBottom = SDL_CreateWindow("bananatube controls", SDL_WINDOWPOS_UNDEFINED_DISPLAY(bd),
		                           SDL_WINDOWPOS_UNDEFINED_DISPLAY(bd), 640, 480, SDL_WINDOW_FULLSCREEN_DESKTOP);
	}
	if (!gBottom)
	{
		btLog("fatal: bottom window unavailable (need two displays): %s", SDL_GetError());
		return 1;
	}
	btLog("windows: top display=%d (%dx%d), bottom display=%d", SDL_GetWindowDisplayIndex(gTop), 0, 0, SDL_GetWindowDisplayIndex(gBottom));
	gGl = SDL_GL_CreateContext(gTop);
	if (!gGl)
	{
		btLog("fatal: GL context: %s", SDL_GetError());
		return 1;
	}
	SDL_GL_MakeCurrent(gTop, gGl);
	SDL_GL_SetSwapInterval(1);
	gTopGlOk = topGlInit();
	btLog("topgl: %s", gTopGlOk ? "ready" : "unavailable (top art disabled)");

	gRen = SDL_CreateRenderer(gBottom, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
	if (!gRen) gRen = SDL_CreateRenderer(gBottom, -1, SDL_RENDERER_ACCELERATED);
	if (!gRen) gRen = SDL_CreateRenderer(gBottom, -1, SDL_RENDERER_SOFTWARE);
	if (!gRen)
	{
		btLog("fatal: bottom renderer: %s", SDL_GetError());
		return 1;
	}
	int vsyncSet = SDL_RenderSetVSync(gRen, 1);
	SDL_RendererInfo ri{};
	SDL_GetRendererInfo(gRen, &ri);
	int ow = 0, oh = 0;
	SDL_GetRendererOutputSize(gRen, &ow, &oh);
	gUiScale = std::max(0.5f, std::min(ow / (float)UI_W, oh / (float)UI_H));
	SDL_RenderSetLogicalSize(gRen, UI_W, UI_H);
	btLog("renderer: %s output=%dx%d scale=%.2f vsync=%d flags=0x%x", ri.name ? ri.name : "?", ow, oh, gUiScale, vsyncSet,
	      (unsigned)ri.flags);

	std::string fontsDir = gAppRoot + "/share/bananatube/fonts";
	std::string inter = fontsDir + "/Inter-Regular.ttf";
	std::string interBold = fontsDir + "/Inter-Bold.ttf";
	auto openFont = [&](const std::string& path, int base) -> TTF_Font* {
		int px = std::max(8, (int)lround(base * gUiScale));
		TTF_Font* f = TTF_OpenFont(path.c_str(), px);
		if (!f) btLog("font: %s (%d px): %s", path.c_str(), px, TTF_GetError());
		return f;
	};
	auto openFontPx = [&](const std::string& path, int px) -> TTF_Font* {
		TTF_Font* f = TTF_OpenFont(path.c_str(), px);
		if (!f) btLog("font: %s (%d px): %s", path.c_str(), px, TTF_GetError());
		return f;
	};
	gFTitle = openFont(interBold, 24);
	gFBig = openFont(interBold, 18);
	gFMed = openFont(inter, 16);
	gFSmall = openFont(inter, 13);
	gFPlayerTitle = openFontPx(interBold, 38);
	gFPlayerValue = openFontPx(interBold, 30);
	gFPlayerBody = openFontPx(inter, 26);
	gFPlayerBodyBold = openFontPx(interBold, 26);
	gFPlayerLabel = openFontPx(inter, 22);
	gFPlayerLabelBold = openFontPx(interBold, 22);
	gFPlayerLarge = openFontPx(inter, 30);
	gFBadge = openFontPx(inter, 18);
	gFComment = openFontPx(inter, 28);
	gFDetailsTitle = openFontPx(interBold, 36);
	gFDetailsChannel = openFontPx(interBold, 28);
	gFDetailsMeta = openFontPx(inter, 23);
	gFDetailsModalTitle = openFontPx(interBold, 34);
	gFDetailsSize = openFontPx(inter, 24);
	gFSettingsCode = openFontPx(interBold, 60);
	gFSearchField = openFontPx(inter, SEARCH_FIELD_FONT_PX);
	gFSearchKey = openFontPx(inter, SEARCH_KEY_FONT_PX);
	gFSearchKeyMain = openFontPx(interBold, SEARCH_KEY_MAIN_FONT_PX);
	gFSearchRowTitle = openFontPx(inter, SEARCH_ROW_TITLE_FONT_PX);
	gFSearchRowMeta = openFontPx(inter, SEARCH_ROW_META_FONT_PX);
	gFSearchBadge = openFontPx(interBold, SEARCH_BADGE_FONT_PX);
	gFSearchStatusTitle = openFontPx(interBold, SEARCH_STATUS_TITLE_FONT_PX);
	gFSearchStatusBody = openFontPx(inter, SEARCH_STATUS_BODY_FONT_PX);
	gFShortsTitle = openFont(interBold, 25);
	gFShortsHeader = openFont(interBold, 20);
	gFShortsButton = openFont(inter, 18);
	gFShortsBody = openFont(inter, 17);
	gFShortsLabel = openFont(inter, 16);
	gFShortsSmall = openFont(inter, 15);
	gFShortsKey = openFont(inter, 14);
	gFShortsErrorTitle = openFont(interBold, 21);
	if (!gFTitle || !gFBig || !gFMed || !gFSmall || !gFPlayerTitle || !gFPlayerValue || !gFPlayerBody ||
	    !gFPlayerBodyBold || !gFPlayerLabel || !gFPlayerLabelBold || !gFPlayerLarge || !gFBadge || !gFComment ||
	    !gFDetailsTitle || !gFDetailsChannel || !gFDetailsMeta || !gFDetailsModalTitle || !gFDetailsSize ||
	    !gFSettingsCode || !gFShortsTitle || !gFShortsHeader || !gFShortsButton || !gFShortsBody || !gFShortsLabel ||
	    !gFShortsSmall || !gFShortsKey || !gFShortsErrorTitle || !gFSearchField || !gFSearchKey || !gFSearchKeyMain ||
	    !gFSearchRowTitle || !gFSearchRowMeta || !gFSearchBadge || !gFSearchStatusTitle || !gFSearchStatusBody)
	{
		btLog("fatal: fonts missing under %s", fontsDir.c_str());
		return 1;
	}
	iconsInit(gRen, gUiScale);
	loadHistory();
	loadLibrary();
	gThumbsOk = gThumbs.init(gStateDir);
	btLog("thumbs: %s, history=%zu", gThumbsOk ? "ready" : "unavailable", gHistory.size());

	// controllers
	int nj = SDL_NumJoysticks();
	for (int i = 0; i < nj; i++)
	{
		if (SDL_IsGameController(i))
		{
			SDL_GameController* c = SDL_GameControllerOpen(i);
			if (c) btLog("input: controller: %s", SDL_GameControllerName(c));
		}
	}
	btLog("input: joysticks=%d", nj);

	// bottom touch
	BottomTouch touch;
	std::string touchFrag = getenv("BT_TOUCH") ? getenv("BT_TOUCH") : "fe5e0000.i2c";
	bool touchOk = touch.start(touchFrag, onTouchPointer);
	btLog("touch: %s (%s)", touchOk ? "started" : "NOT FOUND", touchFrag.c_str());

	// mpv
	bool mpvOk = gPlayer.init(&gHttp, onMpvWakeup, nullptr, getenv("BT_MPV_LOG") ? getenv("BT_MPV_LOG") : "warn");
	if (mpvOk) mpvOk = gPlayer.initRender(glProc, nullptr, onMpvRender, nullptr);
	if (!mpvOk)
	{
		btLog("fatal: mpv init failed");
		return 1;
	}
	clearTopScreen();
	btLog("bananatube: ready (url prefix prefilled)");

	// scripted on-device tests (development only): autotest.conf is inert unless BT_AUTOTEST is set in the
	// environment, so a normal/public launch never acts on a test file left in the state folder.
	bool autoUrlSet = false;
	if (getenv("BT_AUTOTEST"))
	{
		std::ifstream af(gStateDir + "/autotest.conf");
		std::string line;
		while (std::getline(af, line))
		{
			btTrim(line);
			if (line.empty() || line[0] == '#') continue;
			size_t eq = line.find('=');
			if (eq == std::string::npos) continue;
			gAutoHasCfg = true;
			std::string k = line.substr(0, eq), v = line.substr(eq + 1);
			btTrim(k);
			btTrim(v);
			if (k == "url") { gUrlText = v; autoUrlSet = true; }
			else if (k == "quality") gQuality = qualityClamp(atoi(v.c_str()));
			else if (k == "autoplay") gAutoPlayPending = (v == "1" || v == "yes" || v == "on" || v == "true");
			else if (k == "bench") gBench = (v == "1" || v == "yes" || v == "on" || v == "true");
			else if (k == "seek") gAutoSeek = atof(v.c_str());
			else if (k == "client") gAutoClient = (v == "tv" || v == "1") ? 1 : 0;
			else if (k == "startpage") gAutoStartPage = v;
			else if (k == "query") gAutoQuery = v;
			else if (k == "video") gAutoVideo = v;
			else if (k == "channel") gAutoChannel = v;
			else if (k == "topic") gAutoTopic = atoi(v.c_str());
			else if (k == "shelf") gAutoShelf = atoi(v.c_str());
			else if (k == "layer") gAutoLayer = ((atoi(v.c_str()) % 3) + 3) % 3;
			else if (k == "tab") gAutoTab = v;
			else if (k == "playlist") gAutoPlaylist = v;
			else if (k == "playlist_title") gAutoPlaylistTitle = v;
			else if (k == "signin") gAutoSignIn = (v == "1" || v == "yes" || v == "on" || v == "true");
			else if (k == "more") gAutoMore = (v == "1" || v == "yes" || v == "on" || v == "true");
			else if (k == "update") gAutoUpdate = v;
			else if (k == "actions")
			{
				gAutoActions.clear();
				size_t p = 0;
				while (p < v.size())
				{
					size_t c = v.find(',', p);
					if (c == std::string::npos) c = v.size();
					std::string it = v.substr(p, c - p);
					btTrim(it);
					size_t col = it.find(':');
					if (col != std::string::npos)
					{
						long long ms = atoll(it.substr(0, col).c_str());
						std::string nm = it.substr(col + 1);
						btTrim(nm);
						if (!nm.empty()) gAutoActions.push_back({ms, nm});
					}
					p = c + 1;
				}
				gAutoActionDone.assign(gAutoActions.size(), false);
			}
			else if (k == "uiactions")
			{
				gAutoUiActions.clear();
				size_t p = 0;
				while (p < v.size())
				{
					size_t c = v.find(',', p);
					if (c == std::string::npos) c = v.size();
					std::string it = v.substr(p, c - p);
					btTrim(it);
					size_t col = it.find(':');
					if (col != std::string::npos)
					{
						long long ms = atoll(it.substr(0, col).c_str());
						std::string nm = it.substr(col + 1);
						btTrim(nm);
						if (!nm.empty()) gAutoUiActions.push_back({ms, nm});
					}
					p = c + 1;
				}
				gAutoUiActionDone.assign(gAutoUiActions.size(), false);
			}
		}
		if (gAutoHasCfg)
			btLog("autotest: url_len=%zu quality=%d bench=%d seek=%.1f actions=%zu uiactions=%zu client=%s start=%s query='%s' video=%s channel=%s topic=%d",
			      gUrlText.size(), gQuality, gBench ? 1 : 0, gAutoSeek, gAutoActions.size(), gAutoUiActions.size(),
			      gAutoClient ? "tv" : "visionos", gAutoStartPage.c_str(), gAutoQuery.c_str(), gAutoVideo.c_str(),
			      gAutoChannel.c_str(), gAutoTopic);
	}

	// Initial page: normal launch opens the Home feed; scripted tests can choose their starting page.
	if (gAutoStartPage == "details" && btValidVideoId(gAutoVideo))
	{
		YtItem it;
		it.videoId = gAutoVideo;
		it.title = gAutoVideo;
		openDetails(it, ST_HOME);
		if (gAutoPlayPending)
		{
			gUrlText = "https://www.youtube.com/watch?v=" + gAutoVideo;
			gPlaybackReturn = ST_DETAILS;
		}
	}
	else if (gAutoStartPage == "channel" && gAutoChannel.size() >= 10)
		openChannel(gAutoChannel, ST_HOME);
	else if (gAutoStartPage == "search" || gAutoStartPage == "input")
	{
		gSearchReturnState = ST_HOME;
		gSearchInput = gAutoQuery;
		if (gAutoStartPage == "input")
		{
			openSearchInput();
			gSearchInput = gAutoQuery;
		}
		else submitSearch();
	}
	else if (gAutoStartPage == "home")
	{
		if (!gAuth.signedIn()) gHomeTopic = std::max(0, std::min(std::max(0, homeTabCount() - 1), gAutoTopic));
		goHome();
	}
	else if (gAutoStartPage == "settings")
	{
		sbOpenSettings();
		if (gAutoTab == "features") settingsTabSet(1);
		else if (gAutoTab == "account") settingsTabSet(2);
		else if (gAutoTab == "updates") settingsTabSet(3);
		else if (gAutoTab == "kids") settingsTabSet(4);
		if (gAutoTab == "feature2" && gSettingsTab == 1) gSettingsFeatSel = 2;
	}
	else if (gAutoStartPage == "subs" || gAutoStartPage == "subscriptions")
	{
		openSubscriptions();
	}
	else if (gAutoStartPage == "you")
	{
		openYou();
	}
	else if (gAutoStartPage == "history")
	{
		openHistory();
	}
	else if (gAutoStartPage == "library")
	{
		if (gAuth.signedIn() && gAutoTab == "subs") openSubscriptions();
		else if (gAuth.signedIn() && gAutoTab == "history") openHistory();
		else if (gAuth.signedIn()) openLibrary();
		else
		{
			gLibTab = 0;
			openLibrary();
			if (gAutoTab == "saved") selectLibraryTab(1);
		}
	}
	else if (gAutoStartPage == "playlist" && !gAutoPlaylist.empty())
	{
		openPlaylist(gAutoPlaylist, gAutoPlaylistTitle);
	}
	else if (gAutoStartPage == "shorts")
	{
		enterShortsMode(btValidVideoId(gAutoVideo) ? gAutoVideo : std::string());
	}
	else if (gAutoStartPage == "url" || (autoUrlSet && gAutoStartPage.empty()))
	{
		gState = ST_IDLE;
		gPlaybackReturn = ST_IDLE;
	}
	else
	{
		goHome();
	}

	if (gAutoSignIn)
	{
		if (gState != ST_SB_SETTINGS) sbOpenSettings();
		settingsTabSet(2);
		gAuth.startSignIn();
	}
	if (gAutoLayer) gKbdLayer = gAutoLayer;
	if (gKidsMode && gState == ST_HOME && !gHomeLoaded && !gHomeLoading) selectHomeTopic(gHomeTopic, true);

	int rc = 0;
	gAppStartMs = btNowMs();
	while (!gQuit && !gSigTerm)
	{
		if (!gAutoUpdate.empty())
		{
			UpdateService::State us = gUpdater.state();
			if (!gAutoUpdateStarted && us == UpdateService::State::Available)
			{
				gAutoUpdateStarted = true;
				btLog("autotest: update download start (%s)", gAutoUpdate.c_str());
				gUpdater.download();
			}
			if (gAutoUpdate == "install" && us == UpdateService::State::Ready)
			{
				btLog("autotest: update restart requested");
				gAutoUpdate.clear();
				gAutoUpdateStarted = false;
				gExitCode = UpdateService::kRestartCode;
				gQuit = true;
			}
		}
		if (gAutoPlayPending && !gShortsMode)
		{
			gAutoPlayPending = false;
			triggerPlay();
		}
		if (gSigCont)
		{
			gSigCont = 0;
			if (gState == ST_PLAYING && !gPlayer.paused())
			{
				gPlayer.setPaused(true);
				gNotice = "Paused after wake";
				gBottomDirty = true;
				btLog("app: paused after SIGCONT");
			}
			bool lidClosed = lidClosedNow();
			refreshScreensAfterLid(!lidClosed);
			gLidWasClosed = lidClosed;
			btLog("app: refreshed after wake (lid %s)", lidClosed ? "closed" : "open");
		}
		gExtractor.poll();
		processExtractor();
		gPlayer.pump();
		pollMediaKeys();
		{
			bool routeActive = gState == ST_PLAYING ||
			                   (gState == ST_SB_SETTINGS && gSbReturnState == ST_PLAYING);
			bool routeWasPaused = gPlayer.paused();
			bool routeLost = gPlayer.pollAudioRoute(routeActive);
			if (routeLost && routeActive)
			{
				bool wasPlaying = !routeWasPaused && gMediaLoaded && !gPlayer.eofReached();
				gPlayer.setPaused(true);
				gVideoNeedsRedraw = true;
				gBottomDirty = true;
				if (gShortsMode)
				{
					gShortNotice = kRoutePauseNoticeText;
					gShortNoticeUntil = btNowMs() + 4000;
					gShortsTopUiDirty = true;
					gShortsBottomOverlayDirty = true;
				}
				if (wasPlaying)
				{
					if (!gShortsMode) gHeadphonePauseMsg = true;
					btLog("app: headphones disconnected - paused playback at pos=%.2f (route_lost=%d)",
					      gPlayer.position(), routeLost ? 1 : 0);
				}
				else
				{
					btLog("app: headphones disconnected - playback already paused/loading at pos=%.2f (route_lost=%d)",
					      gPlayer.position(), routeLost ? 1 : 0);
				}
			}
		}
		if (gHeadphonePauseMsg && !gPlayer.paused())
		{
			gHeadphonePauseMsg = false;
			gBottomDirty = true;
		}
		processPlayerEvents();
		if (gState == ST_PLAYING && gMediaLoaded && !gKidsMode && !gOfflinePlayback)
			gWatch.progress(gPlayer.position(), !gPlayer.paused() && !gPlayer.buffering());
		gProfile.poll(gState == ST_IMPORT, gState == ST_HOME && !gKidsMode && gProfile.hasData());
		kidsPollFeed();
		if (!gShortsMode) refreshBrowsePoll();
		shortsPollServices();
		commentsPollNormal();
		enforceKidsModeState();

		long long now = btNowMs();
		{
			static AppState focusState = ST_HOME;
			if (gState != focusState)
			{
				focusState = gState;
				setBrowseFocusVisible(false);
				if (gHeldDir != LB_NONE && gHeldState != gState) gHeldDir = LB_NONE;
			}
		}
		{
			bool idleEligible = playui::idleEligible(gState == ST_PLAYING && !gShortsMode, gPlayPage == PP_CONTROLS,
			                                        gMediaLoaded, gPlayer.paused(), gPlayer.buffering(),
			                                        gPlayer.eofReached(), gPlayerSheetOpen);
			if (gPlayerIdle && !idleEligible)
			{
				gPlayerIdle = false;
				gPlayerIdleRedrawMs = 0;
				gBottomDirty = true;
			}
			if (!gPlayerIdle && playui::idleDue(idleEligible, gPlayerLastInputMs, now, 8000))
			{
				gPlayerIdle = true;
				gPlayerIdleRedrawMs = 0;
				gBottomDirty = true;
				btLog("player: idle screen");
			}
		}
		if (now - gLidTickMs >= 250)
		{
			gLidTickMs = now;
			bool lidClosed = lidClosedNow();
			bool lidPlaying = (gState == ST_PLAYING || (gState == ST_SB_SETTINGS && gSbReturnState == ST_PLAYING)) &&
			                  gMediaLoaded && !gPlayer.paused() && !gPlayer.eofReached();
			gLidGuard.tick(now, lidPlaying, lidClosed);
			if (gLidWasClosed && !lidClosed)
			{
				btLog("lid: opened; relighting panels and refreshing screens");
				refreshScreensAfterLid(true);
			}
			gLidWasClosed = lidClosed;
		}
		if (!gAutoUiActions.empty())
		{
			long long rel = now - gAppStartMs;
			for (size_t i = 0; i < gAutoUiActions.size(); i++)
			{
				if (gAutoUiActionDone[i] || rel < gAutoUiActions[i].first) continue;
				gAutoUiActionDone[i] = true;
				autoUiRun(gAutoUiActions[i].second);
				btLog("autotest: ui action %zu done (state=%d kids=%d pin=%d)", i, (int)gState, gKidsMode ? 1 : 0,
				      gPinPurpose);
			}
		}
		if (gPinPurpose != PIN_NONE && gPinLockUntil > 0)
		{
			if (now >= gPinLockUntil)
			{
				gPinLockUntil = 0;
				gPinFails = 0;
				gPinError.clear();
				gBottomDirty = true;
				btLog("kids: pin lock expired");
			}
			else if (now >= gPinCountdownTickMs)
			{
				gPinCountdownTickMs = now + 250;
				gBottomDirty = true;
			}
		}
		pollBananaOsd(now);
		if (gState == ST_SB_SETTINGS && gSettingsTab == 3 && gUpdater.state() == UpdateService::State::Downloading)
		{
			static long long lastUpdDraw = 0;
			if (now - lastUpdDraw >= 250)
			{
				lastUpdDraw = now;
				gBottomDirty = true;
			}
		}
		if (gState == ST_DOWNLOADS)
		{
			bool dlActive = false;
			for (const auto& e : gDlItems)
				if (e.state == DownloadState::Queued || e.state == DownloadState::Resolving ||
				    e.state == DownloadState::Downloading) { dlActive = true; break; }
			if (dlActive)
			{
				static long long lastDlDraw = 0;
				if (now - lastDlDraw >= 250)
				{
					lastDlDraw = now;
					gBottomDirty = true;
				}
			}
		}
		if (gSysVolUntil && now >= gSysVolUntil)
		{
			gSysVolUntil = 0;
			gSysVol = -1;
			gBottomDirty = true;
		}
		if (gVideoVolUntil && now >= gVideoVolUntil)
		{
			gVideoVolUntil = 0;
			gBottomDirty = true;
		}
		if (gUndoState.active && now >= gUndoState.untilMs)
		{
			playui::clearUndo(gUndoState);
			if (gState == ST_PLAYING) gBottomDirty = true;
		}
		if (!gDetailsMsg.empty() && now >= gDetailsMsgUntil)
		{
			gDetailsMsg.clear();
			gDetailsMsgUntil = 0;
			if (gState == ST_DETAILS) gBottomDirty = true;
		}
		if (!gSettingsMsg.empty() && now >= gSettingsMsgUntil)
		{
			gSettingsMsg.clear();
			gSettingsMsgUntil = 0;
			if (gState == ST_SB_SETTINGS) gBottomDirty = true;
		}
		if (gImportNoticeUntil && now >= gImportNoticeUntil)
		{
			gImportNoticeUntil = 0;
			gImportNotice.clear();
			if (gState == ST_IMPORT) gBottomDirty = true;
		}
		if (gImportClearConfirmUntil && now >= gImportClearConfirmUntil)
		{
			gImportClearConfirmUntil = 0;
			gImportNotice.clear();
			if (gState == ST_IMPORT) gBottomDirty = true;
		}
		if (gHistClearNoticeUntil && now >= gHistClearNoticeUntil)
		{
			gHistClearNoticeUntil = 0;
			gHistClearNotice.clear();
			if (gState == ST_HISTORY) gBottomDirty = true;
		}
		if (!gActionToast.empty() && now >= gActionToastUntil)
		{
			gActionToast.clear();
			gActionToastUntil = 0;
			gBottomDirty = true;
		}
		// HTTP 403/410 from googlevideo (expired/denied stream URL, or a rejected Range request): re-extract once
		// immediately and resume at the current position, before mpv's silent read retries turn into a stall.
		if (gState == ST_PLAYING && gMediaLoaded && !gOfflinePlayback && gHttp.authErrorSeq() != gLoadAuthSeq && !gPlayer.paused())
		{
			gLoadAuthSeq = gHttp.authErrorSeq();
			btLog("app: stream HTTP 403/410 at %.1f s", gPlayer.position());
			if (!gRetryUsed)
			{
				refreshStream("Stream denied (HTTP 403) - refreshing link");
			}
			else
			{
				if (gShortsMode) shortsSetPlaybackError("stream URL expired or denied (HTTP 403)");
				else failPlayback("Stream URL expired or denied (HTTP 403). Press Y to retry.");
			}
		}
		// Stall watchdog: mpv silently retries failed reads; if the stream is returning errors (expired/denied URL,
		// persistent 403, dropped Wi-Fi) re-extract once and resume at the current position instead of hanging.
		if (gState == ST_PLAYING && gMediaLoaded && !gOfflinePlayback)
		{
			double pp = gPlayer.position();
			if (gPlayer.paused())
			{
				gLastProgressMs = now;
				gLastProgressPos = pp;
			}
			else if (pp > gLastProgressPos + 0.25 || pp < gLastProgressPos - 0.5)
			{
				gLastProgressPos = pp;
				gLastProgressMs = now;
			}
			else
			{
				long long stall = now - gLastProgressMs;
				uint64_t es = gHttp.errorSeq();
				if (stall > 5000 && es != gLoadErrSeq)
				{
					gLoadErrSeq = es;
					gLastProgressMs = now;
					if (!gRetryUsed)
					{
						btLog("app: stream errors and no progress for %lld ms at %.1f s - refreshing link", stall, pp);
						refreshStream("Stream error - refreshing link");
					}
					else
					{
						if (gShortsMode) shortsSetPlaybackError("playback stalled: stream requests failed");
						else failPlayback("Playback stalled: stream requests failed. Press Y to retry.");
						btLog("app: playback stalled after retry at %.1f s", pp);
					}
				}
				else if (stall > 25000)
				{
					gLastProgressMs = now;
					if (!gRetryUsed)
					{
						btLog("app: no progress for %lld ms at %.1f s - refreshing link", stall, pp);
						refreshStream("Playback stalled - refreshing link");
					}
					else
					{
						if (gShortsMode) shortsSetPlaybackError("playback stalled");
						else failPlayback("Playback stalled. Press Y to retry.");
						btLog("app: playback stalled at %.1f s", pp);
					}
				}
			}
		}
		// SponsorBlock: consume async lookup result, run scripted test actions, auto-skip, expire toasts
		if (!gShortsMode)
		{
			uint64_t sv = gSb.version();
			if (sv != gSbSeenVersion)
			{
				gSbSeenVersion = sv;
				if (!gCurrentVideoId.empty() && gSb.currentVideoId() == gCurrentVideoId)
					sbApplyServiceResult(gCurrentVideoId);
			}
			if ((gState == ST_PLAYING || (gState == ST_SB_SETTINGS && gSbReturnState == ST_PLAYING)) &&
			    gMediaLoaded && gAutoLoadedAtMs > 0 && !gAutoActions.empty())
			{
				long long rel = now - gAutoLoadedAtMs;
				for (size_t i = 0; i < gAutoActions.size(); i++)
				{
					if (gAutoActionDone[i] || rel < gAutoActions[i].first) continue;
					gAutoActionDone[i] = true;
					const std::string& a = gAutoActions[i].second;
					btLog("autotest: action %s at +%lld ms (pos=%.2f)", a.c_str(), gAutoActions[i].first, gPlayer.position());
					if (a == "undo") sbDoUndo();
					else if (a == "refresh") { refreshStream("Forced refresh (autotest)"); break; }
					else if (a == "tab0") playPageSet(PP_CONTROLS);
					else if (a == "tab1") playPageSet(PP_INFO);
					else if (a == "tab2") playPageSet(PP_RELATED);
					else if (a == "tab3") playPageSet(PP_COMMENTS);
					else if (a == "reply")
					{
						if (gPlayPage == PP_COMMENTS && btValidVideoId(gMedia.videoId))
						{
							ShortCommentsSnapshot cs = gShortsComments.snapshot(gMedia.videoId);
							for (const auto& c : cs.comments)
							{
								if (!c.replyToken.empty())
								{
									gShortsComments.requestReplies(gMedia.videoId, c.id);
									break;
								}
							}
						}
					}
					else if (a == "morecomments")
					{
						if (gPlayPage == PP_COMMENTS && btValidVideoId(gMedia.videoId))
						{
							gPlayCommentsAutoMoreArmed = true;
							gShortsComments.retryMore(gMedia.videoId);
						}
					}
					else if (a == "speed") cycleSpeed();
					else if (a == "volup") adjustVideoVolume(5);
					else if (a == "voldown") adjustVideoVolume(-5);
					else if (a == "q360") applyQualityChoice(360);
					else if (a == "q480") applyQualityChoice(480);
					else if (a == "qualitymenu") { openPlayerSheet(1, -1); }
					else if (a == "sheet") { openPlayerSheet(1, -1); }
					else if (a == "pause") { gPlayer.togglePause(); gVideoNeedsRedraw = true; gBottomDirty = true; }
					else if (a == "audio") toggleAudioOnly();
					else if (a == "like") toggleLikeCurrent();
					else if (a == "save") toggleSaveCurrent();
					else if (a == "home") { gState = ST_HOME; gBottomDirty = true; }
					else if (a == "back") { stopPlayback(); }
					else if (a.compare(0, 3, "ui:") == 0) autoUiRun(a.substr(3));
				}
			}
			if (gState == ST_PLAYING && gMediaLoaded && !gOfflinePlayback)
			{
				SbProposal p;
				double dur = gPlayer.duration() > 0 ? gPlayer.duration() : gMedia.duration;
				if (gSbSkip.poll(gPlayer.position(), dur, gPlayer.paused(), gPlayer.buffering(), gPlayer.seeking(), now, p))
				{
					double before = gPlayer.position();
					bool ok = gPlayer.seekAbsolute(p.seekTo);
					gSbSkip.commit(p, ok, now);
					if (ok)
					{
						playui::recordUndo(gUndoState, before, now, 5000, true);
						gHeadphonePauseMsg = false;
					}
					sbToastSet(p.toast, 5000);
					btLog("sb: skipped range %d [%.2f-%.2f] -> seek %.2f ok=%d: %s", p.range, p.start, p.end, p.seekTo,
					      ok ? 1 : 0, p.toast.c_str());
				}
			}
			if (!gSbToast.empty() && now >= gSbToastUntil)
			{
				gSbToast.clear();
				gBottomDirty = true;
			}
			else if (gState == ST_PLAYING && !gSbToast.empty() && now >= gSbToastNextRedraw)
			{
				gSbToastNextRedraw = now + 500;
				gBottomDirty = true;
			}
		}
		if (gShortsMode && gShortsActionsBaseMs > 0 && !gAutoActions.empty())
		{
			long long rel = now - gShortsActionsBaseMs;
			for (size_t i = 0; i < gAutoActions.size(); i++)
			{
				if (gAutoActionDone[i] || rel < gAutoActions[i].first) continue;
				gAutoActionDone[i] = true;
				const std::string& a = gAutoActions[i].second;
				btLog("autotest: shorts action %s at +%lld ms (idx=%d)", a.c_str(), gAutoActions[i].first, gShortIndex);
				if (a == "next") shortsNavigate(1);
				else if (a == "prev") shortsNavigate(-1);
				else if (a == "comments") shortsSetCommentsOpen(true);
				else if (a == "closecomments") shortsSetCommentsOpen(false);
				else if (a == "more") { if (gShortsCommentsOpen && !gShortItems.empty()) gShortsComments.retryMore(gShortItems[gShortIndex].videoId); }
				else if (a == "pause") { if (gState == ST_PLAYING && gMediaLoaded && gShortError.empty() && !shortsCurrentLoading()) { gPlayer.togglePause(); gVideoNeedsRedraw = true; gBottomDirty = true; gShortsTopOverlayDirty = true; } }
				else if (a == "retry") { if (!gShortError.empty()) shortsRetryVideo(); }
				else if (a == "pressa") shortsPressButton(LB_A);
				else if (a == "pressb") shortsPressButton(LB_B);
				else if (a == "pressx") shortsPressButton(LB_X);
				else if (a == "pressup") shortsPressButton(LB_UP);
				else if (a == "pressdown") shortsPressButton(LB_DOWN);
				else if (a == "pressleft") shortsPressButton(LB_LEFT);
				else if (a == "pressright") shortsPressButton(LB_RIGHT);
				else if (a == "pressl3") shortsPressButton(LB_L3);
				else if (a == "exit") exitShortsMode();
				else if (a == "swipeup") { shortsTouchDown(240, 520); shortsTouchMove(240, 460); shortsTouchUp(240, 460); }
				else if (a == "swipedown") { shortsTouchDown(240, 200); shortsTouchMove(240, 260); shortsTouchUp(240, 260); }
				else if (a == "tapnext") { shortsTouchDown(240, 300); shortsTouchUp(240, 300); }
				else if (a == "tapprev") { shortsTouchDown(240, 214); shortsTouchUp(240, 214); }
				else if (a == "tapcomments") { shortsTouchDown(357, 385); shortsTouchUp(357, 385); }
				else if (a == "volup") adjustVideoVolume(5);
				else if (a == "voldown") adjustVideoVolume(-5);
				else if (a == "tapvolup") { shortsTouchDown(428, 590); shortsTouchUp(428, 590); }
				else if (a == "tapvoldown") { shortsTouchDown(278, 590); shortsTouchUp(278, 590); }
				else if (a == "tapback") { shortsTouchDown(314, 29); shortsTouchUp(314, 29); }
				else if (a == "tapexit" || a == "taphome") { shortsTouchDown(420, 29); shortsTouchUp(420, 29); }
				else if (a == "tapswap") { shortsTouchDown(314, 29); shortsTouchUp(314, 29); }
				else if (a == "tappause2") { shortsTouchDown(129, 570); shortsTouchUp(129, 570); }
				else if (a == "tapvideo") { shortsTouchDown(240, 220); shortsTouchUp(240, 220); }
				else if (a == "tapcomments2") { shortsTouchDown(351, 570); shortsTouchUp(351, 570); }
				else if (a == "tapback2") { shortsTouchDown(206, 29); shortsTouchUp(206, 29); }
				else if (a == "swap") shortsToggleScreens();
				else if (a == "home") { gShortsReturnState = ST_HOME; exitShortsMode(); }
				else if (a == "scrollup") { if (gShortsCommentsOpen) { gShortsCommentScroll = std::max(0, gShortsCommentScroll - 240); gShortsCommentAutoMoreArmed = true; gBottomDirty = true; } }
				else if (a == "scrolldown") { if (gShortsCommentsOpen) { gShortsCommentScroll = std::min(gShortsCommentMaxScroll, gShortsCommentScroll + 240); gShortsCommentAutoMoreArmed = true; gBottomDirty = true; } }
			}
		}
		bool shortsVideoFrame = false;
		if (gShortsMode && gShortsVideoOnBottom && gState == ST_PLAYING && !gPlayer.audioOnly())
		{
			bool force = gVideoNeedsRedraw;
			if (force || gPlayer.frameDue())
			{
				if (shortsCaptureVideoFrame(gMediaLoaded))
				{
					gVideoNeedsRedraw = false;
					shortsVideoFrame = true;
					gTopOverlayDirty = false;
				}
			}
		}
		updateListFling(now);
		updateFeedSwipeAnimation(now);
		updateHistorySwipeAnimation(now);
		if (gState == ST_HOME)
		{
			long long animNow = btNowMs();
			const auto& animItems = homeItems();
			bool animBigLoading = gHomeLoading && animItems.empty();
			int target = 0;
			if (gHomePullDragging) target = gHomePullOffset;
			else if (homeRefreshBusy() && !animBigLoading && !animItems.empty()) target = HOME_REFRESH_OPEN;
			gHomePullTarget = target;
			if (gHomePullDragging)
			{
				if (gHomePullVisual != (double)target)
				{
					gHomePullVisual = (double)target;
					gBottomDirty = true;
				}
				gHomePullAnimLastMs = animNow;
			}
			else if (std::fabs((double)target - gHomePullVisual) > 0.35)
			{
				long long dt = animNow - gHomePullAnimLastMs;
				if (dt >= 15 || gHomePullAnimLastMs == 0)
				{
					if (dt < 0) dt = 0;
					if (dt > 50) dt = 50;
					double k = 1.0 - std::exp(-(double)dt / 55.0);
					if (k < 0.05) k = 0.05;
					gHomePullVisual += ((double)target - gHomePullVisual) * k;
					if (std::fabs((double)target - gHomePullVisual) <= 0.35) gHomePullVisual = (double)target;
					gHomePullAnimLastMs = animNow;
					gBottomDirty = true;
				}
			}
			else if (gHomePullVisual != (double)target)
			{
				gHomePullVisual = (double)target;
				gBottomDirty = true;
			}
			if (homeRefreshBusy() || gHomePullDragging)
			{
				static long long homeSpinTickMs = 0;
				if (animNow - homeSpinTickMs >= 85)
				{
					homeSpinTickMs = animNow;
					gBottomDirty = true;
				}
			}
		}
		if (gState == ST_SUBS)
		{
			long long animNow = btNowMs();
			int target = 0;
			if (gSubsPullDragging) target = gSubsPullOffset;
			else if (gSubs.loadingMore && !gSubs.page.items.empty()) target = SUBS_LOADMORE_OPEN;
			gSubsPullTarget = target;
			if (gSubsPullDragging)
			{
				if (gSubsPullVisual != (double)target)
				{
					gSubsPullVisual = (double)target;
					gBottomDirty = true;
				}
				gSubsPullAnimLastMs = animNow;
			}
			else if (std::fabs((double)target - gSubsPullVisual) > 0.35)
			{
				long long dt = animNow - gSubsPullAnimLastMs;
				if (dt >= 15 || gSubsPullAnimLastMs == 0)
				{
					if (dt < 0) dt = 0;
					if (dt > 50) dt = 50;
					double k = 1.0 - std::exp(-(double)dt / 55.0);
					if (k < 0.05) k = 0.05;
					gSubsPullVisual += ((double)target - gSubsPullVisual) * k;
					if (std::fabs((double)target - gSubsPullVisual) <= 0.35) gSubsPullVisual = (double)target;
					gSubsPullAnimLastMs = animNow;
					gBottomDirty = true;
				}
			}
			else if (gSubsPullVisual != (double)target)
			{
				gSubsPullVisual = (double)target;
				gBottomDirty = true;
			}
			int refreshTarget = 0;
			if (gSubsRefreshDragging) refreshTarget = gSubsRefreshOffset;
			else if (subsRefreshBusy() && !gSubs.page.items.empty()) refreshTarget = SUBS_REFRESH_OPEN;
			gSubsRefreshTarget = refreshTarget;
			if (gSubsRefreshDragging)
			{
				if (gSubsRefreshVisual != (double)refreshTarget)
				{
					gSubsRefreshVisual = (double)refreshTarget;
					gBottomDirty = true;
				}
				gSubsRefreshAnimLastMs = animNow;
			}
			else if (std::fabs((double)refreshTarget - gSubsRefreshVisual) > 0.35)
			{
				long long dt = animNow - gSubsRefreshAnimLastMs;
				if (dt >= 15 || gSubsRefreshAnimLastMs == 0)
				{
					if (dt < 0) dt = 0;
					if (dt > 50) dt = 50;
					double k = 1.0 - std::exp(-(double)dt / 55.0);
					if (k < 0.05) k = 0.05;
					gSubsRefreshVisual += ((double)refreshTarget - gSubsRefreshVisual) * k;
					if (std::fabs((double)refreshTarget - gSubsRefreshVisual) <= 0.35)
						gSubsRefreshVisual = (double)refreshTarget;
					gSubsRefreshAnimLastMs = animNow;
					gBottomDirty = true;
				}
			}
			else if (gSubsRefreshVisual != (double)refreshTarget)
			{
				gSubsRefreshVisual = (double)refreshTarget;
				gBottomDirty = true;
			}
			if (gSubs.loadingMore || gSubsPullDragging || subsRefreshBusy() || gSubsRefreshDragging)
			{
				static long long subsSpinTickMs = 0;
				if (animNow - subsSpinTickMs >= 85)
				{
					subsSpinTickMs = animNow;
					gBottomDirty = true;
				}
			}
		}
		if (gShortsMode)
		{
			long long spinNow = btNowMs();
			if (shortsAnySpinnerVisible() && spinNow - gShortsSpinTickMs >= 80)
			{
				gShortsSpinTickMs = spinNow;
				gBottomDirty = true;
			}
			uint64_t ovKey = shortsOverlayKey(spinNow);
			if (ovKey != gShortsSeenOverlayKey)
			{
				gShortsSeenOverlayKey = ovKey;
				gShortsBottomOverlayDirty = true;
				gShortsTopOverlayDirty = true;
				if (gShortsVideoOnBottom)
					gBottomDirty = true;
				else
					gVideoNeedsRedraw = true;
			}
		}
		bool needDraw = gBottomDirty || shortsVideoFrame;
		if (gState == ST_RESOLVING && now - gLastSpinMs > 120)
		{
			gLastSpinMs = now;
			needDraw = true;
		}
		if (gState == ST_PLAYING)
		{
			if (gBench && now - gLastBenchMs >= 5000)
			{
				gLastBenchMs = now;
				logBench("periodic");
			}
			if (gPlayerIdle)
			{
				// Idle screen redraws at most once per second and ignores unrelated dirty flags.
				bool due = gPlayerIdleRedrawMs == 0 || now - gPlayerIdleRedrawMs >= 1000;
				if (due)
				{
					gPlayerIdleRedrawMs = now;
					needDraw = true;
				}
				else needDraw = false;
			}
			else if (gShortsMode)
			{
				bool stateChanged = gPlayer.buffering() != gLastBuffering || gPlayer.paused() != gLastPaused ||
				                    gPlayer.seeking() != gLastSeeking;
				int sec = (int)gPlayer.position();
				if (stateChanged || sec != gLastDrawnSec)
				{
					gLastBuffering = gPlayer.buffering();
					gLastPaused = gPlayer.paused();
					gLastSeeking = gPlayer.seeking();
					gLastDrawnSec = sec;
					gBottomDirty = true;
				}
			}
			else
			{
				int sec = (int)gPlayer.position();
				if (sec != gLastDrawnSec || gPlayer.buffering() != gLastBuffering || gPlayer.paused() != gLastPaused ||
				    gPlayer.seeking() != gLastSeeking || !gMediaLoaded)
				{
					gLastDrawnSec = sec;
					gLastBuffering = gPlayer.buffering();
					gLastPaused = gPlayer.paused();
					gLastSeeking = gPlayer.seeking();
					if (now - gLastSpinMs > 100 || gBottomDirty)
					{
						gLastSpinMs = now;
						needDraw = true;
					}
				}
			}
		}
		if (needDraw)
		{
			if (gShortsMode && gShortsVideoOnBottom && gBottomDirty)
				gShortsTopUiDirty = true;
			drawBottom();
		}

		// top screen: video (or audio-only dark) with the instruction overlay, browsing artwork with overlay, or dark + overlay
		if (gShortsMode)
		{
			if (gShortsVideoOnBottom)
			{
				if (gShortsTopUiDirty)
				{
					if (!shortsRenderTopUi()) gTopOverlayDirty = false;
					gShortsTopUiDirty = false;
				}
			}
			else
			{
				if (gShortsTopOverlayDirty)
				{
					shortsPrepareTopVideoOverlay();
					gShortsTopOverlayDirty = false;
					gVideoNeedsRedraw = true;
				}
				bool showFrame = gState == ST_PLAYING && gMediaLoaded && !gPlayer.audioOnly() && gShortError.empty() &&
				                 !shortsCurrentLoading() && !gShortItems.empty();
				if (showFrame)
				{
					bool force = gVideoNeedsRedraw;
					gTopOverlayDirty = false;
					renderVideo(force);
					gVideoNeedsRedraw = false;
				}
				else if (gVideoNeedsRedraw)
				{
					SDL_GL_MakeCurrent(gTop, gGl);
					topGlClear();
					topGlDrawOverlay();
					SDL_GL_SwapWindow(gTop);
					gVideoNeedsRedraw = false;
				}
			}
		}
		else if (gState == ST_PLAYING)
		{
			if (gPlayer.audioOnly())
			{
				std::string ck = std::to_string((int)gState) + "|" + gHintKey;
				if (ck != gTopChromeKey || gTopOverlayDirty) drawTopBlank();
			}
			else
			{
				bool force = gVideoNeedsRedraw || gTopOverlayDirty;
				renderVideo(force);
				if (force) { gVideoNeedsRedraw = false; gTopOverlayDirty = false; gTopChromeKey.clear(); }
			}
		}
		else if (isBrowsingState(gState))
		{
			if (gTopOverlayDirty) syncTopArt(true);
			else syncTopArt(false);
		}
		else
		{
			std::string ck = std::to_string((int)gState) + "|" + gHintKey;
			if (ck != gTopChromeKey || gTopOverlayDirty) drawTopBlank();
		}

		if (gHeldDir != LB_NONE && gState == gHeldState && heldNavEligible(gState, gHeldDir) &&
		    now >= gNextRepeatMs)
		{
			pressButton(gHeldDir);
			gNextRepeatMs = navui::nextRepeatAt(now);
		}

		// compute wait timeout
		int timeout = 100;
		if (gState == ST_RESOLVING) timeout = 30;
		else if (gHeldDir != LB_NONE && gState == gHeldState && heldNavEligible(gState, gHeldDir)) timeout = 20;
		else if (gShortsMode) timeout = 60; // poll feed/prefetch/comment service versions promptly
		else if (gState == ST_PLAYING && gPlayPage == PP_COMMENTS) timeout = 60;
		else if (gState == ST_PLAYING) timeout = 100;
		else if (gState == ST_HOME && (std::fabs((double)gHomePullTarget - gHomePullVisual) > 0.35 || gHomePullDragging)) timeout = 16;
		else if (gState == ST_HOME && homeRefreshBusy()) timeout = 80;
		else if (gState == ST_SUBS &&
		         (std::fabs((double)gSubsPullTarget - gSubsPullVisual) > 0.35 || gSubsPullDragging ||
		          std::fabs((double)gSubsRefreshTarget - gSubsRefreshVisual) > 0.35 || gSubsRefreshDragging))
			timeout = 16;
		else if (gState == ST_SUBS && (gSubs.loadingMore || subsRefreshBusy())) timeout = 80;
		else if ((gState == ST_HOME || gState == ST_SUBS) && gFeedSwipeSettling) timeout = 16;
		else if (gState == ST_HISTORY && gHistSwipeSettling) timeout = 16;
		else if (gListFling.active) timeout = 16;
		if (needDraw || (gBottomDirty && !(gState == ST_PLAYING && gPlayerIdle))) timeout = 0;
		if (gState == ST_PLAYING && gPlayerIdle && !needDraw)
		{
			long long wait = 1000 - (now - gPlayerIdleRedrawMs);
			if (wait < 1) wait = 1;
			if (wait < timeout) timeout = (int)wait;
		}
		if (gShortsMode && ((gShortsVideoOnBottom && gShortsTopUiDirty) || (!gShortsVideoOnBottom && gShortsTopOverlayDirty))) timeout = 0;

		SDL_Event ev;
		if (SDL_WaitEventTimeout(&ev, timeout))
		{
			do
			{
				if (ev.type == SDL_WINDOWEVENT)
				{
					// KMSDRM delivers the initial SHOWN/SIZE_CHANGED/EXPOSED events after window creation and
					// rebuilds the window's EGL/GBM surface on the first swap: redraw on them or the first
					// bottom-panel frame is lost (black screen until something marks the UI dirty).
					Uint32 win = ev.window.windowID;
					switch (ev.window.event)
					{
					case SDL_WINDOWEVENT_SHOWN:
					case SDL_WINDOWEVENT_EXPOSED:
					case SDL_WINDOWEVENT_SIZE_CHANGED:
					case SDL_WINDOWEVENT_RESIZED:
					case SDL_WINDOWEVENT_MOVED:
					case SDL_WINDOWEVENT_RESTORED:
					case SDL_WINDOWEVENT_MAXIMIZED:
					case SDL_WINDOWEVENT_FOCUS_GAINED:
						if (win == SDL_GetWindowID(gBottom))
							gBottomDirty = true;
						else if (win == SDL_GetWindowID(gTop))
						{
							if (gShortsMode)
							{
								gShortsTopOverlayDirty = true;
								gVideoNeedsRedraw = true;
								if (gShortsVideoOnBottom) gShortsTopUiDirty = true;
								else if (gMediaLoaded && !gPlayer.audioOnly()) renderVideo(true);
							}
							else if (gState == ST_PLAYING && !gPlayer.audioOnly()) renderVideo(true);
							else if (isBrowsingState(gState)) syncTopArt(true);
							else { gTopChromeKey.clear(); gTopOverlayDirty = true; drawTopBlank(); }
						}
						break;
					default: break;
					}
				}
				else if (ev.type == SDL_QUIT)
				{
					gQuit = true;
				}
				else if (ev.type == SDL_KEYDOWN)
				{
					int b = fromKey(ev.key.keysym.sym);
					if (b != LB_NONE)
					{
						if (ev.key.repeat && !(b == LB_UP || b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT)) continue;
						if (ev.key.repeat && gState != ST_IDLE) continue;
						if (ev.key.repeat && gState == ST_IDLE && (b == LB_UP || b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT)) continue;
						onButtonDown(b);
					}
				}
				else if (ev.type == SDL_KEYUP)
				{
					onButtonUp(fromKey(ev.key.keysym.sym));
				}
				else if (ev.type == SDL_CONTROLLERBUTTONDOWN)
				{
					onButtonDown(fromPad(ev.cbutton.button));
				}
				else if (ev.type == SDL_CONTROLLERBUTTONUP)
				{
					onButtonUp(fromPad(ev.cbutton.button));
				}
				else if (ev.type == SDL_CONTROLLERAXISMOTION)
				{
					if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT)
					{
						if (ev.caxis.value > 16384 && !gTrigL) { gTrigL = true; pressButton(LB_L2); }
						else if (ev.caxis.value < 8000 && gTrigL) { gTrigL = false; }
					}
					else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)
					{
						if (ev.caxis.value > 16384 && !gTrigR) { gTrigR = true; pressButton(LB_R2); }
						else if (ev.caxis.value < 8000 && gTrigR) { gTrigR = false; }
					}
				}
				else if (ev.type == SDL_CONTROLLERDEVICEADDED)
				{
					SDL_GameController* c = SDL_GameControllerOpen(ev.cdevice.which);
					if (c) btLog("input: controller added: %s", SDL_GameControllerName(c));
				}
				else if (ev.type == SDL_CONTROLLERDEVICEREMOVED)
				{
					if (SDL_GameController* c = SDL_GameControllerFromInstanceID(ev.cdevice.which))
						SDL_GameControllerClose(c);
				}
				else if (ev.type == EV_MPV)
				{
					gMpvPending = false;
				}
				else if (ev.type == EV_RENDER)
				{
					gRenderPending = false;
					if (gShortsMode)
					{
						if (!gShortsVideoOnBottom && gState == ST_PLAYING && !gPlayer.audioOnly() && gMediaLoaded)
							renderVideo();
					}
					else if (gState == ST_PLAYING && !gPlayer.audioOnly()) renderVideo();
				}
				else if (ev.type == EV_TOUCH)
				{
					auto* m = (TouchMsg*)ev.user.data1;
					if (m)
					{
						if (gShortsMode)
						{
							// Raw touch coordinates are in the bottom panel's landscape frame; map them into the
							// rotated portrait UI. rot 90: physical +x points up, +y points right for the viewer.
							float nx = std::max(0.0f, std::min(1.0f, m->x));
							float ny = std::max(0.0f, std::min(1.0f, m->y));
							int tx, ty;
							if (gShortsRot == 90)
							{
								tx = (int)lround(ny * (SHORTS_W - 1));
								ty = (int)lround((1.0f - nx) * (SHORTS_H - 1));
							}
							else
							{
								tx = (int)lround((1.0f - ny) * (SHORTS_W - 1));
								ty = (int)lround(nx * (SHORTS_H - 1));
							}
							if (m->kind == 0) shortsTouchDown(tx, ty);
							else if (m->kind == 1) shortsTouchMove(tx, ty);
							else shortsTouchUp(tx, ty);
						}
						else
						{
							int tx = (int)lround(m->x * UI_W), ty = (int)lround(m->y * UI_H);
							gTouchEventMs = m->ms;
							if (m->kind == 0) handleTouchDown(tx, ty);
							else if (m->kind == 1) handleTouchMove(tx, ty);
							else handleTouchUp(tx, ty);
							gTouchEventMs = 0;
						}
						delete m;
					}
				}
			} while (SDL_PollEvent(&ev));
		}
	}

	if (gKidsMode) kidsHistoryFinish(gPlayer.position());
	gLidGuard.release(lidClosedNow());
	btLog("bananatube: shutting down");
	int finalCode = gExitCode ? gExitCode : rc;
	if (gShortsMode) exitShortsMode();
	if (gState == ST_PLAYING || (gState == ST_SB_SETTINGS && gSbReturnState == ST_PLAYING))
		if (!gKidsMode && !gOfflinePlayback) gWatch.finish(gPlayer.position());
	gKidsFeed.shutdown();
	gProfile.shutdown();
	gDl.shutdown();
	gUpdater.shutdown();
	gShortsComments.stop();
	gSb.shutdown();
	gExtras.shutdown();
	gYt.shutdown();
	gWatch.shutdown();
	gAuth.shutdown();
	iconsShutdown();
	gThumbs.destroyTextures(gRen);
	gThumbs.shutdown();
	if (gBench && gState == ST_PLAYING) logBench("exit");
	if (gExtractor.status() == Extractor::Status::Running)
	{
		gExtractor.cancel();
		for (int i = 0; i < 20 && gExtractor.status() == Extractor::Status::Running; i++)
		{
			gExtractor.poll();
			usleep(20000);
		}
	}
	fastResolverShutdown();
	gPlayer.shutdown();
	closeMediaKeyDevs();
	touch.stop();
	SDL_GL_MakeCurrent(gTop, gGl);
	if (gTopGlOk) topGlShutdown();
	shortsSwapCleanup();
	if (gShortsTarget) { SDL_DestroyTexture(gShortsTarget); gShortsTarget = nullptr; }
	if (gRen) SDL_DestroyRenderer(gRen);
	if (gBottom) SDL_DestroyWindow(gBottom);
	if (gGl) SDL_GL_DeleteContext(gGl);
	if (gTop) SDL_DestroyWindow(gTop);
	if (gFTitle) TTF_CloseFont(gFTitle);
	if (gFBig) TTF_CloseFont(gFBig);
	if (gFMed) TTF_CloseFont(gFMed);
	if (gFSmall) TTF_CloseFont(gFSmall);
	if (gFDetailsTitle) TTF_CloseFont(gFDetailsTitle);
	if (gFDetailsChannel) TTF_CloseFont(gFDetailsChannel);
	if (gFDetailsMeta) TTF_CloseFont(gFDetailsMeta);
	if (gFDetailsModalTitle) TTF_CloseFont(gFDetailsModalTitle);
	if (gFDetailsSize) TTF_CloseFont(gFDetailsSize);
	if (gFSettingsCode) TTF_CloseFont(gFSettingsCode);
	if (gFShortsTitle) TTF_CloseFont(gFShortsTitle);
	if (gFShortsHeader) TTF_CloseFont(gFShortsHeader);
	if (gFShortsButton) TTF_CloseFont(gFShortsButton);
	if (gFShortsBody) TTF_CloseFont(gFShortsBody);
	if (gFShortsLabel) TTF_CloseFont(gFShortsLabel);
	if (gFShortsSmall) TTF_CloseFont(gFShortsSmall);
	if (gFShortsKey) TTF_CloseFont(gFShortsKey);
	if (gFShortsErrorTitle) TTF_CloseFont(gFShortsErrorTitle);
	if (gFSearchField) TTF_CloseFont(gFSearchField);
	if (gFSearchKey) TTF_CloseFont(gFSearchKey);
	if (gFSearchKeyMain) TTF_CloseFont(gFSearchKeyMain);
	if (gFSearchRowTitle) TTF_CloseFont(gFSearchRowTitle);
	if (gFSearchRowMeta) TTF_CloseFont(gFSearchRowMeta);
	if (gFSearchBadge) TTF_CloseFont(gFSearchBadge);
	if (gFSearchStatusTitle) TTF_CloseFont(gFSearchStatusTitle);
	if (gFSearchStatusBody) TTF_CloseFont(gFSearchStatusBody);
	TTF_Quit();
	SDL_Quit();
	btLog("bananatube: exit %d", finalCode);
	return finalCode;
}
