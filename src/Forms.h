#pragma once
#include "PCH.h"

namespace forms
{
	enum class Kind { None, Werewolf, VampireLord };

	struct Info
	{
		Kind kind{ Kind::None };
		RE::FormID raceId{ 0 };   // beast race, taken from the power's effect (no hardcoded IDs)
		RE::FormID powerId{ 0 };  // the form-change power
	};

	Info FromPower(RE::SpellItem* spell);  // None if the spell is not a form-change power
	Info Find(Kind kind);                  // locate the power for a form (cached)
	void Nudge(const Info& f, float delta);
	float HueFor(RE::Actor* a);            // hue of the form the actor is currently in
	void Recolor(RE::Actor* a);            // body tint + texture variant, idempotent
}
