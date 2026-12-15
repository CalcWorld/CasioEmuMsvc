#pragma once
#include <SDL_rect.h>
#include "ModelInfo.h"

namespace casioemu {
	inline SDL_Rect SdlRect(const ::Rect& r) { return {r.x, r.y, r.w, r.h}; }
}
