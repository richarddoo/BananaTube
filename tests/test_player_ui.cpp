// Unit tests for the pure player-screen rules in src/player_ui.h.
// Build and run with: python tests/run_player_ui_tests.py
#include "player_ui.h"
#include "blocked_topics.h"
#include "details_ui.h"
#include "list_scroll.h"
#include "settings_ui.h"
#include "shorts_ui.h"
#include "search_ui.h"
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

static int gFailures = 0;
static int gChecks = 0;

#define CHECK(cond)                                                              \
	do                                                                           \
	{                                                                            \
		gChecks++;                                                               \
		if (!(cond))                                                             \
		{                                                                        \
			gFailures++;                                                         \
			std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		}                                                                        \
	} while (0)

static bool near(double a, double b, double eps = 1e-9)
{
	return std::fabs(a - b) <= eps;
}

static void testFormatTime()
{
	CHECK(playui::formatTime(0.0) == "0:00");
	CHECK(playui::formatTime(0.99) == "0:00");
	CHECK(playui::formatTime(9.9) == "0:09");
	CHECK(playui::formatTime(59.99) == "0:59");
	CHECK(playui::formatTime(60.0) == "1:00");
	CHECK(playui::formatTime(61.7) == "1:01");
	CHECK(playui::formatTime(599.9) == "9:59");
	CHECK(playui::formatTime(3599.9) == "59:59");
	CHECK(playui::formatTime(3600.0) == "1:00:00");
	CHECK(playui::formatTime(3661.9) == "1:01:01");
	CHECK(playui::formatTime(36000.0) == "10:00:00");
	CHECK(playui::formatTime(359999.0) == "99:59:59");
	// Negative, NaN and infinite positions show a stable 0:00.
	CHECK(playui::formatTime(-0.5) == "0:00");
	CHECK(playui::formatTime(-100.0) == "0:00");
	CHECK(playui::formatTime(std::numeric_limits<double>::quiet_NaN()) == "0:00");
	CHECK(playui::formatTime(std::numeric_limits<double>::infinity()) == "0:00");
	CHECK(playui::formatTime(-std::numeric_limits<double>::infinity()) == "0:00");
}

static void testSeekClamping()
{
	// Absolute clamping inside a normal video.
	CHECK(near(playui::clampSeekTarget(30.0, 100.0), 30.0));
	CHECK(near(playui::clampSeekTarget(0.0, 100.0), 0.0));
	CHECK(near(playui::clampSeekTarget(-15.0, 100.0), 0.0));
	CHECK(near(playui::clampSeekTarget(100.0, 100.0), 99.95));
	CHECK(near(playui::clampSeekTarget(500.0, 100.0), 99.95));
	CHECK(near(playui::clampSeekTarget(1234.0, 487.57), 487.52));
	// Targets end slightly before the end so the final frame is still reachable.
	CHECK(near(playui::clampSeekTarget(0.05, 0.05), 0.0));
	CHECK(near(playui::clampSeekTarget(0.10, 0.03), 0.0));
	// Bad inputs never produce NaN/negative targets.
	CHECK(near(playui::clampSeekTarget(std::numeric_limits<double>::quiet_NaN(), 100.0), 0.0));
	CHECK(near(playui::clampSeekTarget(-std::numeric_limits<double>::infinity(), 100.0), 0.0));
	CHECK(near(playui::clampSeekTarget(std::numeric_limits<double>::infinity(), 100.0), 0.0));
	// Live streams have duration <= 0 (or unknown): only clamp at 0.
	CHECK(near(playui::clampSeekTarget(30.0, 0.0), 30.0));
	CHECK(near(playui::clampSeekTarget(30.0, -1.0), 30.0));
	CHECK(near(playui::clampSeekTarget(30.0, std::numeric_limits<double>::quiet_NaN()), 30.0));
	CHECK(near(playui::clampSeekTarget(30.0, std::numeric_limits<double>::infinity()), 30.0));
	CHECK(near(playui::clampSeekTarget(-5.0, 0.0), 0.0));

	// Relative seeks (D-pad left/right, L2/R2, SponsorBlock) clamp both ends.
	CHECK(near(playui::relativeSeekTarget(50.0, 10.0, 100.0), 60.0));
	CHECK(near(playui::relativeSeekTarget(50.0, -10.0, 100.0), 40.0));
	CHECK(near(playui::relativeSeekTarget(2.0, -10.0, 100.0), 0.0));
	CHECK(near(playui::relativeSeekTarget(2.0, -30.0, 100.0), 0.0));
	CHECK(near(playui::relativeSeekTarget(95.0, 10.0, 100.0), 99.95));
	CHECK(near(playui::relativeSeekTarget(95.0, 30.0, 100.0), 99.95));
	CHECK(near(playui::relativeSeekTarget(487.3, 30.0, 487.57), 487.52));
	CHECK(near(playui::relativeSeekTarget(30.0, 10.0, 0.0), 40.0));
	CHECK(near(playui::relativeSeekTarget(30.0, -10.0, -1.0), 20.0));
	CHECK(near(playui::relativeSeekTarget(30.0, -50.0, 0.0), 0.0));
	CHECK(near(playui::relativeSeekTarget(-4.0, 10.0, 100.0), 10.0));
	CHECK(near(playui::relativeSeekTarget(std::numeric_limits<double>::quiet_NaN(), 10.0, 100.0), 10.0));
	CHECK(near(playui::relativeSeekTarget(25.0, std::numeric_limits<double>::quiet_NaN(), 100.0), 25.0));
	CHECK(near(playui::relativeSeekTarget(25.0, std::numeric_limits<double>::infinity(), 100.0), 25.0));
}

static void testUndo()
{
	playui::UndoState s;
	CHECK(!s.active);
	CHECK(!playui::undoAvailable(s, 0));
	double outPos = -1.0;
	bool outSb = true;
	CHECK(!playui::takeUndo(s, outPos, outSb, 0));

	// A recorded skip/seek stays available for the 5 s window and keeps its metadata.
	playui::recordUndo(s, 42.5, 1000, 5000, false);
	CHECK(s.active);
	CHECK(near(s.position, 42.5));
	CHECK(s.untilMs == 6000);
	CHECK(!s.sponsorSkip);
	CHECK(playui::undoAvailable(s, 1000));
	CHECK(playui::undoAvailable(s, 5999));
	CHECK(!playui::undoAvailable(s, 6000));
	CHECK(!playui::undoAvailable(s, 7000));

	// Taking it consumes it and returns the position/sponsor flag.
	CHECK(playui::takeUndo(s, outPos, outSb, 2000));
	CHECK(near(outPos, 42.5));
	CHECK(!outSb);
	CHECK(!s.active);
	CHECK(s.untilMs == 0);
	CHECK(!playui::takeUndo(s, outPos, outSb, 2000));

	// SponsorBlock skips are marked, and a second record overwrites the first.
	playui::recordUndo(s, 10.0, 100, 5000, true);
	playui::recordUndo(s, 20.0, 200, 5000, true);
	CHECK(playui::takeUndo(s, outPos, outSb, 300));
	CHECK(near(outPos, 20.0));
	CHECK(outSb);
	CHECK(!s.active);

	// An expired undo cannot be taken and is cleared while taking.
	playui::recordUndo(s, 5.0, 100, 1000, false);
	CHECK(playui::undoAvailable(s, 1099));
	CHECK(!playui::undoAvailable(s, 1100));
	CHECK(!playui::takeUndo(s, outPos, outSb, 1100));
	CHECK(!s.active);
	CHECK(s.untilMs == 0);

	// Invalid positions clamp to 0, negative windows expire immediately, and custom windows work.
	playui::recordUndo(s, -5.0, 10, 100, false);
	CHECK(near(s.position, 0.0));
	CHECK(playui::undoAvailable(s, 109));
	CHECK(!playui::undoAvailable(s, 110));
	playui::recordUndo(s, std::numeric_limits<double>::quiet_NaN(), 10, 100, false);
	CHECK(near(s.position, 0.0));
	playui::recordUndo(s, 3.0, 10, -50, false);
	CHECK(!playui::undoAvailable(s, 10));
	playui::recordUndo(s, 3.0, 10, 0, false);
	CHECK(!playui::undoAvailable(s, 10));

	// clearUndo resets every field.
	playui::recordUndo(s, 33.0, 500, 5000, true);
	playui::clearUndo(s);
	CHECK(!s.active);
	CHECK(near(s.position, 0.0));
	CHECK(s.untilMs == 0);
	CHECK(!s.sponsorSkip);
}

static void testMessagePriority()
{
	// The yellow headphone message always wins over the Undo skip pill.
	CHECK(playui::slotMessage(true, true) == playui::Message::Headphones);
	CHECK(playui::slotMessage(true, false) == playui::Message::Headphones);
	CHECK(playui::slotMessage(false, true) == playui::Message::Undo);
	CHECK(playui::slotMessage(false, false) == playui::Message::None);
}

static void testDetailsRules()
{
	// Account rules and Kids mode restrictions.
	CHECK(detailsui::actionRowMode(false, false) == detailsui::ActionRowMode::SignedOut);
	CHECK(detailsui::actionRowMode(true, false) == detailsui::ActionRowMode::SignedIn);
	CHECK(detailsui::actionRowMode(false, true) == detailsui::ActionRowMode::Kids);
	CHECK(detailsui::actionRowMode(true, true) == detailsui::ActionRowMode::Kids);
	CHECK(detailsui::localLikeSaveEnabled(false, false));
	CHECK(!detailsui::localLikeSaveEnabled(true, false));
	CHECK(!detailsui::localLikeSaveEnabled(false, true));
	CHECK(!detailsui::localLikeSaveEnabled(true, true));
	CHECK(detailsui::channelLinkEnabled(false));
	CHECK(!detailsui::channelLinkEnabled(true));
	CHECK(detailsui::downloadEnabled(false));
	CHECK(!detailsui::downloadEnabled(true));

	// Header fields omit missing counts and join with commas; local library state is not an input.
	CHECK(detailsui::joinFields({"14,266 views", "Dec 1, 2026", "145 likes", "4 dislikes"}) ==
	      "14,266 views, Dec 1, 2026, 145 likes, 4 dislikes");
	CHECK(detailsui::joinFields({"14 views", "", "likes"}) == "14 views, likes");
	CHECK(detailsui::joinFields({"", ""}).empty());
	CHECK(detailsui::joinFields({}).empty());
	CHECK(detailsui::joinFields({"10K views"}) == "10K views");

	// Message texts.
	CHECK(detailsui::likeMessage(true) == "Liked on this device");
	CHECK(detailsui::likeMessage(false) == "Like removed");
	CHECK(detailsui::saveMessage(true) == "Saved on this device");
	CHECK(detailsui::saveMessage(false) == "Removed from saved");

	// Description expand/scroll rules (4 collapsed lines, 10 expanded lines after enlarging the card).
	CHECK(detailsui::descriptionVisibleLines(false) == 4);
	CHECK(detailsui::descriptionVisibleLines(true) == 10);
	CHECK(detailsui::clampScroll(-5, 20, 4) == 0);
	CHECK(detailsui::clampScroll(999, 20, 4) == 16);
	CHECK(detailsui::clampScroll(4, 14, 10) == 4);
	CHECK(detailsui::clampScroll(2, 2, 4) == 0);
	CHECK(detailsui::clampScroll(2, 0, 4) == 0);
	CHECK(detailsui::clampScroll(1, 12, 0) == 1);

	// Download modal list rules for 0, 1, 4, 5 and 6 options.
	auto w0 = detailsui::modalWindow(0, 0, 4);
	CHECK(w0.top == 0 && w0.visible == 0);
	auto w1 = detailsui::modalWindow(1, 0, 4);
	CHECK(w1.top == 0 && w1.visible == 1);
	auto w4a = detailsui::modalWindow(4, 0, 4);
	CHECK(w4a.top == 0 && w4a.visible == 4);
	auto w4b = detailsui::modalWindow(4, 3, 4);
	CHECK(w4b.top == 0 && w4b.visible == 4);
	auto w5a = detailsui::modalWindow(5, 0, 4);
	CHECK(w5a.top == 0 && w5a.visible == 4);
	auto w5b = detailsui::modalWindow(5, 4, 4);
	CHECK(w5b.top == 1 && w5b.visible == 4);
	auto w6 = detailsui::modalWindow(6, 5, 4);
	CHECK(w6.top == 2 && w6.visible == 4);
	auto wneg = detailsui::modalWindow(-3, 2, 4);
	CHECK(wneg.top == 0 && wneg.visible == 0);
	auto wbadsel = detailsui::modalWindow(5, 99, 4);
	CHECK(wbadsel.top == 1 && wbadsel.visible == 4);
	CHECK(detailsui::modalMove(0, -1, 4) == 3);
	CHECK(detailsui::modalMove(0, 1, 4) == 1);
	CHECK(detailsui::modalMove(3, 1, 4) == 0);
	CHECK(detailsui::modalMove(4, 1, 5) == 0);
	CHECK(detailsui::modalMove(0, 1, 1) == 0);
	CHECK(detailsui::modalMove(0, -1, 0) == 0);
	CHECK(detailsui::modalMove(7, 1, 0) == 0);
}

static void testIdleRules()
{
	// Exhaustively compare idleEligible against the documented rule for all 2^7 input combinations.
	for (int mask = 0; mask < (1 << 7); mask++)
	{
		bool normalPlayer = mask & 1;
		bool controlsTab = mask & 2;
		bool mediaLoaded = mask & 4;
		bool paused = mask & 8;
		bool buffering = mask & 16;
		bool ended = mask & 32;
		bool sheetOpen = mask & 64;
		bool expect = normalPlayer && controlsTab && mediaLoaded && !paused && !buffering && !ended && !sheetOpen;
		CHECK(playui::idleEligible(normalPlayer, controlsTab, mediaLoaded, paused, buffering, ended, sheetOpen) == expect);
	}
	// The 8-second timer only fires for eligible playback with a known input timestamp.
	CHECK(!playui::idleDue(false, 1000, 100000, 8000));
	CHECK(!playui::idleDue(true, 0, 100000, 8000));
	CHECK(!playui::idleDue(true, -1, 100000, 8000));
	CHECK(!playui::idleDue(true, 1000, 8999, 8000));
	CHECK(playui::idleDue(true, 1000, 9000, 8000));
	CHECK(playui::idleDue(true, 1000, 9001, 8000));
	// Default window is 8 s and custom windows are supported.
	CHECK(!playui::idleDue(true, 1000, 8999));
	CHECK(playui::idleDue(true, 1000, 9000));
	CHECK(!playui::idleDue(true, 1000, 1499, 500));
	CHECK(playui::idleDue(true, 1000, 1500, 500));
	CHECK(playui::idleDue(true, 1, 1000000000000LL));
}

static void testSettingsRules()
{
	using namespace setui;
	// Tabs and active bar geometry.
	CHECK(kTabCount == 5);
	CHECK(std::string(tabName(TAB_SPONSOR)) == "SponsorBlock");
	CHECK(std::string(tabName(TAB_KIDS)) == "Kids");
	CHECK(kTabBarY == 682 && kTabBarH == 86);
	CHECK(tabLeftX(0) == 0 && tabLeftX(1) == 204 && tabLeftX(4) == 819 && tabRightX(4) == 1024);
	CHECK(tabAt(104, 700) == 0 && tabAt(512, 700) == 2 && tabAt(920, 700) == 4);
	CHECK(tabAt(1021, 700) == 4 && tabAt(1023, 700) == 4);
	CHECK(tabAt(104, 681) == -1 && tabAt(104, 768) == -1);
	CHECK(tabAt(5, 700) == 0 && tabAt(1022, 700) == 4);

	// Sheets.
	CHECK(sheetTop(SHEET_NONE) == 0 && sheetTop(SHEET_SIGN_OUT) == 400 && sheetTop(SHEET_KIDS_PIN) == 340);
	CHECK(sheetHeight(SHEET_SIGN_OUT) == 368 && sheetCloseY(SHEET_PRIVACY) == 324 && sheetCloseY(SHEET_KIDS_PIN) == 364);
	CHECK(sheetIsConfirmation(SHEET_SIGN_OUT) && sheetIsConfirmation(SHEET_KIDS_CLEAR));
	CHECK(!sheetIsConfirmation(SHEET_PRIVACY) && !sheetIsConfirmation(SHEET_UPDATES_ABOUT));
	CHECK(kSheetCloseX == 812 && kSheetCloseW == 180 && kSheetCloseH == 76);

	// SponsorBlock grid: 7 categories + credit slot, row-major.
	CHECK(sbGridCategory(0) == 0 && sbGridCategory(1) == 1 && sbGridCategory(2) == 2);
	CHECK(sbGridCategory(3) == 3 && sbGridCategory(4) == 4 && sbGridCategory(5) == 5);
	CHECK(sbGridCategory(6) == 6 && sbGridCategory(7) == -1 && sbGridCategory(-1) == -1 && sbGridCategory(8) == -1);
	for (int c = 0; c < 7; c++) CHECK(sbGridSlotForCategory(c) == c);
	CHECK(sbGridSlotForCategory(7) == -1 && sbGridSlotForCategory(-1) == -1);
	CHECK(sbGridCol(0) == 0 && sbGridCol(1) == 1 && sbGridCol(6) == 0 && sbGridCol(7) == 1);
	CHECK(sbGridRow(0) == 0 && sbGridRow(1) == 0 && sbGridRow(6) == 3 && sbGridRow(7) == 3);

	// Account view / error mapping.
	CHECK(accountUi(0, false, false).view == ACCT_SIGNED_OUT);
	CHECK(accountUi(1, false, false).view == ACCT_REQUESTING);
	CHECK(accountUi(2, false, false).view == ACCT_ENTER_CODE);
	CHECK(accountUi(3, false, false).view == ACCT_ENTER_CODE);
	CHECK(accountUi(4, false, false).view == ACCT_SIGNED_IN);
	CHECK(accountUi(5, false, false).view == ACCT_ERROR && accountUi(5, false, false).showRetry);
	CHECK(accountUi(0, true, false).view == ACCT_SIGNED_IN);
	auto net = accountUi(2, false, true);
	CHECK(net.view == ACCT_ENTER_CODE && net.networkWarning && net.showRetry);
	CHECK(!accountUi(2, false, false).networkWarning);
	CHECK(accountErrorMessage("Sign-in code expired - try again") == "Sign-in code expired. Try again.");
	CHECK(accountErrorMessage("expired_token") == "Sign-in code expired. Try again.");
	CHECK(accountErrorMessage("Access denied on Google") == "Google denied access. Try again.");
	CHECK(accountErrorMessage("access_denied") == "Google denied access. Try again.");
	CHECK(accountErrorMessage("network: Could not resolve host") == "Couldn't reach Google. Check Wi-Fi and try again.");
	CHECK(accountErrorMessage("Timeout was reached") == "Couldn't reach Google. Check Wi-Fi and try again.");
	CHECK(accountErrorMessage("Google returned no refresh token") == "Google returned no sign-in token. Try again.");
	CHECK(accountErrorMessage("Error") == "Couldn't reach Google. Check Wi-Fi and try again.");
	CHECK(accountErrorMessage("") == "Couldn't reach Google. Check Wi-Fi and try again.");
	CHECK(accountErrorMessage("Something odd happened") == "Something odd happened. Try again.");
	CHECK(std::string(accountNetworkWarningText()).find("No Wi-Fi") != std::string::npos);

	// PIN UI modes, keys, lockout.
	auto p = pinUiInfo(1, 0, true);
	CHECK(p.mode == PIN_MODE_UNLOCK && std::string(p.title) == "Enter parent PIN");
	CHECK(std::string(p.reason) == "Parent settings are locked in Kids mode");
	CHECK(pinUiInfo(3, 0, true).mode == PIN_MODE_CHANGE);
	CHECK(std::string(pinUiInfo(3, 0, true).reason) == "Enter current PIN to change it");
	CHECK(pinUiInfo(4, 0, true).mode == PIN_MODE_REMOVE);
	CHECK(std::string(pinUiInfo(4, 0, true).reason) == "Enter current PIN to remove it");
	CHECK(std::string(pinUiInfo(5, 0, true).reason) == "Enter PIN to exit Kids mode");
	CHECK(pinUiInfo(3, 1, true).mode == PIN_MODE_CREATE && std::string(pinUiInfo(3, 1, true).reason) == "Choose a new 4-digit PIN");
	CHECK(std::string(pinUiInfo(3, 1, false).reason) == "Choose a 4-digit PIN");
	CHECK(pinUiInfo(2, 1, false).mode == PIN_MODE_CREATE && std::string(pinUiInfo(2, 1, false).reason) == "Choose a 4-digit PIN");
	CHECK(pinUiInfo(2, 2, false).mode == PIN_MODE_CONFIRM);
	CHECK(std::string(pinUiInfo(2, 2, false).title) == "Confirm parent PIN");
	CHECK(pinUiInfo(2, 0, true).mode == PIN_MODE_UNLOCK);
	for (int r = 0; r < 4; r++)
		for (int c = 0; c < 3; c++)
		{
			int code = pinKeyCode(r, c);
			if (r < 3) CHECK(code == r * 3 + c + 1);
			if (r == 3 && c == 0) CHECK(code == -1 && std::string(pinKeyLabel(r, c)) == "Clear");
			if (r == 3 && c == 1) CHECK(code == 0 && std::string(pinKeyLabel(r, c)) == "0");
			if (r == 3 && c == 2) CHECK(code == -2 && std::string(pinKeyLabel(r, c)).empty());
		}
	CHECK(pinKeyCode(-1, 0) == -3 && pinKeyCode(4, 0) == -3 && pinKeyCode(0, 3) == -3);
	CHECK(pinLockSeconds(31000, 1000) == 30);
	CHECK(pinLockSeconds(31000, 30999) == 1);
	CHECK(pinLockSeconds(31000, 31000) == 0);
	CHECK(pinLockSeconds(0, 5000) == 0);
	CHECK(pinFailsAfterAttempt(true, 4) == 0 && pinFailsAfterAttempt(false, 0) == 1);
	CHECK(!pinShouldLock(false, 3) && pinShouldLock(false, 4) && !pinShouldLock(true, 4));
	CHECK(kPinMaxFails == 5 && kPinLockMs == 30000);

	// Category columns and operations.
	auto cols = categoryColumns({"songs", "abc", "songs"}, {"songs", "abc", "space", "vehicles"});
	CHECK(cols.on.size() == 2 && cols.on[0] == "songs" && cols.on[1] == "abc");
	CHECK(cols.hidden.size() == 2 && cols.hidden[0] == "space" && cols.hidden[1] == "vehicles");
	// All hidden is supported.
	auto allHidden = categoryColumns({}, {"songs", "abc", "space"});
	CHECK(allHidden.on.empty() && allHidden.hidden.size() == 3);
	CHECK(categoryHide({"a", "b", "c"}, "b") == std::vector<std::string>({"a", "c"}));
	CHECK(categoryHide({"a"}, "a").empty());
	CHECK(categoryAdd({"a", "b"}, "c") == std::vector<std::string>({"a", "b", "c"}));
	CHECK(categoryAdd({"a", "b"}, "a") == std::vector<std::string>({"a", "b"}));
	auto mv = categoryMove({"a", "b", "c", "d"}, 1, 3);
	CHECK(mv == std::vector<std::string>({"a", "c", "d", "b"}));
	auto mv2 = categoryMove({"a", "b", "c"}, 2, 0);
	CHECK(mv2 == std::vector<std::string>({"c", "a", "b"}));
	CHECK(categoryMove({"a", "b"}, -1, 0) == std::vector<std::string>({"a", "b"}));
	CHECK(categoryMove({"a", "b"}, 5, 0) == std::vector<std::string>({"a", "b"}));
	CHECK(categoryMove({"a", "b"}, 0, 99) == std::vector<std::string>({"b", "a"}));
	auto po = categoryPersistOrder({"b", "a"}, {"a", "b", "c", "d"});
	CHECK(po == std::vector<std::string>({"b", "a", "c", "d"}));
	auto po2 = categoryPersistOrder({}, {"a", "b", "c"});
	CHECK(po2 == std::vector<std::string>({"a", "b", "c"}));
	CHECK(categoryContentHeight(0) == 0 && categoryContentHeight(1) == 84);
	CHECK(categoryContentHeight(6) == 554 && categoryMaxScroll(6) == 0);
	CHECK(categoryContentHeight(10) == 930 && categoryMaxScroll(10) == 370);
	CHECK(categoryMaxScroll(18) == 1122 && categoryVisibleRows() == 6);

	// Update action states and repeated-press gating.
	using US = UpdateService::State;
	auto idle = updateLayout(US::Idle, false, false);
	CHECK(idle.singleAction == UACT_CHECK && std::string(idle.singleLabel) == "Check for updates" && idle.singleEnabled);
	auto chk = updateLayout(US::Checking, false, false);
	CHECK(chk.singleAction == UACT_NONE && std::string(chk.singleLabel) == "Checking..." && !chk.singleEnabled);
	auto up = updateLayout(US::UpToDate, true, true);
	CHECK(up.singleAction == UACT_CHECK && std::string(up.singleLabel) == "Check for updates" && !up.showWhatsNew);
	auto av = updateLayout(US::Available, true, true);
	CHECK(av.twoButtons && av.leftAction == UACT_CHECK && std::string(av.leftLabel) == "Check again");
	CHECK(av.rightAction == UACT_DOWNLOAD && std::string(av.rightLabel) == "Download & install" && av.rightPrimary && av.showWhatsNew);
	auto dl = updateLayout(US::Downloading, true, true);
	CHECK(dl.downloading && !dl.twoButtons && dl.singleAction == UACT_NONE && dl.showWhatsNew);
	auto rdy = updateLayout(US::Ready, true, true);
	CHECK(rdy.singleAction == UACT_RESTART && std::string(rdy.singleLabel) == "Restart & update" && rdy.singlePrimary && rdy.showWhatsNew);
	auto failCheck = updateLayout(US::Failed, false, false);
	CHECK(failCheck.singleAction == UACT_RETRY_CHECK && std::string(failCheck.singleLabel) == "Try again" && !failCheck.singlePrimary);
	auto failDl = updateLayout(US::Failed, true, false);
	CHECK(failDl.singleAction == UACT_RETRY_DOWNLOAD && failDl.singleEnabled);
	CHECK(!updateCheckAllowed(US::Checking) && !updateCheckAllowed(US::Downloading) && !updateCheckAllowed(US::Ready));
	CHECK(updateCheckAllowed(US::Idle) && updateCheckAllowed(US::UpToDate) && updateCheckAllowed(US::Available) && updateCheckAllowed(US::Failed));
	CHECK(updateErrorTitle("Could not reach GitHub - check Wi-Fi and try again") == "Could not reach GitHub");
	CHECK(updateErrorDetail("Could not reach GitHub - check Wi-Fi and try again", "0.9.10") ==
	      "Check Wi-Fi and try again. Installed 0.9.10.");
	CHECK(updateErrorTitle("Update checksum mismatch - nothing was changed") == "Update checksum mismatch");
	CHECK(updateErrorDetail("Update checksum mismatch - nothing was changed", "0.9.10") ==
	      "Nothing was changed. Installed 0.9.10.");
	CHECK(updateErrorTitle("") == "Update failed");
	CHECK(whatsNewTitle("0.9.10") == "What's new in 0.9.10" && whatsNewTitle("") == "What's new");
}

static void testShortsRules()
{
	using namespace shortsui;
	using NP = NextPrefetch;

	// Status line first-match priority and all four messages.
	CHECK(std::string(statusLine(true, true, NP::Ready)) == "Loading video");
	CHECK(std::string(statusLine(true, false, NP::Failed)) == "Loading video");
	CHECK(std::string(statusLine(false, true, NP::Ready)) == "Next Short ready");
	CHECK(std::string(statusLine(false, true, NP::Resolving)) == "Next Short loading");
	CHECK(std::string(statusLine(false, true, NP::Downloading)) == "Next Short loading");
	CHECK(std::string(statusLine(false, true, NP::Failed)) == "Next Short will stream");
	CHECK(std::string(statusLine(false, true, NP::Missing)).empty());
	CHECK(std::string(statusLine(false, false, NP::Ready)).empty());
	// "Ready" is only reported for a completed prefetch, never for in-flight work.
	CHECK(std::string(statusLine(false, true, NP::Downloading)) != "Next Short ready");
	CHECK(std::string(statusLine(false, true, NP::Resolving)) != "Next Short ready");

	// Previous is disabled on the first Short, enabled afterwards.
	CHECK(!previousEnabled(0));
	CHECK(previousEnabled(1));
	CHECK(previousEnabled(7));
	CHECK(!previousEnabled(-1));
	// Play/pause is disabled while loading and while an error is shown.
	CHECK(playPauseEnabled(false, false));
	CHECK(!playPauseEnabled(true, false));
	CHECK(!playPauseEnabled(false, true));
	CHECK(!playPauseEnabled(true, true));

	// B closes comments first, then exits Shorts.
	CHECK(actionOnB(true) == BAction::CloseComments);
	CHECK(actionOnB(false) == BAction::ExitShorts);

	// A retries only while an error is showing; otherwise toggles pause or is inert.
	CHECK(actionOnA(true, false, false, false, false) == AAction::RetryFeed);
	CHECK(actionOnA(false, true, true, false, false) == AAction::RetryComments);
	CHECK(actionOnA(false, true, false, false, false) == AAction::None);
	CHECK(actionOnA(false, false, false, true, false) == AAction::RetryVideo);
	CHECK(actionOnA(false, false, false, false, false) == AAction::TogglePause);
	CHECK(actionOnA(false, false, false, false, true) == AAction::None);
	// While an error is showing, A retries instead of toggling playback.
	CHECK(actionOnA(false, false, false, true, true) == AAction::RetryVideo);

	// Tapping the video closes comments instead of pausing; otherwise it toggles pause when playable.
	CHECK(videoTapAction(true, false, true) == VideoTapAction::CloseComments);
	CHECK(videoTapAction(false, false, true) == VideoTapAction::TogglePause);
	CHECK(videoTapAction(false, true, false) == VideoTapAction::None);
	CHECK(videoTapAction(false, false, false) == VideoTapAction::None);

	// Swap only moves the video between panels; play state, position and volume stay identical.
	SwapState sw;
	sw.videoOnBottom = true;
	sw.playback.paused = true;
	sw.playback.position = 18.25;
	sw.playback.volume = 60.0;
	swapPanels(sw);
	CHECK(!sw.videoOnBottom);
	CHECK(sw.playback.paused);
	CHECK(near(sw.playback.position, 18.25));
	CHECK(near(sw.playback.volume, 60.0));
	sw.playback.paused = false;
	sw.playback.position = 42.5;
	sw.playback.volume = 115.0;
	swapPanels(sw);
	CHECK(sw.videoOnBottom);
	CHECK(!sw.playback.paused);
	CHECK(near(sw.playback.position, 42.5));
	CHECK(near(sw.playback.volume, 115.0));

	// Long titles wrap to at most two lines, with an ellipsis on the second line.
	auto measure = [](const std::string& s) { return (int)s.size() * 10; };
	auto one = titleLines({"Short title"}, 200, measure);
	CHECK(one.size() == 1 && one[0] == "Short title");
	auto two = titleLines({"First line", "Second line"}, 200, measure);
	CHECK(two == std::vector<std::string>({"First line", "Second line"}));
	auto many = titleLines({"First line", "Second line that is too long", "Third line"}, 200, measure);
	CHECK(many.size() == 2);
	CHECK(many[0] == "First line");
	CHECK(many[1].size() == 20);
	CHECK(many[1].substr(many[1].size() - 3) == "...");
	CHECK(measure(many[1]) <= 200);
	auto unicode = titleLines({"Line one", "Caf\xC3\xA9 caf\xC3\xA9 caf\xC3\xA9", "tail"}, 100, measure);
	CHECK(unicode.size() == 2 && unicode[1].size() <= 10);
	CHECK(unicode[1].size() >= 3 && unicode[1].substr(unicode[1].size() - 3) == "...");

	// Missing channel names fall back cleanly.
	CHECK(channelLabel("Rankingvid") == "Rankingvid");
	CHECK(channelLabel("") == "Shorts");
	CHECK(channelLabel("Shorts") == "Shorts");

	// Rapid Next presses never pair one Short's title/channel with another Short's video.
	std::vector<ItemMeta> items = {
		{"vidAAAAAAAA", "First title", "First channel"},
		{"vidBBBBBBBB", "Second title", "Second channel"},
		{"vidCCCCCCCC", "Third title", ""},
	};
	SelectedMeta selected{items[0].videoId, "First resolved title", "First resolved channel"};
	CHECK(titleFor(items[0], selected) == "First resolved title");
	CHECK(channelFor(items[0], selected) == "First resolved channel");
	// Selecting B then C while A's resolver result is still current must keep B/C metadata.
	CHECK(titleFor(items[1], selected) == "Second title");
	CHECK(channelFor(items[1], selected) == "Second channel");
	CHECK(titleFor(items[2], selected) == "Third title");
	CHECK(channelLabel(channelFor(items[2], selected)) == "Shorts");
	SelectedMeta resolvedB{items[1].videoId, "Second resolved title", "Second resolved channel"};
	CHECK(titleFor(items[2], resolvedB) == "Third title");
	CHECK(titleFor(items[1], resolvedB) == "Second resolved title");
	CHECK(metaBelongsTo(items[1], resolvedB));
	CHECK(!metaBelongsTo(items[2], resolvedB));
	CHECK(titleFor(ItemMeta{"", "", ""}, resolvedB).empty());

	// Signed-out Home/Subscriptions mark-as-watched / History delete swipe rules.
	CHECK(feedui::markWatchedAvailable(false, false));
	CHECK(!feedui::markWatchedAvailable(true, false));
	CHECK(!feedui::markWatchedAvailable(false, true));
	CHECK(!feedui::markWatchedAvailable(true, true));
	CHECK(feedui::markWatchedEligible(true, false, false));
	CHECK(!feedui::markWatchedEligible(false, false, false));
	CHECK(!feedui::markWatchedEligible(true, true, false));
	CHECK(!feedui::markWatchedEligible(true, false, true));
	CHECK(feedui::swipeActionRevealWidth(112, 36, 20) == 149);
	CHECK(feedui::swipeActionRevealWidth(60, 36, 20) == 80);
	CHECK(feedui::swipeActionRevealWidth(40, 36, 20) == 76);
	CHECK(feedui::markWatchedOpenThreshold(149) == 25);
	CHECK(!feedui::markWatchedOpens(24, 149));
	CHECK(feedui::markWatchedOpens(25, 149));
	CHECK(feedui::markWatchedOpens(149, 149));
	CHECK(feedui::markWatchedOpenThreshold(60) == 24);
	CHECK(feedui::markWatchedOpenThreshold(1) == 1);
	CHECK(!feedui::markWatchedCloses(149, 149));
	CHECK(!feedui::markWatchedCloses(125, 149));
	CHECK(feedui::markWatchedCloses(124, 149));
	CHECK(feedui::markWatchedCloses(0, 149));
	// Closing/opening settle is monotonic and reliably snaps to the exact target.
	double opening = 56.0;
	for (int i = 0; i < 40 && opening != 149.0; i++)
	{
		double next = feedui::markWatchedSwipeStep(opening, 149.0, 16);
		CHECK(next > opening);
		CHECK(next <= 149.0);
		opening = next;
	}
	CHECK(opening == 149.0);
	double closing = 149.0;
	for (int i = 0; i < 40 && closing != 0.0; i++)
	{
		double next = feedui::markWatchedSwipeStep(closing, 0.0, 16);
		CHECK(next < closing);
		CHECK(next >= 0.0);
		closing = next;
	}
	CHECK(closing == 0.0);
	CHECK(feedui::markWatchedSwipeStep(100.0, 149.0, 0) == 100.0);
	// D-pad hold repeat timing shared across list screens.
	CHECK(navui::firstRepeatAt(1000) == 1350);
	CHECK(navui::nextRepeatAt(1350) == 1445);

	// Debug metadata stays out of the visible copy but is available to logs.
	CHECK(debugMeta(0, 480) == "Short 1 - 480p portrait");
	CHECK(debugMeta(11, 360) == "Short 12 - 360p portrait");
	CHECK(std::string(kNoComments) == "No comments yet");
	CHECK(std::string(commentsEmptyMessage(false)) == "No comments yet");
	CHECK(std::string(commentsEmptyMessage(true)) == "Comments are turned off");
	CHECK(std::string(kFeedErrorTitle) == "Shorts did not load");
	CHECK(std::string(kCommentsErrorTitle) == "Comments did not load");
	CHECK(std::string(kErrorBody) == "Check your connection, then try again.");
}

static void testSearchRules()
{
	using namespace searchui;

	// Shared field / keyboard / results geometry (physical 1024x768 px).
	CHECK(kCanvasW == 1024 && kCanvasH == 768);
	CHECK(kMarginX == 20 && kContentW == 984);
	CHECK(kFieldY == 20 && kFieldH == 80 && kResultsFieldH == 64);
	CHECK(kKeyboardX == 20 && kKeyboardY == 116 && kKeyboardW == 984 && kKeyboardH == 632);
	CHECK(kFieldQueryX == 100 && kFieldQueryX > kMarginX + kFieldLeftPad);
	CHECK(keyTop(0) == 116 && keyTop(1) == 244 && keyTop(2) == 372 && keyTop(3) == 500 && keyTop(4) == 628);
	CHECK(keyTop(4) + kKeyH == 746);
	for (int c = 0; c < 10; c++)
	{
		CHECK(functionKeyAtCol(c) >= 0 && functionKeyAtCol(c) < 5);
	}
	// All 4 character rows are 10 keys of about 89px with 10px gaps, aligned to 20px margins.
	for (int r = 0; r < 4; r++)
	{
		int prevRight = -1000;
		for (int c = 0; c < 10; c++)
		{
			KeyGeom g = keyGeomFor(r * 10 + c);
			CHECK(g.valid);
			CHECK(g.y == keyTop(r) && g.h == kKeyH);
			CHECK(g.w == 89 || g.w == 90);
			if (c == 0) CHECK(g.x == kKeyboardX);
			else CHECK(g.x == prevRight + kKeyGap);
			prevRight = g.x + g.w;
		}
		CHECK(prevRight == kKeyboardX + kKeyboardW);
	}
	// Bottom row spans: Shift 2, #+= 2, Space 3, Delete 1, Search 2.
	const int spans[5] = {2, 2, 3, 1, 2};
	const int c0s[5] = {0, 2, 4, 7, 8};
	int prevRight = kKeyboardX;
	for (int fi = 0; fi < functionKeyCount(); fi++)
	{
		CHECK(functionKeyC0(fi) == c0s[fi]);
		CHECK(functionKeySpan(fi) == spans[fi]);
		KeyGeom g = keyGeomFor(functionKeyIndex(fi));
		CHECK(g.valid);
		CHECK(g.y == keyTop(4) && g.h == kKeyH);
		CHECK(g.x == (fi == 0 ? kKeyboardX : prevRight + kKeyGap));
		int expectedW = spans[fi] * 89 + (spans[fi] - 1) * kKeyGap + (spans[fi] > 1 ? 1 : 0);
		CHECK(std::abs(g.w - expectedW) <= 2);
		prevRight = g.x + g.w;
	}
	CHECK(prevRight == kKeyboardX + kKeyboardW);
	CHECK(!keyGeomFor(41).valid && !keyGeomFor(99).valid);
	CHECK(kKeyDefault == 10 && keyRow(kKeyDefault) == 1 && keyCol(kKeyDefault) == 0);
	CHECK(keyChar(0, 1, 0) == 'q');
	CHECK(moveTypingFocus(TypingFocus::Key, kKeyDefault, NavDir::Down, true).key == 20); // 'a'
	CHECK(moveTypingFocus(TypingFocus::Key, kKeyDefault, NavDir::Up, true).key == 0);    // '1'
	CHECK(moveTypingFocus(TypingFocus::Key, kKeyDefault, NavDir::Right, true).key == 11); // 'w'
	CHECK(moveTypingFocus(TypingFocus::Key, kKeyDefault, NavDir::Left, true).key == kKeyDefault);

	// D-pad movement across every keyboard row, including wide bottom keys.
	TypingNav nav{TypingFocus::Key, 4};
	for (int expected : {14, 24, 34, 44})
	{
		nav = moveTypingFocus(nav.focus, nav.key, NavDir::Down, true);
		CHECK(nav.focus == TypingFocus::Key && nav.key == expected);
	}
	nav = moveTypingFocus(nav.focus, nav.key, NavDir::Down, true);
	CHECK(nav.focus == TypingFocus::Key && nav.key == kKeySpace);
	nav = moveTypingFocus(nav.focus, nav.key, NavDir::Up, true);
	CHECK(nav.key == 34);
	nav = moveTypingFocus(nav.focus, nav.key, NavDir::Up, true);
	CHECK(nav.key == 24);
	nav = moveTypingFocus(nav.focus, nav.key, NavDir::Up, true);
	CHECK(nav.key == 14);
	nav = moveTypingFocus(nav.focus, nav.key, NavDir::Up, true);
	CHECK(nav.key == 4);
	nav = moveTypingFocus(nav.focus, nav.key, NavDir::Up, true);
	CHECK(nav.focus == TypingFocus::Field && nav.key == 4);
	// Left/Right step across whole wide keys rather than stopping inside them.
	int bottomSeq[5] = {kKeyShift, kKeySyms, kKeySpace, kKeyDel, kKeySearch};
	nav = TypingNav{TypingFocus::Key, kKeyShift};
	for (int i = 0; i < 5; i++)
	{
		CHECK(nav.key == bottomSeq[i]);
		if (i < 4) nav = moveTypingFocus(nav.focus, nav.key, NavDir::Right, true);
	}
	nav = moveTypingFocus(nav.focus, nav.key, NavDir::Right, true);
	CHECK(nav.key == kKeySearch);
	for (int i = 4; i >= 0; i--)
	{
		CHECK(nav.key == bottomSeq[i]);
		if (i > 0) nav = moveTypingFocus(nav.focus, nav.key, NavDir::Left, true);
	}
	// Entering the bottom row picks the function key that covers the column.
	for (int col = 0; col < 10; col++)
	{
		TypingNav down = moveTypingFocus(TypingFocus::Key, 30 + col, NavDir::Down, true);
		CHECK(down.key == functionKeyIndex(functionKeyAtCol(col)));
		KeyGeom g = keyGeomFor(down.key);
		int colLeft = keyLeft(col);
		CHECK(colLeft >= g.x && colLeft < g.x + g.w);
	}
	for (int fi = 0; fi < functionKeyCount(); fi++)
	{
		TypingNav up = moveTypingFocus(TypingFocus::Key, functionKeyIndex(fi), NavDir::Up, true);
		CHECK(up.key == 30 + functionKeyC0(fi));
	}
	// Search field / clear icon navigation and single focus target.
	nav = moveTypingFocus(TypingFocus::Field, 4, NavDir::Right, true);
	CHECK(nav.focus == TypingFocus::Clear && nav.key == 4);
	nav = moveTypingFocus(TypingFocus::Field, 4, NavDir::Right, false);
	CHECK(nav.focus == TypingFocus::Field);
	nav = moveTypingFocus(TypingFocus::Clear, 4, NavDir::Left, true);
	CHECK(nav.focus == TypingFocus::Field);
	nav = moveTypingFocus(TypingFocus::Clear, 4, NavDir::Down, true);
	CHECK(nav.focus == TypingFocus::Key && nav.key == 4);
	nav = moveTypingFocus(TypingFocus::Field, 4, NavDir::Down, true);
	CHECK(nav.focus == TypingFocus::Key && nav.key == 4);
	CHECK(typingKeyFocused(TypingFocus::Key) && !typingFieldFocused(TypingFocus::Key) &&
	      !typingClearFocused(TypingFocus::Key, true));
	CHECK(!typingKeyFocused(TypingFocus::Field) && typingFieldFocused(TypingFocus::Field) &&
	      !typingClearFocused(TypingFocus::Field, true));
	CHECK(!typingKeyFocused(TypingFocus::Clear) && !typingFieldFocused(TypingFocus::Clear) &&
	      typingClearFocused(TypingFocus::Clear, true));
	CHECK(!typingClearFocused(TypingFocus::Clear, false));

	// Results focus movement / one focused row at a time.
	ResultsNav rn = moveResultsFocus(ResultsFocus::Row, 0, 5, NavDir::Up, true);
	CHECK(rn.focus == ResultsFocus::Field && rn.rowDelta == 0);
	rn = moveResultsFocus(ResultsFocus::Row, 0, 5, NavDir::Down, true);
	CHECK(rn.focus == ResultsFocus::Row && rn.rowDelta == 1);
	rn = moveResultsFocus(ResultsFocus::Field, 2, 5, NavDir::Right, true);
	CHECK(rn.focus == ResultsFocus::Clear);
	rn = moveResultsFocus(ResultsFocus::Field, 2, 5, NavDir::Right, false);
	CHECK(rn.focus == ResultsFocus::Field);
	rn = moveResultsFocus(ResultsFocus::Clear, 2, 5, NavDir::Left, true);
	CHECK(rn.focus == ResultsFocus::Field);
	rn = moveResultsFocus(ResultsFocus::Clear, 2, 5, NavDir::Down, true);
	CHECK(rn.focus == ResultsFocus::Row);
	rn = moveResultsFocus(ResultsFocus::Field, 2, 0, NavDir::Down, true);
	CHECK(rn.focus == ResultsFocus::Field);
	CHECK(resultsRowFocused(ResultsFocus::Row, 0, 0, 5));
	CHECK(!resultsRowFocused(ResultsFocus::Row, 1, 0, 5));
	CHECK(!resultsRowFocused(ResultsFocus::Field, 0, 0, 5));
	CHECK(!resultsFieldFocused(ResultsFocus::Row) && !resultsClearFocused(ResultsFocus::Row, true));
	CHECK(resultsFieldFocused(ResultsFocus::Field) && !resultsClearFocused(ResultsFocus::Field, true));
	CHECK(resultsClearFocused(ResultsFocus::Clear, true) && !resultsClearFocused(ResultsFocus::Clear, false));

	// Shared white focus style + dark gap on focused yellow main key.
	CHECK(kFocusOutlinePx == 4);
	CHECK(kMainKeyFocusGapPx == 3);
	KeyGeom mainKey = keyGeomFor(kKeySearch);
	CHECK(mainKey.valid && mainKey.w == 189 && mainKey.h == 118);
	KeyGeom mainUnfocused = mainKeyFillGeom(false);
	CHECK(mainUnfocused.x == mainKey.x && mainUnfocused.y == mainKey.y &&
	      mainUnfocused.w == mainKey.w && mainUnfocused.h == mainKey.h);
	KeyGeom mainFocused = mainKeyFillGeom(true);
	CHECK(mainFocused.x == mainKey.x + 3 && mainFocused.y == mainKey.y + 3 &&
	      mainFocused.w == mainKey.w - 6 && mainFocused.h == mainKey.h - 6);
	CHECK(insetRect(Rect{20, 20, 100, 80}, 4).x == 24);
	CHECK(insetRect(Rect{20, 20, 100, 80}, 4).w == 92);

	// Results layout: five rows fit above the unchanged dock.
	CHECK(kRowX == 20 && kRowW == 984 && kRowY == 96 && kRowH == 112 && kRowPitch == 116);
	CHECK(rowTop(0) == 96 && rowTop(4) == 560 && rowTop(4) + kRowH == 672);
	CHECK(kDockY == 682 && kDockH == 86 && rowTop(4) + kRowH < kDockY);
	CHECK(kThumbW == 185 && kThumbH == 104 && kThumbRadius == 10);
	CHECK(kRowTextX == kThumbX + kThumbW + kRowTextGap && kRowTextW > 600);
	CHECK(kRowRightPad + kRowTextX + kRowTextW == kRowX + kRowW);
	CHECK(kDockY + kDockH == 768);
	CHECK(!dockVisible(true));
	CHECK(dockVisible(false));
	CHECK(!dockActiveOnResults());

	// Loading / no results / offline / fewer than five results.
	CHECK(resultsStatus(true, false, false) == ResultsStatus::Loading);
	CHECK(resultsStatus(true, true, false) == ResultsStatus::Loading);
	CHECK(resultsStatus(false, true, false) == ResultsStatus::Error);
	CHECK(resultsStatus(false, false, false) == ResultsStatus::Empty);
	CHECK(resultsStatus(false, false, true) == ResultsStatus::Results);
	CHECK(visibleRowCount(0) == 0 && visibleRowCount(3) == 3 && visibleRowCount(5) == 5 &&
	      visibleRowCount(9) == 5);

	// Empty / overflowing long query and caret-safe tails.
	auto measure = [](const std::string& s) { return (int)s.size() * 10; };
	CHECK(trimQuery("  music  ") == "music");
	CHECK(fitTailQuery("music", 100, measure) == "music");
	CHECK(fitTailQuery("abcdefghij", 40, measure) == "ghij");
	CHECK(fitTailQuery("", 100, measure).empty());
	CHECK(fitTailQuery("abc", 0, measure).empty());

	// Shift / symbols layers.
	CHECK(keyChar(0, 1, 0) == 'q' && keyChar(1, 1, 0) == 'Q' && keyChar(2, 1, 0) == '[');
	CHECK(keyChar(0, 0, 0) == '1' && keyChar(1, 0, 0) == '!');
	CHECK(toggleShift(0) == 1 && toggleShift(1) == 0 && toggleShift(2) == 1);
	CHECK(toggleSymbols(0) == 2 && toggleSymbols(2) == 0 && toggleSymbols(1) == 2);

	// URL / video ID / plain 11-letter word / Kids mode.
	const std::string url = "https://www.youtube.com/watch?v=dQw4w9WgXcQ";
	const std::string id = "dQw4w9WgXcQ";
	const std::string plain = "megalovania";
	const std::string mixed = "AbCdEfGhIjK";
	CHECK(btValidVideoId(plain));
	CHECK(inputOpensVideo(url, false));
	CHECK(std::string(mainKeyLabel(url, false)) == "Open video");
	CHECK(inputOpensVideo(id, false));
	CHECK(std::string(mainKeyLabel(id, false)) == "Open video");
	CHECK(inputOpensVideo(mixed, false));
	CHECK(!inputOpensVideo(plain, false));
	CHECK(std::string(mainKeyLabel(plain, false)) == "Search");
	CHECK(!inputOpensVideo(url, true));
	CHECK(!inputOpensVideo(id, true));
	CHECK(!inputOpensVideo(mixed, true));
	CHECK(std::string(mainKeyLabel(url, true)) == "Search");
	CHECK(std::string(mainKeyLabel(id, true)) == "Search");
	CHECK(!inputOpensVideo("", false));
	CHECK(!inputOpensVideo("plain search", false));

	// Metadata separators, missing values, duration / LIVE badge.
	CHECK(videoMetadata("Revive Music", "71M views", "1 year ago") ==
	      "Revive Music \xC2\xB7 71M views \xC2\xB7 1 year ago");
	CHECK(videoMetadata("", "71M views", "1 year ago") == "71M views \xC2\xB7 1 year ago");
	CHECK(videoMetadata("Channel", "", "1 year ago") == "Channel \xC2\xB7 1 year ago");
	CHECK(videoMetadata("", "", "1 year ago") == "1 year ago");
	CHECK(videoMetadata("", "", "").empty());
	CHECK(joinMetadata({"", "A", "", "B"}) == "A \xC2\xB7 B");
	CHECK(durationBadgeText("").empty());
	CHECK(durationBadgeText("   ").empty());
	CHECK(durationBadgeText("2:29:42") == "2:29:42");
	CHECK(durationBadgeText("LIVE") == "LIVE");
	CHECK(durationBadgeText("live") == "LIVE");
	CHECK(durationBadgeText("Short").empty());

	// One-line / long titles, missing thumbnail request, aspect-fill crop.
	auto one = clampTitleLines({"Short title"}, 200, measure);
	CHECK(one.size() == 1 && one[0] == "Short title");
	auto two = clampTitleLines({"First line", "Second line"}, 200, measure);
	CHECK(two.size() == 2 && two[1] == "Second line");
	auto longTitle = clampTitleLines({"First line", "Second line", "Dropped third line"}, 100, measure);
	CHECK(longTitle.size() == 2 && longTitle[1].size() == 10 && longTitle[1].substr(7) == "...");
	CHECK(shouldRequestThumbnail(id, false));
	CHECK(!shouldRequestThumbnail(id, true));
	CHECK(!shouldRequestThumbnail("", false));
	CHECK(!shouldRequestThumbnail("bad", false));
	Crop crop = aspectFillCrop(400, 300, 100, 100);
	CHECK(crop.w == 300 && crop.h == 300 && crop.x == 50 && crop.y == 0);
	Crop crop2 = aspectFillCrop(192, 108, 185, 104);
	CHECK(crop2.w <= 192 && crop2.h <= 108 && crop2.w > 0 && crop2.h > 0);
	Crop cropZero = aspectFillCrop(0, 0, 100, 100);
	CHECK(cropZero.w == 0 && cropZero.h == 0);

	// Returning from a video preserves valid focus and scroll position.
	SearchView saved = clampSearchView(SearchView{3, 2}, 20);
	CHECK(saved.sel == 3 && saved.top == 2);
	SearchView outOfRange = clampSearchView(SearchView{19, 15}, 20);
	CHECK(outOfRange.sel == 19 && outOfRange.top == 15);
	CHECK(clampSearchView(SearchView{14, 0}, 20).top == 10);
}

static void testListScrollRules()
{
	// Home: the viewport (550 px) is shorter than 5 rows at the classic pitch, so free
	// scrolling moves past the old row-locked bottom to expose the last row and halo.
	listscroll::Metrics home{10, 5, 116, 112, 132, 682};
	CHECK(listscroll::viewportHeight(home) == 550);
	CHECK(listscroll::contentHeight(home) == 1156);
	CHECK(listscroll::maxOffset(home) == 610);
	CHECK(listscroll::clampOffset(-20, home) == 0);
	CHECK(listscroll::clampOffset(300, home) == 300);
	CHECK(listscroll::clampOffset(900, home) == 610);
	CHECK(listscroll::firstDrawRow(0, 116) == 0);
	CHECK(listscroll::firstDrawRow(115, 116) == 0);
	CHECK(listscroll::firstDrawRow(116, 116) == 1);
	CHECK(listscroll::firstDrawRow(610, 116) == 5);
	// First visible row skips the 4 px gap after a row.
	CHECK(listscroll::firstVisibleRow(0, home) == 0);
	CHECK(listscroll::firstVisibleRow(50, home) == 0);
	CHECK(listscroll::firstVisibleRow(111, home) == 0);
	CHECK(listscroll::firstVisibleRow(112, home) == 1);
	CHECK(listscroll::firstVisibleRow(115, home) == 1);
	CHECK(listscroll::firstVisibleRow(227, home) == 1);
	CHECK(listscroll::firstVisibleRow(228, home) == 2);
	CHECK(listscroll::firstVisibleRow(610, home) == 5);
	CHECK(listscroll::firstVisibleRow(9999, home) == 9);
	CHECK(listscroll::rowTop(3, 100, home) == 132 + 3 * 116 - 100);
	CHECK(listscroll::visibleTop(80, home) == 132);
	CHECK(listscroll::visibleBottom(80, home) == 192);
	CHECK(listscroll::visibleHeight(80, home) == 60);
	CHECK(listscroll::visibleHeight(620, home) == 62);
	CHECK(listscroll::visibleHeight(700, home) == 0);

	// D-pad selection: rows stay put while fully visible; the next row aligns its bottom
	// above the dock, leaving the top row clipped instead of the selected one.
	CHECK(listscroll::offsetForSelection(0, 0, home) == 0);
	CHECK(listscroll::offsetForSelection(0, 3, home) == 0);
	CHECK(listscroll::offsetForSelection(0, 4, home) == 30);
	CHECK(listscroll::offsetForSelection(30, 5, home) == 146);
	CHECK(listscroll::offsetForSelection(146, 4, home) == 146);
	CHECK(listscroll::offsetForSelection(146, 0, home) == 0);
	CHECK(listscroll::offsetForSelection(610, 9, home) == 610);
	CHECK(listscroll::offsetForSelection(610, 8, home) == 610);
	CHECK(listscroll::offsetForSelection(610, 5, home) == 580);
	CHECK(listscroll::offsetForSelection(580, 4, home) == 464);
	for (int row = 0; row < home.count; row++)
	{
		int off = listscroll::offsetForSelection(0, row, home);
		int y = listscroll::rowTop(row, off, home);
		CHECK(y >= home.listY && y + home.rowH + listscroll::kFocusPadPx <= home.viewportBottom);
	}

	// Search: rows fit fully above the dock, so the free limit matches the row limit.
	listscroll::Metrics search{10, 5, 116, 112, 96, 682};
	CHECK(listscroll::maxOffset(search) == 580);
	CHECK(listscroll::firstVisibleRow(580, search) == 5);
	CHECK(listscroll::offsetForSelection(0, 4, search) == 0);
	CHECK(listscroll::offsetForSelection(0, 5, search) == 110);
	CHECK(listscroll::offsetForSelection(0, 9, search) == 574);
	CHECK(listscroll::offsetForSelection(110, 4, search) == 110);
	CHECK(listscroll::offsetForSelection(110, 0, search) == 0);

	// Channel list moved up 60 px; five rows share the viewport and the last row
	// scrolls fully clear of the dock with its focus halo.
	listscroll::Metrics channel{20, 5, 116, 112, 136, 682};
	CHECK(listscroll::viewportHeight(channel) == 546);
	CHECK(listscroll::maxOffset(channel) == 1774);
	CHECK(listscroll::offsetForSelection(0, 3, channel) == 0);
	CHECK(listscroll::offsetForSelection(0, 4, channel) == 34);
	CHECK(listscroll::offsetForSelection(0, 19, channel) == 1774);
	int lastChannelY = listscroll::rowTop(19, 1774, channel);
	CHECK(lastChannelY >= channel.listY);
	CHECK(lastChannelY + channel.rowH + listscroll::kFocusPadPx <= channel.viewportBottom);

	// Related: wider 172 px rows with 3 visible slots; row-locked bottom is larger here.
	listscroll::Metrics rel{4, 3, 172, 156, 162, 682};
	CHECK(listscroll::maxOffset(rel) == 172);
	CHECK(listscroll::firstVisibleRow(172, rel) == 1);
	CHECK(listscroll::offsetForSelection(0, 2, rel) == 0);
	CHECK(listscroll::offsetForSelection(0, 3, rel) == 156);
	CHECK(listscroll::offsetForSelection(156, 2, rel) == 156);
	CHECK(listscroll::offsetForSelection(156, 0, rel) == 0);
	listscroll::Metrics rel5{5, 3, 172, 156, 162, 682};
	CHECK(listscroll::maxOffset(rel5) == 344);
	CHECK(listscroll::firstVisibleRow(344, rel5) == 2);
	listscroll::Metrics rel20{20, 3, 172, 156, 162, 682};
	CHECK(listscroll::offsetForSelection(0, 19, rel20) == 2908);
	CHECK(listscroll::firstVisibleRow(2924, rel20) == 17);

	// Short lists never scroll and stay clamped to the first row.
	listscroll::Metrics shortList{3, 5, 116, 112, 132, 682};
	CHECK(listscroll::maxOffset(shortList) == 0);
	CHECK(listscroll::clampOffset(50, shortList) == 0);
	CHECK(listscroll::firstVisibleRow(50, shortList) == 0);
	listscroll::Metrics empty{0, 5, 116, 112, 132, 682};
	CHECK(listscroll::maxOffset(empty) == 0);
	CHECK(listscroll::firstVisibleRow(100, empty) == 0);
}

static void testBlockedTopicRules()
{
	using namespace blockedtopics;
	CHECK(normalizeKeyword("  Minecraft   Survival  ") == "Minecraft Survival");
	CHECK(normalizeKeyword(" \t  ") == "");
	CHECK(normalizeKeyword("C++") == "C++");
	CHECK(keywordKey("  Call   of Duty ") == "call of duty");
	CHECK(tokens("Call-of-Duty: Warzone").size() == 4);
	CHECK(matchesText("Minecraft Hardcore Episode 1", "minecraft"));
	CHECK(matchesText("EPIC MINECRAFT!!", "Minecraft"));
	CHECK(matchesText("Best Call-of-Duty moments", "call of duty"));
	CHECK(matchesText("Call of Duty: Warzone", "call of duty"));
	CHECK(!matchesText("A call about beauty", "call of duty"));
	// Prefix matching helps topic variants without matching arbitrary substrings.
	CHECK(matchesText("Cooking with butter", "cook"));
	CHECK(matchesText("Cook with butter", "cooking"));
	CHECK(matchesText("My favourite movies", "movie"));
	CHECK(!matchesText("Education video", "cat"));
	CHECK(!matchesText("Theatre review", "heat"));
	CHECK(!matchesText("A cat video", "category"));
	std::vector<std::vector<std::string>> compiled = {tokens("minecraft"), tokens("call of duty")};
	CHECK(matchesAnyText("Minecraft skin pack", compiled));
	CHECK(matchesAnyText("Call Of Duty trailer", compiled));
	CHECK(!matchesAnyText("Cooking recipes", compiled));
}

int main()
{
	testFormatTime();
	testSeekClamping();
	testUndo();
	testMessagePriority();
	testDetailsRules();
	testIdleRules();
	testSettingsRules();
	testBlockedTopicRules();
	testShortsRules();
	testSearchRules();
	testListScrollRules();
	if (gFailures == 0)
		std::printf("player_ui tests: %d checks passed\n", gChecks);
	else
		std::printf("player_ui tests: %d/%d checks FAILED\n", gFailures, gChecks);
	return gFailures == 0 ? 0 : 1;
}
