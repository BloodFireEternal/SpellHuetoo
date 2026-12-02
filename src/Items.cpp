#include "Items.h"

// Search for TODO(verify): extra-data and inventory APIs differ slightly between
// CommonLibSSE-NG versions.

namespace items
{
	namespace
	{
		struct Pending { RE::FormID baseId; hue::Key key; };
		std::vector<Pending> g_pending;

		std::map<RE::FormID, RE::FormID> g_weaponToSpell;
		std::map<RE::FormID, RE::FormID> g_spellToWeapon;

		void ScanBound()
		{
			static bool done = false;
			if (done) return;
			done = true;
			for (auto* sp : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::SpellItem>()) {
				if (!sp) continue;
				for (auto* eff : sp->effects) {
					if (!eff || !eff->baseEffect) continue;
					auto& d = eff->baseEffect->data;
					if (d.archetype == RE::EffectArchetypes::ArchetypeID::kBoundWeapon && d.associatedForm) {  // TODO(verify)
						g_spellToWeapon[sp->GetFormID()] = d.associatedForm->GetFormID();
						g_weaponToSpell.try_emplace(d.associatedForm->GetFormID(), sp->GetFormID());
					}
				}
			}
		}

		RE::ExtraUniqueID* UniqueIdOf(RE::InventoryEntryData* e)
		{
			if (!e || !e->extraLists) return nullptr;
			for (auto* xl : *e->extraLists)
				if (xl)
					if (auto* u = xl->GetByType<RE::ExtraUniqueID>()) return u;
			return nullptr;
		}

		bool KeyTaken(hue::Key key)
		{
			for (auto& [caster, table] : hue::g_hue)
				if (table.contains(key)) return true;
			return false;
		}

		std::uint16_t NextFree(RE::FormID base)
		{
			for (std::uint32_t id = 0xA000; id < 0xFFFF; ++id)  // high range: stay clear of IDs other mods use
				if (!KeyTaken(hue::MakeKey(base, static_cast<std::uint16_t>(id)))) return static_cast<std::uint16_t>(id);
			return 0;
		}

		RE::ExtraUniqueID* MakeUniqueExtra(RE::FormID base, std::uint16_t id)
		{
			auto* extra = RE::BSExtraData::Create<RE::ExtraUniqueID>();  // TODO(verify)
			extra->baseID = base;
			extra->uniqueID = id;
			return extra;
		}
	}

	// ---- bound weapons ---------------------------------------------------------------------

	bool IsBoundWeapon(RE::FormID weaponId) { ScanBound(); return g_weaponToSpell.contains(weaponId); }
	bool IsBoundSpell(RE::SpellItem* sp) { ScanBound(); return sp && g_spellToWeapon.contains(sp->GetFormID()); }

	RE::FormID BoundWeaponFor(RE::SpellItem* sp)
	{
		ScanBound();
		auto it = sp ? g_spellToWeapon.find(sp->GetFormID()) : g_spellToWeapon.end();
		return it == g_spellToWeapon.end() ? 0 : it->second;
	}

	RE::FormID BoundSpellFor(RE::FormID weaponId)
	{
		ScanBound();
		auto it = g_weaponToSpell.find(weaponId);
		return it == g_weaponToSpell.end() ? 0 : it->second;
	}

	// One linked value: the spell key and the weapon's base-form key always hold the same hue.
	void NudgeBoundSpell(RE::SpellItem* sp, float delta)
	{
		const auto weapon = BoundWeaponFor(sp);
		if (!weapon) return;
		const float deg = hue::Wrap(hue::Get(hue::kPlayerId, sp->GetFormID()) + delta);
		hue::SetKey(hue::kPlayerId, hue::MakeKey(sp->GetFormID()), deg);
		hue::SetKey(hue::kPlayerId, hue::MakeKey(weapon), deg);
	}

	// ---- inventory entries -----------------------------------------------------------------

	RE::EnchantmentItem* EnchantmentOf(RE::InventoryEntryData* e)
	{
		if (!e) return nullptr;
		if (e->extraLists)
			for (auto* xl : *e->extraLists)
				if (xl)
					if (auto* ex = xl->GetByType<RE::ExtraEnchantment>(); ex && ex->enchantment) return ex->enchantment;  // player-made
		auto* w = e->object ? e->object->As<RE::TESObjectWEAP>() : nullptr;
		return w ? w->formEnchanting : nullptr;                                                                              // found / vanilla
	}

	hue::Key KeyOf(RE::InventoryEntryData* e)
	{
		if (!e || !e->object) return 0;
		const auto base = e->object->GetFormID();
		if (IsBoundWeapon(base)) return hue::MakeKey(base);       // bound weapons: one linked hue per form
		if (auto* u = UniqueIdOf(e); u && u->uniqueID) return hue::MakeKey(u->baseID, u->uniqueID);
		return hue::MakeKey(base);                                 // no unique ID = no per-weapon hue
	}

	float HueOfEntry(RE::FormID owner, RE::InventoryEntryData* e)
	{
		return e ? hue::GetKey(owner, KeyOf(e)) : 0.f;
	}

	hue::Key EnsureUnique(RE::Actor* owner, RE::InventoryEntryData* e)
	{
		if (!e || !e->object) return 0;
		const auto base = e->object->GetFormID();
		if (IsBoundWeapon(base)) return hue::MakeKey(base);
		if (auto* u = UniqueIdOf(e); u && u->uniqueID) return hue::MakeKey(u->baseID, u->uniqueID);

		const auto id = NextFree(base);
		if (!id) return hue::MakeKey(base);  // out of IDs: fall back to the shared base key

		if (e->extraLists && !e->extraLists->empty()) {
			if (auto* xl = *e->extraLists->begin()) {  // this entry already has its own instance data
				xl->Add(MakeUniqueExtra(base, id));
				return hue::MakeKey(base, id);
			}
		}

		// plain stack (several identical items, no extra data): split one off so only it changes
		if (!owner) return hue::MakeKey(base);
		// the ExtraDataList constructor is not exported by the library (unresolved symbol), so allocate
		// zeroed memory from the game's heap; an all-zero list is a valid empty list
		auto* nl = static_cast<RE::ExtraDataList*>(RE::malloc(sizeof(RE::ExtraDataList)));
		if (!nl) return hue::MakeKey(base);
		std::memset(static_cast<void*>(nl), 0, sizeof(RE::ExtraDataList));
		nl->Add(MakeUniqueExtra(base, id));
		auto* obj = e->object;  // RemoveItem can invalidate the entry, so keep the form pointer first
		owner->RemoveItem(obj, 1, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);  // TODO(verify)
		owner->AddObjectToContainer(obj, nl, 1, nullptr);                              // TODO(verify)
		return hue::MakeKey(base, id);
	}

	void Nudge(RE::Actor* owner, RE::InventoryEntryData* e, float delta)
	{
		if (!owner || !e || !e->object) return;
		const auto base = e->object->GetFormID();

		if (IsBoundWeapon(base)) {  // linked with its summoning spell
			if (auto* sp = RE::TESForm::LookupByID<RE::SpellItem>(BoundSpellFor(base))) NudgeBoundSpell(sp, delta);
			return;
		}
		if (!e->object->As<RE::TESObjectWEAP>()) return;  // weapons only

		// a unique ID is only created the first time a weapon actually gets a shift;
		// weapons the player never touches never get one and nothing is stored for them
		const auto key = EnsureUnique(owner, e);
		hue::NudgeKey(owner->GetFormID(), key, delta);
	}

	// ---- enchanting ------------------------------------------------------------------------

	RE::InventoryEntryData* EnchantTarget()
	{
		// TODO(verify): return the inventory entry selected as the item to enchant in the Enchanting
		// menu (RE::CraftingSubMenus::EnchantConstructMenu). Returns null until filled in, which
		// disables +/- in the Enchanting menu without breaking anything else.
		return nullptr;
	}

	void NudgeEnchantTarget(float delta)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* e = EnchantTarget();
		if (!player || !e || !e->object || !e->object->As<RE::TESObjectWEAP>()) return;

		Nudge(player, e, delta);
		const auto key = KeyOf(e);
		if (hue::UniqueOf(key) == 0) return;  // bound or fallback: nothing to reconcile

		const Pending p{ e->object->GetFormID(), key };
		const bool known = std::any_of(g_pending.begin(), g_pending.end(), [&](const Pending& q) { return q.key == p.key; });
		if (!known) g_pending.push_back(p);
	}

	// Enchanting consumes the original entry and produces the enchanted one, and may not copy our
	// unique ID across. After the menu closes, find the finished weapon and give it the same key.
	void ReconcileEnchanted()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* changes = player ? player->GetInventoryChanges() : nullptr;
		if (!changes || !changes->entryList) { g_pending.clear(); return; }

		for (auto& p : g_pending) {
			if (hue::GetKey(hue::kPlayerId, p.key) == 0.f) continue;  // shift was cancelled

			bool survived = false;
			RE::ExtraDataList* orphan = nullptr;
			for (auto* e : *changes->entryList) {
				if (!e || !e->object || e->object->GetFormID() != p.baseId || !e->extraLists) continue;
				for (auto* xl : *e->extraLists) {
					if (!xl) continue;
					if (auto* u = xl->GetByType<RE::ExtraUniqueID>()) {
						if (hue::MakeKey(u->baseID, u->uniqueID) == p.key) survived = true;
					} else if (!orphan && xl->HasType(RE::ExtraDataType::kEnchantment)) {  // TODO(verify)
						orphan = xl;  // enchanted copy with no unique ID: the crafted weapon
					}
				}
			}
			if (!survived && orphan) orphan->Add(MakeUniqueExtra(p.baseId, hue::UniqueOf(p.key)));
		}
		g_pending.clear();
	}
}
