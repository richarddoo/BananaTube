// Pure player-screen state rules shared by the UI and the host/device unit tests.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace playui
{
inline std::string formatTime(double t)
{
	if (!std::isfinite(t) || t < 0) t = 0;
	int s = (int)t;
	int h = s / 3600, m = (s % 3600) / 60, sec = s % 60;
	char b[32];
	if (h > 0) snprintf(b, sizeof b, "%d:%02d:%02d", h, m, sec);
	else snprintf(b, sizeof b, "%d:%02d", m, sec);
	return b;
}

// Clamp an absolute seek target to 0..duration-0.05 (live streams have duration <= 0 and only clamp at 0).
inline double clampSeekTarget(double target, double duration)
{
	if (!std::isfinite(target) || target < 0) target = 0;
	if (std::isfinite(duration) && duration > 0)
	{
		double maxT = std::max(0.0, duration - 0.05);
		if (target > maxT) target = maxT;
	}
	return target;
}

inline double relativeSeekTarget(double position, double delta, double duration)
{
	if (!std::isfinite(position) || position < 0) position = 0;
	if (!std::isfinite(delta)) delta = 0;
	return clampSeekTarget(position + delta, duration);
}

struct UndoState
{
	bool active = false;
	double position = 0;
	long long untilMs = 0;
	bool sponsorSkip = false;
};

inline void recordUndo(UndoState& s, double previousPos, long long nowMs, long long windowMs = 5000,
                       bool sponsorSkip = false)
{
	if (!std::isfinite(previousPos) || previousPos < 0) previousPos = 0;
	s.active = true;
	s.position = previousPos;
	s.untilMs = nowMs + std::max(0LL, windowMs);
	s.sponsorSkip = sponsorSkip;
}

inline bool undoAvailable(const UndoState& s, long long nowMs)
{
	return s.active && nowMs < s.untilMs;
}

inline bool takeUndo(UndoState& s, double& outPos, bool& outSponsorSkip, long long nowMs)
{
	if (!undoAvailable(s, nowMs))
	{
		s.active = false;
		s.untilMs = 0;
		return false;
	}
	outPos = s.position;
	outSponsorSkip = s.sponsorSkip;
	s.active = false;
	s.untilMs = 0;
	return true;
}

inline void clearUndo(UndoState& s)
{
	s.active = false;
	s.position = 0;
	s.untilMs = 0;
	s.sponsorSkip = false;
}

enum class Message
{
	None = 0,
	Undo = 1,
	Headphones = 2,
};

inline Message slotMessage(bool headphonesDisconnected, bool undoVisible)
{
	if (headphonesDisconnected) return Message::Headphones;
	if (undoVisible) return Message::Undo;
	return Message::None;
}

inline bool idleEligible(bool normalPlayer, bool controlsTab, bool mediaLoaded, bool paused, bool buffering,
                         bool ended, bool sheetOpen)
{
	return normalPlayer && controlsTab && mediaLoaded && !paused && !buffering && !ended && !sheetOpen;
}

inline bool idleDue(bool eligible, long long lastInputMs, long long nowMs, long long idleMs = 8000)
{
	return eligible && lastInputMs > 0 && nowMs - lastInputMs >= idleMs;
}
} // namespace playui

// Signed-out Home / Subscriptions "Mark as watched" swipe rules (shared with History delete).
namespace feedui
{
inline bool markWatchedAvailable(bool signedIn, bool kidsMode) { return !signedIn && !kidsMode; }

inline bool markWatchedEligible(bool available, bool isChannel, bool isPlaylist)
{
	return available && !isChannel && !isPlaylist;
}

// Icon-only trailing action panel: a full-row-height block, a little wider than the row is tall so
// the centered icon has breathing room. Never narrower than the icon plus its horizontal padding.
inline int swipeActionRevealWidth(int rowHeight, int iconSize, int padX)
{
	int row = std::max(1, rowHeight);
	int panel = row + row / 3;
	int minForIcon = std::max(1, iconSize) + 2 * std::max(0, padX);
	return std::max(panel, minForIcon);
}

// A short swipe (about a sixth of the action width, matching History's short swipe) commits to the
// fully open state.
inline int markWatchedOpenThreshold(int revealWidth)
{
	int reveal = std::max(1, revealWidth);
	int threshold = std::max(24, (reveal + 5) / 6);
	return std::max(1, std::min(reveal, threshold));
}

inline bool markWatchedOpens(int dragOffset, int revealWidth)
{
	return dragOffset >= markWatchedOpenThreshold(revealWidth);
}

// Dragging an open action back toward the right closes it with a similarly short swipe.
inline bool markWatchedCloses(int dragOffset, int revealWidth)
{
	int reveal = std::max(1, revealWidth);
	return dragOffset <= std::max(0, reveal - markWatchedOpenThreshold(reveal));
}

// Smooth exponential settle used for opening/closing the swipe action. Snaps to the target
// once within half a logical pixel so the animation reliably finishes.
inline double markWatchedSwipeStep(double current, double target, long long dtMs, double tauMs = 45.0)
{
	if (!std::isfinite(current) || !std::isfinite(target)) return target;
	if (dtMs <= 0 || tauMs <= 0) return current;
	double dt = (double)std::min<long long>(dtMs, 50);
	double k = 1.0 - std::exp(-dt / tauMs);
	if (k < 0.05) k = 0.05;
	double next = current + (target - current) * k;
	if (std::fabs(target - next) <= 0.5) return target;
	return next;
}
} // namespace feedui

// Shared D-pad hold-to-repeat timing for list navigation.
namespace navui
{
inline constexpr long long kDpadHoldDelayMs = 350;
inline constexpr long long kDpadRepeatMs = 95;
inline long long firstRepeatAt(long long pressMs) { return pressMs + kDpadHoldDelayMs; }
inline long long nextRepeatAt(long long nowMs) { return nowMs + kDpadRepeatMs; }
} // namespace navui
