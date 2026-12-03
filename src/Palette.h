#pragma once
#include "PCH.h"

// Fire / frost / lightning effects get their color from a small gradient picture (a "palette"),
// not from a color setting. Rotating a shader's color therefore changes nothing visible.
// This makes a private, hue-rotated copy of such a gradient (read straight from graphics memory,
// so no game files are needed) and hands out a texture object that uses it.
namespace palette
{
	// Returns a hue-rotated copy of `src` (cached per hue step), or nullptr if it can't be done
	// (file can't be read, unsupported format). The original is never touched.
	RE::NiSourceTexture* Rotated(RE::NiSourceTexture* src, const char* path, float deg);

	// Writes a hue-rotated copy of the texture as a loose file under Data\Textures\SpellHueGen and returns
	// the path to use in place of the original (same style as `path`), or "" on failure. Used for effect
	// shaders that start by loading their textures by name.
	std::string WriteRotated(const char* path, float deg);

	// Writes a hue-rotated copy of `srcPath` to Data\<outRelUnderData> (any name). Returns false on failure.
	bool WriteRotatedAs(const char* srcPath, float deg, const char* outRelUnderData);
}
