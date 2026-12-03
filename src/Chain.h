#pragma once
#include "PCH.h"

// Follows a spell down through everything it shows: effects -> projectile -> explosion -> impacts ->
// ground fire (hazard), plus casting art, hit art and effect shaders, and logs every model on the way.
namespace chain
{
	// Logs the chain once per spell (repeat calls for the same spell do nothing).
	void Describe(RE::MagicItem* spell, const char* why);
}
