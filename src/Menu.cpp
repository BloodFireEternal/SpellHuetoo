#include "Menu.h"
#include <cmath>
#include <set>
#include <string>
#include "Config.h"
#include "Effects.h"
#include "Chain.h"
#include "Forms.h"
#include "Hue.h"
#include "Items.h"

// - / + keys while something is highlighted:
//   Magic / Favorites menu : a spell, a power, a bound-weapon spell (linked to its weapon)
//   Inventory menu         : an individual weapon (unique per instance) or a bound weapon
//   Enchanting menu        : the item being enchanted (the finished weapon keeps the hue)
//   Skills menu            : a Werewolf / Vampire Lord constellation
// No on-screen buttons: the icon / constellation itself shifts color as you press the keys.
// Search for TODO(verify): Scaleform paths and some menu members differ between versions.

namespace menus
{
	namespace
	{
		constexpr auto kSelectedFormPath = "_root.Menu_mc.inventoryLists.itemList.selectedEntry.formId";  // TODO(verify)
		constexpr auto kIconPath = "_root.Menu_mc.ItemCardFadeHolder_mc.ItemCard_mc";     // TODO(verify)
		constexpr auto kEnchantIconPath = "_root.Menu.ItemInfo.ItemIcon";                                    // TODO(verify)
		constexpr auto kConstellationPath = "_root.StatsMenuBaseInstance.SkillsInstance.PerkTree_mc";        // TODO(verify)

		// 0x0D '=', 0x4E numpad +, 0x0C '-', 0x4A numpad -
		float DeltaFor(std::uint32_t key)
		{
			switch (key) {
			case 0x0D: case 0x4E: return +hue::kStep;
			case 0x0C: case 0x4A: return -hue::kStep;
			default: return 0.f;
			}
		}

		bool IsOpen(std::string_view name)
		{
			auto* ui = RE::UI::GetSingleton();
			return ui && ui->IsMenuOpen(name);
		}

		bool InSpellMenu() { return IsOpen(RE::MagicMenu::MENU_NAME) || IsOpen(RE::FavoritesMenu::MENU_NAME); }
		bool InInventory() { return IsOpen(RE::InventoryMenu::MENU_NAME); }
		bool InEnchanting() { return IsOpen(RE::CraftingMenu::MENU_NAME) && items::EnchantTarget() != nullptr; }
		bool InStats() { return IsOpen(RE::StatsMenu::MENU_NAME); }

		RE::GFxMovieView* MovieOf(std::string_view name)
		{
			auto* ui = RE::UI::GetSingleton();
			auto menu = ui ? ui->GetMenu(name) : nullptr;
			return menu ? menu->uiMovie.get() : nullptr;
		}

		struct Dumper : RE::GFxValue::ObjectVisitor
		{
			std::string path;
			int depth = 0;
			void Visit(const char* name, const RE::GFxValue& v) override
			{
				logger::info("SpellHue dump: {}.{} (type {})", path, name, static_cast<int>(v.GetType()));
				if (depth < 3 && v.IsObject() && !v.IsArray()) {
					Dumper d;
					d.path = path + "." + name;
					d.depth = depth + 1;
					const_cast<RE::GFxValue&>(v).VisitMembers(&d);
				}
			}
		};

		void DumpMovie(RE::GFxMovieView* view, const char* root)
		{
			static std::set<std::string> done;
			if (!view || !done.insert(root).second) return;
			RE::GFxValue r;
			if (!view->GetVariable(&r, root) || !r.IsObject()) { logger::info("SpellHue dump: {} not found", root); return; }
			Dumper d;
			d.path = root;
			r.VisitMembers(&d);
		}

		bool ReadNum(RE::GFxMovieView* view, const std::string& path, double& out)
		{
			RE::GFxValue v;
			if (!view->GetVariable(&v, path.c_str()) || !v.IsNumber()) return false;
			out = v.GetNumber();
			return true;
		}

		RE::SpellItem* SelectedSpell()
		{
			static const char* lists[] = {
				"_root.Menu_mc.inventoryLists.itemList",
				"_root.Menu_mc.itemList",
				"_root.Menu_mc.ItemList",
				"_root.Menu_mc.inventoryLists.ItemList",
				"_root.Menu.inventoryLists.itemList",
				"_root.Menu.itemList",
			};
			for (auto name : { RE::MagicMenu::MENU_NAME, RE::FavoritesMenu::MENU_NAME }) {
				if (!IsOpen(name)) continue;
				auto* view = MovieOf(name);
				if (!view) continue;
				{  // vanilla (non-SkyUI) menu: entries live in EntriesA, selection is iSelectedIndex
					static bool once = false;
					RE::GFxValue list, entries, entry;
					double idx = -1;
					const bool gl = view->GetVariable(&list, "_root.Menu_mc.InventoryLists_mc._ItemsList") && list.IsObject();
					const bool gi = gl && list.GetMember("iSelectedIndex", &entries) && entries.IsNumber() && ((idx = entries.GetNumber()) >= 0 || true);
					const bool ge = gl && list.GetMember("EntriesA", &entries) && entries.IsArray();
					const bool gx = ge && idx >= 0 && entries.GetElement(static_cast<std::uint32_t>(idx), &entry) && entry.IsObject();
					if (!once) {
						once = true;
						logger::info("SpellHue: list={} idx={} ({}) entries={} entry={} size={}", gl, gi, idx, ge, gx, ge ? entries.GetArraySize() : 0u);
					}
					if (gx) {
						static bool dumped = false;
						if (!dumped) { dumped = true; Dumper d; d.path = "entry"; entry.VisitMembers(&d); }
						for (auto* key : { "formId", "formID", "FormID", "id", "spellId" }) {
							RE::GFxValue fid;
							if (entry.GetMember(key, &fid) && fid.IsNumber()) {
								if (auto* form = RE::TESForm::LookupByID(static_cast<RE::FormID>(fid.GetNumber())))
									if (auto* sp = form->As<RE::SpellItem>()) return sp;
								static bool noform = false;
								if (!noform) { noform = true; logger::info("SpellHue: member {} = {:08X} is not a spell", key, static_cast<std::uint32_t>(fid.GetNumber())); }
							}
						}
					}
				}
				{  // vanilla entries carry no form id: match by displayed name (and cost)
					RE::GFxValue list, entries, entry, t, c;
					double idx = -1;
					if (view->GetVariable(&list, "_root.Menu_mc.InventoryLists_mc._ItemsList") && list.IsObject() &&
						list.GetMember("iSelectedIndex", &t) && t.IsNumber() && (idx = t.GetNumber()) >= 0 &&
						list.GetMember("EntriesA", &entries) && entries.IsArray() &&
						entries.GetElement(static_cast<std::uint32_t>(idx), &entry) && entry.IsObject() &&
						entry.GetMember("text", &t) && t.IsString()) {
						std::string want = t.GetString();
						auto lower = [](std::string x) { for (auto& ch : x) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); return x; };
						want = lower(want);
						double cost = -1;
						if (entry.GetMember("spellCost", &c) && c.IsNumber()) cost = c.GetNumber();
						auto* pl = RE::PlayerCharacter::GetSingleton();
						RE::SpellItem* first = nullptr;
						int n = 0;
						for (auto* sp : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::SpellItem>()) {
							if (!sp) continue;
							const char* nm = sp->GetName();
							if (!nm || !*nm || lower(nm) != want) continue;
							bool known = true;
							known = [](auto* a, auto* x) { if constexpr (requires { a->HasSpell(x); }) return a && a->HasSpell(x); else return true; }(pl, sp);
							if (!known) continue;
							++n;
							if (!first) first = sp;
						}
						static std::string lastLogged;
						if (lastLogged != want) { lastLogged = want; logger::info("SpellHue: '{}' cost {} -> {} candidate(s)", want, cost, n); }
						if (first) return first;
					}
				}
				for (auto* l : lists) {
					const std::string base = l;
					double id = 0, idx = 0;
					bool ok = ReadNum(view, base + ".selectedEntry.formId", id);
					if (!ok && ReadNum(view, base + ".selectedIndex", idx) && idx >= 0)
						ok = ReadNum(view, base + ".entryList." + std::to_string(static_cast<int>(idx)) + ".formId", id);
					if (!ok && ReadNum(view, base + ".selectedIndex", idx) && idx >= 0)
						ok = ReadNum(view, base + "._entryList." + std::to_string(static_cast<int>(idx)) + ".formId", id);
					if (ok && id > 0) {
						auto* form = RE::TESForm::LookupByID(static_cast<RE::FormID>(id));
						if (form) return form->As<RE::SpellItem>();
					}
				}
				DumpMovie(view, "_root");
			}
			return nullptr;
		}

		// Shouts share the Magic menu list but are not spells: match the highlighted entry's name against shouts
		RE::TESShout* SelectedShout()
		{
			for (auto name : { RE::MagicMenu::MENU_NAME, RE::FavoritesMenu::MENU_NAME }) {
				if (!IsOpen(name)) continue;
				auto* view = MovieOf(name);
				if (!view) continue;
				RE::GFxValue list, entries, entry, t;
				double idx = -1;
				if (view->GetVariable(&list, "_root.Menu_mc.InventoryLists_mc._ItemsList") && list.IsObject() &&
					list.GetMember("iSelectedIndex", &t) && t.IsNumber() && (idx = t.GetNumber()) >= 0 &&
					list.GetMember("EntriesA", &entries) && entries.IsArray() &&
					entries.GetElement(static_cast<std::uint32_t>(idx), &entry) && entry.IsObject() &&
					entry.GetMember("text", &t) && t.IsString()) {
					auto lower = [](std::string x) { for (auto& ch : x) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); return x; };
					const std::string want = lower(t.GetString());
					auto* pl = RE::PlayerCharacter::GetSingleton();
					for (auto* sh : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::TESShout>()) {
						if (!sh || !sh->GetName() || !*sh->GetName() || lower(sh->GetName()) != want) continue;
						if (pl && pl->HasShout(sh)) return sh;
					}
				}
			}
			return nullptr;
		}

		// the entry (not just the form) so two weapons of the same base form can be told apart
		RE::InventoryEntryData* SelectedEntry()
		{
			auto* ui = RE::UI::GetSingleton();
			auto menu = ui ? ui->GetMenu<RE::InventoryMenu>() : nullptr;
			auto* list = menu ? menu->GetRuntimeData().itemList : nullptr;  // TODO(verify)
			auto* item = list ? list->GetSelectedItem() : nullptr;           // TODO(verify)
			return item ? item->data.objDesc : nullptr;
		}

		// STUB: which beast-form constellation is open in the Skills menu. Read the selected skill's
		// index or name from the StatsMenu movie (inspect statsmenu.swf in JPEXS), then return
		// Werewolf / VampireLord. Until then the Skills menu does nothing; use the Magic menu on the
		// form's transformation power instead.
		forms::Kind ViewedTree() { return forms::Kind::None; }

		void ApplyFilter(RE::GFxMovieView* view, const char* clipPath, float deg)
		{
			if (!view) return;
			RE::GFxValue clip;
			static int logs = 0;
			if (!view->GetVariable(&clip, clipPath)) {
				if (logs++ < 6) logger::info("SpellHue: filter target '{}' not found", clipPath);
				return;
			}
			static int shown = 0;
			if (deg != 0.f && shown++ < 10) logger::info("SpellHue: filter on '{}' by {} deg", clipPath, deg);

			RE::GFxValue filters;
			view->CreateArray(&filters);
			if (deg != 0.f) {  // 0 = empty array = original colors
				float m[20];
				hue::Matrix(deg, m);
				RE::GFxValue matrix;
				view->CreateArray(&matrix);
				for (float f : m) matrix.PushBack(RE::GFxValue(f));
				RE::GFxValue filter;
				view->CreateObject(&filter, "flash.filters.ColorMatrixFilter", &matrix, 1);
				filters.PushBack(filter);
			}
			clip.SetMember("filters", filters);
			unsigned stuck = 0;
			{
				RE::GFxValue back;
				clip.GetMember("filters", &back);
				stuck = back.IsArray() ? back.GetArraySize() : 0u;
			}
			if (deg != 0.f && shown <= 10) logger::info("SpellHue: filters now {} entries on '{}'", stuck, clipPath);
			static const bool tintCard = cfg::Flag("MenuTint", false);
			if (!tintCard || (deg != 0.f && stuck > 0)) return;  // tinting the info card was not wanted

			// This menu engine ignores filters, so tint instead: mix the art with the new hue color through
			// the old-style Color object (percent multiplier + 0..255 offset per channel).
			float r = 1.f, g = 1.f, b = 1.f;
			float mulPct = 100.f, mix = 0.f;
			if (deg != 0.f) {
				r = 1.f; g = 0.5f; b = 0.f;  // the default spell color (orange), turned by the chosen hue
				hue::RotateRGB(r, g, b, deg);
				mulPct = 40.f;
				mix = 0.60f;
			}
			RE::GFxValue color, t;
			RE::GFxValue arg = clip;
			view->CreateObject(&color, "Color", &arg, 1);
			const bool made = color.IsObject();
			view->CreateObject(&t);
			t.SetMember("ra", RE::GFxValue(static_cast<double>(mulPct)));
			t.SetMember("ga", RE::GFxValue(static_cast<double>(mulPct)));
			t.SetMember("ba", RE::GFxValue(static_cast<double>(mulPct)));
			t.SetMember("aa", RE::GFxValue(100.0));
			t.SetMember("rb", RE::GFxValue(static_cast<double>(255.f * mix * r)));
			t.SetMember("gb", RE::GFxValue(static_cast<double>(255.f * mix * g)));
			t.SetMember("bb", RE::GFxValue(static_cast<double>(255.f * mix * b)));
			t.SetMember("ab", RE::GFxValue(0.0));
			const bool ok = made && color.Invoke("setTransform", nullptr, &t, 1);
			static int tl = 0;
			if (deg != 0.f && tl++ < 10) logger::info("SpellHue: tint on '{}' by {} deg: Color object {}, setTransform {}", clipPath, deg, made ? "ok" : "failed", ok ? "ok" : "failed");
		}

		float EntryHue(RE::InventoryEntryData* e) { return items::HueOfEntry(hue::kPlayerId, e); }

		void RefreshIcons()
		{
			if (InInventory()) ApplyFilter(MovieOf(RE::InventoryMenu::MENU_NAME), kIconPath, EntryHue(SelectedEntry()));

			if (InSpellMenu()) {
				auto* sp = SelectedSpell();
				const float deg = sp ? hue::Get(hue::kPlayerId, sp->GetFormID()) : 0.f;
				for (auto name : { RE::MagicMenu::MENU_NAME, RE::FavoritesMenu::MENU_NAME })
					if (IsOpen(name)) {
						ApplyFilter(MovieOf(name), kIconPath, deg);
						ApplyFilter(MovieOf(name), "_root.Menu_mc.ItemCard_mc", deg);
						ApplyFilter(MovieOf(name), "_root.Menu_mc.ItemCardFadeHolder_mc", deg);
					}
			}

			if (IsOpen(RE::CraftingMenu::MENU_NAME))
				ApplyFilter(MovieOf(RE::CraftingMenu::MENU_NAME), kEnchantIconPath, EntryHue(items::EnchantTarget()));
		}

		void RefreshConstellation()
		{
			float deg = 0.f;
			auto f = forms::Find(ViewedTree());
			if (f.kind != forms::Kind::None) deg = hue::Get(hue::kPlayerId, f.raceId);
			ApplyFilter(MovieOf(RE::StatsMenu::MENU_NAME), kConstellationPath, deg);
		}

		void AdjustSpell(float delta)
		{
			auto* sp = SelectedSpell();
			if (!sp) {
				if (auto* sh = SelectedShout()) {
					logger::info("SpellHue: adjusting shout {:08X} by {}", sh->GetFormID(), delta);
					hue::Nudge(hue::kPlayerId, sh->GetFormID(), delta);
					return;
				}
				logger::warn("SpellHue: no spell selected (menu path may not match this UI)");
				return;
			}
			logger::info("SpellHue: adjusting spell {:08X} by {}", sp->GetFormID(), delta);
			if (auto f = forms::FromPower(sp); f.kind != forms::Kind::None) { forms::Nudge(f, delta); return; }  // Werewolf / Vampire Lord power
			if (items::IsBoundSpell(sp)) { items::NudgeBoundSpell(sp, delta); return; }                          // spell + weapon, linked
			hue::Nudge(hue::kPlayerId, sp->GetFormID(), delta);
		}

		class KeySink : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			static KeySink* Get() { static KeySink s; return &s; }

			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* evns, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				const bool spells = InSpellMenu(), inv = InInventory(), ench = InEnchanting(), stats = InStats();
				if (!evns || !(spells || inv || ench || stats)) return RE::BSEventNotifyControl::kContinue;

				for (auto* e = *evns; e; e = e->next) {
					auto* b = e->AsButtonEvent();
					if (!b || b->GetDevice() != RE::INPUT_DEVICE::kKeyboard || !(b->IsDown() || (b->IsHeld() && b->HeldDuration() > 0.35f && b->HeldDuration() - std::floor(b->HeldDuration() / 0.12f) * 0.12f < 0.017f))) continue;
					const float d = DeltaFor(b->GetIDCode());
					if (d == 0.f) continue;

					logger::info("hue key {} (spells={} inv={} ench={} stats={})", b->GetIDCode(), spells, inv, ench, stats);
					if (stats)       forms::Nudge(forms::Find(ViewedTree()), d);
					else if (ench)   items::NudgeEnchantTarget(d);
					else if (inv)    items::Nudge(RE::PlayerCharacter::GetSingleton(), SelectedEntry(), d);
					else             AdjustSpell(d);
				}
				RefreshAll();  // also covers moving to another entry
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		class MenuSink : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			static MenuSink* Get() { static MenuSink s; return &s; }

			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* e, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (!e) return RE::BSEventNotifyControl::kContinue;
				if (e->opening) {
					RefreshAll();
				} else if (e->menuName == RE::CraftingMenu::MENU_NAME) {
					// enchanting finished: make sure the crafted weapon carries its unique hue key
					if (auto* t = SKSE::GetTaskInterface()) t->AddTask([] { items::ReconcileEnchanted(); });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
	}

	namespace
	{
		float PreviewHue()
		{
			if (!InSpellMenu()) return -1.f;  // not in a spell menu
			auto* sp = SelectedSpell();
			if (sp) {
				chain::Describe(sp, "highlighted in the menu");
				return hue::Get(hue::kPlayerId, sp->GetFormID());
			}
			auto* sh = SelectedShout();
			return sh ? hue::Get(hue::kPlayerId, sh->GetFormID()) : 0.f;
		}
	}

	void RefreshAll()
	{
		if (auto* t = SKSE::GetTaskInterface())
			t->AddUITask([] {
				RefreshIcons();
				if (InStats()) RefreshConstellation();
			});
	}

	void Install()
	{
		if (cfg::Flag("KeySink", true)) {
			if (auto* in = RE::BSInputDeviceManager::GetSingleton()) in->AddEventSink(KeySink::Get());
			logger::info("SpellHue: key sink installed");
		}
		effects::SetPreviewHueProvider(&PreviewHue);
		if (cfg::Flag("MenuSink", true)) {
			if (auto* ui = RE::UI::GetSingleton()) ui->AddEventSink(MenuSink::Get());
			logger::info("SpellHue: menu sink installed");
		}
	}
}
