#include "Forms.h"
#include "Hue.h"
#include "Util.h"

// Vampire Lord / Werewolf: identified from game data (the change power's effect archetype, whose
// associatedForm is the beast race), not hardcoded FormIDs.

namespace forms
{
	namespace
	{
		std::string Variant(const std::string& path, int step)
		{
			if (step == 0) return path;
			const auto dot = path.rfind('.');
			if (dot == std::string::npos) return path;
			char buf[16];
			std::snprintf(buf, sizeof(buf), "_h%03d", step);
			return path.substr(0, dot) + buf + path.substr(dot);
		}

		// "x_h015.dds" -> "x.dds" (so we never need to remember geometry pointers, which can be reused)
		std::string StripVariant(const std::string& path)
		{
			const auto dot = path.rfind('.');
			if (dot == std::string::npos || dot < 5) return path;
			if (path[dot - 5] == '_' && path[dot - 4] == 'h' && std::isdigit(static_cast<unsigned char>(path[dot - 3])) &&
				std::isdigit(static_cast<unsigned char>(path[dot - 2])) && std::isdigit(static_cast<unsigned char>(path[dot - 1])))
				return path.substr(0, dot - 5) + path.substr(dot);
			return path;
		}

		// A variant is only used if its loose file exists. Without generated textures nothing is swapped,
		// so the game never shows missing textures.
		bool VariantExists(const std::string& path)
		{
			static std::map<std::string, bool> cache;
			if (auto it = cache.find(path); it != cache.end()) return it->second;
			std::string lower = path;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			std::filesystem::path rel = lower.rfind("textures", 0) == 0 ? lower : "textures\\" + lower;
			std::error_code ec;
			const bool ok = std::filesystem::exists(std::filesystem::path("Data") / rel, ec);
			return cache[path] = ok;
		}

		// Swap the diffuse texture for a pre-made hue variant (see tools/make_hue_variants.py).
		void SwapDiffuse(RE::BSGeometry* g, RE::BSLightingShaderProperty* lsp, int step)
		{
			auto* mat = static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material);
			if (!mat || !mat->textureSet) return;

			const char* cur = mat->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse);
			if (!cur || !*cur) return;
			const std::string orig = StripVariant(cur);
			const std::string want = Variant(orig, step);
			if (want == cur) return;                          // already correct (also the "never touched" case)
			if (step != 0 && !VariantExists(want)) return;    // no generated texture for this step

			// TODO(verify): clone the material and texture set so other actors sharing them are
			// untouched, then rebuild the geometry.
			auto* clone = static_cast<RE::BSLightingShaderMaterialBase*>(mat->Create());
			clone->CopyMembers(mat);
			auto* ts = RE::BSShaderTextureSet::Create();
			for (int i = 0; i < static_cast<int>(RE::BSTextureSet::Texture::kTotal); ++i) {
				auto t = static_cast<RE::BSTextureSet::Texture>(i);
				if (const char* p = mat->textureSet->GetTexturePath(t)) ts->SetTexturePath(t, p);
			}
			ts->SetTexturePath(RE::BSTextureSet::Texture::kDiffuse, want.c_str());
			clone->textureSet = RE::NiPointer<RE::BSTextureSet>(ts);

			lsp->SetMaterial(clone, true);
			lsp->SetupGeometry(g);
			lsp->FinishSetupGeometry(g);
		}
	}

	Info FromPower(RE::SpellItem* sp)
	{
		if (!sp) return {};
		for (auto* eff : sp->effects) {
			if (!eff || !eff->baseEffect) continue;
			auto& d = eff->baseEffect->data;
			Kind k = Kind::None;
			if (d.archetype == RE::EffectArchetypes::ArchetypeID::kWerewolf)         k = Kind::Werewolf;     // TODO(verify)
			else if (d.archetype == RE::EffectArchetypes::ArchetypeID::kVampireLord) k = Kind::VampireLord;  // TODO(verify)
			if (k != Kind::None && d.associatedForm)
				return { k, d.associatedForm->GetFormID(), sp->GetFormID() };
		}
		return {};
	}

	Info Find(Kind want)
	{
		static std::map<Kind, Info> cache;
		if (auto it = cache.find(want); it != cache.end()) return it->second;
		for (auto* sp : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::SpellItem>()) {
			auto fi = FromPower(sp);
			if (fi.kind == want) return cache[want] = fi;
		}
		return {};
	}

	void Nudge(const Info& f, float delta)
	{
		if (f.kind == Kind::None) return;
		hue::Nudge(hue::kPlayerId, f.raceId, delta);
		hue::SetKey(hue::kPlayerId, hue::MakeKey(f.powerId), hue::Get(hue::kPlayerId, f.raceId));  // power shares the value
	}

	float HueFor(RE::Actor* a)
	{
		auto* race = a ? a->GetRace() : nullptr;
		return race ? hue::Get(a->GetFormID(), race->GetFormID()) : 0.f;
	}

	void Recolor(RE::Actor* a)
	{
		auto* root = a ? a->Get3D() : nullptr;
		if (!root) return;
		const float deg = HueFor(a);
		static bool touched = false;  // never run the mesh pass until a form actually has a hue
		if (deg != 0.f) touched = true;
		if (!touched) return;
		const int step = (static_cast<int>(std::round(deg / hue::kTexStepDeg)) * hue::kTexStepDeg) % 360;

		util::ForEachGeometry(root, [&](RE::BSGeometry* g) {
			auto* lsp = netimmerse_cast<RE::BSLightingShaderProperty*>(
				util::ShaderPropOf(g));
			if (!lsp || !lsp->material) return;

			// layer 1: continuous tint where the material supports it
			if (lsp->material->GetFeature() == RE::BSShaderMaterial::Feature::kFaceGenRGBTint) {
				auto* m = static_cast<RE::BSLightingShaderMaterialFacegenTint*>(lsp->material);
				hue::SetHued(m, m->tintColor.red, m->tintColor.green, m->tintColor.blue, deg);
			}

			// layer 2: exact hue via pre-made texture variants (only touched when the step changes)
			SwapDiffuse(g, lsp, step);
		});
	}
}
