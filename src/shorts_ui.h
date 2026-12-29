// Pure Shorts-screen state rules shared by the UI and the host unit tests.
#pragma once
#include <cstddef>
#include <string>
#include <vector>

namespace shortsui
{
// Copy used by the Shorts controls/video/comments screens.
inline constexpr const char* kShorts = "Shorts";
inline constexpr const char* kSwap = "Swap";
inline constexpr const char* kHome = "Home";
inline constexpr const char* kPrevious = "Previous";
inline constexpr const char* kNext = "Next";
inline constexpr const char* kPause = "Pause";
inline constexpr const char* kPlay = "Play";
inline constexpr const char* kComments = "Comments";
inline constexpr const char* kBack = "Back";
inline constexpr const char* kRetry = "Retry";
inline constexpr const char* kLoadingShorts = "Loading Shorts";
inline constexpr const char* kLoadingVideo = "Loading video";
inline constexpr const char* kLoadingComments = "Loading comments";
inline constexpr const char* kNextReady = "Next Short ready";
inline constexpr const char* kNextLoading = "Next Short loading";
inline constexpr const char* kNextStream = "Next Short will stream";
inline constexpr const char* kFeedErrorTitle = "Shorts did not load";
inline constexpr const char* kCommentsErrorTitle = "Comments did not load";
inline constexpr const char* kVideoErrorTitle = "Short did not load";
inline constexpr const char* kErrorBody = "Check your connection, then try again.";
inline constexpr const char* kNoComments = "No comments yet";
inline constexpr const char* kCommentsOff = "Comments are turned off";

// Shorts portrait logical canvas (480x640, rendered rotated on a 1024x768 physical panel).
inline constexpr int kPanelW = 480;
inline constexpr int kPanelH = 640;

// One source of truth for the Shorts layout (logical px, scaled to the physical panel by gUiScale).
inline constexpr int kPadX = 20;
inline constexpr int kHeaderH = 70;
inline constexpr int kHeaderButtonY = 15;
inline constexpr int kHeaderButtonH = 40;
inline constexpr int kHeaderButtonGap = 10;
inline constexpr int kHeaderButtonPadX = 12;
inline constexpr int kHeaderButtonRadius = 12;
inline constexpr int kLogoX = 20;
inline constexpr int kLogoY = 23;
inline constexpr int kLogoW = 34;
inline constexpr int kLogoH = 24;
inline constexpr int kLogoTitleX = 64;
inline constexpr int kTitleX = 20;
inline constexpr int kTitleY = 88;
inline constexpr int kTitleLineH = 33;
inline constexpr int kTitleMaxLines = 2;
inline constexpr int kChannelGap = 8;
inline constexpr int kContentW = 440;
inline constexpr int kProgressX = 20;
inline constexpr int kProgressY = 393;
inline constexpr int kProgressW = 440;
inline constexpr int kProgressH = 5;
inline constexpr int kTimeY = 405;
inline constexpr int kRow1Y = 442;
inline constexpr int kRow1H = 105;
inline constexpr int kRow2Y = 560;
inline constexpr int kRow2H = 60;
inline constexpr int kGridGap = 12;
inline constexpr int kPrevW = 126;
inline constexpr int kPlayW = 164;
inline constexpr int kNextW = 126;
inline constexpr int kHalfW = 214;
inline constexpr int kButtonRadius = 12;
inline constexpr int kButtonIconSize = 28;
inline constexpr int kPlayIconSize = 30;
inline constexpr int kSmallIconSize = 20;
inline constexpr int kKeyH = 22;
inline constexpr int kKeyPadX = 5;
inline constexpr int kKeyGap = 7;
inline constexpr int kCommentsListTop = 70;
inline constexpr int kVideoOverlayButtonY = 15;
inline constexpr int kVideoOverlayButtonH = 40;
inline constexpr int kPausedCircle = 80;

// Status line, first match wins:
// 1 current video loading, 2 next prefetched, 3 next resolving/downloading, 4 prefetch failed.
enum class NextPrefetch { Missing, Resolving, Downloading, Ready, Failed };

inline const char* statusLine(bool currentLoading, bool hasNext, NextPrefetch next)
{
	if (currentLoading) return kLoadingVideo;
	if (!hasNext) return "";
	switch (next)
	{
	case NextPrefetch::Ready: return kNextReady;
	case NextPrefetch::Resolving:
	case NextPrefetch::Downloading: return kNextLoading;
	case NextPrefetch::Failed: return kNextStream;
	default: return "";
	}
}

inline bool previousEnabled(int index) { return index > 0; }

inline bool playPauseEnabled(bool currentLoading, bool errorShowing) { return !currentLoading && !errorShowing; }

inline std::string channelLabel(const std::string& channel) { return channel.empty() ? std::string(kShorts) : channel; }

inline const char* commentsEmptyMessage(bool disabled) { return disabled ? kCommentsOff : kNoComments; }

// Metadata is only paired with the Short it belongs to; a stale playback/resolver result for another
// Short never overrides the currently selected item's title/channel during rapid Next presses.
struct ItemMeta
{
	std::string videoId;
	std::string title;
	std::string channel;
};

struct SelectedMeta
{
	std::string videoId;
	std::string title;
	std::string channel;
};

inline bool metaBelongsTo(const ItemMeta& item, const SelectedMeta& selected)
{
	return !item.videoId.empty() && item.videoId == selected.videoId;
}

inline std::string titleFor(const ItemMeta& item, const SelectedMeta& selected)
{
	return (metaBelongsTo(item, selected) && !selected.title.empty()) ? selected.title : item.title;
}

inline std::string channelFor(const ItemMeta& item, const SelectedMeta& selected)
{
	return (metaBelongsTo(item, selected) && !selected.channel.empty()) ? selected.channel : item.channel;
}

// Clamp wrapped title lines to two; the second line gets an ellipsis when anything was dropped.
template <typename Measure>
inline std::vector<std::string> titleLines(std::vector<std::string> wrapped, int maxWidth, Measure measure)
{
	if (wrapped.size() <= (size_t)kTitleMaxLines) return wrapped;
	wrapped.resize((size_t)kTitleMaxLines);
	std::string& second = wrapped[1];
	while (!second.empty() && measure(second + "...") > maxWidth)
	{
		second.pop_back();
		while (!second.empty() && (((unsigned char)second.back() & 0xC0) == 0x80)) second.pop_back();
	}
	second += "...";
	return wrapped;
}

// A only retries while an error is showing; otherwise it toggles pause, or does nothing while loading/comments.
enum class AAction { None, TogglePause, RetryFeed, RetryComments, RetryVideo };

inline AAction actionOnA(bool feedError, bool commentsOpen, bool commentsError, bool videoError, bool loading)
{
	if (feedError) return AAction::RetryFeed;
	if (commentsOpen) return commentsError ? AAction::RetryComments : AAction::None;
	if (videoError) return AAction::RetryVideo;
	if (loading) return AAction::None;
	return AAction::TogglePause;
}

// B closes comments first, then exits Shorts.
enum class BAction { CloseComments, ExitShorts };

inline BAction actionOnB(bool commentsOpen) { return commentsOpen ? BAction::CloseComments : BAction::ExitShorts; }

enum class VideoTapAction { None, CloseComments, TogglePause };

inline VideoTapAction videoTapAction(bool commentsOpen, bool loading, bool mediaLoaded)
{
	if (commentsOpen) return VideoTapAction::CloseComments;
	if (!loading && mediaLoaded) return VideoTapAction::TogglePause;
	return VideoTapAction::None;
}

// Swapping slides the same playback session between panels; play state, position and volume are untouched.
struct PlaybackSnapshot
{
	bool paused = false;
	double position = 0.0;
	double volume = 0.0;
};

struct SwapState
{
	bool videoOnBottom = true;
	PlaybackSnapshot playback;
};

inline void swapPanels(SwapState& state)
{
	state.videoOnBottom = !state.videoOnBottom;
}

inline std::string debugMeta(int zeroBasedIndex, int quality)
{
	return "Short " + std::to_string(zeroBasedIndex + 1) + " - " + std::to_string(quality) + "p portrait";
}
} // namespace shortsui
