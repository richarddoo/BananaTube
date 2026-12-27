// BananaTube - smooth vector-style icons rendered with 4x4 supersampling and cached as SDL textures.
// Icons use a 24x24 Material/YouTube-like grid; the banana play-badge logo uses its own two-yellow layout.
#pragma once
#include <SDL.h>

enum BtIcon {
	IC_HOME, IC_HOME_FILLED, IC_SUBS, IC_SUBS_FILLED, IC_YOU, IC_YOU_FILLED,
	IC_SEARCH, IC_HISTORY, IC_LIBRARY, IC_SETTINGS, IC_CHEVRON, IC_VOLUME, IC_CHECK,
	IC_PLAY, IC_PAUSE, IC_STOP, IC_CLOSE, IC_DOWNLOAD, IC_DELETE, IC_COUNT
};

void iconsInit(SDL_Renderer* ren, float uiScale);
void iconsShutdown();
// Draw an anti-aliased icon at logical (x,y,size) in the given colour.
void drawIcon(BtIcon ic, int x, int y, int size, SDL_Color c);
// Draw the yellow banana play-badge logo mark at logical (x,y,w,h).
void drawLogoBadge(int x, int y, int w, int h);

// Anti-aliased UI primitives (supersampled corners, filled strips). Coordinates are logical UI px.
void drawRoundRectAA(int x, int y, int w, int h, int r, SDL_Color fill);
void drawRoundBorderAA(int x, int y, int w, int h, int r, int borderW, SDL_Color border, SDL_Color fill);
void drawCircleAA(int cx, int cy, int r, SDL_Color c);
// Draw a texture clipped to an anti-aliased rounded rectangle over a uniform background colour.
void drawTextureRoundedAA(SDL_Texture* tex, int x, int y, int w, int h, int r, SDL_Color bg);
