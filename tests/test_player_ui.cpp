// Unit tests for the pure player-screen rules in src/player_ui.h.
// Build and run with: python tests/run_player_ui_tests.py
#include "player_ui.h"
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

int main()
{
	testFormatTime();
	testSeekClamping();
	testUndo();
	testMessagePriority();
	testIdleRules();
	if (gFailures == 0)
		std::printf("player_ui tests: %d checks passed\n", gChecks);
	else
		std::printf("player_ui tests: %d/%d checks FAILED\n", gFailures, gChecks);
	return gFailures == 0 ? 0 : 1;
}
