// Pure rules for the redesigned video Details page (shared by the UI and host-side tests).
#pragma once
#include <algorithm>
#include <string>
#include <vector>

namespace detailsui
{
enum class ActionRowMode
{
	Kids,
	SignedOut,
	SignedIn,
};

inline ActionRowMode actionRowMode(bool signedIn, bool kidsMode)
{
	if (kidsMode) return ActionRowMode::Kids;
	return signedIn ? ActionRowMode::SignedIn : ActionRowMode::SignedOut;
}

// Local Like/Save are available only in the normal signed-out state; Kids mode hides them and
// signed-in mode hides them (account rules are intentional).
inline bool localLikeSaveEnabled(bool signedIn, bool kidsMode)
{
	return !kidsMode && !signedIn;
}

inline bool channelLinkEnabled(bool kidsMode)
{
	return !kidsMode;
}

inline bool downloadEnabled(bool kidsMode)
{
	return !kidsMode;
}

inline std::string joinFields(const std::vector<std::string>& fields)
{
	std::string out;
	for (const auto& f : fields)
	{
		if (f.empty()) continue;
		if (!out.empty()) out += ", ";
		out += f;
	}
	return out;
}

inline std::string likeMessage(bool on)
{
	return on ? "Liked on this device" : "Like removed";
}

inline std::string saveMessage(bool on)
{
	return on ? "Saved on this device" : "Removed from saved";
}

// Visible body lines for the collapsed and expanded description card (card bottom 664, closer to the
// smaller home-style dock, gives one extra line in both states).
constexpr int kCollapsedVisibleLines = 4;
constexpr int kExpandedVisibleLines = 10;

inline int descriptionVisibleLines(bool expanded)
{
	return expanded ? kExpandedVisibleLines : kCollapsedVisibleLines;
}

inline int clampScroll(int scroll, int totalLines, int visibleLines)
{
	int maxScroll = std::max(0, totalLines - std::max(1, visibleLines));
	return std::max(0, std::min(maxScroll, scroll));
}

struct ModalWindow
{
	int top = 0;
	int visible = 0;
};

// Four option rows fit in the Download sheet; a longer option list scrolls. Empty lists are valid.
inline ModalWindow modalWindow(int optionCount, int sel, int maxVisible)
{
	ModalWindow w;
	if (optionCount <= 0 || maxVisible <= 0) return w;
	w.visible = std::min(optionCount, maxVisible);
	int cur = std::max(0, std::min(optionCount - 1, sel));
	w.top = 0;
	if (cur >= w.visible) w.top = cur - w.visible + 1;
	int maxTop = std::max(0, optionCount - w.visible);
	w.top = std::max(0, std::min(maxTop, w.top));
	return w;
}

// Up/Down wraps focus through the available options; an empty list keeps focus at 0.
inline int modalMove(int current, int delta, int optionCount)
{
	if (optionCount <= 0) return 0;
	int n = optionCount;
	int v = ((current + delta) % n + n) % n;
	return v;
}
} // namespace detailsui
