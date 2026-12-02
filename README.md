# SpellHue

A Skyrim SE/AE SKSE plugin (C++, CommonLibSSE-NG). Press `-` / `+` while a spell, power, weapon,
bound weapon, or beast-form power is highlighted to shift its hue. Per caster, per source; no
shared game data is edited.

**Status: source project. It has NOT been compiled or tested.** There is no DLL in this zip.

## Get the installable mod file (no local toolchain needed)

1. Create a new GitHub repository and upload everything in this zip (keep the folder layout,
   including `.github/workflows/build.yml`).
2. Open the repo's Actions tab. The "Build SpellHue" workflow runs on every push, or run it
   manually. Open the finished run and download the `SpellHue_mod` artifact.
3. `SpellHue_mod.zip` contains `Data/SKSE/Plugins/SpellHue.dll`. Install it with your mod manager
   (or copy `Data` into your Skyrim folder). Requires SKSE64 and the Address Library for SKSE
   Plugins.
4. Optional: put hue-variant textures in a top-level `textures/` folder before building (see
   `tools/make_hue_variants.py`) and the workflow packages them too.

If the build fails, the first compile errors are almost certainly names marked `TODO(verify)`:
`grep -rn "TODO(verify)" src`. Send me the error log and I'll fix them.

## Local build instead
Visual Studio 2022, CMake, vcpkg. `vcpkg.json` uses `commonlibsse-ng-flatrim` (SE/AE; the
active-effect list call used here is unavailable in VR-only builds). Update the baseline in
`vcpkg-configuration.json` to the latest commit of https://gitlab.com/colorglass/vcpkg-colorglass.

## Controls (3 degrees per key event, `hue::kStep`)
| Menu | Highlighted | Changes |
|---|---|---|
| Magic, Favorites | spell / power | that spell's hue |
| Magic, Favorites | bound-weapon spell | the spell AND its weapon (one linked value) |
| Magic | Werewolf / Vampire Lord power | that form's hue |
| Inventory | weapon | that one weapon (unique per instance) |
| Inventory | bound weapon | same linked value as its spell |
| Enchanting | item being enchanted | hue the finished weapon keeps |
| Skills | beast-form constellation | that form's hue |

## How hues are keyed
64-bit key = base FormID + per-instance unique ID. Spells, powers, races and bound weapons use the
plain FormID. A weapon only gets a unique ID (an `ExtraUniqueID` from 0xA000 up) when you first
shift it; untouched weapons store nothing, and a hue back at 0 removes its entry. Bound weapons
are found from the bound-weapon effect archetype (no hardcoded IDs).

## What gets recolored
Projectiles (cloned shader per projectile), lingering effects / hand glow / enchant glow (10 Hz
sweep, never shared shaders), enchantment effects (hue of the equipped weapon carrying them),
equipped effect-shader weapon meshes, beast-form bodies (tint + texture variants).

## Known gaps
1. **Skills menu tree detection is a stub** (`ViewedTree()` in `Menu.cpp`); inspect
   `statsmenu.swf` in JPEXS for the selected-skill variable and constellation clip. Use the Magic
   menu on the transformation power meanwhile.
2. **Enchanting menu target is a stub** (`items::EnchantTarget()` returns null), so +/- does
   nothing in the Enchanting menu yet. `BGSCraftItemEvent` would be a cleaner post-craft trigger.
3. **Running shader effects are a stub** (`RecolorShaderInstance` in `Effects.cpp`); art-object
   effects, projectiles and weapon meshes are implemented.
4. Many engine member names are unverified (`TODO(verify)`): shader color fields, `Load3D` vtable
   index (0x6A), clone call, Scaleform/SkyUI paths, extra-data allocation.
5. Body/fur recolor needs the generated texture variants; without them only the tint layer applies.
6. Splitting one weapon off a stack re-adds it with extra data; unique IDs could collide with
   another mod using the same ExtraUniqueID range.
7. Nothing is synced over the network; remote casters need `hue::SetKey(caster, key, deg)`.
8. Impact flashes and beam/aura spells are covered only once gap 3 is filled in.
