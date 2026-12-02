#pragma once
#include "PCH.h"

// Central hue table + color math shared by every part of the plugin.
namespace hue
{
	inline constexpr RE::FormID kPlayerId = 0x14;
	inline constexpr float kStep = 3.0f;    // degrees per key event (lower = slower)
	inline constexpr int kTexStepDeg = 15;  // must match tools/make_hue_variants.py --step

	// Hue "source" key: low 32 bits = base FormID, bits 32..47 = per-instance unique ID.
	// unique == 0 means "the form itself" (spells, powers, races, bound weapons).
	// Individual weapons that have a hue shift get a unique ID.
	using Key = std::uint64_t;
	inline constexpr Key MakeKey(RE::FormID id, std::uint16_t unique = 0) { return (static_cast<Key>(unique) << 32) | id; }
	inline constexpr RE::FormID BaseOf(Key k) { return static_cast<RE::FormID>(k & 0xFFFFFFFFull); }
	inline constexpr std::uint16_t UniqueOf(Key k) { return static_cast<std::uint16_t>((k >> 32) & 0xFFFF); }

	// caster FormID -> (source key -> hue offset in degrees). Only entries with a shift are stored.
	inline std::map<RE::FormID, std::map<Key, float>> g_hue;

	inline float Wrap(float d)
	{
		d = std::fmod(d, 360.f);
		return d < 0.f ? d + 360.f : d;
	}

	inline float GetKey(RE::FormID caster, Key key)
	{
		auto c = g_hue.find(caster);
		if (c == g_hue.end()) return 0.f;
		auto s = c->second.find(key);
		return s == c->second.end() ? 0.f : s->second;
	}

	inline void SetKey(RE::FormID caster, Key key, float deg)
	{
		deg = Wrap(deg);
		if (deg == 0.f) {
			if (auto c = g_hue.find(caster); c != g_hue.end()) c->second.erase(key);  // no shift = no entry
		} else {
			g_hue[caster][key] = deg;
		}
	}

	inline void NudgeKey(RE::FormID caster, Key key, float delta) { SetKey(caster, key, GetKey(caster, key) + delta); }

	inline float Get(RE::FormID caster, RE::FormID source) { return GetKey(caster, MakeKey(source)); }
	inline void Nudge(RE::FormID caster, RE::FormID source, float delta) { NudgeKey(caster, MakeKey(source), delta); }

	// 4x5 luminance-preserving hue rotation, row-major (what flash ColorMatrixFilter expects)
	inline void Matrix(float deg, float out[20])
	{
		const float a = deg * 3.14159265f / 180.f, c = std::cos(a), s = std::sin(a);
		const float m[20] = {
			.213f + c * .787f - s * .213f, .715f - c * .715f - s * .715f, .072f - c * .072f + s * .928f, 0, 0,
			.213f - c * .213f + s * .143f, .715f + c * .285f + s * .140f, .072f - c * .072f - s * .283f, 0, 0,
			.213f - c * .213f - s * .787f, .715f - c * .715f + s * .715f, .072f + c * .928f + s * .072f, 0, 0,
			0, 0, 0, 1, 0
		};
		std::copy(m, m + 20, out);
	}

	inline void RotateRGB(float& r, float& g, float& b, float deg)
	{
		float m[20];
		Matrix(deg, m);
		const float nr = m[0] * r + m[1] * g + m[2] * b;
		const float ng = m[5] * r + m[6] * g + m[7] * b;
		const float nb = m[10] * r + m[11] * g + m[12] * b;
		r = std::clamp(nr, 0.f, 1.f);
		g = std::clamp(ng, 0.f, 1.f);
		b = std::clamp(nb, 0.f, 1.f);
	}

	// Idempotent recolor: remembers the first-seen color of an instance and always rotates
	// from that base, so repeated sweeps never compound and live hue changes just work.
	struct BaseColor { float r, g, b; };
	inline std::unordered_map<const void*, BaseColor> g_base;

	inline void SetHued(const void* key, float& r, float& g, float& b, float deg)
	{
		auto [it, fresh] = g_base.try_emplace(key, BaseColor{ r, g, b });
		float rr = it->second.r, gg = it->second.g, bb = it->second.b;
		RotateRGB(rr, gg, bb, deg);
		r = rr; g = gg; b = bb;
	}
}
