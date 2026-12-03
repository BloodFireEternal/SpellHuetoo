#include "Chain.h"

namespace chain
{
	namespace
	{
		std::string Id(const RE::TESForm* f)
		{
			if (!f) return "none";
			const char* ed = f->GetFormEditorID();
			return std::format("{:08X} {}", f->GetFormID(), ed ? ed : "");
		}

		void Hazard(const RE::BGSHazard* h, const char* indent)
		{
			if (!h) return;
			logger::info("SpellHue chain: {}ground fire (hazard) {} model '{}'", indent, Id(h), h->GetModel() ? h->GetModel() : "");
		}

		void Impacts(const RE::BGSImpactDataSet* set, const char* indent)
		{
			if (!set) return;
			std::set<const RE::BGSImpactData*> seen;
			for (auto& kv : set->impactMap) {
				auto* ip = kv.second;
				if (!ip || !seen.insert(ip).second) continue;
				logger::info("SpellHue chain: {}impact {} model '{}'", indent, Id(ip), ip->GetModel() ? ip->GetModel() : "");
				Hazard(ip->hazard, "      ");
			}
		}

		void Art(const char* what, const RE::BGSArtObject* a)
		{
			if (a) logger::info("SpellHue chain:   {} {} model '{}'", what, Id(a), a->GetModel() ? a->GetModel() : "");
		}

		void Shader(const char* what, const RE::TESEffectShader* s)
		{
			if (s) logger::info("SpellHue chain:   {} {}", what, Id(s));
		}
	}

	void Describe(RE::MagicItem* spell, const char* why)
	{
		if (!spell) return;
		static std::set<RE::FormID> done;
		static std::mutex m;
		{
			std::scoped_lock lk(m);
			if (!done.insert(spell->GetFormID()).second) return;
		}
		logger::info("SpellHue chain: === {} ({}) ===", Id(spell), why);
		for (auto* eff : spell->effects) {
			auto* mg = eff ? eff->baseEffect : nullptr;
			if (!mg) continue;
			logger::info("SpellHue chain: effect {} '{}'", Id(mg), mg->GetFullName() ? mg->GetFullName() : "");
			const auto& d = mg->data;
			Art("casting art", d.castingArt);
			Art("hit art", d.hitEffectArt);
			Art("enchant art", d.enchantEffectArt);
			Shader("hit shader", d.effectShader);
			Shader("enchant shader", d.enchantShader);
			if (d.light) logger::info("SpellHue chain:   light {}", Id(d.light));
			if (mg->hitVisuals) logger::info("SpellHue chain:   hit visuals {}", Id(mg->hitVisuals));
			if (d.projectileBase) {
				auto* p = d.projectileBase;
				logger::info("SpellHue chain:   projectile {} model '{}'", Id(p), p->GetModel() ? p->GetModel() : "");
				if (p->data.explosionType) {
					auto* ex = p->data.explosionType;
					logger::info("SpellHue chain:     explosion {} model '{}'", Id(ex), ex->GetModel() ? ex->GetModel() : "");
					Impacts(ex->data.impactDataSet, "      ");
				}
			}
			if (d.explosion) {
				logger::info("SpellHue chain:   explosion {} model '{}'", Id(d.explosion), d.explosion->GetModel() ? d.explosion->GetModel() : "");
				Impacts(d.explosion->data.impactDataSet, "    ");
			}
			Impacts(d.impactDataSet, "  ");
		}
	}
}
