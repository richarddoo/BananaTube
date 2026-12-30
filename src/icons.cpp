// BananaTube - smooth Material/YouTube-style icon and logo rasterizer (4x4 supersampling, cached textures).
#include "icons.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kSS = 6; // 6x6 supersamples per output pixel

SDL_Renderer* gRen = nullptr;
float gScale = 1.0f;
std::map<uint64_t, SDL_Texture*> gCache;
std::map<uint64_t, SDL_Texture*> gLogoCache;
std::map<uint64_t, SDL_Texture*> gSpinnerCache;
struct CornerKey
{
	int r;
	unsigned char rr, gg, bb, aa;
	bool operator<(const CornerKey& o) const
	{
		if (r != o.r) return r < o.r;
		if (rr != o.rr) return rr < o.rr;
		if (gg != o.gg) return gg < o.gg;
		if (bb != o.bb) return bb < o.bb;
		return aa < o.aa;
	}
};
std::map<CornerKey, SDL_Texture*> gCornerCache;
std::map<CornerKey, SDL_Texture*> gMaskCache;

inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float len2(float x, float y) { return std::sqrt(x * x + y * y); }
inline float sdCircle(float px, float py, float cx, float cy, float r) { return len2(px - cx, py - cy) - r; }

float sdRoundBox(float px, float py, float cx, float cy, float hx, float hy, float r)
{
	float qx = std::fabs(px - cx) - hx + r, qy = std::fabs(py - cy) - hy + r;
	float ax = std::max(qx, 0.f), ay = std::max(qy, 0.f);
	return len2(ax, ay) + std::min(std::max(qx, qy), 0.f) - r;
}

float sdCapsule(float px, float py, float ax, float ay, float bx, float by, float r)
{
	float pax = px - ax, pay = py - ay, bax = bx - ax, bay = by - ay;
	float d = bax * bax + bay * bay;
	float h = d > 1e-9f ? clampf((pax * bax + pay * bay) / d, 0.f, 1.f) : 0.f;
	return len2(pax - bax * h, pay - bay * h) - r;
}

float distSegment(float px, float py, float ax, float ay, float bx, float by)
{
	float pax = px - ax, pay = py - ay, bax = bx - ax, bay = by - ay;
	float d = bax * bax + bay * bay;
	float h = d > 1e-9f ? clampf((pax * bax + pay * bay) / d, 0.f, 1.f) : 0.f;
	return len2(pax - bax * h, pay - bay * h);
}

bool pointInPoly(float px, float py, const float* p, int n)
{
	bool in = false;
	for (int i = 0, j = n - 1; i < n; j = i++)
	{
		float xi = p[2 * i], yi = p[2 * i + 1], xj = p[2 * j], yj = p[2 * j + 1];
		if (((yi > py) != (yj > py)) && (px < (xj - xi) * (py - yi) / (yj - yi) + xi)) in = !in;
	}
	return in;
}

float sdPoly(float px, float py, const float* p, int n)
{
	float d2 = 1e9f;
	bool in = pointInPoly(px, py, p, n);
	for (int i = 0, j = n - 1; i < n; j = i++)
	{
		float d = distSegment(px, py, p[2 * j], p[2 * j + 1], p[2 * i], p[2 * i + 1]);
		if (d < d2) d2 = d;
	}
	return in ? -d2 : d2;
}

bool arcRing(float px, float py, float cx, float cy, float rad, float thick, float a0, float a1)
{
	float dx = px - cx, dy = py - cy;
	float d = len2(dx, dy);
	float r2 = thick * 0.5f;
	if (std::fabs(d - rad) <= r2)
	{
		float a = std::atan2(dy, dx);
		while (a < a0) a += 2.f * kPi;
		while (a > a0 + 2.f * kPi) a -= 2.f * kPi;
		if (a <= a1) return true;
	}
	float x0 = cx + std::cos(a0) * rad, y0 = cy + std::sin(a0) * rad;
	float x1 = cx + std::cos(a1) * rad, y1 = cy + std::sin(a1) * rad;
	return len2(px - x0, py - y0) <= r2 || len2(px - x1, py - y1) <= r2;
}

// ---- 24x24 icon geometry ----
float sdHomeShape(float x, float y)
{
	static const float roof[] = {12.f, 3.1f, 2.2f, 11.7f, 21.8f, 11.7f};
	float outer = std::min(sdPoly(x, y, roof, 3), sdRoundBox(x, y, 12.f, 16.0f, 6.6f, 5.2f, 1.6f));
	float door = sdRoundBox(x, y, 12.f, 18.6f, 2.1f, 3.0f, 0.9f);
	return std::max(outer, -door);
}

float sdSubsFront(float x, float y) { return sdRoundBox(x, y, 12.f, 9.4f, 8.4f, 6.4f, 2.8f); }
bool subsPlayInside(float x, float y)
{
	static const float tri[] = {10.2f, 6.3f, 10.2f, 12.9f, 15.5f, 9.6f};
	return pointInPoly(x, y, tri, 3);
}
bool subsBarsInside(float x, float y)
{
	return sdCapsule(x, y, 5.0f, 18.9f, 19.0f, 18.9f, 0.95f) <= 0.f ||
	       sdCapsule(x, y, 7.5f, 22.0f, 16.5f, 22.0f, 0.95f) <= 0.f;
}

float sdYouOuter(float x, float y) { return sdCircle(x, y, 12.f, 12.f, 8.6f); }
float sdYouHead(float x, float y) { return sdCircle(x, y, 12.f, 9.3f, 2.9f); }
bool youShouldersInside(float x, float y)
{
	float ex = (x - 12.f) / 5.4f, ey = (y - 19.2f) / 4.6f;
	return y > 12.6f && ex * ex + ey * ey <= 1.f;
}

bool gearInside(float x, float y)
{
	float dx = x - 12.f, dy = y - 12.f;
	float body = sdCircle(x, y, 12.f, 12.f, 7.35f);
	float shape = body;
	for (int k = 0; k < 8; k++)
	{
		float a = k * (kPi / 4.f);
		float c = std::cos(a), s = std::sin(a);
		float lx = dx * c + dy * s, ly = -dx * s + dy * c;
		float tooth = sdRoundBox(lx, ly, 9.2f, 0.f, 2.0f, 1.55f, 1.15f);
		if (tooth < shape) shape = tooth;
	}
	return shape <= 0.f && sdCircle(x, y, 12.f, 12.f, 3.05f) > 0.f;
}

float sdLikeUnion(float x, float y)
{
	// Thumb-up outline: separate cuff on the left and a raised thumb joining the palm.
	float cuff = sdRoundBox(x, y, 4.4f, 14.6f, 1.5f, 4.2f, 0.7f);
	float palm = sdRoundBox(x, y, 13.7f, 15.0f, 4.7f, 4.0f, 1.5f);
	float thumb = sdCapsule(x, y, 10.4f, 11.2f, 12.0f, 5.9f, 1.85f);
	float join = sdCircle(x, y, 10.9f, 11.4f, 1.7f);
	return std::min(std::min(cuff, palm), std::min(thumb, join));
}

float sdBookmarkPoly(float x, float y)
{
	static const float p[] = {7.0f, 4.0f, 17.0f, 4.0f, 17.0f, 20.2f, 12.0f, 16.2f, 7.0f, 20.2f};
	return sdPoly(x, y, p, 5);
}

// Tabler outline icons (24x24 grid, ~2px round strokes).
bool tablerHomeInside(float x, float y)
{
	const float w = 0.92f;
	// Roof and eaves: M5 12H3l9-9 9 9h-2
	if (sdCapsule(x, y, 3.2f, 12.0f, 12.0f, 3.2f, w) <= 0.f) return true;
	if (sdCapsule(x, y, 12.0f, 3.2f, 20.8f, 12.0f, w) <= 0.f) return true;
	// Walls: open-top rounded U (M5 12v7a2 2 0 0 0 2 2h10a2 2 0 0 0 2-2v-7)
	if (sdCapsule(x, y, 5.0f, 12.0f, 5.0f, 19.0f, w) <= 0.f) return true;
	if (sdCapsule(x, y, 19.0f, 12.0f, 19.0f, 19.0f, w) <= 0.f) return true;
	if (arcRing(x, y, 7.0f, 19.0f, 2.0f, w * 2.f, kPi * 0.5f, kPi) ) return true;
	if (arcRing(x, y, 17.0f, 19.0f, 2.0f, w * 2.f, 0.f, kPi * 0.5f)) return true;
	if (sdCapsule(x, y, 7.0f, 21.0f, 17.0f, 21.0f, w) <= 0.f) return true;
	// Door: M9 21v-6a2 2 0 0 1 2-2h2a2 2 0 0 1 2 2v6
	if (sdCapsule(x, y, 9.0f, 21.0f, 9.0f, 15.0f, w) <= 0.f) return true;
	if (sdCapsule(x, y, 15.0f, 21.0f, 15.0f, 15.0f, w) <= 0.f) return true;
	if (arcRing(x, y, 11.0f, 15.0f, 2.0f, w * 2.f, kPi, kPi * 1.5f)) return true;
	if (arcRing(x, y, 13.0f, 15.0f, 2.0f, w * 2.f, -kPi * 0.5f, 0.f)) return true;
	if (sdCapsule(x, y, 11.0f, 13.0f, 13.0f, 13.0f, w) <= 0.f) return true;
	return false;
}

bool tablerMessageInside(float x, float y)
{
	const float w = 0.92f;
	if (std::fabs(sdRoundBox(x, y, 12.0f, 11.0f, 8.8f, 6.8f, 3.0f)) <= w) return true;
	if (sdCapsule(x, y, 10.0f, 17.8f, 5.2f, 21.0f, w) <= 0.f) return true;
	if (sdCapsule(x, y, 5.2f, 21.0f, 5.2f, 17.8f, w) <= 0.f) return true;
	if (sdCapsule(x, y, 8.0f, 9.0f, 16.0f, 9.0f, w) <= 0.f) return true;
	if (sdCapsule(x, y, 8.0f, 13.0f, 14.0f, 13.0f, w) <= 0.f) return true;
	return false;
}

bool tablerVolumeInside(float x, float y)
{
	static const float spk[] = {3.4f, 9.4f, 7.0f, 9.4f, 11.6f, 5.0f, 11.6f, 19.0f, 7.0f, 14.6f, 3.4f, 14.6f};
	if (std::fabs(sdPoly(x, y, spk, 6)) <= 0.92f) return true;
	if (arcRing(x, y, 11.8f, 12.0f, 4.8f, 1.7f, -0.82f, 0.82f)) return true;
	if (arcRing(x, y, 11.8f, 12.0f, 7.8f, 1.7f, -0.82f, 0.82f)) return true;
	return false;
}

bool tablerEyeInside(float x, float y)
{
	// Tabler eye outline: almond-shaped lid plus an outlined pupil.
	const float nx = (x - 12.0f) / 9.0f;
	const float h = 5.55f;
	bool outer = false;
	if (std::fabs(nx) <= 1.0f)
	{
		float curve = h * (1.0f - nx * nx);
		float side = y >= 12.0f ? 1.0f : -1.0f;
		float ey = 12.0f + side * curve;
		float slope = side * h * (-2.0f * nx / 9.0f);
		float d = std::fabs(y - ey) / std::sqrt(1.0f + slope * slope);
		outer = d <= 0.98f;
	}
	if (len2(x - 3.0f, y - 12.0f) <= 0.98f || len2(x - 21.0f, y - 12.0f) <= 0.98f) outer = true;
	if (outer) return true;
	return std::fabs(len2(x - 12.0f, y - 12.0f) - 2.35f) <= 0.92f;
}

bool tablerPhotoInside(float x, float y)
{
	if (std::fabs(sdRoundBox(x, y, 12.0f, 12.0f, 8.4f, 7.2f, 2.0f)) <= 0.95f) return true;
	if (std::fabs(sdCircle(x, y, 8.4f, 9.2f, 1.55f)) <= 0.85f) return true;
	if (sdCapsule(x, y, 4.8f, 17.0f, 9.4f, 12.4f, 0.85f) <= 0.f) return true;
	if (sdCapsule(x, y, 9.4f, 12.4f, 13.2f, 16.2f, 0.85f) <= 0.f) return true;
	if (sdCapsule(x, y, 13.2f, 16.2f, 15.4f, 14.0f, 0.85f) <= 0.f) return true;
	if (sdCapsule(x, y, 15.4f, 14.0f, 19.2f, 17.8f, 0.85f) <= 0.f) return true;
	return false;
}

bool tablerShiftInside(float x, float y)
{
	static const float arrow[] = {12.0f, 3.4f, 21.0f, 12.4f, 15.4f, 12.4f, 15.4f, 20.0f,
	                              8.6f, 20.0f, 8.6f, 12.4f, 3.0f, 12.4f};
	return std::fabs(sdPoly(x, y, arrow, 7)) <= 1.0f;
}

bool iconInside(BtIcon ic, float x, float y)
{
	switch (ic)
	{
	case IC_HOME: return std::fabs(sdHomeShape(x, y)) <= 0.95f;
	case IC_HOME_FILLED: return sdHomeShape(x, y) <= 0.f;
	case IC_SUBS: return std::fabs(sdSubsFront(x, y)) <= 0.9f || subsPlayInside(x, y) || subsBarsInside(x, y);
	case IC_SUBS_FILLED: return (sdSubsFront(x, y) <= 0.f && !subsPlayInside(x, y)) || subsBarsInside(x, y);
	case IC_YOU:
		return std::fabs(sdYouOuter(x, y)) <= 0.9f || sdYouHead(x, y) <= 0.f ||
		       (youShouldersInside(x, y) && sdYouOuter(x, y) < -1.0f);
	case IC_YOU_FILLED:
		return sdYouOuter(x, y) <= 0.f && sdYouHead(x, y) > 0.f && !youShouldersInside(x, y);
	case IC_SEARCH:
		return std::fabs(sdCircle(x, y, 10.4f, 10.4f, 6.5f)) <= 1.0f ||
		       sdCapsule(x, y, 15.2f, 15.2f, 20.2f, 20.2f, 1.3f) <= 0.f;
	case IC_HISTORY:
		return std::fabs(sdCircle(x, y, 12.f, 12.f, 8.4f)) <= 0.9f ||
		       sdCapsule(x, y, 12.f, 12.f, 12.f, 6.8f, 1.05f) <= 0.f ||
		       sdCapsule(x, y, 12.f, 12.f, 16.5f, 12.f, 1.05f) <= 0.f ||
		       sdCircle(x, y, 12.f, 12.f, 1.45f) <= 0.f;
	case IC_LIBRARY:
	{
		static const float tri[] = {15.2f, 13.2f, 15.2f, 21.2f, 22.2f, 17.2f};
		return sdCapsule(x, y, 3.8f, 5.2f, 20.2f, 5.2f, 1.05f) <= 0.f ||
		       sdCapsule(x, y, 3.8f, 10.4f, 20.2f, 10.4f, 1.05f) <= 0.f ||
		       sdCapsule(x, y, 3.8f, 15.6f, 13.4f, 15.6f, 1.05f) <= 0.f ||
		       pointInPoly(x, y, tri, 3);
	}
	case IC_SETTINGS: return gearInside(x, y);
	case IC_CHEVRON:
		return sdCapsule(x, y, 8.5f, 5.8f, 15.8f, 12.f, 1.55f) <= 0.f ||
		       sdCapsule(x, y, 15.8f, 12.f, 8.5f, 18.2f, 1.55f) <= 0.f;
	case IC_VOLUME:
	{
		static const float spk[] = {3.5f, 9.3f, 7.2f, 9.3f, 12.2f, 4.8f, 12.2f, 19.2f, 7.2f, 14.7f, 3.5f, 14.7f};
		return pointInPoly(x, y, spk, 6) ||
		       arcRing(x, y, 12.2f, 12.f, 4.9f, 1.7f, -0.9f, 0.9f) ||
		       arcRing(x, y, 12.2f, 12.f, 8.0f, 1.7f, -0.9f, 0.9f);
	}
	case IC_CHECK:
		return sdCapsule(x, y, 4.8f, 12.4f, 9.6f, 17.2f, 1.8f) <= 0.f ||
		       sdCapsule(x, y, 9.6f, 17.2f, 19.2f, 7.2f, 1.8f) <= 0.f;
	case IC_PLAY:
	{
		static const float tri[] = {8.2f, 4.8f, 8.2f, 19.2f, 19.6f, 12.f};
		return pointInPoly(x, y, tri, 3);
	}
	case IC_PAUSE:
		return sdRoundBox(x, y, 8.2f, 12.f, 1.9f, 6.9f, 1.0f) <= 0.f ||
		       sdRoundBox(x, y, 15.8f, 12.f, 1.9f, 6.9f, 1.0f) <= 0.f;
	case IC_STOP:
		return sdRoundBox(x, y, 12.f, 12.f, 6.0f, 6.0f, 2.0f) <= 0.f;
	case IC_CLOSE:
		return sdCapsule(x, y, 6.0f, 6.0f, 18.0f, 18.0f, 1.55f) <= 0.f ||
		       sdCapsule(x, y, 18.0f, 6.0f, 6.0f, 18.0f, 1.55f) <= 0.f;
	case IC_DOWNLOAD:
		return sdCapsule(x, y, 12.f, 4.2f, 12.f, 14.2f, 1.45f) <= 0.f ||
		       sdCapsule(x, y, 7.2f, 10.2f, 12.f, 15.0f, 1.45f) <= 0.f ||
		       sdCapsule(x, y, 16.8f, 10.2f, 12.f, 15.0f, 1.45f) <= 0.f ||
		       sdCapsule(x, y, 4.4f, 19.2f, 19.6f, 19.2f, 1.45f) <= 0.f;
	case IC_DELETE:
		return sdCapsule(x, y, 4.2f, 6.2f, 19.8f, 6.2f, 1.25f) <= 0.f ||
		       sdRoundBox(x, y, 12.f, 4.4f, 3.2f, 1.15f, 0.8f) <= 0.f ||
		       std::fabs(sdRoundBox(x, y, 12.f, 14.3f, 5.4f, 6.6f, 1.4f)) <= 1.05f ||
		       sdCapsule(x, y, 9.9f, 10.3f, 9.9f, 17.8f, 0.75f) <= 0.f ||
		       sdCapsule(x, y, 14.1f, 10.3f, 14.1f, 17.8f, 0.75f) <= 0.f;
	case IC_LIKE:
		return std::fabs(sdLikeUnion(x, y)) <= 1.05f;
	case IC_BOOKMARK:
		return std::fabs(sdBookmarkPoly(x, y)) <= 1.15f;
	case IC_BACK:
		return sdCapsule(x, y, 20.0f, 12.f, 5.0f, 12.f, 1.55f) <= 0.f ||
		       sdCapsule(x, y, 11.4f, 6.3f, 5.2f, 12.f, 1.55f) <= 0.f ||
		       sdCapsule(x, y, 11.4f, 17.7f, 5.2f, 12.f, 1.55f) <= 0.f;
	case IC_VIDEO:
		return std::fabs(sdRoundBox(x, y, 12.f, 12.f, 8.4f, 7.4f, 1.5f)) <= 1.0f ||
		       sdCapsule(x, y, 12.f, 4.6f, 12.f, 19.4f, 0.85f) <= 0.f ||
		       sdCapsule(x, y, 3.6f, 12.f, 20.4f, 12.f, 0.85f) <= 0.f;
	case IC_MUSIC:
		return sdCircle(x, y, 7.6f, 17.8f, 2.6f) <= 0.f ||
		       sdCircle(x, y, 16.4f, 15.8f, 2.6f) <= 0.f ||
		       sdCapsule(x, y, 9.9f, 17.8f, 9.9f, 7.2f, 1.15f) <= 0.f ||
		       sdCapsule(x, y, 18.7f, 15.8f, 18.7f, 5.2f, 1.15f) <= 0.f ||
		       sdCapsule(x, y, 9.9f, 6.8f, 18.7f, 4.8f, 1.6f) <= 0.f;
	case IC_PLUS:
		return sdCapsule(x, y, 4.8f, 12.f, 19.2f, 12.f, 1.55f) <= 0.f ||
		       sdCapsule(x, y, 12.f, 4.8f, 12.f, 19.2f, 1.55f) <= 0.f;
	case IC_MINUS:
		return sdCapsule(x, y, 4.8f, 12.f, 19.2f, 12.f, 1.55f) <= 0.f;
	case IC_BACKSPACE:
	{
		static const float tag[] = {9.0f, 4.8f, 20.4f, 4.8f, 20.4f, 19.2f, 9.0f, 19.2f, 3.8f, 12.f};
		return std::fabs(sdPoly(x, y, tag, 5)) <= 1.15f ||
		       sdCapsule(x, y, 11.4f, 9.2f, 15.8f, 14.8f, 1.05f) <= 0.f ||
		       sdCapsule(x, y, 15.8f, 9.2f, 11.4f, 14.8f, 1.05f) <= 0.f;
	}
	case IC_CHEVRON_LEFT:
		return sdCapsule(x, y, 15.8f, 5.8f, 8.5f, 12.f, 1.55f) <= 0.f ||
		       sdCapsule(x, y, 8.5f, 12.f, 15.8f, 18.2f, 1.55f) <= 0.f;
	case IC_TABLER_SWAP:
		return sdCapsule(x, y, 16.0f, 3.6f, 20.0f, 7.6f, 0.95f) <= 0.f ||
		       sdCapsule(x, y, 20.0f, 7.6f, 16.0f, 11.6f, 0.95f) <= 0.f ||
		       sdCapsule(x, y, 4.0f, 7.6f, 20.0f, 7.6f, 0.95f) <= 0.f ||
		       sdCapsule(x, y, 8.0f, 20.4f, 4.0f, 16.4f, 0.95f) <= 0.f ||
		       sdCapsule(x, y, 4.0f, 16.4f, 8.0f, 12.4f, 0.95f) <= 0.f ||
		       sdCapsule(x, y, 4.0f, 16.4f, 20.0f, 16.4f, 0.95f) <= 0.f;
	case IC_TABLER_HOME: return tablerHomeInside(x, y);
	case IC_TABLER_CHEVRON_UP:
		return sdCapsule(x, y, 6.2f, 14.8f, 12.0f, 9.0f, 0.95f) <= 0.f ||
		       sdCapsule(x, y, 12.0f, 9.0f, 17.8f, 14.8f, 0.95f) <= 0.f;
	case IC_TABLER_CHEVRON_DOWN:
		return sdCapsule(x, y, 6.2f, 9.2f, 12.0f, 15.0f, 0.95f) <= 0.f ||
		       sdCapsule(x, y, 12.0f, 15.0f, 17.8f, 9.2f, 0.95f) <= 0.f;
	case IC_TABLER_PLAYER_PLAY:
	{
		static const float tri[] = {7.2f, 4.4f, 7.2f, 19.6f, 19.6f, 12.0f};
		return std::fabs(sdPoly(x, y, tri, 3)) <= 0.95f;
	}
	case IC_TABLER_PLAYER_PAUSE:
		return std::fabs(sdRoundBox(x, y, 8.0f, 12.0f, 2.1f, 7.0f, 1.0f)) <= 0.92f ||
		       std::fabs(sdRoundBox(x, y, 16.0f, 12.0f, 2.1f, 7.0f, 1.0f)) <= 0.92f;
	case IC_TABLER_MESSAGE: return tablerMessageInside(x, y);
	case IC_TABLER_VOLUME: return tablerVolumeInside(x, y);
	case IC_TABLER_ARROW_LEFT:
		return sdCapsule(x, y, 19.0f, 12.0f, 5.0f, 12.0f, 0.95f) <= 0.f ||
		       sdCapsule(x, y, 5.0f, 12.0f, 11.0f, 6.0f, 0.95f) <= 0.f ||
		       sdCapsule(x, y, 5.0f, 12.0f, 11.0f, 18.0f, 0.95f) <= 0.f;
	case IC_TABLER_EYE: return tablerEyeInside(x, y);
	case IC_TABLER_SHIFT: return tablerShiftInside(x, y);
	case IC_TABLER_PHOTO: return tablerPhotoInside(x, y);
	case IC_BAN:
		return std::fabs(sdCircle(x, y, 12.f, 12.f, 8.4f)) <= 1.15f ||
		       sdCapsule(x, y, 6.2f, 6.2f, 17.8f, 17.8f, 1.15f) <= 0.f;
	default: return false;
	}
}

// ---- banana play-badge logo (logical 38 x 27) ----
struct LogoColor { float r, g, b, a; };

bool logoBananaInside(float x, float y)
{
	// Tapered curved band (quadratic Bezier sampled into short circles/capsules): a banana line through the badge.
	const float p0x = 5.4f, p0y = 20.6f, p1x = 18.6f, p1y = 26.2f, p2x = 32.8f, p2y = 7.2f;
	const int N = 22;
	float cx[23], cy[23], rr[23];
	for (int i = 0; i <= N; i++)
	{
		float t = (float)i / N, u = 1.f - t;
		cx[i] = u * u * p0x + 2.f * u * t * p1x + t * t * p2x;
		cy[i] = u * u * p0y + 2.f * u * t * p1y + t * t * p2y;
		rr[i] = 1.05f + 1.3f * std::sin(kPi * t);
	}
	for (int i = 0; i < N; i++)
		if (distSegment(x, y, cx[i], cy[i], cx[i + 1], cy[i + 1]) <= (rr[i] + rr[i + 1]) * 0.5f) return true;
	return false;
}

LogoColor logoSample(float x, float y)
{
	// rounded YouTube-style play badge
	if (sdRoundBox(x, y, 19.f, 13.5f, 18.4f, 12.9f, 8.0f) > 0.f) return {0, 0, 0, 0};
	// bright yellow badge
	LogoColor c{255.f, 210.f, 63.f, 1.f};
	// deep-yellow banana curve through the badge
	if (logoBananaInside(x, y)) c = {222.f, 160.f, 8.f, 1.f};
	// white play triangle on top
	static const float tri[] = {16.0f, 7.7f, 16.0f, 19.3f, 25.8f, 13.5f};
	if (pointInPoly(x, y, tri, 3)) c = {247.f, 247.f, 247.f, 1.f};
	return c;
}

SDL_Texture* makeTexture(int pw, int ph, const uint8_t* rgba)
{
	if (!gRen || pw <= 0 || ph <= 0) return nullptr;
	SDL_Texture* tex = SDL_CreateTexture(gRen, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, pw, ph);
	if (!tex) return nullptr;
	SDL_UpdateTexture(tex, nullptr, rgba, pw * 4);
	SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
	return tex;
}

} // namespace

void iconsInit(SDL_Renderer* ren, float uiScale)
{
	iconsShutdown();
	gRen = ren;
	gScale = uiScale > 0.25f ? uiScale : 1.f;
}

void iconsShutdown()
{
	for (auto& kv : gCache) if (kv.second) SDL_DestroyTexture(kv.second);
	for (auto& kv : gLogoCache) if (kv.second) SDL_DestroyTexture(kv.second);
	for (auto& kv : gSpinnerCache) if (kv.second) SDL_DestroyTexture(kv.second);
	for (auto& kv : gCornerCache) if (kv.second) SDL_DestroyTexture(kv.second);
	for (auto& kv : gMaskCache) if (kv.second) SDL_DestroyTexture(kv.second);
	gCache.clear();
	gLogoCache.clear();
	gSpinnerCache.clear();
	gCornerCache.clear();
	gMaskCache.clear();
	gRen = nullptr;
}

void drawIcon(BtIcon ic, int x, int y, int size, SDL_Color c)
{
	if (!gRen || size <= 0 || (int)ic < 0 || ic >= IC_COUNT) return;
	int pw = std::max(1, (int)std::lround(size * gScale));
	uint64_t key = ((uint64_t)ic) | ((uint64_t)size << 8) | ((uint64_t)pw << 24) |
	               ((uint64_t)c.r << 40) | ((uint64_t)c.g << 48) | ((uint64_t)c.b << 56);
	auto it = gCache.find(key);
	SDL_Texture* tex = it != gCache.end() ? it->second : nullptr;
	if (!tex)
	{
		std::vector<uint8_t> px((size_t)pw * pw * 4, 0);
		for (int py = 0; py < pw; py++)
		{
			for (int pxl = 0; pxl < pw; pxl++)
			{
				int hits = 0;
				for (int sy = 0; sy < kSS; sy++)
				{
					for (int sx = 0; sx < kSS; sx++)
					{
						float gx = (pxl + (sx + 0.5f) / kSS) * 24.f / pw;
						float gy = (py + (sy + 0.5f) / kSS) * 24.f / pw;
						if (iconInside(ic, gx, gy)) hits++;
					}
				}
				if (!hits) continue;
				float cov = (float)hits / (kSS * kSS);
				size_t o = ((size_t)py * pw + pxl) * 4;
				px[o] = c.r; px[o + 1] = c.g; px[o + 2] = c.b;
				px[o + 3] = (uint8_t)std::lround(cov * c.a);
			}
		}
		tex = makeTexture(pw, pw, px.data());
		if (!tex) return;
		gCache[key] = tex;
	}
	SDL_Rect dst{x, y, size, size};
	SDL_RenderCopy(gRen, tex, nullptr, &dst);
}

void drawSpinnerAA(int cx, int cy, int size, SDL_Color c, int phase)
{
	if (!gRen || size <= 0) return;
	int pw = std::max(1, (int)std::lround(size * gScale));
	int ph = ((phase % 12) + 12) % 12;
	uint64_t key = (uint64_t)pw | ((uint64_t)ph << 16) | ((uint64_t)c.r << 24) | ((uint64_t)c.g << 32) |
	               ((uint64_t)c.b << 40) | ((uint64_t)c.a << 48);
	auto it = gSpinnerCache.find(key);
	SDL_Texture* tex = it != gSpinnerCache.end() ? it->second : nullptr;
	if (!tex)
	{
		std::vector<uint8_t> px((size_t)pw * pw * 4, 0);
		const float start = (-120.0f + (float)ph * 30.0f) * kPi / 180.0f;
		const float sweep = 270.0f * kPi / 180.0f;
		const float ringR = 8.40f, halfStroke = 1.08f;
		for (int py = 0; py < pw; py++)
		{
			for (int pxl = 0; pxl < pw; pxl++)
			{
				int hits = 0;
				for (int sy = 0; sy < kSS; sy++)
				{
					for (int sx = 0; sx < kSS; sx++)
					{
						float gx = (pxl + (sx + 0.5f) / kSS) * 24.f / pw;
						float gy = (py + (sy + 0.5f) / kSS) * 24.f / pw;
						float dx = gx - 12.f, dy = gy - 12.f;
						float rr = std::sqrt(dx * dx + dy * dy);
						bool in = false;
						if (std::fabs(rr - ringR) <= halfStroke)
						{
							float a = std::atan2(dy, dx) - start;
							while (a < 0.f) a += 2.f * kPi;
							while (a >= 2.f * kPi) a -= 2.f * kPi;
							if (a <= sweep) in = true;
							else
							{
								float ax = 12.f + std::cos(start) * ringR, ay = 12.f + std::sin(start) * ringR;
								float bx = 12.f + std::cos(start + sweep) * ringR, by = 12.f + std::sin(start + sweep) * ringR;
								if (len2(gx - ax, gy - ay) <= halfStroke || len2(gx - bx, gy - by) <= halfStroke) in = true;
							}
						}
						if (in) hits++;
					}
				}
				if (!hits) continue;
				float cov = (float)hits / (float)(kSS * kSS);
				size_t o = ((size_t)py * pw + pxl) * 4;
				px[o] = c.r; px[o + 1] = c.g; px[o + 2] = c.b;
				px[o + 3] = (uint8_t)std::lround(cov * c.a);
			}
		}
		tex = makeTexture(pw, pw, px.data());
		if (!tex) return;
		if (gSpinnerCache.size() > 96)
		{
			for (auto& kv : gSpinnerCache) if (kv.second) SDL_DestroyTexture(kv.second);
			gSpinnerCache.clear();
		}
		gSpinnerCache[key] = tex;
	}
	SDL_Rect dst{cx - size / 2, cy - size / 2, size, size};
	SDL_RenderCopy(gRen, tex, nullptr, &dst);
}

void drawLogoBadge(int x, int y, int w, int h)
{
	if (!gRen || w <= 0 || h <= 0) return;
	int pw = std::max(1, (int)std::lround(w * gScale)), ph = std::max(1, (int)std::lround(h * gScale));
	uint64_t key = ((uint64_t)pw << 32) | (uint32_t)ph;
	auto it = gLogoCache.find(key);
	SDL_Texture* tex = it != gLogoCache.end() ? it->second : nullptr;
	if (!tex)
	{
		std::vector<uint8_t> px((size_t)pw * ph * 4, 0);
		for (int py = 0; py < ph; py++)
		{
			for (int pxl = 0; pxl < pw; pxl++)
			{
				float sr = 0, sg = 0, sb = 0, sa = 0;
				for (int sy = 0; sy < kSS; sy++)
				{
					for (int sx = 0; sx < kSS; sx++)
					{
						float gx = (pxl + (sx + 0.5f) / kSS) * 38.f / pw;
						float gy = (py + (sy + 0.5f) / kSS) * 27.f / ph;
						LogoColor c = logoSample(gx, gy);
						sr += c.r * c.a; sg += c.g * c.a; sb += c.b * c.a; sa += c.a;
					}
				}
				if (sa <= 0.f) continue;
				size_t o = ((size_t)py * pw + pxl) * 4;
				float inv = 1.f / sa, n = (float)(kSS * kSS);
				px[o] = (uint8_t)std::lround(sr * inv);
				px[o + 1] = (uint8_t)std::lround(sg * inv);
				px[o + 2] = (uint8_t)std::lround(sb * inv);
				px[o + 3] = (uint8_t)std::lround(255.f * sa / n);
			}
		}
		tex = makeTexture(pw, ph, px.data());
		if (!tex) return;
		gLogoCache[key] = tex;
	}
	SDL_Rect dst{x, y, w, h};
	SDL_RenderCopy(gRen, tex, nullptr, &dst);
}

namespace {

SDL_Texture* cornerTexture(int r, SDL_Color c, bool outside, bool maskMap)
{
	if (!gRen || r <= 0) return nullptr;
	auto& cache = maskMap ? gMaskCache : gCornerCache;
	CornerKey key{r, c.r, c.g, c.b, c.a};
	auto it = cache.find(key);
	if (it != cache.end()) return it->second;
	if (cache.size() > 512)
	{
		for (auto& kv : cache) if (kv.second) SDL_DestroyTexture(kv.second);
		cache.clear();
	}
	int pw = std::max(1, (int)std::lround(r * gScale));
	std::vector<uint8_t> px((size_t)pw * pw * 4, 0);
	const float rf = (float)r;
	for (int py = 0; py < pw; py++)
	{
		for (int pxl = 0; pxl < pw; pxl++)
		{
			int hits = 0;
			for (int sy = 0; sy < kSS; sy++)
			{
				for (int sx = 0; sx < kSS; sx++)
				{
					float gx = (pxl + (sx + 0.5f) / kSS) * rf / pw;
					float gy = (py + (sy + 0.5f) / kSS) * rf / pw;
					float dx = rf - gx, dy = rf - gy;
					bool inCorner = dx * dx + dy * dy <= rf * rf;
					if (outside ? !inCorner : inCorner) hits++;
				}
			}
			if (!hits) continue;
			float cov = (float)hits / (kSS * kSS);
			size_t o = ((size_t)py * pw + pxl) * 4;
			px[o] = c.r; px[o + 1] = c.g; px[o + 2] = c.b;
			px[o + 3] = (uint8_t)std::lround(cov * c.a);
		}
	}
	SDL_Texture* tex = makeTexture(pw, pw, px.data());
	if (tex) cache[key] = tex;
	return tex;
}

void drawCorners(SDL_Texture* tex, int x, int y, int w, int h, int r)
{
	if (!tex) return;
	SDL_Rect tl{x, y, r, r};
	SDL_Rect tr{x + w - r, y, r, r};
	SDL_Rect bl{x, y + h - r, r, r};
	SDL_Rect br{x + w - r, y + h - r, r, r};
	SDL_RenderCopy(gRen, tex, nullptr, &tl);
	SDL_RenderCopyEx(gRen, tex, nullptr, &tr, 0.0, nullptr, SDL_FLIP_HORIZONTAL);
	SDL_RenderCopyEx(gRen, tex, nullptr, &bl, 0.0, nullptr, SDL_FLIP_VERTICAL);
	SDL_RenderCopyEx(gRen, tex, nullptr, &br, 0.0, nullptr, (SDL_RendererFlip)(SDL_FLIP_HORIZONTAL | SDL_FLIP_VERTICAL));
}

} // namespace

void drawRoundRectAA(int x, int y, int w, int h, int r, SDL_Color fill)
{
	if (!gRen || w <= 0 || h <= 0) return;
	r = std::max(0, std::min(r, std::min(w, h) / 2));
	SDL_SetRenderDrawColor(gRen, fill.r, fill.g, fill.b, fill.a);
	if (r == 0)
	{
		SDL_Rect rr{x, y, w, h};
		SDL_RenderFillRect(gRen, &rr);
		return;
	}
	if (w - 2 * r > 0)
	{
		SDL_Rect rr{x + r, y, w - 2 * r, h};
		SDL_RenderFillRect(gRen, &rr);
	}
	if (h - 2 * r > 0)
	{
		SDL_Rect l{x, y + r, r, h - 2 * r};
		SDL_Rect rt{x + w - r, y + r, r, h - 2 * r};
		SDL_RenderFillRect(gRen, &l);
		SDL_RenderFillRect(gRen, &rt);
	}
	SDL_Texture* ct = cornerTexture(r, fill, false, false);
	drawCorners(ct, x, y, w, h, r);
}

void drawRoundBorderAA(int x, int y, int w, int h, int r, int borderW, SDL_Color border, SDL_Color fill)
{
	if (w <= 0 || h <= 0) return;
	drawRoundRectAA(x, y, w, h, r, border);
	if (borderW <= 0) return;
	int innerW = w - 2 * borderW, innerH = h - 2 * borderW;
	if (innerW <= 0 || innerH <= 0) return;
	drawRoundRectAA(x + borderW, y + borderW, innerW, innerH, std::max(0, r - borderW), fill);
}

void drawCircleAA(int cx, int cy, int r, SDL_Color c)
{
	if (r <= 0) return;
	drawRoundRectAA(cx - r, cy - r, 2 * r, 2 * r, r, c);
}

void drawTextureRoundedAA(SDL_Texture* tex, int x, int y, int w, int h, int r, SDL_Color bg)
{
	if (!tex || !gRen || w <= 0 || h <= 0) return;
	SDL_Rect dst{x, y, w, h};
	SDL_RenderCopy(gRen, tex, nullptr, &dst);
	r = std::max(0, std::min(r, std::min(w, h) / 2));
	if (r == 0) return;
	SDL_Color m = bg;
	m.a = 255;
	SDL_Texture* mask = cornerTexture(r, m, true, true);
	drawCorners(mask, x, y, w, h, r);
}

void drawTextureAspectFillRoundedAA(SDL_Texture* tex, int x, int y, int w, int h, int r, SDL_Color bg)
{
	if (!tex || !gRen || w <= 0 || h <= 0) return;
	int tw = 0, th = 0;
	if (SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th) != 0 || tw <= 0 || th <= 0) return;
	SDL_Rect src{0, 0, tw, th};
	double srcAspect = (double)tw / (double)th;
	double dstAspect = (double)w / (double)h;
	if (srcAspect > dstAspect)
	{
		src.w = std::max(1, (int)std::lround((double)th * dstAspect));
		src.x = (tw - src.w) / 2;
	}
	else if (srcAspect < dstAspect)
	{
		src.h = std::max(1, (int)std::lround((double)tw / dstAspect));
		src.y = (th - src.h) / 2;
	}
	SDL_Rect dst{x, y, w, h};
	SDL_RenderCopy(gRen, tex, &src, &dst);
	r = std::max(0, std::min(r, std::min(w, h) / 2));
	if (r == 0) return;
	SDL_Color m = bg;
	m.a = 255;
	SDL_Texture* mask = cornerTexture(r, m, true, true);
	drawCorners(mask, x, y, w, h, r);
}
