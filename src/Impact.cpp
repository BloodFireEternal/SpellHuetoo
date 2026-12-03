#include "Config.h"
#include "ImpactNif.h"
#include "Palette.h"
#include "PCH.h"

// Private per-hue copy of the spell-impact splash (the particle file the Flames/Fireball impact attaches).
// The copy points at its own recolored gradient pictures; only spell impacts use this particle file, so
// swapping which file the impact uses, while a hued cast is recent, leaves world fires untouched.
namespace impact
{
	namespace
	{
		constexpr std::uint32_t kAddonId = 0x0002B95B;  // ADDN MPSFireBoltImpact01
		constexpr const char* kOriginal = "MPS\\MPSFireBoltImpact01.nif";
		constexpr const char* kGrad = "textures\\effects\\gradients\\GradFireExplosion.dds";
		int g_current = -1;  // hue step currently set (-1 = original)

		std::string Tag(int step)
		{
			char b[8];
			std::snprintf(b, sizeof b, "%03d", step * 5);
			return b;
		}

		bool Ensure(int step)
		{
			static std::set<int> done, bad;
			if (done.contains(step)) return true;
			if (bad.contains(step)) return false;
			const std::string tag = Tag(step);
			const std::string gradName = "SH_h" + tag + "_FireExplo";  // exactly as long as "GradFireExplosion"
			const std::string gradRel = "Textures\\Effects\\Gradients\\" + gradName + ".dds";
			if (!palette::WriteRotatedAs(kGrad, step * 5.f, gradRel.c_str())) { bad.insert(step); return false; }

			std::vector<unsigned char> nif(std::begin(kImpactNif), std::end(kImpactNif));
			const std::string from = "GradFireExplosion";
			int n = 0;
			for (size_t i = 0; i + from.size() <= nif.size(); ++i)
				if (std::memcmp(&nif[i], from.data(), from.size()) == 0) {
					std::memcpy(&nif[i], gradName.data(), gradName.size());
					++n;
					i += from.size();
				}
			const std::string rel = "Meshes\\MPS\\SpellHueGen\\MPSFireBoltImpact01_h" + tag + ".nif";
			std::error_code ec;
			std::filesystem::path f = std::filesystem::path("Data") / rel;
			std::filesystem::create_directories(f.parent_path(), ec);
			std::ofstream out(f, std::ios::binary | std::ios::trunc);
			if (!out) { bad.insert(step); logger::info("SpellHuetoo: could not write '{}'", f.string()); return false; }
			out.write(reinterpret_cast<const char*>(nif.data()), static_cast<std::streamsize>(nif.size()));
			out.close();
			done.insert(step);
			logger::info("SpellHuetoo: wrote impact copy '{}' ({} gradient refs)", rel, n);
			return true;
		}
	}

	// Call every tick with the hue of the player's current/recent cast (0 = none).
	void Tick(float deg)
	{
		static const bool on = cfg::Flag("ImpactCopy", true);
		if (!on) return;
		int step = (static_cast<int>(std::lround(deg / 5.f)) % 72 + 72) % 72;
		if (deg == 0.f) step = 0;
		const int want = step == 0 ? -1 : step;
		if (want == g_current) return;
		auto* addon = RE::TESForm::LookupByID<RE::BGSAddonNode>(kAddonId);
		if (!addon) return;
		if (want >= 0) {
			if (!Ensure(want)) return;
			const std::string path = "MPS\\SpellHueGen\\MPSFireBoltImpact01_h" + Tag(want) + ".nif";
			addon->SetModel(path.c_str());
			logger::info("SpellHuetoo: impact splash now uses '{}'", path);
		} else {
			addon->SetModel(kOriginal);
			logger::info("SpellHuetoo: impact splash back to the original");
		}
		g_current = want;
	}
}
