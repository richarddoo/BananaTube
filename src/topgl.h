// BananaTube Phase 5 - top panel artwork renderer (OpenGL ES 2.0 textured quad).
#pragma once
#include <cstdint>

bool topGlInit();
void topGlShutdown();
// Draw an RGBA image letterboxed on the top panel's drawable (current GL context must be the top window),
// then the instruction overlay on top if one is set.
void topGlShowRGBA(const uint8_t* rgba, int w, int h);
// Clear the top panel to the dark background (no artwork).
void topGlClear();
// Upload/replace the RGBA instruction overlay (same drawable size as the top panel), or clear it with null.
void topGlSetOverlay(const uint8_t* rgba, int w, int h);
// Draw the instruction overlay over whatever is currently in the top panel's backbuffer (current GL context).
void topGlDrawOverlay();
