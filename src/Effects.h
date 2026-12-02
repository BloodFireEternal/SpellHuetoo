#pragma once
#include "PCH.h"

namespace effects
{
	void Install();
	void SetPreviewHueProvider(float (*fn)());  // hue of the spell highlighted in a menu (0 = none)
	void Watch(RE::Actor* a);  // sweep this actor's lingering effects for the next ~30 s
}
