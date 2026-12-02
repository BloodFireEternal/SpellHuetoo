#pragma once
#include "PCH.h"
#include "Hue.h"

// Items, enchanting, and bound weapons.
//  * A weapon that has a hue shift gets its own per-instance key (base FormID + ExtraUniqueID).
//    Weapons without a shift get nothing: no unique ID is added and nothing is stored.
//  * Enchanting: +/- in the Enchanting menu edits the hue of the item being enchanted; after the
//    craft the plugin makes sure the finished weapon carries that unique key.
//  * Bound weapons are both a spell and an item: one linked hue, mirrored between the summoning
//    spell's key and the bound weapon's base-form key.
namespace items
{
	bool IsBoundWeapon(RE::FormID weaponId);
	bool IsBoundSpell(RE::SpellItem* spell);
	RE::FormID BoundWeaponFor(RE::SpellItem* spell);
	RE::FormID BoundSpellFor(RE::FormID weaponId);
	void NudgeBoundSpell(RE::SpellItem* spell, float delta);

	RE::EnchantmentItem* EnchantmentOf(RE::InventoryEntryData* entry);
	hue::Key KeyOf(RE::InventoryEntryData* entry);
	float HueOfEntry(RE::FormID owner, RE::InventoryEntryData* entry);
	hue::Key EnsureUnique(RE::Actor* owner, RE::InventoryEntryData* entry);
	void Nudge(RE::Actor* owner, RE::InventoryEntryData* entry, float delta);

	RE::InventoryEntryData* EnchantTarget();  // item selected in the Enchanting menu
	void NudgeEnchantTarget(float delta);
	void ReconcileEnchanted();                 // call when the Crafting menu closes
}
