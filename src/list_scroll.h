// Pixel-based scrolling rules shared by the bottom-screen browse lists.
// Offsets are in physical 1024x768 spec px; rows are laid out on a fixed pitch.
#pragma once
#include <algorithm>

namespace listscroll
{
// The selection halo extends 4 spec px beyond the focused row.
constexpr int kFocusPadPx = 4;

struct Metrics
{
	int count = 0;
	int visibleRows = 5;
	int rowPitch = 116;
	int rowH = 112;
	int listY = 0;
	int viewportBottom = 682;
};

inline int viewportHeight(const Metrics& m)
{
	return std::max(0, m.viewportBottom - m.listY);
}

inline int contentHeight(const Metrics& m)
{
	if (m.count <= 0 || m.rowPitch <= 0) return 0;
	return (m.count - 1) * m.rowPitch + std::max(0, m.rowH);
}

// Free scrolling can go a little past the old row-locked bottom when the viewport is
// shorter than visibleRows * rowPitch, so the final row (and its focus halo) is never
// clipped by the dock. Row-locked D-pad positioning must still fit inside this range.
inline int maxOffset(const Metrics& m)
{
	if (m.count <= 0) return 0;
	int lockedMax = std::max(0, m.count - m.visibleRows) * std::max(0, m.rowPitch);
	int freeMax = std::max(0, contentHeight(m) + kFocusPadPx - viewportHeight(m));
	return std::max(lockedMax, freeMax);
}

inline int clampOffset(int offset, const Metrics& m)
{
	return std::max(0, std::min(maxOffset(m), offset));
}

// Offset that keeps row `row` fully on screen (with halo room below it). When the row
// would be cut at the bottom it is aligned to the bottom edge, letting the top row be
// clipped instead; when it moves above the top edge it is aligned to the top.
inline int offsetForSelection(int currentOffset, int row, const Metrics& m)
{
	if (m.count <= 0) return 0;
	row = std::max(0, std::min(m.count - 1, row));
	int pitch = std::max(1, m.rowPitch);
	int offset = std::max(0, currentOffset);
	if (viewportHeight(m) < m.rowH + kFocusPadPx)
	{
		offset = row * pitch;
	}
	else
	{
		int rowY = m.listY + row * pitch - offset;
		if (rowY < m.listY)
		{
			offset = row * pitch;
		}
		else if (rowY + m.rowH + kFocusPadPx > m.viewportBottom)
		{
			offset = m.listY + row * pitch + m.rowH + kFocusPadPx - m.viewportBottom;
		}
	}
	return std::max(0, std::min(maxOffset(m), offset));
}

// Index of the row to start drawing from; it may be partially above the list top.
inline int firstDrawRow(int offset, int rowPitch)
{
	if (offset <= 0 || rowPitch <= 0) return 0;
	return offset / rowPitch;
}

// First row with at least one visible pixel below the list top. The gap between rows
// (rowPitch - rowH) is skipped so a row scrolled fully into the gap is not selected.
inline int firstVisibleRow(int offset, const Metrics& m)
{
	if (m.count <= 0) return 0;
	if (offset <= 0) return 0;
	if (offset < m.rowH) return 0;
	int pitch = std::max(1, m.rowPitch);
	int row = (offset - m.rowH) / pitch + 1;
	return std::max(0, std::min(m.count - 1, row));
}

inline int rowTop(int index, int offset, const Metrics& m)
{
	return m.listY + index * m.rowPitch - offset;
}

inline int visibleTop(int rowY, const Metrics& m)
{
	return std::max(rowY, m.listY);
}

inline int visibleBottom(int rowY, const Metrics& m)
{
	return std::min(rowY + m.rowH, m.viewportBottom);
}

inline int visibleHeight(int rowY, const Metrics& m)
{
	return std::max(0, visibleBottom(rowY, m) - visibleTop(rowY, m));
}
} // namespace listscroll
