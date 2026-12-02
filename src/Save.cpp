#include "Hue.h"

// SKSE co-save: stores only the player's own hues (spells, powers, forms, bound weapons and
// individual weapons by unique key). Hues of other casters are expected to come from your
// multiplayer sync layer via hue::SetKey(casterId, key, deg).

namespace save
{
	namespace
	{
		constexpr std::uint32_t kUniqueId = 'SPHU';
		constexpr std::uint32_t kRecordHue = 'HUE0';
		constexpr std::uint32_t kVersion = 2;  // 2 = 64-bit keys (base FormID + unique ID); 1 = 32-bit FormIDs

		void OnSave(SKSE::SerializationInterface* s)
		{
			auto it = hue::g_hue.find(hue::kPlayerId);
			const std::uint32_t count = it == hue::g_hue.end() ? 0 : static_cast<std::uint32_t>(it->second.size());
			if (!s->OpenRecord(kRecordHue, kVersion)) return;
			s->WriteRecordData(count);
			if (count == 0) return;
			for (auto& [key, deg] : it->second) {
				s->WriteRecordData(hue::BaseOf(key));
				s->WriteRecordData(hue::UniqueOf(key));
				s->WriteRecordData(deg);
			}
		}

		void OnLoad(SKSE::SerializationInterface* s)
		{
			std::uint32_t type, version, length;
			while (s->GetNextRecordInfo(type, version, length)) {
				if (type != kRecordHue) continue;
				std::uint32_t count = 0;
				s->ReadRecordData(count);
				for (std::uint32_t i = 0; i < count; ++i) {
					RE::FormID oldId = 0, newId = 0;
					std::uint16_t unique = 0;
					float deg = 0.f;
					s->ReadRecordData(oldId);
					if (version >= 2) s->ReadRecordData(unique);
					s->ReadRecordData(deg);
					if (s->ResolveFormID(oldId, newId))  // survives load order changes
						hue::SetKey(hue::kPlayerId, hue::MakeKey(newId, unique), deg);
				}
			}
		}

		void OnRevert(SKSE::SerializationInterface*) { hue::g_hue.erase(hue::kPlayerId); }  // erase, don't create an empty entry
	}

	void Install()
	{
		auto* s = SKSE::GetSerializationInterface();
		s->SetUniqueID(kUniqueId);
		s->SetSaveCallback(OnSave);
		s->SetLoadCallback(OnLoad);
		s->SetRevertCallback(OnRevert);
	}
}
