#include <cstring>
#include "Effects.h"
#include "Chain.h"
#include "Config.h"
#include "Forms.h"
#include "Hue.h"
#include "Palette.h"
#include "Items.h"
#include "Util.h"

// Per-caster, per-source recoloring of spell visuals. Nothing shared in the game data is edited:
// projectile meshes get a cloned shader property, and lingering effects are recolored on their own
// running instances. Search for TODO(verify): those names depend on your CommonLibSSE-NG version.

namespace effects
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		// shouts keep one hue for all three words; the cast event reports the word's spell, so map back
		float ShoutHueFor(RE::FormID casterId, RE::FormID spellId)
		{
			static std::map<RE::FormID, RE::FormID> spellToShout;
			static bool built = false;
			if (!built) {
				built = true;
				if (auto* dh = RE::TESDataHandler::GetSingleton())
					for (auto* sh : dh->GetFormArray<RE::TESShout>())
						if (sh)
							for (auto& v : sh->variations)
								if (v.spell) spellToShout[v.spell->GetFormID()] = sh->GetFormID();
			}
			auto it = spellToShout.find(spellId);
			return it == spellToShout.end() ? 0.f : hue::Get(casterId, it->second);
		}

		float ResolveHue(RE::FormID casterId, RE::MagicItem* source)
		{
			if (!source) return 0.f;
			if (float h = hue::Get(casterId, source->GetFormID()); h != 0.f) return h;  // spells, powers, bound-weapon spells
			if (float h = ShoutHueFor(casterId, source->GetFormID()); h != 0.f) return h;  // a word of a shout that has a hue

			// enchantment effects: use the hue of the equipped weapon that carries this enchantment
			if (source->Is(RE::FormType::Enchantment)) {
				if (auto* a = RE::TESForm::LookupByID<RE::Actor>(casterId)) {
					for (bool left : { false, true }) {
						auto* entry = a->GetEquippedEntryData(left);
						if (entry && items::EnchantmentOf(entry) == source)
							if (float h = items::HueOfEntry(casterId, entry); h != 0.f) return h;
					}
				}
			}
			return 0.f;
		}

		// Rotate the fill and rim colors of one shader property in place (idempotent via hue::SetHued).
		// TODO(verify): BSEffectShaderProperty::effectData / BSEffectShaderData::fillColor,rimColor
		void HueShader(RE::BSEffectShaderProperty* fx, float deg)
		{
			if (!fx || !fx->effectData) return;
			auto* d = fx->effectData.get();
			hue::SetHued(&d->fillColor, d->fillColor.red, d->fillColor.green, d->fillColor.blue, deg);
			hue::SetHued(&d->rimColor, d->rimColor.red, d->rimColor.green, d->rimColor.blue, deg);
		}

		// A clone is only safe to recolor if it owns its own BSEffectShaderData. If the engine's clone
		// shares the data block with the original, recoloring it would recolor every instance of that
		// effect for everyone, so in that case we leave it alone and log it.
		bool HasOwnData(RE::BSEffectShaderProperty* original, RE::BSEffectShaderProperty* clone)
		{
			const bool own = clone && clone->effectData && original && original->effectData &&
			                 clone->effectData.get() != original->effectData.get();
			static bool warned = false;
			if (!own && !warned) {
				warned = true;
				logger::warn("SpellHue: cloned effect shader shares its data block with the original; recolor skipped");
			}
			return own;
		}

		// ---- projectiles --------------------------------------------------------------------

		// What we did to one shader property, so that running over it again (hand glow, every sweep)
		// neither stacks the rotation nor makes endless copies.
		struct Applied { const void* mine; float deg; };
		std::map<const void*, Applied> g_applied;
		std::mutex g_appliedLock;

		void ApplyShaderHue(RE::BSEffectShaderProperty* fx, float deg)
		{
			// The color of a NIF effect shader lives in its material, and materials are shared between
			// every copy of the same model. So never edit it in place: make a private copy of the
			// material, rotate that copy's color, and hand it to this one shader only.
			auto* mat = fx->GetBaseMaterial();
			if (!mat || mat->GetType() != RE::BSShaderMaterial::Type::kEffect) return;

			float before = 0.f;
			{
				std::scoped_lock lk(g_appliedLock);
				if (auto it = g_applied.find(fx); it != g_applied.end() && it->second.mine == mat) {
					if (std::fabs(it->second.deg - deg) < 0.5f) return;  // already this color
					before = it->second.deg;                              // already rotated by this much
				}
			}

			auto* src = static_cast<RE::BSEffectShaderMaterial*>(mat);
			auto* mine = static_cast<RE::BSEffectShaderMaterial*>(src->Create());
			if (!mine) return;
			mine->CopyMembers(src);
			hue::RotateRGB(mine->baseColor.red, mine->baseColor.green, mine->baseColor.blue, deg - before);
			static const bool swapPalette = cfg::Flag("PaletteSwap", true);
			if (swapPalette && mine->greyscaleTexture)
				if (auto* t = palette::Rotated(mine->greyscaleTexture.get(), mine->greyscaleTexturePath.c_str(), deg)) mine->greyscaleTexture.reset(t);
			// Sprite sheets that carry their own color (fire atlases): rotate the sheet itself, since the base
			// color is usually white and rotating white does nothing.
			static const bool swapSource = cfg::Flag("SourceSwap", true);
			if (swapSource && mine->sourceTexture)
				if (auto* t = palette::Rotated(mine->sourceTexture.get(), mine->sourceTexturePath.c_str(), deg)) mine->sourceTexture.reset(t);
			fx->SetMaterial(mine, true);
			{
				std::scoped_lock lk(g_appliedLock);
				g_applied[fx] = { mine, deg };
			}
		}

		std::map<const void*, std::array<float, 6>> g_lightBase;  // light -> original ambient+diffuse

		void RecolorLights(RE::NiAVObject* n, float deg)
		{
			if (!n) return;
			if (auto* l = netimmerse_cast<RE::NiLight*>(n)) {
				auto& rd = l->GetLightRuntimeData();
				auto it = g_lightBase.find(l);
				if (it == g_lightBase.end()) {
					if (g_lightBase.size() > 2000) g_lightBase.clear();
					it = g_lightBase.emplace(l, std::array<float, 6>{ rd.ambient.red, rd.ambient.green, rd.ambient.blue,
						rd.diffuse.red, rd.diffuse.green, rd.diffuse.blue }).first;
				}
				auto b = it->second;
				hue::RotateRGB(b[0], b[1], b[2], deg);
				hue::RotateRGB(b[3], b[4], b[5], deg);
				rd.ambient.red = b[0]; rd.ambient.green = b[1]; rd.ambient.blue = b[2];
				rd.diffuse.red = b[3]; rd.diffuse.green = b[4]; rd.diffuse.blue = b[5];
			}
			if (auto* node = n->AsNode())
				for (auto& c : node->GetChildren()) RecolorLights(c.get(), deg);
		}

		// Flame/spark particles in NIF files take their colors from a BSPSysSimpleColorModifier, which the
		// library has no type for. Layout (after the 0x30-byte modifier header): six floats, then three
		// RGBA colors. It is only touched when the values look sane, and always rebuilt from the originals.
		std::map<const void*, std::array<float, 12>> g_pcBase;

		void RecolorParticleColors(RE::NiAVObject* n, float deg, bool force = false)  // colors: 3 RGBA floats at +0x30 (checked against the stock impact file)
		{
			static const bool write = cfg::Flag("ParticleColors", false);
			if (!n) return;
			if (auto* ps = netimmerse_cast<RE::NiParticleSystem*>(n)) {
				for (auto& m : ps->GetParticleSystemRuntimeData().modifierList) {
					if (!m) continue;
					auto* rtti = m->GetRTTI();
					if (!rtti || !rtti->GetName() || std::strcmp(rtti->GetName(), "BSPSysSimpleColorModifier") != 0) continue;
					auto* col = reinterpret_cast<float*>(reinterpret_cast<std::uintptr_t>(m.get()) + 0x30);
					auto it = g_pcBase.find(m.get());
					if (it == g_pcBase.end()) {
						bool sane = true;
						for (int i = 0; i < 12; ++i) sane = sane && std::isfinite(col[i]) && col[i] >= 0.f && col[i] <= 8.f;
						if (!sane) continue;
						if (g_pcBase.size() > 2000) g_pcBase.clear();
						std::array<float, 12> b;
						for (int i = 0; i < 12; ++i) b[i] = col[i];
						it = g_pcBase.emplace(m.get(), b).first;
						static int logged = 0;
						if (logged++ < 3) {
							auto* raw = reinterpret_cast<const float*>(reinterpret_cast<std::uintptr_t>(m.get()) + 0x30);
							std::string t;
							for (int i = 0; i < 28; ++i) t += std::format(" {:.2f}", raw[i]);
							logger::info("SpellHue: particle color modifier raw floats from +0x30:{}", t);
						}
					}
					if (!write && !force) continue;
					auto b = it->second;
					for (int k = 0; k < 3; ++k) hue::RotateRGB(b[k * 4], b[k * 4 + 1], b[k * 4 + 2], deg);
					for (int i = 0; i < 12; ++i) col[i] = b[i];
				}
			}
			if (auto* node = n->AsNode())
				for (auto& c : node->GetChildren()) RecolorParticleColors(c.get(), deg, force);
		}

		void RecolorProjectileMesh(RE::NiAVObject* root, float deg)
		{
			RecolorParticleColors(root, deg);
			util::ForEachGeometry(root, [&](RE::BSGeometry* g) {
				if (auto* fx = netimmerse_cast<RE::BSEffectShaderProperty*>(util::ShaderPropOf(g))) ApplyShaderHue(fx, deg);
			});
			RecolorLights(root, deg);
		}

		// ---- explosions (the blast where a spell lands) --------------------------------------

		struct Hit { float deg; Clock::time_point until; };
		std::map<RE::FormID, Hit> g_hit;
		std::mutex g_hitLock;
		Hit g_cast{ 0.f, {} };  // hue of the most recent hued cast (conjure art, wards, anything that starts with it)

		std::atomic<bool> g_wantSnapshot{ false };

		// Effect roots that may grow children after they load (the fire "addon" particle systems attach a
		// moment later). Keep them alive for a few seconds and re-apply their hue each tick.
		struct Tracked { RE::NiPointer<RE::NiAVObject> root; float deg; Clock::time_point until; bool dumped = false; };
		std::vector<Tracked> g_tracked;
		std::mutex g_trackedLock;

		void TrackRoot(RE::NiAVObject* root, float deg, int secs = 8)
		{
			if (!root || deg == 0.f) return;
			std::scoped_lock lk(g_trackedLock);
			for (auto& t : g_tracked)
				if (t.root.get() == root) { t.deg = deg; t.until = Clock::now() + std::chrono::seconds(secs); return; }
			if (g_tracked.size() > 64) g_tracked.erase(g_tracked.begin());
			g_tracked.push_back({ RE::NiPointer<RE::NiAVObject>(root), deg, Clock::now() + std::chrono::seconds(secs) });
		}

		float RecentCastHue()
		{
			std::scoped_lock lk(g_hitLock);
			return g_cast.until > Clock::now() ? g_cast.deg : 0.f;
		}

		void OnExplosion3D(RE::Explosion* ex)
		{
			if (!ex) return;
			auto& rd = ex->GetExplosionRuntimeData();
			float deg = 0.f;
			RE::FormID casterId = 0;
			if (rd.actorCause && rd.actorCause->actor) {
				if (auto c = rd.actorCause->actor.get()) casterId = c->GetFormID();
			}
			if (casterId && rd.magicCaster && rd.magicCaster->currentSpell)
				deg = ResolveHue(casterId, rd.magicCaster->currentSpell);
			if (deg == 0.f) deg = RecentCastHue();  // the spell may already be cleared by the time the blast loads
			static int seen = 0;
			if (seen++ < 10)
				logger::info("SpellHue: explosion loaded (caster {:08X}, spell {}, hue {})", casterId,
					rd.magicCaster && rd.magicCaster->currentSpell ? "yes" : "none", deg);
			if (deg == 0.f) return;
			RecolorProjectileMesh(ex->Get3D(), deg);
		}

		template <class T, const auto& VT>
		struct ExplosionHook
		{
			static RE::NiAVObject* Thunk(T* self, bool bg)
			{
				auto* r = func(self, bg);
				if (r) OnExplosion3D(self);
				return r;
			}
			static inline REL::Relocation<decltype(Thunk)> func;
			static void Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ VT[0] };
				func = vtbl.write_vfunc(0x6A, Thunk);
			}
		};

		// The fire left burning on the ground is a placed Hazard (Flames: FireSmShortHazard / FireLgLongHazard,
		// models FXFire02New / FXFire01New). It loads its mesh like a projectile does, so it gets the
		// hue of the cast that created it.
		void DumpTree(RE::NiAVObject* n, int depth, int& lines);

		struct HazardHook
		{
			static RE::NiAVObject* Thunk(RE::Hazard* self, bool bg)
			{
				auto* r = func(self, bg);
				if (r) {
					// a hazard's mesh is rebuilt whenever its area reloads (leaving and re-entering a building),
					// so remember which hazards were made by a hued cast and give them the hue again
					static std::map<RE::FormID, float> remembered;
					float deg = RecentCastHue();
					if (deg != 0.f) {
						if (remembered.size() > 4000) remembered.clear();
						remembered[self->GetFormID()] = deg;
					} else if (auto it = remembered.find(self->GetFormID()); it != remembered.end()) {
						deg = it->second;
					}
					static int n = 0;
					if (n++ < 12) logger::info("SpellHue: hazard loaded ({:08X}), hue {}", self->GetBaseObject() ? self->GetBaseObject()->GetFormID() : 0u, deg);
					static int dumped = 0;
					if (deg != 0.f && dumped < 2) {
						++dumped;
						int lines = 0;
						logger::info("SpellHue: hazard model tree:");
						DumpTree(r, 0, lines);
					}
					if (deg != 0.f) { RecolorProjectileMesh(r, deg); TrackRoot(r, deg, 45); }
				}
				return r;
			}
			static inline REL::Relocation<decltype(Thunk)> func;
			static void Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_Hazard[0] };
				func = vtbl.write_vfunc(0x6A, Thunk);
			}
		};

		// ---- hand glow (the effect around the casting hand while a spell charges) ------------

		void RecolorHands(RE::Actor* a)
		{
			auto* root = a ? a->Get3D() : nullptr;
			if (!root) return;
			for (bool left : { false, true }) {
				auto* sp = a->GetEquippedObject(left) ? a->GetEquippedObject(left)->As<RE::SpellItem>() : nullptr;
				if (!sp) continue;
				const float deg = hue::Get(a->GetFormID(), sp->GetFormID());
				if (deg == 0.f) continue;
				auto* node = root->GetObjectByName(left ? "NPC L MagicNode [LMag]" : "NPC R MagicNode [RMag]");
				if (!node) continue;
				static bool logged = false;
				if (!logged) { logged = true; logger::info("SpellHue: recoloring hand effects"); }
				RecolorProjectileMesh(node, deg);
			}
		}

		void OnProjectile3D(RE::Projectile* proj)
		{
			auto& rd = proj->GetProjectileRuntimeData();
			auto shooter = rd.shooter.get();
			if (!shooter || !rd.spell) return;

			const float deg = ResolveHue(shooter->GetFormID(), rd.spell);
			if (deg != 0.f) RecolorProjectileMesh(proj->Get3D(), deg);
		}

		template <class T, const auto& VT>
		struct Load3DHook
		{
			static RE::NiAVObject* Thunk(T* self, bool bg)
			{
				auto* r = func(self, bg);
				if (r) OnProjectile3D(self);
				return r;
			}
			static inline REL::Relocation<decltype(Thunk)> func;

			static void Install()
			{
				constexpr std::size_t kLoad3DIndex = 0x6A;  // TODO(verify): Load3D vfunc index for SE/AE
				REL::Relocation<std::uintptr_t> vtbl{ VT[0] };
				func = vtbl.write_vfunc(kLoad3DIndex, Thunk);
			}
		};

		// ---- lingering effects (burning, frost, hand glow, enchant glow) -------------------

		void ForEachRefEffectOn(RE::Actor* a, const std::function<void(RE::ReferenceEffect*)>& fn)
		{
			auto* lists = RE::ProcessLists::GetSingleton();
			if (!lists) return;
			for (auto& te : lists->magicEffects) {  // TODO(verify): member name and element type
				auto* re = te ? skyrim_cast<RE::ReferenceEffect*>(te.get()) : nullptr;
				if (!re) continue;
				auto target = re->target.get();  // TODO(verify)
				if (target && target.get() == a) fn(re);
			}
		}

		void RecolorShaderInstance(RE::ShaderReferenceEffect* sre, float deg)
		{
			// STUB. A running shader effect keeps its own BSEffectShaderData copied from the shared
			// TESEffectShader when it started. Rotate that copy's color fields through
			// hue::SetHued(copy, r, g, b, deg); never the shared TESEffectShader itself.
			// Fill in once the member names are known for your CommonLibSSE-NG version.
			(void)sre;
			(void)deg;
		}

		void RecolorModelInstance(RE::ModelReferenceEffect* mre, float deg)
		{
			auto* root = mre->artObject3D.get();  // TODO(verify)
			util::ForEachGeometry(root, [&](RE::BSGeometry* g) {
				auto* fx = netimmerse_cast<RE::BSEffectShaderProperty*>(util::ShaderPropOf(g));
				if (!fx) return;
				HueShader(fx, deg);
			});
		}

		void RecolorActiveEffects(RE::Actor* target)
		{
			// NOTE: MagicTarget::GetActiveEffectList is unavailable in VR-only CommonLibSSE-NG builds;
			// this plugin targets SE/AE (commonlibsse-ng-flatrim, see vcpkg.json).
			RE::MagicTarget* mt = target ? static_cast<RE::MagicTarget*>(target) : nullptr;
			auto* list = mt ? mt->GetActiveEffectList() : nullptr;
			if (!list) return;

			for (auto* ae : *list) {
				if (!ae || !ae->effect || !ae->effect->baseEffect) continue;
				auto caster = ae->caster.get();
				if (!caster) continue;

				const float deg = ResolveHue(caster->GetFormID(), ae->spell);
				if (deg == 0.f) continue;

				auto* base = ae->effect->baseEffect;
				ForEachRefEffectOn(target, [&](RE::ReferenceEffect* re) {
					if (auto* sre = skyrim_cast<RE::ShaderReferenceEffect*>(re)) {
						if (sre->effectData == base->data.effectShader || sre->effectData == base->data.enchantShader)
							RecolorShaderInstance(sre, deg);
					} else if (auto* mre = skyrim_cast<RE::ModelReferenceEffect*>(re)) {
						if (mre->artObject == base->data.hitEffectArt || mre->artObject == base->data.castingArt)
							RecolorModelInstance(mre, deg);
					}
				});
			}
		}

		// ---- equipped weapons (bound weapons, glowing enchanted meshes) ----------------------
		// Clone each shader property once, then recolor it idempotently from its base color.

		// We keep a reference to every clone we make, so its address can never be reused by another
		// object while we still remember it (keeps the stored base colors valid).
		std::vector<RE::NiPointer<RE::BSEffectShaderProperty>> g_held;
		std::set<const void*> g_mine;

		std::set<const void*> g_persistTouched;

		void RecolorMeshPersistent(RE::NiAVObject* root, float deg)
		{
			util::ForEachGeometry(root, [&](RE::BSGeometry* g) {
				auto* fx = netimmerse_cast<RE::BSEffectShaderProperty*>(util::ShaderPropOf(g));
				if (!fx) return;
				if (deg == 0.f && !g_persistTouched.contains(fx)) return;  // never touched, nothing to restore
				if (g_persistTouched.size() > 4000) g_persistTouched.clear();
				g_persistTouched.insert(fx);
				ApplyShaderHue(fx, deg);  // private material copy + hue-rotated palette
			});
			if (deg != 0.f) RecolorParticleColors(root, deg);
		}

		// Creatures the player summoned (flame atronach, etc.): their own glowing meshes follow the hue of
		// the spell that summoned them.
		void RecolorSummons(RE::Actor* owner, const std::map<hue::Key, float>& table)
		{
			auto* lists = RE::ProcessLists::GetSingleton();
			if (!lists) return;
			for (auto& h : lists->highActorHandles) {
				auto a = h.get();
				if (!a || a.get() == owner || !a->Is3DLoaded()) continue;
				auto cmd = a->GetCommandingActor();
				if (!cmd || cmd.get() != owner) continue;
				auto* base = a->GetActorBase();
				if (!base) continue;
				float deg = 0.f;
				for (auto& [key, d] : table) {
					auto* f = RE::TESForm::LookupByID(hue::BaseOf(key));
					auto* sp = f ? f->As<RE::SpellItem>() : nullptr;
					if (!sp) continue;
					for (auto* ef : sp->effects)
						if (ef && ef->baseEffect && ef->baseEffect->data.associatedForm == base) deg = d;
				}
				if (deg == 0.f) continue;
				static int n = 0;
				if (n++ < 6) logger::info("SpellHue: recoloring summoned creature {:08X} by {} deg", a->GetFormID(), deg);
				RecolorMeshPersistent(a->Get3D(), deg);
			}
		}

		void RecolorEquippedWeapons(RE::Actor* a)
		{
			auto* root = a->Get3D();
			if (!root) return;
			for (bool left : { false, true }) {
				auto* entry = a->GetEquippedEntryData(left);
				if (!entry) continue;
				const float deg = items::HueOfEntry(a->GetFormID(), entry);
				auto* node = root->GetObjectByName(RE::BSFixedString(left ? "SHIELD" : "WEAPON"));
				if (node) RecolorMeshPersistent(node, deg);
			}
		}

		// Bound armor (and other spell-summoned armor): glowing effect-shader meshes attached straight
		// to the body. Hand/weapon nodes live deeper in the skeleton and are not touched here.
		float BoundArmorHue(RE::Actor* a, const std::map<hue::Key, float>& table)
		{
			for (auto& [key, deg] : table) {
				auto* f = RE::TESForm::LookupByID(hue::BaseOf(key));
				auto* sp = f ? f->As<RE::SpellItem>() : nullptr;
				if (!sp) continue;
				for (auto* ef : sp->effects)
					if (ef && ef->baseEffect && ef->baseEffect->data.associatedForm &&
						ef->baseEffect->data.associatedForm->Is(RE::FormType::Armor)) {
						(void)a;
						return deg;
					}
			}
			return 0.f;
		}

		void RecolorBoundArmor(RE::Actor* a, float deg)
		{
			auto* root = a->Get3D();
			auto* node = root ? root->AsNode() : nullptr;
			if (!node) return;
			for (auto& c : node->GetChildren())
				if (c && c->AsGeometry()) RecolorMeshPersistent(c.get(), deg);
		}

		// ---- sweeping -------------------------------------------------------------------------

		std::map<RE::FormID, Clock::time_point> g_watch;

		// does this actor's table hold a hue for any weapon (so the weapon-mesh pass is needed at all)?
		bool HasWeaponHue(const std::map<hue::Key, float>& table)
		{
			for (auto& [key, deg] : table)
				if (auto* f = RE::TESForm::LookupByID(hue::BaseOf(key)); f && f->Is(RE::FormType::Weapon)) return true;
			return false;
		}

		void SweepAll()
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !player->Is3DLoaded()) return;

			const auto now = Clock::now();
			for (auto it = g_watch.begin(); it != g_watch.end();)
				it = (it->second < now) ? g_watch.erase(it) : std::next(it);

			// Only actors that really have a hue (or were just hit by one) are touched. A player who
			// never pressed +/- costs nothing and runs none of this code.
			std::set<RE::FormID> ids;
			for (auto& [id, table] : hue::g_hue)
				if (!table.empty()) ids.insert(id);
			for (auto& [id, _] : g_watch) ids.insert(id);
			if (ids.empty()) return;

			static bool logged = false;
			if (!logged) { logged = true; logger::info("SpellHue: first sweep ({} actor(s) with a hue)", ids.size()); }

			static const bool doEffects = cfg::Flag("SweepEffects", true);
			static const bool doForms = cfg::Flag("SweepForms", true);
			static const bool doWeapons = cfg::Flag("SweepWeapons", true);
			static const bool doHands = cfg::Flag("HandEffects", true);
			static int stage = 0;  // breadcrumbs: the log shows the last stage reached if the game dies

			if (doEffects)
				for (auto id : ids) {
					auto* a = RE::TESForm::LookupByID<RE::Actor>(id);
					if (a && a->Is3DLoaded()) {
						if (stage < 1) { stage = 1; logger::info("SpellHue: sweep stage: active effects"); }
						RecolorActiveEffects(a);
					}
				}
			for (auto& [id, table] : hue::g_hue) {
				if (table.empty()) continue;
				auto* a = RE::TESForm::LookupByID<RE::Actor>(id);
				if (!a || !a->Is3DLoaded()) continue;
				if (doForms) {
					if (stage < 2) { stage = 2; logger::info("SpellHue: sweep stage: forms"); }
					forms::Recolor(a);
				}
				if (doHands) RecolorHands(a);
				if (doWeapons && HasWeaponHue(table)) {
					if (stage < 3) { stage = 3; logger::info("SpellHue: sweep stage: weapons"); }
					RecolorEquippedWeapons(a);
				}
			}
		}

		// ---- effects running on a target (burning, frost on the body, hit art) -----------------
		// When a hued spell lands, remember which hue applies to the victim for a short while. Any
		// effect that starts on that victim meanwhile gets recolored from inside its own update call,
		// so no list of running effects has to be searched.


		float HueForEffect(RE::FormID casterId, RE::FormID effectId)
		{
			auto c = hue::g_hue.find(casterId);
			if (c == hue::g_hue.end()) return 0.f;
			for (auto& [key, deg] : c->second) {
				auto* form = RE::TESForm::LookupByID(hue::BaseOf(key));
				auto* sp = form ? form->As<RE::SpellItem>() : nullptr;
				if (!sp) continue;
				for (auto* ef : sp->effects)
					if (ef && ef->baseEffect && ef->baseEffect->GetFormID() == effectId) return deg;
			}
			return 0.f;
		}


		float HitHueFor(RE::ReferenceEffect* re)
		{
			auto tgt = re ? re->target.get() : nullptr;
			if (!tgt) return 0.f;
			std::scoped_lock lk(g_hitLock);
			auto it = g_hit.find(tgt->GetFormID());
			if (it != g_hit.end() && it->second.until > Clock::now()) return it->second.deg;
			return g_cast.until > Clock::now() ? g_cast.deg : 0.f;
		}

		std::set<const void*> g_doneEffects;
		std::mutex g_doneLock;

		bool FirstTime(const void* p)
		{
			std::scoped_lock lk(g_doneLock);
			if (g_doneEffects.size() > 4000) g_doneEffects.clear();
			return g_doneEffects.insert(p).second;
		}

		// One lingering effect per victim: when a different hue hits, the effect that is already burning
		// simply changes to the new hue (rebuilt from its original colors) instead of a second one appearing.
		struct ShaderOrig
		{
			float fill[3], rim[3];
			RE::NiPointer<RE::NiTexture> pal;
			float applied = 0.f;
		};
		std::map<const void*, ShaderOrig> g_shaderOrig;
		std::map<const void*, float> g_modelApplied;

		void OnShaderEffect(RE::ShaderReferenceEffect* sre)
		{
			if (!sre || !sre->effectShaderData) return;
			const float deg = HitHueFor(sre);
			if (deg == 0.f) return;  // no hue for this victim: leave it (and any hue it already has) alone
			auto* d = sre->effectShaderData;
			std::scoped_lock lk(g_doneLock);
			if (g_shaderOrig.size() > 4000) g_shaderOrig.clear();
			auto it = g_shaderOrig.find(d);
			if (it == g_shaderOrig.end()) {
				ShaderOrig o{};
				o.fill[0] = d->fillColor.red; o.fill[1] = d->fillColor.green; o.fill[2] = d->fillColor.blue;
				o.rim[0] = d->rimColor.red; o.rim[1] = d->rimColor.green; o.rim[2] = d->rimColor.blue;
				o.pal = d->paletteTexture;
				it = g_shaderOrig.emplace(d, std::move(o)).first;
			}
			auto& o = it->second;
			{
				static int dumps = 0;
				if (o.applied == 0.f && dumps++ < 4)
					logger::info("SpellHue: shader effect: particleShaders={} addonObjects={} root={} flags=0x{:X} greyscalePalette={}",
						sre->particleShaders.size(), sre->addonObjects.size(), sre->lastRootNode ? "yes" : "no",
						sre->effectData ? static_cast<std::uint32_t>(sre->effectData->data.unk00) : 0u,
						o.pal ? "yes" : "no");
			}
			if (o.applied == deg) return;
			o.applied = deg;
			float f[3] = { o.fill[0], o.fill[1], o.fill[2] }, r[3] = { o.rim[0], o.rim[1], o.rim[2] };
			hue::RotateRGB(f[0], f[1], f[2], deg);
			hue::RotateRGB(r[0], r[1], r[2], deg);
			d->fillColor.red = f[0]; d->fillColor.green = f[1]; d->fillColor.blue = f[2];
			d->rimColor.red = r[0]; d->rimColor.green = r[1]; d->rimColor.blue = r[2];
			static const bool swapPalette = cfg::Flag("PaletteSwap", true);
			const char* path = "";
			if (auto* pt = netimmerse_cast<RE::NiSourceTexture*>(o.pal.get())) {
				path = pt->name.c_str() ? pt->name.c_str() : "";
				if (swapPalette)
					if (auto* t = palette::Rotated(pt, path, deg)) d->paletteTexture.reset(t);
			}
			static int n = 0;
			if (n++ < 12) logger::info("SpellHue: hit shader set to {} deg, palette '{}'", deg, path);
		}

		void OnModelEffect(RE::ModelReferenceEffect* mre)
		{
			if (!mre) return;
			const float deg = HitHueFor(mre);
			if (deg == 0.f) return;
			auto* root = mre->artObject3D.get();
			if (!root) return;
			{
				std::scoped_lock lk(g_doneLock);
				if (g_modelApplied.size() > 4000) g_modelApplied.clear();
				auto& cur = g_modelApplied[root];
				if (cur == deg) return;
				cur = deg;
			}
			static int n = 0;
			if (n++ < 12) logger::info("SpellHue: hit art set to {} deg", deg);
			RecolorProjectileMesh(root, deg); TrackRoot(root, deg);
		}

		// Particle colors of a running effect shader are baked in when it starts. So when a hued effect is
		// about to start, swap in a private copy of its TESEffectShader with the colors already rotated.
		std::map<std::pair<const void*, int>, RE::TESEffectShader*> g_shaderClones;

		void RotateColor(RE::Color& c, float deg)
		{
			float r = c.red / 255.f, g = c.green / 255.f, b = c.blue / 255.f;
			hue::RotateRGB(r, g, b, deg);
			auto q = [](float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
			c.red = q(r); c.green = q(g); c.blue = q(b);
		}

		RE::TESEffectShader* HuedShader(RE::TESEffectShader* src, float deg)
		{
			const int step = static_cast<int>(deg / 5.f + 0.5f);
			std::scoped_lock lk(g_doneLock);
			auto key = std::make_pair(static_cast<const void*>(src), step);
			if (auto it = g_shaderClones.find(key); it != g_shaderClones.end()) return it->second;
			void* mem = std::malloc(sizeof(RE::TESEffectShader));
			if (!mem) return nullptr;
			std::memcpy(mem, static_cast<const void*>(src), sizeof(RE::TESEffectShader));
			auto* c = static_cast<RE::TESEffectShader*>(mem);
			const float d = step * 5.f;
			for (auto* col : { &c->data.colorKey1, &c->data.colorKey2, &c->data.colorKey3, &c->data.fillTextureEffectColorKey1,
					&c->data.fillTextureEffectColorKey2, &c->data.fillTextureEffectColorKey3, &c->data.edgeEffectColor, &c->data.edgeColor })
				RotateColor(*col, d);
			for (auto* tex : { &c->fillTexture, &c->particleShaderTexture, &c->membranePaletteTexture, &c->particlePaletteTexture }) {
				const char* old = tex->textureName.c_str();
				if (!old || !*old) continue;
				const std::string np = palette::WriteRotated(old, d);
				if (!np.empty()) new (&tex->textureName) RE::BSFixedString(np.c_str());  // no destructor: the memcpy'd copy shares the old string
			}
			g_shaderClones[key] = c;
			static int n = 0;
			if (n++ < 8) logger::info("SpellHue: made a {} deg copy of effect shader {:08X}", d, src->GetFormID());
			return c;
		}

		struct InitHook
		{
			static void Thunk(RE::ShaderReferenceEffect* self)
			{
				if (self && self->effectData) {
					const float deg = HitHueFor(self);
					if (deg != 0.f)
						if (auto* c = HuedShader(self->effectData, deg)) self->effectData = c;
				}
				func(self);
			}
			static inline REL::Relocation<decltype(Thunk)> func;
			static void Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_ShaderReferenceEffect[0] };
				func = vtbl.write_vfunc(0x36, Thunk);
			}
		};

		// The flame/frost/spark that splashes where a spell ends (impact art). It is a particle temp effect,
		// not a reference effect, so it gets its own hook. Its hue is the most recent hued cast.
		// Diagnostic: what is this effect made of? (first few only, goes to the log)
		void DumpTree(RE::NiAVObject* n, int depth, int& lines)
		{
			if (!n || lines > 70) return;
			++lines;
			const char* cls = n->GetRTTI() ? n->GetRTTI()->GetName() : "?";
			std::string extra;
			if (auto* g = n->AsGeometry()) {
				auto* sp = util::ShaderPropOf(g);
				extra = std::string(" shader=") + (sp && sp->GetRTTI() ? sp->GetRTTI()->GetName() : "none");
				if (auto* fxp = netimmerse_cast<RE::BSEffectShaderProperty*>(sp))
					if (auto* mat = fxp->GetBaseMaterial(); mat && mat->GetType() == RE::BSShaderMaterial::Type::kEffect) {
						auto* em = static_cast<RE::BSEffectShaderMaterial*>(mat);
						extra += std::format(" src='{}' grey='{}' color={:.2f},{:.2f},{:.2f}", em->sourceTexturePath.c_str() ? em->sourceTexturePath.c_str() : "",
							em->greyscaleTexturePath.c_str() ? em->greyscaleTexturePath.c_str() : "", em->baseColor.red, em->baseColor.green, em->baseColor.blue);
					}
			}
			if (auto* ps = netimmerse_cast<RE::NiParticleSystem*>(n)) {
				extra += " mods:";
				for (auto& m : ps->GetParticleSystemRuntimeData().modifierList)
					if (m && m->GetRTTI()) extra += std::string(" ") + m->GetRTTI()->GetName();
			}
			logger::info("SpellHue:   {:{}}{} [{}]{}", "", depth * 2, n->name.c_str() ? n->name.c_str() : "", cls, extra);
			if (auto* node = n->AsNode())
				for (auto& c : node->GetChildren()) DumpTree(c.get(), depth + 1, lines);
		}

		std::map<const void*, int> g_particleSeen;

		void RecolorTempNode(RE::NiAVObject* root, const char* what)
		{
			const float deg = RecentCastHue();
			if (deg == 0.f || !root) return;
			int seen;
			{
				std::scoped_lock lk(g_doneLock);
				if (g_particleSeen.size() > 4000) g_particleSeen.clear();
				seen = g_particleSeen[root]++;
			}
			if (seen > 60) return;  // the model may still be filling in during its first updates: keep applying for a while
			static int dumped = 0;
			if ((seen == 0 || seen == 30) && dumped < 24) {
				++dumped;
				int lines = 0;
				logger::info("SpellHue: {} model:", what);
				DumpTree(root, 0, lines);
			}
			if (seen == 0) {
				static int n = 0;
				if (n++ < 12) logger::info("SpellHue: {} set to {} deg", what, deg);
			}
			RecolorProjectileMesh(root, deg); TrackRoot(root, deg);
		}

		void OnParticleEffect(RE::BSTempEffectParticle* pe) { if (pe) RecolorTempNode(pe->particleObject.get(), "impact particle"); }
		void OnDebrisEffect(RE::BSTempEffectDebris* e) { if (e) RecolorTempNode(e->debris3D.get(), "debris"); }
		void OnSPGEffect(RE::BSTempEffectSPG* e) { if (e) RecolorTempNode(e->spg3D.get(), "spg particles"); }

		template <class T, const auto& VT, void (*On)(T*)>
		struct RefEffectHook
		{
			static bool Thunk(T* self, float dt)
			{
				const bool r = func(self, dt);
				On(self);
				return r;
			}
			static inline REL::Relocation<decltype(Thunk)> func;
			static void Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ VT[0] };
				func = vtbl.write_vfunc(0x28, Thunk);
			}
		};

		class CastSink : public RE::BSTEventSink<RE::TESSpellCastEvent>
		{
		public:
			static CastSink* Get() { static CastSink s; return &s; }

			RE::BSEventNotifyControl ProcessEvent(const RE::TESSpellCastEvent* e,
				RE::BSTEventSource<RE::TESSpellCastEvent>*) override
			{
				if (e && e->object) {
					float deg = hue::Get(e->object->GetFormID(), e->spell);
					if (deg == 0.f) deg = ShoutHueFor(e->object->GetFormID(), e->spell);
					if (deg != 0.f) {
						std::scoped_lock lk(g_hitLock);
						auto* sp = RE::TESForm::LookupByID<RE::SpellItem>(e->spell);
						chain::Describe(sp, "cast");
						const bool held = sp && sp->GetCastingType() == RE::MagicSystem::CastingType::kConcentration;
						if (g_cast.until <= Clock::now()) g_wantSnapshot = true;  // a fresh cast: note which fire already exists
						g_cast = { deg, Clock::now() + (held ? 12s : 4s) };
						Watch(e->object->As<RE::Actor>());
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		class ApplySink : public RE::BSTEventSink<RE::TESMagicEffectApplyEvent>
		{
		public:
			static ApplySink* Get() { static ApplySink s; return &s; }

			RE::BSEventNotifyControl ProcessEvent(const RE::TESMagicEffectApplyEvent* e,
				RE::BSTEventSource<RE::TESMagicEffectApplyEvent>*) override
			{
				if (e && e->caster && e->target && hue::g_hue.contains(e->caster->GetFormID())) {
					if (const float deg = HueForEffect(e->caster->GetFormID(), e->magicEffect); deg != 0.f) {
						std::scoped_lock lk(g_hitLock);
						g_hit[e->target->GetFormID()] = { deg, Clock::now() + 45s };
					}
				}
				if (e && e->caster && hue::g_hue.contains(e->caster->GetFormID())) {
					Watch(e->target ? e->target->As<RE::Actor>() : nullptr);
					Watch(e->caster->As<RE::Actor>());
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
	}

	namespace { float (*g_previewHue)() = nullptr; }
	void SetPreviewHueProvider(float (*fn)()) { g_previewHue = fn; }

	void Watch(RE::Actor* a)
	{
		if (a) g_watch[a->GetFormID()] = Clock::now() + 30s;
	}

		// Catch-all for effects that the hooks above can't see (the splash where a spell ends is built from
		// pieces that attach to the scene later): while a hued cast is recent, look through the scene closeBy
		// the player for fire/flame effect meshes and give them the hue too.
		bool LooksLikeFire(const char* p)
		{
			if (!p || !*p) return false;
			std::string l = p;
			for (auto& c : l) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return l.find("fire") != std::string::npos || l.find("flame") != std::string::npos ||
				l.find("ember") != std::string::npos || l.find("explosion") != std::string::npos;
		}

		std::set<const void*> g_knownFire;  // fire meshes that existed when the cast began (braziers, campfires...)
		bool g_snapshotMode = false;
		float g_scanRadius = 3500.f;   // only meshes this close to the scan centre are touched
		bool g_mpsRestore = false;     // true: put the shared fire-spell particle pieces back to normal
		bool g_mpsDirty = false;
		bool g_ignoreKnown = false;    // true: don't skip meshes seen before (used closeBy our own impacts)

		void ScanNode(RE::NiAVObject* n, const RE::NiPoint3& center, float deg, int depth, int& budget)
		{
			if (!n || depth > 40 || budget <= 0) return;
			--budget;
			if (auto* g = n->AsGeometry()) {
				const auto d = g->world.translate - center;
				auto* sp = util::ShaderPropOf(g);
				auto* fx = netimmerse_cast<RE::BSEffectShaderProperty*>(sp);
				const bool isPS = netimmerse_cast<RE::NiParticleSystem*>(g) != nullptr;
				if ((fx || isPS) && d.x * d.x + d.y * d.y + d.z * d.z < g_scanRadius * g_scanRadius) {
					if (g_snapshotMode) {
						if (g_knownFire.size() > 30000) g_knownFire.clear();
						g_knownFire.insert(g);
					} else if (g_ignoreKnown || !g_knownFire.contains(g)) {
						g_knownFire.insert(g);  // new since the snapshot: it came with this cast / preview
						static int logged = 0;
						const std::string nm = g->name.c_str() ? g->name.c_str() : "";
						const bool noise = nm.find("Marker") != std::string::npos || nm.find("Blood") != std::string::npos;
						if (!noise && logged++ < 400) {
							std::string tex;
							if (fx)
								if (auto* mat = fx->GetBaseMaterial(); mat && mat->GetType() == RE::BSShaderMaterial::Type::kEffect) {
									auto* em = static_cast<RE::BSEffectShaderMaterial*>(mat);
									tex = std::format(" src='{}' grey='{}'", em->sourceTexturePath.c_str() ? em->sourceTexturePath.c_str() : "",
										em->greyscaleTexturePath.c_str() ? em->greyscaleTexturePath.c_str() : "");
								}
							logger::info("SpellHue: new effect mesh '{}' [{}] shader={}{}", g->name.c_str() ? g->name.c_str() : "",
								g->GetRTTI() ? g->GetRTTI()->GetName() : "?", sp && sp->GetRTTI() ? sp->GetRTTI()->GetName() : "none", tex);
						}
						if (fx)
							if (auto* mat = fx->GetBaseMaterial(); mat && mat->GetType() == RE::BSShaderMaterial::Type::kEffect)
								if (deg != 0.f || g_applied.contains(fx)) ApplyShaderHue(fx, deg);
					}
				}
			}
			if (auto* node = n->AsNode()) {
				if (!g_snapshotMode) {
					const char* rn = node->GetRTTI() ? node->GetRTTI()->GetName() : "";
					if (rn && (std::strstr(rn, "Master") || std::strstr(rn, "ParticleSystemManager"))) {
						if (std::strstr(rn, "ParticleSystemManager")) {
							// FEASIBILITY TEST: is the pool particle system (ADDN index 1009 from SpellHuePool.esp) loaded?
							static bool poolSaid = false;
							if (!poolSaid) {
								poolSaid = true;
								auto* pm = static_cast<RE::BSParticleSystemManager*>(node);
								const bool ok = pm->IsValidMasterParticleSystem(1009);
								auto* pool = ok ? pm->GetMasterParticleSystemAt(1009) : nullptr;
								logger::info("SpellHue: POOL TEST particle system 1009 valid={} ptr={}", ok, (void*)pool);
								if (pool) logger::info("SpellHue: POOL TEST name='{}' particles={}", pool->name.c_str() ? pool->name.c_str() : "",
									pool->GetMasterParticleSystemRuntimeData().particles.size());
								const bool g = palette::WriteRotatedAs("textures\\effects\\gradients\\GradFireExplosion.dds", 250.f,
									"Textures\\effects\\gradients\\SH_h250_FireExplo.dds");
								logger::info("SpellHue: POOL TEST gradient copy {}", g ? "written" : "FAILED");
							}
						}
						static int seen = 0;
						auto* mps = netimmerse_cast<RE::BSMasterParticleSystem*>(node);
						if (seen++ < 60)
							logger::info("SpellHue: particle node '{}' [{}] children={} particles={}", node->name.c_str() ? node->name.c_str() : "", rn,
								node->GetChildren().size(), mps ? mps->GetMasterParticleSystemRuntimeData().particles.size() : 0u);
						std::string lowName = node->name.c_str() ? node->name.c_str() : "";
						for (auto& ch : lowName) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
						const bool ours = lowName.find("fireboltimpact") != std::string::npos || lowName.find("mpsfirelg01") != std::string::npos ||
							lowName.find("fireball") != std::string::npos || lowName.find("fireboltfire") != std::string::npos ||
							lowName.find("flamesfire") != std::string::npos || lowName.find("firestorm") != std::string::npos ||
							lowName.find("mpsfiresmall") != std::string::npos || lowName.find("firesmsmoke") != std::string::npos ||
							lowName.find("firelgsmoke") != std::string::npos;
						bool closeBy = false;
						if (mps && !g_mpsRestore && deg != 0.f)
							for (auto& e : mps->GetMasterParticleSystemRuntimeData().emitterObjs) {
								if (!e) continue;
								const auto dd = e->world.translate - center;
								if (dd.x * dd.x + dd.y * dd.y + dd.z * dd.z < g_scanRadius * g_scanRadius) { closeBy = true; break; }
							}
						if (closeBy) {
							static std::set<std::string> seenNear;
							if (seenNear.insert(lowName).second) logger::info("SpellHue: spell fire is using particle system '{}'", node->name.c_str());
						}
						const bool isTorchy = lowName.find("torch") != std::string::npos || lowName.find("candle") != std::string::npos ||
							lowName.find("static") != std::string::npos || lowName.find("oil") != std::string::npos ||
							lowName.find("enbl_") == 0 || lowName.find("brazier") != std::string::npos || lowName.find("spider") != std::string::npos ||
							lowName.find("blood") != std::string::npos || lowName.find("motes") != std::string::npos ||
							lowName.find("forest") != std::string::npos || lowName.find("smoke") != std::string::npos && lowName.find("fire") == std::string::npos;
						if (mps && ((ours || (closeBy && !isTorchy)) || g_mpsRestore) && (deg != 0.f || g_mpsRestore)) {
							static int plog = 0;
							for (auto* p : mps->GetMasterParticleSystemRuntimeData().particles) {
								if (!p) continue;
								auto* fxp = netimmerse_cast<RE::BSEffectShaderProperty*>(util::ShaderPropOf(p));
								if (!fxp) continue;
								if (g_mpsRestore) {
									if (g_applied.contains(fxp)) ApplyShaderHue(fxp, 0.f);
									RecolorParticleColors(p, 0.f, true);
								} else {
									ApplyShaderHue(fxp, deg);
									RecolorParticleColors(p, deg, true);
									g_mpsDirty = true;
									if (plog++ < 40) {
										std::string gp;
										if (auto* mat = fxp->GetBaseMaterial(); mat && mat->GetType() == RE::BSShaderMaterial::Type::kEffect) {
											auto* em = static_cast<RE::BSEffectShaderMaterial*>(mat);
											gp = em->greyscaleTexturePath.c_str() ? em->greyscaleTexturePath.c_str() : "";
										}
										logger::info("SpellHue: recolored '{}' piece '{}' grey now '{}'", node->name.c_str(), p->name.c_str() ? p->name.c_str() : "", gp);
									}
								}
							}
						}
					}
				}
				for (auto& c : node->GetChildren()) ScanNode(c.get(), center, deg, depth + 1, budget);
			}
		}

		// Remember every fire mesh closeBy the player right now, so the scan after a cast only touches
		// meshes the cast itself created.
		void SnapshotFire()
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!pc) return;
			g_knownFire.clear();
			g_snapshotMode = true;
			auto& st = RE::BSShaderManager::State::GetSingleton();
			for (int i = 0; i < 4; ++i) {
				auto* ssn = st.shadowSceneNode[i];
				if (!ssn) continue;
				int budget = 60000;
				ScanNode(ssn, pc->GetPosition(), 0.f, 0, budget);
				logger::info("SpellHue: snapshot scene {}: used {} nodes", i, 60000 - budget);
			}
			g_snapshotMode = false;
		}

		bool g_inMenu = false;

		// Re-apply the hue to tracked effect roots (impact / ground fire) so pieces that attach late get it too.
		void ProcessTracked()
		{
			std::vector<Tracked> todo;
			{
				std::scoped_lock lk(g_trackedLock);
				const auto now = Clock::now();
				std::erase_if(g_tracked, [&](const Tracked& t) { return t.until < now; });
				todo = g_tracked;
			}
			for (auto& t : todo)
				if (t.root) RecolorProjectileMesh(t.root.get(), t.deg);
			// diagnostics: what does an impact/ground root look like half a second after it loaded?
			static int dumps = 0;
			for (auto& t : todo) {
				if (!t.root || dumps >= 6 || t.until - Clock::now() > 7500ms || t.until - Clock::now() < 7000ms) continue;
				std::scoped_lock lk(g_trackedLock);
				for (auto& g : g_tracked)
					if (g.root.get() == t.root.get() && !g.dumped) {
						g.dumped = true;
						++dumps;
						auto* pc = RE::PlayerCharacter::GetSingleton();
						const auto p = t.root->world.translate;
						const auto q = pc ? pc->GetPosition() : RE::NiPoint3{};
						logger::info("SpellHue: tracked root '{}' at ({:.0f},{:.0f},{:.0f}) player ({:.0f},{:.0f},{:.0f}) parent '{}'",
							t.root->name.c_str() ? t.root->name.c_str() : "", p.x, p.y, p.z, q.x, q.y, q.z,
							t.root->parent && t.root->parent->name.c_str() ? t.root->parent->name.c_str() : "none");
						int lines = 0;
						DumpTree(t.root.get(), 0, lines);
					}
			}
		}

		void ScanScene()
		{
			// While a spell menu is open, the preview fire is the only fire that appears (the world is
			// paused), so anything not seen at menu open belongs to the highlighted spell's preview.
			float deg = -1.f;
			if (g_previewHue) deg = g_previewHue();
			if (deg < 0.f) {
				g_inMenu = false;
				// Outside menus: only look right around our own impacts / ground fire (the splash pieces attach
				// to the scene a moment after the hook runs), never the whole world.
				std::vector<Tracked> todo;
				{
					std::scoped_lock lk(g_trackedLock);
					for (auto it = g_tracked.rbegin(); it != g_tracked.rend() && todo.size() < 1; ++it) todo.push_back(*it);
				}
				if (todo.empty()) {
					if (g_mpsDirty) {
						g_mpsDirty = false;
						g_mpsRestore = true;
						g_scanRadius = 1e9f;
						auto* ssn1 = RE::BSShaderManager::State::GetSingleton().shadowSceneNode[0];
						int budget = 60000;
						if (ssn1) ScanNode(ssn1, RE::NiPoint3{}, 0.f, 0, budget);
						g_scanRadius = 3500.f;
						g_mpsRestore = false;
						logger::info("SpellHue: fire-spell particle pieces restored");
					}
					return;
				}
				auto* ssn0 = RE::BSShaderManager::State::GetSingleton().shadowSceneNode[0];
				if (!ssn0) return;
				g_scanRadius = 450.f;
				g_ignoreKnown = true;
				for (auto& t : todo) {
					if (!t.root) continue;
					int budget = 60000;
					ScanNode(ssn0, t.root->world.translate, t.deg, 0, budget);
				}
				g_scanRadius = 3500.f;
				g_ignoreKnown = false;
				return;
			} else if (!g_inMenu) {
				g_inMenu = true;
				SnapshotFire();
				return;
			}
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!pc) return;
			auto& st = RE::BSShaderManager::State::GetSingleton();
			for (int i = 0; i < 4; ++i) {
				auto* ssn = st.shadowSceneNode[i];
				if (!ssn) continue;
				int budget = 60000;
				ScanNode(ssn, pc->GetPosition(), deg, 0, budget);
			}
		}

	void Install()
	{
		if (cfg::Flag("ProjectileHooks", false)) {  // off by default: the Load3D vtable slot is unverified for 1.7.x
			Load3DHook<RE::MissileProjectile, RE::VTABLE_MissileProjectile>::Install();
			Load3DHook<RE::ConeProjectile, RE::VTABLE_ConeProjectile>::Install();
			Load3DHook<RE::FlameProjectile, RE::VTABLE_FlameProjectile>::Install();
			Load3DHook<RE::BeamProjectile, RE::VTABLE_BeamProjectile>::Install();
			logger::info("SpellHue: projectile hooks installed");
		}
		if (cfg::Flag("HitEffects", true)) {
			RefEffectHook<RE::ShaderReferenceEffect, RE::VTABLE_ShaderReferenceEffect, &OnShaderEffect>::Install();
			RefEffectHook<RE::ModelReferenceEffect, RE::VTABLE_ModelReferenceEffect, &OnModelEffect>::Install();
			RefEffectHook<RE::BSTempEffectParticle, RE::VTABLE_BSTempEffectParticle, &OnParticleEffect>::Install();
			RefEffectHook<RE::BSTempEffectDebris, RE::VTABLE_BSTempEffectDebris, &OnDebrisEffect>::Install();
			RefEffectHook<RE::BSTempEffectSPG, RE::VTABLE_BSTempEffectSPG, &OnSPGEffect>::Install();
			if (cfg::Flag("ShaderClone", true)) InitHook::Install();
			logger::info("SpellHue: hit effect hooks installed");
		}
		if (cfg::Flag("ExplosionHooks", true)) {
			ExplosionHook<RE::Explosion, RE::VTABLE_Explosion>::Install();
			if (cfg::Flag("HazardHook", true)) HazardHook::Install();
			logger::info("SpellHue: explosion hook installed");
		}

		if (cfg::Flag("EffectSink", true)) {
			if (auto* src = RE::ScriptEventSourceHolder::GetSingleton()) src->AddEventSink(ApplySink::Get());
			logger::info("SpellHue: effect sink installed");
			if (cfg::Flag("CastSink", true))
				if (auto* sh = RE::ScriptEventSourceHolder::GetSingleton()) {
					sh->AddEventSink(CastSink::Get());
					logger::info("SpellHue: cast sink installed");
				}
		}

		// ~10 sweeps per second; only touches actors that have a hue or were just hit by one
		if (cfg::Flag("SweepThread", true)) {
			std::thread([] {
				int tick = 0;
				for (;;) {
					std::this_thread::sleep_for(100ms);
					static const bool sceneScan = cfg::Flag("SceneScan", true);
					const bool scan = sceneScan;  // every tick: shortens the orange flash before the hue lands
					if (auto* t = SKSE::GetTaskInterface())
						t->AddTask([scan] {
							SweepAll();
							ProcessTracked();
							if (sceneScan && g_wantSnapshot.exchange(false)) SnapshotFire();
							if (scan) ScanScene();
						});
				}
			}).detach();
			logger::info("SpellHue: sweep thread started");
		}
	}
}
