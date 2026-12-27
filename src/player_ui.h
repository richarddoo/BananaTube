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
