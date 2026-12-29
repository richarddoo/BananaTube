// Pure geometry and interaction rules for the bottom-screen Search UI (1024x768 physical spec px).
#pragma once
#include "common.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

namespace searchui
{
// Shared screen/field geometry (physical px at 1024x768).
constexpr int kCanvasW = 1024, kCanvasH = 768;
constexpr int kMarginX = 20;
constexpr int kContentW = 984;
constexpr int kFieldY = 20;
constexpr int kFieldH = 80;
constexpr int kFieldRadius = 20;
constexpr int kFieldIconSize = 30;
constexpr int kFieldLeftPad = 28;
constexpr int kFieldQueryX = 100;
constexpr int kFieldRightPad = 28;
constexpr int kClearBox = 56;
constexpr int kClearRadius = 16;
constexpr int kCaretW = 3, kCaretH = 42;
constexpr int kFocusOutlinePx = 4;
constexpr int kMainKeyFocusGapPx = 3;

// Results/meta geometry.
constexpr int kResultsFieldH = 64;
constexpr int kRowX = 20, kRowY = 96, kRowW = 984, kRowH = 112, kRowPitch = 116;
constexpr int kVisibleRows = 5;
constexpr int kRowRadius = 20;
constexpr int kThumbW = 185, kThumbH = 104, kThumbInset = 4, kThumbRadius = 10;
constexpr int kThumbX = kRowX + kThumbInset;
constexpr int kRowTextGap = 24;
constexpr int kRowTextX = kThumbX + kThumbW + kRowTextGap;
constexpr int kRowRightPad = 24;
constexpr int kRowTextW = kRowX + kRowW - kRowRightPad - kRowTextX;
constexpr int kTitleLinePx = 38;
constexpr int kMetaLinePx = 28;
constexpr int kBadgeHeight = 30;
constexpr int kBadgePadX = 10;
constexpr int kBadgeInset = 8;
constexpr int kBadgeRadius = 8;

// Dock geometry (unchanged legacy dock; physical equivalents).
constexpr int kDockY = 682, kDockH = 86;

// On-screen keyboard geometry.
constexpr int kKeyboardX = 20, kKeyboardY = 116, kKeyboardW = 984, kKeyboardH = 632;
constexpr int kKeyCols = 10, kKeyRows = 5, kKeyGap = 10, kKeyH = 118;
constexpr int kKeyRadius = 14;
constexpr int kGridRows = 4;
constexpr int kKeyCount = 45;
constexpr int kKeyDefault = 10; // row 1, col 0 = 'q' (first key highlighted on Search)
constexpr int kKeyShift = 40, kKeySyms = 42, kKeySpace = 44, kKeyDel = 47, kKeySearch = 48;

struct Rect
{
	int x = 0, y = 0, w = 0, h = 0;
};

struct KeyGeom
{
	int x = 0, y = 0, w = 0, h = 0;
	bool valid = false;
};

// Horizontal edge of keyboard column col (0..10). Column 10 is the right content edge.
constexpr int keyLeft(int col)
{
	if (col <= 0) return kKeyboardX;
	if (col >= kKeyCols) return kKeyboardX + kKeyboardW;
	return kKeyboardX + (col * (kKeyboardW + kKeyGap) + kKeyCols / 2) / kKeyCols;
}

constexpr int keyTop(int row) { return kKeyboardY + row * (kKeyH + kKeyGap); }

constexpr int keyWidthForSpan(int col, int span)
{
	int left = keyLeft(col);
	int right = (col + span >= kKeyCols) ? (kKeyboardX + kKeyboardW) : (keyLeft(col + span) - kKeyGap);
	return right - left;
}

constexpr int functionKeyCount() { return 5; }
constexpr int functionKeyC0(int fi)
{
	switch (fi)
	{
	case 0: return 0;
	case 1: return 2;
	case 2: return 4;
	case 3: return 7;
	case 4: return 8;
	default: return 0;
	}
}
constexpr int functionKeySpan(int fi)
{
	switch (fi)
	{
	case 0: return 2;
	case 1: return 2;
	case 2: return 3;
	case 3: return 1;
	case 4: return 2;
	default: return 1;
	}
}
constexpr int functionKeyAtCol(int col)
{
	if (col < 2) return 0;
	if (col < 4) return 1;
	if (col < 7) return 2;
	if (col == 7) return 3;
	return 4;
}
constexpr int functionKeyIndex(int fi) { return 40 + functionKeyC0(fi); }

constexpr int functionKeyFromIndex(int idx)
{
	for (int fi = 0; fi < functionKeyCount(); fi++)
		if (functionKeyIndex(fi) == idx) return fi;
	return -1;
}

constexpr bool validKeyIndex(int idx)
{
	if (idx >= 0 && idx < 40) return true;
	return functionKeyFromIndex(idx) >= 0;
}

constexpr KeyGeom keyGeomFor(int idx)
{
	KeyGeom g;
	if (idx >= 0 && idx < 40)
	{
		int row = idx / 10, col = idx % 10;
		g.x = keyLeft(col);
		g.y = keyTop(row);
		g.w = keyWidthForSpan(col, 1);
		g.h = kKeyH;
		g.valid = true;
	}
	else
	{
		int fi = functionKeyFromIndex(idx);
		if (fi >= 0)
		{
			int c0 = functionKeyC0(fi), span = functionKeySpan(fi);
			g.x = keyLeft(c0);
			g.y = keyTop(4);
			g.w = keyWidthForSpan(c0, span);
			g.h = kKeyH;
			g.valid = true;
		}
	}
	return g;
}

inline char keyChar(int layer, int row, int col)
{
	static const char* const rows[3][4] = {
		{"1234567890", "qwertyuiop", "asdfghjkl;", "zxcvbnm,./"},
		{"!@#$%^&*()", "QWERTYUIOP", "ASDFGHJKL:", "ZXCVBNM<>?"},
		{"~`'\"-_=+\\|", "[]{}<>()!?", "@#$%^&*;:/", ",.?!@#&*-_"},
	};
	if (layer < 0 || layer > 2 || row < 0 || row > 3 || col < 0 || col > 9) return '?';
	return rows[layer][row][col];
}

inline int toggleShift(int layer) { return layer == 1 ? 0 : 1; }
inline int toggleSymbols(int layer) { return layer == 2 ? 0 : 2; }

constexpr int keyRow(int idx)
{
	if (idx < 0 || idx >= 40) return 4;
	return idx / 10;
}
constexpr int keyCol(int idx)
{
	if (idx >= 0 && idx < 40) return idx % 10;
	int fi = functionKeyFromIndex(idx);
	return fi >= 0 ? functionKeyC0(fi) : 0;
}

enum class TypingFocus
{
	Key = 0,
	Field = 1,
	Clear = 2,
};
enum class ResultsFocus
{
	Row = 0,
	Field = 1,
	Clear = 2,
};
enum class NavDir
{
	Left = 0,
	Right = 1,
	Up = 2,
	Down = 3,
};

struct TypingNav
{
	TypingFocus focus = TypingFocus::Key;
	int key = kKeyDefault;
};

inline int normalizeTypingKey(int key)
{
	return validKeyIndex(key) ? key : kKeyDefault;
}

// D-pad focus movement for the typing screen. Wide bottom-row keys are treated as single stops so
// Left/Right steps across whole function keys, while Up/Down enters/leaves them by their columns.
inline TypingNav moveTypingFocus(TypingFocus focus, int key, NavDir dir, bool hasClear)
{
	key = normalizeTypingKey(key);
	TypingNav out{focus, key};
	if (focus == TypingFocus::Field)
	{
		if (dir == NavDir::Right && hasClear) out.focus = TypingFocus::Clear;
		else if (dir == NavDir::Down)
		{
			out.focus = TypingFocus::Key;
			out.key = keyCol(key);
		}
		return out;
	}
	if (focus == TypingFocus::Clear)
	{
		if (!hasClear) out.focus = TypingFocus::Field;
		else if (dir == NavDir::Left) out.focus = TypingFocus::Field;
		else if (dir == NavDir::Down)
		{
			out.focus = TypingFocus::Key;
			out.key = keyCol(key);
		}
		return out;
	}
	int row = keyRow(key), col = keyCol(key);
	if (dir == NavDir::Left || dir == NavDir::Right)
	{
		int step = dir == NavDir::Left ? -1 : 1;
		if (row < 4)
		{
			col = std::max(0, std::min(9, col + step));
			out.key = row * 10 + col;
		}
		else
		{
			int fi = functionKeyFromIndex(key);
			if (fi < 0) fi = functionKeyAtCol(col);
			fi = std::max(0, std::min(functionKeyCount() - 1, fi + step));
			out.key = functionKeyIndex(fi);
		}
		return out;
	}
	if (dir == NavDir::Up)
	{
		if (row == 0)
		{
			out.focus = TypingFocus::Field;
			return out;
		}
		if (row == 4) out.key = 30 + col;
		else out.key = (row - 1) * 10 + col;
		return out;
	}
	// Down
	if (row < 3) out.key = (row + 1) * 10 + col;
	else if (row == 3) out.key = functionKeyIndex(functionKeyAtCol(col));
	return out;
}

struct ResultsNav
{
	ResultsFocus focus = ResultsFocus::Row;
	int rowDelta = 0;
};

inline ResultsNav moveResultsFocus(ResultsFocus focus, int sel, int itemCount, NavDir dir, bool hasClear)
{
	ResultsNav out{focus, 0};
	if (focus == ResultsFocus::Row)
	{
		if (itemCount <= 0)
		{
			out.focus = ResultsFocus::Field;
			return out;
		}
		if (dir == NavDir::Up)
		{
			if (sel <= 0) out.focus = ResultsFocus::Field;
			else out.rowDelta = -1;
		}
		else if (dir == NavDir::Down) out.rowDelta = 1;
		return out;
	}
	if (focus == ResultsFocus::Field)
	{
		if (dir == NavDir::Right && hasClear) out.focus = ResultsFocus::Clear;
		else if (dir == NavDir::Down && itemCount > 0) out.focus = ResultsFocus::Row;
		return out;
	}
	if (dir == NavDir::Left) out.focus = ResultsFocus::Field;
	else if (dir == NavDir::Down)
	{
		out.focus = (itemCount > 0) ? ResultsFocus::Row : ResultsFocus::Field;
	}
	return out;
}

inline bool typingKeyFocused(TypingFocus f) { return f == TypingFocus::Key; }
inline bool typingFieldFocused(TypingFocus f) { return f == TypingFocus::Field; }
inline bool typingClearFocused(TypingFocus f, bool hasClear) { return f == TypingFocus::Clear && hasClear; }

inline bool resultsFieldFocused(ResultsFocus f) { return f == ResultsFocus::Field; }
inline bool resultsClearFocused(ResultsFocus f, bool hasClear) { return f == ResultsFocus::Clear && hasClear; }
inline bool resultsRowFocused(ResultsFocus f, int idx, int sel, int count)
{
	return f == ResultsFocus::Row && idx == sel && idx >= 0 && idx < count;
}

inline Rect insetRect(Rect r, int inset)
{
	if (inset <= 0) return r;
	return Rect{r.x + inset, r.y + inset, std::max(0, r.w - 2 * inset), std::max(0, r.h - 2 * inset)};
}

inline KeyGeom mainKeyFillGeom(bool focused)
{
	KeyGeom g = keyGeomFor(kKeySearch);
	if (!g.valid) return g;
	if (focused)
	{
		g.x += kMainKeyFocusGapPx;
		g.y += kMainKeyFocusGapPx;
		g.w = std::max(0, g.w - 2 * kMainKeyFocusGapPx);
		g.h = std::max(0, g.h - 2 * kMainKeyFocusGapPx);
	}
	return g;
}

// Results geometry.
constexpr int rowTop(int index) { return kRowY + index * kRowPitch; }
constexpr int visibleRowCount(int itemCount) { return std::max(0, std::min(kVisibleRows, itemCount)); }

enum class ResultsStatus
{
	Loading = 0,
	Error = 1,
	Empty = 2,
	Results = 3,
};
inline ResultsStatus resultsStatus(bool loading, bool hasError, bool hasItems)
{
	if (loading && !hasItems) return ResultsStatus::Loading;
	if (hasItems) return ResultsStatus::Results;
	if (hasError) return ResultsStatus::Error;
	return ResultsStatus::Empty;
}

// Query helpers.
inline std::string trimQuery(const std::string& raw)
{
	std::string s = raw;
	btTrim(s);
	return s;
}

template <typename Measure>
inline std::string fitTailQuery(const std::string& s, int maxWidth, Measure measure)
{
	if (maxWidth <= 0) return std::string();
	if (measure(s) <= maxWidth) return s;
	std::string out = s;
	while (!out.empty() && measure(out) > maxWidth)
	{
		out.erase(0, 1);
		while (!out.empty() && ((unsigned char)out[0] & 0xC0) == 0x80) out.erase(0, 1);
	}
	return out;
}

inline bool bareTokenLooksLikeId(const std::string& token)
{
	if (!btValidVideoId(token)) return false;
	bool lower = false, upper = false, other = false;
	for (unsigned char c : token)
	{
		if (c >= 'a' && c <= 'z') lower = true;
		else if (c >= 'A' && c <= 'Z') upper = true;
		else other = true;
	}
	return other || (lower && upper);
}

inline bool inputOpensVideo(const std::string& raw, bool kidsMode)
{
	if (kidsMode) return false;
	std::string q = trimQuery(raw);
	if (q.empty()) return false;
	std::string canon, id, err;
	if (!btNormalizeYouTubeUrl(q, canon, id, err)) return false;
	bool bareToken = (q == id);
	return !bareToken || bareTokenLooksLikeId(q);
}

inline const char* mainKeyLabel(const std::string& raw, bool kidsMode)
{
	return inputOpensVideo(raw, kidsMode) ? "Open video" : "Search";
}

inline std::string durationBadgeText(const std::string& duration)
{
	std::string s = trimQuery(duration);
	if (s.empty()) return "";
	std::string low;
	low.reserve(s.size());
	for (unsigned char c : s) low.push_back((char)std::tolower(c));
	if (low == "live" || low == "live now" || low == "streamed live") return "LIVE";
	if (s == "Short" || s == "short") return "";
	return s;
}

inline std::string joinMetadata(const std::vector<std::string>& parts)
{
	std::string out;
	for (const auto& p : parts)
	{
		if (p.empty()) continue;
		if (!out.empty()) out += " \xC2\xB7 ";
		out += p;
	}
	return out;
}

inline std::string videoMetadata(const std::string& channel, const std::string& views, const std::string& published)
{
	return joinMetadata({channel, views, published});
}

struct Crop
{
	int x = 0, y = 0, w = 0, h = 0;
};

inline Crop aspectFillCrop(int srcW, int srcH, int dstW, int dstH)
{
	Crop c{0, 0, std::max(0, srcW), std::max(0, srcH)};
	if (srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0) return c;
	double srcAspect = (double)srcW / (double)srcH;
	double dstAspect = (double)dstW / (double)dstH;
	if (srcAspect > dstAspect)
	{
		c.w = std::max(1, (int)std::lround((double)srcH * dstAspect));
		c.x = (srcW - c.w) / 2;
	}
	else if (srcAspect < dstAspect)
	{
		c.h = std::max(1, (int)std::lround((double)srcW / dstAspect));
		c.y = (srcH - c.h) / 2;
	}
	return c;
}

template <typename Measure>
inline std::vector<std::string> clampTitleLines(std::vector<std::string> wrapped, int maxWidth, Measure measure)
{
	if (wrapped.size() <= 2) return wrapped;
	wrapped.resize(2);
	std::string& second = wrapped[1];
	while (!second.empty() && measure(second + "...") > maxWidth)
	{
		second.pop_back();
		while (!second.empty() && (((unsigned char)second.back() & 0xC0) == 0x80)) second.pop_back();
	}
	second += "...";
	return wrapped;
}

inline bool shouldRequestThumbnail(const std::string& videoId, bool isChannel)
{
	return !isChannel && btValidVideoId(videoId);
}

struct SearchView
{
	int sel = 0, top = 0;
};
inline SearchView clampSearchView(SearchView v, int count)
{
	if (count <= 0) return SearchView{0, 0};
	v.sel = std::max(0, std::min(count - 1, v.sel));
	v.top = std::max(0, std::min(std::max(0, count - kVisibleRows), v.top));
	if (v.sel < v.top) v.top = v.sel;
	if (v.sel >= v.top + kVisibleRows) v.top = v.sel - kVisibleRows + 1;
	v.top = std::max(0, std::min(std::max(0, count - kVisibleRows), v.top));
	return v;
}

// Typing hides the dock; leaving typing restores the unchanged, inactive dock on Results.
inline bool dockVisible(bool typingScreen) { return !typingScreen; }
inline bool dockActiveOnResults() { return false; }
} // namespace searchui
