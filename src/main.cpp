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
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_set>
#include <vector>

#include "auth.h"
#include "common.h"
#include "extractor.h"
#include "extras.h"
#include "http_stream.h"
#include "icons.h"
#include "player.h"
#include "sponsorblock.h"
#include "thumbs.h"
#include "topgl.h"
#include "touch.h"
#include "updater.h"
#include "watchtrack.h"
#include "youtube.h"

#define BT_VERSION "0.8.3"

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
static const SDL_Color C_REDBG{62, 27, 25, 255};
static const SDL_Color C_DARK{15, 15, 15, 255};

enum AppState {
	ST_IDLE, ST_RESOLVING, ST_PLAYING, ST_ENDED, ST_ERROR, ST_SB_SETTINGS,
	ST_HOME, ST_SEARCH_INPUT, ST_SEARCH, ST_DETAILS, ST_CHANNEL,
	ST_SUBS, ST_YOU, ST_HISTORY, ST_LIBRARY, ST_PLAYLIST
};
static AppState gState = ST_HOME;
static AppState gSbReturnState = ST_IDLE;
static AppState gPlaybackReturn = ST_IDLE;

// SponsorBlock preferences (persisted in settings.conf) and per-playback state
static bool gSbPrefEnabled = true;
static uint32_t gSbPrefMask = (1u << SB_CAT_COUNT) - 1;
// Phase 6 feature preferences (persisted in settings.conf)
static bool gPrefRyd = true, gPrefDeArrow = true, gPrefHideShorts = true, gPrefHistorySync = true;
static int gSettingsTab = 0, gSettingsFeatSel = 0, gAcctSel = 0;
static int gSbSel = 0;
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

static YtPage gHomePage;
static int gHomeTopic = 0, gHomeSel = 0, gHomeTop = 0, gHomeChipStart = 0;
static bool gHomeLoading = false, gHomeLoaded = false, gHomeAppending = false;
static std::string gHomeError;
static uint64_t gHomeReq = 0, gHomeContReq = 0;
static std::vector<YtItem> gHistory;

static std::string gSearchQuery, gSearchInput;
static YtPage gSearchPage;
static int gSearchSel = 0, gSearchTop = 0;
static AppState gSearchReturnState = ST_HOME;
static bool gSearchLoading = false, gSearchLoaded = false, gSearchAppending = false;
static std::string gSearchError;
static uint64_t gSearchReq = 0, gSearchContReq = 0;

static YtItem gDetailItem;
static YtDetails gDetails;
static YtDetails gPlayDetails;
static YtDetails gPlayDetailsPending;
static bool gDetailsLoading = false, gDetailsLoaded = false;
static std::string gDetailsError;
static int gDetailsScroll = 0, gDetailsMaxScroll = 0;
static uint64_t gDetailsReq = 0, gPlayDetailsReq = 0;
static AppState gDetailsReturnState = ST_HOME;

static YtChannel gChannel;
static std::string gChannelShownId, gChannelError;
static bool gChannelLoading = false, gChannelLoaded = false, gChannelAppending = false;
static int gChannelSel = 0, gChannelTop = 0;
static uint64_t gChannelReq = 0, gChannelContReq = 0;
static AppState gChannelReturnState = ST_HOME;

// Local library (Liked / Saved) and signed-in account lists (Subscriptions / History / Library playlists)
static std::vector<YtItem> gLiked, gSaved;
static int gLibTab = 0, gLibSel = 0, gLibTop = 0;
static int gSubsSel = 0, gSubsTop = 0, gHistSel = 0, gHistTop = 0, gYouSel = 0, gYouCount = 0;
struct AccountListState
{
	YtPage page;
	bool loading = false, loaded = false, loadingMore = false;
	std::string error, moreError;
	uint64_t req = 0, contReq = 0;
};
static AccountListState gSubs, gHist, gPlaylists, gPlaylistItems;
static std::string gPlaylistBrowseId, gPlaylistTitle;
static int gPlaylistSel = 0, gPlaylistTop = 0;

static uint64_t gYtSeenVersion = 0, gThumbsSeenVersion = 0, gExtrasSeenVersion = 0, gAuthSeenVersion = 0;
static bool gAuthWasSignedIn = false;
static std::string gExtrasReqId;
static std::string gTopArtShown;
static bool gTopGlOk = false, gThumbsOk = false;
static std::vector<AppState> gNavStack;

// playback bottom page/tabs
enum PlayPage { PP_CONTROLS = 0, PP_INFO = 1, PP_RELATED = 2 };
static int gPlayPage = 0, gPlayInfoScroll = 0, gPlayInfoMaxScroll = 0, gPlayRelSel = 0, gPlayRelTop = 0;

// touch gesture state (pending Hit declared after struct Hit)
static bool gTouchDrag = false;
static bool gTouchMoved = false;
static int gTouchLastY = 0, gTouchAccum = 0;

// layout constants shared by the browsing cards and the playback Related tab
static const int CARD_X = 10, CARD_W = 620, CARD_H = 62, CARD_PITCH = 66;
static const int HOME_LIST_Y = 84, HOME_VISIBLE = 5;
static const int CHANNEL_LIST_Y = 122, CHANNEL_VISIBLE = 4;
static const int LIB_LIST_Y = 84, LIB_VISIBLE = 5;
static const int PAGE_LIST_Y = 64, PAGE_VISIBLE = 5;
static const int PLAYLIST_LIST_Y = 84, PLAYLIST_VISIBLE = 5;
static const int REL_VISIBLE = 5;
static const size_t MAX_LIST_ITEMS = 300;
static double gResumeSeconds = 0;

// top-screen instruction overlay + on-screen OSD state
static std::vector<std::string> gFrameHints;
static std::vector<std::string> gBottomHints;
static std::string gHintKey;
static std::string gTopChromeKey;
static bool gTopOverlayDirty = false;
static bool gVideoNeedsRedraw = false;
static bool gQualityMenu = false;
static int gQualitySel = 0;
static int gSysVol = -1;
static long long gSysVolUntil = 0;
static long long gVideoVolUntil = 0;
static int gDockFocus = -1;
static bool gOsdInited = false;
static long long gOsdStamp = 0;

static std::string gUrlText = "https://www.youtube.com/watch?v=";
static int gKbdLayer = 0; // 0 lower/digits, 1 upper/symbols, 2 symbols (BananaOS-style three-layer keyboard)
static int gSelKey = 0;
static int gQuality = 360;
static std::string gNotice, gErrorMsg, gCanonical;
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
static int gLastDrawnSec = -1;
static bool gLastBuffering = false, gLastPaused = false, gLastSeeking = false;
static long long gLastSpinMs = 0;
static bool gQuit = false;

static volatile sig_atomic_t gSigTerm = 0, gSigCont = 0;

// ---------- input / hit testing ----------
enum LButton { LB_NONE = 0, LB_A, LB_B, LB_X, LB_Y, LB_L, LB_R, LB_UP, LB_DOWN, LB_LEFT, LB_RIGHT, LB_START, LB_SELECT, LB_L3, LB_L2, LB_R2 };
enum HitAction {
	HA_KEY = 1, HA_PLAY, HA_CANCEL, HA_TOGGLE_PAUSE, HA_STOP, HA_SEEK_REL, HA_SEEK_ABS,
	HA_REPLAY, HA_EDIT, HA_RETRY, HA_SB_SETTINGS, HA_SB_BACK, HA_SB_MASTER, HA_SB_CAT, HA_SB_UNDO, HA_SB_VIDEO,
	HA_HOME_URL, HA_HOME_SEARCH, HA_TOPIC, HA_CARD, HA_LIST_DRAG, HA_SEARCH_EDIT, HA_SEARCH_BACK,
	HA_DETAILS_PLAY, HA_DETAILS_CHANNEL, HA_DETAILS_BACK, HA_DETAILS_REFRESH,
	HA_CHANNEL_BACK, HA_CHANNEL_REFRESH, HA_PLAY_PAGE, HA_SPEED, HA_VOL_DOWN, HA_VOL_UP,
	HA_INFO_DRAG, HA_SEARCH_SUBMIT, HA_SEARCH_CANCEL, HA_RELATED_OPEN, HA_GO_HOME, HA_NAV_BACK,
	HA_DETAILS_LIKE, HA_DETAILS_SAVE, HA_LIB_TAB, HA_SETTINGS_TAB, HA_SETTINGS_FEAT, HA_AUDIO_ONLY,
	HA_OPEN_LIBRARY, HA_ACCOUNT_PRIMARY, HA_LIB_REFRESH,
	HA_DOCK_HOME, HA_DOCK_SUBS, HA_DOCK_YOU,
	HA_YOU_HISTORY, HA_YOU_LIBRARY, HA_YOU_SETTINGS, HA_YOU_SIGNIN,
	HA_QUALITY_OPEN, HA_QUALITY_OPT, HA_QUALITY_CLOSE,
	HA_UPDATE_CHECK, HA_UPDATE_INSTALL, HA_UPDATE_RESTART,
	HA_LIST_MORE
};
struct Hit { SDL_Rect r; int action; int value; };
static std::vector<Hit> gHits;
static Hit gTouchPending{};
static bool gTouchHasPending = false;
static int gHeldDir = LB_NONE;
static long long gNextRepeatMs = 0;
static bool gTrigL = false, gTrigR = false;

struct TouchMsg { int kind; float x, y; };

static void addHit(int x, int y, int w, int h, int action, int value = 0)
{
	gHits.push_back(Hit{SDL_Rect{x, y, w, h}, action, value});
}

// ---------- text / drawing helpers ----------
// Replace glyphs the bundled fonts lack (emoji/symbols) so titles don't show tofu boxes.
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
	std::string t = displayText(s);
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
	std::string shown = displayText(s);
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
	if (!std::isfinite(t) || t < 0) t = 0;
	int s = (int)t;
	int h = s / 3600, m = (s % 3600) / 60, sec = s % 60;
	char b[32];
	if (h > 0) snprintf(b, sizeof b, "%d:%02d:%02d", h, m, sec);
	else snprintf(b, sizeof b, "%d:%02d", m, sec);
	return b;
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
static void drawIconLabelButton(int x, int y, int w, int h, BtIcon ic, const std::string& label, SDL_Color bg,
                                SDL_Color fg, SDL_Color border, TTF_Font* font, int action, int value = 0)
{
	int r = h <= 32 ? h / 2 : std::min(12, h / 2);
	fillRoundBorder(x, y, w, h, r, border, bg);
	int isz = 16, gap = 6;
	std::string shown = fitHead(font, label, w - 10 - isz - gap);
	int tw = textWidth(font, shown), th = textHeight(font);
	int total = isz + gap + tw;
	int sx = x + (w - total) / 2;
	drawIcon(ic, sx, y + (h - isz) / 2, isz, fg);
	drawText(font, shown, sx + isz + gap, y + (h - th) / 2, fg);
	addHit(x, y, w, h, action, value);
}
static void drawSwitch(int x, int y, int w, int h, bool on)
{
	fillRoundRect(x, y, w, h, h / 2, on ? C_ACCENT : SDL_Color{72, 72, 72, 255});
	int kr = h / 2 - 3;
	int kx = on ? x + w - h / 2 : x + h / 2;
	fillCircle(kx, y + h / 2, kr, on ? C_DARK : SDL_Color{205, 205, 205, 255});
}
static void drawToggleRow(int x, int y, int w, int h, const std::string& label, bool on, bool selected, int action, int value = 0)
{
	fillRoundBorder(x, y, w, h, 12, selected ? C_ACCENT : C_PANEL2, selected ? C_PANEL2 : C_PANEL);
	int sw = h >= 40 ? 48 : 42, sh = h >= 40 ? 26 : 24;
	int sx = x + w - sw - 14, sy = y + (h - sh) / 2;
	std::string shown = fitHead(gFMed, label, w - sw - 42);
	int th = textHeight(gFMed);
	drawText(gFMed, shown, x + 18, y + (h - th) / 2, C_TEXT);
	drawSwitch(sx, sy, sw, sh, on);
	addHit(x, y, w, h, action, value);
}
static void drawRoundedTexture(SDL_Texture* tex, int x, int y, int w, int h, int r, SDL_Color bg)
{
	drawTextureRoundedAA(tex, x, y, w, h, r, bg);
}

// Keyboard layout matching BananaOS's on-screen keyboard: 4 rows x 10 keys in three layers, plus a wide function row.
// Layer 0: digits/lower-case, layer 1: symbols/upper-case, layer 2: extra symbols.
static const char* const kKbdRows[3][4] = {
	{"1234567890", "qwertyuiop", "asdfghjkl;", "zxcvbnm,./"},
	{"!@#$%^&*()", "QWERTYUIOP", "ASDFGHJKL:", "ZXCVBNM<>?"},
	{"~`'\"-_=+\\|", "[]{}<>()!?", "@#$%^&*;:/", ",.?!@#&*-_"},
};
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
static void selectHomeTopic(int idx, bool force);
static void openSearchInput();
static void openLibrary();
static void selectLibraryTab(int tab);
static const char* libraryTabName(int tab);
static void submitSearch();
static void openDetails(const YtItem& it, AppState from);
static void openChannel(const std::string& channelId, AppState from, const std::string& fallbackTitle = "");
static void openPlaylist(const std::string& browseId, const std::string& title);
static void clampListTop(int& top, int sel, int count, int visible);
static void playVideoById(const std::string& videoId, AppState returnState, double startSec = 0);
static void fetchAccountTab(int tab, bool force);
static void fetchAccountTabMore(int tab);
static void loadChannelMore();
static void reloadPlaylist();
static void dispatchYtResult();
static void refreshBrowsePoll();
static std::string selectedBrowseVideoId();
static void syncTopArt(bool force);
static void scrollActive(int steps);
static void moveActiveSel(int dy);
static void activateActiveItem();
static void playVideoFromDetails();
static void channelReload();
static void cycleSpeed();
static void toggleAudioOnly();
static void playPageSet(int p);
static void loadHistory();
static void recordHistory(const std::string& videoId, const std::string& title, const std::string& channel, double duration);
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
static bool isBrowsingState(AppState s);
static bool isListState(AppState s);
static void detailsReload();
static void navBackOrHome();
static void navPush(AppState from);

static void openSubscriptions();
static void openYou();
static void openHistory();
static void reloadHomeFeed();
static const std::vector<YtItem>& homeItems();
static int homeTabCount();
static std::string homeTabName(int idx);
static void applyQualityChoice(int q);
static void adjustVideoVolume(int delta);
static void drawTopBlank();
static void updateTopOverlayFromHints();
static int dockActiveForState();

static void clearTopScreen();
static void renderVideo(bool force = false);
static void drawCardList(const std::vector<YtItem>& items, int sel, int top, int y, int visible);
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
static void drawSearchBox()
{
	fillRoundRect(468, 6, 160, 28, 14, C_PANEL2);
	drawIcon(IC_SEARCH, 481, 12, 16, C_DIM);
	drawText(gFMed, "Search", 503, 11, C_DIM);
	addHit(468, 6, 160, 28, HA_HOME_SEARCH);
}
static void drawTopBar(const char* title, bool brand)
{
	int ty = (39 - textHeight(gFTitle)) / 2 - 1;
	if (brand)
	{
		drawLogoBadge(14, 6, 38, 27);
		drawText(gFTitle, "BananaTube", 59, ty, C_TEXT);
	}
	else
	{
		drawText(gFTitle, title, 14, ty, C_TEXT);
	}
	drawSearchBox();
}
static void drawPlainHeader(const std::string& title, const std::string& right = "")
{
	drawText(gFTitle, title, 14, (39 - textHeight(gFTitle)) / 2 - 1, C_TEXT);
	if (!right.empty()) drawTextRight(gFSmall, right, 626, 13, C_DIM);
}

static void drawSettingsHints()
{
	drawHints({
		"D-pad: select   A: activate   B: back   L/R: switch tab",
		"Touch: tabs, toggles, buttons   SELECT: quit"
	});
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
	DockItem items[3] = {
		{0, "Home", IC_HOME, IC_HOME_FILLED, HA_DOCK_HOME, true},
		{1, "Subscriptions", IC_SUBS, IC_SUBS_FILLED, HA_DOCK_SUBS, gAuth.signedIn()},
		{2, "You", IC_YOU, IC_YOU_FILLED, HA_DOCK_YOU, true}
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
		bool focused = it.id == gDockFocus;
		SDL_Color c = sel ? C_ACCENT : C_DIM;
		if (focused)
		{
			fillRoundBorder(idx * slot + 8, 430, slot - 16, 46, 14, sel ? C_ACCENT : C_PANEL2, C_PANEL2);
			c = sel ? C_ACCENT : C_TEXT;
		}
		drawIcon(sel ? it.iconActive : it.icon, cx - 12, 432, 24, c);
		drawTextCentered(gFSmall, it.label, cx, 456, c);
		addHit(idx * slot + 6, 428, slot - 12, 50, it.action);
		idx++;
	}
}

static void drawSysVolumeOverlay(int pct)
{
	addHit(0, 0, 640, 480, 0);
	fillRoundBorder(140, 164, 360, 136, 18, C_ACCENT, C_PANEL);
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

static void drawVideoVolumeIndicator(long long nowMs)
{
	if (nowMs >= gVideoVolUntil) return;
	int pct = (int)lround(gPlayer.volume());
	fillRoundBorder(160, 370, 320, 52, 12, C_ACCENT_DEEP, C_PANEL);
	drawText(gFSmall, "Video volume", 176, 377, C_DIM);
	char b[16];
	snprintf(b, sizeof b, "%d%%", pct);
	drawTextRight(gFMed, b, 464, 375, C_ACCENT);
	int bx = 176, by = 401, bw = 288, bh = 8;
	fillRoundRect(bx, by, bw, bh, 4, C_PANEL2);
	int fw = (int)lround(bw * (std::max(0, std::min(150, pct)) / 150.0));
	if (fw > 0) fillRoundRect(bx, by, std::max(8, fw), bh, 4, C_ACCENT_DEEP);
}

static void drawBottomPlayHints()
{
	if (gState != ST_PLAYING || gBottomHints.empty()) return;
	int y = UI_H - 8 - (int)gBottomHints.size() * 18;
	for (const auto& l : gBottomHints)
	{
		drawText(gFSmall, l, 14, y, C_DIM);
		y += 18;
	}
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
			else if (k == "video_quality")
			{
				int q = atoi(v.c_str());
				if (q == 360 || q == 480) gQuality = q;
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
	gSbSkip.setMaster(gSbPrefEnabled);
	gSbSkip.setCategoryMask(gSbPrefMask);
	gYt.setHideShorts(gPrefHideShorts);
}
static void sbSaveSettings()
{
	if (gStateDir.empty()) return;
	std::string path = gStateDir + "/settings.conf";
	std::string tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "wb");
	if (!f) { btLog("settings: could not write %s", path.c_str()); return; }
	fprintf(f, "# BananaTube settings (SponsorBlock + Phase 6 feature preferences)\n");
	fprintf(f, "sb_enabled=%d\n", gSbPrefEnabled ? 1 : 0);
	for (int i = 0; i < SB_CAT_COUNT; i++)
		fprintf(f, "sb_cat_%s=%d\n", kSbCatKeys[i], (gSbPrefMask & (1u << i)) ? 1 : 0);
	fprintf(f, "ryd_enabled=%d\ndearrow_enabled=%d\nhide_shorts=%d\nhistory_sync=%d\nvideo_quality=%d\n", gPrefRyd ? 1 : 0,
	        gPrefDeArrow ? 1 : 0, gPrefHideShorts ? 1 : 0, gPrefHistorySync ? 1 : 0, gQuality);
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
		gYt.setHideShorts(gPrefHideShorts);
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
static void settingsTabSet(int tab)
{
	tab = (tab % 4 + 4) % 4;
	if (tab == gSettingsTab) return;
	gSettingsTab = tab;
	if (tab == 2) gAcctSel = 0;
	if (tab == 3)
	{
		gUpdateSel = 0;
		if (gUpdater.state() == UpdateService::State::Idle) gUpdater.check();
	}
	gBottomDirty = true;
	btLog("settings: tab %d", tab);
}
static void sbOpenSettings()
{
	if (gState == ST_SB_SETTINGS) return;
	gDockFocus = -1;
	gSbReturnState = gState;
	gState = ST_SB_SETTINGS;
	gSettingsTab = 0;
	gSbSel = 0;
	gSettingsFeatSel = 0;
	gAcctSel = 0;
	gSbToast.clear();
	gSbToastUntil = 0;
	gBottomDirty = true;
}
static void sbCloseSettings()
{
	if (gState != ST_SB_SETTINGS) return;
	accountCancelIfPending();
	gState = (gSbReturnState == ST_SB_SETTINGS) ? ST_IDLE : gSbReturnState;
	if (!gAuth.signedIn() && (gState == ST_PLAYLIST || gState == ST_HISTORY || gState == ST_SUBS))
		gState = ST_YOU;
	if (gState == ST_LIBRARY)
	{
		gLibTab = 0;
		gLibSel = 0;
		gLibTop = 0;
		if (gAuth.signedIn()) fetchAccountTab(4, false);
	}
	if (gState == ST_HOME && !gHomeLoaded && !gHomeLoading) selectHomeTopic(gHomeTopic, true);
	gDockFocus = -1;
	gBottomDirty = true;
}
static void sbActivateSel()
{
	if (gSbSel == 0) sbToggleMaster();
	else if (gSbSel >= 1 && gSbSel <= SB_CAT_COUNT) sbToggleCat(gSbSel - 1);
	else sbCloseSettings();
}
static void sbMoveSel(int dx, int dy)
{
	if (gSbSel == 0)
	{
		if (dy > 0) gSbSel = 1;
	}
	else
	{
		int idx = gSbSel - 1;
		int r = idx / 2, c = idx % 2;
		if (dx) c = 1 - c;
		if (dy)
		{
			r += dy;
			if (r < 0) { gSbSel = 0; gBottomDirty = true; return; }
			r = std::min(3, r);
		}
		gSbSel = 1 + r * 2 + c;
	}
	gBottomDirty = true;
}
static void featureActivateSel()
{
	if (gSettingsFeatSel >= 0 && gSettingsFeatSel < 4) featureToggle(gSettingsFeatSel);
	else sbCloseSettings();
}
static void featureMoveSel(int dy)
{
	gSettingsFeatSel = std::max(0, std::min(4, gSettingsFeatSel + dy));
	gBottomDirty = true;
}
static void accountCancelIfPending()
{
	GoogleAuthService::Status st = gAuth.status();
	if (st == GoogleAuthService::RequestingCode || st == GoogleAuthService::WaitingForUser ||
	    st == GoogleAuthService::Exchanging)
		gAuth.cancelSignIn();
}
static void accountPrimaryAction()
{
	if (gAuth.signedIn())
	{
		gAuth.signOut();
		gAcctSel = 0;
		return;
	}
	GoogleAuthService::Status st = gAuth.status();
	if (st == GoogleAuthService::RequestingCode || st == GoogleAuthService::WaitingForUser ||
	    st == GoogleAuthService::Exchanging)
		gAuth.cancelSignIn();
	else
		gAuth.startSignIn();
	gAcctSel = 0;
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
static void drawAccountTab()
{
	GoogleAuthService::Status st = gAuth.status();
	bool signedIn = gAuth.signedIn();
	bool pending = st == GoogleAuthService::RequestingCode || st == GoogleAuthService::WaitingForUser ||
	               st == GoogleAuthService::Exchanging;
	if (signedIn)
	{
		drawText(gFMed, "Signed in to Google", 18, 86, C_ACCENT);
		std::string name = gAuth.accountName();
		drawText(gFBig, fitHead(gFBig, name.empty() ? "Google account" : name, 604), 18, 112, C_TEXT);
		drawText(gFSmall, "Home's All feed and You (History, Library) use your signed-in YouTube account.", 18, 148, C_TEXT);
		if (gPrefHistorySync)
			drawText(gFSmall, "Playback progress is saved to your YouTube watch history so Home learns from it.", 18, 168, C_ACCENT);
		else
			drawText(gFSmall, "Watch history sync is OFF in Settings > Features (Home still loads your feed).", 18, 168, C_ACCENT);
		fillRoundBorder(12, 196, 616, 94, 12, C_PANEL2, C_PANEL);
		auto w = wrapText(gFSmall, "Opt-in risk: this is an unofficial client. You can sign out here, or revoke access at "
		                          "myaccount.google.com/security (third-party connections). The refresh token is stored only "
		                          "on this device in account.conf and is never written to logs.", 584);
		for (size_t i = 0; i < w.size() && i < 4; i++) drawText(gFSmall, w[i], 22, 204 + (int)i * 18, C_DIM);
		bool s0 = gAcctSel == 0, s1 = gAcctSel == 1;
		drawButton(180, 304, 280, 44, "Sign out", C_REDBG, s0 ? C_TEXT : C_RED, s0 ? C_ACCENT : C_PANEL2,
		           gFMed, HA_ACCOUNT_PRIMARY);
		drawButton(210, 358, 220, 40, "Back (B)", s1 ? C_ACCENT : C_PANEL2, s1 ? C_DARK : C_TEXT,
		           s1 ? C_ACCENT : C_PANEL2, gFMed, HA_SB_BACK);
		drawSettingsHints();
		return;
	}
	if (pending)
	{
		const char* heading = st == GoogleAuthService::RequestingCode ? "Requesting sign-in code..." : "Sign in on your phone or computer";
		drawText(gFMed, heading, 18, 86, C_ACCENT);
		std::string url = cleanDisplayUrl(gAuth.verificationUrl());
		drawText(gFSmall, "1. Open this page in a browser:", 18, 118, C_DIM);
		drawText(gFMed, url.empty() ? "google.com/device" : url, 32, 136, C_ACCENT);
		drawText(gFSmall, "2. Enter this one-time code:", 18, 170, C_DIM);
		fillRoundBorder(104, 190, 432, 60, 12, C_ACCENT, C_PANEL2);
		std::string code = gAuth.userCode();
		if (code.empty())
		{
			drawTextCentered(gFMed, "Contacting Google...", 320, 208, C_DIM);
		}
		else
		{
			int cw = textWidth(gFTitle, code);
			drawText(gFTitle, code, 320 - cw / 2, 204, C_ACCENT);
		}
		drawText(gFSmall, "3. Approve access for YouTube with your Google account.", 18, 266, C_TEXT);
		drawText(gFSmall, "Waiting for approval... this screen updates automatically (every few seconds).", 18, 286, C_DIM);
		if (!gAuth.error().empty())
			drawText(gFSmall, fitHead(gFSmall, gAuth.error(), 600), 18, 310, C_RED);
		else
			drawText(gFSmall, "Your password is only entered on Google's page, never in BananaTube.", 18, 310, C_ACCENT);
		bool s0 = gAcctSel == 0, s1 = gAcctSel == 1;
		drawButton(190, 336, 260, 42, "Cancel sign-in", s0 ? C_ACCENT : C_PANEL2, s0 ? C_DARK : C_TEXT,
		           s0 ? C_ACCENT : C_PANEL2, gFMed, HA_ACCOUNT_PRIMARY);
		drawButton(190, 388, 260, 38, "Back (B)", s1 ? C_ACCENT : C_PANEL2, s1 ? C_DARK : C_TEXT,
		           s1 ? C_ACCENT : C_PANEL2, gFMed, HA_SB_BACK);
		drawSettingsHints();
		return;
	}
	drawText(gFMed, "Sign in to personalise Home", 18, 86, C_ACCENT);
	drawText(gFSmall, "Use your Google account's YouTube algorithm on Home's All feed and in You.", 18, 118, C_TEXT);
	drawText(gFSmall, "1. BananaTube shows a one-time code.  2. Enter it at google.com/device on your phone.", 18, 138, C_DIM);
	drawText(gFSmall, "3. Approve YouTube. BananaTube never sees or asks for your Google password.", 18, 158, C_DIM);
	fillRoundBorder(12, 182, 616, 100, 12, C_RED, C_REDBG);
	auto w = wrapText(gFSmall, "Opt-in risk: this is an unofficial client; signing in with Google is not sanctioned by "
	                          "YouTube/Google and could risk account restrictions. Only sign in if you accept that risk. "
	                          "You can sign out at any time or revoke access at myaccount.google.com/security.", 584);
	for (size_t i = 0; i < w.size() && i < 5; i++) drawText(gFSmall, w[i], 22, 190 + (int)i * 18, C_TEXT);
	if (!gAuth.error().empty())
		drawText(gFSmall, fitHead(gFSmall, gAuth.error(), 600), 18, 296, C_RED);
	else
		drawText(gFSmall, "Browsing without an account stays available.", 18, 296, C_DIM);
	bool s0 = gAcctSel == 0, s1 = gAcctSel == 1;
	drawButton(160, 320, 320, 46, "Sign in with Google", s0 ? C_ACCENT : C_ACCENT_BG, s0 ? C_DARK : C_ACCENT,
	           s0 ? C_ACCENT : C_PANEL2, gFMed, HA_ACCOUNT_PRIMARY);
	drawButton(210, 380, 220, 40, "Back (B)", s1 ? C_ACCENT : C_PANEL2, s1 ? C_DARK : C_TEXT,
	           s1 ? C_ACCENT : C_PANEL2, gFMed, HA_SB_BACK);
	drawSettingsHints();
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

static void updatePrimaryAction()
{
	UpdateService::State st = gUpdater.state();
	if (st == UpdateService::State::Available || (st == UpdateService::State::Failed && updateCanInstall()))
		gUpdater.download();
	else if (st == UpdateService::State::Ready)
	{
		gExitCode = UpdateService::kRestartCode;
		gQuit = true;
	}
	else if (st == UpdateService::State::Idle || st == UpdateService::State::UpToDate || st == UpdateService::State::Failed)
		gUpdater.check();
	gBottomDirty = true;
}

static void drawUpdateTab()
{
	UpdateService::State st = gUpdater.state();
	std::string avail = gUpdater.availableVersion();
	std::string notes = gUpdater.notes();
	std::string msg = gUpdater.message();
	drawText(gFMed, "Software update", 18, 84, C_ACCENT);
	std::string line = std::string("Installed: v") + BT_VERSION;
	if (!avail.empty()) line += "   Latest: v" + avail;
	drawText(gFSmall, line, 18, 110, C_TEXT);
	fillRoundBorder(12, 134, 616, 96, 12, C_PANEL2, C_PANEL);
	std::string status = "Ready to check for updates";
	SDL_Color sc = C_DIM;
	switch (st)
	{
	case UpdateService::State::Idle: status = "Check GitHub Releases for the latest version."; break;
	case UpdateService::State::Checking: status = "Checking GitHub Releases..."; sc = C_ACCENT; break;
	case UpdateService::State::UpToDate: status = "You have the latest version."; sc = C_TEXT; break;
	case UpdateService::State::Available: status = "Update available"; sc = C_ACCENT; break;
	case UpdateService::State::Downloading: status = "Downloading update..."; sc = C_ACCENT; break;
	case UpdateService::State::Ready: status = "Update downloaded and verified"; sc = C_ACCENT; break;
	case UpdateService::State::Failed: status = msg.empty() ? "Update check failed" : msg; sc = C_RED; break;
	}
	drawText(gFMed, fitHead(gFMed, status, 584), 24, 146, sc);
	if (st == UpdateService::State::Downloading)
	{
		int pct = std::max(0, std::min(100, gUpdater.progress()));
		fillRoundRect(24, 180, 592, 14, 7, C_PANEL2);
		int fw = (int)lround(592.0 * pct / 100.0);
		if (fw > 0) fillRoundRect(24, 180, std::max(14, fw), 14, 7, C_ACCENT);
		char pb[32];
		snprintf(pb, sizeof pb, "%d%%", pct);
		drawTextRight(gFSmall, pb, 616, 198, C_ACCENT);
	}
	else
	{
		std::string sub;
		if (st == UpdateService::State::Available)
			sub = notes.empty() ? "Press Download & install, then Restart & update when it finishes." : notes;
		else if (st == UpdateService::State::UpToDate) sub = "BananaTube checks GitHub Releases and installs updates for you.";
		else if (st == UpdateService::State::Ready) sub = "Press Restart & update and BananaTube will reopen itself.";
		else if (st == UpdateService::State::Checking) sub = "Contacting api.github.com over HTTPS...";
		else if (st == UpdateService::State::Idle) sub = std::string("The latest public release will be compared with v") + BT_VERSION + ".";
		else if (st == UpdateService::State::Failed) sub = "Check Wi-Fi and press Check for updates to try again.";
		auto lines = wrapText(gFSmall, sub, 584);
		for (size_t i = 0; i < lines.size() && i < 2; i++)
			drawText(gFSmall, lines[i], 24, 172 + (int)i * 18, C_DIM);
	}
	bool canInstall = updateCanInstall();
	bool primary = canInstall || st == UpdateService::State::Ready;
	if (gUpdateSel == 1 && !primary) gUpdateSel = 0;
	drawButton(18, 244, 288, 46,
	           st == UpdateService::State::Checking ? "Checking..." :
	           ((st == UpdateService::State::UpToDate || st == UpdateService::State::Available) ? "Check again" : "Check for updates"),
	           C_PANEL2, C_TEXT, gUpdateSel == 0 ? C_ACCENT : C_PANEL2, gFMed, HA_UPDATE_CHECK);
	std::string plabel;
	SDL_Color pbg = C_ACCENT, pfg = C_DARK, pborder = C_ACCENT;
	int paction = HA_UPDATE_INSTALL;
	if (st == UpdateService::State::Ready) { plabel = "Restart & update"; paction = HA_UPDATE_RESTART; }
	else if (st == UpdateService::State::Downloading) { plabel = "Downloading..."; pbg = C_PANEL2; pfg = C_DIM; pborder = C_PANEL2; }
	else if (canInstall) plabel = st == UpdateService::State::Failed ? "Retry download" : "Download & install";
	else { plabel = "No update to install"; pbg = C_PANEL2; pfg = C_DIM; pborder = C_PANEL2; }
	drawButton(322, 244, 300, 46, plabel, pbg, pfg, pborder, gFMed, paction);
	drawText(gFSmall, "Updates come from GitHub Releases and are verified with SHA-256.", 18, 308, C_DIM);
	drawText(gFSmall, "Installing never touches your account, settings, history or cache.", 18, 328, C_DIM);
	drawText(gFSmall, "After Restart & update, BananaTube installs and reopens itself.", 18, 348, C_DIM);
	drawText(gFSmall, "Requires Wi-Fi. Keep the handheld on during the download.", 18, 368, C_DIM);
	drawSettingsHints();
}
static void sbDoUndo()
{
	if (gState != ST_PLAYING) return;
	double target = 0;
	std::string toast;
	if (gSbSkip.undo(target, toast))
	{
		bool ok = gPlayer.seekAbsolute(target);
		sbToastSet(toast, 4000);
		btLog("sb: undo -> seek %.2f ok=%d", target, ok ? 1 : 0);
	}
}
static void drawSBSettings()
{
	gHits.clear();
	drawPlainHeader("Settings", "Saved automatically");
	const char* tabNames[4] = {"SponsorBlock", "Features", "Account", "Updates"};
	for (int i = 0; i < 4; i++)
	{
		bool sel = gSettingsTab == i;
		drawButton(12 + i * 157, 44, 151, 30, tabNames[i], sel ? C_ACCENT : C_PANEL2, sel ? C_DARK : C_TEXT,
		           sel ? C_ACCENT : C_PANEL2, gFMed, HA_SETTINGS_TAB, i);
	}
	if (gSettingsTab == 0)
	{
		drawText(gFSmall, "SponsorBlock skips community segments. Data: sponsor.ajay.app (CC BY-NC-SA 4.0).", 16, 84, C_DIM);
		drawToggleRow(12, 102, 616, 42, "Skip segments", gSbPrefEnabled, gSbSel == 0, HA_SB_MASTER, 0);
		for (int i = 0; i < SB_CAT_COUNT + 1; i++)
		{
			int r = i / 2, c = i % 2;
			int x = 12 + c * 314, y = 152 + r * 46, w = 302, h = 40;
			bool s = gSbSel == i + 1;
			if (i < SB_CAT_COUNT)
			{
				bool on = (gSbPrefMask & (1u << i)) != 0;
				drawToggleRow(x, y, w, h, kSbCatNames[i], on, s, HA_SB_CAT, i);
			}
			else drawButton(x, y, w, h, "Back (B)", s ? C_ACCENT : C_PANEL2, s ? C_DARK : C_TEXT, s ? C_ACCENT : C_PANEL2, gFMed, HA_SB_BACK);
		}
		drawText(gFSmall, "Tip: Sponsor + Self-promotion are the usual ad reads; Intro/Outro/Preview are optional.", 16, 350, C_DIM);
		drawSettingsHints();
	}
	else if (gSettingsTab == 1)
	{
		for (int i = 0; i < 4; i++)
		{
			bool s = gSettingsFeatSel == i;
			bool on = featurePrefVal(i);
			drawToggleRow(12, 84 + i * 48, 616, 42, kFeatureNames[i], on, s, HA_SETTINGS_FEAT, i);
		}
		fillRoundBorder(12, 284, 616, 88, 12, C_PANEL2, C_PANEL);
		drawText(gFSmall, "Return YouTube Dislike: community likes/dislikes/rating in Details and playback Info.", 20, 292, C_DIM);
		drawText(gFSmall, "DeArrow titles: community-voted titles replace originals where available.", 20, 311, C_DIM);
		drawText(gFSmall, "Hide Shorts: filters Shorts out of feeds; OFF shows them as 'Short' cards.", 20, 330, C_DIM);
		drawText(gFSmall, "Save watch history: while signed in, reports playback progress so Home learns.", 20, 349, C_DIM);
		bool sb = gSettingsFeatSel == 4;
		drawButton(210, 388, 220, 40, "Back (B)", sb ? C_ACCENT : C_PANEL2, sb ? C_DARK : C_TEXT, sb ? C_ACCENT : C_PANEL2, gFMed, HA_SB_BACK);
		drawSettingsHints();
	}
	else if (gSettingsTab == 2)
	{
		drawAccountTab();
	}
	else
	{
		drawUpdateTab();
	}
}

static void drawKeyboardGrid(bool searchGo)
{
	auto drawKey = [&](int x, int y, int w, int h, const std::string& label, TTF_Font* font, bool sel,
	                   SDL_Color bg, SDL_Color fg, SDL_Color border) {
		fillRoundBorder(x, y, w, h, 10, sel ? C_ACCENT : border, sel ? C_ACCENT : bg);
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
			std::string label(1, kKbdRows[gKbdLayer][r][c]);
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

static void drawPlayTabs()
{
	const char* names[3] = {"Controls", "Info", "Related"};
	for (int i = 0; i < 3; i++)
	{
		bool sel = gPlayPage == i;
		drawButton(10 + i * 124, 42, 118, 28, names[i], sel ? C_ACCENT : C_PANEL2, sel ? C_DARK : C_TEXT,
		           sel ? C_ACCENT : C_PANEL2, gFSmall, HA_PLAY_PAGE, i);
	}
	char sv[64];
	snprintf(sv, sizeof sv, "%.3gx  Video vol %d%%", gPlayer.speed(), (int)lround(gPlayer.volume()));
	drawTextRight(gFSmall, sv, 630, 48, C_DIM);
}

static void drawQualityMenu()
{
	addHit(0, 0, 640, 480, HA_QUALITY_CLOSE);
	int x = 120, y = 112, w = 400, h = 256;
	fillRoundBorder(x, y, w, h, 18, C_PANEL2, C_PANEL);
	drawText(gFBig, "Video quality", x + 22, y + 14, C_TEXT);
	drawTextRight(gFSmall, "Reloads at the current position", x + w - 22, y + 22, C_DIM);
	struct QOpt { int q; const char* title; const char* sub; };
	const QOpt opts[2] = {{360, "360p", "Faster - saves data and CPU"}, {480, "480p", "Sharper - more CPU and data"}};
	for (int i = 0; i < 2; i++)
	{
		int q = opts[i].q;
		bool cur = gQuality == q;
		bool sel = gQualitySel == i;
		int rx = x + 16, ry = y + 56 + i * 78, rw = w - 32;
		fillRoundBorder(rx, ry, rw, 68, 12, sel ? C_ACCENT : C_PANEL2, sel ? C_PANEL2 : C_PANEL);
		drawText(gFBig, opts[i].title, rx + 16, ry + 10, sel ? C_ACCENT : C_TEXT);
		drawText(gFSmall, opts[i].sub, rx + 86, ry + 16, C_DIM);
		if (cur)
		{
			drawTextRight(gFSmall, "Current", rx + rw - 38, ry + 25, C_ACCENT);
			drawIcon(IC_CHECK, rx + rw - 32, ry + 24, 18, C_ACCENT);
		}
		else drawTextRight(gFSmall, "Tap / A", rx + rw - 16, ry + 25, C_DIM);
		addHit(rx, ry, rw, 68, HA_QUALITY_OPT, q);
	}
	drawTextCentered(gFSmall, "D-pad: choose   A: apply   B: close", 320, y + h - 26, C_DIM);
}

static void drawPlaying()
{
	gHits.clear();
	std::string right = std::to_string(gQuality) + "p";
	if (gPlayer.audioOnly()) right += "  Audio-only";
	else if (!gMediaLoaded) right += "  Loading";
	else if (gPlayer.buffering()) right += "  Buffering";
	else if (gPlayer.paused()) right += "  Paused";
	else right += "  Playing";
	drawPlainHeader("Now playing", right);
	drawPlayTabs();

	long long nowMs = btNowMs();
	if (gPlayPage == PP_CONTROLS)
	{
		std::string title = displayTitleFor(gMedia.videoId, gMedia.title.empty() ? gMedia.videoId : gMedia.title);
		auto tl = wrapText(gFBig, title, 604);
		for (size_t i = 0; i < tl.size() && i < 2; i++)
			drawText(gFBig, tl[i], 14, 74 + (int)i * 21, C_TEXT);
		if (!gMedia.uploader.empty())
			drawText(gFSmall, fitHead(gFSmall, gMedia.uploader, 600), 14, 118, C_DIM);

		double pos = gPlayer.position();
		double dur = gPlayer.duration() > 0 ? gPlayer.duration() : gMedia.duration;
		double frac = dur > 0 ? std::max(0.0, std::min(1.0, pos / dur)) : 0.0;
		int px = 16, py = 140, pw = 608, ph = 12;
		fillRoundRect(px, py, pw, ph, ph / 2, C_PANEL2);
		int fw = (int)lround(pw * frac);
		if (fw > 0) fillRoundRect(px, py, std::max(ph, fw), ph, ph / 2, C_ACCENT);
		addHit(px, py - 8, pw, ph + 30, HA_SEEK_ABS, 0);
		drawText(gFSmall, fmtTime(pos), px, 156, C_TEXT);
		drawTextRight(gFSmall, fmtTime(dur), px + pw, 156, C_DIM);

		if (!gMediaLoaded)
			drawTextCentered(gFBig, "Loading video...", 320, 182, C_ACCENT);
		else if (gPlayer.buffering())
			drawTextCentered(gFBig, "Buffering...", 320, 182, C_ACCENT);
		else if (gPlayer.paused())
			drawTextCentered(gFBig, "Paused", 320, 182, C_ACCENT);

		// row 1: playback controls (6 buttons, at the bottom of the bottom screen)
		const int bw = 97, bh = 52, gap = 6, bx = 14, by = 214;
		std::vector<std::pair<std::string, int>> labels = {
			{"-30s", -30}, {"-10s", -10}, {gPlayer.paused() ? "Play" : "Pause", 0}, {"+10s", 10}, {"+30s", 30}, {"Stop", 0}
		};
		for (int i = 0; i < 6; i++)
		{
			int x = bx + i * (bw + gap);
			if (labels[i].second != 0)
				drawButton(x, by, bw, bh, labels[i].first, C_PANEL2, C_TEXT, C_PANEL2, gFMed, HA_SEEK_REL, labels[i].second);
			else if (i == 2)
			{
				bool paused = gPlayer.paused();
				drawIconLabelButton(x, by, bw, bh, paused ? IC_PLAY : IC_PAUSE, labels[i].first,
				                    paused ? C_ACCENT : C_ACCENT_BG, paused ? C_DARK : C_ACCENT, C_ACCENT,
				                    gFMed, HA_TOGGLE_PAUSE);
			}
			else
				drawIconLabelButton(x, by, bw, bh, IC_STOP, labels[i].first, C_REDBG, C_RED, C_RED, gFMed, HA_STOP);
		}
		// row 2: speed / quality / player volume / audio-only / settings (6 buttons; SponsorBlock lives in Settings)
		const int y2 = 278, h2 = 40, bw2 = bw;
		char sp[32];
		snprintf(sp, sizeof sp, "Speed %.3gx", gPlayer.speed());
		char qlbl[32];
		snprintf(qlbl, sizeof qlbl, "Quality %dp", gQuality);
		drawButton(bx, y2, bw2, h2, sp, C_PANEL2, C_TEXT, C_PANEL2, gFSmall, HA_SPEED);
		drawButton(bx + (bw2 + gap), y2, bw2, h2, qlbl, gQualityMenu ? C_ACCENT : C_PANEL2, gQualityMenu ? C_DARK : C_ACCENT,
		           gQualityMenu ? C_ACCENT : C_PANEL2, gFSmall, HA_QUALITY_OPEN);
		drawButton(bx + 2 * (bw2 + gap), y2, bw2, h2, "Volume -", C_PANEL2, C_TEXT, C_PANEL2, gFSmall, HA_VOL_DOWN);
		drawButton(bx + 3 * (bw2 + gap), y2, bw2, h2, "Volume +", C_PANEL2, C_TEXT, C_PANEL2, gFSmall, HA_VOL_UP);
		bool ao = gPlayer.audioOnly();
		drawButton(bx + 4 * (bw2 + gap), y2, bw2, h2, ao ? "Video" : "Audio only", ao ? C_ACCENT : C_PANEL2,
		           ao ? C_DARK : C_TEXT, ao ? C_ACCENT : C_PANEL2, gFSmall, HA_AUDIO_ONLY);
		drawButton(bx + 5 * (bw2 + gap), y2, bw2, h2, "Settings", C_PANEL2, C_TEXT, C_PANEL2, gFSmall, HA_SB_SETTINGS);

		if (!gNotice.empty())
			drawTextCentered(gFMed, fitHead(gFMed, gNotice, 604), 320, 330, C_ACCENT);
		if (!gSbToast.empty() && nowMs < gSbToastUntil)
			drawTextCentered(gFMed, fitHead(gFMed, gSbToast, 604), 320, gNotice.empty() ? 330 : 354, C_ACCENT);
		drawVideoVolumeIndicator(nowMs);
		drawHints({
			"A: pause   B: stop   Left/Right: -10/+10s   L2/R2: -30/+30s   Y: quality",
			"X: undo skip   L: audio-only   R: switch tab   L3: settings   SELECT: quit"
		});
		if (gQualityMenu) drawQualityMenu();
	}
	else if (gPlayPage == PP_INFO)
	{
		std::string vid = gPlayDetails.videoId.empty() ? gMedia.videoId : gPlayDetails.videoId;
		std::string origTitle = gPlayDetails.title.empty() ? (gMedia.title.empty() ? gMedia.videoId : gMedia.title) : gPlayDetails.title;
		std::string title = displayTitleFor(vid, origTitle);
		auto tl = wrapText(gFBig, title, 604);
		for (size_t i = 0; i < tl.size() && i < 2; i++)
			drawText(gFBig, tl[i], 14, 72 + (int)i * 21, C_TEXT);
		std::string ch = gPlayDetails.channel.empty() ? gMedia.uploader : gPlayDetails.channel;
		if (ch.empty()) ch = "Unknown channel";
		drawText(gFMed, fitHead(gFMed, ch, 340), 14, 116, C_ACCENT);
		std::string meta;
		if (!gPlayDetails.views.empty()) meta += gPlayDetails.views;
		if (!gPlayDetails.published.empty()) meta += (meta.empty() ? "" : " - ") + gPlayDetails.published;
		if (!meta.empty()) drawTextRight(gFSmall, fitHead(gFSmall, meta, 330), 624, 119, C_DIM);
		std::string rl = rydLineFor(vid);
		bool de = gPrefDeArrow && !gExtras.deTitle(vid).empty();
		if (!rl.empty()) drawText(gFSmall, fitHead(gFSmall, rl, de ? 450 : 604), 14, 138, C_DIM);
		if (de) drawTextRight(gFSmall, "DeArrow title", 624, 138, C_ACCENT);
		fillRoundBorder(10, 158, 620, 264, 12, C_PANEL2, C_PANEL);
		addHit(10, 158, 620, 264, HA_INFO_DRAG, 0);
		std::string desc = gPlayDetails.description;
		if (desc.empty() && (gPlayDetailsReq != 0 || gPlayDetails.videoId.empty()))
			drawTextCentered(gFMed, "Loading video info...", 320, 288, C_ACCENT);
		else if (desc.empty())
		{
			drawTextCentered(gFSmall, "No description available.", 320, 292, C_DIM);
			gPlayInfoMaxScroll = 0;
			gPlayInfoScroll = 0;
		}
		else
		{
			auto lines = wrapText(gFSmall, desc, 592);
			int vis = 13;
			gPlayInfoMaxScroll = std::max(0, (int)lines.size() - vis);
			gPlayInfoScroll = std::max(0, std::min(gPlayInfoMaxScroll, gPlayInfoScroll));
			for (int i = 0; i < vis && gPlayInfoScroll + i < (int)lines.size(); i++)
				drawText(gFSmall, lines[gPlayInfoScroll + i], 20, 166 + i * 18, C_TEXT);
			if (gPlayInfoMaxScroll > 0)
				drawTextRight(gFSmall, "Up/Down scroll", 618, 400, C_DIM);
		}
		drawHints({
			"A: pause   Up/Down: scroll   Left/Right/R: switch tab   B: controls",
			"Y: quality   X: undo skip   L: audio-only   L3: settings   SELECT: quit"
		});
	}
	else // PP_RELATED
	{
		if (gPlayDetails.related.empty())
		{
			addHit(CARD_X, 76, CARD_W, REL_VISIBLE * CARD_PITCH, HA_LIST_DRAG, 0);
			drawTextCentered(gFMed, gPlayDetails.videoId.empty() ? "Loading related videos..." : "No related videos", 320, 228,
			                 gPlayDetails.videoId.empty() ? C_ACCENT : C_DIM);
		}
		else
		{
			drawCardList(gPlayDetails.related, gPlayRelSel, gPlayRelTop, 76, REL_VISIBLE);
		}
		drawHints({
			"D-pad: select   A: details   B: controls   Left/Right/R: switch tab",
			"Y: quality   X: undo skip   L: audio-only   L3: settings   SELECT: quit"
		});
	}
}

// ======================= Phase 5 browsing UI / actions =======================

static bool isBrowsingState(AppState s)
{
	return s == ST_HOME || s == ST_SEARCH_INPUT || s == ST_SEARCH || s == ST_DETAILS || s == ST_CHANNEL ||
	       s == ST_SUBS || s == ST_YOU || s == ST_HISTORY || s == ST_LIBRARY || s == ST_PLAYLIST;
}
static bool isListState(AppState s)
{
	return s == ST_HOME || s == ST_SEARCH || s == ST_CHANNEL || s == ST_SUBS || s == ST_YOU ||
	       s == ST_HISTORY || s == ST_LIBRARY || s == ST_PLAYLIST;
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
	btLog("library: %s added %s (count=%zu)", liked ? "liked" : "saved", id.c_str(), vec.size());
	gBottomDirty = true;
}

static void toggleLikeCurrent()
{
	if (gState != ST_PLAYING || !btValidVideoId(gMedia.videoId)) return;
	std::string title = gPlayDetails.title.empty() ? gMedia.title : gPlayDetails.title;
	std::string ch = gPlayDetails.channel.empty() ? gMedia.uploader : gPlayDetails.channel;
	double d = gPlayer.duration() > 0 ? gPlayer.duration() : gMedia.duration;
	toggleLibraryItem(true, gMedia.videoId, title, ch, d > 0 ? fmtTime(d) : "");
}
static void toggleSaveCurrent()
{
	if (gState != ST_PLAYING || !btValidVideoId(gMedia.videoId)) return;
	std::string title = gPlayDetails.title.empty() ? gMedia.title : gPlayDetails.title;
	std::string ch = gPlayDetails.channel.empty() ? gMedia.uploader : gPlayDetails.channel;
	double d = gPlayer.duration() > 0 ? gPlayer.duration() : gMedia.duration;
	toggleLibraryItem(false, gMedia.videoId, title, ch, d > 0 ? fmtTime(d) : "");
}
static void toggleLibraryFromDetails(bool liked)
{
	if (gState != ST_DETAILS || !btValidVideoId(gDetailItem.videoId)) return;
	std::string title = gDetails.title.empty() ? gDetailItem.title : gDetails.title;
	std::string ch = gDetails.channel.empty() ? gDetailItem.channel : gDetails.channel;
	std::string dur = gDetailItem.duration;
	if (dur.empty() && gCurrentVideoId == gDetailItem.videoId && gPlayer.duration() > 0) dur = fmtTime(gPlayer.duration());
	toggleLibraryItem(liked, gDetailItem.videoId, title, ch, dur);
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
	if (gPrefDeArrow && btValidVideoId(id))
	{
		std::string t = gExtras.deTitle(id);
		if (!t.empty()) return t;
	}
	return original;
}
static std::string rydLineFor(const std::string& id)
{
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

static void toggleAudioOnly()
{
	if (gState != ST_PLAYING) return;
	bool want = !gPlayer.audioOnly();
	if (!gPlayer.setAudioOnly(want)) return;
	gTopArtShown = want ? "#audioonly" : "#video";
	if (want)
	{
		clearTopScreen();
		gTopChromeKey.clear();
		gTopOverlayDirty = true;
		sbToastSet("Audio-only mode ON - video decode off; L or Video button restores", 3500);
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
	if (gAuth.signedIn())
	{
		int si = gHomeTopic - 1;
		if (si >= 0 && si < (int)gHomePage.sections.size()) return gHomePage.sections[si].items;
	}
	return gHomePage.items;
}
static int homeTabCount()
{
	if (gAuth.signedIn()) return 1 + (int)gHomePage.sections.size();
	return HOME_TOPIC_COUNT;
}
static std::string homeTabName(int idx)
{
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
	if (!gAuth.signedIn() && gHomeTopic >= 0 && gHomeTopic < HOME_TOPIC_COUNT && kHomeTopics[gHomeTopic].query == nullptr)
	{
		gHomePage = YtPage{};
		gHomePage.items = gHistory;
		gHomeSel = std::max(0, std::min(gHomeSel, (int)gHomePage.items.size() - 1));
		gHomeTop = 0;
		gHomeLoaded = true;
		gHomeLoading = false;
		gBottomDirty = true;
	}
}

static void reloadHomeFeed()
{
	if (!gAuth.signedIn()) { selectHomeTopic(gHomeTopic, true); return; }
	gHomeTopic = 0;
	gHomeSel = 0;
	gHomeTop = 0;
	gHomeError.clear();
	gHomePage = YtPage{};
	gHomeLoaded = false;
	gHomeLoading = true;
	gHomeAppending = false;
	gHomeReq = gYt.homeFeed();
	btLog("ui: home All loading (signed in)");
	gBottomDirty = true;
}

static void selectHomeTopic(int idx, bool force)
{
	int n = homeTabCount();
	idx = std::max(0, std::min(n - 1, idx));
	if (!force && idx == gHomeTopic && (gHomeLoaded || gHomeLoading)) return;
	gHomeTopic = idx;
	gHomeSel = 0;
	gHomeTop = 0;
	gHomeError.clear();
	if (gAuth.signedIn())
	{
		if (idx == 0)
		{
			gHomePage = YtPage{};
			gHomeLoaded = false;
			gHomeLoading = true;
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
		gHomePage.items = gHistory;
		btLog("ui: home topic %s (%zu local items)", homeTabName(idx).c_str(), gHomePage.items.size());
	}
	else
	{
		gHomePage = YtPage{};
		gHomeLoaded = false;
		gHomeLoading = true;
		gHomeReq = gYt.search(kHomeTopics[idx].query, "");
		btLog("ui: home topic %s loading (query='%s')", homeTabName(idx).c_str(), kHomeTopics[idx].query);
	}
	gBottomDirty = true;
}

static void onAuthChanged()
{
	bool s = gAuth.signedIn();
	gWatch.cancel();
	gSubs = AccountListState{};
	gHist = AccountListState{};
	gPlaylists = AccountListState{};
	gPlaylistItems = AccountListState{};
	gPlaylistBrowseId.clear();
	gPlaylistTitle.clear();
	gPlaylistSel = 0;
	gPlaylistTop = 0;
	gSubsSel = gSubsTop = gHistSel = gHistTop = 0;
	gDockFocus = -1;
	gYouSel = 0;
	gLibTab = 0;
	gLibSel = 0;
	gLibTop = 0;
	if (!s)
	{
		if (gState == ST_PLAYLIST || gState == ST_HISTORY || gState == ST_SUBS) gState = ST_YOU;
		if (gState == ST_SB_SETTINGS && (gSbReturnState == ST_PLAYLIST || gSbReturnState == ST_HISTORY || gSbReturnState == ST_SUBS))
			gSbReturnState = ST_YOU;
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
	gHomeTop = 0;
	gHomeChipStart = 0;
	if (gState == ST_HOME || (gState == ST_SB_SETTINGS && gSbReturnState == ST_HOME))
		selectHomeTopic(0, true);
	btLog("auth: signed %s; Home switched to %s", s ? "in" : "out", s ? "All (personalised)" : "All (trending)");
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
	if (gState == ST_HOME)
	{
		gNavStack.clear();
		if (!gHomeLoaded && !gHomeLoading) selectHomeTopic(gHomeTopic, true);
		else if (!gAuth.signedIn() && gHomeTopic == HOME_TOPIC_COUNT - 1) refreshRecentTopic();
	}
	if (!gAuth.signedIn() && (gState == ST_HISTORY || gState == ST_SUBS || gState == ST_PLAYLIST)) gState = ST_YOU;
	btLog("ui: back -> state=%d (stack=%zu)", (int)gState, gNavStack.size());
	gBottomDirty = true;
}

static void goHome()
{
	gDockFocus = -1;
	gNavStack.clear();
	gState = ST_HOME;
	if (!gHomeLoaded && !gHomeLoading) selectHomeTopic(gHomeTopic, true);
	else if (!gAuth.signedIn() && gHomeTopic == HOME_TOPIC_COUNT - 1) refreshRecentTopic();
	gBottomDirty = true;
}

static void openSearchInput()
{
	if (gState == ST_SEARCH_INPUT) return;
	if (!isBrowsingState(gState)) return;
	gDockFocus = -1;
	navPush(gState);
	gState = ST_SEARCH_INPUT;
	gSearchInput = gSearchQuery;
	gSelKey = 0;
	gKbdLayer = 0;
	gNotice.clear();
	gBottomDirty = true;
}

static void openSubscriptions()
{
	if (!gAuth.signedIn()) return;
	if (gState == ST_SUBS) { fetchAccountTab(2, true); return; }
	if (!isBrowsingState(gState)) return;
	gDockFocus = -1;
	gNavStack.clear();
	gState = ST_SUBS;
	gSubsSel = 0;
	gSubsTop = 0;
	gBottomDirty = true;
	btLog("ui: subscriptions open");
	fetchAccountTab(2, false);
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
	gBottomDirty = true;
	btLog("ui: you open signed_in=%d", gAuth.signedIn() ? 1 : 0);
}
static void openHistory()
{
	if (!gAuth.signedIn() || !isBrowsingState(gState)) return;
	gDockFocus = -1;
	if (gState != ST_HISTORY)
	{
		navPush(gState);
		gState = ST_HISTORY;
		gHistSel = 0;
		gHistTop = 0;
	}
	gBottomDirty = true;
	btLog("ui: history open");
	fetchAccountTab(3, true);
}
static void openLibrary()
{
	if (gState == ST_LIBRARY) return;
	if (!isBrowsingState(gState)) return;
	gDockFocus = -1;
	navPush(gState);
	gState = ST_LIBRARY;
	gLibTab = 0;
	gLibSel = 0;
	gLibTop = 0;
	gBottomDirty = true;
	btLog("ui: library open signed_in=%d tab=%s", gAuth.signedIn() ? 1 : 0, libraryTabName(gLibTab));
	if (gAuth.signedIn()) fetchAccountTab(4, false);
}

static void searchAppend()
{
	if (gSearchPage.continuation.empty() || gSearchLoading || gSearchAppending) return;
	gSearchAppending = true;
	gSearchContReq = gYt.search(gSearchQuery, gSearchPage.continuation);
	btLog("ui: search loading next page (query_len=%zu)", gSearchQuery.size());
	gBottomDirty = true;
}

static void submitSearch()
{
	gDockFocus = -1;
	std::string q = gSearchInput;
	btTrim(q);
	if (q.empty()) { gNotice = "Enter a search query or YouTube URL/ID"; gBottomDirty = true; return; }
	std::string canon, id, err;
	if (btNormalizeYouTubeUrl(q, canon, id, err))
	{
		if (!gNavStack.empty() && gNavStack.back() == ST_SEARCH) gNavStack.pop_back();
		YtItem it;
		it.videoId = id;
		it.title = id;
		openDetails(it, ST_HOME);
		return;
	}
	if (gState == ST_SEARCH_INPUT && !gNavStack.empty() && gNavStack.back() == ST_SEARCH) gNavStack.pop_back();
	gSearchQuery = q;
	gSearchInput = q;
	gState = ST_SEARCH;
	gSearchSel = 0;
	gSearchTop = 0;
	gSearchError.clear();
	gSearchPage = YtPage{};
	gSearchLoaded = false;
	gSearchLoading = true;
	gSearchAppending = false;
	gSearchReq = gYt.search(q, "");
	btLog("ui: search (query_len=%zu)", q.size());
	gBottomDirty = true;
}

static void openDetails(const YtItem& it, AppState from)
{
	if (!btValidVideoId(it.videoId)) return;
	gDockFocus = -1;
	navPush(from);
	gDetailItem = it;
	gDetailsReturnState = from;
	gDetails = YtDetails{};
	gDetails.videoId = it.videoId;
	gDetails.title = it.title.empty() ? it.videoId : it.title;
	gDetails.channel = it.channel;
	gDetails.channelId = it.channelId;
	gDetails.views = it.views;
	gDetails.published = it.published;
	gDetailsLoading = true;
	gDetailsLoaded = false;
	gDetailsError.clear();
	gDetailsScroll = 0;
	gDetailsMaxScroll = 0;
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
	gDetailsReq = gYt.videoDetails(gDetailItem.videoId);
	btLog("ui: details refresh %s", gDetailItem.videoId.c_str());
	gBottomDirty = true;
}

static void channelReload()
{
	if (gChannelShownId.empty()) return;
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
	if (channelId.size() < 10) return;
	gDockFocus = -1;
	navPush(from);
	gChannelShownId = channelId;
	gChannelReturnState = from;
	gChannel = YtChannel{};
	gChannel.channelId = channelId;
	gChannel.title = fallbackTitle.empty() ? channelId : fallbackTitle;
	gChannelSel = 0;
	gChannelTop = 0;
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
	if (browseId.empty()) return;
	gDockFocus = -1;
	navPush(gState);
	gState = ST_PLAYLIST;
	gPlaylistBrowseId = browseId;
	gPlaylistTitle = title.empty() ? browseId : title;
	gPlaylistSel = 0;
	gPlaylistTop = 0;
	gPlaylistItems = AccountListState{};
	gPlaylistItems.loading = true;
	gPlaylistItems.req = gYt.accountBrowse(browseId);
	btLog("ui: playlist open %s '%s'", browseId.c_str(), gPlaylistTitle.c_str());
	gBottomDirty = true;
}

static void playVideoById(const std::string& videoId, AppState returnState, double startSec)
{
	if (!btValidVideoId(videoId)) return;
	gPlaybackReturn = returnState;
	gResumeSeconds = (std::isfinite(startSec) && startSec > 0) ? startSec : 0;
	gUrlText = "https://www.youtube.com/watch?v=" + videoId;
	gPlayPage = PP_CONTROLS;
	gPlayInfoScroll = 0;
	gPlayRelSel = 0;
	gPlayRelTop = 0;
	triggerPlay();
}

static void playVideoFromDetails()
{
	if (!btValidVideoId(gDetailItem.videoId)) return;
	gPlaybackReturn = ST_DETAILS;
	gResumeSeconds = (std::isfinite(gDetailItem.resumeSeconds) && gDetailItem.resumeSeconds > 0) ? gDetailItem.resumeSeconds : 0;
	gUrlText = "https://www.youtube.com/watch?v=" + gDetailItem.videoId;
	gPlayPage = PP_CONTROLS;
	gPlayInfoScroll = 0;
	gPlayRelSel = 0;
	gPlayRelTop = 0;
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
	static const double speeds[] = {0.75, 1.0, 1.25, 1.5, 2.0};
	double next = speeds[0];
	for (double s : speeds)
		if (s > gPlayer.speed() + 0.01) { next = s; break; }
	gPlayer.setSpeed(next);
	char b[48];
	snprintf(b, sizeof b, "Speed: %.3gx", next);
	sbToastSet(b, 2000);
	btLog("player: speed %.2f", next);
}

static void playPageSet(int p)
{
	p = std::max(0, std::min(2, p));
	if (p == gPlayPage) return;
	gPlayPage = p;
	if (p == PP_INFO) gPlayInfoScroll = 0;
	if (p == PP_RELATED) { gPlayRelSel = 0; gPlayRelTop = 0; }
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
				gHomePage = gYt.page();
				gHomeLoaded = true;
				gHomeError.clear();
				int maxTab = std::max(0, (int)gHomePage.sections.size());
				if (gHomeTopic > maxTab) gHomeTopic = 0;
				gHomeSel = std::max(0, std::min(gHomeSel, (int)homeItems().size() - 1));
				gHomeTop = 0;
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
				gHomeLoaded = false;
				btLog("ui: home failed: %s", err.c_str());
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
					st.page = p;
					if (st.page.items.size() >= MAX_LIST_ITEMS) st.page.continuation.clear();
					st.error.clear();
					if (resetSel) { gPlaylistSel = 0; gPlaylistTop = 0; }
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
					size_t added = appendUniqueItems(st.page.items, p.items);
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
		handle(gHist, "history", false);
		handle(gPlaylists, "library playlists", false);
		handle(gPlaylistItems, "playlist items", true);
		if (!handled) return;
		if (!gSubs.page.items.empty())
		{
			gSubsSel = std::max(0, std::min(gSubsSel, (int)gSubs.page.items.size() - 1));
			clampListTop(gSubsTop, gSubsSel, (int)gSubs.page.items.size(), LIB_VISIBLE);
		}
		if (!gHist.page.items.empty())
		{
			gHistSel = std::max(0, std::min(gHistSel, (int)gHist.page.items.size() - 1));
			clampListTop(gHistTop, gHistSel, (int)gHist.page.items.size(), LIB_VISIBLE);
		}
		if (!gPlaylists.page.items.empty())
		{
			gLibSel = std::max(0, std::min(gLibSel, (int)gPlaylists.page.items.size() - 1));
			clampListTop(gLibTop, gLibSel, (int)gPlaylists.page.items.size(), LIB_VISIBLE);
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
				if (append)
				{
					for (auto& it : p.items)
					{
						bool dup = false;
						for (const auto& ex : gSearchPage.items) if (ex.videoId == it.videoId && ex.channelId == it.channelId) { dup = true; break; }
						if (!dup) gSearchPage.items.push_back(it);
					}
					gSearchPage.continuation = p.continuation;
				}
				else gSearchPage = p;
				gSearchLoaded = true;
				gSearchError.clear();
				btLog("ui: search loaded %zu items (total=%zu, append=%d)", p.items.size(), gSearchPage.items.size(), append ? 1 : 0);
				if (!append && gAutoMore && !gSearchPage.continuation.empty())
				{
					gAutoMore = false;
					gSearchSel = std::max(0, (int)gSearchPage.items.size() - 1);
					gSearchTop = std::max(0, std::min(std::max(0, (int)gSearchPage.items.size() - HOME_VISIBLE),
					                                  gSearchSel - HOME_VISIBLE + 1));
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
		if (id == gDetailsReq)
		{
			gDetailsLoading = false;
			gDetailsLoaded = true;
			gDetailsReq = 0;
			if (ok)
			{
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
				btLog("ui: details failed for %s: %s", d.videoId.c_str(), err.c_str());
			}
		}
		if (id == gPlayDetailsReq)
		{
			gPlayDetailsReq = 0;
			if (ok)
			{
				gPlayDetails = d;
				btLog("ui: playback details loaded %s (related=%zu)", d.videoId.c_str(), d.related.size());
			}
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
				if (gChannel.items.size() >= MAX_LIST_ITEMS) gChannel.continuation.clear();
				gChannelError.clear();
				gChannelSel = std::max(0, std::min(gChannelSel, (int)gChannel.items.size() - 1));
				gChannelTop = 0;
				btLog("ui: channel loaded items=%zu", gChannel.items.size());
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

static void settleStaleMoreRequests()
{
	if (gYt.status() == YouTubeService::Fetching) return;
	uint64_t rid = gYt.resultId();
	auto settle = [&](AccountListState& st) {
		if (st.loadingMore && st.contReq != 0 && rid != st.contReq)
		{
			st.loadingMore = false;
			st.contReq = 0;
		}
	};
	settle(gSubs);
	settle(gHist);
	settle(gPlaylists);
	settle(gPlaylistItems);
	if (gChannelAppending && gChannelContReq != 0 && rid != gChannelContReq)
	{
		gChannelAppending = false;
		gChannelContReq = 0;
	}
}

static void refreshBrowsePoll()
{
	gThumbs.poll(gRen);
	if (gThumbs.version() != gThumbsSeenVersion)
	{
		gThumbsSeenVersion = gThumbs.version();
		gBottomDirty = true;
	}
	uint64_t v = gYt.version();
	if (v != gYtSeenVersion)
	{
		gYtSeenVersion = v;
		dispatchYtResult();
		settleStaleMoreRequests();
	}
	if (gExtras.version() != gExtrasSeenVersion)
	{
		gExtrasSeenVersion = gExtras.version();
		gBottomDirty = true;
	}
	if (!gPrefRyd && !gPrefDeArrow) gExtrasReqId.clear();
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

static const std::vector<YtItem>& activeLibrary()
{
	if (gAuth.signedIn()) return gPlaylists.page.items;
	return gLibTab == 1 ? gSaved : gLiked;
}

static void selectLibraryTab(int tab)
{
	if (gAuth.signedIn()) return; // signed-in Library is the playlists list (no local Liked/Saved tabs)
	tab = (tab % 2 + 2) % 2;
	if (tab == gLibTab) return;
	gLibTab = tab;
	gLibSel = 0;
	gLibTop = 0;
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
		if (gSubsSel >= 0 && gSubsSel < (int)gSubs.page.items.size() && !gSubs.page.items[gSubsSel].isPlaylist)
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
	gThumbs.ensureBig(id);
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

static void moveActiveSel(int dy)
{
	if (dy == 0) return;
	if (gState == ST_HOME)
	{
		const auto& items = homeItems();
		if (items.empty()) return;
		gHomeSel = std::max(0, std::min((int)items.size() - 1, gHomeSel + dy));
		clampListTop(gHomeTop, gHomeSel, (int)items.size(), HOME_VISIBLE);
		gBottomDirty = true;
	}
	else if (gState == ST_SEARCH)
	{
		if (gSearchPage.items.empty()) return;
		gSearchSel = std::max(0, std::min((int)gSearchPage.items.size() - 1, gSearchSel + dy));
		clampListTop(gSearchTop, gSearchSel, (int)gSearchPage.items.size(), HOME_VISIBLE);
		if (gSearchSel >= (int)gSearchPage.items.size() - 3) searchAppend();
		gBottomDirty = true;
	}
	else if (gState == ST_CHANNEL)
	{
		if (gChannel.items.empty()) return;
		gChannelSel = std::max(0, std::min((int)gChannel.items.size() - 1, gChannelSel + dy));
		clampListTop(gChannelTop, gChannelSel, (int)gChannel.items.size(), CHANNEL_VISIBLE);
		gBottomDirty = true;
	}
	else if (gState == ST_SUBS)
	{
		if (gSubs.page.items.empty()) return;
		gSubsSel = std::max(0, std::min((int)gSubs.page.items.size() - 1, gSubsSel + dy));
		clampListTop(gSubsTop, gSubsSel, (int)gSubs.page.items.size(), LIB_VISIBLE);
		gBottomDirty = true;
	}
	else if (gState == ST_HISTORY)
	{
		if (gHist.page.items.empty()) return;
		gHistSel = std::max(0, std::min((int)gHist.page.items.size() - 1, gHistSel + dy));
		clampListTop(gHistTop, gHistSel, (int)gHist.page.items.size(), LIB_VISIBLE);
		gBottomDirty = true;
	}
	else if (gState == ST_YOU)
	{
		int n = gAuth.signedIn() ? 3 : 2;
		gYouSel = std::max(0, std::min(n - 1, gYouSel + dy));
		gBottomDirty = true;
	}
	else if (gState == ST_LIBRARY)
	{
		const auto& vec = activeLibrary();
		if (vec.empty()) return;
		gLibSel = std::max(0, std::min((int)vec.size() - 1, gLibSel + dy));
		clampListTop(gLibTop, gLibSel, (int)vec.size(), LIB_VISIBLE);
		gBottomDirty = true;
	}
	else if (gState == ST_PLAYLIST)
	{
		const auto& vec = gPlaylistItems.page.items;
		if (vec.empty()) return;
		gPlaylistSel = std::max(0, std::min((int)vec.size() - 1, gPlaylistSel + dy));
		clampListTop(gPlaylistTop, gPlaylistSel, (int)vec.size(), PLAYLIST_VISIBLE);
		gBottomDirty = true;
	}
	else if (gState == ST_PLAYING && gPlayPage == PP_RELATED)
	{
		if (gPlayDetails.related.empty()) return;
		gPlayRelSel = std::max(0, std::min((int)gPlayDetails.related.size() - 1, gPlayRelSel + dy));
		clampListTop(gPlayRelTop, gPlayRelSel, (int)gPlayDetails.related.size(), REL_VISIBLE);
		gBottomDirty = true;
	}
	else if (gState == ST_PLAYING && gPlayPage == PP_INFO)
	{
		gPlayInfoScroll = std::max(0, std::min(gPlayInfoMaxScroll, gPlayInfoScroll + dy));
		gBottomDirty = true;
	}
	else if (gState == ST_DETAILS)
	{
		gDetailsScroll = std::max(0, std::min(gDetailsMaxScroll, gDetailsScroll + dy));
		gBottomDirty = true;
	}
}

static void scrollActive(int steps)
{
	if (steps == 0) return;
	if (gState == ST_HOME)
	{
		const auto& items = homeItems();
		int maxTop = std::max(0, (int)items.size() - HOME_VISIBLE);
		gHomeTop = std::max(0, std::min(maxTop, gHomeTop + steps));
		if (!items.empty())
			gHomeSel = std::max(gHomeTop, std::min(gHomeTop + HOME_VISIBLE - 1, gHomeSel));
		gBottomDirty = true;
	}
	else if (gState == ST_SEARCH)
	{
		int maxTop = std::max(0, (int)gSearchPage.items.size() - HOME_VISIBLE);
		gSearchTop = std::max(0, std::min(maxTop, gSearchTop + steps));
		if (!gSearchPage.items.empty())
			gSearchSel = std::max(gSearchTop, std::min(gSearchTop + HOME_VISIBLE - 1, gSearchSel));
		if (gSearchTop + HOME_VISIBLE >= (int)gSearchPage.items.size() - 2) searchAppend();
		gBottomDirty = true;
	}
	else if (gState == ST_CHANNEL)
	{
		int maxTop = std::max(0, (int)gChannel.items.size() - CHANNEL_VISIBLE);
		gChannelTop = std::max(0, std::min(maxTop, gChannelTop + steps));
		if (!gChannel.items.empty())
			gChannelSel = std::max(gChannelTop, std::min(gChannelTop + CHANNEL_VISIBLE - 1, gChannelSel));
		gBottomDirty = true;
	}
	else if (gState == ST_SUBS || gState == ST_HISTORY)
	{
		auto& st = gState == ST_SUBS ? gSubs : gHist;
		int& sel = gState == ST_SUBS ? gSubsSel : gHistSel;
		int& top = gState == ST_SUBS ? gSubsTop : gHistTop;
		int maxTop = std::max(0, (int)st.page.items.size() - LIB_VISIBLE);
		top = std::max(0, std::min(maxTop, top + steps));
		if (!st.page.items.empty()) sel = std::max(top, std::min(top + LIB_VISIBLE - 1, sel));
		gBottomDirty = true;
	}
	else if (gState == ST_LIBRARY)
	{
		const auto& vec = activeLibrary();
		int maxTop = std::max(0, (int)vec.size() - LIB_VISIBLE);
		gLibTop = std::max(0, std::min(maxTop, gLibTop + steps));
		if (!vec.empty()) gLibSel = std::max(gLibTop, std::min(gLibTop + LIB_VISIBLE - 1, gLibSel));
		gBottomDirty = true;
	}
	else if (gState == ST_PLAYLIST)
	{
		const auto& vec = gPlaylistItems.page.items;
		int maxTop = std::max(0, (int)vec.size() - PLAYLIST_VISIBLE);
		gPlaylistTop = std::max(0, std::min(maxTop, gPlaylistTop + steps));
		if (!vec.empty()) gPlaylistSel = std::max(gPlaylistTop, std::min(gPlaylistTop + PLAYLIST_VISIBLE - 1, gPlaylistSel));
		gBottomDirty = true;
	}
	else if (gState == ST_PLAYING && gPlayPage == PP_RELATED)
	{
		int maxTop = std::max(0, (int)gPlayDetails.related.size() - REL_VISIBLE);
		gPlayRelTop = std::max(0, std::min(maxTop, gPlayRelTop + steps));
		if (!gPlayDetails.related.empty())
			gPlayRelSel = std::max(gPlayRelTop, std::min(gPlayRelTop + REL_VISIBLE - 1, gPlayRelSel));
		gBottomDirty = true;
	}
	else if (gState == ST_PLAYING && gPlayPage == PP_INFO)
	{
		gPlayInfoScroll = std::max(0, std::min(gPlayInfoMaxScroll, gPlayInfoScroll + steps));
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
	bool s = gAuth.signedIn();
	int n = s ? 3 : 2;
	gYouSel = std::max(0, std::min(n - 1, gYouSel));
	if (s)
	{
		if (gYouSel == 0) openHistory();
		else if (gYouSel == 1) openLibrary();
		else sbOpenSettings();
	}
	else
	{
		if (gYouSel == 0) openLibrary();
		else sbOpenSettings();
	}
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
		if (gSubsSel < 0 || gSubsSel >= (int)gSubs.page.items.size()) return;
		const auto& it = gSubs.page.items[gSubsSel];
		if (it.isPlaylist) openPlaylist(it.playlistId, it.title);
		else openDetails(it, ST_SUBS);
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
	else if (gState == ST_PLAYING && gPlayPage == PP_RELATED)
	{
		if (gPlayRelSel < 0 || gPlayRelSel >= (int)gPlayDetails.related.size()) return;
		YtItem it = gPlayDetails.related[gPlayRelSel];
		btLog("ui: open related %s", it.videoId.c_str());
		gPlayer.stop();
		clearTopScreen();
		gMediaLoaded = false;
		gPlayPage = PP_CONTROLS;
		openDetails(it, ST_HOME);
	}
}

// ---------- shared card drawing ----------
static void drawCard(const YtItem& it, int x, int y, int w, bool selected)
{
	SDL_Color bg = selected ? C_PANEL2 : C_PANEL;
	fillRoundBorder(x, y, w, CARD_H, 12, selected ? C_ACCENT : C_PANEL2, bg);
	int tx = x + 4, ty = y + 4, tw = 96, th = 54;
	fillRoundRect(tx, ty, tw, th, 8, C_BG);
	if (!it.isChannel && !it.isPlaylist && btValidVideoId(it.videoId))
	{
		gThumbs.ensureSmall(it.videoId);
		SDL_Texture* tex = gThumbs.smallTexture(it.videoId, gRen);
		if (tex) drawRoundedTexture(tex, tx, ty, tw, th, 8, bg);
		else drawTextCentered(gFSmall, "thumb", tx + tw / 2, ty + 19, C_DIM);
	}
	else
	{
		drawIcon(it.isPlaylist ? IC_LIBRARY : IC_YOU, tx + tw / 2 - 15, ty + th / 2 - 15, 30,
		         it.isPlaylist ? C_ACCENT : C_DIM);
	}
	int bx = x + 108, bw = w - 118;
	std::string title = it.title.empty() ? (it.isChannel ? it.channelId : it.videoId) : it.title;
	if (!it.isChannel && btValidVideoId(it.videoId)) title = displayTitleFor(it.videoId, title);
	auto lines = wrapText(gFMed, title, bw);
	for (size_t i = 0; i < lines.size() && i < 2; i++)
		drawText(gFMed, lines[i], bx, y + 3 + (int)i * 19, C_TEXT);
	std::string meta;
	if (it.isChannel)
	{
		meta = it.subscribers.empty() ? "Channel" : it.subscribers;
		if (!it.description.empty()) meta += " - " + it.description;
	}
	else if (it.isPlaylist)
	{
		meta = it.channel.empty() ? "Playlist" : it.channel;
		if (!it.views.empty()) meta += (meta.empty() ? "" : " - ") + it.views;
	}
	else
	{
		if (!it.channel.empty()) meta = it.channel;
		if (!it.views.empty()) meta += (meta.empty() ? "" : " - ") + it.views;
		if (!it.published.empty()) meta += (meta.empty() ? "" : " - ") + it.published;
	}
	std::string shownMeta = (it.isChannel || it.isPlaylist) ? fitHead(gFSmall, meta, bw - 70) : fitTail(gFSmall, meta, bw - 70);
	drawText(gFSmall, shownMeta, bx, y + 43, C_DIM);
	if (it.isPlaylist) drawTextRight(gFSmall, "Playlist", x + w - 10, y + 43, C_ACCENT);
	else if (it.isShort) drawTextRight(gFSmall, "Short", x + w - 10, y + 43, C_ACCENT);
	else if (!it.duration.empty()) drawTextRight(gFSmall, it.duration, x + w - 10, y + 43, C_ACCENT);
}

static void drawCardList(const std::vector<YtItem>& items, int sel, int top, int y, int visible)
{
	addHit(CARD_X, y, CARD_W, visible * CARD_PITCH, HA_LIST_DRAG, 0);
	for (int row = 0; row < visible; row++)
	{
		int idx = top + row;
		if (idx < 0 || idx >= (int)items.size()) break;
		int cy = y + row * CARD_PITCH;
		drawCard(items[idx], CARD_X, cy, CARD_W, idx == sel);
		addHit(CARD_X, cy, CARD_W, CARD_H, HA_CARD, idx);
	}
}

static bool accountListHasMore(const AccountListState& st)
{
	return st.loaded && !st.loading && !st.page.continuation.empty() && st.page.items.size() < MAX_LIST_ITEMS;
}

static bool channelHasMore()
{
	return gChannelLoaded && !gChannelLoading && !gChannel.continuation.empty() && gChannel.items.size() < MAX_LIST_ITEMS;
}

static void drawMoreBar(int y, bool hasMore, size_t count, bool loadingMore, bool failed)
{
	if (loadingMore)
	{
		drawButton(10, y, 620, 28, "Loading more...", C_PANEL, C_ACCENT, C_PANEL2, gFSmall, HA_LIST_MORE);
		return;
	}
	if (hasMore)
	{
		std::string label = failed ? "Load failed - Retry  (R)" : "Load more  (R)";
		drawButton(10, y, 620, 28, label, C_PANEL, failed ? C_RED : C_ACCENT, C_PANEL2, gFSmall, HA_LIST_MORE);
		char cnt[48];
		snprintf(cnt, sizeof cnt, "%zu loaded", count);
		drawTextRight(gFSmall, cnt, 618, y + 7, C_DIM);
		return;
	}
	char cnt[80];
	snprintf(cnt, sizeof cnt, "End of list  -  %zu items", count);
	drawTextCentered(gFSmall, cnt, 320, y + 7, C_DIM);
}

static std::string hintWithMore(const std::string& base, bool more)
{
	return more ? base + "   R: more" : base;
}

// ---------- Home (All + account shelves, or generic topics when signed out) ----------
static void drawHome()
{
	gHits.clear();
	drawTopBar("BananaTube", true);
	int n = std::max(1, homeTabCount());
	if (gHomeTopic >= n) gHomeTopic = 0;
	if (gHomeChipStart < 0) gHomeChipStart = 0;
	auto chipW = [&](int idx) {
		return std::max(64, std::min(232, textWidth(gFMed, homeTabName(idx)) + 34));
	};
	if (gHomeChipStart > gHomeTopic) gHomeChipStart = gHomeTopic;
	for (;;)
	{
		int tw = 0;
		bool fits = false;
		for (int i = gHomeChipStart; i < n; i++)
		{
			int w = chipW(i);
			if (i > gHomeChipStart) tw += 8;
			if (tw + w > 620) break;
			tw += w;
			if (i == gHomeTopic) fits = true;
		}
		if (fits || gHomeChipStart >= gHomeTopic) break;
		gHomeChipStart++;
	}
	int x = 10;
	for (int i = gHomeChipStart; i < n; i++)
	{
		int w = chipW(i);
		if (x + w > 630) break;
		bool sel = i == gHomeTopic;
		fillRoundBorder(x, 45, w, 30, 15, sel ? C_ACCENT : C_PANEL2, sel ? C_ACCENT : C_PANEL);
		std::string nm = fitHead(gFMed, homeTabName(i), w - 16);
		drawText(gFMed, nm, x + (w - textWidth(gFMed, nm)) / 2, 51, sel ? C_DARK : C_TEXT);
		addHit(x, 45, w, 30, HA_TOPIC, i);
		x += w + 8;
	}
	const auto& items = homeItems();
	if (gHomeLoading)
	{
		addHit(CARD_X, HOME_LIST_Y, CARD_W, HOME_VISIBLE * CARD_PITCH, HA_LIST_DRAG, 0);
		drawTextCentered(gFBig, "Loading feed...", 320, 224, C_ACCENT);
		drawTextCentered(gFSmall, gAuth.signedIn() ? "Loading your personalised Home feed from your Google account"
		                                           : "Non-personalised topic feed from YouTube search", 320, 256, C_DIM);
	}
	else if (!gHomeError.empty() && items.empty())
	{
		addHit(CARD_X, HOME_LIST_Y, CARD_W, HOME_VISIBLE * CARD_PITCH, HA_LIST_DRAG, 0);
		drawTextCentered(gFMed, "Could not load feed", 320, 208, C_RED);
		drawTextCentered(gFSmall, fitHead(gFSmall, gHomeError, 580), 320, 234, C_DIM);
		drawButton(210, 270, 220, 44, "Refresh (Y)", C_ACCENT_BG, C_ACCENT, C_ACCENT, gFMed, HA_DETAILS_REFRESH);
	}
	else if (items.empty())
	{
		addHit(CARD_X, HOME_LIST_Y, CARD_W, HOME_VISIBLE * CARD_PITCH, HA_LIST_DRAG, 0);
		bool recent = !gAuth.signedIn() && gHomeTopic == HOME_TOPIC_COUNT - 1;
		drawTextCentered(gFMed, gHomeTopic == 0 && gAuth.signedIn() ? "No recommendations returned yet" :
		                  (recent ? "No recently watched videos yet" : "No results"), 320, 220, C_DIM);
		if (recent) drawTextCentered(gFSmall, "Videos you play are listed here.", 320, 246, C_DIM);
	}
	else
	{
		gHomeSel = std::max(0, std::min((int)items.size() - 1, gHomeSel));
		clampListTop(gHomeTop, gHomeSel, (int)items.size(), HOME_VISIBLE);
		drawCardList(items, gHomeSel, gHomeTop, HOME_LIST_Y, HOME_VISIBLE);
	}
	drawHints({
		"D-pad: select   Left/Right: tabs   A: open   START: play   X: search   Y: refresh",
		"L: Library   L3: settings   Touch: tabs, cards, dock   SELECT: quit"
	});
}

// ---------- Search ----------
static void drawSearchInput()
{
	gHits.clear();
	drawTopBar("Search", false);
	fillRoundBorder(12, 45, 616, 36, 10, C_PANEL2, C_PANEL);
	int th = textHeight(gFMed);
	int ty = 45 + (36 - th) / 2;
	if (gSearchInput.empty())
		drawText(gFMed, "Type a query, title, channel or YouTube URL/ID", 22, ty, C_DIM);
	else
	{
		std::string shown = fitTail(gFMed, gSearchInput, 584);
		int tw = drawText(gFMed, shown, 22, ty, C_TEXT);
		fillRect(22 + tw + 2, 51, 2, 24, C_ACCENT);
	}
	drawKeyboardGrid(true);
	if (!gNotice.empty())
		drawText(gFSmall, fitHead(gFSmall, gNotice, 604), 17, 404, C_RED);
	else
		drawText(gFSmall, "Tip: an 11-character video ID or YouTube URL opens it directly.", 17, 404, C_DIM);
	drawHints({
		"D-pad: move   A: type   B: delete   X: Shift   Y/START: search",
		"L3: settings   Touch: keys, Done   SELECT: quit"
	});
}

static void drawSearchResults()
{
	gHits.clear();
	drawTopBar("Search", false);
	std::string bar = "Search: " + gSearchQuery + "  (X)";
	drawButton(10, 44, 620, 34, fitHead(gFMed, bar, 590), C_PANEL, C_TEXT, C_PANEL2, gFMed, HA_SEARCH_EDIT);
	if (gSearchLoading)
	{
		addHit(CARD_X, HOME_LIST_Y, CARD_W, HOME_VISIBLE * CARD_PITCH, HA_LIST_DRAG, 0);
		drawTextCentered(gFBig, "Searching...", 320, 210, C_ACCENT);
		drawTextCentered(gFSmall, fitTail(gFSmall, "Query: " + gSearchQuery, 580), 320, 242, C_DIM);
	}
	else if (gSearchPage.items.empty())
	{
		addHit(CARD_X, HOME_LIST_Y, CARD_W, HOME_VISIBLE * CARD_PITCH, HA_LIST_DRAG, 0);
		drawTextCentered(gFBig, "No results", 320, 208, C_TEXT);
		if (!gSearchError.empty()) drawTextCentered(gFSmall, fitHead(gFSmall, gSearchError, 580), 320, 240, C_RED);
		drawButton(200, 274, 240, 46, "New search (X)", C_PANEL2, C_TEXT, C_PANEL2, gFMed, HA_SEARCH_EDIT);
	}
	else
	{
		drawCardList(gSearchPage.items, gSearchSel, gSearchTop, HOME_LIST_Y, HOME_VISIBLE);
		if (gSearchAppending)
			drawText(gFSmall, "Loading more...", 16, 416, C_ACCENT);
	}
	drawHints({
		"D-pad: select   A: open   START: play   B: back   X: new search   Y: refresh",
		"L3: settings   Touch: dock, cards, Search, swipe   SELECT: quit"
	});
}

// ---------- Video details ----------
static void drawDetails()
{
	gHits.clear();
	drawTopBar("Details", false);
	bool signedIn = gAuth.signedIn();
	std::string origTitle = gDetails.title.empty() ? gDetailItem.title : gDetails.title;
	std::string title = displayTitleFor(gDetailItem.videoId, origTitle);
	auto tl = wrapText(gFBig, title, 608);
	for (size_t i = 0; i < tl.size() && i < 2; i++)
		drawText(gFBig, tl[i], 14, 44 + (int)i * 22, C_TEXT);
	std::string ch = gDetails.channel.empty() ? gDetailItem.channel : gDetails.channel;
	if (ch.empty()) ch = "Unknown channel";
	drawText(gFMed, fitHead(gFMed, ch, 608), 14, 92, C_ACCENT);
	std::string meta;
	if (!gDetails.views.empty()) meta += gDetails.views;
	if (!gDetails.published.empty()) meta += (meta.empty() ? "" : " - ") + gDetails.published;
	if (!gDetailItem.duration.empty()) meta += (meta.empty() ? "" : " - ") + gDetailItem.duration;
	if (!gDetails.subscribers.empty()) meta += (meta.empty() ? "" : " - ") + gDetails.subscribers;
	drawText(gFSmall, fitHead(gFSmall, meta, 608), 14, 112, C_DIM);
	std::string rl = rydLineFor(gDetailItem.videoId);
	bool de = gPrefDeArrow && !gExtras.deTitle(gDetailItem.videoId).empty();
	if (!rl.empty()) drawText(gFSmall, fitHead(gFSmall, rl, de ? 450 : 608), 14, 130, C_DIM);
	if (de) drawTextRight(gFSmall, "DeArrow title", 624, 130, C_ACCENT);
	if (signedIn)
	{
		drawButton(12, 150, 200, 40, "Play (A)", C_ACCENT_BG, C_ACCENT, C_ACCENT, gFMed, HA_DETAILS_PLAY);
		drawButton(220, 150, 200, 40, "Channel (X)", C_PANEL2, C_TEXT, C_PANEL2, gFMed, HA_DETAILS_CHANNEL);
		drawButton(428, 150, 200, 40, "Refresh (Y)", C_PANEL2, C_TEXT, C_PANEL2, gFSmall, HA_DETAILS_REFRESH);
	}
	else
	{
		bool liked = isLikedId(gDetailItem.videoId), saved = isSavedId(gDetailItem.videoId);
		drawButton(12, 150, 160, 40, "Play (A)", C_ACCENT_BG, C_ACCENT, C_ACCENT, gFMed, HA_DETAILS_PLAY);
		drawButton(178, 150, 150, 40, "Channel (X)", C_PANEL2, C_TEXT, C_PANEL2, gFSmall, HA_DETAILS_CHANNEL);
		drawButton(334, 150, 88, 40, liked ? "Liked" : "Like", liked ? C_ACCENT_BG : C_PANEL2, liked ? C_ACCENT : C_TEXT,
		           liked ? C_ACCENT : C_PANEL2, gFSmall, HA_DETAILS_LIKE);
		drawButton(428, 150, 88, 40, saved ? "Saved" : "Save", saved ? C_ACCENT_BG : C_PANEL2, saved ? C_ACCENT : C_TEXT,
		           saved ? C_ACCENT : C_PANEL2, gFSmall, HA_DETAILS_SAVE);
		drawButton(522, 150, 106, 40, "Refresh (Y)", C_PANEL2, C_TEXT, C_PANEL2, gFSmall, HA_DETAILS_REFRESH);
	}
	// description box
	fillRoundBorder(10, 198, 620, 214, 12, C_PANEL2, C_PANEL);
	addHit(10, 198, 620, 214, HA_INFO_DRAG, 0);
	std::string desc = gDetails.description;
	int linesVisible = 11;
	if (desc.empty())
	{
		if (gDetailsLoading && !gDetailsLoaded)
			drawTextCentered(gFMed, "Loading details...", 320, 288, C_ACCENT);
		else if (!gDetailsError.empty())
		{
			drawTextCentered(gFMed, "Could not load description", 320, 270, C_RED);
			drawTextCentered(gFSmall, fitHead(gFSmall, gDetailsError, 580), 320, 294, C_DIM);
		}
		else drawTextCentered(gFSmall, "No description", 320, 296, C_DIM);
		gDetailsMaxScroll = 0;
		gDetailsScroll = 0;
	}
	else
	{
		auto lines = wrapText(gFSmall, desc, 588);
		gDetailsMaxScroll = std::max(0, (int)lines.size() - linesVisible);
		gDetailsScroll = std::max(0, std::min(gDetailsMaxScroll, gDetailsScroll));
		for (int i = 0; i < linesVisible && gDetailsScroll + i < (int)lines.size(); i++)
			drawText(gFSmall, lines[gDetailsScroll + i], 20, 210 + i * 17, C_TEXT);
		if (gDetailsLoading && !gDetailsLoaded)
			drawTextRight(gFSmall, "updating...", 618, 202, C_ACCENT);
		else if (gDetailsMaxScroll > 0)
			drawTextRight(gFSmall, "Up/Down scroll", 618, 202, C_DIM);
	}
	drawHints(signedIn
		? std::vector<std::string>{"A: play   X: channel   B: back   Y: refresh   Up/Down: scroll", "L3: settings   Touch: dock, buttons, drag description   SELECT: quit"}
		: std::vector<std::string>{"A: play   X: channel   L2: like   R2: save   B: back   Y: refresh", "Up/Down: scroll   L3: settings   Touch: dock, buttons, drag description   SELECT: quit"});
}

// ---------- Channel ----------
static void drawChannel()
{
	gHits.clear();
	drawTopBar("Channel", false);
	drawText(gFBig, fitHead(gFBig, gChannel.title.empty() ? gChannel.channelId : gChannel.title, 520), 14, 46, C_TEXT);
	std::string meta = gChannel.subscribers;
	if (!gChannel.channelId.empty()) meta += (meta.empty() ? "" : " - ") + gChannel.channelId;
	drawText(gFSmall, fitHead(gFSmall, meta, 608), 14, 70, C_ACCENT);
	if (!gChannel.description.empty())
	{
		auto dl = wrapText(gFSmall, gChannel.description, 608);
		for (size_t i = 0; i < dl.size() && i < 2; i++)
			drawText(gFSmall, dl[i], 14, 88 + (int)i * 16, C_DIM);
	}
	if (gChannelLoading && !gChannelLoaded)
	{
		addHit(CARD_X, CHANNEL_LIST_Y, CARD_W, CHANNEL_VISIBLE * CARD_PITCH, HA_LIST_DRAG, 0);
		drawTextCentered(gFBig, "Loading channel...", 320, 230, C_ACCENT);
	}
	else if (gChannel.items.empty())
	{
		addHit(CARD_X, CHANNEL_LIST_Y, CARD_W, CHANNEL_VISIBLE * CARD_PITCH, HA_LIST_DRAG, 0);
		drawTextCentered(gFMed, "No videos found", 320, 240, C_DIM);
		if (!gChannelError.empty()) drawTextCentered(gFSmall, fitHead(gFSmall, gChannelError, 580), 320, 268, C_RED);
	}
	else
	{
		gChannelSel = std::max(0, std::min((int)gChannel.items.size() - 1, gChannelSel));
		clampListTop(gChannelTop, gChannelSel, (int)gChannel.items.size(), CHANNEL_VISIBLE);
		drawCardList(gChannel.items, gChannelSel, gChannelTop, CHANNEL_LIST_Y, CHANNEL_VISIBLE);
	}
	if (gChannelLoaded && !gChannelLoading && !gChannel.items.empty())
	{
		drawMoreBar(CHANNEL_LIST_Y + CHANNEL_VISIBLE * CARD_PITCH, channelHasMore(), gChannel.items.size(),
		            gChannelAppending, !gChannelError.empty());
	}
	bool channelMore = channelHasMore() || gChannelAppending;
	drawHints({
		hintWithMore("D-pad: select   A: open   START: play   B: back   X: search   Y: refresh", channelMore),
		"L: Library   L3: settings   Touch: dock, cards, swipe   SELECT: quit"
	});
}

// ---------- You: History, Library, Settings ----------
static void drawListMessage(const char* msg, const char* sub, SDL_Color color, bool refreshBtn, int listY, int visible)
{
	addHit(CARD_X, listY, CARD_W, visible * CARD_PITCH, HA_LIST_DRAG, 0);
	drawTextCentered(gFMed, msg, 320, 214, color);
	if (sub && *sub) drawTextCentered(gFSmall, fitHead(gFSmall, sub, 580), 320, 242, C_DIM);
	if (refreshBtn) drawButton(210, 278, 220, 44, "Refresh (Y)", C_ACCENT_BG, C_ACCENT, C_ACCENT, gFMed, HA_LIB_REFRESH);
}

static void drawSubs()
{
	gHits.clear();
	drawTopBar("Subscriptions", false);
	const auto& vec = gSubs.page.items;
	if (gSubs.loading && vec.empty())
		drawListMessage("Loading subscriptions...", "From your signed-in YouTube account", C_ACCENT, false, PAGE_LIST_Y, PAGE_VISIBLE);
	else if (!gSubs.error.empty() && vec.empty())
		drawListMessage("Could not load subscriptions", fitHead(gFSmall, gSubs.error, 580).c_str(), C_RED, true, PAGE_LIST_Y, PAGE_VISIBLE);
	else if (vec.empty())
		drawListMessage("No subscription videos", "Subscribe on YouTube to fill this feed.", C_DIM, false, PAGE_LIST_Y, PAGE_VISIBLE);
	else
	{
		gSubsSel = std::max(0, std::min((int)vec.size() - 1, gSubsSel));
		clampListTop(gSubsTop, gSubsSel, (int)vec.size(), PAGE_VISIBLE);
		drawCardList(vec, gSubsSel, gSubsTop, PAGE_LIST_Y, PAGE_VISIBLE);
	}
	if (gSubs.loaded && !gSubs.loading && !vec.empty())
		drawMoreBar(PAGE_LIST_Y + PAGE_VISIBLE * CARD_PITCH, accountListHasMore(gSubs), vec.size(),
		            gSubs.loadingMore, !gSubs.moreError.empty());
	bool subsMore = accountListHasMore(gSubs) || gSubs.loadingMore;
	drawHints({
		hintWithMore("D-pad: select   A: open   START: play   B: back   X: search   Y: refresh", subsMore),
		"L3: settings   Touch: dock, cards, swipe   SELECT: quit"
	});
}

static void drawHistory()
{
	gHits.clear();
	drawTopBar("History", false);
	const auto& vec = gHist.page.items;
	if (gHist.loading && vec.empty())
		drawListMessage("Loading watch history...", "From your signed-in YouTube account", C_ACCENT, false, PAGE_LIST_Y, PAGE_VISIBLE);
	else if (!gHist.error.empty() && vec.empty())
		drawListMessage("Could not load history", fitHead(gFSmall, gHist.error, 580).c_str(), C_RED, true, PAGE_LIST_Y, PAGE_VISIBLE);
	else if (vec.empty())
		drawListMessage("No watch history yet", "Videos you watch while signed in appear here.", C_DIM, false, PAGE_LIST_Y, PAGE_VISIBLE);
	else
	{
		gHistSel = std::max(0, std::min((int)vec.size() - 1, gHistSel));
		clampListTop(gHistTop, gHistSel, (int)vec.size(), PAGE_VISIBLE);
		drawCardList(vec, gHistSel, gHistTop, PAGE_LIST_Y, PAGE_VISIBLE);
	}
	if (gHist.loaded && !gHist.loading && !vec.empty())
		drawMoreBar(PAGE_LIST_Y + PAGE_VISIBLE * CARD_PITCH, accountListHasMore(gHist), vec.size(),
		            gHist.loadingMore, !gHist.moreError.empty());
	bool histMore = accountListHasMore(gHist) || gHist.loadingMore;
	drawHints({
		hintWithMore("D-pad: select   A: open   START: play (resumes)   B: back   X: search   Y: refresh", histMore),
		"L3: settings   Touch: dock, cards, swipe   SELECT: quit"
	});
}

static void drawYou()
{
	gHits.clear();
	drawTopBar("You", false);
	bool s = gAuth.signedIn();
	// account card
	fillRoundBorder(12, 48, 616, 104, 14, C_PANEL2, C_PANEL);
	fillCircle(66, 100, 30, s ? C_ACCENT : C_PANEL2);
	drawIcon(IC_YOU, 49, 83, 34, s ? C_DARK : C_DIM);
	std::string name = gAuth.accountName();
	if (s)
	{
		drawText(gFBig, fitHead(gFBig, name.empty() ? "Signed in" : name, 420), 112, 64, C_TEXT);
		drawText(gFSmall, "Google account connected  -  Home's All feed is personalised", 112, 92, C_ACCENT);
		drawText(gFSmall, std::string("Watch history reporting: ") + (gPrefHistorySync ? "ON" : "OFF") + "  (Settings > Features)", 112, 116, C_DIM);
	}
	else
	{
		drawText(gFBig, "Not signed in", 112, 64, C_TEXT);
		drawText(gFSmall, "Sign in to personalise Home, Subscriptions and History.", 112, 92, C_DIM);
		drawText(gFSmall, "History and Subscriptions stay hidden until you sign in.", 112, 116, C_DIM);
		addHit(12, 48, 616, 104, HA_YOU_SIGNIN);
		drawButton(500, 80, 108, 38, "Sign in", C_ACCENT, C_DARK, C_ACCENT, gFMed, HA_YOU_SIGNIN);
	}
	struct YouRow { BtIcon icon; const char* title; const char* sub; int action; };
	YouRow rows[3];
	int count = 0;
	if (s)
	{
		rows[count++] = {IC_HISTORY, "History", "Videos you've watched on YouTube", HA_YOU_HISTORY};
		rows[count++] = {IC_LIBRARY, "Library", "Your YouTube playlists", HA_YOU_LIBRARY};
		rows[count++] = {IC_SETTINGS, "Settings", "SponsorBlock, features and account", HA_YOU_SETTINGS};
	}
	else
	{
		rows[count++] = {IC_LIBRARY, "Library", "Liked and Saved videos on this device", HA_YOU_LIBRARY};
		rows[count++] = {IC_SETTINGS, "Settings", "SponsorBlock, features and account", HA_YOU_SETTINGS};
	}
	gYouCount = count;
	gYouSel = std::max(0, std::min(count - 1, gYouSel));
	for (int i = 0; i < count; i++)
	{
		int y = 168 + i * 72;
		bool sel = gYouSel == i;
		fillRoundBorder(12, y, 616, 64, 12, sel ? C_ACCENT : C_PANEL2, sel ? C_PANEL2 : C_PANEL);
		drawIcon(rows[i].icon, 30, y + 18, 28, sel ? C_ACCENT : C_TEXT);
		drawText(gFBig, rows[i].title, 76, y + 9, C_TEXT);
		drawText(gFSmall, rows[i].sub, 76, y + 36, C_DIM);
		drawIcon(IC_CHEVRON, 594, y + 21, 20, sel ? C_ACCENT : C_DIM);
		addHit(12, y, 616, 64, rows[i].action);
	}
	drawHints({
		"D-pad: select   A: open   B: back to Home   X: search   L3: settings",
		"Touch: rows, dock, Search   SELECT: quit"
	});
}

// ---------- Library (YouTube playlists when signed in; local Liked / Saved when signed out) ----------
static void drawLibrary()
{
	gHits.clear();
	drawTopBar("Library", false);
	bool acct = gAuth.signedIn();
	const auto& vec = activeLibrary();
	if (acct)
	{
		if (gPlaylists.loading && vec.empty())
			drawListMessage("Loading library...", "Your YouTube playlists", C_ACCENT, false, PAGE_LIST_Y, PAGE_VISIBLE);
		else if (!gPlaylists.error.empty() && vec.empty())
			drawListMessage("Could not load library", fitHead(gFSmall, gPlaylists.error, 580).c_str(), C_RED, true, PAGE_LIST_Y, PAGE_VISIBLE);
		else if (vec.empty())
			drawListMessage("No playlists", "Your YouTube playlists appear here when signed in.", C_DIM, false, PAGE_LIST_Y, PAGE_VISIBLE);
		else
		{
			gLibSel = std::max(0, std::min((int)vec.size() - 1, gLibSel));
			clampListTop(gLibTop, gLibSel, (int)vec.size(), PAGE_VISIBLE);
			drawCardList(vec, gLibSel, gLibTop, PAGE_LIST_Y, PAGE_VISIBLE);
		}
		drawHints({
			"D-pad: select   A: open playlist   B: back   X: search   Y: refresh",
			"L3: settings   Touch: dock, cards, swipe   SELECT: quit"
		});
		return;
	}
	if (gLibTab > 1) gLibTab = 0;
	for (int i = 0; i < 2; i++)
	{
		const auto& lv = i == 0 ? gLiked : gSaved;
		bool sel = gLibTab == i;
		char lbl[48];
		snprintf(lbl, sizeof lbl, "%s (%zu)", i == 0 ? "Liked" : "Saved", lv.size());
		drawButton(12 + i * 160, 45, 154, 30, lbl, sel ? C_ACCENT : C_PANEL2, sel ? C_DARK : C_TEXT,
		           sel ? C_ACCENT : C_PANEL2, gFMed, HA_LIB_TAB, i);
	}
	drawTextRight(gFSmall, "Stored only on this device", 628, 52, C_DIM);
	if (vec.empty())
	{
		const char* msg = gLibTab == 0 ? "No liked videos yet" : "No saved videos yet";
		const char* sub = gLibTab == 0 ? "Press L2 or tap Like on a video's Details page."
		                               : "Press R2 or tap Save on a video's Details page.";
		drawListMessage(msg, sub, C_DIM, false, LIB_LIST_Y, LIB_VISIBLE);
	}
	else
	{
		gLibSel = std::max(0, std::min((int)vec.size() - 1, gLibSel));
		clampListTop(gLibTop, gLibSel, (int)vec.size(), LIB_VISIBLE);
		drawCardList(vec, gLibSel, gLibTop, LIB_LIST_Y, LIB_VISIBLE);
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
		gPlaylistSel = std::max(0, std::min((int)items.size() - 1, gPlaylistSel));
		clampListTop(gPlaylistTop, gPlaylistSel, (int)items.size(), PLAYLIST_VISIBLE);
		drawCardList(items, gPlaylistSel, gPlaylistTop, PLAYLIST_LIST_Y, PLAYLIST_VISIBLE);
	}
	drawHints({
		"D-pad: select   A: open   START: play   B: back   X: search   Y: refresh",
		"L3: settings   Touch: dock, cards, swipe   SELECT: quit"
	});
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
	drawButton(74, 200, 230, 64, "Replay (A)", C_ACCENT_BG, C_ACCENT, C_ACCENT, gFMed, HA_REPLAY);
	bool backToIdleUrl = gPlaybackReturn == ST_IDLE || gPlaybackReturn == ST_SB_SETTINGS;
	drawButton(336, 200, 230, 64, backToIdleUrl ? "Edit URL (B)" : "Back (B)", C_PANEL2, C_TEXT, C_PANEL2, gFMed, HA_EDIT);
	drawHints({backToIdleUrl ? "A: replay   B: edit URL   SELECT: quit" : "A: replay   B: back to browsing   SELECT: quit"});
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
	drawText(gFSmall, "URL: " + fitHead(gFSmall, gUrlText, 560), 20, 290, C_DIM);
	drawButton(74, 324, 230, 58, "Retry (Y)", C_ACCENT_BG, C_ACCENT, C_ACCENT, gFMed, HA_RETRY);
	bool editUrl = gPlaybackReturn == ST_IDLE || gPlaybackReturn == ST_SB_SETTINGS;
	drawButton(336, 324, 230, 58, editUrl ? "Edit URL (B)" : "Back (B)", C_PANEL2, C_TEXT, C_PANEL2, gFMed, HA_EDIT);
	drawHints({editUrl ? "Y / START: retry   B: edit URL   SELECT: quit" : "Y / START: retry   B: back to browsing   SELECT: quit"});
}

static int dockActiveForState()
{
	if (gState == ST_HOME) return 0;
	if (gState == ST_SUBS) return 1;
	if (gState == ST_YOU || gState == ST_HISTORY || gState == ST_LIBRARY || gState == ST_PLAYLIST) return 2;
	return -1;
}

static void drawBottom()
{
	gFrameHints.clear();
	gBottomHints.clear();
	SDL_SetRenderDrawColor(gRen, C_BG.r, C_BG.g, C_BG.b, C_BG.a);
	SDL_RenderClear(gRen);
	switch (gState)
	{
	case ST_IDLE: drawIdle(); break;
	case ST_RESOLVING: drawResolving(); break;
	case ST_PLAYING: drawPlaying(); break;
	case ST_ENDED: drawEnded(); break;
	case ST_ERROR: drawError(); break;
	case ST_SB_SETTINGS: drawSBSettings(); break;
	case ST_HOME: drawHome(); break;
	case ST_SEARCH_INPUT: drawSearchInput(); break;
	case ST_SEARCH: drawSearchResults(); break;
	case ST_DETAILS: drawDetails(); break;
	case ST_CHANNEL: drawChannel(); break;
	case ST_SUBS: drawSubs(); break;
	case ST_YOU: drawYou(); break;
	case ST_HISTORY: drawHistory(); break;
	case ST_LIBRARY: drawLibrary(); break;
	case ST_PLAYLIST: drawPlaylist(); break;
	}
	if (isBrowsingState(gState)) drawDock(dockActiveForState());
	if (gState == ST_PLAYING) drawBottomPlayHints();
	if (gSysVol >= 0 && gSysVolUntil > btNowMs()) drawSysVolumeOverlay(gSysVol);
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
	SDL_GL_MakeCurrent(gTop, gGl);
	int w = 0, h = 0;
	SDL_GL_GetDrawableSize(gTop, &w, &h);
	if (w <= 0 || h <= 0) return;
	if (force || gPlayer.frameDue())
	{
		int r = gPlayer.renderFrame(w, h, !force);
		topGlDrawOverlay();
		SDL_GL_SwapWindow(gTop);
		gPlayer.reportSwap();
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
	double dur = currentDuration();
	if (dur > 0) target = std::max(0.0, std::min(dur - 0.05, target));
	else target = std::max(0.0, target);
	gSbSkip.onUserSeek(target, btNowMs());
	gSbToast.clear();
	gSbToastUntil = 0;
	gPlayer.seekAbsolute(target);
	gWatch.seeked(target);
	gBottomDirty = true;
}
static void userSeekRelative(double delta)
{
	double pos = gPlayer.position();
	if (pos < 0) pos = 0;
	double target = pos + delta;
	double dur = currentDuration();
	if (dur > 0) target = std::max(0.0, std::min(dur - 0.05, target));
	else target = std::max(0.0, target);
	gSbSkip.onUserSeek(target, btNowMs());
	gSbToast.clear();
	gSbToastUntil = 0;
	gPlayer.seekRelative(delta);
	gWatch.seeked(target);
	gBottomDirty = true;
}

static void cancelResolve()
{
	gExtractor.cancel();
	AppState ret = gPlaybackReturn;
	if (!(ret == ST_IDLE || isBrowsingState(ret))) ret = ST_IDLE;
	gState = ret;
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

static void applyQualityChoice(int q)
{
	gQualityMenu = false;
	q = q >= 480 ? 480 : 360;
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
	gCanonical = canon;
	gNotice.clear();
	gErrorMsg.clear();
	gRetryUsed = false;
	gPreflightRetries = 0;
	gPendingSeek = gAutoSeek > 0 ? gAutoSeek : gResumeSeconds;
	gAutoSeek = 0;
	gResumeSeconds = 0;
	gQualityMenu = false;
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
	gPlayRelTop = 0;
	ensurePlayDetails(id);
	if (!gExtractor.start(canon, gAppRoot, gQuality, e, gAutoClient, gStateDir))
	{
		gState = ST_ERROR;
		gErrorMsg = e;
	}
	gBottomDirty = true;
}

static void startPlayback(const ResolvedMedia& m, double startPos)
{
	gMedia = m;
	gMediaLoaded = false;
	gPendingSeek = startPos > 0.5 ? startPos : 0;
	gState = ST_PLAYING;
	gStateStartMs = btNowMs();
	gNotice.clear();
	btLog("app: resolved in %lld ms; starting playback title_len=%zu dur=%.1f start=%.1f adaptive=%d",
	      btNowMs() - gResolveStartMs, m.title.size(), m.duration, gPendingSeek, m.audioUrl.empty() ? 0 : 1);
	gTopArtShown = "#video";
	gQualityMenu = false;
	gVideoNeedsRedraw = true;
	gTopChromeKey.clear();
	gPlayPage = PP_CONTROLS;
	gPlayInfoScroll = 0;
	gPlayRelSel = 0;
	gPlayRelTop = 0;
	recordHistory(m.videoId, m.title, m.uploader, m.duration);
	if (gBench) gLastBenchMs = btNowMs();
	if (!gPlayer.load(m.videoUrl, m.audioUrl))
	{
		gState = ST_ERROR;
		gErrorMsg = std::string("Could not start playback: ") + gHttp.takeLastError();
	}
	gBottomDirty = true;
}

static void refreshStream(const std::string& why, bool markRetry)
{
	double pos = gPlayer.position();
	if (pos < 0.5) pos = 0;
	gWatch.finish(pos);
	gPendingSeek = pos;
	gRetryUsed = markRetry;
	gPreflightRetries = 0;
	gQualityMenu = false;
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
	gWatch.finish(gPlayer.position());
	gPlayer.stop();
	clearTopScreen();
	gTopArtShown.clear();
	gQualityMenu = false;
	gVideoVolUntil = 0;
	gMediaLoaded = false;
	gPendingSeek = 0;
	gNotice.clear();
	gErrorMsg.clear();
	AppState ret = gPlaybackReturn;
	if (!(ret == ST_IDLE || isBrowsingState(ret))) ret = ST_IDLE;
	gState = ret;
	if (ret == ST_IDLE) gNotice = "Stopped";
	else if (ret == ST_HOME)
	{
		if (gAuth.signedIn()) reloadHomeFeed(); // refresh personalised Home after watching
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
		gWatch.finish(gPlayer.position());
		gPlayer.stop();
	}
	clearTopScreen();
	gTopArtShown.clear();
	gQualityMenu = false;
	gVideoVolUntil = 0;
	AppState ret = gPlaybackReturn;
	if (!(ret == ST_IDLE || isBrowsingState(ret))) ret = ST_IDLE;
	gState = ret;
	gMediaLoaded = false;
	gPendingSeek = 0;
	gNotice.clear();
	gErrorMsg.clear();
	if (ret == ST_HOME)
	{
		if (gAuth.signedIn()) reloadHomeFeed();
		else selectHomeTopic(gHomeTopic, true);
	}
	gBottomDirty = true;
}

static void processExtractor()
{
	if (gState == ST_RESOLVING && gExtractor.status() == Extractor::Status::Done)
	{
		const ResolvedMedia& m = gExtractor.media();
		HttpStreams::ProbeResult pr = gHttp.probeUrl(m.videoUrl);
		if (pr == HttpStreams::ProbeOk && !m.audioUrl.empty()) pr = gHttp.probeUrl(m.audioUrl);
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

static void processPlayerEvents()
{
	for (;;)
	{
		Player::Event ev = gPlayer.takeEvent();
		if (ev.kind == Player::Event::None) break;
		if (ev.kind == Player::Event::FileLoaded)
		{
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
			if (gPrefHistorySync && gAuth.signedIn() && btValidVideoId(gMedia.videoId))
			{
				double len = gMedia.duration > 0 ? gMedia.duration : gPlayer.duration();
				gWatch.begin(gMedia.videoId, std::max(0.0, startPos), len);
			}
			gNotice.clear();
			gBottomDirty = true;
			btLog("app: file loaded after %lld ms (duration=%.1f)", btNowMs() - gResolveStartMs, gPlayer.duration());
			if (gBench) logBench("loaded");
		}
		else if (ev.kind == Player::Event::EndEof)
		{
			if (!(gState == ST_PLAYING || (gState == ST_SB_SETTINGS && gSbReturnState == ST_PLAYING))) continue;
			double pos = gPlayer.position(), dur = gPlayer.duration();
			bool early = (dur > 0 && pos > 1.0 && pos < dur - 5.0);
			if (early && !gRetryUsed)
			{
				refreshStream("Stream ended early - refreshing link");
			}
			else
			{
				gWatch.finish(pos);
				gState = ST_ENDED;
				gBottomDirty = true;
				btLog("app: playback finished pos=%.1f dur=%.1f", pos, dur);
			}
		}
		else if (ev.kind == Player::Event::EndError)
		{
			if (!(gState == ST_PLAYING || (gState == ST_SB_SETTINGS && gSbReturnState == ST_PLAYING))) continue;
			std::string he = gHttp.takeLastError();
			if (!gRetryUsed)
			{
				refreshStream("Playback error - refreshing link");
			}
			else
			{
				gWatch.finish(gPlayer.position());
				gState = ST_ERROR;
				gErrorMsg = "Playback failed: " + ev.error + (he.empty() ? "" : " (" + he + ")");
				gBottomDirty = true;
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
	gQuality = gQuality == 360 ? 480 : 360;
	sbSaveSettings();
	gNotice = gQuality == 360 ? "Quality: 360p adaptive (H.264 + AAC, lower CPU)"
	                          : "Quality: 480p adaptive (H.264 video + AAC audio)";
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
	if (row >= 0 && row < 4)
	{
		if (col < 0 || col >= 10) return;
		char ch = kKbdRows[gKbdLayer][row][col];
		if (gState == ST_SEARCH_INPUT)
		{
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
		gKbdLayer = gKbdLayer == 1 ? 0 : 1;
		gBottomDirty = true;
		break;
	case KEY_SYMS:
		gKbdLayer = gKbdLayer == 2 ? 0 : 2;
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

static bool activeSelAtBottom()
{
	switch (gState)
	{
	case ST_HOME: { const auto& v = homeItems(); return v.empty() || gHomeSel >= (int)v.size() - 1; }
	case ST_SEARCH: return gSearchPage.items.empty() || gSearchSel >= (int)gSearchPage.items.size() - 1;
	case ST_CHANNEL: return gChannel.items.empty() || gChannelSel >= (int)gChannel.items.size() - 1;
	case ST_SUBS: return gSubs.page.items.empty() || gSubsSel >= (int)gSubs.page.items.size() - 1;
	case ST_HISTORY: return gHist.page.items.empty() || gHistSel >= (int)gHist.page.items.size() - 1;
	case ST_YOU: { int n = gAuth.signedIn() ? 3 : 2; return gYouSel >= n - 1; }
	case ST_LIBRARY: { const auto& v = activeLibrary(); return v.empty() || gLibSel >= (int)v.size() - 1; }
	case ST_PLAYLIST: { const auto& v = gPlaylistItems.page.items; return v.empty() || gPlaylistSel >= (int)v.size() - 1; }
	default: return false;
	}
}
static void moveDockFocus(int dir)
{
	int ids[3], n = 0;
	ids[n++] = 0;
	if (gAuth.signedIn()) ids[n++] = 1;
	ids[n++] = 2;
	int cur = 0;
	for (int i = 0; i < n; i++) if (ids[i] == gDockFocus) cur = i;
	cur = (cur + dir + n) % n;
	gDockFocus = ids[cur];
	gBottomDirty = true;
}
static void activateDockFocus()
{
	int f = gDockFocus;
	gDockFocus = -1;
	if (f == 0)
	{
		if (gState == ST_HOME) reloadHomeFeed();
		else goHome();
	}
	else if (f == 1 && gAuth.signedIn())
	{
		if (gState == ST_SUBS) fetchAccountTab(2, true);
		else openSubscriptions();
	}
	else if (f == 2) openYou();
	gBottomDirty = true;
}

static void pressButton(int b)
{
	if (b == LB_SELECT) { gQuit = true; return; }
	if (gDockFocus >= 0 && isBrowsingState(gState))
	{
		if (b == LB_LEFT) { moveDockFocus(-1); return; }
		if (b == LB_RIGHT) { moveDockFocus(1); return; }
		if (b == LB_A || b == LB_START) { activateDockFocus(); return; }
		if (b == LB_UP || b == LB_B) { gDockFocus = -1; gBottomDirty = true; return; }
		if (b == LB_L3) { gDockFocus = -1; sbOpenSettings(); return; }
		return;
	}
	if (b == LB_DOWN && isBrowsingState(gState) && gState != ST_DETAILS && gState != ST_SEARCH_INPUT && activeSelAtBottom())
	{
		gDockFocus = std::max(0, dockActiveForState());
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
		if (gQualityMenu)
		{
			if (b == LB_UP) { gQualitySel = 0; gBottomDirty = true; }
			else if (b == LB_DOWN) { gQualitySel = 1; gBottomDirty = true; }
			else if (b == LB_A || b == LB_START) applyQualityChoice(gQualitySel == 0 ? 360 : 480);
			else if (b == LB_B) { gQualityMenu = false; gBottomDirty = true; }
			return;
		}
		if (gPlayPage == PP_CONTROLS)
		{
			if (b == LB_A || b == LB_START) { gPlayer.togglePause(); gVideoNeedsRedraw = true; gBottomDirty = true; }
			else if (b == LB_B) stopPlayback();
			else if (b == LB_LEFT) userSeekRelative(-10);
			else if (b == LB_RIGHT) userSeekRelative(10);
			else if (b == LB_L) toggleAudioOnly();
			else if (b == LB_L2) userSeekRelative(-30);
			else if (b == LB_R2) userSeekRelative(30);
			else if (b == LB_X) sbDoUndo();
			else if (b == LB_Y) { gQualityMenu = true; gQualitySel = gQuality >= 480 ? 1 : 0; gBottomDirty = true; btLog("player: quality menu open"); }
			else if (b == LB_L3) sbOpenSettings();
			else if (b == LB_R) playPageSet((gPlayPage + 1) % 3);
		}
		else if (gPlayPage == PP_INFO)
		{
			if (b == LB_UP) moveActiveSel(-1);
			else if (b == LB_DOWN) moveActiveSel(1);
			else if (b == LB_B) playPageSet(PP_CONTROLS);
			else if (b == LB_LEFT) playPageSet(PP_CONTROLS);
			else if (b == LB_RIGHT) playPageSet(PP_RELATED);
			else if (b == LB_A || b == LB_START) { gPlayer.togglePause(); gVideoNeedsRedraw = true; gBottomDirty = true; }
			else if (b == LB_L) toggleAudioOnly();
			else if (b == LB_Y) { gQualityMenu = true; gQualitySel = gQuality >= 480 ? 1 : 0; gBottomDirty = true; btLog("player: quality menu open"); }
			else if (b == LB_X) sbDoUndo();
			else if (b == LB_L3) sbOpenSettings();
			else if (b == LB_R) playPageSet((gPlayPage + 1) % 3);
		}
		else
		{
			if (b == LB_UP) moveActiveSel(-1);
			else if (b == LB_DOWN) moveActiveSel(1);
			else if (b == LB_A || b == LB_START) activateActiveItem();
			else if (b == LB_B) playPageSet(PP_CONTROLS);
			else if (b == LB_LEFT) playPageSet(PP_CONTROLS);
			else if (b == LB_RIGHT) playPageSet(PP_INFO);
			else if (b == LB_L) toggleAudioOnly();
			else if (b == LB_Y) { gQualityMenu = true; gQualitySel = gQuality >= 480 ? 1 : 0; gBottomDirty = true; btLog("player: quality menu open"); }
			else if (b == LB_X) sbDoUndo();
			else if (b == LB_L3) sbOpenSettings();
			else if (b == LB_R) playPageSet((gPlayPage + 1) % 3);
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
		if (b == LB_L) settingsTabSet(gSettingsTab - 1);
		else if (b == LB_R) settingsTabSet(gSettingsTab + 1);
		else if (b == LB_B || b == LB_X) sbCloseSettings();
		else if (gSettingsTab == 0)
		{
			if (b == LB_UP) sbMoveSel(0, -1);
			else if (b == LB_DOWN) sbMoveSel(0, 1);
			else if (b == LB_LEFT) sbMoveSel(-1, 0);
			else if (b == LB_RIGHT) sbMoveSel(1, 0);
			else if (b == LB_A || b == LB_START) sbActivateSel();
		}
		else if (gSettingsTab == 1)
		{
			if (b == LB_UP) featureMoveSel(-1);
			else if (b == LB_DOWN) featureMoveSel(1);
			else if (b == LB_A || b == LB_START) featureActivateSel();
		}
		else if (gSettingsTab == 2)
		{
			if (b == LB_UP || b == LB_LEFT) { gAcctSel = 0; gBottomDirty = true; }
			else if (b == LB_DOWN || b == LB_RIGHT) { gAcctSel = 1; gBottomDirty = true; }
			else if (b == LB_A || b == LB_START)
			{
				if (gAcctSel == 0) accountPrimaryAction();
				else sbCloseSettings();
			}
		}
		else
		{
			if (b == LB_UP || b == LB_DOWN)
			{
				gUpdateSel = gUpdateSel == 0 ? 1 : 0;
				if (gUpdateSel == 1 && !updateCanInstall() && gUpdater.state() != UpdateService::State::Ready) gUpdateSel = 0;
				gBottomDirty = true;
			}
			else if (b == LB_A || b == LB_START)
			{
				if (gUpdateSel == 1) updatePrimaryAction();
				else if (gUpdater.state() != UpdateService::State::Checking && gUpdater.state() != UpdateService::State::Downloading &&
				         gUpdater.state() != UpdateService::State::Ready)
				{
					gUpdater.check();
					gBottomDirty = true;
				}
			}
		}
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
		else if (b == LB_L) openLibrary();
		else if (b == LB_L3) sbOpenSettings();
		else if (b == LB_Y)
		{
			if (gAuth.signedIn()) reloadHomeFeed();
			else selectHomeTopic(gHomeTopic, true);
		}
	}
	else if (gState == ST_SEARCH_INPUT)
	{
		if (b == LB_LEFT) moveSel(-1, 0);
		else if (b == LB_RIGHT) moveSel(1, 0);
		else if (b == LB_UP) moveSel(0, -1);
		else if (b == LB_DOWN) moveSel(0, 1);
		else if (b == LB_A) activateKey(gSelKey);
		else if (b == LB_B)
		{
			if (gSearchInput.empty()) navBackOrHome();
			else { strBackspace(gSearchInput); gNotice.clear(); gBottomDirty = true; }
		}
		else if (b == LB_X) { gKbdLayer = gKbdLayer == 1 ? 0 : 1; gBottomDirty = true; }
		else if (b == LB_Y || b == LB_START) submitSearch();
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_SEARCH)
	{
		if (b == LB_UP) moveActiveSel(-1);
		else if (b == LB_DOWN) moveActiveSel(1);
		else if (b == LB_A) activateActiveItem();
		else if (b == LB_START)
		{
			if (!gSearchPage.items.empty() && gSearchSel >= 0 && gSearchSel < (int)gSearchPage.items.size())
			{
				const YtItem& it = gSearchPage.items[gSearchSel];
				if (it.isChannel) openChannel(it.channelId, ST_SEARCH, it.title);
				else playVideoById(it.videoId, ST_SEARCH);
			}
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
			gSearchTop = 0;
			gSearchReq = gYt.search(gSearchQuery, "");
			btLog("ui: search refresh (query_len=%zu)", gSearchQuery.size());
			gBottomDirty = true;
		}
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_DETAILS)
	{
		if (b == LB_UP) moveActiveSel(-1);
		else if (b == LB_DOWN) moveActiveSel(1);
		else if (b == LB_A || b == LB_START) playVideoFromDetails();
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_X)
		{
			std::string cid = !gDetails.channelId.empty() ? gDetails.channelId : gDetailItem.channelId;
			if (!cid.empty()) openChannel(cid, ST_DETAILS, gDetails.channel.empty() ? gDetailItem.channel : gDetails.channel);
		}
		else if (b == LB_Y) detailsReload();
		else if (b == LB_L3) sbOpenSettings();
		else if (b == LB_L2 && !gAuth.signedIn()) toggleLibraryFromDetails(true);
		else if (b == LB_R2 && !gAuth.signedIn()) toggleLibraryFromDetails(false);
	}
	else if (gState == ST_CHANNEL)
	{
		if (b == LB_UP) moveActiveSel(-1);
		else if (b == LB_DOWN) moveActiveSel(1);
		else if (b == LB_A) activateActiveItem();
		else if (b == LB_START)
		{
			if (!gChannel.items.empty() && gChannelSel >= 0 && gChannelSel < (int)gChannel.items.size())
				playVideoById(gChannel.items[gChannelSel].videoId, ST_CHANNEL);
		}
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_X) openSearchInput();
		else if (b == LB_Y) channelReload();
		else if (b == LB_R) loadChannelMore();
		else if (b == LB_L) openLibrary();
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
			if (!vec.empty() && gSubsSel >= 0 && gSubsSel < (int)vec.size() && !vec[gSubsSel].isPlaylist)
				playVideoById(vec[gSubsSel].videoId, ST_SUBS, vec[gSubsSel].resumeSeconds);
		}
		else if (b == LB_B) navBackOrHome();
		else if (b == LB_X) openSearchInput();
		else if (b == LB_Y) fetchAccountTab(2, true);
		else if (b == LB_R) fetchAccountTabMore(2);
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_YOU)
	{
		if (b == LB_UP) moveActiveSel(-1);
		else if (b == LB_DOWN) moveActiveSel(1);
		else if (b == LB_A || b == LB_START) activateYouRow();
		else if (b == LB_B) goHome();
		else if (b == LB_X) openSearchInput();
		else if (b == LB_L3) sbOpenSettings();
	}
	else if (gState == ST_HISTORY)
	{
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
		else if (b == LB_X) openSearchInput();
		else if (b == LB_Y) fetchAccountTab(3, true);
		else if (b == LB_R) fetchAccountTabMore(3);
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
	if (gState == ST_IDLE && (b == LB_UP || b == LB_DOWN || b == LB_LEFT || b == LB_RIGHT))
	{
		gHeldDir = b;
		gNextRepeatMs = btNowMs() + 350;
	}
	pressButton(b);
}
static void onButtonUp(int b)
{
	if (gHeldDir == b) gHeldDir = LB_NONE;
}

static void handleHit(const Hit& hit, int clickX)
{
	if (hit.action != 0 && isBrowsingState(gState)) gDockFocus = -1;
	switch (hit.action)
	{
	case HA_KEY:
		gSelKey = hit.value;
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
		if (gState == ST_SB_SETTINGS) sbCloseSettings();
		break;
	case HA_SB_MASTER:
		if (gState == ST_SB_SETTINGS && gSettingsTab == 0) sbToggleMaster();
		break;
	case HA_SB_CAT:
		if (gState == ST_SB_SETTINGS && gSettingsTab == 0) sbToggleCat(hit.value);
		break;
	case HA_SETTINGS_TAB:
		if (gState == ST_SB_SETTINGS) settingsTabSet(hit.value);
		break;
	case HA_SETTINGS_FEAT:
		if (gState == ST_SB_SETTINGS && gSettingsTab == 1)
		{
			gSettingsFeatSel = hit.value;
			featureToggle(hit.value);
		}
		break;
	case HA_ACCOUNT_PRIMARY:
		if (gState == ST_SB_SETTINGS && gSettingsTab == 2) accountPrimaryAction();
		break;
	case HA_AUDIO_ONLY:
		if (gState == ST_PLAYING) toggleAudioOnly();
		break;
	case HA_OPEN_LIBRARY:
		if (isBrowsingState(gState)) openLibrary();
		break;
	case HA_DETAILS_LIKE:
		if (gState == ST_DETAILS && !gAuth.signedIn()) toggleLibraryFromDetails(true);
		break;
	case HA_DETAILS_SAVE:
		if (gState == ST_DETAILS && !gAuth.signedIn()) toggleLibraryFromDetails(false);
		break;
	case HA_DOCK_HOME:
		if (isBrowsingState(gState)) goHome();
		break;
	case HA_DOCK_SUBS:
		if (isBrowsingState(gState) && gAuth.signedIn())
		{
			if (gState == ST_SUBS) fetchAccountTab(2, true);
			else openSubscriptions();
		}
		break;
	case HA_DOCK_YOU:
		if (isBrowsingState(gState)) openYou();
		break;
	case HA_YOU_HISTORY:
		if (gState == ST_YOU && gAuth.signedIn()) { gYouSel = 0; activateYouRow(); }
		break;
	case HA_YOU_LIBRARY:
		if (gState == ST_YOU) { gYouSel = gAuth.signedIn() ? 1 : 0; activateYouRow(); }
		break;
	case HA_YOU_SETTINGS:
		if (gState == ST_YOU) { gYouSel = gAuth.signedIn() ? 2 : 1; sbOpenSettings(); }
		break;
	case HA_YOU_SIGNIN:
		if (gState == ST_YOU && !gAuth.signedIn()) { sbOpenSettings(); settingsTabSet(2); }
		break;
	case HA_QUALITY_OPEN:
		if (gState == ST_PLAYING)
		{
			gQualityMenu = true;
			gQualitySel = gQuality >= 480 ? 1 : 0;
			gBottomDirty = true;
			btLog("player: quality menu open");
		}
		break;
	case HA_QUALITY_OPT:
		if (gState == ST_PLAYING && gQualityMenu)
		{
			gQualitySel = hit.value >= 480 ? 1 : 0;
			applyQualityChoice(hit.value);
		}
		break;
	case HA_QUALITY_CLOSE:
		if (gState == ST_PLAYING && gQualityMenu) { gQualityMenu = false; gBottomDirty = true; }
		break;
	case HA_UPDATE_CHECK:
		gUpdateSel = 0;
		if (gState == ST_SB_SETTINGS && gSettingsTab == 3)
		{
			UpdateService::State st = gUpdater.state();
			if (st != UpdateService::State::Checking && st != UpdateService::State::Downloading && st != UpdateService::State::Ready)
				gUpdater.check();
			gBottomDirty = true;
		}
		break;
	case HA_UPDATE_INSTALL:
		if (gState == ST_SB_SETTINGS && gSettingsTab == 3)
		{
			gUpdateSel = 1;
			UpdateService::State st = gUpdater.state();
			if (st == UpdateService::State::Available || (st == UpdateService::State::Failed && updateCanInstall()))
				gUpdater.download();
			gBottomDirty = true;
		}
		break;
	case HA_UPDATE_RESTART:
		if (gState == ST_SB_SETTINGS && gSettingsTab == 3 && gUpdater.state() == UpdateService::State::Ready)
		{
			btLog("update: restart requested for v%s", gUpdater.availableVersion().c_str());
			gExitCode = UpdateService::kRestartCode;
			gQuit = true;
		}
		break;
	case HA_LIB_TAB:
		if (gState == ST_LIBRARY) selectLibraryTab(hit.value);
		break;
	case HA_LIB_REFRESH:
		if (gState == ST_SUBS) fetchAccountTab(2, true);
		else if (gState == ST_HISTORY) fetchAccountTab(3, true);
		else if (gState == ST_LIBRARY && gAuth.signedIn()) fetchAccountTab(4, true);
		else if (gState == ST_PLAYLIST) reloadPlaylist();
		break;
	case HA_LIST_MORE:
		if (gState == ST_SUBS) fetchAccountTabMore(2);
		else if (gState == ST_HISTORY) fetchAccountTabMore(3);
		else if (gState == ST_CHANNEL) loadChannelMore();
		break;
	case HA_SB_UNDO:
		if (gState == ST_PLAYING) sbDoUndo();
		break;
	case HA_HOME_URL:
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
		else if (gState == ST_SEARCH) { gSearchSel = hit.value; activateActiveItem(); }
		else if (gState == ST_CHANNEL) { gChannelSel = hit.value; activateActiveItem(); }
		else if (gState == ST_SUBS) { gSubsSel = hit.value; activateActiveItem(); }
		else if (gState == ST_HISTORY) { gHistSel = hit.value; activateActiveItem(); }
		else if (gState == ST_LIBRARY) { gLibSel = hit.value; activateActiveItem(); }
		else if (gState == ST_PLAYLIST) { gPlaylistSel = hit.value; activateActiveItem(); }
		else if (gState == ST_PLAYING && gPlayPage == PP_RELATED) { gPlayRelSel = hit.value; activateActiveItem(); }
		break;
	case HA_LIST_DRAG:
	case HA_INFO_DRAG:
		break;
	case HA_SEARCH_EDIT:
		openSearchInput();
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
		if (gState == ST_DETAILS)
		{
			std::string cid = !gDetails.channelId.empty() ? gDetails.channelId : gDetailItem.channelId;
			if (!cid.empty()) openChannel(cid, ST_DETAILS, gDetails.channel.empty() ? gDetailItem.channel : gDetails.channel);
		}
		break;
	case HA_DETAILS_REFRESH:
		if (gState == ST_DETAILS) detailsReload();
		else if (gState == ST_HOME) reloadHomeFeed();
		break;
	case HA_DETAILS_BACK:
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
	default:
		break;
	}
}

static bool isScrollableHit(const Hit& h)
{
	if (h.action == HA_LIST_DRAG || h.action == HA_INFO_DRAG) return true;
	if (h.action == HA_CARD && (isListState(gState) || (gState == ST_PLAYING && gPlayPage == PP_RELATED))) return true;
	return false;
}

static bool stateAllowsDrag()
{
	return isListState(gState) || gState == ST_DETAILS || (gState == ST_PLAYING && (gPlayPage == PP_INFO || gPlayPage == PP_RELATED));
}

static int touchStepPx()
{
	if (gState == ST_DETAILS || (gState == ST_PLAYING && gPlayPage == PP_INFO)) return 18;
	return 64;
}

static void handleTouchDown(int x, int y)
{
	gTouchDrag = false;
	gTouchMoved = false;
	gTouchHasPending = false;
	gTouchAccum = 0;
	gTouchLastY = y;
	for (auto it = gHits.rbegin(); it != gHits.rend(); ++it)
	{
		const SDL_Rect& r = it->r;
		if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
		{
			if (getenv("BT_DEBUG")) btLog("touch: hit action=%d val=%d at %d,%d", it->action, it->value, x, y);
			if (isScrollableHit(*it))
			{
				gTouchDrag = true;
				if (it->action == HA_CARD) { gTouchPending = *it; gTouchHasPending = true; }
				return;
			}
			handleHit(*it, x);
			return;
		}
	}
	if (stateAllowsDrag()) gTouchDrag = true;
}

static void handleTouchMove(int x, int y)
{
	(void)x;
	if (!gTouchDrag) return;
	int dy = y - gTouchLastY;
	gTouchLastY = y;
	if (dy == 0) return;
	gTouchAccum += dy;
	if (std::abs(gTouchAccum) >= 8 || std::abs(dy) >= 8) gTouchMoved = true;
	if (!gTouchMoved) return;
	int step = touchStepPx();
	while (gTouchAccum >= step) { gTouchAccum -= step; scrollActive(-1); }
	while (gTouchAccum <= -step) { gTouchAccum += step; scrollActive(1); }
}

static void handleTouchUp(int x, int y)
{
	if (gTouchDrag && gTouchHasPending && !gTouchMoved)
	{
		const SDL_Rect& r = gTouchPending.r;
		if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) handleHit(gTouchPending, x);
	}
	gTouchDrag = false;
	gTouchHasPending = false;
	gTouchMoved = false;
	gTouchAccum = 0;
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
	auto* m = new TouchMsg{p.kind == BtPointer::Down ? 0 : (p.kind == BtPointer::Up ? 2 : 1), p.x, p.y};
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

static void onSigTerm(int) { gSigTerm = 1; }
static void onSigCont(int) { gSigCont = 1; }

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
	sbLoadSettings();
	btLog("sb: prefs skip=%d categories=0x%02x", gSbPrefEnabled ? 1 : 0, gSbPrefMask);
	pollBananaOsd(0); // remember the existing /run/banana/osd stamp so old levels are ignored
	gYt.setAuth(&gAuth);
	gAuth.init(gStateDir);
	gWatch.init(&gAuth);
	gUpdater.init(gStateDir, BT_VERSION);
	gUpdater.check(); // background check; silent on failure, result shown in Settings > Updates
	gAuthSeenVersion = gAuth.version();
	gAuthWasSignedIn = gAuth.signedIn();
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

	gRen = SDL_CreateRenderer(gBottom, -1, SDL_RENDERER_ACCELERATED);
	if (!gRen) gRen = SDL_CreateRenderer(gBottom, -1, SDL_RENDERER_SOFTWARE);
	if (!gRen)
	{
		btLog("fatal: bottom renderer: %s", SDL_GetError());
		return 1;
	}
	SDL_RendererInfo ri{};
	SDL_GetRendererInfo(gRen, &ri);
	int ow = 0, oh = 0;
	SDL_GetRendererOutputSize(gRen, &ow, &oh);
	gUiScale = std::max(0.5f, std::min(ow / (float)UI_W, oh / (float)UI_H));
	SDL_RenderSetLogicalSize(gRen, UI_W, UI_H);
	btLog("renderer: %s output=%dx%d scale=%.2f", ri.name ? ri.name : "?", ow, oh, gUiScale);

	std::string fontsDir = gAppRoot + "/share/bananatube/fonts";
	std::string inter = fontsDir + "/Inter-Regular.ttf";
	std::string interBold = fontsDir + "/Inter-Bold.ttf";
	auto openFont = [&](const std::string& path, int base) -> TTF_Font* {
		int px = std::max(8, (int)lround(base * gUiScale));
		TTF_Font* f = TTF_OpenFont(path.c_str(), px);
		if (!f) btLog("font: %s (%d px): %s", path.c_str(), px, TTF_GetError());
		return f;
	};
	gFTitle = openFont(interBold, 24);
	gFBig = openFont(interBold, 18);
	gFMed = openFont(inter, 16);
	gFSmall = openFont(inter, 13);
	if (!gFTitle || !gFBig || !gFMed || !gFSmall)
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
			else if (k == "quality") gQuality = atoi(v.c_str()) >= 480 ? 480 : 360;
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
		}
		if (gAutoHasCfg)
			btLog("autotest: url_len=%zu quality=%d bench=%d seek=%.1f actions=%zu client=%s start=%s query='%s' video=%s channel=%s topic=%d",
			      gUrlText.size(), gQuality, gBench ? 1 : 0, gAutoSeek, gAutoActions.size(),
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
		if (!gAuth.signedIn()) gHomeTopic = std::max(0, std::min(HOME_TOPIC_COUNT - 1, gAutoTopic));
		goHome();
	}
	else if (gAutoStartPage == "settings")
	{
		sbOpenSettings();
		if (gAutoTab == "features") settingsTabSet(1);
		else if (gAutoTab == "account") settingsTabSet(2);
		else if (gAutoTab == "updates") settingsTabSet(3);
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

	int rc = 0;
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
		if (gAutoPlayPending)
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
		}
		gExtractor.poll();
		processExtractor();
		gPlayer.pump();
		processPlayerEvents();
		if (gState == ST_PLAYING && gMediaLoaded)
			gWatch.progress(gPlayer.position(), !gPlayer.paused() && !gPlayer.buffering());
		refreshBrowsePoll();

		long long now = btNowMs();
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
		// HTTP 403/410 from googlevideo (expired/denied stream URL, or a rejected Range request): re-extract once
		// immediately and resume at the current position, before mpv's silent read retries turn into a stall.
		if (gState == ST_PLAYING && gMediaLoaded && gHttp.authErrorSeq() != gLoadAuthSeq && !gPlayer.paused())
		{
			gLoadAuthSeq = gHttp.authErrorSeq();
			btLog("app: stream HTTP 403/410 at %.1f s", gPlayer.position());
			if (!gRetryUsed)
			{
				refreshStream("Stream denied (HTTP 403) - refreshing link");
			}
			else
			{
				gState = ST_ERROR;
				gErrorMsg = "Stream URL expired or denied (HTTP 403). Press Y to retry.";
				gBottomDirty = true;
			}
		}
		// Stall watchdog: mpv silently retries failed reads; if the stream is returning errors (expired/denied URL,
		// persistent 403, dropped Wi-Fi) re-extract once and resume at the current position instead of hanging.
		if (gState == ST_PLAYING && gMediaLoaded)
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
						gState = ST_ERROR;
						gErrorMsg = "Playback stalled: stream requests failed. Press Y to retry.";
						gBottomDirty = true;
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
						gState = ST_ERROR;
						gErrorMsg = "Playback stalled. Press Y to retry.";
						gBottomDirty = true;
						btLog("app: playback stalled at %.1f s", pp);
					}
				}
			}
		}
		// SponsorBlock: consume async lookup result, run scripted test actions, auto-skip, expire toasts
		{
			uint64_t sv = gSb.version();
			if (sv != gSbSeenVersion)
			{
				gSbSeenVersion = sv;
				if (!gCurrentVideoId.empty() && gSb.currentVideoId() == gCurrentVideoId)
					sbApplyServiceResult(gCurrentVideoId);
			}
			if (gState == ST_PLAYING && gMediaLoaded && gAutoLoadedAtMs > 0 && !gAutoActions.empty())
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
					else if (a == "speed") cycleSpeed();
					else if (a == "volup") adjustVideoVolume(5);
					else if (a == "voldown") adjustVideoVolume(-5);
					else if (a == "q360") applyQualityChoice(360);
					else if (a == "q480") applyQualityChoice(480);
					else if (a == "qualitymenu") { gQualityMenu = true; gQualitySel = gQuality >= 480 ? 1 : 0; gBottomDirty = true; }
					else if (a == "pause") { gPlayer.togglePause(); gVideoNeedsRedraw = true; gBottomDirty = true; }
					else if (a == "audio") toggleAudioOnly();
					else if (a == "like") toggleLikeCurrent();
					else if (a == "save") toggleSaveCurrent();
					else if (a == "home") { gState = ST_HOME; gBottomDirty = true; }
					else if (a == "back") { stopPlayback(); }
				}
			}
			if (gState == ST_PLAYING && gMediaLoaded)
			{
				SbProposal p;
				double dur = gPlayer.duration() > 0 ? gPlayer.duration() : gMedia.duration;
				if (gSbSkip.poll(gPlayer.position(), dur, gPlayer.paused(), gPlayer.buffering(), gPlayer.seeking(), now, p))
				{
					bool ok = gPlayer.seekAbsolute(p.seekTo);
					gSbSkip.commit(p, ok, now);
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
		bool needDraw = gBottomDirty;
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
		if (needDraw) drawBottom();

		// top screen: video (or audio-only dark) with the instruction overlay, browsing artwork with overlay, or dark + overlay
		if (gState == ST_PLAYING)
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

		if (gHeldDir != LB_NONE && gState == ST_IDLE && now >= gNextRepeatMs)
		{
			pressButton(gHeldDir);
			gNextRepeatMs = now + 110;
		}

		// compute wait timeout
		int timeout = 100;
		if (gState == ST_RESOLVING) timeout = 30;
		else if (gHeldDir != LB_NONE && gState == ST_IDLE) timeout = 20;
		else if (gState == ST_PLAYING) timeout = 100;
		if (gBottomDirty || needDraw) timeout = 0;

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
							if (gState == ST_PLAYING && !gPlayer.audioOnly()) renderVideo(true);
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
					if (gState == ST_PLAYING && !gPlayer.audioOnly()) renderVideo();
				}
				else if (ev.type == EV_TOUCH)
				{
					auto* m = (TouchMsg*)ev.user.data1;
					if (m)
					{
						int tx = (int)lround(m->x * UI_W), ty = (int)lround(m->y * UI_H);
						if (m->kind == 0) handleTouchDown(tx, ty);
						else if (m->kind == 1) handleTouchMove(tx, ty);
						else handleTouchUp(tx, ty);
						delete m;
					}
				}
			} while (SDL_PollEvent(&ev));
		}
	}

	btLog("bananatube: shutting down");
	int finalCode = gExitCode ? gExitCode : rc;
	if (gState == ST_PLAYING || (gState == ST_SB_SETTINGS && gSbReturnState == ST_PLAYING))
		gWatch.finish(gPlayer.position());
	gUpdater.shutdown();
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
	gPlayer.shutdown();
	touch.stop();
	SDL_GL_MakeCurrent(gTop, gGl);
	if (gTopGlOk) topGlShutdown();
	if (gRen) SDL_DestroyRenderer(gRen);
	if (gBottom) SDL_DestroyWindow(gBottom);
	if (gGl) SDL_GL_DeleteContext(gGl);
	if (gTop) SDL_DestroyWindow(gTop);
	if (gFTitle) TTF_CloseFont(gFTitle);
	if (gFBig) TTF_CloseFont(gFBig);
	if (gFMed) TTF_CloseFont(gFMed);
	if (gFSmall) TTF_CloseFont(gFSmall);
	TTF_Quit();
	SDL_Quit();
	btLog("bananatube: exit %d", finalCode);
	return finalCode;
}
