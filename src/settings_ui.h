// BananaTube Settings redesign pure rules/geometry helpers (host-testable, no SDL dependencies).
#pragma once
#include "updater.h"
#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace setui {

constexpr int kTabCount = 5;
enum Tab { TAB_SPONSOR = 0, TAB_FEATURES = 1, TAB_ACCOUNT = 2, TAB_UPDATES = 3, TAB_KIDS = 4 };

constexpr int kTabBarX = 0, kTabBarY = 682, kTabBarW = 1024, kTabBarH = 86;
constexpr int kTabActiveBarW = 140, kTabActiveBarH = 6;
constexpr int kBackX = 32, kBackY = 24, kBackW = 88, kBackH = 88;
constexpr int kHeaderX = 144, kHeaderBaselineY = 80;
constexpr int kMessageX = 262, kMessageY = 548, kMessageW = 500, kMessageH = 64;
constexpr int kMessageMs = 2200;
constexpr int kSheetRadius = 32;
constexpr int kSheetCloseX = 812, kSheetCloseYOffset = 24, kSheetCloseW = 180, kSheetCloseH = 76;

inline int tabLeftX(int tab) { return (tab * kTabBarW) / kTabCount; }
inline int tabRightX(int tab) { return ((tab + 1) * kTabBarW) / kTabCount; }
inline const char* tabName(int tab)
{
	switch (tab)
	{
	case TAB_SPONSOR: return "SponsorBlock";
	case TAB_FEATURES: return "Features";
	case TAB_ACCOUNT: return "Account";
	case TAB_UPDATES: return "Updates";
	case TAB_KIDS: return "Kids";
	default: return "";
	}
}
inline int tabAt(int x, int y)
{
	if (y < kTabBarY || y >= kTabBarY + kTabBarH) return -1;
	for (int i = 0; i < kTabCount; i++)
		if (x >= tabLeftX(i) && x < tabRightX(i)) return i;
	return -1;
}

enum Sheet {
	SHEET_NONE = 0,
	SHEET_SIGN_OUT,
	SHEET_PRIVACY,
	SHEET_UPDATES_ABOUT,
	SHEET_UPDATES_NOTES,
	SHEET_KIDS_PIN,
	SHEET_KIDS_CLEAR,
	SHEET_HISTORY_CLEAR
};
inline bool sheetIsConfirmation(int sheet)
{
	return sheet == SHEET_SIGN_OUT || sheet == SHEET_KIDS_CLEAR || sheet == SHEET_HISTORY_CLEAR;
}
inline int sheetTop(int sheet)
{
	switch (sheet)
	{
	case SHEET_SIGN_OUT: return 400;
	case SHEET_KIDS_CLEAR: return 400;
	case SHEET_HISTORY_CLEAR: return 400;
	case SHEET_KIDS_PIN: return 340;
	case SHEET_PRIVACY:
	case SHEET_UPDATES_ABOUT:
	case SHEET_UPDATES_NOTES: return 300;
	default: return 0;
	}
}
inline int sheetHeight(int sheet)
{
	int top = sheetTop(sheet);
	return top > 0 ? 768 - top : 0;
}
inline int sheetCloseY(int sheet) { return sheetTop(sheet) + kSheetCloseYOffset; }

// SponsorBlock grid: 4 rows x 2 cols, slot order is row-major. Slot 7 is the credit text slot.
// Category indices follow kSbCatNames: Sponsor(0), Self-promotion(1), Interaction(2), Intro(3), Outro(4), Preview(5), Filler(6).
inline int sbGridCategory(int slot)
{
	static const int kGrid[8] = {0, 1, 2, 3, 4, 5, 6, -1};
	return (slot >= 0 && slot < 8) ? kGrid[slot] : -1;
}
inline int sbGridSlotForCategory(int cat)
{
	static const int kSlots[7] = {0, 1, 2, 3, 4, 5, 6};
	return (cat >= 0 && cat < 7) ? kSlots[cat] : -1;
}
inline int sbGridCol(int slot) { return slot < 0 ? 0 : slot % 2; }
inline int sbGridRow(int slot) { return slot < 0 ? 0 : slot / 2; }

// Account view mapping. Status values mirror GoogleAuthService::Status.
enum AccountView { ACCT_SIGNED_OUT, ACCT_REQUESTING, ACCT_ENTER_CODE, ACCT_SIGNED_IN, ACCT_ERROR };
struct AccountUi {
	AccountView view = ACCT_SIGNED_OUT;
	bool networkWarning = false; // lost Wi-Fi while waiting for approval
	bool showRetry = false;      // primary button says Try again
};
inline AccountUi accountUi(int status, bool signedIn, bool networkTrouble)
{
	AccountUi ui;
	if (signedIn || status == 4) { ui.view = ACCT_SIGNED_IN; return ui; }
	if (status == 1) { ui.view = ACCT_REQUESTING; return ui; }
	if (status == 2 || status == 3)
	{
		ui.view = ACCT_ENTER_CODE;
		ui.networkWarning = networkTrouble;
		ui.showRetry = networkTrouble;
		return ui;
	}
	if (status == 5) { ui.view = ACCT_ERROR; ui.showRetry = true; return ui; }
	ui.view = ACCT_SIGNED_OUT;
	return ui;
}
inline std::string lowerAscii(std::string s)
{
	for (char& c : s) c = (char)std::tolower((unsigned char)c);
	return s;
}
inline std::string accountErrorMessage(const std::string& raw)
{
	std::string l = lowerAscii(raw);
	if (l.find("expired") != std::string::npos) return "Sign-in code expired. Try again.";
	if (l.find("access denied") != std::string::npos || l.find("access_denied") != std::string::npos)
		return "Google denied access. Try again.";
	if (l.find("network") != std::string::npos || l.find("timeout") != std::string::npos ||
	    l.find("could not resolve") != std::string::npos || l.find("failed to connect") != std::string::npos ||
	    l.find("couldn't connect") != std::string::npos || l.find("connection") != std::string::npos ||
	    l.find("ssl") != std::string::npos || l.find("recv failure") != std::string::npos ||
	    l.find("send failure") != std::string::npos)
		return "Couldn't reach Google. Check Wi-Fi and try again.";
	if (l.find("no refresh token") != std::string::npos) return "Google returned no sign-in token. Try again.";
	if (raw.empty() || l == "error" || l == "failed" || l == "unknown error")
		return "Couldn't reach Google. Check Wi-Fi and try again.";
	std::string text = raw;
	if (!text.empty()) text[0] = (char)std::toupper((unsigned char)text[0]);
	if (text.back() != '.' && text.back() != '!') text += ".";
	if (text.size() < 8 || text.rfind("Try", 0) == std::string::npos) text += " Try again.";
	return text;
}
inline const char* accountNetworkWarningText() { return "No Wi-Fi. Check your connection and try again."; }

// PIN UI mapping. purpose/stage mirror the existing in-memory enums (storage/hashing unchanged).
// purpose: 0 none, 1 open settings, 2 enable kids, 3 change pin, 4 remove pin, 5 exit kids
// stage: 0 verify, 1 create, 2 confirm
enum PinUiMode { PIN_MODE_CREATE, PIN_MODE_CONFIRM, PIN_MODE_UNLOCK, PIN_MODE_CHANGE, PIN_MODE_REMOVE };
struct PinUiInfo {
	PinUiMode mode = PIN_MODE_UNLOCK;
	const char* title = "Enter parent PIN";
	const char* reason = "Parent settings are locked in Kids mode";
};
inline PinUiInfo pinUiInfo(int purpose, int stage, bool configured)
{
	PinUiInfo info;
	if (stage == 2)
	{
		info.mode = PIN_MODE_CONFIRM;
		info.title = "Confirm parent PIN";
		info.reason = "Enter the same 4-digit PIN again";
		return info;
	}
	if (stage == 1)
	{
		info.mode = PIN_MODE_CREATE;
		info.title = "Create parent PIN";
		info.reason = (purpose == 3 && configured) ? "Choose a new 4-digit PIN" : "Choose a 4-digit PIN";
		return info;
	}
	if (purpose == 4)
	{
		info.mode = PIN_MODE_REMOVE;
		info.reason = "Enter current PIN to remove it";
	}
	else if (purpose == 3)
	{
		info.mode = PIN_MODE_CHANGE;
		info.reason = "Enter current PIN to change it";
	}
	else if (purpose == 5)
	{
		info.mode = PIN_MODE_UNLOCK;
		info.reason = "Enter PIN to exit Kids mode";
	}
	else if (purpose == 2)
	{
		info.mode = PIN_MODE_UNLOCK;
		info.reason = configured ? "Enter parent PIN to turn on Kids mode" : "Choose a 4-digit PIN";
	}
	else
	{
		info.mode = PIN_MODE_UNLOCK;
		info.reason = "Parent settings are locked in Kids mode";
	}
	return info;
}
constexpr int kPinMaxFails = 5;
constexpr long long kPinLockMs = 30000;
inline int pinLockSeconds(long long lockUntil, long long now)
{
	if (lockUntil <= now) return 0;
	return (int)((lockUntil - now + 999) / 1000);
}
inline int pinFailsAfterAttempt(bool match, int failsBefore)
{
	return match ? 0 : failsBefore + 1;
}
inline bool pinShouldLock(bool match, int failsBefore)
{
	return !match && failsBefore + 1 >= kPinMaxFails;
}
// 4x3 keypad row-major: rows 0-2 digits 1-9, row3 Clear / 0 / Backspace.
// Returns 0-9 for a digit, -1 for Clear, -2 for Backspace, -3 for invalid.
inline int pinKeyCode(int row, int col)
{
	if (row < 0 || row > 3 || col < 0 || col > 2) return -3;
	if (row < 3) return row * 3 + col + 1;
	if (col == 0) return -1;
	if (col == 1) return 0;
	return -2;
}
inline const char* pinKeyLabel(int row, int col)
{
	static const char* kDigits[9] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
	int code = pinKeyCode(row, col);
	if (code >= 1 && code <= 9) return kDigits[code - 1];
	if (code == 0) return "0";
	if (code == -1) return "Clear";
	return "";
}

// Kids Home category lists. selected is the ordered On Home list; order is the full saved order.
struct CategoryColumns {
	std::vector<std::string> on;
	std::vector<std::string> hidden;
};
inline bool containsId(const std::vector<std::string>& v, const std::string& id)
{
	return std::find(v.begin(), v.end(), id) != v.end();
}
inline CategoryColumns categoryColumns(const std::vector<std::string>& selected, const std::vector<std::string>& order)
{
	CategoryColumns out;
	for (const auto& id : selected)
		if (!id.empty() && !containsId(out.on, id)) out.on.push_back(id);
	for (const auto& id : order)
		if (!id.empty() && !containsId(out.on, id) && !containsId(out.hidden, id)) out.hidden.push_back(id);
	return out;
}
inline std::vector<std::string> categoryHide(std::vector<std::string> selected, const std::string& id)
{
	selected.erase(std::remove(selected.begin(), selected.end(), id), selected.end());
	return selected;
}
inline std::vector<std::string> categoryAdd(std::vector<std::string> selected, const std::string& id)
{
	if (!id.empty() && !containsId(selected, id)) selected.push_back(id);
	return selected;
}
inline std::vector<std::string> categoryMove(std::vector<std::string> selected, int from, int to)
{
	if (from < 0 || from >= (int)selected.size()) return selected;
	int maxIdx = (int)selected.size() - 1;
	to = std::max(0, std::min(maxIdx, to));
	if (to == from) return selected;
	std::string id = selected[(size_t)from];
	selected.erase(selected.begin() + from);
	selected.insert(selected.begin() + to, id);
	return selected;
}
inline std::vector<std::string> categoryPersistOrder(const std::vector<std::string>& on,
                                                      const std::vector<std::string>& order)
{
	std::vector<std::string> out = on;
	for (const auto& id : order)
		if (!id.empty() && !containsId(out, id)) out.push_back(id);
	return out;
}
// Visible rows in the two category columns (y176..736 with 94 px pitch and 84 px rows).
constexpr int kCatListTop = 176, kCatListClipBottom = 736, kCatRowH = 84, kCatRowPitch = 94;
constexpr int kCatVisibleArea = kCatListClipBottom - kCatListTop; // 560
inline int categoryContentHeight(int count)
{
	if (count <= 0) return 0;
	return (count - 1) * kCatRowPitch + kCatRowH;
}
inline int categoryMaxScroll(int count)
{
	return std::max(0, categoryContentHeight(count) - kCatVisibleArea);
}
inline int categoryVisibleRows() { return 6; } // 176, 270, 364, 458, 552, 646 -> bottom 730 < 736

// Updates presentation rules.
enum UpdateAction { UACT_NONE = 0, UACT_CHECK, UACT_DOWNLOAD, UACT_RESTART, UACT_RETRY_CHECK, UACT_RETRY_DOWNLOAD };
struct UpdateLayout {
	bool downloading = false;
	bool twoButtons = false;
	UpdateAction singleAction = UACT_NONE;
	const char* singleLabel = "";
	bool singleEnabled = false;
	bool singlePrimary = false;
	UpdateAction leftAction = UACT_NONE;
	const char* leftLabel = "";
	bool leftEnabled = false;
	bool leftPrimary = false;
	UpdateAction rightAction = UACT_NONE;
	const char* rightLabel = "";
	bool rightEnabled = false;
	bool rightPrimary = false;
	bool showWhatsNew = false;
};
inline UpdateLayout updateLayout(UpdateService::State st, bool hasVersion, bool hasNotes)
{
	UpdateLayout u;
	switch (st)
	{
	case UpdateService::State::Idle:
		u.singleAction = UACT_CHECK; u.singleLabel = "Check for updates"; u.singleEnabled = true;
		break;
	case UpdateService::State::Checking:
		u.singleAction = UACT_NONE; u.singleLabel = "Checking..."; u.singleEnabled = false;
		break;
	case UpdateService::State::UpToDate:
		u.singleAction = UACT_CHECK; u.singleLabel = "Check for updates"; u.singleEnabled = true;
		break;
	case UpdateService::State::Available:
		u.twoButtons = true;
		u.leftAction = UACT_CHECK; u.leftLabel = "Check again"; u.leftEnabled = true;
		u.rightAction = UACT_DOWNLOAD; u.rightLabel = "Download & install"; u.rightEnabled = true; u.rightPrimary = true;
		u.showWhatsNew = hasNotes;
		break;
	case UpdateService::State::Downloading:
		u.downloading = true;
		u.showWhatsNew = hasNotes;
		break;
	case UpdateService::State::Ready:
		u.singleAction = UACT_RESTART; u.singleLabel = "Restart & update"; u.singleEnabled = true; u.singlePrimary = true;
		u.showWhatsNew = hasNotes;
		break;
	case UpdateService::State::Failed:
		u.singleAction = hasVersion ? UACT_RETRY_DOWNLOAD : UACT_RETRY_CHECK;
		u.singleLabel = "Try again"; u.singleEnabled = true;
		u.showWhatsNew = hasVersion && hasNotes;
		break;
	}
	return u;
}
inline bool updateCheckAllowed(UpdateService::State st)
{
	return st != UpdateService::State::Checking && st != UpdateService::State::Downloading && st != UpdateService::State::Ready;
}
inline std::string updateErrorTitle(const std::string& msg)
{
	if (msg.empty()) return "Update failed";
	size_t pos = msg.find(" - ");
	if (pos != std::string::npos) return msg.substr(0, pos);
	return msg;
}
inline std::string updateErrorDetail(const std::string& msg, const std::string& installed)
{
	std::string detail;
	size_t pos = msg.find(" - ");
	if (pos != std::string::npos) detail = msg.substr(pos + 3);
	if (!detail.empty()) detail[0] = (char)std::toupper((unsigned char)detail[0]);
	if (detail.empty()) detail = "Press Try again to retry";
	if (detail.back() != '.') detail += ".";
	return detail + " Installed " + installed + ".";
}
inline std::string whatsNewTitle(const std::string& version)
{
	return version.empty() ? "What's new" : ("What's new in " + version);
}

} // namespace setui
